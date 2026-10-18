// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./expression-layout.h"

#include "../format-document.h"
#include "./code-helpers.h"
#include "./condition-layout.h"
#include "./layout-helpers.h"
#include "./scope-conditions.h"

/*!
    @class FormatExpressionLayout
    @internal

    Lays out any expression that does not fit one line using shared wrap rules:

    * A chain of binary operators (`<<`, `+`, `&&`, and the rest that
      operatorPrecedence() ranks) breaks before the operators of its loosest
      level only, each continuation line one step (4 spaces) past the line
      that opened the chain; its leading operators stay on its first line
      while `[Structure] wrapChainAt` does not hold where they start. A
      tighter level inside an operand breaks only when that operand still
      does not fit, one step further in.
    * An assignment keeps its left side and assignment operator together
      while they stay before `[Structure] wrapBegin`, and lays out its right
      side separately. A longer left side may break at its own operators.
    * A chain of one operator whose right operand is a parenthesized group
      stays on its line up to the group's `(`; the group's own chain breaks
      inside it, and its `)` closes on a line of its own.
    * An argument list (and a brace initializer list) breaks after its
      opening, every item one step in, and its closing bracket goes back
      to the line's indent.
    * Items already below their list's opening, and chain operands, that
      shared a line keep sharing one when that line fits. A list or chain
      the user wrote on one line gets an item, or an operand, per line.

    Each nesting level adds one step to the padding of the lines it breaks;
    m_paddingLevel counts those steps past m_indent, the indent of the line
    the expression starts on.
*/

/*!
    Ranks a member access tighter than every binary operator
    (see operatorPrecedence()).
*/
static const int MemberAccessRank = 11;

static bool isMathOperator(Token token)
{
    return token == PLUS
        || token == MINUS
        || token == STAR
        || token == SLASH
        || token == PERCENT;
}

/*!
    Tells whether the arithmetic chain from @a first to @a last in
    @a document has more than one operator and a numeric operand. Nested
    brackets and operands of other operators form separate chains.
*/
static bool isNumberMathChain(
        const FormatDocument *document,
        int first,
        int last)
{
    int count = 0;
    bool hasNumber = false;
    // Scans top-level arithmetic tokens to count operators and numeric terms.
    for (int i = first + 1; i < last; ++i) {
        const Token token = document->token(i);
        // Jumps past nested brackets so their inner operators stay separate.
        if ((token == LPAREN
                || token == LBRACK
                || token == LBRACE
            )
            && document->match(i) > i
        ) {
            i = document->match(i);
        } else if (token == LANGLE
            && document->token(i - 1) == IDENTIFIER
        ) {
            // Skips template argument brackets after an identifier.
            const int close = templateClose(document, i, last + 1);
            // Aborts when the template closer cannot be matched inside `last`.
            if (close <= i) {
                return false;
            }
            i = close;
        } else if (isOperandEnd(document->token(i - 1))) {
            // Classifies binary operators that follow an operand end token.
            if (isMathOperator(token)) {
                ++count;
                int next = i + 1;
                // Skips an optional unary sign right before a numeric literal.
                if (document->token(next) == PLUS
                    || document->token(next) == MINUS
                ) {
                    ++next;
                }
                hasNumber |= document->token(next) == INTEGER_LITERAL
                    || document->token(next) == FLOATING_LITERAL;
            } else if (isBinaryOperator(token)
                || isAssignmentOperator(token)
            ) {
                // Rejects mixed chains that combine arithmetic with other ops.
                return false;
            }
        }
    }
    return count > 1 && hasNumber;
}

/*!
    Measures the last line of @p text, in columns.
*/
static int lastLineWidth(const QByteArray & text)
{
    return textWidth(text.mid(text.lastIndexOf('\n') + 1));
}

/*!
    Tells whether the last line of @p text holds only closing brackets, such
    as the `)` of a call broken over lines.
*/
static bool endsWithClosingLine(const QByteArray & text)
{
    const int lineStart = text.lastIndexOf('\n') + 1;
    return lineStart > 0 && isClosingLine(text.mid(lineStart));
}

/*!
    Returns the indent for a closing bracket chain that starts at @a close,
    or @a fallback for a single bracket or an exception.
*/
static QByteArray closingChainPad(
        const FormatDocument *document,
        int close,
        const QByteArray & fallback)
{
    QByteArray indent;
    const int lastClose = closingBracketIndent(document, close, &indent);
    if (lastClose >= 0 && lastClose != close) {
        return indent;
    }
    return fallback;
}

struct BreakProfile
{
    int logical;
    int ternary;
    int comparison;
    int arguments;
    bool wraps;
};

/*!
    Tells whether @a line starts with a comparison operator.
*/
static bool beginsWithComparison(const QByteArray &line)
{
    return line.startsWith("==")
        || line.startsWith("!=")
        || line.startsWith("<=")
        || line.startsWith(">=")
        || line.startsWith("< ")
        || line.startsWith("> ");
}

static BreakProfile breakProfile(
        const QByteArray &text,
        int firstWidth,
        int wrap)
{
    BreakProfile profile = {0, 0, 0, 0, false};
    const QList<QByteArray > lines = text.split('\n');
    for (int l = 0; l < lines.size(); ++l) {
        const QByteArray line = lines.at(l);
        const QByteArray trimmed = line.trimmed();
        if (l > 0
            && (trimmed.startsWith("&&")
                || trimmed.startsWith("||")
            )
        ) {
            ++profile.logical;
        } else if (l > 0
            && (trimmed.startsWith('?')
                || trimmed.startsWith(':')
            )
        ) {
            ++profile.ternary;
        } else if (l > 0 && beginsWithComparison(trimmed)) {
            ++profile.comparison;
        }
        if ((l == 0 ? firstWidth : 0) + textWidth(line) > wrap) {
            profile.wraps = true;
        }
    }
    profile.arguments = text.count("(\n");
    return profile;
}

static QString conditionsPerAt(
        const FormatDocument *document,
        int offset)
{
    return settingValueAt(
        document,
        offset,
        QString(QLL("structure.wrapConditionsPer")),
        document->configAt(offset).wrapConditionsPer
    ).toString()
        .trimmed()
        .toLower();
}

struct LogicalLimitGuard
{
    int *target;
    int saved;
    inline LogicalLimitGuard(
            int *slot,
            int nextValue)
        : target(slot), saved(*slot)
    {
        *target = nextValue;
    }
    inline ~LogicalLimitGuard() { *target = saved; }
};

/*!
    Builds a layout of expressions of @p document whose first line has
    @p indent columns of indent; @p conditions decides, through
    `[Structure] wrapArgsAt`, which argument lists may break. @p stepRoot
    adds a continuation step to an operator chain at the top level.
*/
FormatExpressionLayout::FormatExpressionLayout(
        const FormatDocument *document,
        FormatScopeConditions *conditions,
        int indent,
        bool stepRoot)
    : m_document(document), m_conditions(conditions)
    , m_indent(indent), m_paddingLevel(0)
    , m_logicalBundleLimit(0)
    , m_stepRoot(stepRoot), m_brokeUngrouped(false)
    , m_keepsCommentedLines(false)
{
}

