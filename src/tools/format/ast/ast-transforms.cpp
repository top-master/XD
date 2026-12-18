// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./ast-transforms.h"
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

namespace {

/*!
    Returns true when `offset` falls inside any disabled transform span.
*/
bool isInDisabledRange(
        const QVector<QPair<int, int > > & ranges,
        int offset)
{
    // Checks each disabled half-open `[first, second)` byte interval.
    const int rangesCount = ranges.size();
    for (int i = 0; i < rangesCount; ++i) {
        // Matches when `offset` lies within the current range bounds.
        if (offset >= ranges.at(i).first && offset < ranges.at(i).second) {
            return true;
        }
    }
    return false;
}

/*!
    Binary-searches `lineStarts` for the 1-based line holding byte `offset`.
*/
int lineOfOffset(
        const QVector<int > & lineStarts,
        int offset)
{
    int low = 0;
    int high = lineStarts.size();
    // Narrows `[low, high)` to the first line start strictly past `offset`.
    while (low < high) {
        const int mid = low + (high - low) / 2;
        // Advances `low` when `mid` starts at or before `offset`.
        if (lineStarts.at(mid) <= offset) {
            low = mid + 1;
        } else {
            // Pulls upper bound down when `mid` already starts past `offset`.
            high = mid;
        }
    }
    return qMax(1, low);
}

/*!
    Returns true when `[startOffset, endOffset)` overlaps selected line ranges.
*/
bool isSpanSelected(
        const QVector<QPair<int, int > > & lineRanges,
        const QVector<int > & lineStarts,
        int startOffset,
        int endOffset)
{
    // Accepts the entire file when no explicit `--lines` selection exists.
    if (lineRanges.isEmpty()) {
        return true;
    }
    const int firstLine = lineOfOffset(lineStarts, startOffset);
    const int lastLine = lineOfOffset(
        lineStarts,
        qMax(startOffset, endOffset - 1)
    );
    // Tests `[firstLine, lastLine]` against every active selection interval.
    const int lineRangesCount = lineRanges.size();
    for (int i = 0; i < lineRangesCount; ++i) {
        // Returns true as soon as any selected line range overlaps the span.
        if (lastLine >= lineRanges.at(i).first
            && firstLine <= lineRanges.at(i).second
        ) {
            return true;
        }
    }
    return false;
}

/*!
    Recursively marks AST selection flags, control-brace needs, and labels.
*/
void transformNodeBasic(
        AstNode *node,
        QVector<AstComment * > *comments,
        const QByteArray & source,
        const Symbols & symbols,
        const QVector<QPair<int, int > > & disabledRanges,
        const QVector<QPair<int, int > > & lineRanges,
        const QVector<int > & lineStarts,
        const AstTransforms::Options & options)
{
    // Stops recursion cleanly on null child nodes.
    if ( ! node) {
        return;
    }

    // Locks nodes excluded by formatter-off guards or line-range filters.
    if (isInDisabledRange(disabledRanges, node->startOffset)
        || ! isSpanSelected(
            lineRanges,
            lineStarts,
            node->startOffset,
            node->endOffset)
    ) {
        node->preserveVerbatim = true;
    }

    // Flags unbraced single-statement `if`, `for`, and `while` bodies.
    if ( ! node->preserveVerbatim
        && options.braceControls
        && (node->kind == AstNode::IfStmt
            || node->kind == AstNode::ForStmt
            || node->kind == AstNode::WhileStmt
        )
        && node->body
        && ! node->body->isBlock
    ) {
        node->needsBraces = true;
    }

    // Attaches default `// Namespace `Name`.` label text when none trails `}`.
    if ( ! node->preserveVerbatim
        && (options.formatNamespaces
            || options.labelNamespaces
        )
        && node->kind == AstNode::NamespaceDecl
        && ! node->name.isEmpty()
    ) {
        bool hasTrailingLabel = false;
        // Checks attached comments for an existing trailing namespace label.
        const int commentsCount = node->comments.size();
        for (int i = 0; i < commentsCount; ++i) {
            AstComment *c = node->comments.at(i);
            // Marks present when a trailing comment follows the closing `}`.
            if (c->placement == AstComment::Trailing
                && c->offset >= node->endOffset - 1
            ) {
                hasTrailingLabel = true;
                break;
            }
        }
        // Records default label text only when no trailing comment is attached.
        if ( ! hasTrailingLabel) {
            node->transformedText = "// Namespace `" + node->name + "`.";
        }
    }

    // Transforms nested child AST nodes recursively in declaration order.
    const int childrenCount = node->children.size();
    for (int i = 0; i < childrenCount; ++i) {
        transformNodeBasic(
            node->children.at(i),
            comments,
            source,
            symbols,
            disabledRanges,
            lineRanges,
            lineStarts,
            options
        );
    }
}

/*!
    Orders span rewrites by start offset, then end offset, for filtering.
*/
bool spanLessThan(
        const AstTransformState::SpanRewrite & a,
        const AstTransformState::SpanRewrite & b)
{
    // Orders earlier start byte offsets ahead of later ones.
    if (a.from != b.from) {
        return a.from < b.from;
    }
    return a.to < b.to;
}

/*!
    Finds the leading method or `operator` name token before `paren`.
*/
int declarationName(
        int paren,
        const FormatDocument *document)
{
    int name = paren - 1;
    bool isOperator = false;
    // Walks backward up to 16 tokens looking for `operator` or delimiter.
    for (int k = paren - 1; k >= qMax(1, paren - 16); --k) {
        const Token token = document->token(k);
        // Prefers the `operator` keyword token over trailing symbol parts.
        if (token == OPERATOR) {
            name = k;
            isOperator = true;
            break;
        }
        // Stops if a declaration boundary or prior call paren intervenes.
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
    // Rejects unnamed parenthesized groups without an identifier head.
    if ( ! isOperator && document->token(name) != IDENTIFIER) {
        return -1;
    }
    // Steps left over `~` so destructors start on the tilde token.
    if ( ! isOperator && document->token(name - 1) == TILDE) {
        return name - 1;
    }
    // Extends leftward across `Scope::` qualifiers preceding `name`.
    while (name >= 2
        && document->token(name - 1) == SCOPE
        && document->token(name - 2) == IDENTIFIER
    ) {
        name -= 2;
    }
    return name;
}

/*!
    Adjusts wrapped signature lines when trailing comments sit inside `(...)`.
*/
QList<QByteArray > commentedSignatureLines(
        const FormatDocument *document,
        int paren,
        int close,
        const QList<QByteArray > & lines,
        const QByteArray & prefix,
        const QByteArray & suffix,
        const QByteArray & indent,
        int limit)
{
    QList<QByteArray > result = lines;
    // Leaves single-line results untouched without post-processing.
    if (result.size() < 2) {
        return result;
    }

    const int name = declarationName(paren, document);
    // Splits return type onto its own line when declaration
    // head still hugs `(`.
    if (name > 0
        && document->symbolLine(name) == document->symbolLine(paren)
    ) {
        const int column = document->codeSlice(
            document->lineStart(document->symbolLine(paren)),
            document->symbols().at(name).from
        ).size();
        // Splits the leading `prefix` at `column` when the name sits mid-line.
        if (column > 0
            && column < result.first().size()
            && result.first().startsWith(prefix)
        ) {
            const QByteArray head = result.first();
            result[0] = head.left(column).trimmed();
            result.insert(1, indent + head.mid(column));
        }
    }

    // Skips closer suffix splitting unless `suffix` ends the
    // final line cleanly.
    if (suffix.contains('\n') || ! result.last().endsWith(suffix)) {
        return result;
    }
    QByteArray last = result.last();
    last.chop(suffix.size());
    QByteArray rest = suffix.mid(1);
    // Trims leading horizontal whitespace from trailing
    // signature suffix `rest`.
    while (rest.startsWith(' ') || rest.startsWith('\t')) {
        rest.remove(0, 1);
    }
    // Trims trailing horizontal whitespace from `rest`.
    while (rest.endsWith(' ') || rest.endsWith('\t')) {
        rest.chop(1);
    }
    QByteArray brace;
    // Detaches trailing `{` so function body brace aligns on its own line.
    if (rest.endsWith('{')) {
        brace = "{";
        rest.chop(1);
        // Trims spaces exposed ahead of the detached opening `{` brace.
        while (rest.endsWith(' ') || rest.endsWith('\t')) {
            rest.chop(1);
        }
    }
    bool trailsLast = false;
    // Checks whether a `//` line comment sits directly after the final param.
    const int commentsCount = document->comments().size();
    for (int index = 0; index < commentsCount && ! trailsLast; ++index) {
        const FormatComment & comment = document->comments().at(index);
        trailsLast = comment.isLine() && comment.offset >= document->symbolEnd(
            close - 1)
            && comment.offset < document->symbols().at(close).from
            && document->commentLine(index)
                == document->symbolEndLine(close - 1);
    }
    const QByteArray pad = continuationPad(indent.size());
    result.removeLast();
    QByteArray parameterLine = last;
    // Places `)` after the final param unless a `//` comment guards that line.
    if ( ! trailsLast) {
        parameterLine += ')';
        const bool joins = rest.startsWith(';') || rest.startsWith(',');
        // Attaches `const`/`;` suffix inline when fitting within `limit`.
        if ( ! rest.isEmpty()
            && brace.isEmpty()
            && textWidth(parameterLine) + (joins ? 0 : 1) + textWidth(rest)
                <= limit
        ) {
            parameterLine += joins ? rest : ' ' + rest;
            rest.clear();
        }
        result << parameterLine;
    } else {
        // Moves `)` onto a padded continuation line below the trailing comment.
        result << parameterLine;
        QByteArray closeLine = pad + ')';
        const bool joins = rest.startsWith(';') || rest.startsWith(',');
        // Joins short suffix markers onto the indented closing `)` line.
        if ( ! rest.isEmpty()
            && textWidth(closeLine) + (joins ? 0 : 1) + textWidth(rest) <= limit
        ) {
            closeLine += joins ? rest : ' ' + rest;
            rest.clear();
        }
        result << closeLine;
    }
    // Emits remaining suffix tokens (`const`, `override`, `= 0`) on a new line.
    if ( ! rest.isEmpty()) {
        result << pad + rest;
    }
    // Emits the opening `{` on its own declaration-indented line if present.
    if ( ! brace.isEmpty()) {
        result << indent + brace;
    }
    return result;
}

typedef QVector<AstTransformState::SpanRewrite > SpanList;

/*!
    Appends `group` atomically if every span is valid,
    editable, and changes text.
*/
void addAtomicGroup(
        const FormatDocument *doc,
        const SpanList & group,
        SpanList *out)
{
    // Skips empty rewrite groups immediately.
    if (group.isEmpty()) {
        return;
    }
    bool anyDiff = false;
    const QByteArray & text = doc->text();
    // Validates bounds and editability for every span inside `group`.
    const int groupCount = group.size();
    for (int i = 0; i < groupCount; ++i) {
        const AstTransformState::SpanRewrite & s = group.at(i);
        // Rejects the entire group if any span has invalid byte bounds.
        if (s.from < 0 || s.to < s.from || s.to > text.size()) {
            return;
        }
        // Rejects the group if any span overlaps protected or non-target text.
        if ( ! doc->isSpanEditable(s.from, s.to - s.from)) {
            return;
        }
        // Records whether at least one span mutates existing source bytes.
        if (text.mid(s.from, s.to - s.from) != s.bytes) {
            anyDiff = true;
        }
    }
    // Appends all spans together only when at least one span actually edits.
    if (anyDiff) {
        *out += group;
    }
}

/*!
    Appends one validated, editable span rewrite when `bytes` alters `doc`.
*/
void addSingleSpan(
        const FormatDocument *doc,
        int from,
        int to,
        const QByteArray & bytes,
        SpanList *out,
        bool restoreComments = false)
{
    // Ignores out-of-bounds or inverted byte ranges.
    if (from < 0 || to < from || to > doc->text().size()) {
        return;
    }
    // Ignores spans touching readonly ranges or outside selection filters.
    if ( ! doc->isSpanEditable(from, to - from)) {
        return;
    }
    const QByteArray finalBytes = restoreComments
        ? restoreCommentsInReplacement(doc, from, to - from, bytes) : bytes;
    // Appends the span only if replacement bytes differ from current content.
    if (doc->text().mid(from, to - from) != finalBytes) {
        out->append(AstTransformState::SpanRewrite(from, to, finalBytes));
    }
}

/*!
    Shifts line ranges and pending issues to track line-count edits in reverse.
*/
void shiftRangesAndIssues(
        const FormatDocument *doc,
        const SpanList & nonOverlapping,
        QVector<QPair<int, int > > *ranges,
        QList<FormatIssue > *issues,
        QList<FormatIssue > *requests)
{
    const QByteArray & text = doc->text();
    // Iterates backward so earlier line numbers stay invariant while shifting.
    const int nonOverlappingCount = nonOverlapping.size();
    for (int i = nonOverlappingCount - 1; i >= 0; --i) {
        const AstTransformState::SpanRewrite & span = nonOverlapping.at(i);
        const int line = doc->lineOf(span.from);
        const int oldLineStart = doc->lineStart(line);
        const int removed = text.mid(span.from, span.to - span.from)
            .count('\n');
        const int added = span.bytes.count('\n');
        const int deltaLines = added - removed;
        // Shifts subsequent line ranges and diagnostics when
        // newline counts change.
        if (deltaLines != 0) {
            const int shiftLine = (span.from == oldLineStart) ? line - 1 : line;
            // Adjusts every `--lines` interval intersecting or
            // after `shiftLine`.
            const int rangesCount = ranges->size();
            for (int r = 0; r < rangesCount; ++r) {
                QPair<int, int > *range = &((*ranges)[r]);
                // Shifts both bounds when `range` lies
                // strictly past `shiftLine`.
                if (shiftLine < range->first) {
                    range->first += deltaLines;
                    range->second += deltaLines;
                } else if (shiftLine <= range->second) {
                    // Extends or shrinks `range->second`
                    // across an internal edit.
                    range->second += deltaLines;
                }
            }
            FormatDocument::shiftIssues(issues, shiftLine, deltaLines);
            FormatDocument::shiftIssues(requests, shiftLine, deltaLines);
        }
    }
}

/*!
    Sorts candidate rewrites and keeps the earliest
    non-overlapping effective set.
*/
SpanList filterNonOverlapping(
        const FormatDocument *doc,
        const SpanList & input)
{
    SpanList sorted = input;
    qSort(sorted.begin(), sorted.end(), spanLessThan);
    SpanList accepted;
    accepted.reserve(sorted.size());
    int lastEnd = 0;
    const QByteArray & text = doc->text();
    // Greedily accepts sorted spans past `lastEnd` that actually change text.
    const int sortedCount = sorted.size();
    for (int i = 0; i < sortedCount; ++i) {
        const AstTransformState::SpanRewrite & s = sorted.at(i);
        // Drops spans overlapping a previously accepted rewrite
        // or invalid bounds.
        if (s.from < lastEnd || s.to < s.from || s.to > text.size()) {
            continue;
        }
        // Drops no-op rewrites whose bytes already match `text`.
        if (text.mid(s.from, s.to - s.from) == s.bytes) {
            continue;
        }
        accepted.append(s);
        lastEnd = s.to;
    }
    return accepted;
}

class TransformContext
{
public:

    explicit TransformContext(FormatDocument *initialDoc)
        : doc(initialDoc)
        , lineRanges(initialDoc->lineRanges())
    {
    }

    /*!
        Materializes accepted spans and optionally re-parses the next document.
    */
    bool commitPhase(
            const SpanList & rawSpans,
            bool buildNextDoc = true);

    FormatDocument *doc;
    QSharedPointer<FormatDocument > ownedDoc;
    QVector<QPair<int, int > > lineRanges;
};

bool TransformContext::commitPhase(
        const SpanList & rawSpans,
        bool buildNextDoc)
{
    // Skips re-parsing cleanly when the pass proposed no spans at all.
    if (rawSpans.isEmpty()) {
        return false;
    }
    const SpanList spans = filterNonOverlapping(doc, rawSpans);
    // Skips re-parsing when every candidate span overlapped or matched text.
    if (spans.isEmpty()) {
        return false;
    }

    QList<FormatIssue > issues = doc->issues();
    QList<FormatIssue > requests = doc->requests();
    shiftRangesAndIssues(doc, spans, &lineRanges, &issues, &requests);

    const QByteArray & oldText = doc->text();
    QByteArray nextText;
    nextText.reserve(oldText.size() + 64);
    int cursor = 0;
    // Splices accepted span bytes sequentially into the updated text buffer.
    const int spansCount = spans.size();
    for (int i = 0; i < spansCount; ++i) {
        const AstTransformState::SpanRewrite & s = spans.at(i);
        nextText.append(oldText.constData() + cursor, s.from - cursor);
        nextText.append(s.bytes);
        cursor = s.to;
    }
    nextText.append(oldText.constData() + cursor, oldText.size() - cursor);

    // Updates ranges and issues in place without constructing a new document.
    if ( ! buildNextDoc) {
        doc->setIssues(issues);
        doc->setRequests(requests);
        doc->setLineRanges(lineRanges);
        return true;
    }

    QSharedPointer<FormatDocument > nextDoc(
            new FormatDocument(nextText, doc->path()));
    nextDoc->setFormatConfig(doc->formatConfig());
    nextDoc->setAgentMode(doc->agentMode());
    nextDoc->setIncludePaths(doc->includePaths());
    nextDoc->setConfig(doc->config());
    // Re-evaluates the inline `@Format rule` blocks of a file that has
    // them; a splice neither adds a comment nor edits one.
    if (doc->hasInlineConfiguration()
        || nextText.contains("Format rule")
    ) {
        QString ignoredError;
        nextDoc->setInlineConfiguration(
            doc->formatConfig(),
            &ignoredError
        );
    }
    nextDoc->setLineRanges(lineRanges);
    nextDoc->setIssues(issues);
    nextDoc->setRequests(requests);

    ownedDoc = nextDoc;
    doc = ownedDoc.data();
    return true;
}

/// Counts same-line closing brackets plus `;`, `,`, or ` {` after `close`.
static int closingTrailingWidth(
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
static QList<int > memberChainOperators(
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
static int memberOperandStart(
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
static int memberChainEnd(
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
    Tells whether the statement from @a first to @a last of @a document
    holds a `?` at its own level, hence a ternary, which wraps each of its
    parts when the statement cannot fit on one line. When @a question is not
    null, it receives the index of that `?`.
*/
static bool hasTernary(
        const FormatDocument *document,
        int first,
        int last,
        int *question)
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
            *question = k;
            return true;
        }
    }
    return false;
}

/*!
    Joins the line breaks inside the statement that @a out collects
    rewrites for, unless a rule keeps one.
*/
void collectLineJoin(
        const FormatDocument *source,
        SpanList *out)
{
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
        int ternaryQuestion = -1;
        // Finds the statement's ternary once, not once per line break.
        const bool statementHasTernary = hasTernary(
            source,
            index,
            limit,
            &ternaryQuestion
        );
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
            // Tests line-join eligibility across sequential
            // guards using `break`.
            do {
                // Guards target state, templates, directives,
                // comments, and literals.
                if ( ! codeTargetAnyAt(
                        source,
                        source->symbols().at(cursor).from)
                    || cursor < templateEnd
                    || source->isDirectiveLine(source->symbolEndLine(cursor))
                    || source->isDirectiveLine(source->symbolLine(next))
                    || source->hasCommentBetween(
                        source->symbolEnd(cursor),
                        source->symbols().at(next).from)
                    || (token == STRING_LITERAL
                        && source->token(next) == STRING_LITERAL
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
                    && statementHasTernary
                    && next < ternaryQuestion
                    && textWidth(source->codeSlice(
                        source->lineStart(source->symbolLine(index)),
                        source->symbolEnd(limit),
                        true
                    ))
                        > wrapMaxAt(
                            source,
                            source->symbols().at(index).from)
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
                            source->symbols().at(cursor).from)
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
                        limit)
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
                        ) + textWidth(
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
                        && ! conditions.joinsChain(
                            chainFirst,
                            chainLast,
                            chainOperators)
                        && ! isClosingLine(source->codeLineText(
                            source->symbolEndLine(cursor)
                        ))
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
                                source->match(next))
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
                // joining operators or `:`.
                if ( ! insideExpression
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
                        if (conditions.argsOverIsRule(open)
                            && isCallLike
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
                                conditions.conditionArgumentCount(open, 0))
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
                                    && ! conditions.joinsChain(
                                        items.first().first,
                                        items.first().second,
                                        argOperators)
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
                                        > openMax;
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
                                            source->token(close + 1))
                                        && ! exprLayout.hasChain(
                                            items.last().first,
                                            items.last().second)
                                        && ! conditions.argsOver(
                                            open,
                                            items.size())
                                        && ! reachesWrapArgsAt(
                                            source,
                                            &conditions,
                                            open)
                                    )
                                    || ( ! isCallLike
                                        && items.size() >= 2
                                        && ! exprLayout.hasChain(
                                            open + 1,
                                            close - 1)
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

/*!
    ```
    // Before: #include "local.h"
    // After:  #include "./local.h"
    ```

    ```
    // Before: #ifdef QT_MOC_RUN
    // After:  #ifdef Q_MOC_RUN
    ```
    Prepends `./` to sibling quoted includes and normalizes `Q_MOC_RUN`.
*/
void collectRelativeIncludesAndMoc(
        const FormatDocument *source,
        bool adjustIncludes,
        bool fixMocMacro,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    const QDir directory = source->path().isEmpty()
        ? QDir() : QFileInfo(source->path()).absoluteDir();
    const QRegularExpression include(
            QString(QLL("^\\s*#\\s*include\\s*\"([^\"]+)\"")));
    // Scans directive lines and macro identifiers for include and moc cleanups.
    for (int index = 0; index < symbolEnd; ++index) {
        // Prefixes bare quoted headers residing alongside the source file.
        if (adjustIncludes && ! source->path().isEmpty()) {
            const int line = source->symbolLine(index);
            // Inspects only the opening symbol on preprocessor directive lines.
            if (source->firstSymbolOfLine(line) == index
                && source->isDirectiveLine(line)
            ) {
                const QString text = QString::fromUtf8(source->lineText(line));
                const QRegularExpressionMatch found = include.match(text);
                // Matches `#include "..."` directives for
                // relative prefix check.
                if (found.hasMatch()) {
                    const QString name = found.captured(1);
                    // Inserts `./` if `name` is unprefixed and
                    // exists in directory.
                    if ( ! name.startsWith(QLL("./"))
                        && ! name.startsWith(QLL("../"))
                        && ! QDir::isAbsolutePath(name)
                        && QFileInfo(directory.filePath(name)).isFile()
                    ) {
                        const int offset = source->lineStart(line)
                            + text.left(found.capturedStart(1)).toUtf8().size();
                        addSingleSpan(source, offset, offset, "./", out);
                    }
                }
            }
        }
        // Replaces legacy `QT_MOC_RUN` checks with Qt's standard `Q_MOC_RUN`.
        if (fixMocMacro
            && source->token(index) == IDENTIFIER
            && source->lexem(index) == "QT_MOC_RUN"
        ) {
            addSingleSpan(
                source,
                source->symbols().at(index).from,
                source->symbolEnd(index),
                "Q_MOC_RUN",
                out
            );
        }
    }
}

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
            &group)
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
                    next)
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

/*!
    ```
    // Before: QString::fromLatin1("ok")
    // After:  QLL("ok")   // When configured in `replace.types`.
    ```
    Applies or reports configured `replace.types` call substitutions.
*/
void collectReplaceTypes(
        FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    int mappingSkipUntil = 0;
    QHash<QString, QStringList > programs;
    // Scans identifier calls matching configured `replace.types` keys.
    for (int index = 0; index < symbolEnd; ++index) {
        // Requires a non-skipped identifier followed by `(`.
        if (index < mappingSkipUntil
            || source->token(index) != IDENTIFIER
            || source->token(index + 1) != LPAREN
        ) {
            continue;
        }
        const int close = source->match(index + 1);
        // Skips malformed calls and tokens on preprocessor directive lines.
        if (close <= index + 1
            || source->isDirectiveLine(source->symbolLine(index))
        ) {
            continue;
        }
        const FormatFileConfig & config = source->configAt(
            source->symbols().at(index).from
        );
        const QString last = QString::fromLatin1(source->lexem(index));
        bool mayMatch = false;
        // Pre-filters candidate calls by matching trailing identifier parts.
        const int replaceTypesCount = config.replaceTypes.size();
        for (int m = 0; m < replaceTypesCount && ! mayMatch; ++m) {
            mayMatch = FormatTypeMapping::lastPartMatches(
                config.replaceTypes.at(m).first,
                last
            );
        }
        // Skips calls that match no configured mapping entry suffix.
        if ( ! mayMatch) {
            continue;
        }

        int nameStart = index;
        // Walks left over `Scope::` prefixes to include the qualified head.
        while (nameStart >= 2
            && source->token(nameStart - 1) == SCOPE
            && source->token(nameStart - 2) == IDENTIFIER
        ) {
            nameStart -= 2;
        }
        // Includes a leading global `::` qualifier when present.
        if (nameStart >= 1 && source->token(nameStart - 1) == SCOPE) {
            --nameStart;
        }
        // Ignores declaration headers or non-call qualifier sequences.
        if ( ! FormatTypeMapping::isCall(source, nameStart)) {
            continue;
        }
        int nameEnd = index;
        const QString written = FormatTypeMapping::readName(
            source,
            nameStart,
            &nameEnd
        );
        const QStringList scopes = FormatTypeMapping::visibleScopes(
            source,
            nameStart
        );
        QString capture;
        const QStringList arguments = FormatTypeMapping::callArguments(
            source,
            index + 1,
            close
        );
        QStringList bound;
        const int mapping = FormatTypeMapping::mappingOf(
            config.replaceTypes,
            FormatTypeMapping::candidates(written, scopes),
            arguments,
            &capture,
            &bound
        );
        // Skips calls whose qualified name or arguments miss every mapping.
        if (mapping < 0) {
            continue;
        }

        const FormatReplaceTypesContext context(
            source,
            index,
            &config
        );
        QStringList *program = &(programs[config.replaceTypesTarget]);
        // Compiles the cached `replace.types.target` filter expression once.
        if (program->isEmpty()) {
            Config::CfgSectionScope sectionScope(QLL("Replace.types"));
            Config::Evaluator::MismatchScope scope(
                &context,
                Config::NameMismatchIgnore
            );
            *program = Config::Condition::compile(
                config.replaceTypesTarget,
                &context
            );
            scope.close();
            // Skips mapping if the target filter failed to compile.
            if ( ! context.lastCompiled()) {
                continue;
            }
        }
        const QVariant wanted = FormatFileConfig::resolve(
            QString(QLL("replace.types.target")),
            *program,
            &context
        );
        // Skips sites excluded by the active `replace.types.target` condition.
        if ( ! context.lastResolvePassed() || ! wanted.toBool()) {
            continue;
        }

        const int from = source->symbols().at(nameStart).from;
        QString head;
        QString call;
        QString error;
        // Builds replacement head and call arguments or reports mapping error.
        if ( ! FormatTypeMapping::replacement(
            config.replaceTypes,
            mapping,
            capture,
            arguments,
            bound,
            &context,
            &head,
            &call,
            &error
        )) {
            source->report(
                from,
                "replace-types",
                QString(QLL("%1: %2")).arg(written, error)
            );
            continue;
        }
        // Skips mappings whose resolved replacement head stays empty.
        if (head.isEmpty()) {
            continue;
        }
        const QString shortest = FormatTypeMapping::shortestName(
            head,
            scopes
        );
        const int to = source->symbolEnd(close);
        const QString actionKey = QString(QLL("replace.types.action"));
        const QVariant action = config.hasExpression(actionKey)
            ? config.resolveSetting(actionKey, &context) : QVariant();
        const QString mode = action.isValid() ? action.toString()
                                              : config.replaceTypesAction;
        // Emits direct rewrite when action is `replace`; otherwise reports.
        if (mode == QLL("replace")) {
            const SpanList before = *out;
            addSingleSpan(
                source,
                from,
                to,
                (shortest + call).toLatin1(),
                out,
                true
            );
            // Skips nested symbols inside the replaced call span once queued.
            if (out->size() > before.size()) {
                mappingSkipUntil = close + 1;
                continue;
            }
        }
        source->report(
            from,
            "replace-types",
            QString(QLL("write %1%2")).arg(shortest, call)
        );
    }
}

/*!
    ```
    // Before: QList<QPair<int, int>>
    // After:  QList<QPair<int, int > >
    ```
    Inserts MSVC-safe spaces before template closing `>` and splits `>>`.
*/
void collectTemplateCloseSpace(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    // Scans `<` tokens outside directives for template argument lists.
    for (int index = 1; index < symbolEnd; ++index) {
        // Requires a non-directive `<` candidate token.
        if (source->token(index) != LANGLE
            || source->isDirectiveLine(source->symbolLine(index))
        ) {
            continue;
        }
        const Token previous = source->token(index - 1);
        const bool isCast = previous == STATIC_CAST
            || previous == DYNAMIC_CAST
            || previous == REINTERPRET_CAST
            || previous == CONST_CAST;
        // Accepts casts and identifiers not naming `operator<`.
        if ( ! isCast
            && ! (previous == IDENTIFIER
                && (index < 2
                    || source->token(index - 2) != OPERATOR
                )
            )
        ) {
            continue;
        }
        QList<int > closers;
        int depth = 0;
        int cursor = index;
        bool valid = true;
        // Validates template-argument tokens until angle depth reaches zero.
        for (; cursor < symbolEnd; ++cursor) {
            const Token kind = source->token(cursor);
            // Tracks `<`, `>`, and `>>` nesting and skips nested `(...)`/`[...]`.
            if (kind == LANGLE) {
                ++depth;
            } else if (kind == RANGLE || kind == GTGT) {
                // Decrements nesting by 2 on `>>` or 1 on `>`.
                depth -= kind == GTGT ? 2 : 1;
                // Aborts if more closers appear than matching openers.
                if (depth < 0) {
                    valid = false;
                    break;
                }
                closers.append(cursor);
                // Stops scanning once the outer `<` closes cleanly.
                if (depth == 0) {
                    break;
                }
            } else if (kind == LPAREN || kind == LBRACK) {
                // Jumps across parenthesized or bracketed template non-types.
                const int close = source->match(cursor);
                // Marks invalid when inner brackets have no closing match.
                if (close < 0) {
                    valid = false;
                    break;
                }
                cursor = close;
            } else if (kind != IDENTIFIER
                && kind != SCOPE
                && kind != STAR
                && kind != AND
                && kind != CONST
                && kind != VOLATILE
                && kind != COMMA
                && kind != INTEGER_LITERAL
                && ! isBuiltinType(kind)
            ) {
                // Rejects `<` comparisons containing operators or statements.
                valid = false;
                break;
            }
        }
        const Token after = source->token(cursor + 1);
        valid = valid
            && depth == 0
            && (after == IDENTIFIER
                || after == SCOPE
                || after == LPAREN
                || after == RPAREN
                || after == COMMA
                || after == SEMIC
                || after == AND
                || after == STAR
                || after == ANDAND
                || after == LBRACE
                || after == RANGLE
                || after == GTGT
                || after == COLON
                || after == EQ
            );
        // Inserts space before every valid closer `>` and splits `>>`.
        if (valid && ! closers.isEmpty()) {
            SpanList group;
            // Queues atomic closer-spacing rewrites for `closers`.
            const int closersCount = closers.size();
            for (int closer = 0; closer < closersCount; ++closer) {
                const int token = closers.at(closer);
                const int offset = source->symbols().at(token).from;
                const bool spaced = offset > 0
                    && source->text().at(offset - 1) == ' ';
                // Splits `>>` into `> >` or prefixes unspaced `>` with space.
                if (source->token(token) == GTGT) {
                    group.append(
                        AstTransformState::SpanRewrite(
                            offset,
                            offset + 2,
                            spaced ? "> >" : " > >"
                        )
                    );
                } else if ( ! spaced) {
                    // Inserts a single space directly before an unspaced `>`.
                    group.append(
                        AstTransformState::SpanRewrite(offset, offset, " ")
                    );
                }
            }
            addAtomicGroup(source, group, out);
        }
    }
}

/*!
    Runs early structural lint rules before super and bracing transforms.
*/
void runEarlyDiagnostics(
        FormatDocument *source,
        const AstRuleOptions & options)
{
    const int symbolEnd = source->symbols().size();
    QList<int > lambdaBodies;
    int declarationStart = 0;
    int declarationSkipUntil = 0;
    const bool inXd = options.checkLambdas && formatIsInXdTree(source->path());

    // Walks tokens once to check member inits, lambdas, overloads, getters.
    for (int index = 0; index < symbolEnd; ++index) {
        const int start = source->symbols().at(index).from;
        // Flags in-class member `=` initializers in constructor-list codebases.
        if (options.checkMemberInitializers
            && index >= declarationSkipUntil
            && source->scopeOf(index) == FormatDocument::ClassScope
        ) {
            const Token kind = source->token(index);
            const Token previous = index > 0 ? source->token(index - 1)
                                             : NOTOKEN;
            // Tracks member boundaries, skips param lists, and flags `=`.
            if (kind == SEMIC
                || kind == LBRACE
                || kind == RBRACE
                || (kind == COLON
                    && (previous == PUBLIC
                        || previous == PRIVATE
                        || previous == PROTECTED
                        || previous == SLOTS
                        || previous == SIGNALS
                    )
                )
            ) {
                declarationStart = index + 1;
            } else if (kind == LPAREN) {
                // Skips default parameter `=` values inside method prototypes.
                declarationSkipUntil = qMax(index, source->match(index)) + 1;
            } else if (kind == EQ) {
                // Checks declaration prefix for exempt `static`/`enum`/`using`.
                bool skip = previous == RPAREN
                    || previous == CONST
                    || previous == OPERATOR;
                // Scans prefix tokens between `declarationStart` and `=`.
                for (int token = declarationStart; token < index && ! skip; ++token) {
                    const Token head = source->token(token);
                    skip = head == STATIC
                        || head == TYPEDEF
                        || head == USING
                        || head == ENUM
                        || head == FRIEND
                        || head == TEMPLATE
                        || (head == IDENTIFIER
                            && source->lexem(token) == "constexpr"
                        );
                }
                // Reports non-exempt in-class data-member `=` initializers.
                if ( ! skip) {
                    source->report(
                        start,
                        "member-init",
                        QString(QLL("initialize the member in the constructor's "
                            "initializer list instead"))
                    );
                }
                const int statement = statementEnd(source, index);
                // Advances past the initializer expression to
                // its statement end.
                if (statement >= 0) {
                    declarationSkipUntil = statement;
                }
            }
        }
        // Flags nested lambdas and any XD-tree lambda expressions.
        if (options.checkLambdas) {
            // Pops active enclosing lambda body spans already exited.
            while ( ! lambdaBodies.isEmpty()
                && index > source->match(lambdaBodies.last())
            ) {
                lambdaBodies.removeLast();
            }
            const int body = lambdaBody(source, index);
            // Checks nested or tree-disallowed lambda expressions at `body`.
            if (body >= 0) {
                // Reports nested lambdas everywhere and all lambdas inside XD.
                if ( ! lambdaBodies.isEmpty()) {
                    source->report(
                        start,
                        "no-lambda",
                        QString(QLL("move the outer lambda into a named function: "
                            "a lambda never encloses another one"))
                    );
                } else if (inXd) {
                    // Disallows standalone lambdas inside the
                    // XD repository tree.
                    source->report(
                        start,
                        "no-lambda",
                        QString(QLL("replace the lambda with a named member or "
                            "static function"))
                    );
                }
                lambdaBodies.append(body);
            }
        }
        // Ensures `const` method overloads precede matching mutable overloads.
        if (options.checkConstOverloads
            && source->token(index) == LBRACE
            && source->braceScope(index) == FormatDocument::ClassScope
        ) {
            QHash<QByteArray, int > firstMutable;
            QSet<QByteArray > reported;
            const QList<int > tokens = classBodyTokens(source, index);
            // Scans class method signatures grouping by name and arity.
            const int tokensCount = tokens.size();
            for (int t = 0; t < tokensCount; ++t) {
                const int i = tokens.at(t);
                // Filters to method declaration `name(` headers inside class.
                if (source->token(i) != IDENTIFIER
                    || source->token(i + 1) != LPAREN
                    || ! endsType(source->token(i - 1))
                    || source->match(i + 1) < 0
                ) {
                    continue;
                }
                const int close = source->match(i + 1);
                int commas = 0;
                // Counts top-level parameter commas inside `i + 1..close`.
                for (int k = i + 2; k < close; ++k) {
                    // Jumps over nested parens and templates;
                    // counts parameter `,`.
                    if (source->token(k) == LPAREN
                        || source->token(k) == LANGLE
                    ) {
                        k = qMax(k, source->match(k));
                    } else if (source->token(k) == COMMA) {
                        // Increments parameter count for each top-level comma.
                        ++commas;
                    }
                }
                const QByteArray key = source->lexem(i)
                    + '/'
                    + QByteArray::number(commas);
                const bool isConst = source->token(close + 1) == CONST;
                // Records first mutable overload and flags later const ones.
                if ( ! isConst && ! firstMutable.contains(key)) {
                    firstMutable.insert(key, i);
                } else if (isConst
                    && firstMutable.contains(key)
                    && ! reported.contains(key)
                ) {
                    // Reports const overload appearing after its mutable peer.
                    reported.insert(key);
                    source->report(
                        source->symbols().at(firstMutable.value(key)).from,
                        "const-overload-order",
                        QString(QLL("declare the const overload of %1() first"))
                            .arg(QString::fromLatin1(source->lexem(i)))
                    );
                }
            }
        }
        // Flags `return ptr.data();` getters returning raw `QPointer` data.
        if (options.checkGuardedGetters
            && source->token(index) == RETURN
            && index + 5 < symbolEnd
        ) {
            int value = index + 1;
            // Skips an optional `this->` member prefix after `return`.
            if (source->token(value) == THIS
                && source->token(value + 1) == ARROW
            ) {
                value += 2;
            }
            // Matches `member.data()` expressions and checks `QPointer` type.
            if (source->token(value) == IDENTIFIER
                && source->token(value + 1) == DOT
                && source->token(value + 2) == IDENTIFIER
                && source->lexem(value + 2) == "data"
                && source->token(value + 3) == LPAREN
                && source->token(value + 4) == RPAREN
            ) {
                const QByteArray name = source->lexem(value);
                bool guarded = false;
                // Searches declarations for `QPointer<...> name;`.
                for (int candidate = 0; candidate + 1 < symbolEnd && ! guarded; ++candidate)
                {
                    // Filters to `QPointer<` template declarator starts.
                    if (source->token(candidate) != IDENTIFIER
                        || source->lexem(candidate) != "QPointer"
                        || source->token(candidate + 1) != LANGLE
                    ) {
                        continue;
                    }
                    int closing = candidate + 1;
                    int depth = 0;
                    // Finds the matching `>` or `>>` closing `QPointer<...>`.
                    for (; closing < symbolEnd; ++closing) {
                        const Token token = source->token(closing);
                        depth += token == LANGLE
                            ? 1
                            : (token == RANGLE ? -1 : (token == GTGT ? -2 : 0));
                        // Stops once template angle depth returns to zero.
                        if (depth <= 0) {
                            break;
                        }
                    }
                    guarded = source->token(closing + 1) == IDENTIFIER
                        && source->token(closing + 2) == SEMIC
                        && source->lexem(closing + 1) == name;
                }
                // Reports unsafe raw pointer extraction from a guarded member.
                if (guarded) {
                    source->report(
                        start,
                        "qpointer-getter",
                        QString(QLL("return the QPointer itself, not its data()"))
                    );
                }
            }
        }
        // Checks statement shape, long inline bodies, and single-line `:`.
        if (options.checkCodeShapes
            && ! source->isDirectiveLine(source->symbolLine(index))
        ) {
            const Token previous = index > 0 ? source->token(index - 1)
                                             : NOTOKEN;
            // Inspects compound control shapes at every statement boundary.
            if (index == 0
                || previous == SEMIC
                || previous == LBRACE
                || previous == RBRACE
            ) {
                reportStatementShapes(source, index);
            }
            // Checks function bodies for oversized inline definitions.
            if (source->token(index) == LBRACE
                && source->braceScope(index) == FormatDocument::FunctionScope
            ) {
                reportLongInlineBody(source, index);
            }
            const int line = source->symbolLine(index);
            // Flags inline `) : init(...)` constructor lines exceeding 70 cols.
            if (source->firstSymbolOfLine(line) == index
                && QString::fromUtf8(source->lineText(line)).size() > 70
            ) {
                const int last = source->lastSymbolOfLine(line);
                // Scans `line` tokens for `):` outside
                // function or block scopes.
                for (int token = index; token < last; ++token) {
                    // Reports constructor heads that pack
                    // initializers past col 70.
                    if (source->token(token) == RPAREN
                        && source->token(token + 1) == COLON
                        && source->match(token) >= index
                        && source->scopeOf(token)
                            != FormatDocument::FunctionScope
                        && source->scopeOf(token) != FormatDocument::BlockScope
                        && source->symbolLine(token + 1) == line
                        && token + 2 <= last
                    ) {
                        source->report(
                            source->lineStart(line),
                            "code-shape",
                            QString(
                                QLL("break the member-initializer list onto lines of its own")
                            )
                        );
                        break;
                    }
                }
            }
        }
    }
}

// ```
// // Before: class Sub : public Base { Q_OBJECT };
// // After:  class Sub : public Base { Q_OBJECT typedef Base super; };
// ```
// Inserts missing `typedef <Base> super;` declarations in derived classes.
void collectSuperTypedefs(
        FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    const FormatConfig & runConfig = source->formatConfig();
    const FormatFileConfig & fileConfig = source->config();
    const bool useDefaults = ! source->hasInlineConfiguration()
        && ! source->hasSelectedRanges()
        && runConfig.fileLineSpecs.isEmpty()
        && runConfig.lineSpecs.isEmpty()
        && fileConfig.typedefSuper == FormatFileConfig::defaultTypedefSuper()
        && fileConfig.replaceSuperSites
            == FormatFileConfig::defaultReplaceSuperSites();
    // Exits early when super typedef config keeps disabled defaults.
    if (useDefaults) {
        return;
    }
    // Scans `ClassScope` bodies for derived classes lacking `typedef super`.
    for (int index = 0; index < symbolEnd; ++index) {
        // Skips non-opening tokens and non-class brace scopes.
        if (source->token(index) != LBRACE
            || source->braceScope(index) != FormatDocument::ClassScope
        ) {
            continue;
        }
        const int closing = source->match(index);
        // Ignores unclosed class bodies.
        if (closing <= index) {
            continue;
        }
        bool isStruct = false;
        const QByteArray base = FormatRelations::baseName(
            source,
            index,
            &isStruct
        );
        // Inserts or reports missing `typedef <Base> super;` in class body.
        if ( ! base.isEmpty()
            && ! FormatRelations::hasSuper(source, index)
            && FormatRelations::wantsTypedef(source, index, base)
        ) {
            const int start = source->symbols().at(index).from;
            // Reports structs for manual placement; inserts into classes.
            if (isStruct) {
                source->report(
                    start,
                    "super-typedef",
                    QString(QLL("give the struct a private typedef %1 super;"))
                        .arg(QString::fromUtf8(base))
                );
            } else {
                // Inserts `typedef ... super;` right after `{`, macro, or head.
                const int first = index + 1;
                const int firstLine = source->symbolLine(first);
                const QByteArray text = "typedef " + base + " super;";
                // Places inline after `{` or after `Q_OBJECT`/`Q_GADGET`.
                if (firstLine == source->symbolLine(index)) {
                    const int offset = source->symbolEnd(index);
                    const bool hasSpace = offset < source->text().size()
                        && (source->text().at(offset) == ' '
                            || source->text().at(offset) == '\t'
                        );
                    addSingleSpan(
                        source,
                        offset,
                        offset,
                        " " + text + (hasSpace ? "" : " "),
                        out
                    );
                } else if (source->token(first) == Q_OBJECT_TOKEN
                    || source->token(first) == Q_GADGET_TOKEN
                ) {
                    // Inserts `typedef ... super;` directly below `Q_OBJECT`.
                    const int endOff = contentEnd(source, firstLine);
                    addSingleSpan(
                        source,
                        endOff,
                        endOff,
                        "\n" + source->indentOf(firstLine) + text,
                        out
                    );
                } else {
                    // Inserts `typedef ... super;` above regular class members.
                    const Token token = source->token(first);
                    const bool access = token == PUBLIC
                        || token == PRIVATE
                        || token == PROTECTED
                        || token == RBRACE;
                    const QByteArray indent = access
                        ? source->indentOf(source->symbolLine(index)) + "    "
                        : source->indentOf(firstLine);
                    const int ls = source->lineStart(firstLine);
                    addSingleSpan(
                        source,
                        ls,
                        ls,
                        indent + text + "\n",
                        out
                    );
                }
            }
        }
    }
}

// ```
// // Before: void Sub::paint() { Base::paint(); }
// // After:  void Sub::paint() { super::paint(); }
// ```
// Replaces explicit base-class qualifiers with `super` where allowed.
void collectSuperReferences(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    const FormatConfig & runConfig = source->formatConfig();
    const FormatFileConfig & defaultConfig = source->config();
    const bool useDefaults = ! source->hasInlineConfiguration()
        && ! source->hasSelectedRanges()
        && runConfig.fileLineSpecs.isEmpty()
        && runConfig.lineSpecs.isEmpty()
        && defaultConfig.typedefSuper == FormatFileConfig::defaultTypedefSuper()
        && defaultConfig.replaceSuperSites
            == FormatFileConfig::defaultReplaceSuperSites();
    // Skips scanning when super-reference config stays at disabled defaults.
    if (useDefaults) {
        return;
    }

    int superSkipUntil = 0;
    QHash<QString, QStringList > pathsByExtensions;
    QHash<QString, QSharedPointer<FormatDocument > > owners;
    QHash<QString, int > classBraces;
    // Scans identifiers and `::` prefixes for base-class member references.
    for (int index = 0; index < symbolEnd; ++index) {
        // Skips matched base tokens, directives, and non-qualifier heads.
        if (index < superSkipUntil
            || (source->token(index) != IDENTIFIER
                && source->token(index) != SCOPE
            )
            || source->isDirectiveLine(source->symbolLine(index))
        ) {
            continue;
        }
        // Requires a qualified `Name::` / `Name<` or global `::Name` prefix.
        if ( ! ((source->token(index) == IDENTIFIER
                && (source->token(index + 1) == SCOPE
                    || source->token(index + 1) == LANGLE
                )
            )
            || (source->token(index) == SCOPE
                && source->token(index + 1) == IDENTIFIER
            )
        )) {
            continue;
        }
        const int start = source->symbols().at(index).from;
        FormatScopeConditions scopes(source);
        const QByteArray className = FormatRelations::ownerOf(
            source,
            &scopes,
            index
        );
        // Ignores qualifiers outside any enclosing class member scope.
        if (className.isEmpty()) {
            continue;
        }
        const FormatFileConfig & fileConfig = source->configAt(start);
        QString extensions = fileConfig.extensions;
        const QString extensionsKey = QString(QLL("general.extensions"));
        // Evaluates conditional `general.extensions` overrides when present.
        if (fileConfig.hasExpression(extensionsKey)) {
            const QVariant resolved = scopes.settingAt(
                extensionsKey,
                index
            );
            // Adopts the resolved extension list string when evaluation passes.
            if (resolved.isValid()) {
                extensions = resolved.toString();
            }
        }
        // Caches sibling header and source paths matching `extensions`.
        if ( ! pathsByExtensions.contains(extensions)) {
            FormatFileConfig effectiveConfig = fileConfig;
            effectiveConfig.extensions = extensions;
            pathsByExtensions.insert(
                extensions,
                FormatRelations::relatedFiles(source, effectiveConfig)
            );
        }
        const QString key = extensions
            + QLatin1Char('\n')
            + QString::fromUtf8(className);
        // Resolves and caches the class declaration brace in self or headers.
        if ( ! classBraces.contains(key)) {
            int found = FormatRelations::findQualifiedClass(
                source,
                className
            );
            const QStringList paths = pathsByExtensions.value(extensions);
            // Searches related headers until `className`'s `{` brace is found.
            const int pathsCount = paths.size();
            for (int path = 0; found < 0 && path < pathsCount; ++path) {
                QSharedPointer<FormatDocument > related(
                        FormatRelations::readRelated(
                            paths.at(path),
                            runConfig
                        ));
                // Inspects parsed related document when readable from disk.
                if (related) {
                    found = FormatRelations::findQualifiedClass(
                        related.data(),
                        className
                    );
                    // Retains owning `FormatDocument` when `found` succeeds.
                    if (found >= 0) {
                        owners.insert(key, related);
                    }
                }
            }
            classBraces.insert(key, found);
        }
        const int brace = classBraces.value(key);
        // Skips classes whose declaration header could not be resolved.
        if (brace < 0) {
            continue;
        }
        const FormatDocument *owner = owners.contains(key)
            ? owners.value(key).data() : source;
        bool isStruct = false;
        const QByteArray base = FormatRelations::baseName(
            owner,
            brace,
            &isStruct
        );
        const int scopeToken = base.isEmpty()
            ? -1
            : FormatRelations::matchBase(
                source,
                index,
                base,
                ! className.contains("::")
            );
        // Rewrites unshadowed `Base::` qualifier prefixes to `super::`.
        if (scopeToken >= 0
            && ! FormatRelations::isShadowed(source, &scopes, index, base)
        ) {
            // Verifies `relations` policies allow replacing this site.
            if (FormatRelations::permitsSuperReference(
                owner,
                brace,
                base,
                source,
                index
            )) {
                const bool constructor = index > 0
                    && source->token(index - 1) == USING
                    && scopeToken + 1 < symbolEnd
                    && source->lexem(scopeToken + 1)
                        == FormatRelations::baseIdentifier(base);
                const int to = constructor
                    ? source->symbolEnd(scopeToken + 1)
                    : source->symbols().at(scopeToken).from;
                const SpanList before = *out;
                addSingleSpan(
                    source,
                    start,
                    to,
                    constructor ? "super::super" : "super",
                    out,
                    true
                );
                // Skips past replaced base qualifier tokens after emission.
                if (out->size() > before.size()) {
                    superSkipUntil = scopeToken + 1;
                    continue;
                }
            }
            superSkipUntil = scopeToken + 1;
        }
    }
}

// ```
// // Before:
// namespace Foo { class Bar; }
// // After:
// namespace Foo {
// class Bar;
// }
// ```
// Breaks inline namespace braces onto dedicated boundary lines.
void collectNamespaceBraces(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    // Scans `namespace` definitions excluding `using namespace` directives.
    for (int i = 0; i < symbolEnd; ++i) {
        // Skips non-`namespace` tokens and `using namespace` declarations.
        if (source->token(i) != NAMESPACE
            || (i > 0
                && source->token(i - 1) == USING
            )
        ) {
            continue;
        }
        int open = i + 1;
        // Advances past namespace identifier to `{`, alias `=`, or `;`.
        while (open < symbolEnd
            && source->token(open) != LBRACE
            && source->token(open) != EQ
            && source->token(open) != SEMIC
        ) {
            ++open;
        }
        // Ignores namespace aliases and forward declarations without `{`.
        if (open >= symbolEnd
            || source->token(open) != LBRACE
        ) {
            continue;
        }
        const int close = source->match(open);
        // Skips unmatched braces and spans crossing preprocessor directives.
        if (close <= open
            || source->spansDirective(
                source->symbols().at(open).from,
                source->symbolEnd(close))
        ) {
            continue;
        }
        const int openLine = source->symbolLine(open);
        const QByteArray indent = source->indentOf(openLine);
        const int closeLine = source->symbolLine(close);

        // Breaks the token after `{` onto its own line when sharing `openLine`.
        if (open + 1 <= close
            && source->symbolLine(open + 1) == source->symbolLine(open)
            && ! source->hasProtectedCommentBetween(
                source->symbolEnd(open),
                source->symbols().at(open + 1).from)
        ) {
            const int from = source->symbolEnd(open);
            addSingleSpan(
                source,
                from,
                source->symbols().at(open + 1).from,
                "\n" + indent,
                out,
                true
            );
        }
        // Moves closing `}` onto its own line when trailing content on line.
        if (source->firstSymbolOfLine(closeLine) != close
            && ! source->hasProtectedCommentBetween(
                source->symbolEnd(close - 1),
                source->symbols().at(close).from)
        ) {
            const int from = source->symbolEnd(close - 1);
            addSingleSpan(
                source,
                from,
                source->symbols().at(close).from,
                "\n" + indent,
                out,
                true
            );
        }
        // Separates code immediately following `}` onto the next line.
        if (close + 1 < symbolEnd
            && source->token(close + 1) != SEMIC
            && source->symbolLine(close + 1) == closeLine
        ) {
            const int from = source->symbolEnd(close);
            const int to = source->symbols().at(close + 1).from;
            // Only inserts a newline across pure horizontal whitespace gaps.
            if (source->isCodeWhitespace(from, to)) {
                addSingleSpan(source, from, to, "\n" + indent, out, true);
            }
        }
    }
}

/*!
    Appends `inline ` before `start` and pads wrapped parameter
    continuation lines.
*/
void buildAddInlineKeywordSpans(
        const FormatDocument *document,
        int start,
        SpanList *group)
{
    const int symbolEnd = document->symbols().size();
    const QByteArray keyword("inline ");
    const int startOffset = document->symbols().at(start).from;
    group->append(AstTransformState::SpanRewrite(
        startOffset,
        startOffset,
        keyword
    ));
    const int line = document->symbolLine(start);
    int open = start;
    // Locates the `(` parameter opener belonging to the method header.
    while (open < symbolEnd
        && document->token(open) != LPAREN
    ) {
        ++open;
    }
    const int close = open < symbolEnd ? document->match(open) : -1;
    const int last = close >= 0 ? document->symbolLine(close) : line;
    const int indent = textWidth(document->indentOf(line));
    // Shifts wrapped parameter continuation lines by `inline ` width (`7`).
    for (int l = line + 1; l <= last; ++l) {
        // Pads lines indented past the declaration head to preserve alignment.
        if (textWidth(document->indentOf(l)) > indent) {
            const int ls = document->lineStart(l);
            group->append(AstTransformState::SpanRewrite(
                ls,
                ls,
                QByteArray(keyword.size(), ' ')
            ));
        }
    }
}

/*!
    Removes or replaces an override marker token according to `marker`.
*/
void buildSetOverrideMarkerSpans(
        const FormatDocument *document,
        int overrideToken,
        const QString & marker,
        SpanList *group)
{
    const int end = document->symbolEnd(overrideToken);
    // Strips whitespace and marker token when `marker` clears the override.
    if (marker.isEmpty()) {
        const int from = document->symbolEnd(overrideToken - 1);
        group->append(
            AstTransformState::SpanRewrite(
                from,
                end,
                restoreCommentsInReplacement(
                    document,
                    from,
                    end - from,
                    QByteArray()
                )
            )
        );
        return;
    }
    const int from = document->symbols().at(overrideToken).from;
    group->append(AstTransformState::SpanRewrite(
        from,
        end,
        marker.toLatin1()
    ));
}

/*!
    Adds missing `inline` keywords and normalizes override markers per class.
*/
void collectInlineKeywords(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    // Visits every `ClassScope` brace body across the token stream.
    for (int brace = 0; brace < symbolEnd; ++brace) {
        // Skips non-class braces and non-opening tokens.
        if (source->token(brace) != LBRACE
            || source->braceScope(brace) != FormatDocument::ClassScope
        ) {
            continue;
        }
        const int closing = source->match(brace);
        // Guards against unclosed class bodies.
        if (closing <= brace) {
            continue;
        }
        QList<int > lacking;
        bool anyInline = false;
        QList<QPair<int, int > > lackingOverrides;
        const QList<int > tokens = classBodyTokens(source, brace);
        // Scans inline method definitions inside the class body.
        const int tokensCount = tokens.size();
        for (int t = 0; t < tokensCount; ++t) {
            const int body = tokens.at(t);
            // Ignores tokens other than inline function body `{` openers.
            if (source->token(body) != LBRACE
                || source->braceScope(body) != FormatDocument::FunctionScope
            ) {
                continue;
            }
            bool hasInline = false;
            bool exempt = false;
            int overrideToken = -1;
            const int funcStart = functionDeclarationStart(
                source,
                body,
                &hasInline,
                &exempt,
                &overrideToken
            );
            // Applies `lint.inlineOverride` policy when an
            // override marker exists.
            if (overrideToken >= 0) {
                const int offset = source->symbols().at(overrideToken).from;
                const QString marker = settingValueAt(
                    source,
                    offset,
                    QString(QLL("lint.inlineOverride")),
                    source->configAt(offset).inlineOverride
                ).toString();
                const bool keepsMarker = marker == QLL("override")
                    || marker == QLL("Q_DECL_OVERRIDE");
                // Updates override markers or queues combined `inline` fixes.
                if ( ! keepsMarker) {
                    // Rewrites marker immediately on methods
                    // already marked `inline`.
                    if (hasInline) {
                        SpanList group;
                        buildSetOverrideMarkerSpans(
                            source,
                            overrideToken,
                            marker,
                            &group
                        );
                        addAtomicGroup(source, group, out);
                        anyInline = true;
                    } else if ( ! marker.isEmpty()
                        && ! exempt
                        && funcStart >= 0
                    ) {
                        // Queues `inline` insertion paired with
                        // override marker update.
                        lackingOverrides.append(
                            qMakePair(funcStart, overrideToken)
                        );
                    }
                    continue;
                }
            }
            anyInline = anyInline || hasInline;
            // Records non-exempt inline definitions lacking
            // an `inline` keyword.
            if ( ! hasInline && ! exempt && funcStart >= 0) {
                lacking.append(funcStart);
            }
        }
        // Leaves classes without any explicit `inline` methods untouched.
        if ( ! anyInline) {
            continue;
        }
        // Emits `inline ` additions for plain non-override class methods.
        const int lackingCount = lacking.size();
        for (int i = 0; i < lackingCount; ++i) {
            SpanList group;
            buildAddInlineKeywordSpans(source, lacking.at(i), &group);
            addAtomicGroup(source, group, out);
        }
        // Emits combined `inline ` and override-marker updates atomically.
        const int lackingOverridesCount = lackingOverrides.size();
        for (int i = 0; i < lackingOverridesCount; ++i) {
            const QPair<int, int > item = lackingOverrides.at(i);
            const int offset = source->symbols().at(item.second).from;
            const QString marker = settingValueAt(
                source,
                offset,
                QString(QLL("lint.inlineOverride")),
                source->configAt(offset).inlineOverride
            ).toString();
            SpanList group;
            buildAddInlineKeywordSpans(source, item.first, &group);
            buildSetOverrideMarkerSpans(
                source,
                item.second,
                marker,
                &group
            );
            addAtomicGroup(source, group, out);
        }
    }
}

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

        // Either moves trailing `:`/`,` delimiters or aligns
        // continuation commas.
        if ( ! alignOnly) {
            // Moves trailing `:` and `,` from line ends to next-line starts.
            for (int k = index; k < endBrace; ++k) {
                const Token token = source->token(k);
                // Skips over parenthesized member-initializer argument spans.
                if (token == LPAREN) {
                    k = qMax(k, source->match(k));
                    continue;
                }
                const int line = source->symbolLine(k);
                // Requires line-trailing `:` or `,` outside protected comments.
                if ((token != COLON
                        && token != COMMA
                    )
                    || source->lastSymbolOfLine(line) != k
                    || source->symbolEndLine(k - 1) != line
                    || source->hasProtectedCommentBetween(
                        source->symbolEnd(k),
                        source->symbols().at(k + 1).from)
                ) {
                    continue;
                }
                const int from = source->symbolEnd(k - 1);
                // Avoids rewriting whitespace across preprocessor directives.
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
                pair.append(
                    AstTransformState::SpanRewrite(
                        nextFrom,
                        nextFrom,
                        source->lexem(k) + ' '
                    )
                );
                addAtomicGroup(source, pair, out);
            }
        } else {
            // Aligns leading `,` initializer lines to match the leading `:`.
            const int colonLine = source->symbolLine(index);
            // Only aligns continuations when `:` starts its own line cleanly.
            if (source->firstSymbolOfLine(colonLine) == index) {
                const QByteArray indent = source->indentOf(colonLine);
                // Checks each leading `,` line up to the opening body brace.
                for (int k = index + 1; k < endBrace; ++k) {
                    const int line = source->symbolLine(k);
                    // Skips non-leading commas and commas already at `indent`.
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
        }
        initializerSkipUntil = endBrace + 1;
    }
}

// ```
// // Before:
// if (ok) return;
// // After:
// if (ok) {
//     return;
// }
// ```
// Expands inline braced bodies, braces single statements, and joins `else`.
void collectControlBraces(
        FormatDocument *source,
        bool expandInlineOnly,
        bool joinElseOnly,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    // Scans control keywords (`if`, `else`, `do`, `for`, `while`, `foreach`).
    for (int i = 0; i < symbolEnd; ++i) {
        const Token tok = source->token(i);
        const bool isCtrl = tok == IF
            || tok == ELSE
            || tok == DO
            || tok == FOR
            || tok == WHILE
            || (tok == IDENTIFIER
                && (source->lexem(i) == "foreach"
                    || source->lexem(i) == "Q_FOREACH"
                )
            );
        // Ignores non-control tokens and keywords inside directive lines.
        if ( ! isCtrl || source->isDirectiveLine(source->symbolLine(i))) {
            continue;
        }
        // Pulls separated `else` keywords back onto `} else` line endings.
        if (joinElseOnly) {
            // Joins `} ... else` when no protected comment or
            // directive intervenes.
            if (tok == ELSE
                && i > 0
                && source->token(i - 1) == RBRACE
                && source->symbolEndLine(i - 1) < source->symbolLine(i)
                && ! source->hasProtectedCommentBetween(
                    source->symbolEnd(i - 1),
                    source->symbols().at(i).from)
                && ! source->spansDirective(
                    source->symbolEnd(i - 1),
                    source->symbols().at(i).from)
            ) {
                const int from = source->symbolEnd(i - 1);
                addSingleSpan(
                    source,
                    from,
                    source->symbols().at(i).from,
                    " ",
                    out,
                    true
                );
            }
            continue;
        }
        const int ctrlBody = controlBodyStart(source, i);
        // Expands single-line `{ stmt; }` control bodies in source files first.
        if (ctrlBody >= 0
            && source->token(ctrlBody) == LBRACE
            && ! source->isHeader()
        ) {
            // Runs `expandInlineBody()` during the initial expansion subpass.
            if (expandInlineOnly) {
                SpanList group;
                // Queues atomic expansion spans when the inline body is plain.
                if (expandInlineBody(source, i, ctrlBody, &group)) {
                    addAtomicGroup(source, group, out);
                }
            }
            continue;
        }
        // Skips already-braced, empty `;`, or unhandled bodies during bracing.
        if (expandInlineOnly
            || ctrlBody < 0
            || source->token(ctrlBody) == LBRACE
            || source->token(ctrlBody) == SEMIC
        ) {
            continue;
        }
        const Token bodyTok = source->token(ctrlBody);
        // Reports nested unbraced control statements instead of auto-bracing.
        if (bodyTok == IF
            || bodyTok == FOR
            || bodyTok == WHILE
            || bodyTok == DO
            || bodyTok == SWITCH
            || bodyTok == TRY
        ) {
            source->report(
                source->symbols().at(i).from,
                "control-braces",
                QString(QLL("wrap the nested control statement in braces"))
            );
            continue;
        }
        SpanList group;
        braceStatementBody(source, i, ctrlBody - 1, ctrlBody, &group);
        addAtomicGroup(source, group, out);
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
        int first = -1;
        int last = -1;
        // Ignores lines that do not start a complete simple statement.
        if ( ! findWholeStatement(source, line, &first, &last)) {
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
                && codeTargetAnyAt(
                    source,
                    source->symbols().at(first).from)
                && findTernary(source, first, end - 1, &question, &colon)
                && source->symbolLine(question) > line
                && source->symbolLine(question) == source->symbolLine(colon)
                && textWidth(source->codeLineText(source->symbolLine(question)))
                    > wrapMaxAt(
                        source,
                        source->lineStart(source->symbolLine(question)))
                && ! source->hasProtectedCommentBetween(
                    source->symbols().at(first).from,
                    source->symbolEnd(end))
                && ! source->spansDirective(
                    source->symbols().at(first).from,
                    source->symbolEnd(end))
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
                && ((source->symbolLine(question) == line
                        && source->symbolLine(colon) == line
                        && textWidth(source->codeLineText(line))
                            > wrapMaxAt(source, source->lineStart(line))
                    )
                    || (source->symbolLine(question) > line
                        && source->symbolLine(question)
                            < source->symbolLine(colon)
                    )
                    || ( ! joinTernaryAt(
                        source,
                        source->symbols().at(first).from)
                        && source->symbolLine(question)
                            == source->symbolLine(colon)
                    )
                )
                && ! source->hasProtectedCommentBetween(
                    source->symbols().at(first).from,
                    source->symbolEnd(end))
                && ! source->spansDirective(
                    source->symbols().at(first).from,
                    source->symbolEnd(end))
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
                                &unusedC)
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
        const int ternaryLineStart = source->lineStart(line);
        const int ternaryWidth = textWidth(source->codeLineText(line));
        const FormatFileConfig &ternaryConfig = source->configAt(
            ternaryLineStart
        );
        if (last <= first
            || source->token(last) != SEMIC
            || (ternaryWidth <= wrapMaxAt(source, ternaryLineStart)
                && ! ternaryConfig.wrapTernaryCondition
                && joinTernaryAt(source, ternaryLineStart)
                && ternaryWidth <= wrapTernaryAt(source, ternaryLineStart)
            )
        ) {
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
                    &nestedColon)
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

// ```
// // Before:
// connect(sender, sig, receiver, slot, Qt::QueuedConnection);
// // After:
// connect(sender, sig,
//         receiver, slot,
//         Qt::QueuedConnection);
// ```
// Pairs sender and receiver arguments cleanly in Qt `connect` calls.
void collectConnectLayout(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    int connectSkipUntil = 0;
    // Scans call identifiers for 4-arg or 5-arg `connect` and `disconnect`.
    for (int i = 0; i < symbolEnd; ++i) {
        // Skips non-calls, directive lines, and nested spans already formatted.
        if (i < connectSkipUntil
            || source->token(i) != IDENTIFIER
            || source->token(i + 1) != LPAREN
            || source->isDirectiveLine(source->symbolLine(i))
        ) {
            continue;
        }
        const QByteArray name = source->lexem(i);
        // Filters call targets strictly to `connect` and `disconnect`.
        if (name != "connect" && name != "disconnect") {
            continue;
        }
        const Token before = i > 0 ? source->token(i - 1) : NOTOKEN;
        // Ignores function return-type declarations named `connect`/`disconnect`.
        if ((before == SCOPE
                && i >= 3
                && endsType(source->token(i - 3))
            )
            || (before != SCOPE
                && before != DOT
                && before != ARROW
                && endsType(before)
            )
        ) {
            continue;
        }
        const int open = i + 1;
        const int close = source->match(open);
        // Skips unmatched calls and spans with directives or
        // protected comments.
        if (close <= open
            || source->hasProtectedCommentBetween(
                source->symbols().at(open).from,
                source->symbols().at(close).from)
            || source->spansDirective(
                source->symbols().at(open).from,
                source->symbols().at(close).from)
        ) {
            continue;
        }
        QList<QByteArray > arguments;
        int from = open + 1;
        bool singleLines = true;
        // Extracts top-level arguments inside `open..close` checking newlines.
        for (int k = open + 1; k <= close; ++k) {
            const Token token = source->token(k);
            // Skips balanced nested brackets inside individual call arguments.
            if ((token == LPAREN
                    || token == LBRACK
                    || token == LBRACE
                )
                && k != close
            ) {
                k = qMax(k, source->match(k));
                continue;
            }
            // Advances until reaching the comma or closing `)` delimiter.
            if (token != COMMA && k != close) {
                continue;
            }
            // Rejects empty argument slots in malformed call expressions.
            if (k == from) {
                singleLines = false;
                break;
            }
            const int argStart = source->symbols().at(from).from;
            const int argEnd = source->symbolEnd(k - 1);
            const QByteArray argument = source->codeSlice(
                argStart,
                argEnd
            );
            singleLines = singleLines && ! argument.contains('\n');
            arguments.append(argument);
            from = k + 1;
        }
        const bool hasType = arguments.size() == 5
            && arguments.last().startsWith("Qt::");
        // Limits layout to single-line 4-arg or `Qt::*` 5-arg connections.
        if ( ! singleLines || (arguments.size() != 4 && ! hasType)) {
            continue;
        }
        const int line = source->symbolLine(open);
        const int column = QString::fromUtf8(
            source->codeSlice(
                source->lineStart(line),
                source->symbolEnd(open)
            )
        ).size();
        const QByteArray pad(
            column,
            ' '
        );
        const QByteArray rest = source->codeSlice(
            source->symbolEnd(close),
            contentEndOf(source, close)
        );
        QByteArray layout = arguments.at(0)
            + ", "
            + arguments.at(1)
            + ", "
            + arguments.at(2)
            + ", "
            + arguments.at(3);
        const int limit = wrapMaxAt(
            source,
            source->symbols().at(open).from
        );
        // Breaks into sender-signal, receiver-slot, and `Qt::ConnectionType`.
        if (hasType || column + layout.size() + 1 + rest.size() > limit) {
            const QByteArray pairEnd =
                source->text().mid(contentEndOf(source, open), 1) == "\r"
                ? QByteArray(",\r\n") : QByteArray(",\n");
            layout = arguments.at(0)
                + ", "
                + arguments.at(1)
                + pairEnd
                + pad
                + arguments.at(2)
                + ", "
                + arguments.at(3);
            // Places the optional 5th `Qt::*` connection type on its own line.
            if (hasType) {
                layout += pairEnd + pad + arguments.at(4);
            }
        }
        const int repStart = source->symbolEnd(open);
        const int repEnd = source->symbols().at(close).from;
        // Emits span rewrite only when formatted argument spacing differs.
        if (source->codeSlice(repStart, repEnd) != layout) {
            addSingleSpan(source, repStart, repEnd, layout, out, true);
        }
        connectSkipUntil = close + 1;
    }
}

// ```
// // Before:
// void Foo::bar(const QString &first, const QString &last) {
// // After:
// void Foo::bar(const QString &first,
//               const QString &last) {
// ```
// Wraps long or already-broken function parameter declarations cleanly.
void collectWrapParameters(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    int parameterSkipUntil = 0;
    FormatScopeConditions conditions(source);
    // Scans `(` tokens starting non-empty declaration parameter lists.
    for (int index = 1; index < symbolEnd; ++index) {
        // Skips non-`(` tokens and parens inside already-processed signatures.
        if (index < parameterSkipUntil || source->token(index) != LPAREN) {
            continue;
        }
        const int closing = source->match(index);
        // Filters to balanced parameter-list parens with declaration syntax.
        if (closing <= index + 1 || ! isDeclarationParen(source, index)) {
            continue;
        }
        const int start = source->symbols().at(index).from;
        const int line = source->symbolLine(index);
        const int closeLine = source->symbolLine(closing);
        const FormatFileConfig & fileConfig = source->configAt(start);
        const int limit = wrapMaxAt(source, start);
        const QList<QPair<int, int > > items = splitArguments(
            source,
            index,
            closing
        );
        const bool commented = source->hasCommentBetween(
            source->symbolEnd(index),
            source->symbols().at(closing).from
        );
        bool eligible = ! items.isEmpty()
            && ! source->isDirectiveLine(line)
            && ! source->hasProtectedCommentBetween(
                source->symbolEnd(index),
                source->symbols().at(closing).from
            );
        const bool alreadyBroken = closeLine != line;
        const bool sameLineColon = source->token(closing + 1) == COLON
            && source->symbolLine(closing + 1) == closeLine;
        // Leaves initializer-list heads unless the parameter list overflows.
        if (sameLineColon
            && (alreadyBroken
                || textWidth(source->codeSlice(
                    source->lineStart(line),
                    source->symbolEnd(closing),
                    true
                ))
                    <= limit
            )
        ) {
            continue;
        }
        // Requires plain single-line params when normalizing broken signatures.
        if (alreadyBroken) {
            eligible = eligible && items.size() >= 2;
            // Ensures un-commented broken parameters each span a single line.
            const int itemsCount = items.size();
            for (int item = 0; item < itemsCount && eligible && ! commented; ++item) {
                eligible = source->symbolLine(items.at(item).first)
                        == source->symbolEndLine(items.at(item).second);
            }
        } else {
            // Breaks a signature that holds more parameters than `[Structure] wrapArgsOver`
            // lets it, such as one per line for a signature, or one whose
            // line exceeds `limit`.
            const bool over = conditions.argsOver(index, items.size());
            eligible = eligible && (over
                || textWidth(source->codeLineText(line)) > limit
            );
            const int last = source->lastSymbolOfLine(line);
            // Checks width up to inline `{` when an inline
            // body shares the line.
            for (int token = closing + 1; token <= last && eligible; ++token) {
                // Uses width before `{` as the signature length when inline.
                if (source->token(token) == LBRACE) {
                    eligible = over
                        || textWidth(source->codeSlice(
                            source->lineStart(line),
                            source->symbols().at(token).from,
                            true
                        ))
                            > limit;
                }
            }
        }
        // Skips parameter lists ineligible under line and comment constraints.
        if ( ! eligible) {
            continue;
        }
        const int from = source->lineStart(line);
        const int to = contentEnd(source, closeLine);
        const QByteArray prefix = source->codeSlice(
            from,
            source->symbolEnd(index)
        );
        const QByteArray suffix = source->codeSlice(
            source->symbols().at(closing).from,
            to
        );
        const QString signatureStyle = conditions.settingAt(
            QString(QLL("structure.wrapSignatureStyle")),
            index
        ).toString();
        const bool keepSignatureAsIs = signatureStyle == QLL("keep-as-is")
            || signatureStyle == QLL("keep");
        const bool breaksAfterOpen = conditions.holds(
            QString(QLL("structure.wrapSignatureAt")),
            fileConfig.wrapSignatureAt,
            index,
            FormatFileConfig::schema()
                ->programFor(QString(QLL("structure.wrapSignatureAt")))
        );
        const QByteArray pad = source->indentOf(line) + "        ";
        FormatExpressionLayout layout(
            source,
            &conditions,
            0
        );
        QList<QByteArray > lines;
        bool fits = false;
        // Re-wraps already-split signatures or wraps
        // overflowing single-line ones.
        if (alreadyBroken) {
            // Preserves breaks after `(` when the first param
            // already sits below.
            if (line < source->symbolLine(items.first().first)) {
                lines = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    true,
                    commented,
                    pad,
                    limit,
                    &fits
                );
            } else {
                // Compares aligned-under-paren layout against
                // 8-space indent layout.
                bool fitsUnder = false;
                bool fitsBroken = false;
                const QList<QByteArray > under = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    false,
                    false,
                    QByteArray(textWidth(prefix), ' '),
                    limit,
                    &fitsUnder
                );
                const QList<QByteArray > broken = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    true,
                    commented,
                    pad,
                    limit,
                    &fitsBroken
                );
                // Keeps aligned-under layout if unchanged and already valid.
                if ( ! commented
                    && ! breaksAfterOpen
                    && fitsUnder
                    && under.join("\n") == source->codeSlice(from, to)
                ) {
                    lines = under;
                } else {
                    // Picks broken 8-space layout when policy
                    // or width prefers it.
                    lines = fitsBroken
                        || breaksAfterOpen
                        || commented
                        ? broken : under;
                }
            }
        } else {
            // Wraps a single-line signature per count threshold or head width.
            const QByteArray head = prefix
                + sourceText(
                    source,
                    items.first().first,
                    items.first().second)
                + (items.size() == 1 ? suffix : ",");
            // Forces break after `(` when `argsOver` threshold is exceeded.
            if (conditions.argsOver(index, items.size())) {
                lines = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    true,
                    true,
                    pad,
                    limit,
                    &fits
                );
            } else if (textWidth(head) <= limit
                && (keepSignatureAsIs
                    || ! breaksAfterOpen
                )
                && ! commented
            ) {
                // Aligns parameters under `(` when `head` fits within `limit`;
                // `keep-as-is` does not add a break after the `(`.
                lines = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    false,
                    false,
                    QByteArray(textWidth(prefix), ' '),
                    limit,
                    &fits
                );
            } else {
                // Breaks after `(` onto 8-space indented parameter lines.
                lines = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    true,
                    commented,
                    pad,
                    limit,
                    &fits
                );
            }
        }
        // Post-processes split lines when parameters carry inline comments.
        if (commented) {
            lines = commentedSignatureLines(
                source,
                index,
                closing,
                lines,
                prefix,
                suffix,
                source->indentOf(line),
                limit
            );
        }
        const QByteArray newline = source->text().mid(to, 1) == "\r" ? "\r\n"
                                                                     : "\n";
        const QByteArray wrapped = lines.join(newline);
        // Emits signature span rewrite when resulting text differs.
        if (wrapped != source->codeSlice(from, to)) {
            addSingleSpan(source, from, to, wrapped, out, true);
        }
        parameterSkipUntil = closing + 1;
    }
}

