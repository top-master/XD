// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./condition-layout.h"

#include "../format-document.h"
#include "./code-helpers.h"
#include "./expression-layout.h"
#include "./layout-helpers.h"
#include "./scope-conditions.h"

#include <QtCore/QHash>
#include <QtCore/QPair>

/*!
    @class FormatConditionLayout
    @internal

    Lays out a condition, for every rule that breaks one: the content of
    the parentheses of an `if` or a `while`, and the head of a conditional
    expression, before its `?`. Both forms break first before the `||` and
    `&&` of their own level, and keep a comparison whole on a line of its
    own while it fits `[Structure] wrapMax` (see comparisonLines()).

    In a condition's parentheses, each operand line starts with its
    operator, one step (4 spaces) past the keyword's line. A nested group
    breaks too only when it does not fit on its line; its operator lines
    then go one step past those of the group around it. A group of plain
    operands closes its `)` at the end of its last line, and a group that
    holds a parenthesized operand closes it on a line of its own, at the
    indent of the line that opened it. An operand with a conditional
    expression that still passes the wrap column breaks before its `?`, and
    then before its `:` too (see ternaryLines()).
*/

/*!
    Builds the text of the tokens @a first up to @a last of @a document: as
    the file spells it, or on one line under `[Structure] target = any`.
*/
static QByteArray layoutText(
        const FormatDocument *document,
        int first,
        int last)
{
    const int offset = document->symbols().at(first).from;
    return codeTargetAnyAt(document, offset)
        ? oneLineTokens(document, first, last)
        : sourceText(document, first, last);
}

/*!
    Builds a layout of the conditions of @a document; @a conditions decides,
    through `[Structure] wrapArgsAt`, whether a value may move below its `=`
    (see reachesWrapArgsAt()).
*/
FormatConditionLayout::FormatConditionLayout(
        const FormatDocument *document,
        FormatScopeConditions *conditions)
    : m_document(document), m_conditions(conditions)
{
}

/*!
    Builds the layout of the whole condition from the `(` at @a open to the
    `)` at @a close, whose `(` stands at @a column of a line indented by
    @a indent (see group()); its `)` closes on a line of its own.
*/
QByteArray FormatConditionLayout::layoutCondition(
        int open,
        int close,
        int indent,
        int column
    ) const
{
    return this->group(
        open,
        close,
        indent,
        column,
        true,
        this->forcedOperators(open, close),
        0
    );
}

namespace {

/*!
    Names a range of a condition's operands (see `[Structure]
    wrapConditionsPer`): the `(` or `[` that opens it, and the argument of
    that bracket's call it covers, or -1 for all of the bracket.
*/
typedef QPair<int, int > ConditionRange;

/*!
    Tells whether the `(` or `[` at @a open of @a document holds the
    arguments of a call, or an index, rather than a group of operands: a `[`
    always does, and so does a `(` right after a name, a `>`, or a `)`.
*/
static bool opensCall(
        const FormatDocument *document,
        int open)
{
    // Index brackets always belong to an array subscript rather than grouping.
    if (document->token(open) == LBRACK) {
        return true;
    }
    // Treats `(` after a name, template closer, or suffix delimiter as a call.
    switch (document->token(open - 1)) {
    case IDENTIFIER:
    case RPAREN:
    case RBRACK:
    case RANGLE:
    case GTGT:
        return true;
    default:
        return false;
    }
}

} // namespace

/*!
    Steps into redundant outer parentheses and leading `!` negations inside
    a condition from @a open to @a close when its outer level holds no `&&`
    or `||` (see operators()).

    ```
    // Before:
    if ( ! ((first >= A && first <= Z) || (first >= a && first <= z)))
    // `*open` advances from outer `(` to the `(` before `(first >= A ...`.
    ```
*/
void unwrapConditionGroup(
        const FormatDocument *document,
        const FormatConditionLayout & layout,
        int *open,
        int *close)
{
    int o = *open;
    int c = *close;
    // Peels layers while the current group level contains no `&&` or `||`.
    while (layout.operators(o, c).isEmpty()) {
        int cur = o + 1;
        // Skips unary `!` prefixes before the wrapped inner parenthesis.
        while (cur < c - 1 && document->token(cur) == NOT) {
            ++cur;
        }
        // Advances into the inner group only if it closes right before `c`.
        if (cur < c - 1
            && document->token(cur) == LPAREN
            && document->match(cur) == c - 1
        ) {
            o = cur;
            c = c - 1;
        } else {
            break;
        }
    }
    *open = o;
    *close = c;
}