/*!
    Builds the text of the tokens @p first up to @p last, written from the
    column @p column, with @p trailing more columns after it on its last
    line: one line when that fits, else broken as the class describes. A
    part with a comment, a `?`, or a comma outside of its brackets stays
    on one line, unbroken.

    ```
    // Before (assignment whose comparison fits whole below `=`):
    const bool argumentsBelow = source->symbolLine(firstArg) > line;

    // After (whole comparison moves below `=` before splitting at `>`):
    const bool argumentsBelow =
        source->symbolLine(firstArg) > line;
    ```
*/
QByteArray FormatExpressionLayout::layout(
        int first,
        int last,
        int column,
        int trailing,
        bool forceMath)
{
    const int offset = m_document->symbols().at(first).from;
    const int wrap = wrapColumn(m_document, offset);
    const int wrapMax = wrapMaxAt(m_document, offset);
    const int wrapTernary = wrapTernaryAt(m_document, offset);
    const FormatFileConfig &fileConfig = m_document->configAt(offset);
    const QByteArray text = this->oneLine(first, last);
    const int wrapStringLines = fileConfig.wrapStringLines;
    const bool stringBoundary = hasWrappedStringBoundary(
        m_document,
        first,
        last,
        wrapStringLines
    );
    // Leaves ranges with protected comments on one unwrapped line.
    if (m_document->hasProtectedCommentBetween(
        m_document->symbols().at(first).from,
        m_document->symbolEnd(last)
    )) {
        return text;
    }

    // Keeps the line groups of a chain the user broke over lines, even when
    // it would fit one line.
    const QList<int > operators = this->chainOperators(first, last);
    // Forces multi-operator numeric math chains past `wrap` to break uniformly.
    if ( ! operators.isEmpty()
        && isMathOperator(m_document->token(operators.first()))
        && column + textWidth(text) + trailing > wrap
        && isNumberMathChain(m_document, first, last)
    ) {
        forceMath = true;
    }
    const bool isBroken = m_document->symbolLine(first)
            != m_document->symbolEndLine(last);
    bool hasBrokenOperator = false;
    bool isComparisonChain = ! operators.isEmpty();
    // Checks whether any chain operator already starts a new line, and
    // whether the chain holds comparison operators only.
    const int operatorsCount = operators.size();
    for (int i = 0; i < operatorsCount; ++i) {
        const int op = operators.at(i);
        hasBrokenOperator = hasBrokenOperator
            || m_document->symbolEndLine(op - 1) < m_document->symbolLine(op);
        isComparisonChain = isComparisonChain
            && comparisonRank(m_document->token(op)) >= 0;
    }
    // A conditional keeps the column and the joining that its own options
    // give it, so the one-line return below leaves the work to its layout
    // when `wrapTernaryAt`, `wrapTernaryCondition` or `joinTernary` asks to
    // break it.
    int ternaryQuestion = -1;
    int ternaryColon = -1;
    const bool ternaryBreaks = (fileConfig.wrapTernaryCondition
            || ! fileConfig.joinTernary
            || column + textWidth(text) + trailing > wrapTernary
        )
        && findTernary(
            m_document,
            first,
            last,
            &ternaryQuestion,
            &ternaryColon)
        && ternaryQuestion > first
        && ternaryColon > ternaryQuestion + 1
        && ternaryColon < last;
    // Returns one line when the expression fits without forced breaks.
    // Under `[Structure] target = long`, a broken expression keeps its
    // lines instead of collapsing to one.
    if ( ! ternaryBreaks
        && this->fits(column, text, trailing, first)
        && ! (forceMath
            && ! operators.isEmpty()
            && isMathOperator(m_document->token(operators.first()))
        )
        && ! this->logicalGroupNeedsBreak(first, last, column)
        && (operators.isEmpty()
            || ! hasBrokenOperator
            || isComparisonChain
        )
        && ! stringBoundary
        && ( ! isBroken
            || codeTargetAnyAt(m_document, offset)
        )
    ) {
        return text;
    }
    // Keeps a short member chain whole: an object, a single field of it, and
    // a single member of that field, such as `config.files.at(i)`; hence a
    // field never splits from its object, nor a method from that field.
    if ( ! operators.isEmpty() && operators.size() <= 2) {
        bool isShortChain = true;
        // Ensures every operator in the short candidate is member access.
        const int operatorsTotal = operators.size();
        for (int i = 0; i < operatorsTotal && isShortChain; ++i) {
            isShortChain = isMemberAccess(m_document->token(operators.at(i)));
        }
        // Takes a field as the first member, and brackets only as the call of
        // the last member, with neither brackets nor commas in its arguments.
        const int firstMemberEnd = operators.size() > 1 ? operators.at(1) - 1
                                                        : last;
        isShortChain = isShortChain
            && m_document->token(firstMemberEnd) != RPAREN;
        int brackets = 0;
        // Verifies brackets appear only once in the trailing
        // call without commas.
        for (int k = first; k <= last && isShortChain; ++k) {
            const Token token = m_document->token(k);
            // Counts `(` and `[` occurrences after the final member operator.
            if (token == LPAREN || token == LBRACK) {
                isShortChain = k > operators.last() && ++brackets == 1;
            } else if (token == COMMA) {
                // Rejects calls with multiple comma-separated arguments.
                isShortChain = false;
            }
        }
        // Preserves qualifying short field-plus-call chains unbroken.
        if (isShortChain) {
            return text;
        }
    }
    int question = -1;
    int colon = -1;
    // Breaks top-level conditional expressions before chains or assignments.
    if (findTernary(m_document, first, last, &question, &colon)
        && question > first
        && colon > question + 1
        && colon < last
    ) {
        // A logical operator after the `:` joins the chain around the ternary,
        // hence the ternary and its condition wrap without it.
        QList<int > outerOperators;
        for (int k = colon + 1; k <= last; ++k) {
            const Token token = m_document->token(k);
            const int close = m_document->match(k);
            if ((token == LPAREN
                    || token == LBRACK
                    || token == LBRACE
                )
                && close > k
            ) {
                k = close;
            } else if ((isLogicalOperator(token))
                && k + 1 <= last
                && m_document->token(k + 1) == LPAREN
            ) {
                outerOperators << k;
            }
        }
        if ( ! outerOperators.isEmpty()) {
            return this->layoutChain(
                first,
                last,
                outerOperators,
                column,
                trailing,
                false
            );
        }
        const QByteArray chained = this->layoutTernaryChain(
            first,
            last,
            column,
            trailing
        );
        // Uses the chained-ternary layout when more than one ternary exists.
        if ( ! chained.isEmpty()) {
            return chained;
        }
        const QByteArray head = this->oneLine(first, question - 1);
        const QByteArray middle = this->oneLine(question, colon - 1);
        const QByteArray tail = this->oneLine(colon, last);
        // The ternary is a part of the comparison, hence its lines start one
        // step past the comparison's own step. See docs/padding.md.
        const QList<QByteArray > lines = ternaryLines(
            head,
            middle,
            tail,
            qMax(textWidth(this->pad()), continuationIndent(0)),
            column,
            trailing,
            wrapTernary,
            fileConfig.wrapTernaryCondition,
            fileConfig.joinTernary
        );
        // Wraps the ternary across lines when `ternaryLines()` splits it.
        if (lines.size() > 1) {
            QByteArray laidHead = head;
            // Breaks the ternary head when it stays on line 1 past `wrap`.
            if (lines.first() == head && column + textWidth(head) > wrap) {
                const FormatConditionLayout conditionLayout(
                    m_document,
                    m_conditions
                );
                // A plain comparison head takes the step that the ternary
                // leaves for it, not the two steps of a condition that opens
                // a statement. See the Ternary section of docs/padding.md.
                bool logicalHead = false;
                for (int k = first; k < question; ++k) {
                    const Token token = m_document->token(k);
                    logicalHead |= isLogicalOperator(token);
                }
                const QList<QByteArray > headLines = logicalHead
                    ? conditionLayout.layoutHead(
                        first,
                        question - 1,
                        textWidth(this->pad()),
                        column)
                    : comparisonLines(
                        m_document,
                        first,
                        question - 1,
                        column,
                        qMax(textWidth(this->pad()), continuationIndent(0)),
                        continuationIndent(0)
                    );
                // Uses multi-line head layout when `headLines()` split it.
                if (headLines.size() > 1) {
                    laidHead = headLines.first();
                    // Joins head continuation lines onto `laidHead`, and
                    // leaves out a line that holds no text.
                    const int headLinesCount = headLines.size();
                    for (int h = 1; h < headLinesCount; ++h) {
                        if (headLines.at(h).trimmed().isEmpty()) {
                            continue;
                        }
                        laidHead += '\n' + headLines.at(h);
                    }
                } else if (column + textWidth(head) > wrapMax) {
                    // Falls back to expression layout when head
                    // still passes `wrapMax`.
                    laidHead = this->layout(
                        first,
                        question - 1,
                        column,
                        0
                    );
                }
            }
            // Formats separate `?` and `:` branches when three
            // lines were chosen.
            if (lines.size() == 3) {
                ++m_paddingLevel;
                const QByteArray pad = this->pad();
                const int branchColumn = textWidth(pad) + 2;
                QByteArray result = laidHead;
                // Lay out each conditional operand at its operator's column.
                for (int branch = 0; branch < 2; ++branch) {
                    const bool final = branch == 1;
                    const int op = final ? colon : question;
                    const int end = final ? last : colon - 1;
                    const int extra = final ? trailing : 0;
                    const int open = this->operandCall(op + 1, end);
                    const QByteArray flat = this->oneLine(op + 1, end);
                    QByteArray operand = flat;
                    // Recursively lays out a branch that
                    // overflows or has logic.
                    if (branchColumn + textWidth(flat) + extra > wrapTernary
                        || this->logicalGroupNeedsBreak(
                            op + 1,
                            end,
                            branchColumn
                        )
                    ) {
                        operand = open >= 0
                            ? this->layoutList(op + 1, open, end, branchColumn)
                            : this->layout(op + 1, end, branchColumn, extra);
                    }
                    result += '\n'
                        + pad
                        + m_document->lexem(op)
                        + ' '
                        + operand;
                }
                --m_paddingLevel;
                return result;
            }
            QByteArray result = lines.first() == head ? laidHead
                                                      : lines.first();
            // Joins `? middle : tail` to the head's last line when the
            // head itself wrapped and the tail fits there, so one run
            // gives the final text. Counts the comparisons of the condition,
            // which a complex one keeps below the `?`, not on its last line.
            int comparisons = 0;
            for (int k = first; k < question; ++k) {
                comparisons += comparisonRank(m_document->token(k)) >= 0 ? 1
                                                                         : 0;
            }
            if ( ! fileConfig.wrapTernaryCondition
                && fileConfig.joinTernary
                && lines.size() == 2
                && result.contains('\n')
                && comparisons <= 1
            ) {
                const QByteArray rest = lines.at(1).trimmed();
                const int lastLine = result.lastIndexOf('\n') + 1;
                if (textWidth(result.mid(lastLine))
                        + 1
                        + textWidth(rest)
                        + trailing
                        <= wrapTernary
                ) {
                    return result + ' ' + rest;
                }
            }
            // Joins remaining lines from `ternaryLines()` into one text.
            const int linesCount = lines.size();
            for (int i = 1; i < linesCount; ++i) {
                result += '\n' + lines.at(i);
            }
            return result;
        }
    }
    // Handles top-level assignment expressions before pure binary chains.
    if ( ! operators.isEmpty()
        && isAssignmentOperator(m_document->token(operators.first()))
    ) {
        const int assignment = operators.first();
        const QByteArray sign = m_document->lexem(assignment);
        QByteArray head = this->oneLine(first, assignment);
        // Wraps the left-hand side first when `lhs =` already reaches `wrap`.
        if (column + textWidth(head) >= wrap) {
            FormatExpressionLayout left(
                m_document,
                m_conditions,
                textWidth(this->pad())
            );
            // Makes the left side and its ` =` end before the wrap column,
            // not only before `wrapMax`.
            const int headTrailing = sign.size() + 1 + wrapMax - wrap;
            head = left.layout(first, assignment - 1, column, headTrailing)
                + ' '
                + sign;
            m_brokeUngrouped |= left.brokeUngrouped();
        }
        const bool isHeadBroken = head.contains('\n');
        const QByteArray lastLine = head.mid(head.lastIndexOf('\n') + 1);
        const int indent = isHeadBroken
            ? textWidth(lastLine) - textWidth(lastLine.trimmed())
            : textWidth(this->pad());
        const int endColumn = isHeadBroken ? lastLineWidth(head)
                                           : column + textWidth(head);
        FormatExpressionLayout right(
            m_document,
            m_conditions,
            indent
        );
        const QByteArray value = right.layout(
            assignment + 1,
            last,
            endColumn + 1,
            trailing
        );
        m_brokeUngrouped |= right.brokeUngrouped();

        // A member call keeps its head on the assignment line while that
        // head fits `wrapBegin`.
        const QList<int > valueOperators = right.chainOperators(
            assignment + 1,
            last
        );
        const int firstBreak = value.indexOf('\n');
        bool keepsChainedCall = false;
        // Keeps the opener of a chained member call on the `=` line if it fits.
        if (m_document->token(assignment) == EQ
            && firstBreak >= 0
            && ! valueOperators.isEmpty()
            && isMemberAccess(m_document->token(valueOperators.first()))
        ) {
            const int member = valueOperators.first();
            const int previousOpen = m_document->match(member - 1);
            const QByteArray firstLine = value.left(firstBreak);
            const bool followsCall = m_document->token(member - 1) == RPAREN
                && (previousOpen == assignment + 1
                    || (previousOpen > assignment + 1
                        && right.isListOpen(previousOpen)
                    )
                );
            keepsChainedCall = (followsCall
                    || firstLine.contains('(')
                )
                && endColumn + 1 + textWidth(firstLine) <= wrap;
        }

        // Keeps a call's head on the `=` line when it fits there, hence only
        // its arguments wrap, not the call itself (see `layoutList()`).
        const int valueListOpen = m_document->match(last);
        const bool valueHeadFits = valueOperators.isEmpty()
            && m_document->token(last) == RPAREN
            && valueListOpen > assignment + 1
            && this->isListOpen(valueListOpen)
            && endColumn
                + 1
                + textWidth(
                    this->oneLine(assignment + 1, valueListOpen)
                )
                    <= wrapMax;

        const bool keepsGroupHead = ! keepsChainedCall
            && m_document->token(assignment) == EQ
            && firstBreak >= 0
            && m_document->token(assignment + 1) == LPAREN
            && m_document->match(assignment + 1) == last
            && ! right.isListOpen(assignment + 1)
            && endColumn + 1 + textWidth(value.left(firstBreak)) <= wrap;

        // Keep the assignment head when non-comparison operators break and fit
        // cleanly. Comparisons skip this so whole-value wrap below `=` tries
        // first (before breaking at `>`, `<`, `<=`, `>=`, `==`, or `!=`).
        const bool operatorBreaksFit = firstBreak >= 0
            && ! valueOperators.isEmpty()
            && ! isMemberAccess(m_document->token(valueOperators.first()))
            && comparisonRank(m_document->token(valueOperators.first())) < 0
            && right.operatorLinesFit(
                assignment + 1,
                last,
                valueOperators,
                endColumn + 1,
                trailing
            );

        const bool firstOperandOverflows = ! valueOperators.isEmpty()
            && endColumn
                + 1
                + textWidth(
                    right.oneLine(
                        assignment + 1,
                        valueOperators.first() - 1
                    )
                )
                    > wrapMax;

        // A condition that allows one operand per line keeps the assignment
        // head and breaks at its operators, even when moving below `=` would
        // take fewer lines; an operand that does not fit the head still
        // moves the value below the `=`.
        const bool eachOperandOnLine = ! firstOperandOverflows
            && ! valueOperators.isEmpty()
            && isLogicalOperator(m_document->token(valueOperators.first()))
            && valueOperators.size() + 1
                    > m_conditions->conditionsLimit(
                        assignment + 1,
                        valueOperators.size() + 1
                    );

        // Moves the value one step below an `=` that stands at or past
        // `wrapArgsAt`, or whose first operand does not fit on its line, when
        // it does not fit after the `=` and takes fewer lines below it; an `=`
        // before `wrapArgsAt` with a fitting first operand keeps its value.
        if ( ! isHeadBroken
            && ! operatorBreaksFit
            && ! keepsChainedCall
            && ! keepsGroupHead
            && ! eachOperandOnLine
            && m_document->token(assignment + 1) != LBRACE
            && (value.contains('\n')
                || ! this->fits(endColumn + 1, value, trailing, first)
            )
            && ((firstOperandOverflows
                    && value.contains('\n')
                )
                || reachesWrapArgsAt(m_document, m_conditions, assignment)
            )
        ) {
            const QByteArray belowPad = continuationPad(textWidth(this->pad()));
            FormatExpressionLayout below(
                m_document,
                m_conditions,
                textWidth(belowPad),
                false
            );
            const QByteArray moved = below.layout(
                assignment + 1,
                last,
                textWidth(belowPad),
                trailing
            );
            // Moves a chain below the `=` when it joins into one line there,
            // as the chain rules of the value would join it; and any value
            // that the rules below accept, but a call the rules keep inline
            // while only its arguments wrap (see `layoutList()`).
            const bool moveJoinedChain = ! moved.contains('\n')
                && ! valueOperators.isEmpty()
                && isMemberAccess(
                    m_document->token(valueOperators.first()))
                && m_conditions->joinsChain(
                    assignment + 1,
                    last,
                    valueOperators
                );
            // Moving the value must keep the higher-priority breaks it had:
            // logical operators, ternary branches, and broken call arguments.
            const BreakProfile valueBreaks = breakProfile(value, 0, wrap);
            const BreakProfile movedBreaks = breakProfile(
                moved,
                textWidth(belowPad),
                wrap
            );
            // A call whose arguments wrap again later keeps its priority
            // even when the moved line has no break yet.
            const bool keepsArguments = movedBreaks.arguments
                    >= valueBreaks.arguments
                || movedBreaks.wraps;
            // A comparison break in place is preferred while the first line
            // of the value fits after the `=`, except when its left side does
            // not fit there and the whole comparison fits below the `=` on
            // one line: keeping the left side in one line comes first.
            const int valueFirstBreak = value.indexOf('\n');
            const bool firstLineFits = endColumn
                + 1
                + textWidth(valueFirstBreak < 0 ? value
                                                : value.left(valueFirstBreak))
                    <= wrapMax;
            const bool comparisonBelow = ! valueOperators.isEmpty()
                && comparisonRank(m_document->token(valueOperators.first()))
                        >= 0
                && firstOperandOverflows
                && ! moved.contains('\n')
                && textWidth(belowPad) + textWidth(moved) + trailing <= wrapMax;
            const bool keepsPreferredBreaks = movedBreaks.logical
                    >= valueBreaks.logical
                && movedBreaks.ternary >= valueBreaks.ternary
                && ( ! firstLineFits
                    || movedBreaks.comparison >= valueBreaks.comparison
                    || comparisonBelow
                )
                && keepsArguments;
            if ( ! valueHeadFits
                && keepsPreferredBreaks
                && (moveJoinedChain
                    || (moved.count('\n') < value.count('\n')
                        || ( ! value.contains('\n')
                            && ! moved.contains('\n')
                        )
                    )
                )
            ) {
                m_brokeUngrouped |= below.brokeUngrouped();
                return head + "\n" + belowPad + moved;
            }
        }
        return head + ' ' + value;
    }
    // Delegates non-member binary operator chains to `layoutChain()`.
    if ( ! operators.isEmpty()
        && ! isMemberAccess(m_document->token(operators.first()))
    ) {
        return this->layoutChain(
            first,
            last,
            operators,
            column,
            trailing,
            forceMath
        );
    }
    // Breaks the arguments of the call that leads a member chain, such as
    // `object->find(...)` in `object->find(...).name`, or `Info(...)` in
    // `Info(...).path()` when that call does not fit its line, and keeps the
    // members after it on its closing line; hence the members of the
    // argument stay together.
    const bool builderChain = ! operators.isEmpty()
        && isMemberAccess(m_document->token(operators.first()))
        && ! m_conditions->joinsChain(first, last, operators);
    // Splits the leading call of a member-access chain when its head fits.
    if ( ! operators.isEmpty()
        && isMemberAccess(m_document->token(operators.first()))
    ) {
        // Takes the call before the first member access when that call does
        // not fit its line, else the one before the second member access.
        const bool leadsWithCall = m_document->token(operators.first() - 1)
                == RPAREN
            && m_document->match(operators.first() - 1) > first
            && ! this->fits(
                column,
                this->oneLine(first, operators.first() - 1),
                0,
                first
            );
        const int callIndex = leadsWithCall ? 0 : 1;
        const int callEnd = callIndex < operators.size()
            ? operators.at(callIndex) - 1 : -1;
        const int callOpen = callEnd > 0 ? m_document->match(callEnd) : -1;
        const int nextEnd = callIndex + 1 < operators.size()
            ? operators.at(callIndex + 1) - 1 : last;
        // Leaves a call with adjacent string literals to their own break.
        bool hasAdjacentLiterals = false;
        // Scans the chosen call's tokens for adjacent string literal tokens.
        for (int k = callOpen + 1; callOpen > 0 && k < callEnd; ++k) {
            hasAdjacentLiterals |= m_document->token(k - 1) == STRING_LITERAL
                && m_document->token(k) == STRING_LITERAL;
        }
        // Wraps the leading call's argument list and lays out
        // the trailing chain.
        if (callEnd > 0
            && ! hasAdjacentLiterals
            && m_document->token(callEnd) == RPAREN
            && callOpen > (leadsWithCall ? first : operators.first())
            && this->isListOpen(callOpen)
            && column + textWidth(this->oneLine(first, callOpen))
                <= ( ! builderChain ? wrapMax : wrap)
            && (leadsWithCall
                || ! builderChain
                || m_document->token(nextEnd) != RPAREN
                || m_conditions->argsOver(
                    callOpen,
                    splitArguments(m_document, callOpen, callEnd).size()
                )
            )
        ) {
            const QByteArray call = this->layoutList(
                first,
                callOpen,
                callEnd,
                column
            );
            // Attaches the member suffix when breaking the
            // call introduced lines.
            if (call.contains('\n')) {
                return call + this->layoutChainRest(
                    first,
                    last,
                    operators.mid(callIndex),
                    column,
                    trailing,
                    false,
                    this->chainStepsIn(first, callEnd, call),
                    false,
                    call
                );
            }
        }
    }
    // Adjacent literals are safe places to split an otherwise indivisible
    // call head, without opening each enclosing single-argument call.
    if (operators.isEmpty()) {
        int end = last;
        // Steps back past trailing call or index closers to
        // find literal tokens.
        while (end > first
            && (m_document->token(end) == RPAREN
                || m_document->token(end) == RBRACK
            )
        ) {
            --end;
        }
        // Splits concatenated trailing string literals across
        // continuation lines.
        if (m_document->token(end) == STRING_LITERAL) {
            QByteArray parts;
            int start = first;
            int atColumn = column;
            const QByteArray continuation = continuationPad(
                textWidth(this->pad())
            );
            // Scans forward for adjacent string literals where a split belongs.
            for (int i = first + 1; i <= end; ++i) {
                // Skips token pairs other than adjacent string literals.
                if (m_document->token(i - 1) != STRING_LITERAL
                    || m_document->token(i) != STRING_LITERAL
                ) {
                    continue;
                }
                // Keeps the break where `wrapStringLines` starts a new
                // literal for a line at least that many characters long.
                const bool wrapStringBreak = wrapStringLines > 0
                    && stringLiteralEndsWithNewline(m_document, i - 1)
                    && stringLiteralFirstPartLength(m_document, i)
                            >= wrapStringLines;
                // Splits where the line with the next literal passes
                // `wrapMax`.
                const QByteArray line = this->oneLine(start, i);
                const bool widthBreak = atColumn + textWidth(line) + trailing
                        > wrapMax;
                if ( ! wrapStringBreak && ! widthBreak) {
                    continue;
                }
                parts += this->oneLine(start, i - 1) + '\n' + continuation;
                start = i;
                atColumn = textWidth(continuation);
            }
            // Returns the split string concatenation when at
            // least one break hit.
            if (start != first) {
                return parts + this->oneLine(start, last);
            }
        }
    }
    // Delegates parenthesized expressions, with unary `!` signs in front, to
    // `layoutGroup()`.
    int groupFirst = first;
    while (groupFirst < last
        && m_document->token(groupFirst) == NOT
    ) {
        ++groupFirst;
    }
    if (m_document->token(groupFirst) == LPAREN
        && m_document->match(groupFirst) == last
    ) {
        const QByteArray prefix = groupFirst > first
            ? this->oneLine(first, groupFirst - 1) + ' ' : QByteArray();
        return prefix + this->layoutGroup(
            groupFirst,
            last,
            column + textWidth(prefix),
            trailing
        );
    }
    const Token closer = m_document->token(last);
    const int open = m_document->match(last);
    // Formats trailing call or initializer lists when the token before fits.
    if ((closer == RPAREN
            || closer == RBRACE
        )
        && open > first
        && this->isListOpen(open)
    ) {
        bool chainedCall = false;
        // Checks whether a preceding member access follows another call.
        for (int k = first; k < open; ++k) {
            const int previousOpen = m_document->match(k - 1);
            // Stops on `.` or `->` immediately following a matched list opener.
            if (isMemberAccess(m_document->token(k))
                && m_document->token(k - 1) == RPAREN
                && previousOpen > first
                && this->isListOpen(previousOpen)
            ) {
                chainedCall = true;
                break;
            }
        }
        const bool startsStatement = m_document->headStart(first) == first;
        const bool followsAssignment = isAssignmentOperator(
            m_document->token(first - 1)
        );
        const int headLimit = ! builderChain
            || startsStatement
            ? wrapMax : wrap;
        const QList<QPair<int, int > > items = splitArguments(
            m_document,
            open,
            last
        );
        // Wraps the trailing member call directly when it leads a
        // non-builder chain.
        if (closer == RPAREN
            && ! operators.isEmpty()
            && isMemberAccess(m_document->token(operators.first()))
            && ! chainedCall
            && (startsStatement
                || followsAssignment
                || ! builderChain
                || (operators.size() == 1
                    && ! isBroken
                )
            )
            && column + textWidth(this->oneLine(first, open)) <= headLimit
        ) {
            // Keeps single non-chain call arguments inline up to `(` when
            // they break cleanly inside, matching `args-wrap`.
            if (items.size() == 1
                && ! this->mayBreakList(open, 1)
                && ! this->hasChain(
                    items.first().first,
                    items.first().second
                )
            ) {
                const QByteArray head = this->oneLine(first, open);
                const QPair<int, int > & item = items.first();
                const int itemOpen = m_document->match(item.second);
                const bool innerHeadFits = m_document->token(item.second)
                        != RPAREN
                    || itemOpen <= item.first
                    || ! this->isListOpen(itemOpen)
                    || column + textWidth(head)
                        + textWidth(this->oneLine(item.first, itemOpen))
                            <= wrap;
                // Formats inside the inner call when its head fits `wrap`.
                if (innerHeadFits) {
                    const QByteArray laid = this->layout(
                        item.first,
                        item.second,
                        column + textWidth(head),
                        trailing + 1
                    );
                    // Returns combined result once the inner call wrapped.
                    if (laid.contains('\n')) {
                        return head + laid + ')';
                    }
                }
            }
            return this->layoutList(first, open, last, column);
        }
        // Leaves single string-literal calls unchanged by expression wrapping.
        if (items.size() == 1
            && items.first().first == items.first().second
            && m_document->token(items.first().first) == STRING_LITERAL
        ) {
            return text;
        }
        // Propagates member-chain breaks inside single-arg wrapper calls.
        if (operators.isEmpty()
            && items.size() == 1
            && column + textWidth(this->oneLine(first, open)) < wrap
        ) {
            const QPair<int, int > item = items.first();
            const QList<int > nestedOperators = this->chainOperators(
                item.first,
                item.second
            );
            const bool isMemberChain = ! nestedOperators.isEmpty()
                && isMemberAccess(m_document->token(nestedOperators.first()));
            const int nestedOpen = m_document->match(item.second);
            const QList<QPair<int, int > > nestedItems = isMemberChain
                && m_document->token(item.second) == RPAREN
                && nestedOpen > item.first
                ? splitArguments(m_document, nestedOpen, item.second)
                : QList<QPair<int, int > >();
            const bool endsWithChain = nestedItems.size() > 1
                && this->hasChain(
                    nestedItems.last().first,
                    nestedItems.last().second)
                && ! this->hasChain(
                    nestedItems.first().first,
                    nestedItems.first().second
                );
            // Lays out the single inner member-chain argument only when that
            // chain cannot stay whole on a line of its own below the opening,
            // so that a chain rooted at a plain name keeps its members
            // together there, and a chain rooted at a call keeps breaking
            // its members unless the chain rules join it.
            const bool nestedFitsBelow = this->fits(
                textWidth(this->pad()) + 4,
                this->oneLine(item.first, item.second),
                1 + trailing,
                first
            );
            const bool rootedAtCall = ! nestedOperators.isEmpty()
                && m_document->token(nestedOperators.first() - 1) == RPAREN;
            const bool chainStaysWhole = nestedFitsBelow
                && ( ! rootedAtCall
                    || m_conditions->joinsChain(
                        item.first,
                        item.second,
                        nestedOperators
                    )
                );
            if (isMemberChain && ! endsWithChain && ! chainStaysWhole) {
                const QByteArray head = this->oneLine(first, open);
                const QByteArray nested = this->layout(
                    item.first,
                    item.second,
                    column + textWidth(head),
                    1 + trailing
                );
                // Re-indents when wrapping the inner chain added line breaks.
                if (nested.contains('\n')) {
                    const bool root = true;
                    const bool compact = compactAlwaysAt(
                        m_document,
                        m_document->symbols().at(open).from,
                        Q_NULLPTR,
                        &root
                    );
                    // Breaks a nested call's arguments one step deeper, and
                    // closes this call on a line of its own, when that call
                    // leads the argument's member chain.
                    const int itemOperator = nestedOperators.first();
                    const int itemCall = m_document->match(
                        itemOperator - 1
                    );
                    // Steps inner call arguments deeper if its
                    // head broke after `(`.
                    if ( ! compact
                        && m_document->token(itemOperator - 1) == RPAREN
                        && itemCall > item.first
                        && nested.left(nested.indexOf('\n')).endsWith('(')
                    ) {
                        ++m_paddingLevel;
                        const QByteArray deeper = this->layout(
                            item.first,
                            item.second,
                            column + textWidth(head),
                            0
                        );
                        --m_paddingLevel;
                        return head
                            + deeper
                            + '\n'
                            + this->pad()
                            + m_document->lexem(last);
                    }
                    // Keeps the wrapped chain on the head line only when its
                    // first line still fits after that head, so that a long
                    // call head breaks the list at its opening instead.
                    if (this->fits(
                        column + textWidth(head),
                        nested.left(nested.indexOf('\n')),
                        0,
                        first
                    )) {
                        return head + nested + m_document->lexem(last);
                    }
                }
            }
        }
        const bool endsInChain = ! items.isEmpty()
            && this->hasChain(items.last().first, items.last().second);
        const bool chainMayBreak = endsInChain
            && (m_document->symbolLine(open) == m_document->symbolLine(last)
                || m_document->symbolLine(items.first().first)
                        > m_document->symbolLine(open)
            )
            && ( ! m_conditions->argsOverIsRule(open)
                || m_conditions->argsOver(open, items.size())
            );
        const bool chainHeadFits =
            column + textWidth(this->oneLine(first, open)) <= wrap;
        const bool chainTailFits = operators.size() == 1
            && this->fits(
                textWidth(this->pad()) + 4,
                this->oneLine(operators.last(), last),
                trailing,
                first
            );
        // Lays out the call or brace list when chain rules and arg rules allow.
        if ((operators.isEmpty()
                || ! (builderChain
                    && chainedCall
                    && ( ! chainHeadFits
                        || (chainTailFits
                            && ! m_conditions->argsOver(open, items.size())
                        )
                    )
                )
            )
            && (chainMayBreak
                || (this->mayBreakList(open, items.size())
                    && (operators.isEmpty()
                        || items.size() > 1
                    )
                )
            )
        ) {
            const QByteArray list = this->layoutList(
                first,
                open,
                last,
                column
            );
            // Uses the list layout unless an unsplit operator
            // chain kept 1 line.
            if (operators.isEmpty() || list.contains('\n')) {
                return list;
            }
        }
        // A short call head may keep its arguments on the opening line,
        // while an adjacent-literal expression in its last argument still
        // needs to break. Lay out that argument at its actual column.
        if (operators.isEmpty() && ! items.isEmpty()) {
            const QPair<int, int > item = items.last();
            bool adjacentLiterals = false;
            // Detects adjacent string literals in the trailing argument.
            for (int i = item.first + 1; i <= item.second; ++i) {
                adjacentLiterals |= m_document->token(i - 1) == STRING_LITERAL
                    && m_document->token(i) == STRING_LITERAL;
            }
            // Wraps the trailing adjacent-literal argument at
            // its inline column.
            if (adjacentLiterals) {
                QByteArray head = this->oneLine(first, item.first - 1);
                // Re-adds a separating space right after an
                // argument-list comma.
                if (m_document->token(item.first - 1) == COMMA) {
                    head += ' ';
                }
                ++m_paddingLevel;
                const QByteArray itemText = this->layout(
                    item.first,
                    item.second,
                    column + textWidth(head),
                    trailing + 1
                );
                --m_paddingLevel;
                // Returns the call with wrapped last argument
                // if lines were added.
                if (itemText.contains('\n')) {
                    return head + itemText + m_document->lexem(last);
                }
            }
        }
    }
    // Splits non-empty operator chains as a fallback when no call list applied.
    if ( ! operators.isEmpty()) {
        return this->layoutChain(
            first,
            last,
            operators,
            column,
            trailing,
            forceMath
        );
    }
    // Wraps overflowing or rule-forced parenthesized groups as a fallback.
    if (m_document->token(first) == LPAREN
        && m_document->match(first) == last
        && ! this->isListOpen(first)
        && ( ! this->fits(column, text, trailing, first)
            || this->logicalGroupNeedsBreak(first, last, column)
        )
    ) {
        return this->layoutGroup(first, last, column, trailing);
    }
    return text;
}