/*!
    Answers the width of the one-line form of the argument list that
    @a layout lays out from @a i to @a close, building it on the first ask
    of @a width and keeping it for the asks after that.
*/
static int listOneLineWidth(
        FormatExpressionLayout &layout,
        int i,
        int close,
        int *width)
{
    // Builds the list's one-line form on its first ask, then reuses its width.
    if (*width < 0) {
        *width = textWidth(layout.oneLine(i, close));
    }
    return *width;
}

/*!
    Tells whether the token @a token of @a document sits in a branch of a
    conditional expression, which lets a list there use `wrapMax`.
*/
static bool insideTernaryBranch(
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
    Wraps overflowing function call and braced initializer argument lists.
*/
bool collectWrapArgumentsPass(
        FormatDocument *source,
        bool allowPreBreak,
        SpanList *out,
        bool *hadPreBreak)
{
    const int symbolEnd = source->symbols().size();
    // Resets the caller's pre-break output flag at the start of each pass.
    if (hadPreBreak) {
        *hadPreBreak = false;
    }
    FormatScopeConditions conditions(source);
    bool any = false;
    // Evaluates `(` call openers and `{` init braces across `source`.
    for (int i = 1; i < symbolEnd; ++i) {
        // Skips tokens other than opening parentheses or braces.
        if (source->token(i) != LPAREN && source->token(i) != LBRACE) {
            continue;
        }
        const int close = source->match(i);
        const bool isCall = source->token(i) == LPAREN
            && isFunctionCallParen(source, i);
        const bool isBrace = source->token(i) == LBRACE
            && source->braceScope(i) == FormatDocument::InitScope;
        // Ignores empty delimiters and non-call, non-initializer delimiters.
        if (close <= i + 1 || ( ! isCall && ! isBrace)) {
            continue;
        }
        const bool commentedList = source->hasCommentBetween(
            source->symbols().at(i).from + 1,
            source->symbols().at(close).from
        );
        const int line = source->symbolLine(i);
        const int from = source->symbols().at(i).from;
        const FormatFileConfig & fileConfig = source->configAt(from);
        const int closeFrom = source->symbols().at(close).from;
        const int closeEnd = source->symbolEnd(close);

        bool isPlain = ! source->hasProtectedCommentBetween(
            from + 1,
            closeFrom)
            && ! source->spansDirective(from, closeEnd);
        // Validates `i..close` contains no top-level `;` or protected comments.
        for (int k = i + 1; k < close && isPlain; ++k) {
            const Token token = source->token(k);
            // Skips over matched nested brackets while checking plain status.
            if ((token == LPAREN
                    || token == LBRACK
                    || token == LBRACE
                )
                && source->match(k) > k
            ) {
                k = source->match(k);
                continue;
            }
            isPlain = token != SEMIC;
        }
        const QList<QPair<int, int > > arguments = splitArguments(
            source,
            i,
            close
        );
        const bool isSplit = source->symbolLine(i) != source->symbolLine(close);
        // Skips unplain spans and calls with zero parsed arguments.
        if ( ! isPlain || arguments.isEmpty()) {
            continue;
        }
        int indent = textWidth(source->indentOf(line));
        const int headKeyword = controlKeywordFor(source, i);
        const bool isHeadLine = headKeyword >= 0
            && source->symbolLine(headKeyword) == line;
        const int headClose = headKeyword >= 0 ? source->match(headKeyword + 1)
                                               : -1;
        const int headOffset = headKeyword >= 0
            ? source->symbols().at(headKeyword).from : from;
        const bool hugsHead = isCall
            && isHeadLine
            && (source->token(headKeyword) == IF
                || source->token(headKeyword) == WHILE
            )
            && close + 1 == headClose
            && ! source->hasProtectedCommentBetween(
                closeEnd,
                source->symbols().at(headClose).from)
            && compactAlwaysAt(source, headOffset);
        // Adds condition-operand continuation pad inside `if`/`while` heads.
        if (isHeadLine && ! hugsHead) {
            indent += 4;
        }
        const int previousOperator = precedingChainOperator(
            source,
            close + 1,
            false
        );
        const bool inlineOperator = previousOperator >= 0
            && source->token(previousOperator) != QUESTION
            && source->firstSymbolOfLine(source->symbolLine(previousOperator))
                != previousOperator;
        const int extraPad = inlineOperator
            ? conditions.operatorPadding(previousOperator) : 0;
        FormatExpressionLayout layout(
            source,
            &conditions,
            indent
        );
        layout.setKeepsCommentedLines(commentedList);
        const int column = source->columnAt(from);
        // Measures the list's one-line form, and its width, only when a check
        // below asks for them; most lists fit and need neither.
        int listWidth = -1;
        const bool endsInChain = layout.hasChain(
            arguments.last().first,
            arguments.last().second
        );
        const int closeLine = source->symbolLine(close);
        const int lastArgEnd = source->symbolEnd(arguments.last().second);
        const int lastArgLine = source->symbolEndLine(arguments.last().second);
        const Token afterClose = source->token(close + 1);
        const bool keepInlineCloser = isCall
            && afterClose != DOT
            && afterClose != ARROW
            && ! source->hasCommentBetween(lastArgEnd, closeFrom);
        const bool orphanedClose = keepInlineCloser
            && closeLine > lastArgLine
            && (lastArgLine == line
                || isCallInConditionChain(source, i)
            )
            && compactAlwaysAt(source, from);
        const bool hasMultipleOrChain = arguments.size() >= 2 || endsInChain;
        const bool argumentsBelow = source->symbolLine(arguments.first().first)
            > line;
        // ```
        // // Before:
        // QSharedPointer<const T >(new C(...))
        // // After:
        // QSharedPointer<const T >(
        //     new C(...))
        // ```
        // Wraps single-argument wrapper calls when inner head exceeds max.
        bool wrapsOverflowingSingleArg = false;
        // Checks single-argument calls whose argument still starts on `line`.
        if (isCall
            && ! argumentsBelow
            && arguments.size() == 1
            && ! endsInChain
            && reachesWrapArgsAt(source, &conditions, i)
        ) {
            const QPair<int, int > & singleArg = arguments.first();
            int headEnd = -1;
            // Finds the inner `(` or `{` head token inside `singleArg`.
            for (int k = singleArg.first; k <= singleArg.second; ++k) {
                const Token token = source->token(k);
                // Stops at the first matched opener closing `singleArg`'s head.
                if ((token == LPAREN
                        || token == LBRACE
                    )
                    && source->match(k) > k
                ) {
                    headEnd = k;
                    break;
                }
            }
            // Wraps overflowing wrapper calls (`oneLine > wrapMax`) whose inner
            // call head itself already reaches `wrapBegin` (`wrapColumn`).
            wrapsOverflowingSingleArg = headEnd >= 0
                && column + listOneLineWidth(layout, i, close, &listWidth)
                    + closingTrailingWidth(source, close)
                        > wrapMaxAt(source, from)
                && column
                    + 1
                    + textWidth(
                        layout.oneLine(singleArg.first, headEnd)
                    )
                    >= wrapColumn(source, from);
        }
        const bool over = hasMultipleOrChain
            && conditions.argsOver(i, arguments.size());
        // The ternary `wrapMax` exception applies to every list inside it.
        const int listLimit = insideTernaryBranch(source, i)
            ? wrapMaxAt(source, from) : wrapColumn(source, from);
        bool lineOverflowsMax = false;
        // Checks whether any existing line of an already-split list overflows.
        for (int l = line; isSplit && l <= closeLine && ! lineOverflowsMax; ++l) {
            lineOverflowsMax = textWidth(source->codeLineText(l))
                > wrapMaxAt(source, source->lineStart(l));
        }
        const bool exceedsMax = arguments.size() >= 2
            && ! endsInChain
            && (isSplit
                ? lineOverflowsMax
                : column + listOneLineWidth(layout, i, close, &listWidth)
                    + closingTrailingWidth(source, close)
                        > listLimit);
        const bool mayBreak = (hasMultipleOrChain
                || wrapsOverflowingSingleArg
            )
            && ( ! conditions.argsOverIsRule(i)
                ? isBrace
                    || (endsInChain
                        && ( ! isSplit
                            || argumentsBelow
                            || lineOverflowsMax
                        )
                    )
                    || over
                    || reachesWrapArgsAt(source, &conditions, i)
                    || exceedsMax
                : over || wrapsOverflowingSingleArg);
        const bool needsBreak = mayBreak
            && column + listOneLineWidth(layout, i, close, &listWidth)
                + closingTrailingWidth(source, close)
                    > listLimit;
        const bool isMisplaced = mayBreak
            && hasMisplacedLines(source, i, close, indent, extraPad);
        // Leaves fitting lists untouched or only joins an orphaned `)`.
        if ( ! needsBreak && ! isMisplaced) {
            // Pulls an orphaned call `)` back onto the last argument line.
            if (orphanedClose) {
                const SpanList before = *out;
                addSingleSpan(
                    source,
                    lastArgEnd,
                    closeFrom,
                    QByteArray(),
                    out,
                    true
                );
                // Marks pass progress when joining the closer emits a rewrite.
                if (out->size() > before.size()) {
                    any = true;
                }
            }
            continue;
        }
        int joinCount = 0;
        const bool keepsLines = keepsUserLines(
            source,
            i,
            close,
            arguments,
            &conditions,
            fileConfig,
            &joinCount
        );
        // Keeps user-broken calls already aligned beneath their first argument.
        if (keepsLines
            && headKeyword < 0
            && ! reachesWrapArgsAt(source, &conditions, i)
            && isAlignedUnderFirst(source, i, close, arguments)
        ) {
            continue;
        }

        // Inserts an outer break before inline lambdas or logical calls first.
        if (allowPreBreak) {
            const int body = needsBreak ? inlineFunctionBody(source, i) : -1;
            // Breaks right before an inline function body brace if it exists.
            if (body >= 0) {
                const int gapStart = source->symbolEnd(body - 1);
                const QByteArray padIndent = source->indentOf(line);
                const SpanList before = *out;
                addSingleSpan(
                    source,
                    gapStart,
                    source->symbols().at(body).from,
                    "\n" + padIndent,
                    out,
                    true
                );
                // Signals pass 0 re-parse once a pre-break rewrite is queued.
                if (out->size() > before.size()) {
                    any = true;
                    // Records pre-break activity for caller diagnostics if set.
                    if (hadPreBreak) {
                        *hadPreBreak = true;
                    }
                    continue;
                }
            }
            int logicalOperator = -1;
            QByteArray logicalIndent;
            // Breaks at a preceding `&&`/`||` so the call drops
            // onto its own line.
            if (isCall
                && needsBreak
                && logicalBreakBeforeCall(
                    source,
                    i,
                    &logicalOperator,
                    &logicalIndent)
            ) {
                const int gapStart = source->symbolEnd(
                    logicalOperator - 1
                );
                const SpanList before = *out;
                addSingleSpan(
                    source,
                    gapStart,
                    source->symbols().at(logicalOperator).from,
                    "\n" + logicalIndent,
                    out,
                    true
                );
                // Re-parses in pass 1 once the call drops below the operator.
                if (out->size() > before.size()) {
                    any = true;
                    // Sets caller pre-break indicator when provided.
                    if (hadPreBreak) {
                        *hadPreBreak = true;
                    }
                    continue;
                }
            }
        }

        const QByteArray text = layout.layoutList(
            i,
            i,
            close,
            column,
            keepsLines,
            joinCount,
            extraPad
        );
        const int length = (hugsHead ? source->symbols().at(headClose).from
                                     : closeEnd)
            - from;
        // Emits the laid-out argument span whenever output text differs.
        if (source->codeSlice(from, from + length) != text) {
            const SpanList before = *out;
            addSingleSpan(source, from, from + length, text, out, true);
            // Marks pass progress and requests agent regrouping if ungrouped.
            if (out->size() > before.size()) {
                any = true;
                // Notifies agent callers when `layout` fell
                // back to one-per-line.
                if (layout.brokeUngrouped()) {
                    const int wrapMax = wrapMaxAt(source, from);
                    source->request(
                        from,
                        "args-wrap",
                        QString(QLL("the tool put each argument on a line of its own; "
                            "put the arguments that belong together on one "
                            "line, each line within %1 columns")).arg(wrapMax),
                        closeLine - line + 1,
                        wrapMax
                    );
                }
            }
        }
    }
    return any;
}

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
                source->symbolEnd(close))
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
                source->indentOf(line).size())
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
                source->symbolEnd(close + 1))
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