/*!
    Builds the `&&` and `||` tokens of the condition from the `(` at
    @a open to the `)` at @a close that break whatever the width, since
    their range holds more operands than `[Structure] wrapConditionsOver`
    allows (see FormatScopeConditions::conditionsLimit()). The range of an
    operator is, by `[Structure] wrapConditionsPer`:

    * `pair`: the closest brackets around it, or its argument of them when
      they are a call's;
    * `pair-bundle`: the closest brackets of a call around it, else the
      condition's own, hence the groups between count along;
    * `pair-root`: the condition's own parentheses.

    Builds none for `line`, which group() asks at each line instead.
*/
QSet<int > FormatConditionLayout::forcedOperators(
        int open,
        int close
    ) const
{
    QSet<int > forced;
    const int offset = m_document->symbols().at(open).from;
    const QString per = settingValueAt(
        m_document,
        offset,
        QString(QLL("structure.wrapConditionsPer")),
        m_document->configAt(offset).wrapConditionsPer
    ).toString();
    // Defers per-line operand limits to `group()` instead of pre-forcing.
    if (per == QLL("line")) {
        return forced;
    }

    // Finds the range of each operator, and counts the operands of each.
    QList<QPair<int, ConditionRange > > found;
    QHash<ConditionRange, int > counts;
    QList<int > brackets;
    QList<int > arguments;
    // Walks the condition tokens tracking open brackets and argument slots.
    for (int k = open + 1; k < close; ++k) {
        const Token token = m_document->token(k);
        // Jumps past braced initializer lists so inner tokens do not count.
        if (token == LBRACE && m_document->match(k) > k) {
            k = m_document->match(k);
        } else if ((token == LPAREN
                || token == LBRACK
            )
            && m_document->match(k) > k
        ) {
            // Pushes a nested bracket scope and resets its
            // comma argument index.
            brackets << k;
            arguments << 0;
        } else if ((token == RPAREN
                || token == RBRACK
            )
            && ! brackets.isEmpty()
            && m_document->match(k) == brackets.last()
        ) {
            // Pops the matching bracket scope when its closer is reached.
            brackets.removeLast();
            arguments.removeLast();
        } else if (token == COMMA && ! brackets.isEmpty()) {
            // Advances the argument slot inside the innermost open bracket.
            ++arguments.last();
        } else if (isLogicalOperator(token, m_document->language())) {
            // Maps each logical operator to its configured counting range.
            ConditionRange range(
                open,
                -1
            );
            // Uses the innermost bracket or argument scope under `pair` mode.
            if (per == QLL("pair") && ! brackets.isEmpty()) {
                const int inner = brackets.last();
                range = ConditionRange(
                    inner,
                    opensCall(m_document, inner) ? arguments.last() : -1
                );
            } else if (per == QLL("pair-bundle")) {
                // Walks outward to the nearest call or index bracket scope.
                const int bracketsCount = brackets.size();
                for (int b = bracketsCount - 1; b >= 0; --b) {
                    // Picks the innermost call or subscript enclosing this op.
                    if (opensCall(m_document, brackets.at(b))) {
                        range = ConditionRange(brackets.at(b), -1);
                        break;
                    }
                }
            }
            found << qMakePair(k, range);
            counts.insert(range, counts.value(range, 1) + 1);
        }
    }

    // Marks the operators of each range that holds more than its limit.
    QSet<ConditionRange > over;
    // Collects every range whose operand count exceeds `wrapConditionsOver`.
    const auto countsEnd = counts.constEnd();
    for (QHash<ConditionRange, int >::const_iterator i = counts.constBegin(); i != countsEnd; ++i) {
        const int limit = m_conditions->conditionsLimit(
            i.key().first,
            i.value()
        );
        // Flags the range when it exceeds the positive operand limit.
        if (limit > 0 && i.value() > limit) {
            over.insert(i.key());
        }
    }
    // Marks every operator belonging to an over-limit range as forced.
    const int foundCount = found.size();
    for (int i = 0; i < foundCount; ++i) {
        // Inserts the operator index when its range is in the over set.
        if (over.contains(found.at(i).second)) {
            forced.insert(found.at(i).first);
        }
    }
    return forced;
}

/*!
    Ranks @a token among the operators that break a condition without a `&&`
    or `||` of its own, from the loosest, as C++ binds them; -1 for any other.
*/
static int conditionRank(Token token)
{
    // Orders bitwise, shift, additive, and multiplicative tokens before cmps.
    switch (token) {
    case OR:
        return 0;
    case HAT:
        return 1;
    case AND:
        return 2;
    case LTLT:
    case GTGT:
        return 5;
    case PLUS:
    case MINUS:
        return 6;
    case STAR:
    case SLASH:
    case PERCENT:
        return 7;
    default: {
        // Ranks the comparisons right after `&`.
        const int comparison = comparisonRank(token);
        return comparison < 0 ? -1 : 3 + comparison;
    }
    }
}

