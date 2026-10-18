// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./layout-helpers.h"

#include "../format-document.h"
#include "./code-helpers.h"
#include "./comment-layout.h"
#include "./condition-context.h"
#include "./expression-layout.h"
#include "./scope-conditions.h"
#include "../format-file-config.h"

/*!
    Builds the column the code wrap rules break a line at: the first
    `[Structure] wrapBegin` column, never past `[Structure] wrapMax`; a line
    wider than it does not fit. Uses the settings at @a offset.
*/
int wrapColumn(
        const FormatDocument *document,
        int offset)
{
    const FormatFileConfig & fileConfig = document->configAt(offset);
    const int maximum = wrapMaxAt(document, offset);
    int begin = fileConfig.wrapBegin.isEmpty() ? maximum
                                               : fileConfig.wrapBegin.first();
    const QString key = QString(QLL("structure.wrapBegin"));
    begin = FormatFileConfig::countOf(
        settingValueAt(document, offset, key, begin)
    );
    return qMin(begin, maximum);
}

/*!
    Builds the column no line may pass, `[Structure] wrapMax` at @a offset;
    at least 1, hence a share of it never divides by zero.
*/
int wrapMaxAt(
        const FormatDocument *document,
        int offset)
{
    const FormatFileConfig &config = document->configAt(offset);
    const QString key = QString(QLL("structure.wrapMax"));
    const QVariant value = settingValueAt(
        document,
        offset,
        key,
        config.wrapMax
    );
    return qMax(1, FormatFileConfig::countOf(value));
}

/*!
    Builds the column a conditional expression's lines wrap at, `[Structure] wrapTernaryAt`
    at @a offset; at least 1.
*/
int wrapTernaryAt(
        const FormatDocument *document,
        int offset)
{
    const FormatFileConfig &config = document->configAt(offset);
    const QString key = QString(QLL("structure.wrapTernaryAt"));
    const QVariant value = settingValueAt(
        document,
        offset,
        key,
        config.wrapTernaryAt
    );
    return qMax(1, FormatFileConfig::countOf(value));
}

/*!
    Returns true when `structure.joinTernary` resolves to `any` at @a offset of
    @a document.
*/
bool joinTernaryAt(
        const FormatDocument *document,
        int offset)
{
    const FormatFileConfig &config = document->configAt(offset);
    const QString key = QString(QLL("structure.joinTernary"));
    const QVariant value = settingValueAt(
        document,
        offset,
        key,
        config.joinTernary
    );
    if (value.type() == QVariant::Bool) {
        return value.toBool();
    }
    return qFuzzyCompare(value.toDouble(), 0);
}

/*!
    Evaluates the config setting @a key at byte @a offset in @a document,
    returning @a fallback when no conditional expression applies or succeeds.
*/
QVariant settingValueAt(
        const FormatDocument *document,
        int offset,
        const QString & key,
        const QVariant & fallback)
{
    const FormatFileConfig &config = document->configAt(offset);
    // Returns default value immediately when `key` uses no rule expression.
    if ( ! config.hasExpression(key)) {
        return fallback;
    }
    const int token = document->symbolAfter(offset);
    // Resolves via token context when exact, else via offset wrapper context.
    if (token < document->symbols().size()
        && document->symbols().at(token).from == offset
    ) {
        FormatScopeConditions conditions(document);
        const QVariant value = conditions.settingAt(key, token);
        // Returns resolved rule value when token expression succeeds.
        if (value.isValid()) {
            return value;
        }
    } else {
        // Evaluates rule expression through `FormatOffsetContext` at `offset`.
        const FormatOffsetContext context(
            document,
            offset,
            token
        );
        const QVariant value = config.resolveSetting(key, &context);
        // Returns resolved value when offset expression yields a valid result.
        if (value.isValid()) {
            return value;
        }
    }
    return fallback;
}

/*!
    Returns true when `structure.operatorPlacement` resolves to `middle` at
    @a offset of @a document. Its default `isOperator("<<") ? middle : start`
    gives `<<` middle placement and other operators start.
*/
bool operatorsInMiddleAt(
        const FormatDocument *document,
        int offset)
{
    const bool middle = document->configAt(offset).operatorsInMiddle;
    return settingValueAt(
        document,
        offset,
        QString(QLL("structure.operatorPlacement")),
        QString(middle ? QLL("middle") : QLL("start"))
    ).toString()
            == QLL("middle");
}

/*!
    Returns the extra padding for a wrapped list that follows operator @a op.
    A conditional's `?` takes none; an operator that keeps `middle` placement
    and stays inside its line takes none; one that starts a line takes its
    configured padding.
*/
int operatorPaddingFor(
        const FormatDocument *document,
        FormatScopeConditions *conditions,
        int op)
{
    if (op < 0 || op >= document->symbols().size()) {
        return 0;
    }
    const Token token = document->token(op);
    if (token == QUESTION) {
        return 0;
    }
    const bool startsLine = document->firstSymbolOfLine(
        document->symbolLine(op)
    )
            == op;
    if ( ! startsLine
        && operatorsInMiddleAt(document, document->symbols().at(op).from)
    ) {
        return 0;
    }
    return conditions->operatorPadding(op);
}

/*!
    Returns true when `structure.target` resolves to `any` at @a offset of
    @a document.
*/
bool codeTargetAnyAt(
        const FormatDocument *document,
        int offset)
{
    const bool any = document->configAt(offset).codeTarget
            == FormatFileConfig::CodeTargetAny;
    return settingValueAt(
        document,
        offset,
        QString(QLL("structure.target")),
        QString(any ? QLL("any") : QLL("long"))
    ).toString()
            == QLL("any");
}

static bool choiceAlwaysAt(
        const FormatDocument *document,
        int offset,
        const QString &key,
        const QStringList &program,
        FormatFileConfig::Compact fallback,
        const bool *isComplex,
        const bool *isRoot = Q_NULLPTR)
{
    const int token = document->symbolAfter(offset);
    // Evaluates via token scope context when `offset` starts a token.
    if (token < document->symbols().size()
        && document->symbols().at(token).from == offset
    ) {
        FormatScopeConditions conditions(document);
        return key == QLL("structure.reusePadding")
            ? conditions.reusePaddingAt(token, isComplex)
            : conditions.compactAlwaysAt(token, isComplex, isRoot);
    }
    // Falls back to `program` through `FormatOffsetContext`.
    if ( ! program.isEmpty()) {
        const FormatOffsetContext context(
            document,
            offset,
            token
        );
        const QVariant resolved = FormatFileConfig::resolve(
            key,
            program,
            &context
        );
        // Accepts a valid resolved compact mode.
        if (resolved.isValid()) {
            return FormatFileConfig::compactOf(resolved)
                    == FormatFileConfig::CompactAlways;
        }
    }
    return fallback == FormatFileConfig::CompactAlways;
}

/*!
    Returns true when `structure.compact` resolves to `always` at
    @a offset of @a document.
*/
bool compactAlwaysAt(
        const FormatDocument *document,
        int offset,
        const bool *isComplex,
        const bool *isRoot)
{
    const FormatFileConfig & config = document->configAt(offset);
    return choiceAlwaysAt(
        document,
        offset,
        QString(QLL("structure.compact")),
        config.compactCondition,
        config.compact,
        isComplex,
        isRoot
    );
}

/*!
    Returns true when `structure.reusePadding` resolves to `always` at
    @a offset of @a document.
*/
bool reusePaddingAt(
        const FormatDocument *document,
        int offset,
        const bool *isComplex)
{
    const FormatFileConfig & config = document->configAt(offset);
    return choiceAlwaysAt(
        document,
        offset,
        QString(QLL("structure.reusePadding")),
        config.reusePaddingCondition,
        config.reusePadding,
        isComplex
    );
}

/*!
    Returns the column @a steps (4 spaces each) past @a indent.
*/
int continuationIndent(
        int indent,
        int steps)
{
    return indent + 4 * steps;
}

/*!
    Builds spaces up to the column @a steps past @a indent.
*/
QByteArray continuationPad(
        int indent,
        int steps)
{
    return QByteArray(continuationIndent(indent, steps), ' ');
}

/*!
    Tells whether @a token is a binary operator that may start a line.
*/
bool isBinaryOperator(Token token)
{
    // Dispatches known binary and conditional tokens accepted at line starts.
    switch (token) {
    case PLUS: case MINUS: case STAR: case SLASH: case PERCENT:
    case LTLT: case GTGT: case AND: case OR: case HAT:
    case ANDAND: case OROR: case EQEQ: case NE:
    case LANGLE: case RANGLE: case LE: case GE:
    case QUESTION: case COLON:
        return true;
    default:
        return false;
    }
}

/*!
    Tells whether the token at @a index of @a document is inside the
    parentheses of a control statement.
*/
bool isControlHead(
        const FormatDocument *document,
        int index)
{
    // Scans backward skipping balanced expressions to enclosing control head.
    for (int i = index - 1; i >= 0; --i) {
        const Token token = document->token(i);
        // Jumps backward over closed initializer-list brace expressions.
        if (token == RBRACE
            && document->match(i) >= 0
            && document->braceScope(document->match(i))
                == FormatDocument::InitScope
        ) {
            i = document->match(i);
            continue;
        }
        // Stops on hitting statement or block brace boundaries.
        if (token == LBRACE || token == RBRACE) {
            break;
        }
        // Skips balanced sibling `(...)` or `[...]` spans encountered earlier.
        if ((token == RPAREN
                || token == RBRACK
            )
            && document->match(i) >= 0
        ) {
            i = document->match(i);
            continue;
        }
        // Checks enclosing `(` covering `index` for `if`, `while`, or `for`.
        if (token == LPAREN && document->match(i) >= index) {
            const Token keyword = document->token(i - 1);
            // Accepts only `if`, `while`, and `for` control condition heads.
            if (keyword == IF || keyword == WHILE || keyword == FOR) {
                return true;
            }
        }
    }
    return false;
}

/*!
    Finds the preceding operator when the operand before @a next in
    @a document is a call or parenthesized group in the same binary or
    conditional chain.
*/
int precedingChainOperator(
        const FormatDocument *document,
        int next,
        bool respectPlacement)
{
    const Token token = document->token(next);
    const int close = next - 1;
    // Requires `next` to be a binary operator right after a `)` closer.
    if ( ! isBinaryOperator(token) || document->token(close) != RPAREN) {
        return -1;
    }
    const int open = document->match(close);
    int first = open;
    // Include the qualified name of a call in the operand.
    if (document->token(first - 1) == IDENTIFIER) {
        --first;
        // Walks leftward across `.`, `->`, and `::` qualifier segments.
        while ((document->token(first - 1) == DOT
                || document->token(first - 1) == ARROW
                || document->token(first - 1) == SCOPE
            )
            && (document->token(first - 2) == IDENTIFIER
                || document->token(first - 2) == THIS
            )
        ) {
            first -= 2;
        }
    }
    const int previous = first - 1;
    const Token lead = document->token(previous);
    const bool conditional = lead == QUESTION && token == COLON;
    if (conditional) {
        return previous;
    }
    const int rank = operatorPrecedence(token);
    const bool controlHead = isControlHead(document, next);
    const bool binary = rank > 0
        && ! (controlHead
            && (isLogicalOperator(token))
        )
        && operatorPrecedence(lead) == rank
        && isOperandEnd(document->token(previous - 1))
        && ( ! respectPlacement
            || ! operatorsInMiddleAt(
                document,
                document->symbols().at(next).from
            )
        );
    return binary ? previous : -1;
}