/*!
    ```
    // Before: const QString&name
    // After:  const QString & name
    ```
    Applies `types.refSuffix` and `types.moveSuffix` spacing around `&` and `&&`.
*/
void collectSpaceReferences(
        FormatDocument *source,
        bool regexpOnly,
        QSet<int > *regexpLinesDone,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    source->setPass(0);
    // Evaluates `&` and `&&` declarator tokens across the token stream.
    for (int index = 1; index + 2 < symbolEnd; ++index) {
        const Token kind = source->token(index);
        const Token after = source->token(index + 2);
        // Restricts spacing edits to single-line reference declarators.
        if (kind != AND
            && ! isLogicalOperator(kind)
            || source->token(index + 1) != IDENTIFIER
            || ! isTypeEnd(source->token(index - 1))
            || source->isDirectiveLine(source->symbolLine(index))
            || (after != COMMA
                && after != RPAREN
                && after != EQ
                && after != SEMIC
                && after != LBRACK
                && after != COLON
            )
            || ! isReferenceDeclaration(source, index)
            || ! isSameLineGap(source, index - 1, index)
            || ! isSameLineGap(source, index, index + 1)
        ) {
            continue;
        }
        const int start = source->symbols().at(index).from;
        const int end = source->symbolEnd(index);
        const int line = source->symbolLine(index);
        const FormatFileConfig & fileConfig = source->configAt(start);
        FormatSpacing setting = kind == AND ? fileConfig.refSuffix
                                            : fileConfig.moveSuffix;
        const QVariant resolved = settingValueAt(
            source,
            start,
            QString(kind == AND ? QLL("types.refSuffix")
                                : QLL("types.moveSuffix")),
            QVariant()
        );
        // Overrides static file setting when conditional expression resolves.
        if (resolved.isValid()) {
            setting = FormatFileConfig::toSpacing(
                resolved.toString(),
                QString(kind == AND ? QLL(" ") : QLL("keep-as-is"))
            );
        }
        // Processes regex-based spacing overrides during the first pass only.
        if (regexpOnly) {
            // Skips non-regex settings during the regex-only pass.
            if ( ! setting.isRegExp()) {
                continue;
            }
            QByteArray replacedLine;
            const FormatSpacing res = source->onSetting(
                setting,
                index,
                &replacedLine
            );
            // Marks `line` done and writes full-line replacement when resolved.
            if (res.isNull()) {
                regexpLinesDone->insert(line);
                // Writes line replacement when `onSetting()` returned bytes.
                if ( ! replacedLine.isEmpty()) {
                    addSingleSpan(
                        source,
                        source->lineStart(line),
                        source->lineEnd(line),
                        replacedLine,
                        out
                    );
                }
            }
            continue;
        }
        // Avoids re-editing lines already rewritten by `regexpOnly` pass.
        if (setting.isRegExp()) {
            // Skips lines marked finished during the regex pass.
            if (regexpLinesDone->contains(line)) {
                continue;
            }
        }
        const FormatSpacing spacing = setting.isRegExp()
            ? source->onSetting(setting, index) : setting;
        // Applies the resolved ` " "` + `&` + suffix token spacing.
        if ( ! spacing.isNull()) {
            const int from = source->symbolEnd(index - 1);
            const int to = source->symbols().at(index + 1).from;
            const QByteArray suffix = spacing.keepAsIs
                ? source->codeSlice(end, to) : spacing.text;
            const QByteArray wanted = " " + source->lexem(index) + suffix;
            // Emits span rewrite only when existing whitespace differs.
            if (source->codeSlice(from, to) != wanted) {
                addSingleSpan(source, from, to, wanted, out, true);
            }
        }
    }
}