/*!
    Builds the layout of the one-line condition from the `(` at @a open to
    the `)` at @a close, which holds no `&&` or `||` of its own: broken
    before each of its loosest operators outside of its nested brackets
    (see conditionRank()). An early comparison keeps its right operand's
    tighter operators as the break when those lines fit.
    Each such line sits two steps (8 spaces) past the keyword's line,
    one for the condition's parentheses and one as the operand of an
    operator that does not chain conditions, and the `)` on a line of its own,
    at the keyword's indent. Builds an empty text for a condition with a
    brace in it, or one without any such operator.

    ```
    // Before:
    if (leftValue == firstTerm + secondTerm)
    // After (`==` sits early and tighter `+` fits below):
    if (leftValue == firstTerm
            + secondTerm
    )
    ```
*/
QByteArray FormatConditionLayout::layoutPlain(
        int open,
        int close
    ) const
{
    QList<int > found = loosestOperators(
        m_document,
        open + 1,
        close - 1,
        &conditionRank,
        0,
        Q_NULLPTR
    );
    // Returns empty when the plain condition has no breakable binary op.
    if (found.isEmpty()) {
        return QByteArray();
    }
    const int line = m_document->symbolLine(open);
    const int offset = m_document->symbols().at(open).from;
    const int maximum = wrapMaxAt(m_document, offset);
    const int indent = m_document->indentOf(line).size();
    const int rank = conditionRank(m_document->token(found.first()));
    const int start = m_document->lineStart(line);
    const int comparisonColumn = textWidth(m_document->codeSlice(
        start,
        m_document->symbols().at(found.first()).from
    ));
    // Tries breaking the right-hand side instead of an early single compare.
    if (found.size() == 1
        && (rank == 3
            || rank == 4
        )
        && comparisonColumn < wrapColumn(m_document, offset)
    ) {
        const QList<int > tighter = loosestOperators(
            m_document,
            found.first() + 1,
            close - 1,
            &conditionRank,
            5,
            Q_NULLPTR
        );
        // Verifies every tighter-operator slice stays within `wrapMax`.
        if ( ! tighter.isEmpty()) {
            const int firstWidth = textWidth(m_document->codeSlice(
                start,
                m_document->symbols().at(tighter.first()).from
            ));
            bool fits = firstWidth <= maximum;
            // Checks each wrapped continuation piece against `maximum`.
            const int tighterCount = tighter.size();
            for (int k = 0; k < tighterCount && fits; ++k) {
                const int end = k + 1 < tighter.size() ? tighter.at(k + 1) - 1
                                                       : close - 1;
                fits = indent
                    + 8
                    + textWidth(
                        layoutText(m_document, tighter.at(k), end)
                    )
                        <= maximum;
            }
            // Switches the split points to the tighter right-side operators.
            if (fits) {
                found = tighter;
            }
        }
    }
    const QByteArray pad(
        indent + 8,
        ' '
    );
    // Breaks a long left operand at its tighter operators so that the
    // comparison keeps the same step on its continuation line.
    QList<int > leftOperators;
    if (found.size() == 1
        && comparisonRank(m_document->token(found.first())) >= 0
        && comparisonColumn > maximum
    ) {
        leftOperators = loosestOperators(
            m_document,
            open + 1,
            found.first() - 1,
            &conditionRank,
            5,
            Q_NULLPTR
        );
        bool fits = ! leftOperators.isEmpty()
            && textWidth(m_document->codeSlice(
                start,
                m_document->symbols().at(leftOperators.first()).from
            ))
                <= maximum;
        // Checks each wrapped left operand against `maximum`.
        const int leftOperatorsCount = leftOperators.size();
        for (int k = 0; k < leftOperatorsCount && fits; ++k) {
            const int end = k + 1 < leftOperators.size()
                ? leftOperators.at(k + 1) - 1 : found.first() - 1;
            fits = indent
                + 8
                + textWidth(
                    layoutText(m_document, leftOperators.at(k), end)
                )
                    <= maximum;
        }
        // Keeps the left operand whole when its wrapped lines overflow.
        if ( ! fits) {
            leftOperators.clear();
        }
    }
    QByteArray text = "(";
    // Emits each tighter left operand on a line of its own.
    if (leftOperators.isEmpty()) {
        text += layoutText(m_document, open + 1, found.first() - 1);
    } else {
        text += layoutText(
            m_document,
            open + 1,
            leftOperators.first() - 1
        );
        const int leftOperatorsTotal = leftOperators.size();
        for (int k = 0; k < leftOperatorsTotal; ++k) {
            const int end = k + 1 < leftOperators.size()
                ? leftOperators.at(k + 1) - 1 : found.first() - 1;
            text += "\n" + pad
                + layoutText(m_document, leftOperators.at(k), end);
        }
    }
    // Appends each continuation segment indented 8 columns past the keyword.
    const int foundCount = found.size();
    for (int f = 0; f < foundCount; ++f) {
        const int last = f + 1 < found.size() ? found.at(f + 1) - 1 : close - 1;
        text += "\n" + pad + layoutText(m_document, found.at(f), last);
    }
    return text + "\n" + QByteArray(indent, ' ') + ")";
}

/*!
    Builds the lines of the head of a conditional expression, the tokens
    @a first up to @a last on a line indented by @a indent, which they
    start (see headLines()): the first line without its indent, and every
    later line with its own.
*/
QList<QByteArray > FormatConditionLayout::layoutHead(
        int first,
        int last,
        int indent
    ) const
{
    return this->layoutHead(first, last, indent, indent);
}

QList<QByteArray > FormatConditionLayout::layoutHead(
        int first,
        int last,
        int indent,
        int column
    ) const
{
    const int wrap = wrapColumn(
        m_document,
        m_document->symbols().at(first).from
    );
    return this->headLines(
        first,
        last,
        column < 0 ? indent : column,
        indent,
        wrap,
        0,
        true
    );
}