/*!
    Tells whether @a text holds only closing brackets and whitespace.
*/
bool isClosingLine(const QByteArray & text)
{
    const QByteArray line = text.trimmed();
    // Rejects empty lines with no closing delimiter tokens.
    if (line.isEmpty()) {
        return false;
    }
    // Verifies every byte on `line` is a closing bracket or whitespace.
    const int lineCount = line.size();
    for (int i = 0; i < lineCount; ++i) {
        const char character = line.at(i);
        // Rejects lines containing any token besides closing delimiters.
        if (character != ')'
            && character != ']'
            && character != '}'
            && character != ' '
            && character != '\t'
        ) {
            return false;
        }
    }
    return true;
}

/*!
    Builds the indent one step less than the content lines inside the group
    whose outermost closing bracket in the run on @a firstClose's line comes
    last: the indent the line that opened the group has, or the content's
    step less one. Returns the index of that closing bracket, or -1 for a
    function-call closer, a control header closer, a brace closer, an
    unpaired bracket, or a group whose content lines are not in @a document.
    Sets @a indent on success.
*/
int closingBracketIndent(
        const FormatDocument *document,
        int firstClose,
        QByteArray *indent)
{
    if (firstClose < 0
        || ! isClosingBracket(document->token(firstClose))
    ) {
        return -1;
    }
    int last = firstClose;
    const int line = document->symbolLine(firstClose);
    const int symbolEnd = document->symbols().size();
    // Follows the closing brackets that share the line to the outermost one.
    while (last + 1 < symbolEnd
        && document->symbolLine(last + 1) == line
        && isClosingBracket(document->token(last + 1))
    ) {
        ++last;
    }
    const int open = document->match(last);
    const Token closer = document->token(last);
    if (open < 0 || closer == RBRACE) {
        return -1;
    }
    const bool control = open > 0
        && (isControlKeyword(document->token(open - 1))
            || controlKeywordFor(document, open) >= 0
        );
    const bool callClose = closer == RPAREN
        && isFunctionCallParen(document, open);
    if (control || callClose) {
        return -1;
    }
    // Measures the shallowest content line inside the group.
    int contentIndent = -1;
    const int openLine = document->symbolLine(open);
    for (int l = openLine + 1; l < line; ++l) {
        const int lead = document->firstSymbolOfLine(l);
        if (lead <= open
            || lead >= last
            || document->isDirectiveLine(l)
        ) {
            continue;
        }
        const int width = textWidth(document->indentOf(l));
        if (contentIndent < 0 || width < contentIndent) {
            contentIndent = width;
        }
    }
    if (contentIndent < continuationIndent(0)) {
        return -1;
    }
    if (indent) {
        *indent = QByteArray(contentIndent - continuationIndent(0), ' ');
    }
    return last;
}

/*!
    Tells whether the closing @a bracket of @a document opened on an earlier
    line than its own.
*/
bool closesEarlierLine(
        const FormatDocument *document,
        int bracket)
{
    const Token token = document->token(bracket);
    const int open = document->match(bracket);
    return (isClosingBracket(token))
        && open >= 0
        && document->symbolLine(open) < document->symbolLine(bracket);
}

/*!
    Tells whether a line of the bracket group from the token @a open of
    @a document to its closing token @a close, which opens on a line indented
    by @a indent, sits at another indent than its brackets give it.

    The padding of a line counts one step (4 spaces)
    per bracket that a line above it left open, and taken away by the
    bracket's closing one on a later line, from that closing line on.
    @a extraPad adds steps while the outer bracket remains open.
    Inside such a bracket, an argument that goes on past the end of its
    line adds one more step to its next lines, until the `,` that ends it,
    unless that line left a bracket open, closes a bracket opened on an
    earlier line, ends with a string literal, or starts with a string literal
    (see startsWithStringLiteral()). Adjacent string literals take that
    extra step; a bracket opened while an argument had that step keeps it
    for its own lines. A line that starts with a binary operator, right
    below another one that does, sits at that line's indent;
    hence the operator lines of one chain line up.
*/
bool hasMisplacedLines(
        const FormatDocument *document,
        int open,
        int close,
        int indent,
        int extraPad)
{
    const int firstLine = document->symbolLine(open);
    const int lastLine = document->symbolLine(close);

    // Lists the brackets open at the current line: each one's closing token,
    // and whether the argument its content is at has the extra step.
    QList<QPair<int, bool > > ranges;
    int k = open;
    bool aboveLeadsWithOperator = false;
    int aboveIndent = -1;
    // Simulates expected indentation line by line across `firstLine..lastLine`.
    for (int l = firstLine; l <= lastLine; ++l) {
        // Closes the ranges whose closing brackets lead the line.
        while (k <= close
            && document->symbolLine(k) == l
            && ! ranges.isEmpty()
            && ranges.last().first == k
        ) {
            ranges.removeLast();
            ++k;
        }

        // Checks the line's indent: an operator line below another one
        // takes its indent, any other line the one its brackets give it.
        const int lead = document->firstSymbolOfLine(l);
        const bool leadsWithOperator = lead >= 0
            && isBinaryOperator(document->token(lead));
        // Compares actual indentation of line `l` against computed `wanted`.
        if (l > firstLine && lead > open && lead <= close) {
            int wanted = aboveIndent;
            // Computes indent from open bracket stack unless aligning ops.
            if ( ! leadsWithOperator
                || ! aboveLeadsWithOperator
                || aboveIndent < 0
            ) {
                int steps = ranges.isEmpty() ? 0 : extraPad;
                // Accumulates 4-space steps per active range and extra flags.
                const int rangesCount = ranges.size();
                for (int r = 0; r < rangesCount; ++r) {
                    steps += ranges.at(r).second ? 2 : 1;
                }
                wanted = continuationIndent(indent, steps);
            }
            // Flags misplacement immediately when line indent misses `wanted`.
            if (textWidth(document->indentOf(l)) != wanted) {
                return true;
            }
            aboveIndent = wanted;
        }
        aboveLeadsWithOperator = leadsWithOperator;

        // Opens and closes the ranges of the rest of the line.
        bool opened = false;
        int last = -1;
        // Advances `k` across all tokens on line `l`, updating open ranges.
        for (; k <= close && document->symbolLine(k) == l; ++k) {
            const Token token = document->token(k);
            const int other = document->match(k);
            last = k;
            // Pushes multi-line open brackets and pops matching line closers.
            if ((token == LPAREN
                    || token == LBRACK
                    || token == LBRACE
                )
                && other > k
                && document->symbolLine(other) > l
            ) {
                ranges.append(qMakePair(other, false));
                opened = true;
            } else if ( ! ranges.isEmpty() && ranges.last().first == k) {
                // Pops bracket ranges whose closing delimiter sits on line `l`.
                ranges.removeLast();
            }
        }

        // Gives the argument that goes on past the line its extra step, or
        // takes it away at its `,`.
        if (last < 0 || ranges.isEmpty()) {
            continue;
        }
        const Token end = document->token(last);
        // Clears extra step at `,`, sets for split strings or broken args.
        if (end == COMMA) {
            ranges.last().second = false;
        } else if (end == STRING_LITERAL
            && startsWithStringLiteral(document, last + 1)
        ) {
            // Indents adjacent multi-line string literal continuations extra.
            ranges.last().second = true;
        } else if ( ! opened
            && ! closesEarlierLine(document, last)
            && end != STRING_LITERAL
            && lead >= 0
            && ! startsWithStringLiteral(document, lead)
        ) {
            // Gives incomplete multi-line arguments an extra indent step.
            ranges.last().second = true;
        }
    }
    return false;
}

/*!
    Tells whether the token @a token of @a document starts a string literal:
    a `"` string, or one with an encoding or raw prefix (`u8"`, `u"`, `U"`,
    `L"`, `R"`, and the like), which the tokenizer reads as a name right
    before the string.
*/
bool startsWithStringLiteral(
        const FormatDocument *document,
        int token)
{
    // Guards `token` bounds before indexing document tokens.
    if (token < 0 || token >= document->symbols().size()) {
        return false;
    }
    // Matches bare `"..."` string literals immediately.
    if (document->token(token) == STRING_LITERAL) {
        return true;
    }
    static const char *const prefixes[] = {
        "u8",
        "u",
        "U",
        "L",
        "R",
        "u8R",
        "uR",
        "UR",
        "LR"
    };
    // Requires identifier prefix adjacent to a following string token.
    if (document->token(token) != IDENTIFIER
        || token + 1 >= document->symbols().size()
        || document->token(token + 1) != STRING_LITERAL
        || document->symbols().at(token + 1).from != document->symbolEnd(token)
    ) {
        return false;
    }
    const QByteArray name = document->lexem(token);
    // Compares the identifier lexeme against known string-literal prefixes.
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); ++i) {
        // Accepts valid C++11, wide, or raw string prefix identifiers.
        if (name == prefixes[i]) {
            return true;
        }
    }
    return false;
}

/*!
    Tells whether the string literal token at @a token of @a document ends
    with a \n escape, as the last part of its content.
*/
bool stringLiteralEndsWithNewline(
        const FormatDocument *document,
        int token)
{
    const QByteArray literal = document->lexem(token);
    if (literal.size() < 2
        || literal.at(0) != '"'
        || literal.at(literal.size() - 1) != '"'
    ) {
        return false;
    }
    const QByteArray content = literal.mid(1, literal.size() - 2);
    for (int i = 0; i < content.size(); ++i) {
        if (content.at(i) != '\\' || i + 1 >= content.size()) {
            continue;
        }
        if (content.at(i + 1) == 'n' && i + 2 == content.size()) {
            return true;
        }
        ++i;
    }
    return false;
}

/*!
    Returns the number of characters before the first \n escape of the
    string literal token at @a token of @a document.
*/
int stringLiteralFirstPartLength(
        const FormatDocument *document,
        int token)
{
    const QByteArray literal = document->lexem(token);
    if (literal.size() < 2
        || literal.at(0) != '"'
        || literal.at(literal.size() - 1) != '"'
    ) {
        return literal.size();
    }
    const QByteArray content = literal.mid(1, literal.size() - 2);
    for (int i = 0; i < content.size(); ++i) {
        if (content.at(i) != '\\' || i + 1 >= content.size()) {
            continue;
        }
        if (content.at(i + 1) == 'n') {
            return i;
        }
        ++i;
    }
    return content.size();
}

/*!
    Tells whether an adjacent string literal pair from @a first up to @a last
    of @a document has a boundary that `wrapStringLines` puts on its own line:
    the literal before it ends with a \n escape and the part after it is at
    least @a minChars characters long.
*/
bool hasWrappedStringBoundary(
        const FormatDocument *document,
        int first,
        int last,
        int minChars)
{
    if (minChars <= 0) {
        return false;
    }
    for (int i = first + 1; i <= last; ++i) {
        if (document->token(i - 1) == STRING_LITERAL
            && document->token(i) == STRING_LITERAL
            && stringLiteralEndsWithNewline(document, i - 1)
            && stringLiteralFirstPartLength(document, i) >= minChars
        ) {
            return true;
        }
    }
    return false;
}

/*!
    Builds the text of @a document from the start of the token @a first up to
    the end of the token @a last, as the file spells it.
*/
QByteArray sourceText(
        const FormatDocument *document,
        int first,
        int last)
{
    // Returns empty byte array when the token range is empty or inverted.
    if (last < first) {
        return QByteArray();
    }
    const int from = document->symbols().at(first).from;
    return document->codeSlice(from, document->symbolEnd(last));
}

/*!
    Finds the first `?` of a conditional expression among the tokens from
    @a first up to @a last of @a document, outside of every bracket pair,
    and its matching `:`. Returns false when either token is absent.
*/
bool findTernary(
        const FormatDocument *document,
        int first,
        int last,
        int *question,
        int *colon)
{
    *question = -1;
    *colon = -1;
    int depth = 0;
    // Match the outer conditional while skipping nested brackets.
    for (int k = first; k <= last; ++k) {
        const Token token = document->token(k);
        // Jumps past nested brackets, tracks `?` depth, matches first `:`.
        if ((token == LPAREN
                || token == LBRACK
                || token == LBRACE
            )
            && document->match(k) > k
        ) {
            k = document->match(k);
        } else if (token == QUESTION) {
            // Records the outermost `?` index before incrementing depth.
            if (*question < 0) {
                *question = k;
            }
            ++depth;
        } else if (token == COLON && depth > 0 && --depth == 0) {
            // Records matching `:` once outermost `?` depth returns to 0.
            *colon = k;
            return true;
        }
    }
    return false;
}