/*!
    Runs late diagnostics for static objects, ref locals, and flags.
*/
void runLateDiagnostics(
        FormatDocument *source,
        const AstRuleOptions & options)
{
    const int symbolEnd = source->symbols().size();
    // Scans tokens sequentially for each enabled late diagnostic check.
    for (int i = 0; i < symbolEnd; ++i) {
        const int start = source->symbols().at(i).from;
        // Flags local or non-Q_GLOBAL_STATIC static variables and Qt objects.
        if (options.checkStaticVariables
            && i + 2 < symbolEnd
        ) {
            // Checks static object pattern once with structured `break` exits.
            do {
                // Ignores non-`static`, class static members,
                // and directive lines.
                if (source->token(i) != STATIC
                    || source->scopeOf(i) == FormatDocument::ClassScope
                    || source->isDirectiveLine(source->symbolLine(i))
                ) {
                    break;
                }
                const bool inFunction = source->scopeOf(i)
                        == FormatDocument::FunctionScope
                    || source->scopeOf(i) == FormatDocument::BlockScope;
                int k = i + 1;
                // Skips cv-qualifiers between `static` and the variable's type.
                while (source->token(k) == CONST
                    || source->token(k) == VOLATILE
                ) {
                    ++k;
                }
                // Handles non-Qt static variables separately inside functions.
                if (source->token(k) != IDENTIFIER
                    || ! source->lexem(k).startsWith('Q')
                    || source->lexem(k).size() < 2
                    || ! QChar::isUpper(source->lexem(k).at(1))
                ) {
                    // Requests moving function-scope statics out to file scope.
                    if (inFunction && isStaticVariable(source, i)) {
                        const QString message = QString(QLL("move the static mapping out of the function, to file scope "
                            "(an unnamed namespace); a short list to loop task(s) over "
                            "each entry can stay"));
                        // Emits an agent request or plain warning
                        // depending on mode.
                        if (source->agentMode()) {
                            source->request(
                                start,
                                "global-static",
                                message,
                                1,
                                0
                            );
                        } else {
                            // Emits direct lint report in standard mode.
                            source->report(
                                start,
                                "global-static",
                                message
                            );
                        }
                    }
                    break;
                }
                ++k;
                // Skips balanced `<...>` template arguments on `Q*` types.
                if (source->token(k) == LANGLE) {
                    int depth = 0;
                    // Scans forward to matching `>` or `>>`, bailing at `;`.
                    for (; k < symbolEnd; ++k) {
                        const Token token = source->token(k);
                        depth += token == LANGLE
                            ? 1
                            : (token == RANGLE ? -1 : (token == GTGT ? -2 : 0));
                        // Stops once template nesting returns
                        // to zero or hits `;`.
                        if (depth <= 0 || token == SEMIC) {
                            break;
                        }
                    }
                    ++k;
                }
                // Aborts if no variable identifier follows the `Q*` type.
                if (source->token(k) != IDENTIFIER) {
                    break;
                }
                const Token after = source->token(k + 1);
                // Reports `Q_GLOBAL_STATIC` rule for defined static Qt objects.
                if (after == SEMIC
                    || after == EQ
                    || (inFunction
                        && after == LPAREN
                    )
                ) {
                    source->report(
                        start,
                        "global-static",
                        QString(QLL("hold the static object in a Q_GLOBAL_STATIC"))
                    );
                }
            } while (false);
        }
        // Flags mutable non-const local reference variables (`T & r = x`).
        if (options.checkReferenceLocal
            && i > 0
            && i + 2 < symbolEnd
        ) {
            // Evaluates mutable reference pattern once with structured breaks.
            do {
                // Requires `& name =` pattern outside preprocessor directives.
                if (source->token(i) != AND
                    || source->token(i + 1) != IDENTIFIER
                    || source->token(i + 2) != EQ
                    || source->isDirectiveLine(source->symbolLine(i))
                ) {
                    break;
                }
                const FormatFileConfig & config = source->configAt(start);
                const QString fallback =
                    config.byRefVariable == FormatFileConfig::LintIgnore
                    ? QString(QLL("ignore"))
                    : config.byRefVariable == FormatFileConfig::LintError
                        ? QString(QLL("error")) : QString(QLL("warn"));
                const QString value = settingValueAt(
                    source,
                    start,
                    QString(QLL("lint.byRefVariable")),
                    fallback
                ).toString();
                const FormatFileConfig::LintLevel level = FormatFileConfig::lintLevel(
                    value,
                    config
                );
                // Skips check when active config suppresses `byRefVariable`.
                if (level == FormatFileConfig::LintIgnore) {
                    break;
                }
                const FormatDocument::Scope scope = source->scopeOf(i);
                // Limits local-reference lint to function and block scopes.
                if (scope != FormatDocument::FunctionScope
                    && scope != FormatDocument::BlockScope
                ) {
                    break;
                }
                int varStart = i - 1;
                bool isConst = false;
                // Walks backward over the declaration's type
                // and `const` tokens.
                while (varStart >= 0) {
                    const Token token = source->token(varStart);
                    // Skips balanced template arguments attached to the type.
                    if (token == RANGLE || token == GTGT) {
                        int depth = 0;
                        // Scans left until template bracket
                        // depth drops to zero.
                        for (; varStart >= 0; --varStart) {
                            const Token inner = source->token(varStart);
                            depth += inner == RANGLE
                                ? 1
                                : (inner == GTGT ? 2
                                                 : (inner == LANGLE ? -1 : 0));
                            // Stops at the matching `<` opener.
                            if (depth <= 0) {
                                break;
                            }
                        }
                        --varStart;
                        continue;
                    }
                    // Tracks `const` and stops outside valid
                    // declaration type tokens.
                    if (token == CONST) {
                        isConst = true;
                    } else if (token != IDENTIFIER
                        && token != SCOPE
                        && token != STAR
                        && token != VOLATILE
                        && token != AUTO
                        && token != STATIC
                        && ! isBuiltinType(token)
                    ) {
                        // Stops at the preceding delimiter or statement token.
                        break;
                    }
                    --varStart;
                }
                const Token before = varStart >= 0 ? source->token(varStart)
                                                   : SEMIC;
                // Ignores `const &` or patterns not starting a full statement.
                if (isConst
                    || varStart == i - 1
                    || (before != SEMIC
                        && before != LBRACE
                        && before != RBRACE
                    )
                ) {
                    break;
                }
                const int typeFrom = source->symbols().at(varStart + 1).from;
                const QByteArray type = source->text()
                    .mid(typeFrom, source->symbolEnd(i - 1) - typeFrom)
                    .simplified();
                const QString message = QString(QLL("name the local through a pointer, `%1 *%2 = &(...);`, then use "
                    "`*%2`, in place of a non-const reference")).arg(
                        QString::fromUtf8(type),
                        QString::fromUtf8(source->lexem(i + 1))
                    );
                // Emits agent request or warning or error
                // report per active mode.
                if (source->agentMode()) {
                    source->request(
                        start,
                        "reference-local",
                        message,
                        1,
                        0
                    );
                } else {
                    // Reports diagnostic at the configured warn or error level.
                    source->report(
                        start,
                        "reference-local",
                        message,
                        level == FormatFileConfig::LintError
                    );
                }
            } while (false);
        }
        // Flags direct `d_func()` and `q_func()` calls outside declarations.
        if (options.checkPrivateAccess
            && source->token(i) == IDENTIFIER
            && source->token(i + 1) == LPAREN
            && ! source->isDirectiveLine(source->symbolLine(i))
        ) {
            const QByteArray name = source->lexem(i);
            const Token previous = i > 0 ? source->token(i - 1) : NOTOKEN;
            // Reports non-declaration `d_func()`/`q_func()`
            // private access calls.
            if ((name == "d_func"
                    || name == "q_func"
                )
                && ! isTypeEnd(previous)
                && previous != AND
            ) {
                source->report(
                    start,
                    "q-d-macro",
                    QString(QLL("write Q_%1(<Class>) instead of %2()"))
                        .arg(QLatin1Char(name.at(0) == 'd' ? 'D' : 'Q'))
                        .arg(QString::fromLatin1(name))
                );
            }
        }
        // Flags `!x.includes(...)` and `!x.includesLax(...)`
        // negated flag checks.
        if (options.checkExcludedFlags && source->token(i) == NOT) {
            int member = i + 1;
            // Walks through `obj.sub->` member chain following unary `!`.
            while (source->token(member) == IDENTIFIER
                && (source->token(member + 1) == DOT
                    || source->token(member + 1) == ARROW
                )
            ) {
                member += 2;
            }
            // Checks terminal method call names `includes` and `includesLax`.
            if (member > i + 1
                && source->token(member) == IDENTIFIER
                && source->token(member + 1) == LPAREN
            ) {
                const QByteArray name = source->lexem(member);
                // Suggests positive `excludes()` or `excludesLax()` predicates.
                if (name == "includes" || name == "includesLax") {
                    source->report(
                        start,
                        "excludes",
                        QString(
                            QLL("check a cleared flag with %1(), not !%2()")
                        )
                        .arg(name == "includes" ? QLL("excludes") : QLL("excludesLax"))
                        .arg(QString::fromLatin1(name))
                    );
                }
            }
        }
    }
}