/*!
    Builds the indexes of the `&&` and `||` tokens of the group that the
    `(` at @a open opens and the `)` at @a close closes, outside of the
    groups nested in it.
*/
QList<int > FormatConditionLayout::operators(
        int open,
        int close
    ) const
{
    QList<int > found;
    // Scans top-level tokens inside `(open, close)`, skipping nested groups.
    for (int k = open + 1; k < close; ++k) {
        const Token token = m_document->token(k);
        // Jumps past nested `(...)` or `[...]` spans to skip inner operators.
        if ((token == LPAREN
                || token == LBRACK
            )
            && m_document->match(k) > k
        ) {
            k = m_document->match(k);
        } else if (isLogicalOperator(token, m_document->language())) {
            // Records a top-level `&&` or `||` at this group nesting depth.
            found << k;
        }
    }
    return found;
}

/*!
    Builds the layout of the group from the `(` at @a open to the `)` at
    @a close, whose `(` stands at @a column of a line indented by
    @a indent; @a isCondition tells that the group is a whole condition,
    whose `)` closes on a line of its own; @a trailing counts the columns
    that follow the group's `)` on its line, the `)` of the groups it ends.

    An operator of @a forced breaks (see forcedOperators()); any other one
    joins its operand to the line while it fits the wrap column. For
    `[Structure] wrapConditionsPer = line`, a line also takes only the
    operands that `[Structure] wrapConditionsOver` lets share it, asked at
    the line's last operand (see FormatScopeConditions::conditionsLimit()).

    ```
    // `compact = never` gives each broken group its own closing line:
    if ( ! ((first >= A
                    && first <= Z)
                || first == '_'
        )
    ) {

    // `compact = always` keeps wrapped condition closers together:
    if ( ! ((first >= A
                && first <= Z)
            || first == '_'
    )) {
    ```
*/
QByteArray FormatConditionLayout::group(
        int open,
        int close,
        int indent,
        int column,
        bool isCondition,
        const QSet<int > & forced,
        int trailing,
        bool inlineClose
    ) const
{
    const QList<int > ops = this->operators(open, close);
    // Unwraps redundant outer `( ! ((...)))` layers for top-level conditions.
    if (isCondition && ops.isEmpty()) {
        int effOpen = open;
        int effClose = close;
        unwrapConditionGroup(m_document, *this, &effOpen, &effClose);
        // Proceeds when the unwrapped inner group actually
        // contains `&&` / `||`.
        if (effOpen > open
            && ! this->operators(effOpen, effClose).isEmpty()
        ) {
            const int extraParens = close - effClose;
            const int offset = m_document->symbols().at(open).from;
            const QByteArray prefix = m_document->codeSlice(
                offset,
                m_document->symbols().at(effOpen).from
            );
            const QSet<int > innerForced = this->forcedOperators(
                effOpen,
                effClose
            );
            // Keeps stacked closing parens grouped when root is compact.
            if (compactAlwaysAt(m_document, offset)) {
                return prefix + this->group(
                        effOpen,
                        effClose,
                        indent,
                        column + textWidth(prefix),
                        true,
                        innerForced,
                        extraParens)
                    + QByteArray(extraParens, ')');
            }
            // Drops inner `)` onto a continuation indent when not compact.
            return prefix + this->group(
                    effOpen,
                    effClose,
                    continuationIndent(indent),
                    column + textWidth(prefix),
                    false,
                    innerForced,
                    extraParens - 1)
                + QByteArray(extraParens - 1, ')')
                + '\n'
                + QByteArray(indent, ' ')
                + ')';
        }
    }
    // Keeps the spaces between the `(` and the first operand, such as the
    // one in `( ! ready`.
    const int gapFrom = m_document->symbolEnd(open);
    QByteArray text = "(" + m_document->codeSlice(
        gapFrom,
        m_document->symbols().at(open + 1).from
    );
    int lineStart = -column;
    bool isComplex = false;
    const FormatFileConfig &fileConfig = m_document->configAt(
        m_document->symbols().at(open).from
    );
    const int maximum = wrapMaxAt(
        m_document,
        m_document->symbols().at(open).from
    );
    const bool isPerLine = settingValueAt(
        m_document,
        m_document->symbols().at(open).from,
        QString(QLL("structure.wrapConditionsPer")),
        fileConfig.wrapConditionsPer
    ).toString()
            == QLL("line");
    // Counts the operands that the current line holds; an operand that
    // takes more than one line ends its last line.
    int onLine = 0;
    bool endsLine = false;
    // Lays out each operand in `ops` plus the trailing tail operand.
    const int opsCount = ops.size();
    for (int k = 0; k <= opsCount; ++k) {
        const int first = k == 0 ? open + 1 : ops.at(k - 1) + 1;
        const int last = k == ops.size() ? close - 1 : ops.at(k) - 1;
        // Counts the columns that follow the last operand on its line: the
        // group's `)` and those it ends, and for a condition still on one
        // line, its `) {`, since the condition then closes there.
        int after = 0;
        // Reserves closing paren and brace width on the final operand.
        if (k == ops.size()) {
            after = ! isCondition ? trailing + 1
                                  : (text.contains('\n') ? 0 : trailing + 3);
        }
        int operandIndent = continuationIndent(indent);
        // Inserts the operator joining operand `k` either inline or wrapped.
        if (k > 0) {
            const QByteArray op = m_document->lexem(ops.at(k - 1));
            const int currentWidth = text.size() - lineStart;

            // Asks `wrapConditionsOver` at the operand that may end the line.
            const int limit = isPerLine
                ? m_conditions->conditionsLimit(
                    open,
                    ops.size() + 1,
                    100.0 * (maximum - currentWidth) / maximum)
                : 0;
            const bool joins = ! forced.contains(ops.at(k - 1))
                && ! endsLine
                && (limit == 0
                    || onLine < limit
                )
                && ! isClosingLine(text.mid(text.lastIndexOf('\n') + 1))
                && currentWidth
                    + op.size()
                    + 2
                    + textWidth(layoutText(m_document, first, last))
                    + after
                        <= wrapColumn(
                            m_document,
                            m_document->symbols().at(open).from
                        );
            // Keeps the operator on the same line when `joins` holds.
            if (joins) {
                text += ' ' + op + ' ';
            } else {
                text += '\n' + continuationPad(indent) + op + ' ';
                lineStart = text.lastIndexOf('\n') + 1;
                onLine = 0;
            }
        }
        const int lineBefore = lineStart;
        const int operandColumn = text.size() - lineStart;

        // Lays out a nested group, after the `!` signs in front of it.
        int start = first;
        // Advances past leading `!` operators around a nested
        // parenthesized group.
        while (start < last && m_document->token(start) == NOT) {
            ++start;
        }
        // Keeps a nested group that fits on one line as it is, hence a
        // condition breaks first at the `&&` and `||` of its own level; a
        // nested group that breaks takes one more step, so that its
        // operators stand apart from those of the group around it.
        const QList<int > nestedOps = m_document->token(start) == LPAREN
            && m_document->match(start) == last
            ? this->operators(start, last) : QList<int >();
        const bool isNested = ! nestedOps.isEmpty();
        const bool fits = operandColumn
            + textWidth(layoutText(m_document, first, last))
            + 1
            + after
                <= wrapColumn(
                    m_document,
                    m_document->symbols().at(first).from
                );
        bool hasForced = false;
        // Stops scanning as soon as one inner operator is already forced.
        const int nestedOpsCount = nestedOps.size();
        for (int n = 0; n < nestedOpsCount && ! hasForced; ++n) {
            hasForced = forced.contains(nestedOps.at(n));
        }
        // Recursively wraps a nested logical group that overflows or is forced.
        if (isNested && ( ! fits || hasForced)) {
            const QByteArray signs = start > first
                ? m_document->codeSlice(
                    m_document->symbols().at(first).from,
                    m_document->symbols().at(start).from)
                : QByteArray();
            const bool reusesParent = ! isCondition
                && k == ops.size()
                && ! text.contains('\n')
                && reusePaddingAt(
                    m_document,
                    m_document->symbols().at(start).from
                );
            text += signs + this->group(
                start,
                last,
                reusesParent ? indent : continuationIndent(indent),
                operandColumn + signs.size(),
                false,
                forced,
                after
            );
            isComplex = true;
        } else {
            text += this->atom(
                first,
                last,
                operandIndent,
                operandColumn,
                &isComplex
            );
        }
        const int newline = text.lastIndexOf('\n');
        // Tracks the start of the latest output line after a multi-line atom.
        if (newline >= 0) {
            lineStart = newline + 1;
        }
        endsLine = lineStart != lineBefore;
        ++onLine;
    }
    // A group that stayed on one line or compacts at its closer stays inline.
    if ( ! inlineClose
        && (isCondition
            || (text.contains('\n')
                && ! compactAlwaysAt(
                    m_document,
                    m_document->symbols().at(open).from,
                    &isComplex
                )
            )
        )
    ) {
        text += '\n' + QByteArray(indent, ' ') + ')';
    } else {
        text += ')';
    }
    return text;
}

