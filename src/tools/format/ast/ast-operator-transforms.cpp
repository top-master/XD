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
// a &&
//     b;
// // After:
// a
//     && b;
// ```
// Moves trailing operators and member accessors onto continuation lines.
void collectMoveOperators(
        const FormatDocument *source,
        bool moveOperators,
        bool joinMembers,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    // Exits early when neither operator movement nor member joining is enabled.
    if ( ! moveOperators && ! joinMembers) {
        return;
    }
    FormatScopeConditions conditions(source);
    // Scans interior tokens eligible to move to the next continuation line.
    for (int index = 1; index + 1 < symbolEnd; ++index) {
        const Token kind = source->token(index);
        const bool member = kind == DOT
            || kind == ARROW
            || kind == DOTSTAR
            || kind == ARROW_STAR;
        // Processes member operators or binary operators only when configured.
        if ( ! ((member && joinMembers) || ( ! member && moveOperators))) {
            continue;
        }
        SpanList group;
        const bool handled = layoutChainOperand(
            source,
            &conditions,
            index,
            &group
        )
            || joinsClosingLine(source, index, &group);
        // Commits chain-operand or closing-line rewrites when already matched.
        if (handled) {
            addAtomicGroup(source, group, out);
            continue;
        }
        // Moves trailing binary and ternary operators to lead
        // the following line.
        if (isLogicalOperator(kind)
            || kind == LTLT
            || kind == PLUS
            || kind == MINUS
            || kind == OR
            || kind == HAT
            || kind == EQEQ
            || kind == NE
            || kind == QUESTION
        ) {
            const int line = source->symbolLine(index);
            const int from = source->symbolEnd(index - 1);
            const int next = source->symbols().at(index + 1).from;
            // Checks the operator sits last on `line` before a clean line gap.
            if (source->lastSymbolOfLine(line) == index
                && ! source->isDirectiveLine(line)
                && source->symbolEndLine(index - 1) == line
                && source->token(index - 1) != OPERATOR
                && ! source->hasProtectedCommentBetween(
                    source->symbolEnd(index),
                    next
                )
                && ! source->spansDirective(from, next)
            ) {
                group.append(AstTransformState::SpanRewrite(
                    from,
                    source->symbolEnd(index),
                    QByteArray()
                ));
                group.append(
                    AstTransformState::SpanRewrite(
                        next,
                        next,
                        source->lexem(index) + ' '
                    )
                );
                addAtomicGroup(source, group, out);
            }
        }
    }
}

// ```
// // Before:
// result = a + b + c + d;
// // After:
// result = a
//     + b
//     + c
//     + d;
// ```
// Wraps overflowing top-level operator expressions onto continuation lines.
void collectWrapOperators(
        FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    FormatScopeConditions conditions(source);
    // Evaluates statements beginning at the first token of each source line.
    for (int index = 0; index < symbolEnd; ++index) {
        const int line = source->symbolLine(index);
        // Skips continuation tokens and preprocessor directive lines.
        if (source->firstSymbolOfLine(line) != index
            || source->isDirectiveLine(line)
        ) {
            continue;
        }
        const int limit = wrapMaxAt(source, source->lineStart(line));
        int last = -1;
        // Ignores lines that do not start a complete simple statement.
        const int first = findWholeStatement(source, line, &last);
        if (first < 0) {
            continue;
        }
        // Leaves already-short untargeted statements untouched
        // within `wrapColumn`.
        if ( ! codeTargetAnyAt(source, source->lineStart(line))) {
            const int endLine = source->symbolEndLine(last);
            int current = line;
            // Verifies every existing statement line stays within `wrapColumn`.
            while (current <= endLine
                && textWidth(source->codeLineText(current))
                    <= wrapColumn(source, source->lineStart(current))
            ) {
                ++current;
            }
            // Skips formatting when no existing line exceeds `wrapColumn`.
            if (current > endLine) {
                continue;
            }
        }
        const QByteArray indent = source->indentOf(line);
        FormatExpressionLayout layout(
            source,
            &conditions,
            textWidth(indent)
        );
        // Skips expressions fitting `limit` or lacking an outer operator chain.
        if (textWidth(indent + layout.oneLine(first, last)) <= limit
            || ! layout.hasOuterChain(first, last - 1)
        ) {
            continue;
        }
        const QByteArray laidOut = layout.layout(
            first,
            last - 1,
            textWidth(indent),
            1
        );
        const int from = source->symbols().at(first).from;
        const int length = source->symbolEnd(last - 1) - from;
        // Skips span emission when layout output already matches `source`.
        if (laidOut == source->codeSlice(from, from + length)) {
            continue;
        }
        const SpanList before = *out;
        addSingleSpan(source, from, from + length, laidOut, out, true);
        // Requests manual regrouping when operator layout
        // wrapped ungrouped items.
        if (out->size() > before.size() && layout.brokeUngrouped()) {
            source->request(
                from,
                "operator-wrap",
                QString(QLL("the tool broke this expression at its operators "
                    "by width alone; regroup its lines so that the "
                    "operands that belong together (a key and its "
                    "value, a format and its arguments) share one, "
                    "each line within %1 columns and led by its "
                    "operator")).arg(limit),
                1,
                limit
            );
        }
    }
}