/*!
    Walks backward from `token` to find the enclosing `ClassScope` `{` token.
*/
static int enclosingClassBrace(
        const FormatDocument *source,
        int token)
{
    int depth = 0;
    // Scans backward across balanced braces until a `ClassScope` `{` is hit.
    for (int k = token - 1; k >= 0; --k) {
        const Token tok = source->token(k);
        // Tracks nested closing braces while scanning backward
        // toward class head.
        if (tok == RBRACE) {
            ++depth;
        } else if (tok == LBRACE) {
            // Pops nested brace depth or returns the enclosing class `{` token.
            if (depth > 0) {
                --depth;
            } else if (source->braceScope(k) == FormatDocument::ClassScope) {
                // Returns the matching `ClassScope` opening brace token index.
                return k;
            } else {
                // Aborts when hitting a non-class outer brace scope boundary.
                break;
            }
        }
    }
    return -1;
}

/*!
    Returns the expected class-member indent relative to its enclosing `{` line.
*/
static QByteArray classMemberIndent(
        const FormatDocument *source,
        int token)
{
    const int brace = enclosingClassBrace(source, token);
    const int line = source->symbolLine(brace >= 0 ? brace : token);
    return source->indentOf(line) + "    ";
}

/*!
    Extracts the class or struct identifier naming the enclosing class body.
*/
static QByteArray enclosingClassName(
        const FormatDocument *source,
        int token)
{
    const int brace = enclosingClassBrace(source, token);
    // Needs an opening brace with at least one preceding header token.
    if (brace < 1) {
        return QByteArray();
    }
    // Scans backward from `brace` for the class or struct declaration keyword.
    for (int n = brace - 1; n >= 0; --n) {
        const Token t = source->token(n);
        // Scans forward from `class` or `struct` to collect the rightmost name.
        if (t == CLASS || t == STRUCT) {
            QByteArray name;
            // Skips template argument lists and stops at bases or `final`.
            for (int m = n + 1; m < brace; ++m) {
                const Token mt = source->token(m);
                // Jumps past nested `<...>` specialization
                // arguments on `class`.
                if (mt == LANGLE) {
                    const int end = templateClose(source, m, brace);
                    // Advances `m` to the matching closing
                    // angle bracket if found.
                    if (end > m) {
                        m = end;
                        continue;
                    }
                }
                // Stops scanning when reaching base-clause `:` or `final`.
                if (mt == COLON
                    || (mt == IDENTIFIER
                        && (source->lexem(m) == "final"
                            || source->lexem(m) == "Q_DECL_FINAL"
                        )
                    )
                ) {
                    break;
                }
                // Records the last identifier seen before bases or
                // `{` as class name.
                if (mt == IDENTIFIER) {
                    name = source->lexem(m);
                }
            }
            return name;
        }
        // Stops if an unrelated statement delimiter precedes the brace.
        if (t == SEMIC || t == RBRACE || t == LBRACE) {
            break;
        }
    }
    return QByteArray();
}