/*!
    Builds the text of the operand from the token @a first up to @a last,
    at @a column of a line indented by @a indent: as the file spells it,
    unless it holds a conditional expression that passes the wrap column,
    which then breaks (see ternaryLines()), or a comparison that passes
    `[Structure] wrapMax`, which then breaks before its `==` or such
    (see comparisonLines()). @a isComplex is set for a parenthesized operand,
    and for one that takes more than one line.
*/
QByteArray FormatConditionLayout::atom(
        int first,
        int last,
        int indent,
        int column,
        bool *isComplex
    ) const
{
    const QByteArray text = layoutText(m_document, first, last);
    const bool isParenthesized = m_document->token(first) == LPAREN
        && m_document->match(first) == last;
    // Marks parenthesized operands complex so the enclosing
    // group closes cleanly.
    if (isParenthesized) {
        *isComplex = true;
    }
    const int inner = isParenthesized ? first + 1 : first;
    const int innerLast = isParenthesized ? last - 1 : last;
    int question = -1;
    int colon = -1;
    const int offset = m_document->symbols().at(first).from;
    // Returns the source text unchanged when the whole operand
    // fits `wrapColumn`.
    if (column + textWidth(text) <= wrapColumn(m_document, offset)) {
        return text;
    }

    // Keeps a plain operand's comparison whole while it fits `wrapMax`, else
    // breaks it before its `==` or such, one step past the operand's line.
    if ( ! findTernary(m_document, inner, innerLast, &question, &colon)) {
        // Leaves parenthesized non-ternary atoms intact at their call site.
        if (isParenthesized) {
            return text;
        }
        const QList<int > comparisons = loosestOperators(
            m_document,
            first,
            last,
            &conditionRank,
            3,
            Q_NULLPTR
        );
        // Wraps inside a lone comparison's right operand when breaking at `==`
        // or relational operators still exceeds `wrapMax`.
        if (comparisons.size() == 1
            && conditionRank(m_document->token(comparisons.first())) <= 4
            && continuationIndent(indent) + textWidth(layoutText(
                m_document,
                comparisons.first(),
                last
            ))
                > wrapMaxAt(m_document, offset)
        ) {
            const int comparison = comparisons.first();
            const QByteArray head = layoutText(
                m_document,
                first,
                comparison
            )
                + ' ';
            FormatExpressionLayout value(
                m_document,
                m_conditions,
                indent
            );
            const QByteArray right = value.layout(
                comparison + 1,
                last,
                column + textWidth(head),
                0
            );
            const int split = right.indexOf('\n');
            // Uses the wrapped right side when the head before
            // `\n` fits `wrapMax`.
            if (split >= 0
                && column + textWidth(head) + textWidth(right.left(split))
                    <= wrapMaxAt(m_document, offset)
            ) {
                *isComplex = true;
                return head + right;
            }
        }
        const QList<QByteArray > lines = comparisonLines(
            m_document,
            first,
            last,
            column,
            indent,
            continuationIndent(0)
        );
        // Flags multi-line comparisons as complex for the outer closer rule.
        if (lines.size() > 1) {
            *isComplex = true;
        }
        QByteArray result = lines.first();
        // Joins broken comparison segments into one multi-line byte array.
        const int linesCount = lines.size();
        for (int l = 1; l < linesCount; ++l) {
            result += "\n" + lines.at(l);
        }
        return result;
    }

    // Tries the conditional's breaks in their shared order; a parenthesized
    // operand then closes on a line of its own.
    const QByteArray head = layoutText(m_document, first, question - 1);
    const QByteArray middle = layoutText(m_document, question, colon - 1);
    const QByteArray tail = layoutText(m_document, colon, innerLast);
    const FormatFileConfig &fileConfig = m_document->configAt(offset);
    const QList<QByteArray > lines = ternaryLines(
        head,
        middle,
        tail,
        indent,
        column,
        isParenthesized ? 1 : 0,
        wrapTernaryAt(m_document, offset),
        fileConfig.wrapTernaryCondition,
        joinTernaryAt(m_document, offset)
    );
    QByteArray result;
    // Joins ternary branch lines produced by `ternaryLines()`.
    const int linesTotal = lines.size();
    for (int l = 0; l < linesTotal; ++l) {
        result += (l > 0 ? "\n" : "") + lines.at(l);
    }
    // Closes parenthesized ternaries on their own line when split across lines.
    if (lines.size() > 1) {
        *isComplex = true;
        // Emits the indented closing `)` for a wrapped parenthesized ternary.
        if (isParenthesized) {
            result += '\n' + QByteArray(indent, ' ') + ')';
        }
    } else if (isParenthesized) {
        // Keeps the closing `)` inline when the ternary fit on one line.
        result += ')';
    }
    return result;
}