/*!
    Tells whether the token @a token of @a document sits in a branch of a
    conditional expression, which lets a list there use `wrapMax`.
*/
bool insideTernaryBranch(
        const FormatDocument *document,
        int token)
{
    const int first = document->headStart(token);
    const int end = statementEnd(document, first);
    int question = -1;
    int colon = -1;
    return end > token
        && findTernary(document, first, end - 1, &question, &colon)
        && question < token;
}

/*!
    Tells whether a `<` after @a token opens template arguments: after a
    name, a cast keyword, or `template`.
*/
static bool opensTemplate(Token token)
{
    return token == IDENTIFIER
        || token == STATIC_CAST
        || token == DYNAMIC_CAST
        || token == CONST_CAST
        || token == REINTERPRET_CAST
        || token == TEMPLATE;
}

/*!
    Builds the index of the `>` that closes the template arguments opened by
    the `<` at @a angle of @a document, before @a end; -1 when a `(`, `&&`,
    `||`, `?` or `;` comes first, hence the `<` compares.
*/
int templateClose(
        const FormatDocument *document,
        int angle,
        int end)
{
    int depth = 0;
    // Balances `<`, `>`, and `>>` until depth returns to 0 or expression ends.
    for (int i = angle; i < end; ++i) {
        const Token token = document->token(i);
        // Aborts on operators or statement tokens proving `<` is relational.
        if (token == LPAREN
            || isLogicalOperator(token)
            || token == QUESTION
            || token == SEMIC
        ) {
            return -1;
        }
        // Adjusts angle nesting depth for `<`, `>`, and `>>` tokens.
        if (token == LANGLE) {
            ++depth;
        } else if (token == RANGLE) {
            // Closes one angle bracket nesting level.
            --depth;
        } else if (token == GTGT) {
            // Closes two angle bracket nesting levels for unsplit `>>`.
            depth -= 2;
        }
        // Returns the closing token index once nesting depth clears.
        if (depth <= 0) {
            return i;
        }
    }
    return -1;
}

/*!
    Builds the indexes of the operators that break the tokens @a first up to
    @a last of @a document: those of the loosest rank that @a rankOf gives,
    from @a fromRank on, outside of nested brackets and template arguments,
    and that are no unary sign (one that starts the range or follows no end
    of an operand). Gives that rank to @a rank, unless it is null. Builds an
    empty list when no operator ranks, or when a brace stands at the
    range's own level.

    @a rankOf gives each operator its rank, the loosest 0, and -1 to a
    token that does not break; hence a rule breaks first where its tokens
    hold together least.
*/
QList<int > loosestOperators(
        const FormatDocument *document,
        int first,
        int last,
        int (*rankOf)(Token),
        int fromRank,
        int *rank)
{
    QList<int > found;
    int best = -1;
    // Scans `first..last` collecting top-level operators of loosest rank.
    for (int k = first; k <= last; ++k) {
        const Token token = document->token(k);
        // Aborts operator breaking when an inner brace block is encountered.
        if (token == LBRACE) {
            return QList<int >();
        }
        // Skips balanced parenthesized or subscripted subexpressions.
        if ((token == LPAREN
                || token == LBRACK
            )
            && document->match(k) > k
        ) {
            k = document->match(k);
            continue;
        }
        // Skips balanced `<...>` template argument lists after names or casts.
        if (token == LANGLE
            && k > first
            && opensTemplate(document->token(k - 1))
        ) {
            const int close = templateClose(document, k, last + 1);
            // Jumps past the matching closing `>` when template parsing holds.
            if (close > k) {
                k = close;
                continue;
            }
        }
        const int tokenRank = rankOf(token);
        // Skips unranked, tighter-ranked, leading, or unary operator tokens.
        if (tokenRank < fromRank
            || (best >= 0
                && tokenRank > best
            )
            || k == first
            || ! isOperandEnd(document->token(k - 1))
        ) {
            continue;
        }
        // Resets collected list when a strictly looser rank is found.
        if (tokenRank < best || best < 0) {
            found.clear();
            best = tokenRank;
        }
        found << k;
    }
    // Reports the loosest discovered rank back to caller if requested.
    if (rank) {
        *rank = best;
    }
    return found;
}

/*!
    Tells whether the token at @a token of @a document stands at or
    past `[Structure] wrapArgsAt`: whether its condition
    (see FormatScopeConditions::holds()) holds, its `spaceUsed` being the
    share of `[Structure] wrapMax` the line uses up to right after the token.
    A list may break after such a `(`; a value may move below such an `=`.
*/
bool reachesWrapArgsAt(
        const FormatDocument *document,
        FormatScopeConditions *conditions,
        int token)
{
    const FormatFileConfig &fileConfig = document->configAt(
        document->symbols().at(token).from
    );
    return conditions->holds(
        QString(QLL("structure.wrapArgsAt")),
        fileConfig.wrapArgsAt,
        token,
        FormatFileConfig::schema()
            ->programFor(QString(QLL("structure.wrapChainAt")))
    );
}

/*!
    ```
    // Rank 0 (`==`, `!=`) breaks looser than rank 1 (`<`, `>`, `<=`, `>=`):
    a < b
        == c < d
    ```

    Ranks @a token among the comparison operators, from the loosest:
    `==` and `!=`, then `<`, `>`, `<=` and `>=`; -1 for any other token.
*/
int comparisonRank(Token token)
{
    // Assigns equality operators rank 0 and relational operators rank 1.
    switch (token) {
    case EQEQ:
    case NE:
        return 0;
    case LANGLE:
    case RANGLE:
    case LE:
    case GE:
        return 1;
    default:
        return -1;
    }
}

/*!
    ```
    // Breaks only once the whole comparison fails to fit `wrapMax`:
    column + textWidth(oneLine) + semi
        > wrapMaxAt(source, from);
    ```

    Builds the lines of the operand from the token @a first up to @a last
    of @a document, written from @a column of a line indented by @a indent:
    one line while it fits `[Structure] wrapMax`, hence a comparison stays
    whole on a line of its own where it can; else broken before each of its
    loosest comparison operators (see loosestOperators()), each such line
    @a step columns past @a indent.
*/
QList<QByteArray > comparisonLines(
        const FormatDocument *document,
        int first,
        int last,
        int column,
        int indent,
        int step)
{
    const QByteArray text = sourceText(document, first, last);
    const QList<int > operators = loosestOperators(
        document,
        first,
        last,
        &comparisonRank,
        0,
        Q_NULLPTR
    );
    // Keeps the whole comparison on one line while it fits `wrapMax`.
    if (operators.isEmpty()
        || column + textWidth(text)
            <= wrapMaxAt(document, document->symbols().at(first).from)
    ) {
        return QList<QByteArray >() << text;
    }
    const QByteArray pad(
        indent + step,
        ' '
    );
    QList<QByteArray > lines;
    lines << sourceText(document, first, operators.first() - 1);
    // Emits each comparison operator slice on an indented continuation line.
    const int operatorsCount = operators.size();
    for (int k = 0; k < operatorsCount; ++k) {
        const int end = k + 1 < operators.size() ? operators.at(k + 1) - 1
                                                 : last;
        lines << pad + sourceText(document, operators.at(k), end);
    }
    return lines;
}

/*!
    Builds the first and last token of each argument between the brackets at
    @a open and @a close of @a document, split at the commas outside of
    nested brackets and template arguments (a `<` after a name, closed
    before any `(`, `&&`, `||`, `?` or `;`; any other `<` compares); an
    empty list for no argument. A trailing comma (`{ a, b, }`) ends the last
    argument, and adds no empty one.
*/
QList<QPair<int, int > > splitArguments(
        const FormatDocument *document,
        int open,
        int close)
{
    QList<QPair<int, int > > arguments;
    // Returns an empty list for empty brackets like `()`.
    if (close <= open + 1) {
        return arguments;
    }
    int from = open + 1;
    // Scans interior tokens splitting items on top-level commas.
    for (int i = open + 1; i < close; ++i) {
        const Token token = document->token(i);
        // Jumps past nested parenthesized, subscripted, or braced spans.
        if ((token == LPAREN
                || token == LBRACK
                || token == LBRACE
            )
            && document->match(i) > i
        ) {
            i = document->match(i);
            continue;
        }
        // Skips commas inside template `<...>` argument lists after names.
        if (token == LANGLE && document->token(i - 1) == IDENTIFIER) {
            i = qMax(i, templateClose(document, i, close));
            continue;
        }
        // Completes the current argument item upon hitting a top-level `,`.
        if (token == COMMA) {
            arguments << qMakePair(from, i - 1);
            from = i + 1;
        }
    }

    // Leaves out the empty item after a trailing comma (`{ a, b, }`).
    if (from <= close - 1) {
        arguments << qMakePair(from, close - 1);
    }
    return arguments;
}

/*!
    ```
    // Prefers breaking at `:` under `?`, then `?` on continuation, then both:
    cond ? trueExpr
         : falseExpr;
    ```

    Builds the lines of a conditional expression whose part before the `?`
    is @a head, whose `?` part is @a middle, and whose `:` part is @a tail,
    written from the column @a column of a line indented by @a indent, with
    @a trailing characters after it on its last line: one line when that
    fits the @a wrap column and @a wrapCondition lets the condition stay
    there; else tries a break at `:` aligned under `?`, then at `?`, then at
    both signs on continuation lines. @a joinBranches keeps the `?` part and
    the `:` part together on one line while they fit.
*/
QList<QByteArray > ternaryLines(
        const QByteArray & head,
        const QByteArray & middle,
        const QByteArray & tail,
        int indent,
        int column,
        int trailing,
        int wrap,
        bool wrapCondition,
        bool joinBranches)
{
    const QByteArray oneLine = head + ' ' + middle + ' ' + tail;
    // Keeps the entire ternary expression on one line when fitting `wrap`.
    if ( ! wrapCondition
        && column + textWidth(oneLine) + trailing <= wrap
    ) {
        return QList<QByteArray >() << oneLine;
    }
    const QByteArray colonPad(
        column + textWidth(head) + 1,
        ' '
    );
    // Aligns `:` beneath `?` when both lines remain within `wrap`.
    if ( ! wrapCondition
        && column + textWidth(head) + 1 + textWidth(middle) <= wrap
        && textWidth(colonPad) + textWidth(tail) + trailing <= wrap
    ) {
        return QList<QByteArray >() << head + ' ' + middle << colonPad + tail;
    }
    const QByteArray pad = continuationPad(indent);
    const QByteArray rest = pad + middle + ' ' + tail;
    // Keeps `? middle : tail` together on one padded line when fitting.
    if (joinBranches && textWidth(rest) + trailing <= wrap) {
        return QList<QByteArray >() << head << rest;
    }
    return QList<QByteArray >() << head << pad + middle << pad + tail;
}