/*!
    Returns true when `first` begins a compact Qt or macro member line.
*/
static bool isClassMacroMember(
        const FormatDocument *source,
        int first)
{
    const int symbolEnd = source->symbols().size();
    // Guards `first` bounds before reading token metadata.
    if (first < 0 || first >= symbolEnd) {
        return false;
    }
    const Token lead = source->token(first);
    // Recognizes built-in Qt meta-object declaration macros immediately.
    if (lead == Q_OBJECT_TOKEN || lead == Q_GADGET_TOKEN) {
        return true;
    }
    // Rejects tokens other than all-uppercase macro identifiers.
    if (lead != IDENTIFIER || ! isMacroName(source->lexem(first))) {
        return false;
    }
    const int next = first + 1;
    // Treats an uppercase identifier at EOF as a standalone macro line.
    if (next >= symbolEnd) {
        return true;
    }
    const Token nextTok = source->token(next);
    // Accepts standalone or semicolon-terminated macro invocations.
    if (nextTok == SEMIC
        || nextTok == RBRACE
        || source->symbolLine(next) > source->symbolLine(first)
    ) {
        return true;
    }
    // Requires a following `(` when more tokens share the same line.
    if (nextTok != LPAREN) {
        return false;
    }
    const int close = source->match(next);
    // Excludes constructor declarations matching `enclosingClassName()`.
    if (close <= next
        || source->lexem(first) == enclosingClassName(source, first)
    ) {
        return false;
    }
    const int after = close + 1;
    return after >= symbolEnd
        || source->token(after) == SEMIC
        || source->token(after) == RBRACE
        || source->symbolLine(after) > source->symbolEndLine(close);
}