/*!
    Builds the text of a list, broken as the class describes even when it
    fits one line: its head runs from the token @p first up to its opening
    bracket at @p open, and its closing bracket is at @p close. With
    @p keepsLines set, a list that spans lines, each item whole on one line,
    keeps the items that share a line together where they fit, wherever its
    first item starts. A positive @p joinCount lets that many items share a
    line, where `[Structure] joinArgs` would decide (see layoutArray()).
    A positive @p extraPad adds that many indentation steps to the items.
*/
QByteArray FormatExpressionLayout::layoutList(
        int first,
        int open,
        int close,
        int column,
        bool keepsLines,
        int joinCount,
        int extraPad)
{
    const int offset = m_document->symbols().at(first).from;
    const int wrap = wrapColumn(m_document, offset);
    const QList<QPair<int, int > > items = splitArguments(
        m_document,
        open,
        close
    );
    const bool isBrace = m_document->token(open) == LBRACE;
    const LogicalLimitGuard limitGuard(
        &m_logicalBundleLimit,
        ! isBrace
            && conditionsPerAt(m_document, offset) != QLL("pair-root")
            ? 0 : m_logicalBundleLimit
    );
    QByteArray head = open > first ? this->oneLine(first, open - 1)
                                   : QByteArray();
    // Keeps a single separating space before `{` in brace initializers.
    if (isBrace && ! head.isEmpty() && ! head.endsWith(' ')) {
        head += ' ';
    }
    head += m_document->lexem(open);
    const QByteArray closer = m_document->lexem(close);
    // Returns immediately when the bracket pair holds no elements.
    if (items.isEmpty()) {
        return head + closer;
    }
    const Token afterClose = close + 1 < m_document->symbols().size()
        ? m_document->token(close + 1) : NOTOKEN;
    const bool conditionCloser = ! isBrace
        && afterClose != DOT
        && afterClose != ARROW
        && ! m_document->hasCommentBetween(
            m_document->symbolEnd(items.last().second),
            m_document->symbols().at(close).from
        )
        && isCallInConditionChain(m_document, open)
        && compactAlwaysAt(
            m_document,
            m_document->symbols().at(open).from
        );

    int question = -1;
    int colon = -1;
    const QPair<int, int > firstItem = items.first();
    // Starts inline with the opening `(` when the first arg is a ternary
    // whose condition fits before `wrap` and args are not forced over-limit.
    if ( ! isBrace
        && findTernary(
            m_document,
            firstItem.first,
            firstItem.second,
            &question,
            &colon
        )
        && question > firstItem.first
        && column + textWidth(head) + textWidth(
            this->oneLine(firstItem.first, question - 1)
        )
            <= wrap
        && ! m_conditions->argsOver(open, items.size())
    ) {
        m_paddingLevel += extraPad;
        // Steps deeper when more arguments follow the inline first ternary.
        if (items.size() > 1) {
            ++m_paddingLevel;
        }
        const QByteArray item = this->layout(
            firstItem.first,
            firstItem.second,
            column + textWidth(head),
            items.size() == 1 ? 0 : 1
        );
        // Restores the argument step added for multi-argument calls.
        if (items.size() > 1) {
            --m_paddingLevel;
        }
        // Commits the ternary-first layout when the first item or tail broke.
        if (item.contains('\n')
            || (items.size() > 1
                && this->fits(column + textWidth(head), item, 1, first)
            )
        ) {
            QByteArray text = head + item;
            // Appends remaining arguments laid out on continuation lines below.
            if (items.size() > 1) {
                text += ','
                    + this->layoutArray(
                        open,
                        close,
                        items.mid(1),
                        false,
                        1,
                        0
                    );
            }
            m_paddingLevel -= extraPad;
            const int suffixWidth = afterClose == SEMIC ? 1 : 0;
            // Keeps closing `)` inline for single fitting args
            // or condition calls.
            if (conditionCloser
                || (items.size() == 1
                    && lastLineWidth(text) + textWidth(closer) + suffixWidth
                        <= wrapMaxAt(
                            m_document,
                            m_document->symbols().at(open).from
                        )
                )
            ) {
                return text + closer;
            }
            return text + '\n' + closingChainPad(
                    m_document,
                    close,
                    this->pad())
                + closer;
        }
        m_paddingLevel -= extraPad;
    }

    // Breaks after the opening, keeping the user's line groups when every
    // item sits on one line, and the first item starts below the opening,
    // or the list spans lines while the caller asks to keep them.
    const bool isBroken = m_document->symbolLine(items.first().first)
            != m_document->symbolLine(open);
    const bool spansLines = m_document->symbolLine(close)
            != m_document->symbolLine(open);
    bool isWhole = true;
    // Verifies no element in `items` already wraps across
    // multiple source lines.
    const int itemsCount = items.size();
    for (int i = 0; i < itemsCount; ++i) {
        const QPair<int, int > & item = items.at(i);
        isWhole = isWhole
            && m_document->symbolLine(item.first)
                == m_document->symbolEndLine(item.second);
    }
    m_paddingLevel += extraPad;
    const QByteArray body = head + this->layoutArray(
        open,
        close,
        items,
        isWhole
            && (isBroken
                || (keepsLines
                    && spansLines
                )
            ),
        0,
        joinCount
    );
    m_paddingLevel -= extraPad;
    // Keeps closing `)` inline inside condition chains or fitting chain calls.
    if (conditionCloser
        || (precedingChainOperator(m_document, close + 1) >= 0
            && lastLineWidth(body) + textWidth(closer)
                <= wrapColumn(
                    m_document,
                    m_document->symbols().at(open).from
                )
        )
    ) {
        return body + closer;
    }
    return body + "\n" + closingChainPad(m_document, close, this->pad())
        + closer;
}