/*!
    Ranks @a token among the operators that headLines() breaks at, from the
    one it tries first: `||`, then `&&`, then `=`; -1 for any other token.
    Comparisons break last, through comparisonLines().
*/
static int headRank(Token token)
{
    // Orders logical head splits before assignment splits.
    switch (token) {
    case OROR:
        return 0;
    case ANDAND:
        return 1;
    case EQ:
        return 2;
    default:
        return -1;
    }
}

static int qmakeHeadRank(Token token)
{
    const Token logicAnd = COLON;
    const Token logicOr = OR;
    if (token == logicOr) {
        return headRank(OROR);
    }
    if (token == logicAnd) {
        return headRank(ANDAND);
    }
    return token == EQ ? headRank(token) : -1;
}

static bool hasLogicalOperator(
        const FormatDocument *document,
        int first,
        int last)
{
    for (int k = first; k <= last; ++k) {
        if (isLogicalOperator(document->token(k), document->language())) {
            return true;
        }
    }
    return false;
}

/*!
    Builds the lines of the head of a conditional expression, the tokens
    @a first up to @a last, written from @a column of a line
    indented by @a indent: one line when it fits @a wrap, else broken at
    the loosest operators that headRank() ranks, from @a tier on, outside
    of its brackets (see loosestOperators()), and at its comparisons last
    (see comparisonLines()). It breaks before each `||` or `&&`, and
    after an `=` when the head holds a single one that stands at or
    past `[Structure] wrapArgsAt` (see reachesWrapArgsAt());
    an `=` before it stays, and its comparison breaks instead, unless that
    comparison cannot break. Each later part goes one step past @a indent
    and breaks the same way, at a later tier. A comparison on the
    statement's own line (@a startsStatement) breaks two steps in, past the
    one step of the `?`.

    ```
    // Before (parenthesized comparison head before `?`):
    int depth = (source->symbolLine(outerQuestion) > headLine
            || source->symbolLine(outerColon) > headLine)
        ? 1 : 0;

    // After (breaks `>` with extra step inside group without breaking `=`):
    int depth = (source->symbolLine(outerQuestion)
                > headLine
            || source->symbolLine(outerColon) > headLine)
        ? 1 : 0;
    ```
*/
QList<QByteArray > FormatConditionLayout::headLines(
        int first,
        int last,
        int column,
        int indent,
        int wrap,
        int tier,
        bool startsStatement,
        bool forceSplit
    ) const
{
    const QByteArray text = layoutText(m_document, first, last);
    int operands = 1;
    // Counts top-level `&&` and `||` operands while stepping over calls.
    for (int token = first; token <= last; ++token) {
        const Token kind = m_document->token(token);
        // Jumps past function-call argument lists so inner ops do not count.
        if (kind == LPAREN
            && isFunctionCallParen(m_document, token)
            && m_document->match(token) <= last
            && m_document->match(token) > token
        ) {
            token = m_document->match(token);
        } else if (isLogicalOperator(kind, m_document->language())) {
            ++operands;
        }
    }
    const int limit = m_conditions->conditionsLimit(first, operands);
    const bool hasLogic = operands > 1;
    const bool splitAll = (hasLogic
            && limit > 0
            && operands > limit
        )
        || (forceSplit
            && hasLogic
        );
    const int step = continuationIndent(0);
    const bool pureGroup = m_document->token(first) == LPAREN
        && m_document->match(first) == last
        && ! isFunctionCallParen(m_document, first);
    // Splits a parenthesized condition itself when its limit forces breaks,
    // one extra step in because its `(` stays open on the first line.
    if (splitAll && pureGroup) {
        QList<QByteArray > innerLines = this->headLines(
            first + 1,
            last - 1,
            column + 1,
            indent + step,
            wrap,
            0,
            false,
            true
        );
        if (innerLines.size() > 1) {
            innerLines.first().prepend('(');
            innerLines.last().append(')');
            return innerLines;
        }
    }
    // Returns one line directly when the unsplit head already fits `wrap`,
    // unless the condition limit forces its operators onto separate lines.
    if ( ! splitAll && column + textWidth(text) <= wrap) {
        return QList<QByteArray >() << text;
    }
    const int comparisonStep = startsStatement ? 2 * step : step;

    // Finds the operators to break at; an `=` counts only when it is the
    // head's single one, and stands at or past `wrapArgsAt`, or when the
    // comparison cannot break without it.
    int found = -1;
    int (*rankOf)(Token) = m_document->language() == FormatLanguage::Qmake
        ? &qmakeHeadRank : &headRank;
    QList<int > operators = loosestOperators(
        m_document,
        first,
        last,
        rankOf,
        tier,
        &found
    );
    // Evaluates `=` candidates before falling through to comparisons.
    while ( ! operators.isEmpty()
        && m_document->token(operators.first()) == EQ
    ) {
        const int rhsFirst = operators.first() + 1;
        // Routes `lhs = (<chain>)` through `FormatExpressionLayout` so groups
        // keep their `= (` opener and wrap inner `>` / `||` instead of `=`.
        if (operators.size() == 1
            && rhsFirst < last
            && m_document->token(rhsFirst) == LPAREN
            && m_document->match(rhsFirst) == last
        ) {
            const QByteArray prefix = layoutText(
                m_document,
                first,
                rhsFirst - 1
            ).trimmed()
                + ' ';
            QList<QByteArray > rhsLines = this->headLines(
                rhsFirst,
                last,
                column + textWidth(prefix),
                indent,
                wrap,
                0,
                false,
                splitAll
            );
            // Keeps the assignment head beside a parenthesized condition.
            if (rhsLines.size() > 1) {
                rhsLines.first().prepend(prefix);
                return rhsLines;
            }
            FormatExpressionLayout exprLayout(
                m_document,
                m_conditions,
                indent
            );
            const QByteArray laid = exprLayout.layout(
                first,
                last,
                column,
                0
            );
            // Returns the split layout when expression rules broke the group.
            if (laid.contains('\n')) {
                return laid.split('\n');
            }
        }
        // Keeps the break after `=` only when past `wrapArgsAt` or unbreakable.
        if (operators.size() == 1
            && (comparisonLines(
                m_document,
                first,
                last,
                column,
                indent,
                comparisonStep
            ).size()
                    < 2
                || reachesWrapArgsAt(
                    m_document,
                    m_conditions,
                    operators.first()
                )
            )
        ) {
            break;
        }
        operators = loosestOperators(
            m_document,
            first,
            last,
            rankOf,
            found + 1,
            &found
        );
    }
    // Falls back to expression group layout or comparison breaks
    // without `&&`/`||`.
    if (operators.isEmpty()) {
        // Lays out pure parenthesized heads via `FormatExpressionLayout`.
        if (m_document->token(first) == LPAREN
            && m_document->match(first) == last
        ) {
            FormatExpressionLayout exprLayout(
                m_document,
                m_conditions,
                indent
            );
            const QByteArray laid = exprLayout.layout(
                first,
                last,
                column,
                0
            );
            // Uses the expression layout result when it broke the group.
            if (laid.contains('\n')) {
                return laid.split('\n');
            }
        }
        return comparisonLines(
            m_document,
            first,
            last,
            column,
            indent,
            comparisonStep
        );
    }

    // Splits the head after its `=`, or before each of its operators.
    QList<QPair<int, int > > parts;
    // Breaks right after `=` on assignment heads, else before each operator.
    if (m_document->token(operators.first()) == EQ) {
        parts << qMakePair(first, operators.first());
        parts << qMakePair(operators.first() + 1, last);
    } else {
        parts << qMakePair(first, operators.first() - 1);
        // Appends each operator-led slice up to the next operator or `last`.
        const int operatorsCount = operators.size();
        for (int k = 0; k < operatorsCount; ++k) {
            const int end = k + 1 < operators.size() ? operators.at(k + 1) - 1
                                                     : last;
            parts << qMakePair(operators.at(k), end);
        }
    }

    // Lays out each part, the later ones a step in, at the later tiers.
    const QByteArray pad = continuationPad(indent);
    const int partIndent = textWidth(pad);
    QList<QByteArray > lines;
    int grouped = 0;
    const bool logicalSplit = isLogicalOperator(
        m_document->token(operators.first()), m_document->language()
    );
    // Formats each slice recursively and joins short logical slices when valid.
    const int partsCount = parts.size();
    for (int p = 0; p < partsCount; ++p) {
        const bool isFirst = p == 0;
        const int partFirst = parts.at(p).first;
        const int partLast = parts.at(p).second;
        QList<QByteArray > partLines;
        // A logical break comes before a comparison break: keep an operand
        // comparison whole while it fits `wrapMax` on its own line.
        if (logicalSplit
            && ! hasLogicalOperator(m_document, partFirst, partLast)
        ) {
            const QByteArray partText = layoutText(
                m_document,
                partFirst,
                partLast
            );
            const int partOffset = m_document->symbols().at(partFirst).from;
            if (textWidth(partText) <= wrapMaxAt(m_document, partOffset)) {
                partLines << partText;
            }
        }
        if (partLines.isEmpty()) {
            partLines = this->headLines(
                partFirst,
                partLast,
                isFirst ? column : partIndent,
                isFirst ? indent : partIndent,
                wrap,
                found + 1,
                isFirst
                    && startsStatement,
                splitAll
            );
        }
        // Prepends continuation padding on every slice after the first.
        if ( ! isFirst) {
            partLines.first().prepend(pad);
        }
        const Token kind = m_document->token(partFirst);
        const bool logical = isLogicalOperator(kind, m_document->language());
        // Re-joins a short trailing `&&`/`||` operand when
        // width and limit allow.
        if ( ! isFirst
            && logical
            && ! lines.isEmpty()
            && grouped > 0
            && partLines.size() == 1
            && (limit == 0
                || grouped < limit
            )
            && textWidth(lines.last()) + 1 + textWidth(partLines.first().trimmed())
                <= wrap
        ) {
            lines.last() += ' ' + partLines.first().trimmed();
            ++grouped;
            continue;
        }
        grouped = ! isFirst && logical ? 1 : 0;
        lines << partLines;
    }
    return lines;
}