/// Lays out a ternary `?` or `:` branch via expression layout when keeping it
/// inline on `branchIndent` overflows `limit`.
static QByteArray formatTernaryBranch(
        const FormatDocument *source,
        FormatScopeConditions *conditions,
        int branchFirst,
        int branchLast,
        int branchIndent,
        int trailing,
        int limit)
{
    // Skips empty branches such as GNU omitted middle operands.
    if (branchLast < branchFirst) {
        return QByteArray();
    }
    FormatExpressionLayout exprLayout(
        source,
        conditions,
        branchIndent
    );
    const QByteArray plain = exprLayout.oneLine(branchFirst, branchLast);
    // Leaves the branch flat when `branchIndent` + `? ` / `: ` fits `limit`.
    if (branchIndent + 2 + textWidth(plain) + trailing <= limit) {
        return QByteArray();
    }
    return exprLayout.layout(
        branchFirst,
        branchLast,
        branchIndent + 2,
        trailing
    );
}

// ```
// // Before:
// v = cond ? longTrueValue : longFalseValue;
// // After:
// v = cond
//     ? longTrueValue
//     : longFalseValue;
// ```
// Wraps overflowing and nested ternary expressions onto continuation lines.
void collectWrapTernaries(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    FormatScopeConditions conditions(source);
    const FormatConditionLayout layout(
        source,
        &conditions
    );
    // Scans line-leading tokens for single-line or chained ternary statements.
    for (int index = 0; index < symbolEnd; ++index) {
        const int line = source->symbolLine(index);
        // Skips non-line-leading tokens and preprocessor directive lines.
        if (source->firstSymbolOfLine(line) != index
            || source->isDirectiveLine(line)
        ) {
            continue;
        }
        const int first = index;
        const int last = source->lastSymbolOfLine(line);
        // Indents already-split `?` and `:` ternary lines cleanly first.
        if (first >= 0
            && (first == 0
                || source->token(first - 1) == SEMIC
                || source->token(first - 1) == LBRACE
                || source->token(first - 1) == RBRACE
                || source->token(first - 1) == COLON
            )
            && source->token(first) != IF
            && source->token(first) != WHILE
            && source->token(first) != FOR
            && source->token(first) != SWITCH
            && source->token(first) != DO
            && source->token(first) != ELSE
            && source->token(first) != CASE
        ) {
            const int end = statementEnd(source, first);
            int question = -1;
            int colon = -1;
            // Lays out anew a ternary whose `?` and `:` line-join left on
            // one overflowing line after a wrapped condition.
            if (end > last
                && source->token(end) == SEMIC
                && findTernary(source, first, end - 1, &question, &colon)
                && source->symbolLine(question) > line
                && source->symbolLine(question) == source->symbolLine(colon)
                && ! source->hasProtectedCommentBetween(
                    source->symbols().at(first).from,
                    source->symbolEnd(end)
                )
                && ! source->spansDirective(
                    source->symbols().at(first).from,
                    source->symbolEnd(end)
                )
                && textWidth(source->codeLineText(source->symbolLine(question)))
                    > wrapMaxAt(
                        source,
                        source->lineStart(source->symbolLine(question))
                    )
                && codeTargetAnyAt(
                    source,
                    source->symbols().at(first).from
                )
            ) {
                const int indent = textWidth(source->indentOf(line));
                FormatExpressionLayout exprLayout(
                    source,
                    &conditions,
                    indent
                );
                const QByteArray laid = exprLayout.layout(
                    first,
                    end - 1,
                    indent,
                    1
                );
                const int from = source->symbols().at(first).from;
                const int to = source->symbols().at(end).from;
                if (laid != source->codeSlice(from, to)) {
                    addSingleSpan(source, from, to, laid, out, true);
                }
                continue;
            }
            // Normalizes indentation before `?` and `:` across split ternaries,
            // breaks a `?` that line-join put back on the head's line, and
            // gives each branch a line when `joinTernary` is off.
            if (end > last
                && findTernary(source, first, end - 1, &question, &colon)
                && ! source->hasProtectedCommentBetween(
                    source->symbols().at(first).from,
                    source->symbolEnd(end)
                )
                && ! source->spansDirective(
                    source->symbols().at(first).from,
                    source->symbolEnd(end)
                )
                && ((source->symbolLine(question) == line
                        && source->symbolLine(colon) == line
                        && textWidth(source->codeLineText(line))
                            > wrapMaxAt(source, source->lineStart(line))
                    )
                    || (source->symbolLine(question) > line
                        && source->symbolLine(question)
                            < source->symbolLine(colon)
                    )
                    || (source->symbolLine(question)
                            == source->symbolLine(colon)
                        && ! joinTernaryAt(
                            source,
                            source->symbols().at(first).from
                        )
                    )
                )
            ) {
                // A ternary starts at the step of the comparison that holds
                // it. See the Ternary section of `docs/padding.md`.
                QByteArray pad = source->indentOf(line) + "    ";
                if (textWidth(pad) < 2 * continuationIndent(0)) {
                    pad = QByteArray(2 * continuationIndent(0), ' ');
                }
                const int endOfLine = source->lineEnd(line);
                const QByteArray newline =
                    source->text().mid(endOfLine - 1, 1) == "\r"
                    ? "\r\n" : "\n";
                const QByteArray gap = newline + pad;
                const int beforeQuestion = source->symbolEnd(question - 1);
                const int questionFrom = source->symbols().at(question).from;
                const int beforeColon = source->symbolEnd(colon - 1);
                const int colonFrom = source->symbols().at(colon).from;
                const int limit = wrapMaxAt(
                    source,
                    source->lineStart(line)
                );
                const int branchIndent = textWidth(pad);
                // Rewrites the newline and padding before `?`
                // and `:` if needed.
                const int sepStart[2] = {beforeQuestion, beforeColon};
                const int sepEnd[2] = {questionFrom, colonFrom};
                // Checks both ternary separator tokens (`?` and `:`).
                for (int s = 0; s < 2; ++s) {
                    // Emits gap rewrite when separator spacing changed.
                    if (source->codeSlice(sepStart[s], sepEnd[s]) != gap) {
                        addSingleSpan(
                            source,
                            sepStart[s],
                            sepEnd[s],
                            gap,
                            out,
                            true
                        );
                    }
                }
                // Wraps overflowing single-line `?` or
                // non-ternary `:` branches.
                int unusedQ = -1;
                int unusedC = -1;
                const int branchFirst[2] = {question + 1, colon + 1};
                const int branchLast[2] = {colon - 1, end - 1};
                const int branchOp[2] = {question, colon};
                // Evaluates `?` (0) and `:` (1) branches for inline overflow.
                for (int b = 0; b < 2; ++b) {
                    // Skips empty, multi-line, or chained-ternary `:` branches.
                    if (branchFirst[b] > branchLast[b]
                        || source->symbolEndLine(branchLast[b])
                            != source->symbolLine(branchOp[b])
                        || (b == 1
                            && findTernary(
                                source,
                                branchFirst[1],
                                branchLast[1],
                                &unusedQ,
                                &unusedC
                            )
                        )
                    ) {
                        continue;
                    }
                    const QByteArray wrapped = formatTernaryBranch(
                        source,
                        &conditions,
                        branchFirst[b],
                        branchLast[b],
                        branchIndent,
                        b,
                        limit
                    );
                    const int from = source->symbols().at(branchFirst[b]).from;
                    const int to = source->symbolEnd(branchLast[b]);
                    // Emits rewrite when expression layout wrapped the branch.
                    if ( ! wrapped.isEmpty()
                        && source->codeSlice(from, to) != wrapped
                    ) {
                        addSingleSpan(
                            source,
                            from,
                            to,
                            wrapped,
                            out,
                            true
                        );
                    }
                }
                continue;
            }
        }
        // Limits unsplit ternary wrapping to `;`-ended lines that overflow
        // `wrapMax`, or that `wrapTernaryAt`, `wrapTernaryCondition` or
        // `joinTernary` asks to break.
        if (last <= first || source->token(last) != SEMIC) {
            continue;
        }
        const Token before = first > 0 ? source->token(first - 1) : SEMIC;
        // Requires `first` to sit immediately after a statement boundary.
        if (before != SEMIC
            && before != LBRACE
            && before != RBRACE
            && before != COLON
        ) {
            continue;
        }
        const Token startToken = source->token(first);
        // Excludes control headers and case labels from
        // ternary expression wrap.
        if (isControlKeyword(startToken)
            || startToken == DO
            || startToken == ELSE
            || startToken == CASE
            || startToken == RBRACE
        ) {
            continue;
        }
        const int ternaryLineStart = source->lineStart(line);
        const int ternaryWidth = textWidth(source->codeLineText(line));
        const FormatFileConfig &ternaryConfig = source->configAt(
            ternaryLineStart
        );
        if ( ! ternaryConfig.wrapTernaryCondition
            && ternaryWidth <= wrapMaxAt(source, ternaryLineStart)
            && joinTernaryAt(source, ternaryLineStart)
            && ternaryWidth <= wrapTernaryAt(source, ternaryLineStart)
        ) {
            continue;
        }
        bool isPlain = ! source->hasProtectedCommentBetween(
            source->symbols().at(first).from,
            source->symbolEnd(last)
        );
        // Ensures the line holds one plain statement without extra `;` or `}`.
        for (int k = first; k < last && isPlain; ++k) {
            const Token token = source->token(k);
            // Jumps over balanced inner brackets while validating the span.
            if ((token == LPAREN
                    || token == LBRACK
                    || token == LBRACE
                )
                && source->match(k) > k
            ) {
                k = source->match(k);
                continue;
            }
            isPlain = token != SEMIC && token != RBRACE;
        }
        int question = -1;
        int colon = -1;
        // Requires a plain line containing a top-level `? :` operator pair.
        if ( ! isPlain
            || ! findTernary(source, first, last - 1, &question, &colon)
        ) {
            continue;
        }
        const int indent = source->indentOf(line).size();
        int nestedQuestion = -1;
        int nestedColon = -1;
        // Formats chained ternary cascades first via `layoutTernaryChain()`.
        if (findTernary(
            source,
            colon + 1,
            last - 1,
            &nestedQuestion,
            &nestedColon
        )) {
            FormatExpressionLayout exprLayout(
                source,
                &conditions,
                indent
            );
            const QByteArray chained = exprLayout.layoutTernaryChain(
                first,
                last - 1,
                indent,
                1
            );
            // Emits chained ternary output when
            // `layoutTernaryChain` handled it.
            if ( ! chained.isEmpty()) {
                const int from = source->symbols().at(first).from;
                addSingleSpan(
                    source,
                    from,
                    source->symbols().at(last).from,
                    chained,
                    out,
                    true
                );
                continue;
            }
        }
        // A logical operator after the `:` joins the chain around the ternary,
        // hence the ternary and its condition wrap without it.
        int outerOperator = -1;
        for (int k = colon + 1; k < last; ++k) {
            const Token token = source->token(k);
            const int close = source->match(k);
            if ((token == LPAREN
                    || token == LBRACK
                    || token == LBRACE
                )
                && close > k
            ) {
                k = close;
            } else if ((isLogicalOperator(token))
                && source->token(k + 1) == LPAREN
            ) {
                outerOperator = k;
                break;
            }
        }
        if (outerOperator >= 0) {
            FormatExpressionLayout exprLayout(
                source,
                &conditions,
                indent
            );
            const QByteArray laid = exprLayout.layout(
                first,
                last - 1,
                indent,
                1
            );
            addSingleSpan(
                source,
                source->symbols().at(first).from,
                source->symbols().at(last).from,
                laid,
                out,
                true
            );
            continue;
        }
        // A ternary is a part of the comparison that holds it, hence its
        // lines start one step past the comparison's own step.
        // See the Ternary section of `docs/padding.md`.
        const int ternaryIndent = qMax(indent, continuationIndent(0));
        const int ternaryOffset = source->symbols().at(first).from;
        const FormatFileConfig &fileConfig = source->configAt(ternaryOffset);
        QList<QByteArray > lines = ternaryLines(
            sourceText(source, first, question - 1),
            sourceText(source, question, colon - 1),
            sourceText(source, colon, last - 1),
            ternaryIndent,
            ternaryIndent,
            1,
            wrapTernaryAt(source, ternaryOffset),
            fileConfig.wrapTernaryCondition,
            joinTernaryAt(source, ternaryOffset)
        );
        // Skips rewriting when `ternaryLines()` leaves the expression inline.
        if (lines.size() < 2) {
            continue;
        }
        const QByteArray originalHead = sourceText(
            source,
            first,
            question - 1
        );
        QList<QByteArray > head = lines.first() == originalHead
            ? layout.layoutHead(first, question - 1, indent)
            : QList<QByteArray >() << lines.first();
        // A condition that breaks over lines gives the branches their line,
        // even when the condition and `?` fit on one line.
        if (lines.first() != originalHead) {
            const QList<QByteArray > splitHead = layout.layoutHead(
                first,
                question - 1,
                indent
            );
            if (splitHead.size() > 1) {
                head = splitHead;
                lines = QList<QByteArray >()
                    << originalHead
                    << continuationPad(ternaryIndent)
                        + sourceText(source, question, colon - 1)
                        + ' '
                        + sourceText(source, colon, last - 1);
            }
        }
        QByteArray text;
        // Joins formatted head lines onto the opening output buffer `text`.
        const int headCount = head.size();
        for (int l = 0; l < headCount; ++l) {
            text += (l > 0 ? "\n" : "") + head.at(l);
        }
        // Formats remaining `?` and `:` branch lines and any
        // nested final branch.
        const int linesCount = lines.size();
        for (int l = 1; l < linesCount; ++l) {
            int nestedQuestion = -1;
            int nestedColon = -1;
            // Formats an embedded nested ternary inside the final `:` branch.
            if (l == lines.size() - 1
                && findTernary(
                    source,
                    colon + 1,
                    last - 1,
                    &nestedQuestion,
                    &nestedColon
                )
            ) {
                const QByteArray pad = continuationPad(indent);
                const bool sharesBranch = lines.at(l).trimmed().startsWith('?');
                const int nestedIndent = indent + (sharesBranch
                    ? continuationIndent(0) : 0);
                const QList<QByteArray > nestedHead = layout.layoutHead(
                    colon + 1,
                    nestedQuestion - 1,
                    nestedIndent
                );
                QByteArray prefix = pad;
                // Preserves inline `? trueVal` ahead of the nested `:`.
                if (sharesBranch) {
                    prefix += sourceText(source, question, colon - 1) + " ";
                }
                prefix += ": ";
                text += "\n" + prefix + nestedHead.first();
                // Appends wrapped lines of `nestedHead` beyond its first line.
                const int nestedHeadCount = nestedHead.size();
                for (int part = 1; part < nestedHeadCount; ++part) {
                    text += "\n" + nestedHead.at(part);
                }
                const QByteArray middle = sourceText(
                    source,
                    nestedQuestion,
                    nestedColon - 1
                );
                const QByteArray tail = sourceText(
                    source,
                    nestedColon,
                    last - 1
                );
                const int limit = wrapMaxAt(
                    source,
                    source->lineStart(line)
                );
                const QByteArray nestedPad = continuationPad(indent, 2);
                // Breaks nested `?` and `:` according to
                // wrapped head and width.
                if (nestedHead.size() > 1) {
                    text += "\n" + nestedPad + middle + "\n" + nestedPad + tail;
                } else if (textWidth(
                        prefix + nestedHead.first() + " " + middle + " " + tail
                    ) + 1
                        > limit
                ) {
                    // Keeps `? m : t` on one line if padded width fits `limit`.
                    const QByteArray oneBranch = nestedPad
                        + middle
                        + " "
                        + tail;
                    // Emits one combined branch line or
                    // separate `?` / `:` lines.
                    if (textWidth(oneBranch) + 1 <= limit) {
                        text += "\n" + oneBranch;
                    } else {
                        // Splits `?` and `:` branches when
                        // combined line overflows.
                        text += "\n"
                            + nestedPad
                            + middle
                            + "\n"
                            + nestedPad
                            + tail;
                    }
                } else {
                    // Appends short nested `? middle : tail` inline after head.
                    text += " " + middle + " " + tail;
                }
            } else {
                const int limit = wrapMaxAt(
                    source,
                    source->lineStart(line)
                );
                const int branchIndent = textWidth(
                    continuationPad(ternaryIndent)
                );
                QByteArray wrapped;
                const bool isQuestionBranch = l == 1 && lines.size() == 3;
                const bool isColonBranch = l == lines.size() - 1
                    && lines.size() == 3;
                // Wraps overflowing `?` or `:` branches cleanly across lines.
                if (isQuestionBranch) {
                    wrapped = formatTernaryBranch(
                        source,
                        &conditions,
                        question + 1,
                        colon - 1,
                        branchIndent,
                        0,
                        limit
                    );
                } else if (isColonBranch) {
                    wrapped = formatTernaryBranch(
                        source,
                        &conditions,
                        colon + 1,
                        last - 1,
                        branchIndent,
                        1,
                        limit
                    );
                }
                // Uses wrapped branch layout when inline branch overflowed.
                if ( ! wrapped.isEmpty()) {
                    text += "\n"
                        + continuationPad(ternaryIndent)
                        + (isQuestionBranch ? "? " : ": ")
                        + wrapped;
                } else {
                    // Appends regular pre-formatted ternary line unchanged.
                    text += "\n" + lines.at(l);
                }
            }
        }
        const int from = source->symbols().at(first).from;
        addSingleSpan(
            source,
            from,
            source->symbols().at(last).from,
            text,
            out,
            true
        );
    }
}