/*!
    Builds the text of the tokens @p first up to @p last on one line: the
    spaces between tokens as the file has them, a line break turned into one
    space (or none, inside the brackets and before a comma).
*/
QByteArray FormatExpressionLayout::oneLine(
        int first,
        int last
    ) const
{
    return oneLineTokens(m_document, first, last);
}

/*!
    Builds a chained ternary (`c0 ? t0 : c1 ? t1 : ...`) from @p first up to
    @p last, returning an empty byte array when @p first..@p last holds at
    most one ternary operator.

    ```
    // Chained ternary layout:
    return a ? firstBranch : b
        ? secondBranch
        : fallback;
    ```
*/
QByteArray FormatExpressionLayout::layoutTernaryChain(
        int first,
        int last,
        int column,
        int trailing)
{
    struct TernaryLink
    {
        int first;
        int question;
        int colon;
    };
    QList<TernaryLink > links;
    int cursor = first;
    int q = -1;
    int c = -1;
    // Collects successive top-level `?` / `:` pairs across chained branches.
    while (findTernary(m_document, cursor, last, &q, &c)
        && q > cursor
        && c > q + 1
        && c < last
    ) {
        TernaryLink link;
        link.first = cursor;
        link.question = q;
        link.colon = c;
        links << link;
        cursor = c + 1;
    }
    // Falls back to single-ternary layout when fewer than two links exist.
    if (links.size() < 2) {
        return QByteArray();
    }
    // Rejects two-link chains whose middle condition mixes outer `&&`/`||`.
    if (links.size() == 2) {
        const FormatConditionLayout nestedLayout(
            m_document,
            m_conditions
        );
        // Leaves mixed logical-plus-ternary chains to standard condition wrap.
        if ( ! nestedLayout.operators(
                links.at(0).colon,
                links.at(1).question
            ).isEmpty()
        ) {
            return QByteArray();
        }
    }

    const int offset = m_document->symbols().at(first).from;
    const int wrap = wrapColumn(m_document, offset);
    const int wrapMax = wrapMaxAt(m_document, offset);
    const int wrapTernary = wrapTernaryAt(m_document, offset);
    const FormatFileConfig &fileConfig = m_document->configAt(offset);
    const QByteArray flat = this->oneLine(first, last);
    // Returns one line directly when the whole ternary chain fits `wrapMax`.
    if ( ! fileConfig.wrapTernaryCondition
        && column + textWidth(flat) + trailing <= wrapTernary
    ) {
        return flat;
    }

    const int baseIndent = textWidth(this->pad());
    const FormatConditionLayout conditionLayout(
        m_document,
        m_conditions
    );
    const QByteArray head0 = this->oneLine(
        links.first().first,
        links.first().question - 1
    );
    const QByteArray mid0 = "? "
        + this->oneLine(
            links.first().question + 1,
            links.first().colon - 1
        );
    const QByteArray nextCond0 = this->oneLine(
        links.at(1).first,
        links.at(1).question - 1
    );
    QByteArray result;
    int startLink = 0;
    int stepIndent = continuationIndent(baseIndent);
    // Keeps `c0 ? t0 : c1` together on the opening line when it fits `wrap`.
    if ( ! fileConfig.wrapTernaryCondition
        && fileConfig.joinTernary
        && column + textWidth(head0 + " " + mid0 + " : " + nextCond0) <= wrap
    ) {
        result = head0 + " " + mid0 + " : " + nextCond0;
        startLink = 1;
    } else {
        QByteArray laidHead = head0;
        // Splits the initial ternary condition head when it passes `wrap`.
        if (column + textWidth(head0) > wrap) {
            const QList<QByteArray > headLines = conditionLayout.layoutHead(
                links.first().first,
                links.first().question - 1,
                baseIndent,
                column
            );
            // Uses `headLines()` split when condition
            // formatting broke the head.
            if (headLines.size() > 1) {
                laidHead = headLines.first();
                // Appends wrapped condition continuation lines onto `laidHead`.
                const int headLinesCount = headLines.size();
                for (int h = 1; h < headLinesCount; ++h) {
                    laidHead += '\n' + headLines.at(h);
                }
            } else if (column + textWidth(head0) > wrapMax) {
                // Falls back to expression layout when head
                // still exceeds limit.
                laidHead = this->layout(
                    links.first().first,
                    links.first().question - 1,
                    column,
                    0
                );
            }
        }
        result = laidHead;
    }

    // Emits each remaining ternary link, stepping indentation deeper per hop.
    const int linksCount = links.size();
    for (int i = startLink; i < linksCount; ++i) {
        const TernaryLink & link = links.at(i);
        const QByteArray stepPad(
            stepIndent,
            ' '
        );
        QByteArray mid = "? "
            + this->oneLine(link.question + 1, link.colon - 1);
        // Wraps the `?` true-branch expression if it overflows `wrapMax`.
        if (stepIndent + textWidth(mid) > wrapTernary) {
            const int savedPad = m_paddingLevel;
            m_paddingLevel = qMax(0, (stepIndent - m_indent) / 4);
            mid = "? " + this->layout(
                link.question + 1,
                link.colon - 1,
                stepIndent + 2,
                i + 1 < links.size() ? 0 : trailing
            );
            m_paddingLevel = savedPad;
        }
        result += '\n' + stepPad + mid;
        // Decides whether the `:` branch opens the next link's
        // condition or tail.
        if (i + 1 < links.size()) {
            const TernaryLink & next = links.at(i + 1);
            const QByteArray nextCond = this->oneLine(
                next.first,
                next.question - 1
            );
            // Keeps `: nextCond` inline on the `?` branch line when it fits.
            if (fileConfig.joinTernary
                && ! mid.contains('\n')
                && stepIndent + textWidth(mid) + 3 + textWidth(nextCond) <= wrap
            ) {
                result += " : " + nextCond;
            } else {
                const QList<QByteArray > condLines = conditionLayout.layoutHead(
                    next.first,
                    next.question - 1,
                    stepIndent,
                    stepIndent + 2
                );
                QByteArray laidCond = nextCond;
                // Formats the chained condition across lines when split needed.
                if (condLines.size() > 1) {
                    laidCond = condLines.first();
                    // Joins condition continuation lines onto `laidCond`.
                    const int condLinesCount = condLines.size();
                    for (int h = 1; h < condLinesCount; ++h) {
                        laidCond += '\n' + condLines.at(h);
                    }
                } else if (stepIndent + 2 + textWidth(nextCond) > wrapTernary) {
                    // Wraps the condition expression when it
                    // overflows `wrapMax`.
                    const int savedPad = m_paddingLevel;
                    m_paddingLevel = qMax(0, (stepIndent - m_indent) / 4);
                    laidCond = this->layout(
                        next.first,
                        next.question - 1,
                        stepIndent + 2,
                        0
                    );
                    m_paddingLevel = savedPad;
                }
                result += '\n' + stepPad + ": " + laidCond;
            }
            stepIndent = continuationIndent(stepIndent);
        } else {
            const QByteArray fallback = this->oneLine(
                link.colon + 1,
                last
            );
            // Keeps `: fallback` inline on `?` line when both fit `wrapMax`.
            if (fileConfig.joinTernary
                && ! mid.contains('\n')
                && stepIndent + textWidth(mid) + 3 + textWidth(fallback) + trailing
                    <= wrapTernary
            ) {
                result += " : " + fallback;
            } else {
                QByteArray tail = fallback;
                // Wraps the final fallback branch if it exceeds `wrapMax`.
                if (stepIndent + 2 + textWidth(fallback) + trailing
                        > wrapTernary
                ) {
                    const int savedPad = m_paddingLevel;
                    m_paddingLevel = qMax(0, (stepIndent - m_indent) / 4);
                    tail = this->layout(
                        link.colon + 1,
                        last,
                        stepIndent + 2,
                        trailing
                    );
                    m_paddingLevel = savedPad;
                }
                result += '\n' + stepPad + ": " + tail;
            }
        }
    }
    return result;
}

/*!
    Tells whether the tokens @p first up to @p last hold a binary chain
    operator at any depth, an operator that operatorPrecedence() ranks.
*/
bool FormatExpressionLayout::hasChain(
        int first,
        int last
    ) const
{
    // Scans every token pair for a binary operator after an operand end.
    for (int i = first + 1; i <= last; ++i) {
        // Returns true immediately on any valid binary chain operator.
        if (operatorPrecedence(m_document->token(i)) > 0
            && isOperandEnd(m_document->token(i - 1))
        ) {
            return true;
        }
    }
    return false;
}

/*!
    Tells whether the tokens @p first up to @p last hold a chain that this
    class lays out at their top: binary operators outside of every bracket,
    or a call or brace list whose last item holds such a chain in turn.
*/
bool FormatExpressionLayout::hasOuterChain(
        int first,
        int last
    ) const
{
    // Accepts immediately when the top level already contains chain operators.
    if ( ! this->chainOperators(first, last).isEmpty()) {
        return true;
    }
    int question = -1;
    int colon = -1;
    // Treats parenthesized comparison or logical ternary heads as outer chains.
    if (findTernary(m_document, first, last, &question, &colon)
        && question > first
        && colon > question + 1
        && colon < last
    ) {
        const int headEnd = question - 1;
        const int headOpen = m_document->match(headEnd);
        // Recognizes `(...) ?` or `= (...) ?` heads so `layout()` wraps them.
        if (m_document->token(headEnd) == RPAREN
            && headOpen >= first
            && ! this->isListOpen(headOpen)
            && (headOpen == first
                || m_document->token(headOpen - 1) == EQ
                || m_document->token(headOpen - 1) == RETURN
            )
        ) {
            return true;
        }
    }
    const Token closer = m_document->token(last);
    const int open = m_document->match(last);
    // Rejects non-list expressions once no direct operators or head group hit.
    if ((closer != RPAREN
            && closer != RBRACE
        )
        || open <= first
        || ! this->isListOpen(open)
    ) {
        return false;
    }
    const QList<QPair<int, int > > items = splitArguments(
        m_document,
        open,
        last
    );
    return ! items.isEmpty()
        && this->hasOuterChain(items.last().first, items.last().second);
}

/*!
    Lists the binary operators of the loosest level among the tokens
    @p first up to @p last, outside of every bracket and template argument
    list; none when a `?`, a comma, or a `;` sits at that depth, since a
    break there reads as a broken operand.

    ```
    // Mixed `+` and `>` prefers breaking at the looser `>` (rank 7 < rank 9):
    && column + textWidth(oneLine) + (afterClose == SEMIC ? 1 : 0)
            > wrapMaxAt(source, from);
    ```
*/
QList<int > FormatExpressionLayout::chainOperators(
        int first,
        int last
    ) const
{
    QList<int > operators;
    int loosest = 0;
    int angles = 0;
    int assignment = -1;
    // Walks top-level tokens, tracking loosest binary rank or assignment.
    for (int i = first; i <= last; ++i) {
        const Token token = m_document->token(i);
        const int match = m_document->match(i);
        // Jumps past nested bracket groups so inner operators stay scoped.
        if ((token == LPAREN
                || token == LBRACK
                || token == LBRACE
            )
            && match > i
        ) {
            i = match;
            continue;
        }
        // Skips a comma of template arguments, which belongs to a type.
        if (token == COMMA && angles > 0) {
            continue;
        }
        // Aborts when a top-level ternary, comma, or semicolon appears.
        if (token == QUESTION || token == COMMA || token == SEMIC) {
            return QList<int >();
        }
        // Jumps over matched template `<...>` lists after a type identifier.
        if (token == LANGLE
            && i > first
            && m_document->token(i - 1) == IDENTIFIER
        ) {
            const int close = templateClose(m_document, i, last + 1);
            // Skips to the template closer `>` when balanced within `last`.
            if (close > i) {
                i = close;
                continue;
            }
        }
        // Unwinds open fallback template depth on closing `>` or `>>`.
        if (angles > 0 && (token == RANGLE || token == GTGT)) {
            angles -= token == GTGT ? 2 : 1;
            continue;
        }
        // Captures the first top-level assignment operator outside templates.
        if (angles == 0
            && i > first
            && i < last
            && assignment < 0
            && isAssignmentOperator(token)
            && isOperandEnd(m_document->token(i - 1))
        ) {
            assignment = i;
            continue;
        }
        // Ignores operators on the right-hand side once an assignment is seen.
        if (assignment >= 0) {
            continue;
        }
        // Assigns relational rank 7 to `<` and `>` here after template
        // filtering, because `operatorPrecedence()` returns 0 to protect
        // template brackets.
        const int rank = isMemberAccess(token)
            ? MemberAccessRank
            : ((token == LANGLE || token == RANGLE)
                ? 7 : operatorPrecedence(token));
        // Skips non-binary tokens or unary operators not after an operand end.
        if (rank == 0
            || i == first
            || ! isOperandEnd(m_document->token(i - 1))
        ) {
            continue;
        }
        // Resets the operator list when a strictly looser
        // precedence rank appears.
        if (loosest == 0 || rank < loosest) {
            loosest = rank;
            operators.clear();
        }
        // Collects all operators tying the loosest rank at this level.
        if (rank == loosest) {
            operators << i;
        }
    }
    return assignment >= 0 ? QList<int >() << assignment : operators;
}

