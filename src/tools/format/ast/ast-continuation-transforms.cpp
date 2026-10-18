// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./ast-transform-internal.h"

#include "../format-document.h"
#include "../format-rules.h"
#include "../parser/class-helpers.h"
#include "../parser/class-relations.h"
#include "../parser/code-helpers.h"
#include "../parser/comment-helpers.h"
#include "../parser/comment-layout.h"
#include "../parser/condition-context.h"
#include "../parser/condition-layout.h"
#include "../parser/expression-layout.h"
#include "../parser/layout-helpers.h"
#include "../parser/scope-conditions.h"
#include "../parser/type-mapping.h"

#include "config-condition.h"
#include "config-object.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMap>
#include <QtCore/QRegularExpression>
#include <QtCore/QtAlgorithms>

/*!
    Builds the indentation of @p line, taking an indent override when one was
    recorded for it.
*/
static QByteArray lineIndentOf(
        const FormatDocument *source,
        const QHash<int, QByteArray > &indentOverrides,
        int line)
{
    return indentOverrides.contains(line) ? indentOverrides.value(line)
                                          : source->indentOf(line);
}

// ```
// // Before:
// if (a
// && b) {
//     int f() { return 0; }
// }
// // After:
// if (a
//     && b) {
//     int f()
//     {
//         return 0;
//     }
// }
// ```
// Re-indents operator-leading continuations and expands inline bodies.
void collectContinuationIndentAndExpandBodies(
        const FormatDocument *source,
        bool indentContinuations,
        bool expandBodies,
        const QHash<int, int > & initialLineShifts,
        const QSet<QByteArray > & stringIndentedLines,
        SpanList *out)
{
    QHash<int, QByteArray > indentOverrides;
    QHash<int, int >::const_iterator it = initialLineShifts.constBegin();
    // Applies precomputed line shifts from earlier `this->` edits first.
    const auto initialLineShiftsEnd = initialLineShifts.constEnd();
    for (; it != initialLineShiftsEnd; ++it) {
        const int line = it.key();
        const int shift = it.value();
        const QByteArray cur = source->indentOf(line);
        // Appends spaces for positive shifts and trims when shrinking safely.
        if (shift > 0) {
            indentOverrides.insert(line, cur + QByteArray(shift, ' '));
        } else if (shift < 0 && cur.size() + shift > 0) {
            // Trims leading indent bytes while keeping non-empty indentation.
            indentOverrides.insert(line, cur.mid(-shift));
        }
    }

    // Walks tokens to recompute continuation indents and expand inline blocks.
    const int symbolEnd = source->symbols().size();
    for (int index = 0; index < symbolEnd; ++index) {
        const int line = indentContinuations ? source->symbolLine(index) : 0;
        const bool lineStart = indentContinuations
            && source->firstSymbolOfLine(line) == index;
        // Gives every statement line the padding its recorded level asks for.
        if (lineStart) {
            const Token lead = source->token(index);
            const Token before = index > 0 ? source->token(index - 1) : NOTOKEN;
            const bool labelColon = before == COLON
                && (source->isAccessLabel(index - 1)
                    || isCaseLabelColon(source, index - 1)
                );
            const bool startsStatement = before == SEMIC
                || before == LBRACE
                || before == RBRACE
                || labelColon;
            const bool statementLabel = lead == IDENTIFIER
                && source->token(index + 1) == COLON
                && source->symbolLine(index + 1) == line;
            int braceLevel = -1;
            if (lead == LBRACE) {
                braceLevel = source->paddingLevel(index);
            } else if (lead == RBRACE) {
                const int open = source->match(index);
                if (open >= 0 && open < index) {
                    braceLevel = lineIndentLevel(
                        source,
                        source->symbolLine(open)
                    );
                }
            }
            const bool braceLine = braceLevel >= 0;
            const bool skips = ! braceLine
                && (! startsStatement
                    || source->groupDepth(index) > 0
                    || source->scopeOf(index) == FormatDocument::InitScope
                    || source->isDirectiveLine(line)
                    || statementLabel
                    || (isLeadingOperator(lead) && ! labelColon)
                    || lead == RBRACE
                    || lead == RPAREN
                    || lead == RBRACK
                    || lead == DOT
                    || lead == ARROW
                    || lead == QUESTION
                    || lead == COLON
                    || lead == COMMA);
            if ( ! skips) {
                const int from = source->symbols().at(index).from;
                if (codeTargetAnyAt(source, from)) {
                    const QByteArray proper = source->configAt(
                        from
                    ).padding.repeated(qMax(
                        0,
                        braceLine ? braceLevel : source->paddingLevel(index)
                    ));
                    const QByteArray current = source->indentOf(line);
                    if (current != proper) {
                        const int lineStartOffset = source->lineStart(line);
                        addSingleSpan(
                            source,
                            lineStartOffset,
                            lineStartOffset + current.size(),
                            proper,
                            out
                        );
                        indentOverrides.insert(line, proper);
                    }
                }
            }
        }
        // Gives a line that continues adjacent string literals one step
        // past the line that starts their sequence, when it sits closer.
        QByteArray target;
        if (lineStart
            && adjacentStringContinuationTarget(
                source,
                indentOverrides,
                index,
                line,
                &target
            )
        ) {
            const QByteArray current = lineIndentOf(source, indentOverrides, line);
            const QByteArray marker = current
                + '\0'
                + source->codeLineText(line).trimmed();
            if (stringIndentedLines.contains(marker)
                || textWidth(current) < textWidth(target)
            ) {
                if (current != target) {
                    indentOverrides.insert(line, target);
                }
            }
        }
        // Recomputes indentation on lines starting with a
        // continuation operator or closing brackets.
        const bool closingLine = isClosingBracket(source->token(index));
        if (line > 1
            && lineStart
            && (isLeadingOperator(source->token(index))
                || closingLine
            )
        ) {
            // Evaluates sequential continuation guards once with `break` exits.
            do {
                const int first = index;
                // Requires an eligible non-directive line.
                if (first < 1
                    || ( ! isLeadingOperator(source->token(first))
                        && ! closingLine
                    )
                    || source->isDirectiveLine(line)
                    || source->symbolEndLine(first - 1) >= line
                ) {
                    break;
                }
                // Checks eligible closing bracket lines and keeps exceptions
                // on their opener line's indent.
                QByteArray closingIndent;
                if (closingLine) {
                    const int lastClose = closingBracketIndent(
                        source,
                        first,
                        &closingIndent
                    );
                    if (lastClose < 0) {
                        break;
                    }
                    const int open = source->match(lastClose);
                    if (open < 0 || source->symbolLine(open) >= line) {
                        break;
                    }
                    // Measures the content lines with the indents that this
                    // pass has already given them.
                    int contentIndent = -1;
                    const int openLine = source->symbolLine(open);
                    for (int l = openLine + 1; l < line; ++l) {
                        const int lead = source->firstSymbolOfLine(l);
                        if (lead <= open
                            || lead >= lastClose
                            || source->isDirectiveLine(l)
                        ) {
                            continue;
                        }
                        const int width = lineIndentOf(source, indentOverrides, l).size();
                        if (contentIndent < 0 || width < contentIndent) {
                            contentIndent = width;
                        }
                    }
                    if (contentIndent >= continuationIndent(0)) {
                        closingIndent = QByteArray(
                            contentIndent - continuationIndent(0),
                            ' '
                        );
                    }
                }
                const Token before = source->token(first - 1);
                // Leaves prefix operators after statement or
                // delimiter tokens untouched.
                if ( ! closingLine
                    && (before == SEMIC
                        || before == LBRACE
                        || before == RBRACE
                        || before == COLON
                        || before == COMMA
                        || before == EQ
                        || before == LPAREN
                        || before == RETURN
                        || isLeadingOperator(before)
                    )
                ) {
                    break;
                }
                int base = -1;
                bool keepsIndent = false;
                const int group = continuationGroup(
                    source,
                    first,
                    &base,
                    &keepsIndent
                );
                const Token opener = group >= 1 ? source->token(group - 1)
                                                : NOTOKEN;
                const Token leading = source->token(first);
                const bool isCondition = opener == IF
                    || opener == WHILE
                    || (opener == FOR
                        && isForCondition(source, group, first)
                    );
                int argumentLine = -1;
                // Checks whether `group`'s first argument wrapped onto a new
                // line without crossing a preprocessor directive.
                if (base >= 1
                    && base < line
                    && group >= 0
                    && ! isCondition
                    && (source->token(group) == LBRACK
                        || (source->token(group) == LPAREN
                            && isFunctionCallParen(source, group)
                        )
                    )
                    && ! source->spansDirective(
                        source->symbols().at(group).from,
                        source->symbols().at(first).from
                    )
                ) {
                    int groupFirstArg = -1;
                    // Finds the first non-directive token inside `group`.
                    for (int k = group + 1; k < first; ++k) {
                        // Ignores preprocessor directive lines inside `group`.
                        if ( ! source->isDirectiveLine(source->symbolLine(k))) {
                            groupFirstArg = k;
                            break;
                        }
                    }
                    // Steps past a wrapped argument only when the call itself
                    // already broke after its opening bracket.
                    if (groupFirstArg >= 0
                        && source->symbolLine(groupFirstArg) > base
                    ) {
                        int argumentStart = groupFirstArg;
                        // Walks backward to the delimiter opening the item.
                        for (int k = first - 1; k > group; --k) {
                            // Ignores preprocessor directive tokens inside `group`.
                            if (source->isDirectiveLine(
                                source->symbolLine(k)
                            )) {
                                continue;
                            }
                            const Token token = source->token(k);
                            // Skips balanced inner bracket groups cleanly.
                            if ((isClosingBracket(token))
                                && source->match(k) > group
                            ) {
                                k = source->match(k);
                                continue;
                            }
                            // Stops at the top-level separator starting item.
                            if (token == COMMA
                                || token == SEMIC
                                || token == COLON
                            ) {
                                // Advances past any directive
                                // after the separator.
                                for (int s = k + 1; s < first; ++s) {
                                    // Picks the first real token of the item.
                                    if ( ! source->isDirectiveLine(
                                        source->symbolLine(s)
                                    )) {
                                        argumentStart = s;
                                        break;
                                    }
                                }
                                break;
                            }
                        }
                        // Steps one level past an argument wrapped onto a new
                        // line, so that an operator continuing it indents as a
                        // sub-level of that argument.
                        if (argumentStart < first
                            && source->symbolLine(argumentStart) > base
                        ) {
                            argumentLine = source->symbolLine(argumentStart);
                        }
                    }
                }
                // Skips lines with preserved indent or without
                // an enclosing base.
                if ((keepsIndent
                        && argumentLine <= base
                        && ! closingLine
                    )
                    || base < 1
                    || base >= line
                ) {
                    break;
                }
                const bool isComparison = comparisonRank(leading) >= 0;
                const bool isOperand = (isCondition
                        && ! isLogicalOperator(leading)
                    )
                    || isComparison;
                const QByteArray baseIndent = lineIndentOf(source, indentOverrides, base);
                QByteArray indent = baseIndent
                    + continuationPad(0, isOperand ? 2 : 1);
                // Steps past the wrapped argument's indent as a sub-level.
                if (argumentLine > base) {
                    const QByteArray argumentIndent = lineIndentOf(source, indentOverrides, argumentLine);
                    indent = argumentIndent
                        + continuationPad(0, isComparison ? 2 : 1);
                }

                const int close = group >= 0 ? source->match(group) : -1;
                const Token afterGroup = close >= 0 ? source->token(close + 1)
                                                    : NOTOKEN;
                const bool logicalAfter = isLogicalOperator(afterGroup);
                const bool groupOnBase = group >= 0
                    && source->token(group) == LPAREN
                    && ! isCondition
                    && source->symbolLine(group) == base;
                bool nestedTernaryGroup = false;
                // Checks whether a parenthesized chain forms part
                // of a ternary head.
                if (groupOnBase && logicalAfter) {
                    const int head = source->headStart(close + 1);
                    const int end = statementEnd(source, close + 1);
                    int outerQuestion = -1;
                    int outerColon = -1;
                    nestedTernaryGroup = end > close + 1
                        && findTernary(
                            source,
                            head,
                            end - 1,
                            &outerQuestion,
                            &outerColon)
                        && close < outerQuestion;
                }
                // Gives member chains and ternary-head groups
                // double continuation pad.
                const int baseLead = base >= 0 ? source->firstSymbolOfLine(base)
                                               : -1;
                const bool logicalGroup = logicalAfter
                    && (baseLead < 0
                        || ! isLeadingOperator(source->token(baseLead))
                    );
                if (groupOnBase
                    && (afterGroup == DOT
                        || afterGroup == ARROW
                        || logicalGroup
                        || nestedTernaryGroup
                    )
                ) {
                    indent = baseIndent + continuationPad(0, 2);
                }
                const int steps = conditionSteps(
                    source,
                    group,
                    base,
                    first
                );
                // Applies precedence step depth computed by `conditionSteps()`
                // when not already inside a wrapped call
                // argument on a later line.
                if (argumentLine <= base && steps > 0) {
                    indent = baseIndent + continuationPad(
                        0,
                        isComparison ? qMax(2, steps) : steps
                    );
                }
                const int rank = leadRank(source->token(first));
                const int siblingFloor = argumentLine > base ? argumentLine
                                                             : base;
                // Aligns with or indents past earlier sibling
                // operators in `group`.
                for (int earlier = line - 1; earlier > siblingFloor; --earlier) {
                    const int lead = source->firstSymbolOfLine(earlier);
                    int earlierBase = -1;
                    bool earlierKeeps = false;
                    // Ignores lines outside the same enclosing
                    // group and base line.
                    if (lead < 0
                        || ! isLeadingOperator(source->token(lead))
                        || continuationGroup(
                            source,
                            lead,
                            &earlierBase,
                            &earlierKeeps
                        )
                            != group
                        || earlierBase != base
                    ) {
                        continue;
                    }
                    const int earlierRank = leadRank(source->token(lead));
                    const QByteArray earlierIndent = lineIndentOf(source, indentOverrides, earlier);
                    // Steps deeper once an earlier operator binds
                    // looser than `rank`.
                    if (earlierRank < rank) {
                        indent = earlierIndent + continuationPad(0);
                        break;
                    }
                    // Matches indentation with the closest
                    // equal-rank operator line.
                    if (earlierRank == rank) {
                        indent = earlierIndent;
                        break;
                    }
                }
                // Indents chained nested ternary `?` lines one
                // extra step per level.
                if (leading == QUESTION) {
                    const int head = source->headStart(first);
                    const int end = statementEnd(source, first);
                    int outerQuestion = -1;
                    int outerColon = -1;
                    // Counts outer ternary branches between `head` and `first`.
                    if (end > first
                        && findTernary(
                            source,
                            head,
                            end - 1,
                            &outerQuestion,
                            &outerColon
                        )
                        && outerQuestion < first
                    ) {
                        const int headLine = source->symbolLine(head);
                        int depth = (source->symbolLine(outerQuestion) > headLine
                            || source->symbolLine(outerColon) > headLine)
                            ? 1 : 0;
                        int cursor = outerColon + 1;
                        int nq = -1;
                        int nc = -1;
                        // Walks chained `:` ternary branches
                        // forward up to `first`.
                        while (cursor < end
                            && findTernary(
                                source,
                                cursor,
                                end - 1,
                                &nq,
                                &nc
                            )
                            && nq <= first
                        ) {
                            // Increments depth when `nq` wraps
                            // or closes the chain.
                            if (nq == first
                                || source->symbolLine(nq) > headLine
                            ) {
                                ++depth;
                            }
                            // Stops counting once the scan
                            // reaches the target `?`.
                            if (nq == first) {
                                break;
                            }
                            cursor = nc + 1;
                        }
                        // Ensures nested `?` lines receive at least
                        // one continuation pad.
                        if (depth < 2) {
                            depth = qMax(1, depth);
                        }
                        indent = lineIndentOf(source, indentOverrides, headLine)
                            + continuationPad(0, depth);
                    }
                }
                if (closingLine) {
                    indent = closingIndent;
                }
                const QByteArray current = lineIndentOf(source, indentOverrides, line);
                // Updates override map and shifts aligned
                // child lines on change.
                if (current != indent) {
                    indentOverrides.insert(line, indent);
                    QHash<int, int > subShift;
                    QList<LineShiftRecord > growths;
                    LineShiftRecord rec;
                    rec.index = first;
                    rec.column = current.size() - 1;
                    rec.delta = indent.size() - current.size();
                    growths << rec;
                    recordShiftContinuations(
                        source,
                        growths,
                        &subShift,
                        &indentOverrides
                    );
                    QHash<int, int >::const_iterator sit =
                        subShift.constBegin();
                    // Applies follow-up column delta to each dependent
                    // continuation line.
                    const auto subShiftEnd = subShift.constEnd();
                    for (; sit != subShiftEnd; ++sit) {
                        const int other = sit.key();
                        const int delta = sit.value();
                        const QByteArray oc = lineIndentOf(source, indentOverrides, other);
                        // Pads positive shifts and safely
                        // strips negative shifts.
                        if (delta > 0) {
                            indentOverrides.insert(
                                other,
                                oc + QByteArray(delta, ' ')
                            );
                        } else if (delta < 0 && oc.size() + delta > 0) {
                            // Trims leading bytes only when
                            // `oc` remains positive.
                            indentOverrides.insert(other, oc.mid(-delta));
                        }
                    }
                }
            } while (false);
        }

        // Expands single-line function, class, enum, and namespace braces.
        if (expandBodies && index > 0 && source->token(index) == RBRACE) {
            const int open = source->match(index);
            // Requires a matched brace pair closing a valid multi-line chain.
            if (open < 0 || ! closesBracketChain(source, index)) {
                continue;
            }
            const FormatDocument::Scope scope = source->braceScope(open);
            // Limits body expansion to function, class, enum,
            // and namespace scopes.
            if (scope != FormatDocument::FunctionScope
                && scope != FormatDocument::ClassScope
                && scope != FormatDocument::EnumScope
                && scope != FormatDocument::NamespaceScope
            ) {
                continue;
            }
            const int from = source->symbols().at(open).from;
            const int to = source->symbolEnd(index);
            bool isPlain = ! source->hasProtectedCommentBetween(from, to)
                && ! source->spansDirective(from, to);
            // Rejects brace spans containing tokens wrapped
            // across multiple lines.
            for (int k = open; k <= index && isPlain; ++k) {
                isPlain = source->symbolLine(k) == source->symbolEndLine(k);
            }
            // Skips blocks with protected comments,
            // directives, or split tokens.
            if ( ! isPlain) {
                continue;
            }
            FormatScopeConditions conditions(source);
            // Skips bodies where active `structure.bodyBraces`
            // disables expansion.
            if ( ! conditions.holds(
                QString(QLL("structure.bodyBraces")),
                source->configAt(from).bodyBraces,
                open
            )) {
                continue;
            }
            const int openLine = source->symbolLine(open);
            const QByteArray indent = source->indentOf(openLine);
            const QByteArray bodyIndent =
                scope == FormatDocument::NamespaceScope
                ? indent : indent + continuationPad(0);
            QList<QByteArray > lines = source->codeSlice(
                source->symbolEnd(open),
                source->symbols().at(index).from
            ).split('\n');
            const QByteArray first = lines.takeFirst().trimmed();
            // Restores leading indent on the closing line
            // unless it becomes blank.
            if ( ! lines.isEmpty()) {
                lines.last() = source->indentOf(source->symbolLine(index))
                    + lines.last().trimmed();
                // Drops trailing blank tail left before the closing brace.
                if (lines.last().trimmed().isEmpty()) {
                    lines.removeLast();
                }
            }
            int shallowest = -1;
            // Measures the minimum non-empty indentation
            // across inner body lines.
            const int linesCount = lines.size();
            for (int l = 0; l < linesCount; ++l) {
                const QByteArray & lineText = lines.at(l);
                int width = 0;
                // Counts leading spaces and tabs to locate the first code byte.
                const int lineTextCount = lineText.size();
                while (width < lineTextCount
                    && (lineText.at(width) == ' '
                        || lineText.at(width) == '\t'
                    )
                ) {
                    ++width;
                }
                // Updates `shallowest` whenever `lineText` has
                // non-blank content.
                if (width < lineText.size()) {
                    shallowest = shallowest < 0 ? width
                                                : qMin(shallowest, width);
                }
            }
            const int shift = shallowest < 0
                ? 0 : qMax(0, bodyIndent.size() - shallowest);
            QByteArray text = "{";
            // Emits inline header text onto the first line
            // after `{` if present.
            if ( ! first.isEmpty()) {
                text += "\n" + bodyIndent + first;
            }
            // Emits remaining inner lines shifted up to the target `bodyIndent`.
            const int linesTotal = lines.size();
            for (int l = 0; l < linesTotal; ++l) {
                const QByteArray & lineText = lines.at(l);
                const QByteArray pad = lineText.trimmed().isEmpty()
                    ? QByteArray() : QByteArray(shift, ' ');
                text += "\n" + pad + lineText;
            }
            text += "\n" + indent + "}";
            addSingleSpan(source, from, to, text, out, true);
        }
    }

    QHash<int, QByteArray >::const_iterator iit = indentOverrides.constBegin();
    // Emits span rewrites for every line whose computed indent changed.
    const auto indentOverridesEnd = indentOverrides.constEnd();
    for (; iit != indentOverridesEnd; ++iit) {
        const int line = iit.key();
        const QByteArray oldIndent = source->indentOf(line);
        // Replaces old leading whitespace when the target indent differs.
        if (iit.value() != oldIndent) {
            const int ls = source->lineStart(line);
            addSingleSpan(
                source,
                ls,
                ls + oldIndent.size(),
                iit.value(),
                out
            );
        }
    }
}