/*!
    Tells whether the `(` at @a paren of @a document opens the parameter
    list of a function's declaration or definition, at file, namespace or
    class or block scope: its name follows a type, or it is a constructor,
    a destructor, or an operator, such as `operator==`, `operator()`,
    or a conversion (`operator bool`, `operator QString`).
*/
bool isDeclarationParen(
        const FormatDocument *document,
        int paren)
{
    const FormatDocument::Scope scope = document->scopeOf(paren);
    // Rejects `(` tokens inside scopes that cannot contain declarations.
    if (scope != FormatDocument::FileScope
        && scope != FormatDocument::NamespaceScope
        && scope != FormatDocument::ClassScope
        && scope != FormatDocument::FunctionScope
        && scope != FormatDocument::BlockScope
    ) {
        return false;
    }

    // Excludes control condition headers such as `if (...)` and `while (...)`.
    if (controlKeywordFor(document, paren) >= 0) {
        return false;
    }

    // An initializer expression cannot be a function parameter declaration.
    if (scope == FormatDocument::FunctionScope
        || scope == FormatDocument::BlockScope
    ) {
        const Token first = document->token(paren + 1);
        if (first == AND || first == THIS || first == NEW
            || first == INTEGER_LITERAL || first == FLOATING_LITERAL
            || first == STRING_LITERAL || first == CHARACTER_LITERAL
            || first == STATIC_CAST || first == REINTERPRET_CAST
            || first == DYNAMIC_CAST || first == CONST_CAST
        ) {
            return false;
        }
    }

    // Finds where the name starts: at the `operator` keyword of an operator,
    // whose symbol or conversion type (up to 16 tokens) comes between it and
    // the `(`; a `;`, a brace, or a `:` ends the search, as does a bracket
    // other than the `()` of `operator()`.
    int name = paren - 1;
    bool isOperator = false;
    // Walks backward up to 16 tokens seeking `operator` or declarator bounds.
    for (int k = paren - 1; k >= qMax(1, paren - 16); --k) {
        const Token token = document->token(k);
        // Stops immediately upon finding an explicit `operator` keyword.
        if (token == OPERATOR) {
            name = k;
            isOperator = true;
            break;
        }
        // Halts the backward scan at declaration or statement boundaries.
        if (token == SEMIC
            || token == LBRACE
            || token == RBRACE
            || token == COLON
            || ((token == LPAREN
                    || token == RPAREN
                )
                && k < paren - 2
            )
        ) {
            break;
        }
    }
    // Detects function-pointer declaration groups shaped like `Ret (*name)(...)`.
    if ( ! isOperator && document->token(name) == RPAREN) {
        const int pointerOpen = document->match(name);
        // Verifies an interior `*` and preceding return type ahead of `(*`.
        if (pointerOpen >= 1 && pointerOpen < name) {
            bool hasStar = false;
            // Checks whether `*` occurs inside the pointer declarator group.
            for (int t = pointerOpen + 1; t < name; ++t) {
                hasStar |= document->token(t) == STAR;
            }
            const Token before = document->token(pointerOpen - 1);
            // Accepts function-pointer signatures preceded by a return type.
            if (hasStar && (isTypeEnd(before) || before == AND)) {
                return true;
            }
        }
    }
    // Rejects unnamed declarators without an `operator` or function name.
    if ( ! isOperator && document->token(name) != IDENTIFIER) {
        return false;
    }
    // Accepts destructor headers whose declarator identifier follows `~`.
    if ( ! isOperator && document->token(name - 1) == TILDE) {
        return true;
    }
    const int unqualified = name;
    // Steps backward over `Scope::` qualifiers preceding `name`.
    while (name >= 2
        && document->token(name - 1) == SCOPE
        && document->token(name - 2) == IDENTIFIER
    ) {
        name -= 2;
    }
    const Token typeEnd = document->token(name - 1);
    // `emit` and `Q_EMIT` introduce calls rather than return types.
    if ((scope == FormatDocument::FunctionScope
            || scope == FormatDocument::BlockScope
        )
        && typeEnd == IDENTIFIER
        && (document->lexem(name - 1) == "emit"
            || document->lexem(name - 1) == "Q_EMIT")
    ) {
        return false;
    }
    // Validates declarations whose qualified name follows a return type.
    if (isTypeEnd(typeEnd) || typeEnd == AND) {
        // Confirms trailing `>` or `>>` actually closes a template type list.
        if (typeEnd == RANGLE || typeEnd == GTGT) {
            int depth = 0;
            bool closed = false;
            // Balances `<`, `>`, and `>>` leftward without leaving statement.
            for (int k = name - 1; k >= 0; --k) {
                const Token tok = document->token(k);
                // Stops template search at delimiter or group tokens.
                if (tok == SEMIC
                    || tok == LBRACE
                    || tok == RBRACE
                    || tok == LPAREN
                    || tok == RPAREN
                ) {
                    break;
                }
                depth += tok == RANGLE
                    ? 1 : (tok == GTGT ? 2 : (tok == LANGLE ? -1 : 0));
                // Marks closed once matching `<` brings nesting back to zero.
                if (depth <= 0) {
                    closed = tok == LANGLE;
                    break;
                }
            }
            // Rejects relational `a > fn(x)` comparisons misread
            // as template return.
            if ( ! closed) {
                return false;
            }
        }
        // Screens local function or block scopes against
        // comparison or binary heads.
        if (scope == FormatDocument::FunctionScope
            || scope == FormatDocument::BlockScope
        ) {
            int angleDepth = 0;
            // Rejects expressions preceded by assignment or binary operators.
            for (int k = name - 1; k >= 0; --k) {
                const Token tok = document->token(k);
                // Stops safely at enclosing statement delimiters or labels.
                if (tok == SEMIC
                    || tok == LBRACE
                    || tok == RBRACE
                    || tok == COLON
                ) {
                    break;
                }
                // Tracks template angle nesting while scanning backward.
                if (tok == RANGLE || tok == GTGT) {
                    angleDepth += tok == GTGT ? 2 : 1;
                    continue;
                }
                // Pops one angle nesting level when matching an opening `<`.
                if (tok == LANGLE && angleDepth > 0) {
                    --angleDepth;
                    continue;
                }
                // Ignores comparison-like tokens inside balanced `<...>`.
                if (angleDepth > 0) {
                    continue;
                }
                // Rejects parentheses inside expression, return, or
                // operator contexts.
                if (tok == LPAREN
                    || tok == RPAREN
                    || tok == RETURN
                    || tok == EQ
                    || isLogicalOperator(tok)
                    || tok == NOT
                    || tok == QUESTION
                    || tok == EQEQ
                    || tok == NE
                    || tok == LANGLE
                    || tok == LE
                    || tok == GE
                    || tok == PLUS
                    || tok == MINUS
                    || tok == SLASH
                    || tok == PERCENT
                    || tok == COMMA
                ) {
                    return false;
                }
            }
        }
        return true;
    }

    // A qualified name with no type before it: an operator, such as a
    // conversion, or a constructor, whose name repeats its class's.
    if (name < unqualified) {
        return isOperator
            || document->lexem(paren - 1) == document->lexem(paren - 3);
    }
    const bool afterAccess = document->isAccessLabel(name - 1);
    return scope == FormatDocument::ClassScope
        && (typeEnd == SEMIC
            || typeEnd == LBRACE
            || typeEnd == RBRACE
            || afterAccess
            || typeEnd == EXPLICIT
            || typeEnd == INLINE
        );
}

/*!
    Tells whether the `:` at @a index of @a document belongs to a `?` of its
    own statement, rather than starting an initializer list or a label.
*/
static bool isTernaryColon(
        const FormatDocument *document,
        int index)
{
    // Walks backward skipping inner groups until matching `?` or delimiter.
    for (int k = index - 1; k >= 0; --k) {
        const Token token = document->token(k);
        // Jumps backward over complete parenthesized or bracketed operands.
        if ((token == RPAREN
                || token == RBRACK
            )
            && document->match(k) >= 0
        ) {
            k = document->match(k);
            continue;
        }
        // Recognizes `:` as part of a ternary expression upon hitting `?`.
        if (token == QUESTION) {
            return true;
        }
        // Rejects ternary ownership once statement boundaries intervene.
        if (token == SEMIC || token == LBRACE || token == RBRACE) {
            return false;
        }
    }
    return false;
}

/*!
    Places the operators on either side of a multiline operand at the same
    indentation. A call closes on its last argument. A parenthesized
    operand keeps its own closing layout.
*/
bool layoutChainOperand(
        const FormatDocument *document,
        FormatScopeConditions *conditions,
        int next,
        QVector<AstTransformState::SpanRewrite > *edits)
{
    const int close = next - 1;
    // Requires the operand right before `next` to close a multiline group.
    if ( ! closesEarlierLine(document, close)) {
        return false;
    }
    const int previous = precedingChainOperator(document, next);
    // Aborts when no matching same-rank chain operator precedes the operand.
    if (previous < 1) {
        return false;
    }
    const int first = previous + 1;
    const int open = document->match(close);
    const int from = document->symbolEnd(previous - 1);
    const int end = document->symbols().at(next).from;
    // Leaves gaps containing protected comments or directives untouched.
    if (document->hasProtectedCommentBetween(from, end)
        || document->spansDirective(from, end)
    ) {
        return false;
    }
    const int line = document->symbolLine(previous);
    const bool startsLine = document->firstSymbolOfLine(line) == previous;
    const bool conditional = document->token(previous) == QUESTION;
    const QByteArray pad = startsLine
        ? document->indentOf(line)
        : continuationPad(
            textWidth(document->indentOf(line)),
            conditional ? 1 : operatorPaddingFor(document, conditions, previous)
        );
    const QByteArray newline = document->text().mid(
        document->lineEnd(line) - 1,
        1
    )
            == "\r" ? "\r\n" : "\n";
    const QByteArray gap = newline + pad;
    const int closeEnd = document->symbolEnd(close);
    // Reflows multiline call operands with symmetrical operator gaps.
    if (first < open) {
        const bool keepInline = ! startsLine && ! conditional;
        const int layoutIndent = keepInline
            ? textWidth(document->indentOf(line)) : textWidth(pad);
        FormatExpressionLayout layout(
            document,
            conditions,
            layoutIndent
        );
        const int lineStart = document->lineStart(line);
        const int operatorColumn = keepInline
            ? textWidth(document->codeSlice(lineStart, from)) + 1
            : textWidth(pad);
        const int column = operatorColumn
            + document->lexem(previous).size()
            + 1;
        const QByteArray flat = layout.oneLine(first, close);
        QByteArray operand = flat;
        const int limit = conditional ? wrapMaxAt(document, from)
                                      : wrapColumn(document, from);
        // Wraps operand call arguments when flat width exceeds `limit`.
        if (column + textWidth(flat) > limit) {
            const int extraPad = keepInline
                ? operatorPaddingFor(document, conditions, previous) : 0;
            operand = layout.layoutList(
                first,
                open,
                close,
                column,
                true,
                0,
                extraPad
            );
            // Restores CRLF line endings when source lines use CRLF.
            if (newline == "\r\n") {
                operand.replace("\r\n", "\n");
                operand.replace("\n", newline);
            }
        }
        const QByteArray leadGap = keepInline ? QByteArray(" ") : gap;
        const QByteArray replacement = leadGap
            + document->lexem(previous)
            + ' '
            + operand
            + gap;
        // Queues operand and boundary span edit when formatted bytes differ.
        if (replacement != document->codeSlice(from, end)) {
            // Appends the combined operand rewrite when `edits` is provided.
            if (edits) {
                edits->append(
                    AstTransformState::SpanRewrite(
                        from,
                        end,
                        restoreCommentsInReplacement(
                            document,
                            from,
                            end - from,
                            replacement
                        )
                    )
                );
            }
        }
    } else if (document->codeSlice(closeEnd, end) != gap) {
        // Aligns trailing operator onto `gap` after a parenthesized operand.
        if (edits) {
            edits->append(
                AstTransformState::SpanRewrite(
                    closeEnd,
                    end,
                    restoreCommentsInReplacement(
                        document,
                        closeEnd,
                        end - closeEnd,
                        gap
                    )
                )
            );
        }
    }
    return true;
}