/*!
    Finds the opening parenthesis when the entire operand is a call, including
    calls through a member, so that its arguments can wrap at this level.
*/
int FormatExpressionLayout::operandCall(
        int first,
        int last
    ) const
{
    const int open = m_document->match(last);
    // Rejects operands that do not end in a matched call parenthesis.
    if (m_document->token(last) != RPAREN
        || open <= first
        || ! this->isListOpen(open)
    ) {
        return -1;
    }
    const QList<int > operators = this->chainOperators(first, last);
    return operators.isEmpty()
        || isMemberAccess(m_document->token(operators.first()))
        ? open : -1;
}

/*!
    Checks the width of each operand with its operator on a continuation
    line and the first operand at the original column.
*/
bool FormatExpressionLayout::logicalGroupNeedsBreak(
        int first,
        int last,
        int column
    ) const
{
    // Guards against empty or single-token slices.
    if (first < 0 || last <= first) {
        return false;
    }
    const int offset = m_document->symbols().at(first).from;
    // Applies condition bundle count rules only under `[Structure] target = any`.
    if ( ! codeTargetAnyAt(m_document, offset)) {
        return false;
    }
    int innerFirst = first;
    int innerLast = last;
    // Strips leading unary `!` tokens before an enclosing group paren.
    while (innerFirst < innerLast
        && m_document->token(innerFirst) == NOT
    ) {
        ++innerFirst;
    }
    // Unwraps grouping parentheses around the inner logical operand list.
    if (m_document->token(innerFirst) == LPAREN
        && m_document->match(innerFirst) == innerLast
        && ! this->isListOpen(innerFirst)
    ) {
        ++innerFirst;
        --innerLast;
    }
    const QList<int > ops = this->chainOperators(innerFirst, innerLast);
    // Looks for a parenthesized logical group inside another operator chain.
    if (ops.isEmpty()
        || ! isLogicalOperator(m_document->token(ops.first()))
    ) {
        int sliceFirst = innerFirst;
        const int opsCount = ops.size();
        for (int k = 0; k <= opsCount; ++k) {
            const int sliceLast = k < opsCount ? ops.at(k) - 1 : innerLast;
            int start = sliceFirst;
            while (start < sliceLast
                && m_document->token(start) == NOT
            ) {
                ++start;
            }
            if (start < sliceLast
                && m_document->token(start) == LPAREN
                && m_document->match(start) == sliceLast
                && this->logicalGroupNeedsBreak(start, sliceLast, column)
            ) {
                return true;
            }
            if (k < opsCount) {
                sliceFirst = ops.at(k) + 1;
            }
        }
        return false;
    }
    const QString per = conditionsPerAt(m_document, offset);
    // Defers `wrapConditionsPer = line` checks to line-by-line bundling.
    if (per == QLL("line")) {
        return false;
    }
    const bool hasOuterPair = innerFirst > first
        && m_document->token(innerFirst - 1) == LPAREN;
    // Forces a break when inherited limit is 1 at root or ungrouped bundle.
    if (m_logicalBundleLimit == 1
        && (per == QLL("pair-root")
            || (per == QLL("pair-bundle")
                && ! hasOuterPair
            )
        )
    ) {
        return true;
    }
    const int wrapMax = wrapMaxAt(m_document, offset);
    const qreal remaining = 100.0 * (wrapMax - column) / wrapMax;
    const int queryToken = innerFirst > first
        && m_document->token(innerFirst - 1) == LPAREN
        ? innerFirst - 1 : first;
    // Counts the operands of this chain's top-level operators; `per` can
    // name a wider range whose operand count differs.
    const int opsCount = ops.size() + 1;
    const int limit = m_conditions->conditionsLimit(
        queryToken,
        opsCount,
        remaining
    );
    // Allows the bundle to stay flat when no positive limit applies.
    if (limit <= 0) {
        return false;
    }
    // `count` is the operand count of the configured `per` range, which can
    // include nested groups beyond `opsCount`.
    qreal count = opsCount;
    m_conditions->conditionCount(queryToken, per, &opsCount, &count);
    return count > limit;
}

/*!
    Determines the effective logical bundle operand limit for @p operators
    starting at @p first from @p column under `[Structure] target = any`.
*/
int FormatExpressionLayout::bundleForceLimit(
        int first,
        const QList<int > & operators,
        int column
    ) const
{
    // Preserves inherited limit for non-logical operator chains.
    if (operators.isEmpty()
        || ! isLogicalOperator(m_document->token(operators.first()))
    ) {
        return m_logicalBundleLimit;
    }
    const int offset = m_document->symbols().at(first).from;
    // Preserves inherited limit unless `target = any` enables bundle limits.
    if ( ! codeTargetAnyAt(m_document, offset)) {
        return m_logicalBundleLimit;
    }
    const QString per = conditionsPerAt(m_document, offset);
    // Propagates forced 1-per-line mode down into
    // `pair-bundle` and `pair-root`.
    if (m_logicalBundleLimit == 1
        && (per == QLL("pair-bundle")
            || per == QLL("pair-root")
        )
    ) {
        return 1;
    }
    const int wrapMax = wrapMaxAt(m_document, offset);
    const qreal remaining = 100.0 * (wrapMax - column) / wrapMax;
    const int opsCount = operators.size() + 1;
    const int limit = m_conditions->conditionsLimit(
        first,
        opsCount,
        remaining
    );
    qreal count = opsCount;
    m_conditions->conditionCount(first, per, &opsCount, &count);
    return limit > 0 && count > limit ? 1 : m_logicalBundleLimit;
}

/*!
    Tells whether breaking solely before each operator of @p operators
    keeps the first operand at @p column and each continuation operand within
    `[Structure] wrapMax`.
*/
bool FormatExpressionLayout::operatorLinesFit(
        int first,
        int last,
        const QList<int > & operators,
        int column,
        int trailing
    ) const
{
    const int firstOperator = operators.first();
    bool breaksFit = this->fits(
        column,
        this->oneLine(first, firstOperator - 1),
        0,
        first
    );
    const int stepColumn = continuationIndent(textWidth(this->pad()));
    // Checks that each operator-led continuation line fits at `stepColumn`.
    const int operatorsCount = operators.size();
    for (int k = 0; k < operatorsCount && breaksFit; ++k) {
        const int operandLast = k + 1 < operators.size()
            ? operators.at(k + 1) - 1 : last;
        breaksFit = this->fits(
            stepColumn,
            this->oneLine(operators.at(k), operandLast),
            k + 1 == operators.size() ? trailing : 0,
            first
        );
    }
    return breaksFit;
}

/*!
    Builds the text of the chain from the token @p first up to @p last,
    whose loosest operators are @p operators, written from the column
    @p column with @p trailing more columns after it, when it does not fit
    one line (see the class).

    ```
    // Relational comparison break (`>`, `<`, `<=`, `>=`) takes an extra step:
    && column + textWidth(oneLine) + (afterClose == SEMIC ? 1 : 0)
            > wrapMaxAt(source, from);
    ```
*/
QByteArray FormatExpressionLayout::layoutChain(
        int first,
        int last,
        const QList<int > & operators,
        int column,
        int trailing,
        bool forceMath)
{
    const LogicalLimitGuard limitGuard(
        &m_logicalBundleLimit,
        this->bundleForceLimit(first, operators, column)
    );
    const int offset = m_document->symbols().at(first).from;
    const int wrap = wrapColumn(m_document, offset);
    const int wrapMax = wrapMaxAt(m_document, offset);
    // Lay out a parenthesized binary chain before its following member chain.
    const int firstMember = operators.first();
    const int groupClose = firstMember - 1;
    // Breaks an enclosing `(a op b).member()` group before
    // formatting its suffix.
    if (isMemberAccess(m_document->token(firstMember))
        && m_document->token(first) == LPAREN
        && m_document->match(first) == groupClose
    ) {
        const QList<int > inner = this->chainOperators(
            first + 1,
            groupClose - 1
        );
        const QByteArray suffix = this->oneLine(firstMember, last);
        const int groupTrailing = operators.size() == 1
            && column + textWidth(this->oneLine(first, groupClose)) <= wrap
            && this->fits(
                textWidth(this->pad()) + 4,
                suffix,
                trailing,
                first)
            && ! m_conditions->joinsChain(first, last, operators)
            ? 0 : textWidth(suffix) + trailing;
        // Lays out the group recursively when its inner chain has binary ops.
        if ( ! inner.isEmpty()
            && operatorPrecedence(m_document->token(inner.first())) > 0
        ) {
            ++m_paddingLevel;
            const QByteArray group = this->layoutGroup(
                first,
                groupClose,
                column,
                groupTrailing
            );
            --m_paddingLevel;
            // Attaches the member suffix if breaking the group inserted lines.
            if (group.contains('\n')) {
                return group + this->layoutChainRest(
                    first,
                    last,
                    operators,
                    column,
                    trailing,
                    false,
                    true,
                    false,
                    group
                );
            }
        }
    }

    const int firstOperator = operators.first();
    const bool breaksFit = this->operatorLinesFit(
        first,
        last,
        operators,
        column,
        trailing
    );

    // Keeps an early first operator with the call it introduces, where
    // breaking before the operators leaves a line too long. Its argument
    // list may break even when the usual argument thresholds do not ask for
    // it, provided the call head itself fits on the line.
    const int firstOperandLast = operators.size() > 1 ? operators.at(1) - 1
                                                      : last;
    const int callOpen = m_document->match(firstOperandLast);
    // Wraps a fitting call opened on the first chain operand
    // before splitting ops.
    if ( ! forceMath
        && ! breaksFit
        && ! this->logicalGroupNeedsBreak(first, last, column)
        && ! isMemberAccess(m_document->token(firstOperator))
        && m_document->symbolLine(firstOperator)
            == m_document->symbolLine(first)
        && column + textWidth(this->oneLine(first, firstOperator - 1)) + 1
            < wrap
        && m_document->token(firstOperandLast) == RPAREN
        && callOpen > firstOperator + 1
        && this->isListOpen(callOpen)
        && callOpen + 1 < firstOperandLast
        && column + textWidth(this->oneLine(first, callOpen)) <= wrapMax
        && ! this->fits(
            column,
            this->oneLine(first, firstOperandLast),
            operators.size() == 1 ? trailing : 0,
            first
        )
    ) {
        const Token chainOperator = m_document->token(firstOperator);
        const int extraPad = operators.size() > 1
            && ! (isControlHead(m_document, firstOperator) && isLogicalOperator(chainOperator))
            ? operatorPaddingFor(m_document, m_conditions, firstOperator) : 0;
        const QByteArray head = this->layoutList(
            first,
            callOpen,
            firstOperandLast,
            column,
            false,
            0,
            extraPad
        );
        // Returns immediately when no further chain operators follow the call.
        if (operators.size() == 1) {
            return head;
        }
        return head + this->layoutChainRest(
            first,
            last,
            operators.mid(1),
            column,
            trailing,
            false,
            this->chainStepsIn(first, firstOperandLast, head),
            false,
            head
        );
    }

    // Keeps a chain of one operator on its line up to the `(` of its right
    // operand when the opening of that group shares the head line.
    const int right = operators.first() + 1;
    // Wraps right-hand parenthesized group inline after single
    // operator if head fits.
    if ( ! forceMath
        && operators.size() == 1
        && ! (isLogicalOperator(m_document->token(firstOperator))
            && m_logicalBundleLimit == 1
        )
        && m_document->symbolLine(first) == m_document->symbolLine(right)
        && m_document->token(right) == LPAREN
        && m_document->match(right) == last
    ) {
        const QByteArray head = this->oneLine(first, operators.first() - 1)
            + ' '
            + m_document->lexem(operators.first())
            + ' ';
        const QList<int > inner = this->chainOperators(
            right + 1,
            last - 1
        );
        QByteArray groupHead = inner.isEmpty()
            ? this->oneLine(right + 1, last - 1)
            : this->oneLine(right + 1, inner.first() - 1);
        // Extracts the condition head before `?` when a ternary sits inside.
        if (inner.isEmpty()) {
            int question = -1;
            int colon = -1;
            // Narrows `groupHead` to text before `?` when ternary is found.
            if (findTernary(
                    m_document,
                    right + 1,
                    last - 1,
                    &question,
                    &colon
                )
                && question > right + 1
            ) {
                groupHead = this->oneLine(right + 1, question - 1);
            }
        }
        // Lays out the right group from `(head` when its first piece fits,
        // inheriting one padding level for the operator's right side unless
        // compact mode folds that level. A group that starts on its
        // statement's first line is a root.
        if (this->fits(column, head + '(' + groupHead, 0, first)) {
            const bool root = m_document->symbolLine(right)
                    == m_document->symbolLine(m_document->headStart(right));
            const bool compact = compactAlwaysAt(
                m_document,
                m_document->symbols().at(right).from,
                Q_NULLPTR,
                &root
            );
            if ( ! compact) {
                ++m_paddingLevel;
            }
            const QByteArray group = this->layoutGroup(
                right,
                last,
                column + textWidth(head),
                trailing
            );
            if ( ! compact) {
                --m_paddingLevel;
            }
            return head + group;
        }
    }

    // Splits a right-hand numeric math chain or single stream operand in place
    // while the left head fits.
    if ( ! isMemberAccess(m_document->token(firstOperator))
        && ! (forceMath
            && isMathOperator(m_document->token(firstOperator))
        )
        && (isNumberMathChain(
            m_document,
            firstOperator + 1,
            firstOperandLast
        )
            || (operators.size() == 1
                && m_document->token(firstOperator) == LTLT
                && m_document->token(firstOperator + 1) != LPAREN
                && m_document->symbolLine(firstOperator)
                    == m_document->symbolLine(first)
            )
        )
    ) {
        const QByteArray head = this->oneLine(first, firstOperator) + ' ';
        const int valueColumn = column + textWidth(head);
        // Lays out the right numeric or stream chain when start <= `wrap`.
        if (valueColumn <= wrap) {
            const QByteArray value = this->layout(
                firstOperator + 1,
                firstOperandLast,
                valueColumn,
                operators.size() == 1 ? trailing : 0,
                forceMath
            );
            const int split = value.indexOf('\n');
            const int lineLimit = m_document->token(firstOperator) == LTLT
                ? wrap : wrapMax;
            // Keeps the laid-out right operand when its first
            // slice fits `lineLimit`.
            if (split >= 0
                && valueColumn + textWidth(value.left(split)) <= lineLimit
            ) {
                const QByteArray prefix = head + value;
                // Returns directly if no more chain operators
                // follow this operand.
                if (operators.size() == 1) {
                    return prefix;
                }
                return prefix + this->layoutChainRest(
                    first,
                    last,
                    operators.mid(1),
                    column,
                    trailing,
                    false,
                    this->chainStepsIn(first, firstOperandLast, prefix),
                    false,
                    prefix,
                    forceMath
                );
            }
        }
    }

    // Breaks before the operators, the first operand on this line.
    int headLast = operators.first() - 1;
    QList<int > rest = operators;
    // A parenthesized group as the first operand of a chain inherits a
    // padding level, hence its contents and closing bracket step past the
    // chain.
    const bool nestedLeadGroup = m_document->token(first) == LPAREN
        && m_document->match(first) == headLast;
    if (nestedLeadGroup) {
        ++m_paddingLevel;
    }
    QByteArray lead = this->layout(first, headLast, column, 0, forceMath);
    if (nestedLeadGroup) {
        --m_paddingLevel;
    }
    // Keeps the first member with its owner when the chain does not join and
    // a later member still breaks it: `this->m_objects` stays together while
    // it fits, else the member breaks away from it as it did before. A chain
    // with only that member must break it, as `joinChain` tells.
    if (operators.size() > 1
        && isMemberAccess(m_document->token(operators.first()))
        && ! lead.contains('\n')
        && ! m_conditions->joinsChain(first, last, operators)
    ) {
        const int memberLast = operators.size() > 1 ? operators.at(1) - 1
                                                    : last;
        const QByteArray pair = this->oneLine(first, memberLast);
        // Keeps the owner and its first member on the head line; when they
        // do not fit there, the member breaks away as it did before.
        if (this->fits(column, pair, 0, first)) {
            headLast = memberLast;
            lead = pair;
            rest = operators.mid(1);
        }
    }
    // The chain kept its only member on the head line.
    if (rest.isEmpty()) {
        return lead;
    }
    const int compareStep = comparisonRank(m_document->token(operators.first()))
            >= 1 ? 1 : 0;
    int stepsIn = this->chainStepsIn(first, headLast, lead) + compareStep;
    // A comparison after a closing line starts one step past that line.
    if (compareStep > 0 && endsWithClosingLine(lead)) {
        const QByteArray lastLine = lead.mid(lead.lastIndexOf('\n') + 1);
        int closeIndent = 0;
        while (closeIndent < lastLine.size()
            && lastLine.at(closeIndent) == ' '
        ) {
            ++closeIndent;
        }
        stepsIn = qMax(
            1,
            (closeIndent - m_indent) / 4 + 1 - m_paddingLevel
        );
    }
    return lead + this->layoutChainRest(
        first,
        last,
        rest,
        column,
        trailing,
        ! (forceMath
            && isMathOperator(m_document->token(operators.first()))
        ),
        stepsIn,
        true,
        lead,
        forceMath
    );
}

