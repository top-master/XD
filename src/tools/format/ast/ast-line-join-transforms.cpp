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

/// Counts same-line closing brackets plus `;`, `,`, or ` {` after `close`.
int closingTrailingWidth(
        const FormatDocument *source,
        int close)
{
    const int symbolEnd = source->symbols().size();
    const int line = source->symbolEndLine(close);
    int k = close + 1;
    // Steps past consecutive `)` or `]` closers staying on `line`.
    while (k < symbolEnd
        && source->symbolLine(k) == line
        && (source->token(k) == RPAREN
            || source->token(k) == RBRACK
        )
    ) {
        ++k;
    }
    int width = k - (close + 1);
    // Adds trailing `;`, `,`, or ` {` sitting on the same closing line.
    if (k < symbolEnd && source->symbolLine(k) == line) {
        const Token after = source->token(k);
        width += after == LBRACE ? 2
                                 : (after == SEMIC || after == COMMA ? 1 : 0);
    }
    return width;
}

/*!
    Lists the `.` and `->` operators of the member chain from @a first up to
    @a last of @a source that sit outside its brackets.
*/
QList<int > memberChainOperators(
        const FormatDocument *source,
        int first,
        int last)
{
    QList<int > operators;
    // Walks the chain, jumping over the brackets of its calls and indexes.
    for (int i = first; i <= last; ++i) {
        const Token token = source->token(i);
        // Skips a call, index, or initializer list of a member.
        if ((token == LPAREN
                || token == LBRACK
                || token == LBRACE
            )
            && source->match(i) > i
        ) {
            i = source->match(i);
            continue;
        }
        if (token == DOT || token == ARROW) {
            operators << i;
        }
    }
    return operators;
}

/*!
    Builds the first token of the operand that ends at @a end of @a source,
    walking back over its calls, indexes, and the member accesses before it.
*/
int memberOperandStart(
        const FormatDocument *source,
        int end)
{
    int start = end;
    for (;;) {
        const Token token = source->token(start);
        // A closing bracket ends the operand its opener begins.
        if ((isClosingBracket(token))
            && start > 0
            && source->match(start) >= 0
        ) {
            const int open = source->match(start);
            const Token callee = open > 0 ? source->token(open - 1) : NOTOKEN;
            // Keeps the name that a call is made on with its `(`.
            if (callee == IDENTIFIER
                || callee == THIS
                || callee == RPAREN
                || callee == RBRACK
                || callee == RANGLE
                || callee == GTGT
            ) {
                start = open - 1;
                continue;
            }
            start = open;
        }
        // Steps before a `.` or `->` that qualified the operand.
        if (start > 1
            && (source->token(start - 1) == DOT
                || source->token(start - 1) == ARROW
            )
        ) {
            start -= 2;
            continue;
        }
        return start;
    }
}

/*!
    Builds the last token of the member chain that starts at the `.` or `->`
    at @a member of @a source, before @a statementLast.
*/
int memberChainEnd(
        const FormatDocument *source,
        int member,
        int statementLast)
{
    int end = member;
    for (;;) {
        int k = end + 1;
        // Steps past the member's name, which a destructor may prefix.
        if (k <= statementLast && source->token(k) == TILDE) {
            ++k;
        }
        if (k >= statementLast) {
            return statementLast;
        }
        ++k;
        // Steps past the template arguments, call, or index of the member.
        while (k <= statementLast
            && (source->token(k) == LPAREN
                || source->token(k) == LBRACK
            )
            && source->match(k) > k
        ) {
            k = source->match(k) + 1;
        }
        if (k <= statementLast
            && (source->token(k) == DOT
                || source->token(k) == ARROW
            )
        ) {
            end = k;
            continue;
        }
        return k - 1;
    }
}

