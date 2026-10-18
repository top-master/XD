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
// if (alpha && beta && gamma && delta) {
// // After:
// if (alpha
//     && beta
//     && gamma
//     && delta) {
// ```
// Wraps `if` and `while` conditions onto continuation lines at operators.
void collectWrapConditions(
        FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    int conditionSkipUntil = 0;
    FormatScopeConditions conditions(source);
    const FormatConditionLayout layout(
        source,
        &conditions
    );
    // Scans `if (` and `while (` control headers sequentially across tokens.
    for (int i = 0; i < symbolEnd; ++i) {
        // Skips nested conditions already rewritten inside an outer header.
        if (i < conditionSkipUntil) {
            continue;
        }
        const Token token = source->token(i);
        // Accepts only `if (` and `while (` opening parentheses.
        if ((token != IF
                && token != WHILE
            )
            || source->token(i + 1) != LPAREN
        ) {
            continue;
        }
        const int open = i + 1;
        const int close = source->match(open);
        const int line = source->symbolLine(i);
        const FormatFileConfig & fileConfig = source->configAt(
            source->symbols().at(i).from
        );
        // Skips directive conditions and headers containing protected comments.
        if (close <= open
            || source->isDirectiveLine(line)
            || source->hasProtectedCommentBetween(
                source->symbols().at(open).from,
                source->symbolEnd(close)
            )
        ) {
            continue;
        }
        int effOpen = open;
        int effClose = close;
        QList<int > operators = layout.operators(effOpen, effClose);
        // Unwraps outer grouping parens when top-level operators are wrapped.
        if (operators.isEmpty()) {
            unwrapConditionGroup(source, layout, &effOpen, &effClose);
            operators = layout.operators(effOpen, effClose);
        }
        // Formats plain single-term conditions without `&&`/`||` operators.
        if (operators.isEmpty()) {
            const bool isLong = source->symbolEndLine(close) == line
                && textWidth(source->codeLineText(line))
                        > wrapMaxAt(source, source->lineStart(line));
            const QByteArray text = isLong ? layout.layoutPlain(open, close)
                                           : QByteArray();
            // Emits `layoutPlain()` output if an overflowing condition wraps.
            if ( ! text.isEmpty()) {
                const int from = source->symbols().at(open).from;
                int to = source->symbolEnd(close);
                QByteArray replaced = text;
                // Preserves inline ` {` attachment on the
                // rewritten closer line.
                if (source->token(close + 1) == LBRACE
                    && source->symbolLine(close + 1)
                        == source->symbolEndLine(close)
                ) {
                    to = source->symbolEnd(close + 1);
                    replaced += " {";
                }
                addSingleSpan(source, from, to, replaced, out, true);
            }
            conditionSkipUntil = close + 1;
            continue;
        }
        // Leaves condition untouched when operand count stays below threshold.
        if ( ! fileConfig.wrapConditionsOverCondition.isEmpty()
            && ! conditions.conditionsOver(open, operators.size() + 1)
        ) {
            conditionSkipUntil = close + 1;
            continue;
        }
        const int endLine = source->symbolEndLine(close);
        // Checks whether single-line conditions fit or split ones stay valid.
        if (endLine == line) {
            // Leaves single-line conditions alone within `wrapColumn`.
            if (textWidth(source->codeLineText(line))
                    <= wrapColumn(source, source->symbols().at(i).from)
            ) {
                continue;
            }
        } else if ( ! isConditionSplitTooLong(source, layout, open, close)
            && ! hasMisplacedLines(
                source,
                open,
                close,
                source->indentOf(line).size()
            )
            && ! (codeTargetAnyAt(source, source->symbols().at(i).from)
                && ! layout.forcedOperators(effOpen, effClose).isEmpty()
            )
        ) {
            // Skips valid multi-line conditions without
            // misplaced continuations.
            continue;
        } else if (source->agentMode()) {
            // Delegates long multi-line condition regrouping in agent mode.
            const int limit = wrapMaxAt(source, source->lineStart(line));
            source->request(
                source->symbols().at(i).from,
                "condition-wrap",
                QString(QLL("this condition has a line past %1 columns; "
                    "regroup its lines so that the operands that "
                    "belong together share one, each line within %1 "
                    "columns and led by its && or ||")).arg(limit),
                endLine - line + 1,
                limit
            );
            conditionSkipUntil = close + 1;
            continue;
        }
        bool hasBrace = false;
        // Avoids rewriting condition headers that contain inline `{...}`.
        for (int k = open + 1; k < close && ! hasBrace; ++k) {
            hasBrace = source->token(k) == LBRACE;
        }
        // Skips headers with embedded braced initializers or lambdas.
        if (hasBrace) {
            continue;
        }
        const int indent = source->indentOf(line).size();
        const int column = source->symbols().at(open).from
            - source->lineStart(line);
        const int from = source->symbols().at(open).from;
        int to = source->symbolEnd(close);
        QByteArray replaced = layout.layoutCondition(
            open,
            close,
            indent,
            column
        );
        // Preserves same-line ` {` attachment after the closing parenthesis.
        if (source->token(close + 1) == LBRACE
            && source->symbolLine(close + 1) == source->symbolEndLine(close)
        ) {
            to = source->symbolEnd(close + 1);
            replaced += " {";
        }
        addSingleSpan(source, from, to, replaced, out, true);
        conditionSkipUntil = close + 1;
    }
}

