// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./ast-transforms.h"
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
        bool restoreComments)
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
            node->endOffset
        )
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
            new FormatDocument(
                nextText,
                doc->path(),
                doc->includePaths(),
                doc->formatConfig().snapshots
            ));
    nextDoc->setFormatConfig(doc->formatConfig());
    nextDoc->setAgentMode(doc->agentMode());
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

} // namespace

/*!
    Orders @a edits and keeps the non-overlapping changes to @a document.
*/
QVector<AstTransformState::SpanRewrite > AstTransforms::filterSourceEdits(
        const FormatDocument *document,
        const QVector<AstTransformState::SpanRewrite > &edits)
{
    return filterNonOverlapping(document, edits);
}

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
    QSet<QByteArray > stringIndentedLines;

    // Phase 0a: splits string literals at their newline escapes before
    // any layout rule sees the lines the split literals make.
    if (options.anyCodeRule()) {
        SpanList stringSpans;
        collectWrapStringLines(ctx.doc, &stringSpans);
        ctx.commitPhase(stringSpans, true);
        if (options.indentContinuations) {
            SpanList stringIndentSpans;
            collectStringContinuationIndents(
                ctx.doc,
                &stringIndentedLines,
                &stringIndentSpans
            );
            ctx.commitPhase(stringIndentSpans, true);
        }
    }

    // Phase 0: base padding of statement lines before any wrapping rule.
    if (options.indentContinuations) {
        SpanList baseIndentSpans;
        collectStatementIndents(ctx.doc, &baseIndentSpans);
        ctx.commitPhase(baseIndentSpans, true);
    }

    // Qualifies members before measuring expressions for wrapping.
    if (options.qualifyMembers) {
        SpanList qualifySpans;
        QHash<int, int > lineShifts;
        collectQualifyMembers(ctx.doc, &qualifySpans, &lineShifts);
        if ( ! lineShifts.isEmpty()) {
            collectContinuationIndentAndExpandBodies(
                ctx.doc, false, false, lineShifts,
                stringIndentedLines, &qualifySpans
            );
        }
        ctx.commitPhase(qualifySpans, true);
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
    if (options.spaceTemplateClosers
        && (ctx.doc->config().typeArgSpace
            || ctx.doc->isConfigInlined(QString(QLL("structure.typeArgSpace"))))
    ) {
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

    // Expands bodies after wrapping, before splitting their statements.
    if (options.expandBodies) {
        SpanList bodySpans;
        collectContinuationIndentAndExpandBodies(
            ctx.doc, false, true, QHash<int, int >(),
            stringIndentedLines, &bodySpans
        );
        ctx.commitPhase(bodySpans, true);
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

    SpanList finalSpans;
    // Indents continuations after the layout rules have wrapped them.
    if (options.indentContinuations) {
        collectContinuationIndentAndExpandBodies(
            state.finalDocument,
            true,
            false,
            QHash<int, int >(),
            stringIndentedLines,
            &finalSpans
        );
    }
    // The line-join rule normalizes control keyword spacing under target any.
    if (options.joinExpressions) {
        collectControlKeywordSpaces(state.finalDocument, &finalSpans);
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