/*!
    Builds the continuation lines of the chain from the token @p first up to
    @p last, whose loosest operators are @p operators: one line per operator,
    or per group of operators that shared a line and still fit, one padding
    step past the chain's line; the operators the user left on the chain's
    first line stay there. An operator joins a line of only closing
    brackets when its operand fits there; `&&` and `||` keep their own
    lines. Subsequent member accesses follow `[Structure] wrapSubChain`.
    @p column and @p trailing frame
    the chain as for layoutChain(). With @p keepsLeading set, the leading
    operators of a chain written on one line stay on its first line while
    `[Structure] wrapChainAt` does not hold where they start; the body of
    a broken parenthesized group leaves it unset, hence it breaks before
    each of its operators.

    @p stepsIn gives the number of padding steps for the operator lines
    (see chainStepsIn()). @p head is the text before the first operator.
    With @p byLine set, the operands kept on the chain's first line decide
    it instead, when there are any: the step then follows how
    that line ends. With
    @p forceMath set, a chained arithmetic operand breaks at each of its
    arithmetic operators.
*/
QByteArray FormatExpressionLayout::layoutChainRest(
        int first,
        int last,
        const QList<int > & operators,
        int column,
        int trailing,
        bool keepsLeading,
        int stepsIn,
        bool byLine,
        const QByteArray & head,
        bool forceMath)
{
    const LogicalLimitGuard limitGuard(
        &m_logicalBundleLimit,
        this->bundleForceLimit(first, operators, column)
    );
    const int offset = m_document->symbols().at(first).from;
    const int wrapMax = wrapMaxAt(m_document, offset);
    const bool isBroken = m_document->symbolLine(first)
            != m_document->symbolEndLine(last);
    const bool forceHere = forceMath
        && isMathOperator(m_document->token(operators.first()));
    const bool isLogicalChain = isLogicalOperator(
        m_document->token(operators.first())
    );
    const bool keepBrokenGroups = isBroken
        && ! forceHere
        && ! (isLogicalChain
            && m_logicalBundleLimit == 1
        );
    const QList<QList<int > > groups = keepBrokenGroups
        ? this->lineGroups(operators) : QList<QList<int > >();
    const QByteArray space =
        isMemberAccess(m_document->token(operators.first()))
        ? QByteArray() : QByteArray(" ");
    QByteArray text;
    bool afterClosingLine = endsWithClosingLine(head);
    bool subChain = false;
    const QString subChainMode = settingValueAt(
        m_document,
        offset,
        QString(QLL("structure.wrapSubChain")),
        m_document->configAt(offset).wrapSubChain
    ).toString();
    int at = 0;

    // Keeps the leading operators of a chain written on one line on its
    // first line, while `[Structure] wrapChainAt` does not hold where they
    // start and that line fits.
    const bool isMemberChain = isMemberAccess(
        m_document->token(operators.first())
    );
    const bool builderChain = isMemberChain
        && ! m_conditions->joinsChain(first, last, operators);
    // Packs qualifying early operators onto line 1 when unsplit and
    // the head is one line.
    if (keepsLeading
        && ! isBroken
        && ! afterClosingLine
        && ! head.contains('\n')
    ) {
        int end = 0;
        // Advances `end` across operators that satisfy `wrapChainAt` and fit.
        const int operatorsCount = operators.size();
        while (end < operatorsCount) {
            const int start = column
                + space.size()
                + textWidth(this->oneLine(first, operators.at(end) - 1));
            const qreal percentUsed = start * 100.0 / wrapMax;
            const int operandLast = end + 1 < operators.size()
                ? operators.at(end + 1) - 1 : last;
            const int logicalLimit = isLogicalChain
                ? m_conditions->conditionsLimit(
                    first,
                    operators.size() + 1,
                    100.0 * (wrapMax - start) / wrapMax)
                : 0;
            const bool checkWrapAt = ! isMemberChain || builderChain;
            // Stops extending line 1 once threshold, limit, or width triggers.
            if ((checkWrapAt
                    && m_conditions->holds(
                        QString(QLL("structure.wrapChainAt")),
                        m_document->configAt(
                            m_document->symbols().at(operators.at(end)).from
                        ).wrapChainAt,
                        operators.at(end),
                        percentUsed,
                        FormatFileConfig::schema()
                            ->programFor(QString(QLL("structure.wrapChainAt")))
                    )
                )
                || (logicalLimit > 0
                    && end + 1 >= logicalLimit
                )
                || ! this->fits(
                    column,
                    this->oneLine(first, operandLast),
                    end + 1 < operators.size() ? 0 : trailing,
                    first
                )
            ) {
                break;
            }
            ++end;
        }
        // Appends the kept first-line chain operands and advances `at`.
        if (end > 0) {
            const int lastOfLine = end < operators.size()
                ? operators.at(end) - 1 : last;
            text += space + this->oneLine(operators.first(), lastOfLine);
            at = end;
        }
    }

    // Keeps the operators the user left on the chain's first line there,
    // while that line fits.
    if (keepBrokenGroups && ! afterClosingLine) {
        const int firstLine = m_document->symbolLine(first);
        int end = at;
        // Counts operators that already shared `firstLine` in the source.
        const int operatorsTotal = operators.size();
        while (end < operatorsTotal
            && m_document->symbolLine(operators.at(end)) == firstLine
        ) {
            ++end;
        }
        // Preserves those source first-line operators when together they fit.
        if (end > 0) {
            const int lastOfLine = end < operators.size()
                ? operators.at(end) - 1 : last;
            const QByteArray more = space
                + this->oneLine(operators.first(), lastOfLine);
            // Commits the preserved first-line tail only when
            // it fits `wrapMax`.
            if (this->fits(
                column,
                this->oneLine(first, operators.first() - 1) + more,
                end < operators.size() ? 0 : trailing,
                first
            )) {
                text += more;
                at = end;
            }
        }
    }
    // A head split between adjacent literals can still carry the member
    // call that originally followed it, if that last line has room.
    bool hasAdjacentLiterals = false;
    // Detects adjacent string literal tokens in the leading operand.
    for (int i = first + 1; i < operators.first(); ++i) {
        hasAdjacentLiterals |= m_document->token(i - 1) == STRING_LITERAL
            && m_document->token(i) == STRING_LITERAL;
    }
    // Attaches the first member call onto the last
    // string-literal line if it fits.
    if (at == 0
        && isMemberAccess(m_document->token(operators.first()))
        && hasAdjacentLiterals
        && head.contains('\n')
        && ! afterClosingLine
        && m_document->symbolLine(operators.first())
            == m_document->symbolEndLine(operators.first() - 1)
    ) {
        const int end = operators.size() > 1 ? operators.at(1) - 1 : last;
        const QByteArray member = this->oneLine(operators.first(), end);
        const int tail = operators.size() > 1 ? 0 : trailing;
        // Emits `member` inline when the last head line still fits `wrapMax`.
        if (lastLineWidth(head) + textWidth(member) + tail <= wrapMax) {
            text += member;
            at = 1;
        }
    }
    afterClosingLine = endsWithClosingLine(head + text);
    // Steps in as the first line ends, once it is known (see `chainStepsIn()`).
    int steps = stepsIn;
    // Recomputes step count from the kept line-1 prefix when `byLine` holds.
    if (byLine && at > 0 && at < operators.size()) {
        steps = this->chainStepsIn(
            first,
            operators.at(at) - 1,
            head.contains('\n') ? head : QByteArray()
        );
    }
    // A root chain that breaks before its first operator takes operator
    // padding even when `middle` placement kept it inline in the source.
    if (steps == 0
        && m_paddingLevel == 0
        && m_stepRoot
        && ! afterClosingLine
    ) {
        steps = m_conditions->operatorPadding(operators.first());
    }
    m_paddingLevel += steps;
    // Emits each continuation operator line or preserved source line group.
    const int operatorsSize = operators.size();
    while (at < operatorsSize) {
        // Takes the operators of the user's line group, or this one alone.
        QList<int > group;
        // Finds whether the operator at `at` starts a multi-op source line.
        const int groupsCount = groups.size();
        for (int g = 0; g < groupsCount && group.isEmpty(); ++g) {
            // Selects the source line group starting at `operators.at(at)`.
            if (groups.at(g).first() == operators.at(at)) {
                group = groups.at(g);
            }
        }
        // Falls back to a single-operator group when no source group matched.
        if (group.isEmpty()) {
            group << operators.at(at);
        }
        // Splits member access groups right after a closing line or sub-chain.
        if ((afterClosingLine
                || subChain
            )
            && isMemberAccess(m_document->token(group.first()))
            && group.size() > 1
        ) {
            group = QList<int >() << group.first();
        }
        const int groupEnd = at + group.size();
        const int groupLast = groupEnd < operators.size()
            ? operators.at(groupEnd) - 1 : last;
        const int tail = groupEnd < operators.size() ? 0 : trailing;

        // Writes a group that fits whole on one line.
        if (group.size() > 1) {
            const QByteArray line = this->oneLine(
                group.first(),
                groupLast
            );
            // Emits the whole operator group together when it fits `wrapMax`.
            if (this->fits(textWidth(this->pad()), line, tail, first)) {
                const int width = lastLineWidth(head + text);
                // Joins onto a closing `)` line only under `middle` placement;
                // `&&` and `||` always keep their leading lines.
                if (afterClosingLine
                    && ! isLogicalOperator(m_document->token(group.first()))
                    && comparisonRank(m_document->token(group.first())) < 0
                    && width + space.size() + textWidth(line) + tail <= wrapMax
                    && operatorsInMiddleAt(
                        m_document,
                        m_document->symbols().at(group.first()).from
                    )
                ) {
                    text += space + line;
                } else {
                    text += "\n" + this->pad() + line;
                }
                at = groupEnd;
                afterClosingLine = false;
                continue;
            }
        }

        // Writes each operand of the group on a line of its own.
        for (int k = at; k < groupEnd; ++k) {
            const int op = operators.at(k);
            const int operandLast = k + 1 < operators.size()
                ? operators.at(k + 1) - 1 : last;
            const QByteArray lead = m_document->lexem(op) + space;
            const int extra = k + 1 < operators.size() ? 0 : trailing;
            bool joined = false;
            const Token opToken = m_document->token(op);
            const bool member = isMemberAccess(opToken);
            // Exits sub-chain mode once a non-member binary
            // operator is reached.
            if ( ! member) {
                subChain = false;
            }
            // Joins member accesses onto closing lines or subchains. A binary
            // operator joins a closing line only under `middle` placement, and
            // logical operators always keep their leading lines. A member call
            // joins the closing line it follows, such as `).trimmed();`,
            // whether or not it takes arguments, since the fit check below
            // keeps it from overflowing.
            if ( ! isLogicalOperator(opToken)
                && comparisonRank(opToken) < 0
                && ((afterClosingLine
                        && (member
                            || operatorsInMiddleAt(
                                m_document,
                                m_document->symbols().at(op).from
                            )
                        )
                    )
                    || (subChain
                        && member
                        && ( ! builderChain
                            || subChainMode != QLL("always")
                        )
                    )
                )
            ) {
                const int operatorColumn = lastLineWidth(head + text)
                    + space.size();
                const QByteArray operand = this->layout(
                    op + 1,
                    operandLast,
                    operatorColumn + textWidth(lead),
                    extra,
                    forceMath
                );
                const int firstBreak = operand.indexOf('\n');
                const int width = textWidth(firstBreak < 0
                    ? operand : operand.left(firstBreak));
                int limit = wrapMax;
                // Uses tighter `wrapColumn` for sub-chains under `wrap-begin`.
                if (subChain
                    && ! afterClosingLine
                    && subChainMode == QLL("wrap-begin")
                ) {
                    limit = wrapColumn(m_document, offset);
                }
                // Joins inline when `joinChain` or sub-chain allows,
                // else when the slice fits `limit`.
                if ((subChain
                        && ! afterClosingLine
                        && ( ! builderChain
                            || subChainMode == QLL("never")
                        )
                    )
                    || operatorColumn + textWidth(lead) + width + (firstBreak < 0 ? extra : 0)
                        <= limit
                ) {
                    text += space + lead + operand;
                    joined = true;
                    subChain = member;
                }
            }
            // Starts a new continuation line when the operand could not join.
            if ( ! joined) {
                const QByteArray operatorPad = subChain
                    && member
                    && ! steps
                    ? continuationPad(textWidth(this->pad())) : this->pad();
                const int operandColumn = textWidth(operatorPad)
                    + textWidth(lead);
                const QByteArray oneLine = this->oneLine(
                    op + 1,
                    operandLast
                );
                QByteArray operand;
                const int open = this->operandCall(op + 1, operandLast);
                const int operandLimit = ! member
                    && operators.size() > 1
                    ? wrapColumn(m_document, offset) : wrapMax;
                // Keeps one line when allowed, else wraps list
                // call or expression. Under `[Structure] target = long`,
                // a broken operand keeps its lines.
                if (( ! forceMath
                        || member
                    )
                    && ! this->logicalGroupNeedsBreak(
                        op + 1,
                        operandLast,
                        operandColumn
                    )
                    && operandColumn + textWidth(oneLine) + extra
                        <= operandLimit
                    && (m_document->symbolLine(op + 1)
                            == m_document->symbolEndLine(operandLast)
                        || codeTargetAnyAt(
                            m_document,
                            m_document->symbols().at(op + 1).from
                        )
                    )
                ) {
                    operand = oneLine;
                } else if ( ! member && open >= 0) {
                    // Wraps standalone right-hand call operands
                    // as argument lists.
                    operand = this->layoutList(
                        op + 1,
                        open,
                        operandLast,
                        operandColumn
                    );
                } else {
                    // Recursively lays out complex or
                    // overflowing right operands.
                    operand = this->layout(
                        op + 1,
                        operandLast,
                        operandColumn,
                        extra,
                        forceMath
                    );
                }
                text += "\n" + operatorPad + lead + operand;
            }
            afterClosingLine = endsWithClosingLine(text);
        }
        at = groupEnd;
    }
    m_paddingLevel -= steps;
    // Records ungrouped chain splitting so rules know line breaks were added.
    if ( ! isBroken) {
        m_brokeUngrouped = true;
    }
    return text;
}