/*!
    Tells whether the break of a line inside the brackets @a brackets of
    @a source lies in the receiver, the first segment, of a member chain
    that @a conditions says not to join. A chain of several members counts
    only. @a limit is the token that ends the statement.
*/
static bool insideKeptChain(
        const FormatDocument *source,
        FormatScopeConditions *conditions,
        const QList<int > & brackets,
        int limit)
{
    // Checks the innermost brackets first, then the ones around them.
    const int bracketsCount = brackets.size();
    for (int b = bracketsCount - 1; b >= 0; --b) {
        const int open = brackets.at(b);
        const Token opener = source->token(open);
        int member = -1;
        // Takes the member operator of a call such as `object->find(...)`.
        if (opener == LPAREN
            && open >= 2
            && (source->token(open - 2) == DOT
                || source->token(open - 2) == ARROW
            )
        ) {
            member = open - 2;
        }
        // Takes the member operator after a group, such as `(a + b).name`.
        const int close = source->match(open);
        if (member < 0
            && close > open
            && close + 1 <= limit
            && (source->token(close + 1) == DOT
                || source->token(close + 1) == ARROW
            )
        ) {
            member = close + 1;
        }
        if (member < 0) {
            continue;
        }
        const int first = memberOperandStart(source, member - 1);
        const int last = memberChainEnd(source, member, limit);
        const QList<int > operators = memberChainOperators(
            source,
            first,
            last
        );
        // The receiver, the chain's first segment, runs up to the member after
        // its operator; only it decides the chain's shape, and only a chain of
        // several members has one. The arguments of a later member may still
        // join, and the wrapping rules break them again where they do not fit.
        if (operators.size() < 2
            || close > operators.at(1)
        ) {
            continue;
        }
        if ( ! conditions->joinsChain(first, last, operators)) {
            return true;
        }
    }
    return false;
}

// ```
// // Before:
// int x = foo(
//     a,
//     b);
// // After:
// int x = foo(a, b);
// ```
// Joins unnecessarily wrapped multi-line expressions prior to wrapping passes.
/*!
    Counts the operands of the condition whose `(` is at @a open of
    @a document: one more than the `&&` and `||` it holds at its own level.
*/
static int conditionOperands(
        const FormatDocument *document,
        int open)
{
    const int close = document->match(open);
    int depth = 0;
    int operands = 1;
    // Walks the condition for the logical operators of its own level.
    for (int k = open + 1; k < close; ++k) {
        const Token token = document->token(k);
        if (token == LPAREN || token == LBRACK || token == LBRACE) {
            ++depth;
        } else if (isClosingBracket(token)) {
            --depth;
        } else if (depth == 0 && (isLogicalOperator(token))) {
            ++operands;
        }
    }
    return operands;
}

/*!
    Tells whether any open parenthesized group in @a brackets of @a source
    is a macro-like call holding a top-level `;`, such as `QT_CATCHES`.
*/
static bool insideStatementMacro(
        const FormatDocument *source,
        const QList<int > & brackets)
{
    const int bracketsCount = brackets.size();
    for (int b = bracketsCount - 1; b >= 0; --b) {
        const int open = brackets.at(b);
        if (source->token(open) != LPAREN) {
            continue;
        }
        const int close = source->match(open);
        const Token beforeOpen = open > 0 ? source->token(open - 1) : NOTOKEN;
        if (close <= open
            || (beforeOpen != IDENTIFIER
                && beforeOpen != RPAREN
                && beforeOpen != RANGLE
                && beforeOpen != GTGT
            )
        ) {
            continue;
        }
        int depth = 0;
        for (int k = open + 1; k < close; ++k) {
            const Token token = source->token(k);
            if (token == LPAREN || token == LBRACK || token == LBRACE) {
                ++depth;
            } else if (isClosingBracket(token)) {
                if (depth > 0) {
                    --depth;
                }
            } else if (depth == 0 && token == SEMIC) {
                return true;
            }
        }
    }
    return false;
}

/*!
    Finds the index of the `?` at its own level in the statement from
    @a first up to @a last of @a document, or -1 when the statement holds
    no ternary. A ternary wraps each of its parts when the statement cannot
    fit on one line.
*/
static int hasTernary(
        const FormatDocument *document,
        int first,
        int last)
{
    int depth = 0;
    // Walks the statement for a `?` at its own level.
    for (int k = first; k <= last; ++k) {
        const Token token = document->token(k);
        if (token == LPAREN || token == LBRACK || token == LBRACE) {
            ++depth;
        } else if (isClosingBracket(token)) {
            --depth;
        } else if (depth == 0 && token == QUESTION) {
            return k;
        }
    }
    return -1;
}