/*!
    Joins the line that the operator at @a index of @a document leads to the
    line before it, when that one holds only closing brackets and the joined
    line fits `wrapMax`. The `&&` and `||` operators, a comparison operator
    (`>`, `<=`, `==` and the rest), a prefix `++` or `--`, a `:` without its
    `?`, a block's `}`, and the head of a control statement (whose body
    follows it) keep their lines. Returns whether the edit was queued.
*/
bool joinsClosingLine(
        const FormatDocument *document,
        int index,
        QVector<AstTransformState::SpanRewrite > *edits)
{
    const Token token = document->token(index);
    // Keeps logical and comparison operators on their own continuation lines.
    // A comparison breaks below the line that its head ends, never on it.
    if (isLogicalOperator(token)
        || comparisonRank(token) >= 0
    ) {
        return false;
    }
    const Token next = document->token(index + 1);
    const bool isPostfix = (token == INCR
            || token == DECR
        )
        && (next == SEMIC
            || next == RPAREN
            || next == RBRACK
            || next == COMMA
        );
    const bool isTight = isPostfix
        || token == DOT
        || token == ARROW
        || token == DOTSTAR
        || token == ARROW_STAR;
    const bool isConditional = token == QUESTION || token == COLON;
    // Joins expression operators, leaving labels and prefix increments alone.
    if ( ! isTight
        && ! isAssignmentOperator(token)
        && ( ! isBinaryOperator(token)
            || (token == COLON
                && ! isTernaryColon(document, index)
            )
        )
    ) {
        return false;
    }
    const int line = document->symbolLine(index);
    const int before = index - 1;
    // Requires adjacent lines with only closing brackets on the first one,
    // and leaves comments and directives alone.
    if (line < 2
        || document->firstSymbolOfLine(line) != index
        || document->lastSymbolOfLine(line) == index
        || document->symbolEndLine(before) != line - 1
        || document->isDirectiveLine(line)
        || document->isDirectiveLine(line - 1)
        || ! isClosingLine(document->lineText(line - 1))
        || document->hasCommentBetween(
            document->symbolEnd(before),
            document->lineEnd(line)
        )
    ) {
        return false;
    }
    const int open = document->match(before);
    const Token closer = document->token(before);
    // Keeps `.` and `->` chains broken after multiline member call closers.
    if ((token == DOT
            || token == ARROW
        )
        && closer == RPAREN
        && open > 1
        && document->token(open - 1) == IDENTIFIER
        && (document->token(open - 2) == DOT
            || document->token(open - 2) == ARROW
        )
    ) {
        return false;
    }
    // Joins initializer braces, leaving block braces on their own lines.
    if (closer == RBRACE
        && (open < 0
            || document->braceScope(open) != FormatDocument::InitScope
        )
    ) {
        return false;
    }
    // Keeps a control statement's body separate from its closing parenthesis.
    if (closer == RPAREN && open > 0) {
        const Token keyword = document->token(open - 1);
        // Rejects joining right after `if`, `while`, `for`, `switch`, `catch`.
        if (isControlKeyword(keyword)
            || keyword == CATCH
        ) {
            return false;
        }
    }

    // Moves the operator line's text up behind the closing brackets.
    const QByteArray space = isTight ? QByteArray() : QByteArray(" ");
    const QByteArray text = document->lineText(line).trimmed();
    const int previousStart = document->lineStart(line - 1);
    const int previousEnd = document->symbolEnd(before);
    const QByteArray joined = document->text().mid(
        previousStart,
        previousEnd - previousStart
    )
        + space
        + text;
    // Keeps the break when the joined line would exceed `wrapMax`.
    if (textWidth(joined) > wrapMaxAt(
        document,
        document->lineStart(line)
    )) {
        return false;
    }
    // Keeps binary operators on their leading lines under `start`.
    if ( ! isTight
        && ! isConditional
        && ! operatorsInMiddleAt(
            document,
            document->symbols().at(index).from
        )
    ) {
        return false;
    }
    const int lineEnd = document->lineEnd(line);
    const bool hasNewline = lineEnd < document->text().size();
    // Emits the closing-line join span when caller collects edits.
    if (edits) {
        edits->append(
            AstTransformState::SpanRewrite(
                previousEnd,
                lineEnd + (hasNewline ? 1 : 0),
                space + text + (hasNewline ? QByteArray("\n") : QByteArray())
            )
        );
    }
    return true;
}

/*!
    Finds the items per line that `[Structure] wrapMistakes` lays the list
    out with, from the token @a open of @a document to its closing token
    @a close, whose items are @a arguments: -1 when the layout keeps the
    lines the user broke the list over, 0 when they follow `joinArgs`, and
    the count otherwise.

    The user's lines stay when the settings @a fileConfig take
    `[Structure] target` as `long`, and the lines look meant:

    * each item sits whole on one line; none of them passes the wrap column
    * (see wrapColumn()); no item of a later line starts past the end of
    * the line above, which
      leaves room the user did not use;
    * each line holds the average count of items per line, rounded, or the
      last line fewer, as no more items may follow;
      unless `[Structure] wrapMistakes`, asked at the list through
      @a conditions, picks `never`.

    For a line that strays from that average, the result is the count of
    items per line `wrapMistakes` lays the list out with: the average for
    `average`, else the number it gives.
*/
int keepsUserLines(
        const FormatDocument *document,
        int open,
        int close,
        const QList<QPair<int, int > > & arguments,
        FormatScopeConditions *conditions,
        const FormatFileConfig & fileConfig)
{
    const int firstLine = document->symbolLine(open);
    const int lastLine = document->symbolLine(close);
    // Reflows lists automatically whenever active target policy is `any`.
    if (codeTargetAnyAt(document, document->symbols().at(open).from)) {
        return 0;
    }

    // Takes a line past the wrap column as lines that do not fit.
    for (int l = firstLine; l <= lastLine; ++l) {
        // Rejects user breaks if any line already passes `wrapColumn`.
        if (textWidth(document->lineText(l))
                > wrapColumn(document, document->lineStart(l))
        ) {
            return 0;
        }
    }

    // Counts the items of each line, and finds one past the line above.
    QList<int > counts;
    int line = -1;
    // Checks each argument item span and tallies items per line.
    const int argumentsCount = arguments.size();
    for (int i = 0; i < argumentsCount; ++i) {
        const QPair<int, int > & item = arguments.at(i);
        const int from = document->symbols().at(item.first).from;
        const int itemLine = document->lineOf(from);
        // Requires each argument item to occupy a single line of its own.
        if (itemLine != document->symbolEndLine(item.second)) {
            return 0;
        }
        const int column = textWidth(
            document->text().mid(
                document->lineStart(itemLine),
                from - document->lineStart(itemLine)
            )
        );
        // Rejects indented breaks starting past the prior line's right end.
        if (itemLine > firstLine
            && column > textWidth(
                document->lineText(itemLine - 1).trimmed()
            )
                + textWidth(document->indentOf(itemLine - 1))
        ) {
            return 0;
        }
        // Increments count on the current line or begins a new line entry.
        if (itemLine == line) {
            ++counts.last();
        } else {
            // Starts item counting for `itemLine`.
            counts << 1;
            line = itemLine;
        }
    }

    const int average = qRound(qreal(arguments.size()) / counts.size());
    // Keeps lines unchanged when every item count already matches the average.
    bool hasMistake = false;
    const int countsCount = counts.size();
    for (int i = 0; i < countsCount; ++i) {
        const bool isShortLast = i + 1 == counts.size()
            && counts.at(i) < average;
        if (counts.at(i) != average && ! isShortLast) {
            hasMistake = true;
            break;
        }
    }
    if ( ! hasMistake) {
        return -1;
    }
    // Takes a mistyped line as one `wrapMistakes` lays out anew.
    const QVariant mistakes = conditions->resolveAt(
        QString(QLL("structure.wrapMistakes")),
        fileConfig.wrapMistakes,
        open
    );
    const bool isNumber = mistakes.type() == QVariant::Double;
    // Keeps user line breaks as-is when `wrapMistakes` is set to `never`.
    if ( ! isNumber && mistakes.toString() != QLL("average")) {
        return -1;
    }
    return isNumber ? qMax(1, FormatFileConfig::countOf(mistakes)) : average;
}

/*!
    Tells whether the user broke the list from the token @a open of
    @a document to its closing token @a close, whose items are
    @a arguments, the way the C++ rules wrap a parameter list: its first
    item on the line of the opening, each later line starting right under
    that item, and the closing bracket on the line of the last item.
*/
bool isAlignedUnderFirst(
        const FormatDocument *document,
        int open,
        int close,
        const QList<QPair<int, int > > & arguments)
{
    const int line = document->symbolLine(open);
    const int first = arguments.first().first;
    // Requires first item on `open` line and closing token on last item line.
    if (document->symbolLine(first) != line
        || document->symbolLine(arguments.last().second)
            != document->symbolLine(close)
    ) {
        return false;
    }
    const int column = textWidth(
        document->text().mid(
            document->lineStart(line),
            document->symbols().at(first).from - document->lineStart(line)
        )
    );
    // Verifies each line-starting argument aligns directly beneath `first`.
    const int argumentsCount = arguments.size();
    for (int i = 1; i < argumentsCount; ++i) {
        const int itemLine = document->symbolLine(arguments.at(i).first);
        const bool startsLine = itemLine
                != document->symbolLine(arguments.at(i - 1).second);
        // Rejects lists whose continuation lines miss `column` alignment.
        if (startsLine
            && textWidth(document->indentOf(itemLine)) != column
        ) {
            return false;
        }
    }
    return true;
}

/*!
    Finds a logical operator before the call at @a open whose break keeps
    both resulting lines within wrapMax, or -1 when there is none. Sets
    @a indent to the indentation of its continuation line; leaves comments,
    directives and already split calls to their own layouts.
*/
int logicalBreakBeforeCall(
        const FormatDocument *document,
        int open,
        QByteArray *indent)
{
    indent->clear();
    const int close = document->match(open);
    const int line = document->symbolLine(open);
    // Only pre-breaks non-directive single-line calls with valid bounds.
    if (close <= open
        || document->symbolEndLine(close) != line
        || document->isDirectiveLine(line)
    ) {
        return -1;
    }
    const int lineFirst = document->firstSymbolOfLine(line);
    int op = open - 1;
    // Walks backward on `line` looking for an immediate `&&` or `||` head.
    while (op > lineFirst) {
        const Token token = document->token(op);
        // Stops upon locating the preceding logical operator on `line`.
        if (isLogicalOperator(token)) {
            break;
        }
        // Jumps backward over closed call or subscript chains before `op`.
        if (token == RPAREN || token == RBRACK) {
            const int match = document->match(op);
            // Bails if the closed group started on an earlier line.
            if (match < lineFirst) {
                return -1;
            }
            op = match - 1;
            continue;
        }
        // Rejects pre-breaking when tighter binary or statement ops sit left.
        if (token == COMMA
            || token == SEMIC
            || token == QUESTION
            || token == COLON
            || token == EQ
            || token == LBRACE
            || token == RBRACE
            || operatorPrecedence(token) > 0
        ) {
            return -1;
        }
        --op;
    }
    // Requires `op` to be a strict `&&` or `||` after `lineFirst`.
    if (op <= lineFirst || ! isLogicalOperator(document->token(op))) {
        return -1;
    }
    const int from = document->symbolEnd(op - 1);
    const int at = document->symbols().at(op).from;
    const int end = contentEnd(document, line);
    // Avoids breaking across protected comments or directives on `line`.
    if (document->hasProtectedCommentBetween(from, end)
        || document->spansDirective(from, end)
    ) {
        return -1;
    }
    const QByteArray prefix = document->codeSlice(
        document->lineStart(line),
        from
    );
    const QByteArray tail = document->codeSlice(at, end);
    const QByteArray padding = continuationPad(
        textWidth(document->indentOf(line))
    );
    const int limit = wrapMaxAt(document, at);
    // Rejects the pre-break if either split half still exceeds `limit`.
    if (textWidth(prefix) > limit
        || textWidth(padding) + textWidth(tail) > limit
    ) {
        return -1;
    }
    *indent = padding;
    return op;
}