/*!
    Builds the number of padding steps for the operator lines of a chain,
    where the chain's first operand runs from the token
    @p headFirst to @p headLast, laid out as @p head.

    A chain at the statement's level steps in. Inside a bracket, which
    adds its own step already, the chain is an argument that goes on past
    its line, and takes one more step (see hasMisplacedLines()), also after
    a line that closes a bracket opened on an earlier line, unless the line
    ends with a string literal or starts with a string literal.
    @p headLast is the last token of that line, and @p headFirst its first one.
*/
int FormatExpressionLayout::chainStepsIn(
        int headFirst,
        int headLast,
        const QByteArray & head
    ) const
{
    // Respects explicit padding depth after inline binary or stream operators.
    if (head.contains('\n')) {
        const int previous = precedingChainOperator(
            m_document,
            headLast + 1,
            false
        );
        // Reads configured operator padding when preceded by
        // an inline chain op.
        if (previous >= 0
            && m_document->token(previous) != QUESTION
            && m_document->firstSymbolOfLine(m_document->symbolLine(previous))
                != previous
        ) {
            return operatorPaddingFor(m_document, m_conditions, previous);
        }
    }
    // Uses the root chain step preference at top-level statement depth.
    if (m_paddingLevel == 0) {
        return m_stepRoot
            ? operatorPaddingFor(m_document, m_conditions, headLast + 1) : 0;
    }
    const Token last = m_document->token(headLast);
    return last != STRING_LITERAL
        && ! startsWithStringLiteral(m_document, headFirst);
}

/*!
    Builds the shallowest indent of the lines after the first in @a text,
    or @a fallback when @a text has one line.
*/
static int laterLineIndent(
        const QByteArray & text,
        int fallback)
{
    const QList<QByteArray > lines = text.split('\n');
    int indent = -1;
    const int linesCount = lines.size();
    for (int i = 1; i < linesCount; ++i) {
        const QByteArray line = lines.at(i);
        if (line.trimmed().isEmpty()) {
            continue;
        }
        int width = 0;
        while (width < line.size() && line.at(width) == ' ') {
            ++width;
        }
        if (indent < 0 || width < indent) {
            indent = width;
        }
    }
    return indent < 0 ? fallback : indent;
}

/*!
    Builds the text of the parenthesized group whose `(` is at @p open and
    whose `)` is at @p close, written from the column @p column with
    @p trailing more columns after it: one line when it fits, else its chain
    broken inside it, the first operand right after the `(`, and the `)` on
    a line of its own at the current padding.

    ```
    // Outer `||` keeps its leading operand on the `( ...` line:
    int depth = (source->symbolLine(outerQuestion)
                > headLine
            || source->symbolLine(outerColon) > headLine)
        ? 1 : 0;
    ```
*/
QByteArray FormatExpressionLayout::layoutGroup(
        int open,
        int close,
        int column,
        int trailing)
{
    const int wrapMax = wrapMaxAt(
        m_document,
        m_document->symbols().at(open).from
    );
    const QByteArray text = this->oneLine(open, close);
    // Under `[Structure] target = long`, a broken group keeps its lines.
    const bool isBroken = m_document->symbolLine(open)
            != m_document->symbolEndLine(close);
    // Returns one line when the group fits and is not forced by bundle limits.
    if (close <= open + 1
        || (this->fits(column, text, trailing, open)
            && ! this->logicalGroupNeedsBreak(open, close, column)
            && ( ! isBroken
                || codeTargetAnyAt(
                    m_document,
                    m_document->symbols().at(open).from
                )
            )
        )
    ) {
        return text;
    }
    const QList<int > operators = this->chainOperators(
        open + 1,
        close - 1
    );
    const LogicalLimitGuard limitGuard(
        &m_logicalBundleLimit,
        m_logicalBundleLimit
    );
    const int innerOffset = m_document->symbols().at(open).from;
    // Evaluates local bundle limit inside non-`pair-root` parenthesized groups.
    if (conditionsPerAt(m_document, innerOffset) != QLL("pair-root")) {
        m_logicalBundleLimit = 0;
        // Updates bundle limit from the group's inner top-level operators.
        if ( ! operators.isEmpty()) {
            m_logicalBundleLimit = this->bundleForceLimit(
                open,
                operators,
                column
            );
        }
    }
    // Lays out a parenthesized non-chain expression cleanly inside `(...)`.
    if (operators.isEmpty()) {
        const QByteArray inner = this->layout(
            open + 1,
            close - 1,
            column + 1,
            trailing + 1
        );
        // Breaks a group that does not fit after its opening bracket,
        // indenting its content one step past the closing bracket line.
        if ( ! inner.contains('\n')
            && ! this->fits(column, text, trailing, open)
        ) {
            return "(\n" + continuationPad(textWidth(this->pad()))
                + inner
                + "\n"
                + this->pad()
                + ')';
        }
        // Indents a closing bracket chain by the outermost group it closes.
        if (endsWithClosingLine(inner)) {
            const int lineStart = inner.lastIndexOf('\n') + 1;
            QByteArray indent = this->pad();
            closingBracketIndent(m_document, close, &indent);
            return '(' + inner.left(lineStart)
                + indent
                + inner.mid(lineStart).trimmed()
                + ')';
        }
        return '(' + inner + ')';
    }
    const QList<int > leadOperators = this->chainOperators(
        open + 1,
        operators.first() - 1
    );
    // Avoids extra `leadPad` on nested relational compare
    // (`compareStep` adds 1).
    int groupQuestion = -1;
    int groupColon = -1;
    const bool holdsTernary = findTernary(
        m_document,
        open + 1,
        close - 1,
        &groupQuestion,
        &groupColon
    );
    // A ternary in the group keeps the comparison of its condition one step
    // past the group, so that the ternary lines at that step stay under it.
    // See the Ternary section of docs/padding.md.
    const int leadPad = holdsTernary
        ? 0
        : ( ! leadOperators.isEmpty()
            && comparisonRank(m_document->token(leadOperators.first())) >= 1
            ? 0 : 1);
    // A logical break comes before a comparison break: keep the leading
    // comparison whole while it fits `wrapMax` on its own.
    const int leadLast = operators.first() - 1;
    const QByteArray leadOneLine = this->oneLine(open + 1, leadLast);
    m_paddingLevel += leadPad;
    const QByteArray lead = isLogicalOperator(m_document->token(
        operators.first()
    ))
        && textWidth(leadOneLine)
            <= wrapMaxAt(m_document, m_document->symbols().at(open).from)
        ? leadOneLine : this->layout(open + 1, leadLast, column + 1, 0);
    m_paddingLevel -= leadPad;
    const QByteArray group = '('
        + lead
        + this->layoutChainRest(
            open + 1,
            close - 1,
            operators,
            column + 1,
            0,
            false,
            ! endsWithClosingLine(lead),
            false,
            lead
        );
    const Token firstOperator = m_document->token(operators.first());
    const Token afterClose = m_document->token(close + 1);
    // Keeps closing `)` inline on logical or ternary-head groups when it fits
    // and `compact` allows it; `compact = never` closes on a line of its own.
    if (isLogicalOperator(firstOperator)
        && (isLogicalOperator(afterClose)
            || comparisonRank(afterClose) >= 0
            || afterClose == RPAREN
            || afterClose == QUESTION
            || afterClose == SEMIC
            || afterClose == COMMA
        )
        && lastLineWidth(group) + 1 + trailing <= wrapMax
        && compactAlwaysAt(m_document, m_document->symbols().at(open).from)
    ) {
        return group + ')';
    }
    QByteArray closingPad = closingChainPad(
        m_document,
        close,
        this->pad()
    );
    // A group followed by a chain operator keeps the operator's step, one
    // step less than the content lines the group laid out.
    if (isBinaryOperator(m_document->token(close + 1))) {
        const int contentIndent = laterLineIndent(group, -1);
        if (contentIndent >= continuationIndent(0)) {
            closingPad = QByteArray(
                contentIndent - continuationIndent(0),
                ' '
            );
        } else {
            QByteArray indented;
            if (closingBracketIndent(m_document, close, &indented) >= 0) {
                closingPad = indented;
            }
        }
    }
    return group + "\n" + closingPad + ')';
}

/*!
    Tells whether words that tell more about the signature follow its `)`
    at @a close of @a document, on the same line: a `const`, a `volatile`,
    or a word such as `noexcept`, `Q_DECL_OVERRIDE_IL`, or `final` does;
    a `;`, a `{`, or a `:` does not.
*/
static bool isSpecifierAfter(
        const FormatDocument *document,
        int close)
{
    const int line = document->symbolLine(close);
    // Looks at the words that stay on the line of the `)`.
    const int symbolsCount = document->symbols().size();
    for (int k = close + 1; k < symbolsCount; ++k) {
        // Stops at the first token of the next line.
        if (document->symbolLine(k) != line) {
            return false;
        }
        const Token token = document->token(k);
        // Treats a `;`, a `{`, or a `:` as ending the signature alone.
        if (token == SEMIC || token == LBRACE || token == COLON) {
            return false;
        }
        // Skips the `(...)` of attribute lists before the words after them.
        if ((token == LPAREN
                || token == LBRACK
            )
            && document->match(k) > k
        ) {
            k = document->match(k);
            continue;
        }
        // Accepts a qualifier or a word such as `Q_DECL_OVERRIDE_IL`.
        return token == IDENTIFIER || token == CONST || token == VOLATILE;
    }
    return false;
}

/*!
    Builds how many lines hold arguments in @p text, the list that layoutDeclaration()
    laid out: a line that ends with the `(` counts none unless an argument
    follows on it, and neither does one that starts with the `)`.
    With @p breaksAfterOpen, a list that stays on one line gives each
    argument a line, and counts them.
*/
static int argumentLines(
        const QByteArray & text,
        const QList<QPair<int, int > > & arguments,
        bool breaksAfterOpen)
{
    int lines = 0;
    const QList<QByteArray > parts = text.split('\n');
    const int partsCount = parts.size();
    for (int i = 0; i < partsCount; ++i) {
        const QByteArray part = parts.at(i).trimmed();
        // Leaves out the line that holds the `(` and no argument yet.
        if (part.isEmpty() || part.endsWith('(')) {
            continue;
        }
        // Leaves out a line that holds the `)` and no argument.
        if (part.startsWith(')')) {
            continue;
        }
        ++lines;
    }
    // Gives each argument a line where the layout starts below the `(`.
    if (breaksAfterOpen && text.count('\n') == 0) {
        lines = arguments.size();
    }
    return lines;
}

/*!
    Builds item lines at @p open with the supplied @p prefix, @p suffix,
    indentation @p pad and width @p limit. When @p breaksAfterOpen is set,
    the first item starts on a new line. With @p wrapping, lays out every
    item using `joinArgs`. Sets @p fits when every original
    group fits on its line.
*/
QList<QByteArray > FormatExpressionLayout::layoutDeclaration(
        int open,
        const QByteArray & prefix,
        const QByteArray & suffix,
        bool breaksAfterOpen,
        bool wrapping,
        const QByteArray & pad,
        int limit,
        bool *fits)
{
    const int close = m_document->match(open);
    LineLayout layout;
    layout.firstLead = breaksAfterOpen ? prefix + "\n" + pad : prefix;
    layout.nextLead = "\n" + pad;
    layout.suffix = suffix;
    layout.limit = limit;
    layout.preserveText = true;
    layout.wrapItems = false;
    *fits = true;
    const QList<QPair<int, int > > arguments = splitArguments(
        m_document,
        open,
        close
    );
    QByteArray text = this->listLines(
        open,
        close,
        arguments,
        ! wrapping,
        0,
        0,
        layout,
        fits
    );
    // Tells the condition how many lines the arguments take once the list is
    // laid out above, hence `args.lineCount` counts the wrapped lines, not the
    // ones before, and leaves out a line that holds only the `(` or the `)`.
    m_conditions->setWrappedLines(
        argumentLines(text, arguments, breaksAfterOpen)
    );
    bool wrapsSpecifiers = false;
    if (text.contains('\n')
        && ! suffix.isEmpty()
        && text.endsWith(suffix)
        && ! m_document->hasCommentBetween(
            m_document->symbolEnd(open),
            m_document->symbols().at(close).from
        )
        && isSpecifierAfter(m_document, close)
    ) {
        wrapsSpecifiers = m_conditions->wrapSpecifiers(open);
    }
    m_conditions->setWrappedLines(-1);
    // Puts the `)` and the words after it on a line of their own, one step
    // past the signature's head, where `[Structure] wrapSpecifiers` asks.
    if (wrapsSpecifiers) {
        const QByteArray closePad = pad.size() >= 4 ? pad.left(pad.size() - 4)
                                                    : pad;
        text.chop(suffix.size());
        text += '\n' + closePad + suffix;
    }
    return text.split('\n');
}

/*!
    Builds the item lines of the list whose brackets are at @p open and
    @p close and whose items are @p items, the first of them being the
    list's item @p firstItem (zero-based): the items that shared a line keep
    sharing one, one padding step in, when @p keepsGroups is set and that
    line fits, up to the first group that does not; any other item gets a
    line of its own. Each line but the last ends with its comma.

    Each line then takes the items after it that `[Structure] joinArgs`
    lets share it (see FormatDocument::joinArgsAt()), asked at the line's
    last item, or @p joinCount when positive (the count layoutList() was
    given for this list alone, not the lists its items hold), while the line
    fits; an item the user grouped with others stays with its group.
*/
QByteArray FormatExpressionLayout::layoutArray(
        int open,
        int close,
        const QList<QPair<int, int > > & items,
        bool keepsGroups,
        int firstItem,
        int joinCount)
{
    ++m_paddingLevel;
    const QByteArray lead = "\n" + this->pad();
    LineLayout layout;
    layout.firstLead = lead;
    layout.nextLead = lead;
    layout.suffix = QByteArray();
    const int offset = m_document->symbols().at(open).from;
    layout.limit = wrapColumn(m_document, offset);
    layout.preserveText = false;
    layout.wrapItems = true;
    bool fits = true;
    const QByteArray text = this->listLines(
        open,
        close,
        items,
        keepsGroups,
        firstItem,
        joinCount,
        layout,
        &fits
    );
    --m_paddingLevel;
    return text;
}

