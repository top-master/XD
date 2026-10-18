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

// ```
// // Before:
// Foo::Foo() :
//         a(1),
//       b(2) {}
// // After:
// Foo::Foo()
//         : a(1)
//         , b(2) {}
// ```
// Moves trailing `:` and `,` to line starts and aligns ctor initializers.
void collectLeadInitializers(
        const FormatDocument *source,
        bool alignOnly,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    int initializerSkipUntil = 0;
    // Scans `) :` tokens starting candidate constructor initializer lists.
    for (int index = 1; index < symbolEnd; ++index) {
        // Skips tokens inside handled lists and non-initializer colons.
        if (index < initializerSkipUntil
            || source->token(index) != COLON
            || source->token(index - 1) != RPAREN
        ) {
            continue;
        }
        int endBrace = -1;
        // Advances across initializer expressions to find the function `{`.
        for (int k = index + 1; k < symbolEnd; ++k) {
            const Token token = source->token(k);
            // Jumps over balanced member-initializer arguments and brace inits.
            if (token == LPAREN
                || (token == LBRACE
                    && source->braceScope(k) == FormatDocument::InitScope
                )
            ) {
                k = qMax(k, source->match(k));
                continue;
            }
            // Captures the function body `{` when reached outside inits.
            if (token == LBRACE) {
                endBrace = k;
            }
            // Stops scanning at body `{`, declaration `;`, or outer `}`.
            if (token == LBRACE || token == SEMIC || token == RBRACE) {
                break;
            }
        }
        // Ignores colons that do not precede an inline `FunctionScope` `{`.
        if (endBrace < 0
            || source->braceScope(endBrace) != FormatDocument::FunctionScope
        ) {
            continue;
        }

        const QList<QPair<int, int > > items = splitArguments(
            source,
            index,
            endBrace
        );
        const int colonLine = source->symbolLine(index);
        const bool colonLeads = source->firstSymbolOfLine(colonLine) == index;
        if (colonLeads) {
            // Either moves trailing `:`/`,` delimiters or aligns
            // continuation commas.
            if ( ! alignOnly) {
                // Moves trailing `:` and `,` from line ends to next-line starts.
                for (int k = index; k < endBrace; ++k) {
                    const Token token = source->token(k);
                    // Skips over parenthesized initializer argument spans.
                    if (token == LPAREN) {
                        k = qMax(k, source->match(k));
                        continue;
                    }
                    const int line = source->symbolLine(k);
                    // Requires line-trailing `:` or `,` outside comments.
                    if ((token != COLON && token != COMMA)
                        || source->lastSymbolOfLine(line) != k
                        || source->symbolEndLine(k - 1) != line
                        || source->hasProtectedCommentBetween(
                            source->symbolEnd(k),
                            source->symbols().at(k + 1).from
                        )
                    ) {
                        continue;
                    }
                    const int from = source->symbolEnd(k - 1);
                    // Avoids rewriting whitespace across directives.
                    if (source->spansDirective(
                        from,
                        source->symbols().at(k + 1).from
                    )) {
                        continue;
                    }
                    SpanList pair;
                    pair.append(AstTransformState::SpanRewrite(
                        from,
                        source->symbolEnd(k),
                        QByteArray()
                    ));
                    const int nextFrom = source->symbols().at(k + 1).from;
                    pair.append(AstTransformState::SpanRewrite(
                        nextFrom,
                        nextFrom,
                        source->lexem(k) + ' '
                    ));
                    addAtomicGroup(source, pair, out);
                }
            } else {
                // Aligns leading `,` initializer lines to match the leading `:`.
                const QByteArray indent = source->indentOf(colonLine);
                // Checks each leading `,` line up to the body brace.
                for (int k = index + 1; k < endBrace; ++k) {
                    const int line = source->symbolLine(k);
                    // Skips non-leading commas and commas at `indent`.
                    if (source->token(k) != COMMA
                        || source->firstSymbolOfLine(line) != k
                        || source->indentOf(line) == indent
                    ) {
                        continue;
                    }
                    const int ls = source->lineStart(line);
                    addSingleSpan(
                        source,
                        ls,
                        ls + source->indentOf(line).size(),
                        indent,
                        out
                    );
                }
            }
        } else if ( ! alignOnly && ! items.isEmpty()) {
            // Leads an inline `:` on a line of its own.
            const int head = source->headStart(index);
            const QByteArray baseIndent = source->indentOf(
                source->symbolLine(head)
            );
            const int firstItemLine = source->symbolLine(items.first().first);
            const QByteArray initIndent = firstItemLine > colonLine
                ? source->indentOf(firstItemLine)
                : baseIndent + "        ";
            QByteArray text;
            // Writes each initializer on its own separator-led line.
            for (int item = 0; item < items.size(); ++item) {
                text += '\n' + initIndent
                    + (item == 0 ? QByteArray(": ") : QByteArray(", "))
                    + sourceText(
                        source,
                        items.at(item).first,
                        items.at(item).second
                    );
            }
            int closingBody = source->match(endBrace);
            const bool emptyBody = closingBody == endBrace + 1
                && source->symbolLine(endBrace)
                    == source->symbolLine(closingBody);
            if (emptyBody) {
                text += '\n' + baseIndent + "{\n" + baseIndent + '}';
            } else {
                text += '\n' + baseIndent;
                closingBody = -1;
            }
            const int from = source->symbolEnd(index - 1);
            const int to = closingBody >= 0
                ? source->symbolEnd(closingBody)
                : source->symbols().at(endBrace).from;
            if (from <= to) {
                addSingleSpan(source, from, to, text, out, true);
            }
        }
        initializerSkipUntil = endBrace + 1;
    }
}
/*!
    Tells whether the `:` at @a colon of @a source ends a `case` or `default`
    label on its line.
*/
bool isCaseLabelColon(
        const FormatDocument *source,
        int colon)
{
    const int first = source->firstSymbolOfLine(source->symbolLine(colon));
    for (int k = first; k < colon; ++k) {
        const Token token = source->token(k);
        if (token == CASE || token == DEFAULT) {
            return true;
        }
    }
    return false;
}
/*!
    Tells whether the line that starts at @a token holds a class access label.
*/
bool isAccessLabelLine(
        const FormatDocument *source,
        int token)
{
    const int end = source->lastSymbolOfLine(source->symbolLine(token));
    for (int k = token; k <= end; ++k) {
        if (source->token(k) == COLON && source->isAccessLabel(k)) {
            return true;
        }
    }
    return false;
}
// ```
// // Before:
// member = fn(a,
//     b);
// // After:
// this->member = fn(a,
//           b);
// ```
// Records column deltas on wrapped continuation lines aligned after growth.
void recordShiftContinuations(
        const FormatDocument *document,
        const QList<LineShiftRecord > & growths,
        QHash<int, int > *pendingLineShift,
        const QHash<int, QByteArray > *indentOverrides)
{
    const int symbolEnd = document->symbols().size();
    QMap<int, QList<LineShiftRecord > > byLine;
    // Groups column growth records by source line before
    // scanning continuations.
    const int growthsCount = growths.size();
    for (int i = 0; i < growthsCount; ++i) {
        byLine[document->symbolLine(growths.at(i).index)].append(growths.at(i));
    }
    QMap<int, QList<LineShiftRecord > >::const_iterator it =
        byLine.constBegin();
    // Propagates each line's column deltas across its wrapped
    // continuation span.
    const auto byLineEnd = byLine.constEnd();
    for (; it != byLineEnd; ++it) {
        const int line = it.key();
        const QList<LineShiftRecord > & onLine = it.value();
        int endLine = line;
        int depth = 0;
        const bool startsQuestion = document->token(onLine.first().index)
                == QUESTION;
        // Finds the last line belonging to the expression that grew on `line`.
        for (int k = onLine.first().index; k < symbolEnd; ++k) {
            const Token token = document->token(k);
            depth += token == LPAREN || token == LBRACK ? 1 : 0;
            depth -= token == RPAREN || token == RBRACK ? 1 : 0;
            // Stops before outer `?` or `:` ternary branches
            // when not inside them.
            if (depth == 0
                && ! startsQuestion
                && (token == QUESTION
                    || token == COLON
                )
                && document->symbolLine(k) > line
            ) {
                endLine = document->symbolLine(k) - 1;
                break;
            }
            const bool ends = token == SEMIC
                || token == LBRACE
                || token == RBRACE;
            // Stops when exiting the enclosing paren depth or
            // reaching `;`/`{`/`}`.
            if (depth < 0 || (ends && depth == 0)) {
                endLine = document->symbolLine(k);
                break;
            }
        }
        // Adds `delta` for every shifted anchor sitting left of each
        // continuation indent.
        for (int other = line + 1; other <= endLine; ++other) {
            // Skips blank or comment-only lines without code tokens.
            if (document->firstSymbolOfLine(other) < 0) {
                continue;
            }
            const QByteArray indent = (indentOverrides
                && indentOverrides->contains(other))
                ? indentOverrides->value(other) : document->indentOf(other);
            int shift = 0;
            // Sums deltas from anchors whose column precedes `other`'s indent.
            const int onLineCount = onLine.size();
            for (int g = 0; g < onLineCount; ++g) {
                // Applies shift only when the continuation aligns
                // right of `column`.
                if (onLine.at(g).column < indent.size()) {
                    shift += onLine.at(g).delta;
                }
            }
            // Records non-zero net indentation shifts onto `pendingLineShift`.
            if (shift != 0) {
                (*pendingLineShift)[other] += shift;
            }
        }
    }
}
/*!
    Gives every statement line under `[Structure] target = any` the padding
    its recorded level asks for, before the rules that wrap the content use
    the line's indent as their base.
*/
int lineIndentLevel(
        const FormatDocument *source,
        int line)
{
    for (int depth = 0; depth < 64; ++depth) {
        const int head = source->firstSymbolOfLine(line);
        if (head < 0) {
            return 0;
        }
        // Resolves a `} else` line through the block that its `}` closes.
        if (source->token(head) != RBRACE) {
            return source->paddingLevel(head);
        }
        const int open = source->match(head);
        if (open < 0 || open >= head) {
            return source->paddingLevel(head);
        }
        line = source->symbolLine(open);
    }
    return 0;
}