/*!
    Returns true when `first` starts a data member declaration
    instead of a method.
*/
static bool isClassVariableMember(
        const FormatDocument *source,
        int first)
{
    const int symbolEnd = source->symbols().size();
    // Checks bounds of `first` before reading the leading declaration token.
    if (first < 0 || first >= symbolEnd) {
        return false;
    }
    const Token lead = source->token(first);
    // Excludes type definitions, templates, constructors,
    // operators, and macros.
    if (lead == CLASS
        || lead == STRUCT
        || lead == UNION
        || lead == ENUM
        || lead == TYPEDEF
        || lead == USING
        || lead == FRIEND
        || lead == TEMPLATE
        || lead == OPERATOR
        || lead == TILDE
        || lead == VIRTUAL
        || lead == EXPLICIT
        || lead == INLINE
        || lead == Q_OBJECT_TOKEN
        || lead == Q_GADGET_TOKEN
        || lead == RBRACE
    ) {
        return false;
    }
    // Scans forward past templates and function-pointer `(*name)` declarators.
    for (int k = first; k < symbolEnd; ++k) {
        const Token tok = source->token(k);
        // Skips balanced `<...>` template argument lists
        // within the member type.
        if (tok == LANGLE) {
            const int end = templateClose(source, k, symbolEnd);
            // Jumps directly to the closing template token when balanced.
            if (end > k) {
                k = end;
                continue;
            }
        }
        // Allows function-pointer declarators `(*fp)` while rejecting methods.
        if (tok == LPAREN) {
            // Skips parenthesized pointer-to-member or
            // function declarator names.
            if (k + 1 < symbolEnd
                && source->token(k + 1) == STAR
            ) {
                const int match = source->match(k);
                // Advances past the matching `)` before
                // scanning parameter lists.
                if (match > k) {
                    k = match;
                    continue;
                }
            }
            return false;
        }
        // Identifies variable declarators ending or initialized before `(`.
        if (tok == SEMIC
            || tok == EQ
            || tok == LBRACK
            || tok == COMMA
            || tok == COLON
        ) {
            return true;
        }
        // Treats brace initialization as a variable only inside `InitScope`.
        if (tok == LBRACE) {
            return source->braceScope(k) == FormatDocument::InitScope;
        }
        // Stops safely when reaching the closing brace of the class body.
        if (tok == RBRACE) {
            return false;
        }
    }
    return false;
}

// ```
// // Before:
// public: void f();
// // After:
// public:
//
//     void f();
// ```
//
// ```
// // Before:
// a = 1; b = 2;
// // After:
// a = 1;
// b = 2;
// ```
// Splits same-line statements and normalizes access-specifier blank lines.
void collectSplitStatements(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    // Scans all tokens for access labels or same-line semicolon splits.
    for (int index = 0; index + 1 < symbolEnd; ++index) {
        // Formats spacing and line breaks right after class access specifiers.
        if (source->isAccessLabel(index)) {
            const int line = source->symbolLine(index);
            const int next = index + 1;
            const Token nextTok = source->token(next);
            const bool nextIsAccess = next + 1 < symbolEnd
                && source->isAccessLabel(next + 1);
            // Leaves directives, empty sections before `}`,
            // and adjacent labels.
            if (source->isDirectiveLine(line)
                || nextTok == RBRACE
                || nextIsAccess
            ) {
                continue;
            }
            const bool isCompactMember = isClassVariableMember(
                source,
                next)
                || isClassMacroMember(source, next);
            const int end = source->symbolEnd(index);
            const int nextFrom = source->symbols().at(next).from;
            const int lineEndOff = source->lineEnd(line);
            const QByteArray eol =
                source->text().mid(lineEndOff - 1, 1) == "\r"
                ? QByteArray("\r\n") : QByteArray("\n");
            const int nextLine = source->symbolLine(next);
            // Breaks members sharing the access label line or
            // adjusts blank lines.
            if (nextLine == line) {
                // Moves the following member down when separated
                // only by inline gap.
                if (isSameLineGap(source, index, next)) {
                    const QByteArray gap = (isCompactMember ? eol : eol + eol)
                        + classMemberIndent(source, index);
                    addSingleSpan(source, end, nextFrom, gap, out, true);
                }
            } else if ( ! source->hasCommentBetween(end, nextFrom)) {
                // Normalizes empty lines between access labels and
                // un-commented members.
                bool hasDirective = false;
                // Checks intermediate lines so preprocessor
                // gaps stay untouched.
                for (int l = line + 1; l < nextLine && ! hasDirective; ++l) {
                    hasDirective = source->isDirectiveLine(l);
                }
                // Rewrites the blank gap when no directive sits between
                // `line` and `nextLine`.
                if ( ! hasDirective) {
                    const int emptyLines = nextLine - line - 1;
                    int wantedEmpty = emptyLines;
                    // Uses one blank line before methods and zero
                    // before data members.
                    if ( ! isCompactMember) {
                        wantedEmpty = 1;
                    } else if (codeTargetAnyAt(source, end)) {
                        // Collapses extra blank lines above
                        // variable or macro members.
                        wantedEmpty = 0;
                    } else if (emptyLines > 1) {
                        // Caps extra blank lines at one in
                        // partially targeted blocks.
                        wantedEmpty = 1;
                    }
                    // Emits a whitespace rewrite when actual empty
                    // line count differs.
                    if (wantedEmpty != emptyLines) {
                        const int fromOff = contentEnd(source, line);
                        const int toOff = source->lineStart(nextLine);
                        const QByteArray gap = wantedEmpty == 1 ? eol + eol
                                                                : eol;
                        addSingleSpan(
                            source,
                            fromOff,
                            toOff,
                            gap,
                            out,
                            true
                        );
                    }
                }
            }
            continue;
        }
        // Only considers semicolon tokens when splitting same-line statements.
        if (source->token(index) != SEMIC) {
            continue;
        }
        const int line = source->symbolLine(index);
        const int first = source->firstSymbolOfLine(line);
        const int last = source->lastSymbolOfLine(line);
        bool eligible = first >= 0
            && last > index
            && ! source->isDirectiveLine(line)
            && source->token(first) != CASE
            && source->token(first) != DEFAULT;
        // Excludes enum bodies and brace initializer lists from
        // statement splitting.
        if (eligible) {
            const FormatDocument::Scope scope = source->scopeOf(first);
            eligible = scope != FormatDocument::EnumScope
                && scope != FormatDocument::InitScope;
        }
        // Keeps single-line braced blocks untouched when splitting statements.
        for (int token = first; token <= last && eligible; ++token) {
            const Token kind = source->token(token);
            // Marks the line ineligible once `{` or `}`
            // appears on the same line.
            if (kind == LBRACE || kind == RBRACE) {
                eligible = false;
            }
        }
        // Rejects semicolons inside `(...)`, such as `for (a; b; c)` headers.
        for (int token = first; token < index && eligible; ++token) {
            // Skips over any complete `(...)` span preceding `index`.
            if (source->token(token) == LPAREN) {
                const int close = source->match(token);
                // Rejects when `index` falls inside `( ... )`;
                // else advances past `)`.
                if (close >= index) {
                    eligible = false;
                } else if (close > token) {
                    // Advances `token` past the balanced closing parenthesis.
                    token = close;
                }
            }
        }
        // Splits the statement after `;` onto its own line
        // with matching indent.
        if (eligible) {
            const int end = source->symbolEnd(index);
            const int next = source->symbols().at(index + 1).from;
            // Only inserts a newline across clean whitespace
            // gaps between tokens.
            if (isSameLineGap(source, index, index + 1)) {
                addSingleSpan(
                    source,
                    end,
                    next,
                    "\n" + source->indentOf(line),
                    out,
                    true
                );
            }
        }
    }
}

struct LineShiftRecord
{
    int index;
    int column;
    int delta;
};