/*!
    Collects the switch case bodies whose style differs from the majority of
    their switch under target any, and answers which case colons still join
    their body onto the label line.
*/
static QHash<int, bool > collectSwitchCaseStyles(
        const FormatDocument *source,
        SpanList *out)
{
    struct CaseInfo
    {
        int colon;
        int body;
        bool inlineBody;
    };
    QHash<int, bool > joinColons;
    const int symbolEnd = source->symbols().size();
    for (int i = 0; i + 1 < symbolEnd; ++i) {
        if (source->token(i) != SWITCH
            || ! codeTargetAnyAt(source, source->symbols().at(i).from)
        ) {
            continue;
        }
        int lparen = i + 1;
        while (lparen < symbolEnd && source->token(lparen) != LPAREN) {
            if (source->token(lparen) == LBRACE) {
                break;
            }
            ++lparen;
        }
        if (lparen >= symbolEnd || source->token(lparen) != LPAREN) {
            continue;
        }
        const int rparen = source->match(lparen);
        const int lbrace = rparen + 1;
        if (rparen < 0
            || lbrace >= symbolEnd
            || source->token(lbrace) != LBRACE
        ) {
            continue;
        }
        const int rbrace = source->match(lbrace);
        if (rbrace <= lbrace) {
            continue;
        }
        QList<CaseInfo > cases;
        int k = lbrace + 1;
        while (k < rbrace) {
            const Token token = source->token(k);
            if (token == LBRACE || token == LPAREN || token == LBRACK) {
                const int close = source->match(k);
                k = close > k ? close + 1 : k + 1;
                continue;
            }
            if (token != CASE && token != DEFAULT) {
                ++k;
                continue;
            }
            int colon = -1;
            int questions = 0;
            for (int j = k + 1; j < rbrace; ++j) {
                const Token inner = source->token(j);
                if (inner == LBRACE
                    || inner == LPAREN
                    || inner == LBRACK
                ) {
                    const int close = source->match(j);
                    if (close > j) {
                        j = close;
                    }
                    continue;
                }
                if (inner == QUESTION) {
                    ++questions;
                } else if (inner == COLON) {
                    if (questions > 0) {
                        --questions;
                    } else {
                        colon = j;
                        break;
                    }
                } else if (inner == SEMIC) {
                    break;
                }
            }
            if (colon < 0) {
                ++k;
                continue;
            }
            const int body = colon + 1;
            const Token bodyToken = body < rbrace ? source->token(body)
                                                  : RBRACE;
            if (body < rbrace
                && bodyToken != CASE
                && bodyToken != DEFAULT
                && bodyToken != RBRACE
                && bodyToken != LBRACE
            ) {
                CaseInfo info;
                info.colon = colon;
                info.body = body;
                info.inlineBody = source->symbolLine(colon)
                    == source->symbolLine(body);
                cases.append(info);
            }
            k = colon + 1;
        }
        if (cases.isEmpty()) {
            continue;
        }
        int wrapped = 0;
        int inlineBodies = 0;
        const int casesCount = cases.size();
        for (int c = 0; c < casesCount; ++c) {
            if (cases.at(c).inlineBody) {
                ++inlineBodies;
            } else {
                ++wrapped;
            }
        }
        const bool useInline = inlineBodies >= wrapped;
        for (int c = 0; c < casesCount; ++c) {
            const CaseInfo & info = cases.at(c);
            const int from = source->symbolEnd(info.colon);
            const int to = source->symbols().at(info.body).from;
            if (useInline) {
                if ( ! info.inlineBody
                    && ! source->hasCommentBetween(from, to)
                    && ! source->spansDirective(from, to)
                ) {
                    const int line = source->symbolLine(info.colon);
                    const int bodyLine = source->symbolLine(info.body);
                    const int joinedWidth = textWidth(
                        source->codeLineText(line)
                    ) + 1 + textWidth(
                        source->codeLineText(bodyLine).trimmed()
                    );
                    if (joinedWidth <= wrapMaxAt(source, from)) {
                        joinColons.insert(info.colon, true);
                    }
                }
            } else if (info.inlineBody
                && ! source->hasCommentBetween(from, to)
                && ! source->spansDirective(from, to)
            ) {
                const QByteArray indent = source->configAt(from).padding.repeated(
                    qMax(0, source->paddingLevel(info.body))
                );
                addSingleSpan(
                    source,
                    from,
                    to,
                    "\n" + indent,
                    out,
                    false
                );
            }
        }
    }
    return joinColons;
}