/*!
    Gives every own-line comment that leads a statement under `[Structure]
    target = any` the padding of the statement it leads.
*/
static void collectCommentIndents(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolsCount = source->symbols().size();
    const int commentsCount = source->comments().size();
    for (int index = 0; index < commentsCount; ++index) {
        const FormatComment & comment = source->comments().at(index);
        // Leaves trailing comments, protected comments, and inline config on
        // their current columns.
        if (comment.trailing
            || source->isProtectedComment(index)
            || source->isInlineConfigComment(index)
            || source->isFormattingDisabled(comment.offset)
        ) {
            continue;
        }
        const int line = source->commentLine(index);
        const int endLine = source->commentEndLine(index);
        // Reindents line comments and single-line block comments.
        if (line != endLine) {
            continue;
        }
        const int lineOffset = source->lineStart(line);
        const QByteArray current = source->indentOf(line);
        // Requires the comment to start at the first non-blank column.
        if (comment.offset != lineOffset + current.size()
            || source->isDirectiveLine(line)
        ) {
            continue;
        }
        const int next = source->symbolAfter(
            comment.offset + comment.length
        );
        if (next >= symbolsCount) {
            continue;
        }
        const int nextLine = source->symbolLine(next);
        // Requires the following code token to start its own line.
        if (nextLine <= endLine
            || source->firstSymbolOfLine(nextLine) != next
            || source->isDirectiveLine(nextLine)
            || source->groupDepth(next) > 0
            || source->scopeOf(next) == FormatDocument::InitScope
        ) {
            continue;
        }
        const Token lead = source->token(next);
        const Token before = next > 0 ? source->token(next - 1) : NOTOKEN;
        const bool labelColon = before == COLON
            && (source->isAccessLabel(next - 1)
                || isCaseLabelColon(source, next - 1)
            );
        const bool startsStatement = before == SEMIC
            || before == LBRACE
            || before == RBRACE
            || labelColon;
        const bool statementLabel = lead == IDENTIFIER
            && source->token(next + 1) == COLON
            && source->symbolLine(next + 1) == nextLine;
        if ( ! startsStatement
            || statementLabel
            || (isLeadingOperator(lead) && ! labelColon)
            || lead == RPAREN
            || lead == RBRACK
            || lead == DOT
            || lead == ARROW
            || lead == QUESTION
            || lead == COLON
            || lead == COMMA
        ) {
            continue;
        }
        if ( ! codeTargetAnyAt(source, comment.offset)) {
            continue;
        }
        const QByteArray proper = source->configAt(
            comment.offset
        ).padding.repeated(qMax(0, source->paddingLevel(next)));
        if (proper == current) {
            continue;
        }
        addSingleSpan(
            source,
            lineOffset,
            lineOffset + current.size(),
            proper,
            out
        );
    }
}

void collectStatementIndents(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    for (int index = 0; index < symbolEnd; ++index) {
        const int line = source->symbolLine(index);
        if (source->firstSymbolOfLine(line) != index) {
            continue;
        }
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
        if (skips) {
            continue;
        }
        const int from = source->symbols().at(index).from;
        if ( ! codeTargetAnyAt(source, from)) {
            continue;
        }
        const QByteArray proper = source->configAt(
            from
        ).padding.repeated(qMax(
            0,
            braceLine ? braceLevel : source->paddingLevel(index)
        ));
        const QByteArray current = source->indentOf(line);
        if (current == proper) {
            continue;
        }
        const int lineStartOffset = source->lineStart(line);
        addSingleSpan(
            source,
            lineStartOffset,
            lineStartOffset + current.size(),
            proper,
            out
        );
    }
    collectCommentIndents(source, out);
}