/*!
    Builds the `{` of the one-line function body that holds the list at
    @a paren of @a document, when that body fits the wrap column (see
    wrapColumn()) on a line of its own, at the indent of its head's line;
    -1 for any other list. Such a body opens and closes on the list's line,
    right after the function's head.
*/
int inlineFunctionBody(
        const FormatDocument *document,
        int paren)
{
    // Finds the brace that holds the list.
    int brace = -1;
    // Scans backward from `paren` for the enclosing function body `{`.
    for (int k = paren - 1; k > 0 && brace < 0; --k) {
        const Token token = document->token(k);
        // Jumps backward over closed sibling brace groups or claims enclosing.
        if (token == RBRACE && document->match(k) >= 0) {
            k = document->match(k);
        } else if (token == LBRACE && document->match(k) > paren) {
            // Captures the enclosing `{` token covering `paren`.
            brace = k;
        }
    }
    const int line = document->symbolLine(paren);
    // Requires a single-line inline function body anchored on `line`.
    if (brace < 1
        || document->braceScope(brace) != FormatDocument::FunctionScope
        || document->symbolLine(brace) != line
        || document->symbolLine(brace - 1) != line
        || document->symbolLine(document->match(brace)) != line
    ) {
        return -1;
    }

    // Measures the body on a line of its own.
    const int from = document->symbols().at(brace).from;
    const QByteArray text = document->text().mid(
        from,
        document->symbolEnd(document->match(brace)) - from
    );
    const int width = textWidth(document->indentOf(line)) + textWidth(text);
    // Rejects outer body breaking when broken body itself still overflows.
    if (width > wrapColumn(document, from)) {
        return -1;
    }
    return brace;
}

/*!
    Tells whether the `(` at @a paren of @a document opens the arguments of
    a member initializer inside a constructor's initializer list.
*/
static bool isMemberInitializerParen(
        const FormatDocument *document,
        int paren)
{
    // Walks backward across initializer list items seeking `) :` ctor head.
    for (int k = paren - 2; k >= 1; --k) {
        const Token token = document->token(k);
        // Stops on hitting statement boundaries before any initializer `:`.
        if (token == SEMIC || token == LBRACE || token == RBRACE) {
            return false;
        }
        // Skips backward over balanced earlier member initializer arguments.
        if ((token == RPAREN
                || token == RBRACE
                || token == RBRACK
            )
            && document->match(k) >= 0
        ) {
            k = document->match(k);
            continue;
        }
        // Confirms initializer list context when `:` follows ctor `) `.
        if (token == COLON) {
            return document->token(k - 1) == RPAREN;
        }
        // Bails if an unexpected non-type token appears between items.
        if (token != COMMA
            && token != IDENTIFIER
            && token != SCOPE
            && token != LANGLE
            && token != RANGLE
            && token != GTGT
        ) {
            return false;
        }
    }
    return false;
}

/*!
    Tells whether @a name is spelled as a macro name, all in capitals with
    digits or underscores, as in `Q_GLOBAL_STATIC_WITH_ARGS`.
*/
static bool isMacroName(const QByteArray & name)
{
    bool letter = false;
    // Rejects a small letter, and remembers any capital one.
    const int nameCount = name.size();
    for (int i = 0; i < nameCount; ++i) {
        const char sign = name.at(i);
        if (sign >= 'a' && sign <= 'z') {
            return false;
        }
        letter |= sign >= 'A' && sign <= 'Z';
    }
    return letter;
}

static bool isInsideCallArguments(
        const FormatDocument *document,
        int token);

/*!
    Returns the index of the `(`, `[`, or `{` that encloses @a token in @a
    document, or -1 when none does.
*/
static int enclosingBracket(
        const FormatDocument *document,
        int token)
{
    int index = token - 1;
    // Steps outward across the brackets that close before `token`.
    while (index >= 0) {
        const Token step = document->token(index);
        if (isClosingBracket(step)) {
            const int open = document->match(index);
            if (open < 0 || open >= index) {
                return -1;
            }
            index = open - 1;
            continue;
        }
        if (step == LPAREN || step == LBRACK || step == LBRACE) {
            return index;
        }
        --index;
    }
    return -1;
}

/*!
    @code
    // Recognizes both plain and template-parameterized calls: fn(a, b);
    QSharedPointer<const Config::ValueMatcher >(new Config::Choice(...));
    @endcode

    Tells whether the `(` at @a paren of @a document opens a function or
    constructor call rather than a declaration or `connect`/`disconnect`.
*/
bool isFunctionCallParen(
        const FormatDocument *document,
        int paren)
{
    int nameIndex = paren - 1;
    // Walks backward across trailing `<...>` template arguments before `(`.
    if (nameIndex >= 2
        && (document->token(nameIndex) == RANGLE
            || document->token(nameIndex) == GTGT
        )
    ) {
        int depth = document->token(nameIndex) == GTGT ? 2 : 1;
        --nameIndex;
        // Balances `<`, `>`, and `>>` until reaching the template identifier.
        while (nameIndex > 0 && depth > 0) {
            const Token token = document->token(nameIndex);
            // Bails if statement or block punctuation interrupts template args.
            if (token == SEMIC
                || token == LPAREN
                || token == LBRACE
                || token == RBRACE
            ) {
                return false;
            }
            // Adjusts angle nesting depth and steps past `<` when depth clears.
            if (token == RANGLE) {
                ++depth;
            } else if (token == GTGT) {
                // Adds two nesting levels when encountering a `>>` token.
                depth += 2;
            } else if (token == LANGLE) {
                // Closes one nesting level and stops once outer depth hits 0.
                --depth;
                // Advances before `<` once all inner template brackets balance.
                if (depth == 0) {
                    --nameIndex;
                    break;
                }
            }
            --nameIndex;
        }
        // Rejects calls whose preceding `>` failed to balance any `<`.
        if (depth != 0) {
            return false;
        }
    }
    // Requires a callee identifier immediately left of `(` or template args.
    if (nameIndex < 0 || document->token(nameIndex) != IDENTIFIER) {
        return false;
    }
    const QByteArray name = document->lexem(nameIndex);
    const FormatDocument::Scope scope = document->scopeOf(paren);
    // Treats a macro invocation as a call wherever it stands, since the
    // expressions it takes lay out as any other call's arguments do.
    const bool macroCall = isMacroName(name)
        && (scope == FormatDocument::FileScope
            || scope == FormatDocument::NamespaceScope
            || scope == FormatDocument::ClassScope
        );
    // A call inside the arguments of another call lays out as a call too,
    // whatever scope that outer call stands in.
    const bool nestedInCall = isInsideCallArguments(document, paren);
    // Restricts call detection to bodies, member-initializer expressions,
    // and macro invocations.
    if (scope != FormatDocument::FunctionScope
        && scope != FormatDocument::BlockScope
        && scope != FormatDocument::InitScope
        && ! isMemberInitializerParen(document, paren)
        && ! macroCall
        && ! nestedInCall
    ) {
        return false;
    }
    return name != "connect" && name != "disconnect";
}

/*!
    Tells whether @a token of @a document stands inside the arguments of an
    enclosing call, whose contents lay out as a call's arguments do.
*/
static bool isInsideCallArguments(
        const FormatDocument *document,
        int token)
{
    int index = token;
    // Walks outward across the groups that hold `token`.
    for (;;) {
        const int outer = enclosingBracket(document, index);
        if (outer < 0 || document->token(outer) != LPAREN) {
            return false;
        }
        if (isFunctionCallParen(document, outer)) {
            return true;
        }
        index = outer;
    }
}

/*!
    Tells whether the parenthesized call at @a open of @a document sits
    inside an `&&` or `||` chain, hence an orphaned `)` pulls back inline.
*/
bool isCallInConditionChain(
        const FormatDocument *document,
        int open)
{
    const int close = document->match(open);
    // Needs a valid non-empty bracket pair with room on the left for callee.
    if (open < 1 || close <= open) {
        return false;
    }
    bool leftHasLogical = false;
    bool enclosedInParen = false;
    int left = open - 1;
    // Scans backward across sibling operands for preceding `&&` or `||`.
    while (left >= 0) {
        const Token tok = document->token(left);
        // Tracks logical operators, jumps nested groups, or stops at bounds.
        if (isLogicalOperator(tok)) {
            leftHasLogical = true;
        } else if (isClosingBracket(tok)) {
            // Skips backward over balanced inner brackets to their opener.
            const int m = document->match(left);
            // Stops safely if bracket matching fails or regresses.
            if (m < 0 || m >= left) {
                break;
            }
            left = m - 1;
            continue;
        } else if (tok == LPAREN) {
            // Records enclosing `(` and stops scanning left past its opener.
            enclosedInParen = true;
            break;
        } else if (tok == LBRACK
            || tok == LBRACE
            || tok == SEMIC
            || tok == COMMA
            || tok == QUESTION
            || tok == COLON
        ) {
            // Stops when hitting enclosing statement or expression boundaries.
            break;
        }
        --left;
    }
    bool rightHasLogical = false;
    int right = close + 1;
    // Scans forward after `close` looking for a following `&&` or `||`.
    const int symbolsCount = document->symbols().size();
    while (right < symbolsCount) {
        const Token tok = document->token(right);
        // Accepts immediately when a sibling `&&` or `||` follows the call.
        if (isLogicalOperator(tok)) {
            rightHasLogical = true;
            break;
        }
        // Jumps forward over balanced nested brackets in the right tail.
        if (tok == LPAREN || tok == LBRACK || tok == LBRACE) {
            const int m = document->match(right);
            // Aborts forward scan if inner bracket pair has no match.
            if (m <= right) {
                break;
            }
            right = m + 1;
            continue;
        }
        // Stops scanning when hitting a delimiter ending the current chain.
        if (isClosingBracket(tok)
            || tok == SEMIC
            || tok == COMMA
            || tok == QUESTION
            || tok == COLON
        ) {
            break;
        }
        ++right;
    }
    return rightHasLogical || (leftHasLogical && enclosedInParen);
}

/*!
    Builds the index of the `if`, `while`, `for`, or `switch` whose head holds
    the `(` at @a paren of @a document, or -1 when it sits in no such head.
*/
int controlKeywordFor(
        const FormatDocument *document,
        int paren)
{
    // Scans backward from `paren` through enclosing groups to the head `(`.
    for (int k = paren - 1; k > 0; --k) {
        const Token token = document->token(k);
        const int match = document->match(k);
        // Jumps backward over complete closed sibling call or index groups.
        if ((token == RPAREN || token == RBRACK) && match >= 0) {
            k = match;
            continue;
        }
        // Stops if a statement semicolon or block brace precedes `paren`.
        if (token == SEMIC || token == LBRACE || token == RBRACE) {
            return -1;
        }
        // Returns the preceding control keyword when reaching enclosing `(`.
        if (token == LPAREN) {
            const Token keyword = document->token(k - 1);
            // Recognizes `if`, `while`, `for`, and `switch` control heads.
            if (isControlKeyword(keyword)) {
                return k - 1;
            }
        }
    }
    return -1;
}