/*!
    Tells whether the condition from the `(` at @a open of @a document to
    the `)` at @a close, which spans several lines, has a line past `[Structure] wrapMax`,
    and each of its operands sits on one line (see operators());
    people lay out a condition whose operand spans lines.
*/
bool isConditionSplitTooLong(
        const FormatDocument *document,
        const FormatConditionLayout & layout,
        int open,
        int close)
{
    const int max = wrapMaxAt(document, document->symbols().at(open).from);
    bool tooLong = false;
    // Scans source lines inside the condition for any line past `wrapMax`.
    for (int l = document->symbolLine(open); l <= document->symbolEndLine(close); ++l) {
        tooLong = tooLong || textWidth(document->codeLineText(l)) > max;
    }
    // Leaves multi-line conditions alone when every line fits `wrapMax`.
    if ( ! tooLong) {
        return false;
    }
    int effOpen = open;
    int effClose = close;
    QList<int > ops = layout.operators(effOpen, effClose);
    // Unwraps redundant outer parens to inspect the real `&&`/`||` level.
    if (ops.isEmpty()) {
        unwrapConditionGroup(document, layout, &effOpen, &effClose);
        ops = layout.operators(effOpen, effClose);
    }
    bool multilineOperand = false;
    // Checks whether any operand spans multiple lines by itself.
    const int opsCount = ops.size();
    for (int k = 0; k <= opsCount; ++k) {
        const int first = k == 0 ? effOpen + 1 : ops.at(k - 1) + 1;
        const int last = k == ops.size() ? effClose - 1 : ops.at(k) - 1;
        // Aborts on empty or malformed operand slices.
        if (first > last) {
            return false;
        }
        // Records whether an operand crosses source lines.
        if (document->symbolLine(first) != document->symbolEndLine(last)) {
            multilineOperand = true;
        }
    }
    // Reports unconditionally when every operand fits on a single line.
    if ( ! multilineOperand) {
        return true;
    }
    // Leaves commented multi-line conditions untouched by auto re-wrapping.
    if (document->hasCommentBetween(
        document->symbols().at(open).from,
        document->symbolEnd(close)
    )) {
        return false;
    }
    // Triggers re-wrapping when an operator line itself overflows `wrapMax`.
    const int opsTotal = ops.size();
    for (int k = 0; k < opsTotal; ++k) {
        const int opLine = document->symbolLine(ops.at(k));
        // Returns true as soon as any operator line exceeds `max`.
        if (textWidth(document->codeLineText(opLine)) > max) {
            return true;
        }
    }
    return false;
}