/*!
    Tells whether the innermost bracket in @a brackets of @a source is a
    declaration's `(` at the end of its line, hence the line holds no
    parameter before the break that follows it.
*/
static bool joinsArgumentFreeDeclarationHead(
        const FormatDocument *source,
        const QList<int > & brackets)
{
    if (brackets.isEmpty()) {
        return false;
    }
    const int open = brackets.last();
    return source->token(open) == LPAREN
        && isDeclarationParen(source, open)
        && source->lastSymbolOfLine(source->symbolLine(open)) == open;
}

/*!
    Joins the line breaks inside the statement that @a out collects
    rewrites for, unless a rule keeps one.
*/
void collectLineJoin(
        const FormatDocument *source,
        SpanList *out)
{
    const QHash<int, bool > joinCaseColons = collectSwitchCaseStyles(
        source,
        out
    );
    const int symbolEnd = source->symbols().size();
    int joinedUntil = 0;
    // Scans expression statements outward from each unjoined starting token.
    for (int index = 0; index < symbolEnd; ++index) {
        // Skips tokens already included inside an earlier scanned statement.
        if (index < joinedUntil) {
            continue;
        }
        QList<int > brackets;
        int questions = 0;
        int limit = index;
        // Advances `limit` to the statement delimiter at top bracket depth.
        for (; limit + 1 < symbolEnd; ++limit) {
            const Token token = source->token(limit);
            // Tracks balanced `(`, `[`, and inner initializer `{` nesting.
            if (token == LPAREN
                || token == LBRACK
                || (token == LBRACE
                    && ( ! brackets.isEmpty()
                        || source->braceScope(limit)
                            == FormatDocument::InitScope
                    )
                )
            ) {
                brackets.append(limit);
            } else if ((isClosingBracket(token))
                && ! brackets.isEmpty()
            ) {
                // Pops balanced closing delimiter off the active bracket stack.
                brackets.removeLast();
            } else if (brackets.isEmpty()
                && (token == SEMIC
                    || token == LBRACE
                    || token == RBRACE
                )
            ) {
                // Stops scanning when reaching statement `;` or block brace.
                break;
            }
        }
        joinedUntil = qMax(index + 1, limit + 1);
        brackets.clear();
        QList<bool > bracketUnjoined;
        FormatScopeConditions conditions(source);

        int templateEnd = -1;
        // Finds the statement's ternary once, not once per line break.
        const int ternaryQuestion = hasTernary(source, index, limit);
        // Evaluates adjacent token pairs across
        // `index..limit` for line joining.
        for (int cursor = index; cursor < limit && cursor + 1 < symbolEnd; ++cursor)
        {
            const Token token = source->token(cursor);
            // Detects template `<...>` defaults inside declaration parens.
            if (token == LANGLE
                && templateEnd < cursor
                && ! brackets.isEmpty()
                && isDeclarationParen(source, brackets.last())
            ) {
                templateEnd = templateClose(source, cursor, limit + 1);
            }
            bool closedUnjoined = false;
            // Tracks per-bracket unjoined newlines as tokens open and close.
            if (token == LPAREN || token == LBRACK || token == LBRACE) {
                brackets.append(cursor);
                bracketUnjoined.append(false);
            } else if ((isClosingBracket(token))
                && ! brackets.isEmpty()
            ) {
                // Propagates child bracket unjoined state to its parent group.
                brackets.removeLast();
                closedUnjoined = bracketUnjoined.takeLast();
                // Marks outer bracket unjoined when the closed
                // inner one kept splits.
                if (closedUnjoined && ! bracketUnjoined.isEmpty()) {
                    bracketUnjoined[bracketUnjoined.size() - 1] = true;
                }
            }
            // Tracks open ternary `?` counts so `:`
            // continuation joins stay valid.
            if (token == SEMIC || token == LBRACE || token == RBRACE) {
                questions = 0;
            } else if (token == QUESTION) {
                // Increments open ternary `?` count at statement depth.
                ++questions;
            } else if (token == COLON && questions > 0) {
                // Pairs closing ternary `:` with its innermost pending `?`.
                --questions;
            }
            const int next = cursor + 1;
            // Skips tokens already sharing the same source line as `next`.
            if (source->symbolEndLine(cursor) >= source->symbolLine(next)) {
                continue;
            }
            bool joined = false;
            const bool caseBodyJoin = token == COLON
                && isCaseLabelColon(source, cursor)
                && joinCaseColons.value(cursor, false);
            // Tests line-join eligibility across sequential
            // guards using `break`.
            do {
                // Keeps the body of a case label on its line, unless the
                // switch style joins its case bodies.
                if (token == COLON
                    && isCaseLabelColon(source, cursor)
                    && ! caseBodyJoin
                ) {
                    break;
                }
                // Keeps the line breaks of a macro-like call that holds `;`.
                if (insideStatementMacro(source, brackets)) {
                    break;
                }
                // Guards target state, templates, directives,
                // comments, and literals.
                if (cursor < templateEnd
                    || source->isDirectiveLine(source->symbolEndLine(cursor))
                    || source->isDirectiveLine(source->symbolLine(next))
                    || source->hasCommentBetween(
                        source->symbolEnd(cursor),
                        source->symbols().at(next).from
                    )
                    || (token == STRING_LITERAL
                        && source->token(next) == STRING_LITERAL
                    )
                    || ( ! codeTargetAnyAt(
                        source,
                        source->symbols().at(cursor).from
                    )
                        && ! (token == LPAREN
                            && joinsArgumentFreeDeclarationHead(
                                source,
                                brackets
                            )
                        )
                    )
                ) {
                    break;
                }
                const Token after = source->token(next);
                const int nextLine = source->symbolLine(next);
                const int lineEnd = source->lastSymbolOfLine(nextLine);
                // Keeps a condition that holds more operands than `wrapConditionsOver`
                // lets share a line broken, its operands on lines of their own,
                // while its closers stay inline.
                if ( ! brackets.isEmpty()) {
                    const int open = brackets.last();
                    const Token head = open > 0 ? source->token(open - 1)
                                                : SEMIC;
                    const int limit = source->configAt(
                        source->symbols().at(open).from).wrapConditionsOver;
                    if ((head == IF
                            || head == WHILE
                        )
                        && limit > 0
                        && conditionOperands(source, open) > limit
                    ) {
                        break;
                    }
                }
                // Keeps a comparison on the padded line that the layout gave
                // it inside the condition of a ternary whose statement cannot
                // fit on one line. The true side and false side are inside the
                // ternary, hence separate expression layouts: their comparison
                // lines join first and wrap again within the branch. See the
                // Ternary section of `docs/padding.md`.
                if (brackets.isEmpty()
                    && comparisonRank(after) >= 0
                    && ternaryQuestion >= 0
                    && next < ternaryQuestion
                    && textWidth(source->codeSlice(
                        source->lineStart(source->symbolLine(index)),
                        source->symbolEnd(limit),
                        true
                    ))
                        > wrapMaxAt(
                            source,
                            source->symbols().at(index).from
                        )
                ) {
                    break;
                }
                // Keeps `.` / `->` breaks when receiver line
                // already overflows max.
                if ((after == DOT
                        || after == ARROW
                    )
                    && textWidth(source->lineText(source->symbolEndLine(cursor)))
                        > wrapMaxAt(
                            source,
                            source->symbols().at(cursor).from
                        )
                ) {
                    break;
                }
                // Keeps the break inside the receiver of a chain that
                // `joinChain` tells not to join, such as the `.arg()` lines
                // of a call whose bracketed contents are long or complex.
                if ( ! brackets.isEmpty()
                    && insideKeptChain(
                        source,
                        &conditions,
                        brackets,
                        limit
                    )
                ) {
                    break;
                }
                // Keeps the break before a member of such a chain.
                if (after == DOT || after == ARROW) {
                    const int chainFirst = memberOperandStart(
                        source,
                        cursor
                    );
                    const int chainLast = memberChainEnd(
                        source,
                        next,
                        limit
                    );
                    const QList<int > chainOperators = memberChainOperators(
                        source,
                        chainFirst,
                        chainLast
                    );
                    // Joins the break before the first member while the
                    // owner and that member fit on the line, so that the
                    // layout keeps them together as `operator-wrap` asks,
                    // not just because the input broke them apart.
                    bool joinsFirst = false;
                    if (chainOperators.size() > 1
                        && chainOperators.first() == next
                    ) {
                        FormatExpressionLayout exprLayout(
                            source,
                            &conditions,
                            0
                        );
                        // Measures the member name and its `(`, not the
                        // arguments that follow them.
                        const int segmentLast = source->token(next + 2)
                                == LPAREN ? next + 2 : chainOperators.at(1) - 1;
                        joinsFirst = textWidth(
                            source->lineText(source->symbolEndLine(cursor))
                        )
                            + textWidth(
                                exprLayout.oneLine(chainFirst, segmentLast)
                            )
                                <= wrapMaxAt(
                                    source,
                                    source->symbols().at(cursor).from
                                );
                    }
                    // A member may follow a line that holds only closing
                    // brackets, hence that join goes on, and only a later
                    // member follows `[Structure] wrapSubChain`.
                    if ( ! joinsFirst
                        && ! chainOperators.isEmpty()
                        && ! isClosingLine(source->codeLineText(
                            source->symbolEndLine(cursor)
                        ))
                        && ! conditions.joinsChain(
                            chainFirst,
                            chainLast,
                            chainOperators
                        )
                    ) {
                        break;
                    }
                }
                const bool singleLineOrphanClose = token == RPAREN
                    && cursor > 0
                    && source->match(cursor) >= 0
                    && isFunctionCallParen(source, source->match(cursor))
                    && source->symbolLine(source->match(cursor))
                        == source->symbolEndLine(cursor - 1)
                    && source->firstSymbolOfLine(source->symbolEndLine(cursor))
                        == cursor
                    && source->lastSymbolOfLine(source->symbolEndLine(cursor))
                        == cursor;
                const bool multilineParenClose = token == RPAREN
                    && closedUnjoined;
                // Keeps intentional `&&`/`||` boundaries on
                // closing expression lines.
                if (((isLogicalOperator(after))
                        && (multilineParenClose
                            || ( ! singleLineOrphanClose
                                && isClosingLine(source->codeLineText(
                                    source->symbolEndLine(cursor)
                                ))
                            )
                        )
                    )
                    || (isClosingLine(source->codeLineText(nextLine))
                        && ! (after == RPAREN
                            && lineEnd == next
                            && source->match(next) >= 1
                            && isFunctionCallParen(
                                source,
                                source->match(next)
                            )
                        )
                        && lineEnd >= next
                        && isLogicalOperator(source->token(lineEnd + 1))
                        && source->symbolLine(lineEnd + 1) > nextLine
                    )
                ) {
                    break;
                }
                bool insideExpression = false;
                // Treats parenthesized or initializer-brace
                // spans as inlineable.
                if ( ! brackets.isEmpty()) {
                    const int open = brackets.last();
                    insideExpression = source->token(open) != LBRACE
                        || source->braceScope(open)
                            == FormatDocument::InitScope;
                }
                // Stops outside expression parens unless
                // joining operators, a case body, or `:`.
                if ( ! insideExpression
                    && ! caseBodyJoin
                    && ! isLeadingOperator(after)
                    && after != DOT
                    && after != ARROW
                    && token != EQ
                    && ! (after == COLON
                        && questions > 0
                    )
                ) {
                    break;
                }
                const FormatFileConfig & fileConfig = source->configAt(
                    source->symbols().at(cursor).from
                );
                // Honors argument or condition count limits and
                // max width on `(...)`.
                if ( ! brackets.isEmpty()) {
                    const int open = brackets.last();
                    const int close = source->match(open);
                    const Token beforeOpen = source->token(open - 1);
                    // Evaluates call and control header wrapping thresholds.
                    if (source->token(open) == LPAREN && close > open) {
                        const int openFrom = source->symbols().at(open).from;
                        const int openLine = source->symbolLine(open);
                        const int openMax = wrapMaxAt(source, openFrom);
                        const QList<QPair<int, int > > items = splitArguments(
                            source,
                            open,
                            close
                        );
                        const bool isCallLike = beforeOpen == IDENTIFIER
                            || beforeOpen == RPAREN
                            || beforeOpen == RANGLE
                            || beforeOpen == GTGT;
                        // Refuses joining calls gated by boolean
                        // `wrapArgsOver` rules.
                        if (isCallLike
                            && conditions.argsOverIsRule(open)
                            && ! conditions.argsOver(open, items.size())
                        ) {
                            break;
                        }
                        // Refuses joining conditions gated by `wrapConditionsOver`.
                        if ( ! fileConfig.wrapConditionsOverCondition.isEmpty()
                            && (beforeOpen == IF
                                || beforeOpen == WHILE
                            )
                            && ! conditions.conditionsOver(
                                open,
                                conditions.conditionArgumentCount(open, 0)
                            )
                        ) {
                            break;
                        }
                        // Preserves line breaks inside non-decl
                        // calls exceeding max.
                        if (beforeOpen != IF
                            && beforeOpen != WHILE
                            && ! isDeclarationParen(source, open)
                        ) {
                            const int prefixWidth = textWidth(
                                source->codeSlice(
                                    source->lineStart(openLine),
                                    openFrom,
                                    true
                                )
                            );
                            FormatExpressionLayout exprLayout(
                                source,
                                &conditions,
                                0
                            );
                            const int trailingWidth = closingTrailingWidth(
                                source,
                                close
                            );
                            const bool exceedsMax = prefixWidth
                                + textWidth(
                                    exprLayout.oneLine(open, close))
                                + trailingWidth
                                    > openMax;
                            // Tells whether a single chain argument stays
                            // broken, and its head would pass `wrapMax` on
                            // the call's own line.
                            QList<int > argOperators;
                            bool keptChainArg = false;
                            if (items.size() == 1) {
                                argOperators = memberChainOperators(
                                    source,
                                    items.first().first,
                                    items.first().second
                                );
                                keptChainArg = ! argOperators.isEmpty()
                                    && prefixWidth
                                        + 1
                                        + textWidth(
                                            sourceText(
                                                source,
                                                items.first().first,
                                                source->lastSymbolOfLine(
                                                    source->symbolLine(
                                                        items.first().first
                                                    )
                                                )
                                            )
                                        )
                                            > openMax
                                    && ! conditions.joinsChain(
                                        items.first().first,
                                        items.first().second,
                                        argOperators
                                    );
                            }
                            // Keeps multi-item, wrapper-call, or `for` breaks
                            // when joining overflows.
                            if (exceedsMax
                                && (beforeOpen == FOR
                                    || (isCallLike
                                        && keptChainArg
                                    )
                                    || ( ! isCallLike
                                        && controlKeywordFor(source, open) >= 0
                                    )
                                    || (isCallLike
                                        && items.size() >= 3
                                        && ! isMemberAccess(
                                            source->token(close + 1)
                                        )
                                        && ! exprLayout.hasChain(
                                            items.last().first,
                                            items.last().second
                                        )
                                        && ! conditions.argsOver(
                                            open,
                                            items.size()
                                        )
                                        && ! reachesWrapArgsAt(
                                            source,
                                            &conditions,
                                            open
                                        )
                                    )
                                    || ( ! isCallLike
                                        && items.size() >= 2
                                        && ! exprLayout.hasChain(
                                            open + 1,
                                            close - 1
                                        )
                                    )
                                )
                            ) {
                                break;
                            }
                        }
                    }
                }
                const bool tight = token == LPAREN
                    || token == LBRACK
                    || after == RPAREN
                    || after == RBRACK
                    || after == COMMA
                    || after == SEMIC
                    || token == DOT
                    || token == ARROW
                    || after == DOT
                    || after == ARROW;
                const int from = source->symbolEnd(cursor);
                addSingleSpan(
                    source,
                    from,
                    source->symbols().at(next).from,
                    tight ? QByteArray() : QByteArray(" "),
                    out
                );
                joined = true;
            } while (false);
            // Marks enclosing bracket group unjoined once any newline stays.
            if ( ! joined && ! bracketUnjoined.isEmpty()) {
                bracketUnjoined[bracketUnjoined.size() - 1] = true;
            }
        }
    }
}