/*!
    Finds a statement starting on @a line of @a document and sets @a last to
    its `;`, returning its first token index. Returns -1 unless the statement
    ends with its only top-level `;` on the same line or the closing line of
    a nested expression, holds no comment, and is no control statement.
*/
int findWholeStatement(
        const FormatDocument *document,
        int line,
        int *last)
{
    const int first = document->firstSymbolOfLine(line);
    *last = document->lastSymbolOfLine(line);
    // Rejects blank or comment-only lines without a starting token.
    if (first < 0) {
        return -1;
    }

    // Takes only a statement that starts the line and ends on it.
    if (first > 0) {
        const Token before = document->token(first - 1);
        // Requires a completed statement delimiter ahead of `first`.
        if (before != SEMIC
            && before != LBRACE
            && before != RBRACE
            && before != COLON
            && ! document->isDirectiveLine(document->symbolLine(first - 1))
        ) {
            return -1;
        }
    }
    const Token lead = document->token(first);
    // Excludes control statements, labels, and class access specifiers.
    if (lead == IF
        || lead == ELSE
        || lead == WHILE
        || lead == FOR
        || lead == DO
        || lead == SWITCH
        || lead == CASE
        || document->isAccessLabel(*last)
    ) {
        return -1;
    }
    const int end = statementEnd(document, first);
    // Extends `*last` to the statement `;` when it finishes its line.
    if (end >= first
        && document->token(end) == SEMIC
        && end == document->lastSymbolOfLine(document->symbolLine(end))
    ) {
        *last = end;
    }
    bool hasBinaryOperator = false;
    // Skip nested expressions while checking the statement boundary.
    for (int i = first; i <= *last; ++i) {
        const Token token = document->token(i);
        // Rejects lines interrupted by an access-specifier colon.
        if (document->isAccessLabel(i)) {
            return -1;
        }
        // Rejects function declaration heads mixed into statement detection.
        if (token == LPAREN && isDeclarationParen(document, i)) {
            return -1;
        }
        // Jumps past nested brackets and expands `*last` for init lists.
        if ((token == LPAREN
                || token == LBRACK
                || token == LBRACE
            )
            && document->match(i) > i
        ) {
            i = document->match(i);
            // Extends `*last` when a nested expression closes on a later line.
            if (i > *last) {
                // Rejects non-initializer brace blocks embedded inside line.
                if (token == LBRACE
                    && document->braceScope(document->match(i))
                        != FormatDocument::InitScope
                ) {
                    return -1;
                }
                *last = qMax(
                    *last,
                    document->lastSymbolOfLine(document->symbolEndLine(i))
                );
            }
            continue;
        }
        hasBinaryOperator |= operatorPrecedence(token) > 0
            && i > first
            && isOperandEnd(document->token(i - 1));
        // Rejects mid-statement semicolons and unexpected closing braces.
        if ((token == SEMIC && i < *last) || token == RBRACE) {
            return -1;
        }
    }
    const int from = document->lineStart(line);
    const int to = document->lineEnd(document->symbolEndLine(*last));
    return (hasBinaryOperator || document->symbolLine(*last) == line)
        && document->token(*last) == SEMIC
        && ! document->hasCommentBetween(from, to)
        && ! document->spansDirective(from, to)
        ? first : -1;
}

/*!
    Moves the braced body of the control statement whose keyword is at
    @a keyword of @a document, and whose `{` is at @a brace, off its line,
    when it sits on that line whole (`if (x) { a(); }`): the statements go
    one step (4 spaces) past the keyword's line, and the `}` to the line
    after them, at the keyword's indent. An empty body stays on its line,
    and so does one that a directive splits, or that has a brace or a
    comment of its own.
*/
bool expandInlineBody(
        const FormatDocument *document,
        int keyword,
        int brace,
        QVector<AstTransformState::SpanRewrite > *edits)
{
    const int close = document->match(brace);
    const int line = document->symbolLine(brace);
    // Requires a non-empty inline body without protected middle comments.
    if (close <= brace + 1
        || document->symbolLine(close) != line
        || document->symbolLine(keyword) != line
        || document->hasProtectedCommentBetween(
            document->symbolEnd(brace),
            document->symbols().at(close).from
        )
    ) {
        return false;
    }
    // Rejects inline bodies that open nested brace scopes inside `{...}`.
    for (int k = brace + 1; k < close; ++k) {
        // Bails out once any nested `{` appears inside the inline body.
        if (document->token(k) == LBRACE) {
            return false;
        }
    }
    const QByteArray indent = document->indentOf(line);
    const int from = document->symbolEnd(brace);
    const int afterOpenBrace = document->symbols().at(brace + 1).from;
    const int last = document->symbolEnd(close - 1);
    const int beforeCloseBrace = document->symbols().at(close).from;
    // Appends opening and closing brace line breaks when caller wants edits.
    if (edits) {
        edits->append(
            AstTransformState::SpanRewrite(
                from,
                afterOpenBrace,
                restoreCommentsInReplacement(
                    document,
                    from,
                    afterOpenBrace - from,
                    "\n" + continuationPad(indent.size())
                )
            )
        );
        edits->append(
            AstTransformState::SpanRewrite(
                last,
                beforeCloseBrace,
                restoreCommentsInReplacement(
                    document,
                    last,
                    beforeCloseBrace - last,
                    "\n" + indent
                )
            )
        );
    }
    return true;
}

/*!
    Builds the index of the first token of the body that the control keyword
    at @a keyword of @a document governs, or -1 when that token is no control
    keyword (or the keyword governs no body of its own, as `else if` and the
    `while` of a `do` loop do not).
*/
int controlBodyStart(
        const FormatDocument *document,
        int keyword)
{
    const Token token = document->token(keyword);
    // Skips `else if` (handled by its `if`) and returns plain `else` body.
    if (token == ELSE) {
        return document->token(keyword + 1) == IF ? -1 : keyword + 1;
    }
    // Returns the statement token immediately following a `do` keyword.
    if (token == DO) {
        return keyword + 1;
    }
    bool isLoopMacro = false;
    // Recognizes Qt `foreach` and `Q_FOREACH` iteration macros as loops.
    if (token == IDENTIFIER) {
        const QByteArray name = document->lexem(keyword);
        isLoopMacro = name == "foreach" || name == "Q_FOREACH";
    }
    // Rejects tokens other than `if`, `for`, `while`, or foreach macros.
    if (token != IF && token != FOR && token != WHILE && ! isLoopMacro) {
        return -1;
    }
    // Requires a balanced `( ... )` control condition header after keyword.
    if (document->token(keyword + 1) != LPAREN
        || document->match(keyword + 1) < 0
    ) {
        return -1;
    }

    // Leaves out the `while` that ends a `do` loop.
    if (token == WHILE && document->token(keyword - 1) == RBRACE) {
        const int opener = document->match(keyword - 1);
        // Rejects `while` directly terminating a `do { ... }` loop body.
        if (opener > 0 && document->token(opener - 1) == DO) {
            return -1;
        }
    }
    const int body = document->match(keyword + 1) + 1;
    return body < document->symbols().size() ? body : -1;
}

/*!
    Records the brace insertion spans around the one-statement body starting
    at the token @a body of @a document, whose control statement starts at
    @a keyword and whose head ends at the token @a head.
*/
void braceStatementBody(
        FormatDocument *document,
        int keyword,
        int head,
        int body,
        QVector<AstTransformState::SpanRewrite > *edits)
{
    const int end = statementEnd(document, body);
    // Aborts when the single-statement body has no valid closing delimiter.
    if (end < 0) {
        return;
    }
    const int headLine = document->symbolEndLine(head);
    const int endLine = document->symbolEndLine(end);
    // Refuses auto-bracing if a preprocessor directive spans the statement.
    for (int line = headLine; line <= endLine; ++line) {
        // Reports a manual-fix diagnostic when a directive splits the body.
        if (document->isDirectiveLine(line)) {
            document->report(
                document->symbols().at(keyword).from,
                "control-braces",
                QString(QLL("brace the body by hand: a directive splits it"))
            );
            return;
        }
    }

    // Keeps a one-line statement on its line: `if (x) { return; }`.
    const Token after = document->token(end + 1);
    const bool followedOnLine = end + 1 < document->symbols().size()
        && document->symbolLine(end + 1) == endLine;
    // Handles single-line bodies starting on the same line as `head`.
    if (document->symbolLine(body) == headLine) {
        // Leaves same-line trailing code untouched in headers or comment gaps.
        if (followedOnLine
            && after != ELSE
            && after != WHILE
            && (document->isHeader()
                || document->hasProtectedCommentBetween(
                    document->symbolEnd(end),
                    document->symbols().at(end + 1).from
                )
            )
        ) {
            return;
        }
        // Keeps inline `{ stmt; }` single-line bracing in header files.
        if (document->isHeader()) {
            // Appends inline opening and closing braces when `edits` is set.
            if (edits) {
                edits->append(AstTransformState::SpanRewrite(
                    document->symbolEnd(head),
                    document->symbolEnd(head),
                    " {"
                ));
                edits->append(AstTransformState::SpanRewrite(
                    document->symbolEnd(end),
                    document->symbolEnd(end),
                    " }"
                ));
            }
            return;
        }

        // Moves the body to a line of its own, and closes it on the next.
        const QByteArray indent = document->indentOf(
            document->symbolLine(keyword)
        );
        const int from = document->symbolEnd(head);
        const int bodyStart = document->symbols().at(body).from;
        const int endFrom = document->symbolEnd(end);
        const bool movesNext = followedOnLine
            && after != ELSE
            && after != WHILE;
        const int endLength = movesNext
            ? document->symbols().at(end + 1).from - endFrom : 0;
        const QByteArray endText = "\n"
            + indent
            + "}"
            + (movesNext ? "\n" + indent : QByteArray());
        // Queues multi-line brace wrapping edits when `edits` is non-null.
        if (edits) {
            edits->append(
                AstTransformState::SpanRewrite(
                    from,
                    bodyStart,
                    restoreCommentsInReplacement(
                        document,
                        from,
                        bodyStart - from,
                        " {\n" + continuationPad(indent.size())
                    )
                )
            );
            edits->append(
                AstTransformState::SpanRewrite(
                    endFrom,
                    endFrom + endLength,
                    restoreCommentsInReplacement(
                        document,
                        endFrom,
                        endLength,
                        endText
                    )
                )
            );
        }
        return;
    }

    // Closes a body on lines of its own with a brace at the keyword's indent;
    // an `else` or the `while` of a `do` joins that brace's line.
    if (followedOnLine) {
        return;
    }
    const QByteArray indent = document->indentOf(document->symbolLine(keyword));
    const bool joins = (after == ELSE
            || (after == WHILE
                && document->token(keyword) == DO
            )
        )
        && ! document->hasProtectedCommentBetween(
            document->symbolEnd(end),
            document->symbols().at(end + 1).from
        )
        && ! document->spansDirective(
            document->symbolEnd(end),
            document->symbols().at(end + 1).from
        );
    // Wraps `{ ... } else` or `{ ... } while` inline across the boundary.
    if (joins) {
        const int closeFrom = document->symbolEnd(end);
        const int closeLength = document->symbols().at(end + 1).from
            - closeFrom;
        // Emits `{` and `} ` brace spans when `edits` is provided.
        if (edits) {
            edits->append(AstTransformState::SpanRewrite(
                document->symbolEnd(head),
                document->symbolEnd(head),
                " {"
            ));
            edits->append(
                AstTransformState::SpanRewrite(
                    closeFrom,
                    closeFrom + closeLength,
                    restoreCommentsInReplacement(
                        document,
                        closeFrom,
                        closeLength,
                        "\n" + indent + "} "
                    )
                )
            );
        }
        return;
    }
    // Wraps standalone multi-line body in opening `{` and closing `\n}`.
    if (edits) {
        edits->append(AstTransformState::SpanRewrite(
            document->symbolEnd(head),
            document->symbolEnd(head),
            " {"
        ));
        edits->append(
            AstTransformState::SpanRewrite(
                contentEnd(document, endLine),
                contentEnd(document, endLine),
                "\n" + indent + "}"
            )
        );
    }
}