/*!
    Tells whether the `:` at @a colon of @a source ends a `case` or `default`
    label on its line.
*/
static bool isCaseLabelColon(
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
static bool isAccessLabelLine(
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
        const QHash<int, QByteArray > *indentOverrides = Q_NULLPTR)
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

// ```
// // Before: int C::f() { return member + this->other; }
// // After:  int C::f() { return this->member + this->other; }
// ```
// Adds or strips `this->` on member accesses and records indent shifts.
void collectQualifyMembers(
        const FormatDocument *source,
        SpanList *out,
        QHash<int, int > *pendingLineShift)
{
    const int symbolEnd = source->symbols().size();
    FormatScopeConditions conditions(source);
    // Keeps each body's local names, which its own members ask about again.
    QHash<int, QSet<QByteArray > > shadowedCache;
    // Evaluates every identifier token outside preprocessor directives.
    for (int index = 0; index < symbolEnd; ++index) {
        // Skips non-identifiers and tokens on preprocessor directive lines.
        if (source->token(index) != IDENTIFIER
            || source->isDirectiveLine(source->symbolLine(index))
        ) {
            continue;
        }
        const FormatMemberScope scope = conditions.scopeOf(index);
        // Restricts qualification to valid non-static member function bodies.
        if (scope.body < 0
            || scope.params < 0
            || scope.memberToken < 0
            || scope.className.isEmpty()
            || scope.isStatic
            || scope.members.statics.contains(source->lexem(scope.memberToken))
            || ( ! scope.members.names.contains(source->lexem(index))
                && ! scope.baseMembers.contains(source->lexem(index))
            )
            || scope.members.statics.contains(source->lexem(index))
            || insideUncapturedLambda(source, scope.body, index)
        ) {
            continue;
        }
        const int closing = source->match(scope.body);
        QSet<QByteArray > shadowed;
        const QHash<int, QSet<QByteArray > >::const_iterator knownShadows =
            shadowedCache.constFind(scope.body);
        // Collects the body's local names on its first
        // member, then reuses them.
        if (knownShadows == shadowedCache.constEnd()) {
            shadowed = declaredLocalNames(
                source,
                scope.params + 1,
                source->match(scope.params)
            );
            shadowed.unite(
                declaredLocalNames(source, scope.body + 1, closing)
            );
            shadowedCache.insert(scope.body, shadowed);
        } else {
            shadowed = *knownShadows;
        }
        const Token before = index > 0 ? source->token(index - 1) : NOTOKEN;
        const Token after = source->token(index + 1);
        const bool hasThis = index >= 2
            && before == ARROW
            && source->token(index - 2) == THIS;
        const bool accessible = ! shadowed.contains(source->lexem(index))
            && (hasThis
                || (before != DOT
                    && before != ARROW
                    && before != SCOPE
                    && before != TILDE
                    && before != GOTO
                )
            )
            && after != SCOPE
            && ! (after == COLON && before == SEMIC)
            && ! isMacroArgument(source, index);
        // Ignores tokens outside the method body, shadowed
        // locals, or qualifiers.
        if (closing <= index || ! accessible) {
            continue;
        }
        const int start = source->symbols().at(index).from;
        const bool wanted = conditions.holds(
            QString(QLL("relations.thisMode")),
            source->configAt(start).thisMode,
            index
        );
        // Updates `this->` presence whenever active policy disagrees with code.
        if (wanted != hasThis) {
            const int from = source->symbols()
                .at(hasThis ? index - 2 : index)
                .from;
            const int line = source->symbolLine(index);
            const int column = from - source->lineStart(line);
            const int length = hasThis ? start - from : 0;
            const QByteArray inserted = wanted ? QByteArray("this->")
                                               : QByteArray();
            // Avoids removing `this->` across a protected trailing comment.
            if (length > 0
                && source->hasProtectedCommentBetween(from, from + length)
            ) {
                continue;
            }
            const SpanList beforeSize = *out;
            addSingleSpan(
                source,
                from,
                from + length,
                inserted,
                out,
                length > 0
            );
            // Propagates column growth or shrinkage to aligned continuations.
            if (out->size() > beforeSize.size()) {
                QList<LineShiftRecord > growths;
                LineShiftRecord rec;
                rec.index = index;
                rec.column = column;
                rec.delta = inserted.size() - length;
                growths << rec;
                recordShiftContinuations(
                    source,
                    growths,
                    pendingLineShift
                );
            }
        }
    }
}

/*!
    Gives every statement line under `[Structure] target = any` the padding
    its recorded level asks for, before the rules that wrap the content use
    the line's indent as their base.
*/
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
        const bool access = isAccessLabelLine(source, index);
        const bool skips = ! startsStatement
            || source->groupDepth(index) > 0
            || source->scopeOf(index) == FormatDocument::InitScope
            || source->isDirectiveLine(line)
            || isLeadingOperator(lead)
            || lead == RBRACE
            || lead == RPAREN
            || lead == RBRACK
            || lead == DOT
            || lead == ARROW
            || lead == QUESTION
            || lead == COLON
            || lead == COMMA;
        if (skips) {
            continue;
        }
        const int from = source->symbols().at(index).from;
        if ( ! codeTargetAnyAt(source, from)) {
            continue;
        }
        const QByteArray proper = source->configAt(
            from
        ).padding.repeated(qMax(0, source->paddingLevel(index)));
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
        SpanList *out)
{
    QHash<int, QByteArray > indentOverrides;
    const auto lineIndent = [&](int line) -> QByteArray {
        return indentOverrides.contains(line) ? indentOverrides.value(line)
                                              : source->indentOf(line);
    };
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
            const bool access = isAccessLabelLine(source, index);
            const bool skips = ! startsStatement
                || source->groupDepth(index) > 0
                || source->scopeOf(index) == FormatDocument::InitScope
                || source->isDirectiveLine(line)
                || isLeadingOperator(lead)
                || lead == RBRACE
                || lead == RPAREN
                || lead == RBRACK
                || lead == DOT
                || lead == ARROW
                || lead == QUESTION
                || lead == COLON
                || lead == COMMA;
            if ( ! skips) {
                const int from = source->symbols().at(index).from;
                if (codeTargetAnyAt(source, from)) {
                    const QByteArray proper = source->configAt(
                        from
                    ).padding.repeated(qMax(
                        0,
                        source->paddingLevel(index)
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
                    int lastClose = first;
                    const bool eligible = closingBracketIndent(
                        source,
                        first,
                        &closingIndent,
                        &lastClose
                    );
                    const int open = source->match(lastClose);
                    if ( ! eligible
                        || open < 0
                        || source->symbolLine(open) >= line
                    ) {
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
                        const int width = lineIndent(l).size();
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
                        source->symbols().at(first).from)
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
                const QByteArray baseIndent = lineIndent(base);
                QByteArray indent = baseIndent
                    + continuationPad(0, isOperand ? 2 : 1);
                // Steps past the wrapped argument's indent as a sub-level.
                if (argumentLine > base) {
                    const QByteArray argumentIndent = lineIndent(argumentLine);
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
                    nestedTernaryGroup = end > close + 1 && findTernary(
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
                const bool logicalGroup = logicalAfter && (baseLead < 0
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
                    indent = baseIndent + continuationPad(0, steps);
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
                            &earlierKeeps)
                            != group
                        || earlierBase != base
                    ) {
                        continue;
                    }
                    const int earlierRank = leadRank(source->token(lead));
                    const QByteArray earlierIndent = lineIndent(earlier);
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
                            &outerColon)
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
                                &nc)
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
                        indent = lineIndent(headLine)
                            + continuationPad(0, depth);
                    }
                }
                if (closingLine) {
                    indent = closingIndent;
                }
                const QByteArray current = lineIndent(line);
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
                        const QByteArray oc = lineIndent(other);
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
            FormatScopeConditions conditions(source);
            // Skips bodies where active `structure.bodyBraces`
            // disables expansion.
            if ( ! conditions.holds(
                QString(QLL("structure.bodyBraces")),
                source->configAt(source->symbols().at(open).from).bodyBraces,
                open
            )) {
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

/*!
    ```
    // Before: !flag &&!!flag
    // After:  ! flag && ! ! flag
    ```
    Inserts spaces around `!` logical-not operators when missing.
*/
void collectNotSpace(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    // Visits every token outside directives and `operator!` declarations.
    for (int index = 0; index < symbolEnd; ++index) {
        // Skips non-`!` tokens, directive lines, and overloaded `operator!`.
        if (source->token(index) != NOT
            || source->isDirectiveLine(source->symbolLine(index))
            || (index > 0
                && source->token(index - 1) == OPERATOR
            )
        ) {
            continue;
        }
        const int notStart = source->symbols().at(index).from;
        const int notEnd = source->symbolEnd(index);
        const int before = index > 0 ? source->symbolEnd(index - 1) : 0;
        const int after = index + 1 < symbolEnd
            ? source->symbols().at(index + 1).from : notEnd;
        // Ensures a space before the first `!` in a unary `!` sequence.
        if (index == 0 || source->token(index - 1) != NOT) {
            // Adds a leading space when no whitespace precedes `notStart`.
            if (notStart > 0
                && source->codeSlice(before, notStart).isEmpty()
            ) {
                addSingleSpan(source, before, notStart, " ", out, true);
            }
        }
        // Ensures a space after `!` unless immediately followed by another `!`.
        if (index + 1 < symbolEnd
            && source->token(index + 1) != NOT
        ) {
            // Inserts a trailing space when `after` directly abuts `notEnd`.
            if (source->codeSlice(notEnd, after).isEmpty()) {
                addSingleSpan(source, notEnd, after, " ", out, true);
            }
        }
    }
}

/*!
    ```
    // Before: } // foo
    // After:  } // Namespace `Foo`.
    ```
    Collects trailing namespace-closing comments across top-level declarations.
*/
void collectNamespaceLabels(
        const FormatDocument *source,
        const AstNode *root,
        AstTransformState *state)
{
    const int symbolEnd = source->symbols().size();
    // Stops recursion when the AST subtree pointer `root` is null.
    if ( ! root) {
        return;
    }
    // Scans direct child declarations looking for `NamespaceDecl` blocks.
    const int childrenCount = root->children.size();
    for (int i = 0; i < childrenCount; ++i) {
        const AstNode *child = root->children.at(i);
        // Updates the closing-brace label for each namespace declaration.
        if (child->kind == AstNode::NamespaceDecl) {
            const int open = child->openToken;
            const int close = child->closeToken;
            // Processes only valid brace pairs outside preprocessor spans.
            if (open >= 0
                && close > open
                && ! source->spansDirective(
                    source->symbols().at(open).from,
                    source->symbolEnd(close))
            ) {
                const int closeLine = source->symbolLine(close);
                const bool hasNext = close + 1 < symbolEnd
                    && source->symbolLine(close + 1) == closeLine;
                // Skips lines with following code or read-only closing braces.
                if ( ! hasNext
                    && source->isSpanEditable(source->symbolEnd(close), 0)
                ) {
                    const int from = source->symbolEnd(close);
                    const int to = source->lineEnd(closeLine);
                    const QByteArray rest = source->text().mid(
                        from,
                        to - from
                    );
                    const QByteArray comment = rest.trimmed();
                    // Updates only blank tails or existing `//` line comments.
                    if (comment.isEmpty() || comment.startsWith("//")) {
                        const QByteArray name = child->name;
                        const int scope = name.lastIndexOf("::");
                        const QByteArray lastName = scope < 0
                            ? name : name.mid(scope + 2);
                        const QByteArray above = closeLine > 1
                            ? source->lineText(closeLine - 1).trimmed()
                            : QByteArray();
                        const bool namesAfter = ! comment.isEmpty()
                            && ! isNamespaceLabel(comment)
                            && commentNamesNamespace(comment, lastName);
                        const bool namesAbove = comment.isEmpty()
                            && source->firstSymbolOfLine(closeLine) == close
                            && above.startsWith("//")
                            && commentNamesNamespace(above, lastName);
                        // Preserves custom comments that
                        // already name `lastName`.
                        if (name.isEmpty()
                            || ( ! namesAfter
                                && ! namesAbove
                            )
                        ) {
                            QByteArray wanted;
                            // Formats `// Namespace <name>.` for named scopes.
                            if ( ! name.isEmpty()) {
                                wanted = " // Namespace `" + name + "`.";
                            } else if ( ! comment.isEmpty()) {
                                // Keeps existing comments on anonymous braces.
                                wanted = " " + comment;
                            }
                            // Records a label rewrite when `rest` differs.
                            if (rest != wanted) {
                                state->namespaceLabels.insert(
                                    child,
                                    wanted
                                );
                                state->namespaceLabelReplaceEnd.insert(
                                    child,
                                    to
                                );
                            }
                        }
                    }
                }
            }
            // Recurses into nested namespace declarations inside `child->body`.
            if (child->body) {
                collectNamespaceLabels(source, child->body, state);
            }
        }
    }
}

} // namespace

/*!
    @class AstTransforms
    @internal

    Applies structural AST transforms (`needsBraces`, verbatim selection flags,
    and namespace labels) and collects multi-rule diagnostics and formatting
    overrides before lowering into the output layout IR.
*/
void AstTransforms::apply(
        AstNode *root,
        QVector<AstComment * > *comments,
        const QByteArray & source,
        const Symbols & symbols,
        const QVector<QPair<int, int > > & disabledRanges,
        const QVector<QPair<int, int > > & lineRanges,
        const QVector<int > & lineStarts,
        const Options & options)
{
    transformNodeBasic(
        root,
        comments,
        source,
        symbols,
        disabledRanges,
        lineRanges,
        lineStarts,
        options
    );
}

/*!
    Runs all enabled code diagnostics and formatting transforms over
    @a document and its syntax tree @a root according to @a options, returning
    the resulting transform state for `AstPrinter::buildDoc`.
*/
AstTransformState AstTransforms::runDiagnosticsAndTransforms(
        FormatDocument *document,
        AstNode *root,
        const Options & options)
{
    AstTransformState state;
    // Returns an empty transform state when no valid document is supplied.
    if ( ! document) {
        return state;
    }

    TransformContext ctx(document);

    // Phase 0: base padding of statement lines before any wrapping rule.
    if (options.indentContinuations) {
        SpanList baseIndentSpans;
        collectStatementIndents(ctx.doc, &baseIndentSpans);
        ctx.commitPhase(baseIndentSpans, true);
    }

    // Phase 1a: expression line joining, relative includes,
    // operator-first, moc macro.
    if (options.joinExpressions
        || options.adjustIncludes
        || options.moveOperators
        || options.joinMembers
        || options.fixMocMacro
    ) {
        // Joins multi-line expressions before moving operators or members.
        if (options.joinExpressions) {
            SpanList joinSpans;
            collectLineJoin(ctx.doc, &joinSpans);
            ctx.commitPhase(joinSpans, true);
        }
        SpanList phase1aSpans;
        // Normalizes local include quotes and `Q_MOC_RUN` spellings.
        if (options.adjustIncludes || options.fixMocMacro) {
            collectRelativeIncludesAndMoc(
                ctx.doc,
                options.adjustIncludes,
                options.fixMocMacro,
                &phase1aSpans
            );
        }
        // Moves trailing operators and member accessors onto continuations.
        if (options.moveOperators || options.joinMembers) {
            collectMoveOperators(
                ctx.doc,
                options.moveOperators,
                options.joinMembers,
                &phase1aSpans
            );
        }
        ctx.commitPhase(phase1aSpans, true);
    }

    // Phase 1b: configured type and macro call replacements (`replace-types`).
    if (options.replaceTypes) {
        SpanList typeSpans;
        collectReplaceTypes(ctx.doc, &typeSpans);
        ctx.commitPhase(typeSpans, true);
    }

    // Phase 1c: template closers, early diagnostics, super typedefs,
    // namespaces, inline keywords, initializer-list leads, and
    // control-flow braces.
    if (options.spaceTemplateClosers) {
        SpanList tplSpans;
        collectTemplateCloseSpace(ctx.doc, &tplSpans);
        ctx.commitPhase(tplSpans, true);
    }

    // Runs early structural lint checks when any early rule is enabled.
    if (options.checkMemberInitializers
        || options.checkLambdas
        || options.checkConstOverloads
        || options.checkGuardedGetters
        || options.checkCodeShapes
    ) {
        runEarlyDiagnostics(ctx.doc, options);
    }

    // Adds `typedef ... super;` declarations and replaces base qualifiers.
    if (options.manageSuper) {
        SpanList typedefSpans;
        collectSuperTypedefs(ctx.doc, &typedefSpans);
        ctx.commitPhase(typedefSpans, true);

        SpanList refSpans;
        collectSuperReferences(ctx.doc, &refSpans);
        ctx.commitPhase(refSpans, true);
    }

    // Formats namespace braces and normalizes `inline` method placement.
    if (options.formatNamespaces || options.inlineMethods) {
        SpanList structSpans;
        // Rewrites single-line or misaligned namespace brace layouts.
        if (options.formatNamespaces) {
            collectNamespaceBraces(ctx.doc, &structSpans);
        }
        // Adds missing `inline` keywords or moves misplaced ones.
        if (options.inlineMethods) {
            collectInlineKeywords(ctx.doc, &structSpans);
        }
        ctx.commitPhase(structSpans, true);
    }

    // Moves and aligns constructor member initializer list delimiters.
    if (options.leadInitializers) {
        SpanList initMoveSpans;
        collectLeadInitializers(ctx.doc, false, &initMoveSpans);
        ctx.commitPhase(initMoveSpans, true);

        SpanList initAlignSpans;
        collectLeadInitializers(ctx.doc, true, &initAlignSpans);
        ctx.commitPhase(initAlignSpans, true);
    }

    // Expands inline bodies, adds missing braces, and joins `else` branches.
    if (options.braceControls) {
        SpanList inlineExpandSpans;
        collectControlBraces(ctx.doc, true, false, &inlineExpandSpans);
        ctx.commitPhase(inlineExpandSpans, true);

        SpanList controlBraceSpans;
        collectControlBraces(ctx.doc, false, false, &controlBraceSpans);
        ctx.commitPhase(controlBraceSpans, true);

        SpanList elseJoinSpans;
        collectControlBraces(ctx.doc, false, true, &elseJoinSpans);
        ctx.commitPhase(elseJoinSpans, true);
    }

    // Phase 2: wrapping operators outside argument lists when enabled.
    if (options.wrapOperators) {
        SpanList opWrapSpans;
        collectWrapOperators(ctx.doc, &opWrapSpans);
        ctx.commitPhase(opWrapSpans, true);
    }
    // Wraps multi-branch ternary expressions when enabled in options.
    if (options.wrapTernaries) {
        SpanList ternSpans;
        collectWrapTernaries(ctx.doc, &ternSpans);
        ctx.commitPhase(ternSpans, true);
    }
    // Formats Qt `connect()` invocations when layout connections are active.
    if (options.layoutConnections) {
        SpanList connSpans;
        collectConnectLayout(ctx.doc, &connSpans);
        ctx.commitPhase(connSpans, true);
    }
    // Wraps overflowing function parameter lists onto continuation lines.
    if (options.wrapParameters) {
        SpanList paramSpans;
        collectWrapParameters(ctx.doc, &paramSpans);
        ctx.commitPhase(paramSpans, true);
    }
    // Wraps boolean conditions onto operator-leading continuation lines.
    if (options.wrapConditions) {
        SpanList condSpans;
        collectWrapConditions(ctx.doc, &condSpans);
        ctx.commitPhase(condSpans, true);
    }
    // Iteratively wraps call arguments up to four passes until settled.
    if (options.wrapArguments) {
        // Repeats wrapping until a pass yields no accepted
        // non-overlapping spans.
        for (int argPass = 0; argPass < 4; ++argPass) {
            SpanList argSpans;
            bool hadPreBreak = false;
            collectWrapArgumentsPass(
                ctx.doc,
                argPass == 0,
                &argSpans,
                &hadPreBreak
            );
            // Stops early once the pass produces zero effective edits.
            if ( ! ctx.commitPhase(argSpans, true)) {
                break;
            }
            Q_UNUSED(hadPreBreak);
        }
    }
    // Re-runs operator and member moves across lines created by wrapping.
    if (options.moveOperators || options.joinMembers) {
        SpanList postWrapMoveSpans;
        collectMoveOperators(
            ctx.doc,
            options.moveOperators,
            options.joinMembers,
            &postWrapMoveSpans
        );
        ctx.commitPhase(postWrapMoveSpans, true);
    }

    // Phase 3: fine spacing, late diagnostics, one-statement, outline-this,
    // continuation indent, body braces, not-space, and namespace labels.
    if (options.closeConditions) {
        SpanList closeSpans;
        collectCloseConditions(ctx.doc, &closeSpans);
        ctx.commitPhase(closeSpans, true);
    }
    // Adjusts `*`, `&`, and `QRegularExpression` parameter spacing rules.
    if (options.spaceReferences) {
        QSet<int > regexpLinesDone;
        SpanList regexpSpans;
        collectSpaceReferences(
            ctx.doc,
            true,
            &regexpLinesDone,
            &regexpSpans
        );
        ctx.commitPhase(regexpSpans, true);

        SpanList refSpans;
        collectSpaceReferences(
            ctx.doc,
            false,
            &regexpLinesDone,
            &refSpans
        );
        ctx.commitPhase(refSpans, true);
    }

    // Runs late static-variable, ref-local, private-access, and flag checks.
    if (options.checkStaticVariables
        || options.checkReferenceLocal
        || options.checkPrivateAccess
        || options.checkExcludedFlags
    ) {
        runLateDiagnostics(ctx.doc, options);
    }

    // Splits multi-statement lines and normalizes access-specifier gaps.
    if (options.splitStatements) {
        SpanList splitSpans;
        collectSplitStatements(ctx.doc, &splitSpans);
        ctx.commitPhase(splitSpans, true);
    }

    // Builds the final AST once if an earlier phase materialized a new buffer.
    if (ctx.ownedDoc) {
        state.ownedDocument = ctx.ownedDoc;
        state.finalDocument = ctx.ownedDoc.data();
        state.ownedArena.reset(new AstArena);
        const AstParseResult rebuilt = state.finalDocument->buildAst(
            state.ownedArena.data()
        );
        state.finalRoot = rebuilt.root;
    } else {
        state.finalDocument = document;
        state.finalRoot = root;
    }

    QHash<int, int > pendingLineShift;
    SpanList finalSpans;
    // Qualifies or strips `this->` on accessible member references.
    if (options.qualifyMembers) {
        collectQualifyMembers(
            state.finalDocument,
            &finalSpans,
            &pendingLineShift
        );
    }
    // Indents continuations and expands inline function or class bodies.
    if (options.indentContinuations
        || options.expandBodies
        || ! pendingLineShift.isEmpty()
    ) {
        collectContinuationIndentAndExpandBodies(
            state.finalDocument,
            options.indentContinuations,
            options.expandBodies,
            pendingLineShift,
            &finalSpans
        );
    }
    // Ensures spaces around unary `!` operators before collecting spans.
    if (options.spaceLogicalNot) {
        collectNotSpace(state.finalDocument, &finalSpans);
    }
    state.spanRewrites = filterNonOverlapping(
        state.finalDocument,
        finalSpans
    );

    // Collects trailing namespace-closing comments onto `state`.
    if (options.formatNamespaces || options.labelNamespaces) {
        collectNamespaceLabels(
            state.finalDocument,
            state.finalRoot,
            &state
        );
    }

    // Computes final line ranges, issues, and requests back onto `document`.
    state.finalLineRanges = ctx.lineRanges;
    QList<FormatIssue > finalIssues = state.finalDocument->issues();
    QList<FormatIssue > finalRequests = state.finalDocument->requests();
    // Shifts line ranges and reported issues if final spans change line counts.
    if ( ! state.spanRewrites.isEmpty()) {
        shiftRangesAndIssues(
            state.finalDocument,
            state.spanRewrites,
            &state.finalLineRanges,
            &finalIssues,
            &finalRequests
        );
    }
    document->setLineRanges(state.finalLineRanges);
    document->setIssues(finalIssues);
    document->setRequests(finalRequests);
    return state;
}