// ```
// // Before (`compact = always`):
// if (a
//     && (b
//         || c)
// ) {
// // After:
// if (a
//     && (b
//         || c)) {
// ```
//
// ```
// // Before (`compact = never`):
// if (a
//     && (b
//         || c)) {
// // After:
// if (a
//     && (b
//         || c)
// ) {
// ```
// Places closing `) {` of multi-line control headers per `compact` policy.
void collectCloseConditions(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    // Scans `if`, `while`, `for`, and `switch` multi-line control headers.
    for (int index = 0; index < symbolEnd; ++index) {
        const Token tok = source->token(index);
        // Filters to control keywords followed by `(` outside directives.
        if ((tok != IF
                && tok != WHILE
                && tok != FOR
                && tok != SWITCH
            )
            || source->token(index + 1) != LPAREN
            || source->isDirectiveLine(source->symbolLine(index))
        ) {
            continue;
        }
        const int close = source->match(index + 1);
        // Requires a multi-line braced header closing cleanly outside macros.
        if (close <= index
            || source->token(close + 1) != LBRACE
            || source->symbolLine(close) == source->symbolLine(index)
            || source->spansDirective(
                source->symbols().at(index).from,
                source->symbolEnd(close + 1)
            )
        ) {
            continue;
        }
        const int start = source->symbols().at(index).from;
        const int headLine = source->symbolLine(index);
        const QByteArray indent = source->indentOf(headLine);
        const int last = close - 1;
        const int closeLine = source->symbolLine(close);
        const Token lastToken = source->token(last);
        bool hugsGroup = false;
        // Checks whether outer `)` hugs inner closers under `compact = always`.
        if ((lastToken == RPAREN
                || lastToken == RBRACK
            )
            && source->indentOf(closeLine) == indent
            && compactAlwaysAt(source, start)
        ) {
            const int lastLine = source->symbolEndLine(last);
            const int groupFirst = source->firstSymbolOfLine(lastLine);
            // Hugs outer `)` when inner closers already closed on `headLine`.
            if (groupFirst >= index + 1
                && (lastLine == closeLine
                    || source->indentOf(lastLine) == indent
                )
            ) {
                hugsGroup = true;
                // Verifies every token on `groupFirst..last` is a closer.
                for (int s = groupFirst; s <= last && hugsGroup; ++s) {
                    const Token t = source->token(s);
                    const int openMatch = source->match(s);
                    hugsGroup = (t == RPAREN
                            || t == RBRACK
                        )
                        && openMatch >= 0
                        && source->symbolLine(openMatch) == headLine;
                }
            }
        }
        bool eligible = true;
        // Joins `)` inline when hugging or drops `)` onto its own line.
        if (hugsGroup || source->symbolEndLine(last) == closeLine) {
            eligible = isSameLineGap(source, last, close);
            // Updates the gap before `)` when no comment sits
            // between `last..close`.
            if (eligible) {
                const int from = source->symbolEnd(last);
                const int to = source->symbols().at(close).from;
                const QByteArray gap = hugsGroup ? QByteArray() : "\n" + indent;
                // Emits rewrite only when the gap bytes actually change.
                if (source->codeSlice(from, to) != gap) {
                    addSingleSpan(source, from, to, gap, out, true);
                }
            }
        } else if (source->indentOf(closeLine) != indent) {
            // Re-indents standalone `) {` closing line to
            // match header `indent`.
            const int from = source->lineStart(closeLine);
            addSingleSpan(
                source,
                from,
                from + source->indentOf(closeLine).size(),
                indent,
                out
            );
        }
        // Ensures a single space between `)` and `{` outside
        // comments or directives.
        if (eligible) {
            const int from = source->symbolEnd(close);
            const int to = source->symbols().at(close + 1).from;
            // Rewrites `)   {` or `){` to `) {` when safe to edit.
            if (source->codeSlice(from, to) != " "
                && ! source->hasProtectedCommentBetween(from, to)
                && ! source->spansDirective(from, to)
            ) {
                addSingleSpan(source, from, to, " ", out, true);
            }
        }
    }
}