/*!
    Tells whether the `}` at @a close of @a document stands on a line that
    holds only a chain of closing brackets, such as `} }`, `) }`, or
    `); }`: another closing bracket before it, and nothing else on its line
    but closing brackets and `;`.
*/
bool closesBracketChain(
        const FormatDocument *document,
        int close)
{
    const int line = document->symbolLine(close);
    const int first = document->firstSymbolOfLine(line);
    const int last = document->lastSymbolOfLine(line);
    // Requires at least one symbol preceding `close` on the same line.
    if (first < 0 || first >= close) {
        return false;
    }
    // Rejects the line if any token besides closing brackets or `;` exists.
    for (int k = first; k <= last; ++k) {
        const Token token = document->token(k);
        // Stops if a non-closer token precedes or follows on `line`.
        if (token != RBRACE
            && token != RPAREN
            && token != RBRACK
            && token != SEMIC
        ) {
            return false;
        }
    }
    const Token start = document->token(first);
    return start == RBRACE || start == RPAREN || start == RBRACK;
}

/*!
    Returns true when `group` aligns continuation items beneath its first item.
*/
static bool groupKeepsIndent(
        const FormatDocument *document,
        int group)
{
    const Token token = document->token(group);
    // Preserves align-under-first for braced initializer and enum lists.
    if (token == LBRACE) {
        const FormatDocument::Scope scope = document->braceScope(group);
        return scope == FormatDocument::InitScope
            || scope == FormatDocument::EnumScope;
    }
    // Preserves align-under-first inside `[...]` subscript expressions.
    if (token == LBRACK) {
        return true;
    }
    const Token opener = document->token(group - 1);
    return opener == IDENTIFIER
        || opener == RANGLE
        || opener == GTGT
        || opener == RBRACK
        || opener == RPAREN
        || opener == STATIC_CAST
        || opener == SIZEOF;
}

/*!
    Builds the line that starts the statement holding the token at @a from
    of @a document: the first line after the `;`, `{` or `}` before it that
    is no preprocessor line. Directive lines and matched brackets on the way
    are passed over, since a directive ends no statement.
*/
static int statementLine(
        const FormatDocument *document,
        int from)
{
    int k = from;
    // Walks backward skipping directives and balanced groups to delimiter.
    for (; k >= 0; --k) {
        // Skips preprocessor directive tokens when scanning backward.
        if (document->isDirectiveLine(document->symbolLine(k))) {
            continue;
        }
        const Token token = document->token(k);
        // Jumps backward over closed parenthesized or subscripted groups.
        if ((token == RPAREN
                || token == RBRACK
            )
            && document->match(k) >= 0
        ) {
            k = document->match(k);
            continue;
        }
        // Stops at the preceding statement or block boundary delimiter.
        if (token == SEMIC || token == LBRACE || token == RBRACE) {
            break;
        }
    }
    int start = k + 1;
    // Advances past leading preprocessor lines following the boundary token.
    const int symbolsCount = document->symbols().size();
    while (start + 1 < symbolsCount
        && document->isDirectiveLine(document->symbolLine(start))
    ) {
        ++start;
    }
    return document->symbolLine(start);
}

/*!
    Finds the group that the token at @a index of @a document belongs to:
    the innermost `(` or `[` still open before it, or a braced initializer,
    else the start of its statement. Past a preprocessor line, only a
    matching open bracket that spans it makes a group;
    otherwise the statement's start is found past the directive lines
    (see statementLine()). Returns that bracket's index, or -1 for the
    statement, and gives the line that opened the group to @a base; sets
    @a keepsIndent for a group whose lines align under its first item.
*/
int continuationGroup(
        const FormatDocument *document,
        int index,
        int *base,
        bool *keepsIndent)
{
    *base = -1;
    *keepsIndent = false;
    int k = index - 1;
    // Walks backward to locate the innermost open bracket or statement head.
    for (; k >= 0; --k) {
        const Token token = document->token(k);
        // Switches to spanning-group search once crossing a directive line.
        if (document->isDirectiveLine(document->symbolLine(k))) {
            // Scans earlier non-directive openers that still wrap past `index`.
            for (int group = k - 1; group >= 1; --group) {
                // Ignores bracket tokens on preprocessor directive lines.
                if (document->isDirectiveLine(document->symbolLine(group))) {
                    continue;
                }
                const Token groupToken = document->token(group);
                // Uses the innermost enclosing `(`, `[`, or init `{` as group.
                if ((groupToken == LPAREN
                        || groupToken == LBRACK
                        || groupToken == LBRACE
                    )
                    && document->match(group) >= index
                ) {
                    *keepsIndent = groupKeepsIndent(document, group);
                    // Returns matched non-block opener with its base line.
                    if (groupToken != LBRACE || *keepsIndent) {
                        *base = document->symbolLine(group);
                        return group;
                    }
                }
            }
            *base = statementLine(document, k);
            return -1;
        }
        // Skips balanced closed groups encountered before our continuation.
        if ((token == RPAREN
                || token == RBRACK
            )
            && document->match(k) >= 0
        ) {
            k = document->match(k);
            continue;
        }
        // Returns the innermost enclosing open `(` or `[` bracket group.
        if (token == LPAREN || token == LBRACK) {
            *keepsIndent = groupKeepsIndent(document, k);
            *base = document->symbolLine(k);
            return k;
        }
        // Updates `keepsIndent` when passing a non-function or block brace.
        if (token == LBRACE
            && document->braceScope(k) != FormatDocument::FunctionScope
            && document->braceScope(k) != FormatDocument::BlockScope
        ) {
            *keepsIndent = groupKeepsIndent(document, k);
        }
        // Stops at statement boundaries and returns statement base line.
        if (token == SEMIC || token == LBRACE || token == RBRACE) {
            *base = document->symbolLine(k + 1);
            return -1;
        }
    }
    *base = document->symbolLine(0);
    return -1;
}

/*!
    Tells whether @a index inside @a group of @a document sits in the middle
    condition clause of a `for (init; cond; step)` header.
*/
bool isForCondition(
        const FormatDocument *document,
        int group,
        int index)
{
    // Only considers `for (` control header parameter groups.
    if (document->token(group - 1) != FOR) {
        return false;
    }
    int semicolons = 0;
    // Counts top-level semicolons preceding `index` inside the `for` header.
    for (int k = group + 1; k < index; ++k) {
        // Skips preprocessor directive tokens inside split `for` headers.
        if (document->isDirectiveLine(document->symbolLine(k))) {
            continue;
        }
        const Token token = document->token(k);
        // Skips nested brackets; otherwise counts clause semicolons.
        if ((token == LPAREN
                || token == LBRACK
                || token == LBRACE
            )
            && document->match(k) > k
        ) {
            k = document->match(k);
        } else if (token == SEMIC) {
            // Advances clause counter past init or condition semicolons.
            ++semicolons;
        }
    }
    return semicolons == 1;
}

/*!
    @code
    // Nested parentheses inside a control condition step 4 spaces per opener //
    (skipping compacted double openers when compact = always): if ( ! ((a
                && b)
            || c)) {
    @endcode

    Computes extra 4-space indentation steps for @a index inside nested
    condition groups anchored at @a group on line @a base of @a document.
*/
int conditionSteps(
        const FormatDocument *document,
        int group,
        int base,
        int index)
{
    int steps = 0;
    int bracket = group;
    QSet<int > reusedParents;
    // Climbs outward through `(` groups to find an enclosing control head.
    while (bracket >= 1 && document->token(bracket) == LPAREN) {
        // Adds one indentation step for each opener starting on `base`.
        if (document->symbolLine(bracket) == base) {
            ++steps;
        }
        const Token opener = document->token(bracket - 1);
        // Computes step depth once climbing reaches `if`, `while`, or `for`.
        if (opener == IF
            || opener == WHILE
            || (opener == FOR
                && isForCondition(document, bracket, index)
            )
        ) {
            // Discounts redundant stacked parens under `compact = always`.
            if (compactAlwaysAt(
                document,
                document->symbols().at(bracket).from
            )) {
                int o = bracket;
                int c = document->match(o);
                // Walks inward across redundant unary `!` and wrapper parens.
                while (o < group && c > o + 1) {
                    int cur = o + 1;
                    // Skips leading unary `!` tokens between nested `(`.
                    while (cur < c - 1 && document->token(cur) == NOT) {
                        ++cur;
                    }
                    // Unwraps single inner `( ... )` that hugs the outer `)`.
                    if (cur <= group
                        && document->token(cur) == LPAREN
                        && document->match(cur) == c - 1
                    ) {
                        // Restores a child-reused step when
                        // `cur` unwraps as root.
                        if (reusedParents.contains(cur)) {
                            ++steps;
                        }
                        // Removes the extra step contributed by
                        // the compacted `(`.
                        if (document->symbolLine(cur) == base) {
                            --steps;
                        }
                        o = cur;
                        c = c - 1;
                    } else {
                        // Stops unwrapping once non-redundant operands appear.
                        break;
                    }
                }
            }
            return bracket == group ? 0 : qMax(1, steps);
        }
        int outerBase = -1;
        bool keepsIndent = false;
        const int parent = continuationGroup(
            document,
            bracket,
            &outerBase,
            &keepsIndent
        );
        // Stops step counting if an aligned-under outer group encloses `group`.
        if (keepsIndent) {
            return 0;
        }
        // Reuses a same-line enclosing `(` group's step when
        // nothing follows it.
        if (parent >= 1
            && document->token(parent) == LPAREN
            && document->symbolLine(bracket) == base
            && document->symbolLine(parent) == base
            && document->match(bracket) + 1 == document->match(parent)
            && ! (document->token(parent - 1) == IF
                || document->token(parent - 1) == WHILE
                || (document->token(parent - 1) == FOR
                    && isForCondition(document, parent, index)
                )
            )
            && reusePaddingAt(
                document,
                document->symbols().at(bracket).from
            )
        ) {
            --steps;
            reusedParents.insert(parent);
        }
        bracket = parent;
    }
    return 0;
}

/*!
    Builds how tightly the operator @a token that leads a line binds: as
    operatorPrecedence() ranks it, with a `?` loosest of all.
*/
int leadRank(Token token)
{
    return token == QUESTION ? 0 : operatorPrecedence(token);
}

/*!
    Builds the tokens @p first up to @p last of @a document on one line,
    turning gaps at newlines into spaces outside tight brackets and members.
*/
QByteArray oneLineTokens(
        const FormatDocument *document,
        int first,
        int last)
{
    QByteArray text;
    // Concatenates tokens and normalized intra-token whitespace gaps.
    for (int i = first; i <= last; ++i) {
        const int from = document->symbols().at(i).from;
        // Normalizes the whitespace gap between consecutive tokens.
        if (i > first) {
            const int gapFrom = document->symbolEnd(i - 1);
            QByteArray gap = document->codeSlice(gapFrom, from);
            const Token before = document->token(i - 1);
            const Token after = document->token(i);
            // Strips spaces and newlines around `.` and `->` member access.
            if ((isMemberAccess(before)
                    || isMemberAccess(after)
                )
                && gap.trimmed().isEmpty()
            ) {
                gap.clear();
            } else if (gap.contains('\n')) {
                // Collapses line breaks to nothing inside
                // delimiters or a comma.
                const bool isTight = before == LPAREN
                    || before == LBRACK
                    || after == RPAREN
                    || after == RBRACK
                    || after == COMMA;
                gap = isTight ? QByteArray() : QByteArray(" ");
            }
            text += gap;
        }
        text += document->text().mid(from, document->symbolEnd(i) - from);
    }
    return text;
}

/*!
    Tells whether the bracket at @p open of @a document opens a call's
    arguments or a brace initializer list.
*/
bool isListOpenToken(
        const FormatDocument *document,
        int open)
{
    const Token before = document->token(open - 1);
    // Recognizes function, template-call, and callable-index parentheses.
    if (document->token(open) == LPAREN) {
        return before == IDENTIFIER
            || before == RANGLE
            || before == GTGT
            || before == RBRACK;
    }
    return document->token(open) == LBRACE
        && document->braceScope(open) == FormatDocument::InitScope;
}