/*!
    Formats @p items between @p open and @p close using @p layout, preserving
    user groups when @p keepsGroups holds and joining items via `joinArgs`.
*/
QByteArray FormatExpressionLayout::listLines(
        int open,
        int close,
        const QList<QPair<int, int > > & items,
        bool keepsGroups,
        int firstItem,
        int joinCount,
        const LineLayout & layout,
        bool *fits)
{
    const bool hasTrailingComma = m_document->token(close - 1) == COMMA;
    QList<int > starts;
    // Collects each item's start symbol index for `lineGroups()` lookup.
    const int itemsCount = items.size();
    for (int i = 0; i < itemsCount; ++i) {
        starts << items.at(i).first;
    }
    const QList<QList<int > > groups = keepsGroups ? this->lineGroups(starts)
                                                   : QList<QList<int > >();
    QByteArray text;
    int at = 0;
    // The items before this index lay out as `joinArgs` allows, without the
    // user's groups: from a group too long for one line to the list's end,
    // since a user group kept after a broken one would read as one more.
    int singlesUntil = 0;
    bool commaLeads = false;
    // Iterates across line groups and standalone items in `items`.
    while (at < itemsCount) {
        QByteArray lead = at == 0 ? layout.firstLead : layout.nextLead;
        // Moves the comma to the start of this line when source led with it.
        if (commaLeads) {
            lead += ", ";
            commaLeads = false;
        }
        const int column = lastLineWidth(lead);
        int size = 1;
        // Checks whether `items.at(at)` begins a multi-item source group.
        const int groupsCount = groups.size();
        for (int g = 0; g < groupsCount && at >= singlesUntil; ++g) {
            // Takes the group size when its opening item matches `at`.
            if (groups.at(g).first() == items.at(at).first) {
                size = groups.at(g).size();
            }
        }
        bool isWrapping = ! keepsGroups || at < singlesUntil;

        // Writes a group that fits whole on one line.
        QByteArray line;
        // Attempts to render all `size` grouped items on a single output line.
        if (size > 1) {
            // Joins each grouped item slice with `, ` delimiters.
            for (int k = at; k < at + size; ++k) {
                line += (k > at ? ", " : "") + (layout.preserveText
                    ? sourceText(
                        m_document,
                        items.at(k).first,
                        items.at(k).second)
                    : this->oneLine(
                        items.at(k).first,
                        items.at(k).second
                ));
            }
            const bool isLastGroup = at + size == items.size();
            const QByteArray comma = isLastGroup
                && ! hasTrailingComma
                ? QByteArray() : QByteArray(",");
            const QByteArray tail = isLastGroup
                && ! hasTrailingComma
                ? layout.suffix : comma;
            // Breaks the group down to per-item wrapping when
            // the line overflows.
            if (line.contains('\n')
                || column + textWidth(line + tail) > layout.limit
            ) {
                *fits = false;
                singlesUntil = items.size();
                size = 1;
                isWrapping = true;
            }
        }

        // Writes an item on a line of its own.
        if (size == 1) {
            const bool isLast = at + 1 == items.size() && ! hasTrailingComma;
            line = layout.wrapItems
                ? this->itemText(
                    items.at(at).first,
                    items.at(at).second,
                    column,
                    isLast ? 0 : 1)
                : sourceText(
                    m_document,
                    items.at(at).first,
                    items.at(at).second
                );
            // Keeps the lines of an item the user broke in a commented list,
            // one step past the item's own column.
            if ( ! layout.preserveText
                && m_keepsCommentedLines
                && m_document->symbolLine(items.at(at).first)
                    < m_document->symbolEndLine(items.at(at).second)
            ) {
                const QList<QByteArray > sourceLines = sourceText(
                    m_document,
                    items.at(at).first,
                    items.at(at).second
                ).split('\n');
                line = sourceLines.first().trimmed();
                // Indents each preserved continuation line 4
                // cols past `column`.
                const int sourceLinesCount = sourceLines.size();
                for (int l = 1; l < sourceLinesCount; ++l) {
                    line += "\n"
                        + QByteArray(column + 4, ' ')
                        + sourceLines.at(l).trimmed();
                }
            }
        }

        // Indents the later lines of an item the user broke one step past
        // the item's own column.
        if (layout.preserveText && line.contains('\n')) {
            const QList<QByteArray > itemLines = line.split('\n');
            line = itemLines.first();
            // Aligns each preserved parameter continuation line cleanly.
            const int itemLinesCount = itemLines.size();
            for (int l = 1; l < itemLinesCount; ++l) {
                line += "\n" + QByteArray(column + 4, ' ')
                    + itemLines.at(l).trimmed();
            }
        }

        // Joins the items that `joinArgs` lets share the line.
        int last = at + size - 1;
        // Packs additional following items onto this single-line `line`.
        while (last + 1 < itemsCount && ! line.contains('\n')) {
            int nextSize = 1;
            // Checks whether the next item starts a preserved source group.
            for (int g = 0; g < groupsCount; ++g) {
                // Stops merging if the next item already belongs to a group.
                if (last + 1 >= singlesUntil
                    && groups.at(g).first() == items.at(last + 1).first
                ) {
                    nextSize = groups.at(g).size();
                }
            }
            // Refuses to pull the first item out of a
            // preserved multi-item group.
            if (nextSize > 1) {
                break;
            }
            const int allowed = joinCount > 0
                ? joinCount
                : m_document->joinArgsAt(
                    open,
                    firstItem + last,
                    column + textWidth(line),
                    isWrapping
                );
            // Stops joining once this line reaches the permitted item count.
            if (last + 2 - at > allowed) {
                break;
            }
            const bool nextIsLast = last + 2 == items.size()
                && ! hasTrailingComma;
            const QByteArray joined =
                line + ", "
                + (layout.preserveText
                    ? sourceText(
                        m_document,
                        items.at(last + 1).first,
                        items.at(last + 1).second)
                    : this->oneLine(
                        items.at(last + 1).first,
                        items.at(last + 1).second
                ));
            const QByteArray tail = nextIsLast ? layout.suffix
                                               : QByteArray(",");
            // Stops joining if adding the next item crosses `layout.limit`.
            if (joined.contains('\n')
                || column + textWidth(joined + tail) > layout.limit
            ) {
                break;
            }
            line = joined;
            ++last;
        }
        const bool isLast = last + 1 == items.size() && ! hasTrailingComma;
        // Keeps any leading comma on the start of the next item's line there.
        commaLeads = ! isLast
            && layout.preserveText
            && this->commaStartsNextLine(items, last);
        const QByteArray tail = isLast ? layout.suffix : commaLeads
            ? QByteArray() : QByteArray(",");
        *fits = *fits
            && ! line.contains('\n')
            && column + textWidth(line + tail) <= layout.limit;
        text += lead + line + tail;
        at = last + 1;
    }
    // Flags ungrouped splitting so `args-wrap` can advise manual grouping.
    if ( ! keepsGroups) {
        m_brokeUngrouped = true;
    }
    return text;
}

/*!
    Builds the text of the list item from the token @p first up to @p last,
    written from the column @p column with @p trailing more columns after
    it: laid out as layout() does, except that an item the user broke over
    lines keeps its line breaks when it holds no chain, group, or list,
    or when each of its line breaks sits between two adjacent string literals
    (such as `QString(QLL("..." "..."))`). Each later line then goes one
    step past the item's padding when adjacent string literals share it,
    or when the line before it ends without a string literal or an earlier
    bracket's close and does not start with a string literal
    (see hasMisplacedLines()).
*/
QByteArray FormatExpressionLayout::itemText(
        int first,
        int last,
        int column,
        int trailing)
{
    const int open = this->operandCall(first, last);
    if (open >= 0) {
        const QList<QPair<int, int > > items = splitArguments(
            m_document,
            open,
            last
        );
        const int offset = m_document->symbols().at(open).from;
        const int limit = insideTernaryBranch(m_document, open)
            ? wrapMaxAt(m_document, offset) : wrapColumn(m_document, offset);
        if ( ! items.isEmpty()
            && (items.size() >= 2
                || this->hasChain(items.last().first, items.last().second)
            )
            && this->mayBreakList(open, items.size())
            && column + textWidth(this->oneLine(first, last)) + trailing
                > limit
        ) {
            return this->layoutList(first, open, last, column);
        }
    }
    int question = -1;
    int colon = -1;
    const bool isPlain = ! findTernary(
        m_document,
        first,
        last,
        &question,
        &colon
    )
        && this->chainOperators(first, last).isEmpty()
        && m_document->token(last) != RPAREN
        && m_document->token(last) != RBRACE;
    // Delegates single-line, chain, call, ternary, or mixed
    // items to `layout()`.
    if ( ! (isPlain
            || this->breaksOnlyBetweenLiterals(first, last)
        )
        || m_document->symbolLine(first) == m_document->symbolEndLine(last)
    ) {
        return this->layout(first, last, column, trailing);
    }
    // Finds which later lines take the step (see `hasMisplacedLines()`).
    QList<bool > steps;
    int lineFirst = first;
    // Checks each line transition within the item for extra continuation steps.
    for (int i = first + 1; i <= last; ++i) {
        // Skips tokens remaining on the same source line.
        if (m_document->symbolEndLine(i - 1) == m_document->symbolLine(i)) {
            continue;
        }
        const Token end = m_document->token(i - 1);
        const bool adjacentStrings = end == STRING_LITERAL
            && startsWithStringLiteral(m_document, i);
        const bool keepsPadding = ! adjacentStrings
            && (end == STRING_LITERAL
                || closesEarlierLine(m_document, i - 1)
                || startsWithStringLiteral(m_document, lineFirst)
            );
        steps << ! keepsPadding;
        lineFirst = i;
    }
    const QList<QByteArray > lines = sourceText(m_document, first, last)
        .split('\n');
    QByteArray text = lines.first().trimmed();
    // Re-indents each preserved line with optional +4 step per `steps`.
    const int linesCount = lines.size();
    for (int l = 1; l < linesCount; ++l) {
        const bool stepsIn = l - 1 >= steps.size() || steps.at(l - 1);
        text += "\n" + this->pad()
            + (stepsIn ? "    " : "")
            + lines.at(l).trimmed();
    }
    return text;
}

/*!
    Tells whether the comma after the item @p last, of @a items, starts the
    next item's line, as a user writes a list with leading commas.
*/
bool FormatExpressionLayout::commaStartsNextLine(
        const QList<QPair<int, int > > & items,
        int last
    ) const
{
    // Returns false when `last` is already the final item in the list.
    if (last + 1 >= items.size()) {
        return false;
    }
    const int comma = items.at(last + 1).first - 1;
    return m_document->token(comma) == COMMA
        && m_document->symbolLine(comma)
                > m_document->symbolEndLine(items.at(last).second);
}

/*!
    Tells whether each line break between the tokens @p first and @p last
    sits between two adjacent string literals (which spell one string).
*/
bool FormatExpressionLayout::breaksOnlyBetweenLiterals(
        int first,
        int last
    ) const
{
    // Scans each adjacent token pair for line breaks not between literals.
    for (int i = first + 1; i <= last; ++i) {
        const bool isBreak = m_document->symbolEndLine(i - 1)
                != m_document->symbolLine(i);
        // Rejects any line break whose neighbors are not both string literals.
        if (isBreak
            && (m_document->token(i - 1) != STRING_LITERAL
                || ! startsWithStringLiteral(m_document, i)
            )
        ) {
            return false;
        }
    }
    return true;
}

/*!
    Tells whether the list opened at @p open, of @p itemCount items, may
    break: a brace initializer list always, an argument list when it has
    more than `[Structure] wrapArgsOver`, or when `[Structure] wrapArgsAt`
    holds at the list's opening.
*/
bool FormatExpressionLayout::mayBreakList(
        int open,
        int itemCount
    ) const
{
    const FormatFileConfig &fileConfig = m_document->configAt(
        m_document->symbols().at(open).from
    );
    // Lets an explicit boolean `wrapArgsOver` rule alone decide.
    if (m_conditions->argsOverIsRule(open)) {
        return m_conditions->argsOver(open, itemCount);
    }
    // Allows brace initializers to expand cleanly when layout breaks.
    if (m_document->token(open) == LBRACE) {
        return true;
    }
    // Leaves empty argument lists unbroken.
    if (itemCount < 1) {
        return false;
    }
    // Breaks when argument count exceeds `[Structure] wrapArgsOver`.
    if (m_conditions->argsOver(open, itemCount)) {
        return true;
    }
    return m_conditions->holds(
        QString(QLL("structure.wrapArgsAt")),
        fileConfig.wrapArgsAt,
        open,
        FormatFileConfig::schema()
            ->programFor(QString(QLL("structure.wrapChainAt")))
    );
}

/*!
    Tells whether the bracket at @p open opens a list this class lays out:
    the arguments of a call (a name, a template's `>`, or a `]` before the
    `(`), or a brace initializer list.
*/
bool FormatExpressionLayout::isListOpen(int open) const
{
    return isListOpenToken(m_document, open);
}

/*!
    Builds the groups of the tokens @p starts that share a source line, in
    order: a run of tokens that start on one line forms one group.
*/
QList<QList<int > > FormatExpressionLayout::lineGroups(
        const QList<int > & starts) const
{
    QList<QList<int > > groups;
    int line = -1;
    // Buckets consecutive token indexes that start on the same source line.
    const int startsCount = starts.size();
    for (int i = 0; i < startsCount; ++i) {
        const int current = m_document->symbolLine(starts.at(i));
        // Opens a new group whenever `starts.at(i)` moves to a different line.
        if (groups.isEmpty() || current != line) {
            groups << QList<int >();
            line = current;
        }
        groups.last() << starts.at(i);
    }
    return groups;
}

/*!
    Builds the indent of a line at the current padding: m_indent, plus one
    step of 4 spaces per padding level.
*/
QByteArray FormatExpressionLayout::pad() const
{
    return continuationPad(m_indent, m_paddingLevel);
}

/*!
    Tells whether @p text, written from the column @p column with
    @p trailing more columns after it, ends within `[Structure] wrapMax`.
*/
bool FormatExpressionLayout::fits(
        int column,
        const QByteArray & text,
        int trailing,
        int token
    ) const
{
    int width = column;
    const int lastBreak = text.lastIndexOf('\n');
    // Measures from column 0 when `text` already contains a line break.
    if (lastBreak >= 0) {
        width = 0;
    }
    const int wrapMax = wrapMaxAt(
        m_document,
        m_document->symbols().at(token).from
    );
    return width + textWidth(text.mid(lastBreak + 1)) + trailing <= wrapMax
        && ! text.contains('\n');
}
