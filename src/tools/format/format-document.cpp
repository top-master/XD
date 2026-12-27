// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./format-document.h"
#include "./format-project-paths.h"
#include "./parser/code-helpers.h"
#include "./parser/comment-helpers.h"
#include "./parser/condition-context.h"
#include "./parser/layout-helpers.h"
#include "./parser/scope-conditions.h"
#include "./parser/class-helpers.h"
#include "./parser/preprocessor.h"

#include "./lexer/format-lexer.h"

#include "config-cache.h"
#include "config-condition.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMap>
#include <QtCore/QRegularExpression>
#include <algorithm>

/*!
    @class FormatDocument
    @internal

    Holds one file under formatting as text plus its lexed tokens, and
    queues the edits and issues that the formatting rules find.

    The tokens come from FormatLexer::tokenize(), which keeps every token's
    offset into the text and emits comments as tokens too; hence the document
    lists comments() directly without external preprocessor state.
*/

/*!
    Builds the document of @a text, the content of the file at @a path (which
    rules that look at the file's folder use, and which may be empty).
*/
FormatDocument::FormatDocument(
        const QByteArray & text,
        const QString & path,
        const QStringList & includePaths,
        const QHash<QString, QString > & snapshots)
    : m_text(text), m_path(path), m_language(FormatLanguage::Cpp)
    , m_inlineConfigured(false), m_pass(0), m_agentMode(false)
    , m_commentChanged(false), m_includePaths(includePaths)
    , m_knownMacros(path, includePaths, snapshots)
    , m_knownMacrosFull(path, includePaths, snapshots)
    , m_codeNamesBuilt(false), m_lineHint(-1)
{
    this->analyze();
}

/*!
    Sets @a paths as the folders that `#include` searches beyond the
    document's own folder, then analyzes the document again so the macros
    it finds there classify braces anew.
*/
void FormatDocument::setIncludePaths(const QStringList & paths)
{
    if (this->m_includePaths == paths) {
        return;
    }
    this->m_includePaths = paths;
    m_knownMacros.reset(m_text, paths, false);
    m_knownMacrosFull.reset(m_text, paths, true);
    this->analyzeScopes();
}

namespace {

/*!
    Builds how many entries of @a ranges, ordered by their first member,
    start at or before @a offset; the last of them is the one that may hold
    @a offset.
*/
template <typename T >
int startsUpTo(
        const QVector<QPair<int, T > > & ranges,
        int offset)
{
    int low = 0;
    int high = ranges.size();
    // Binary-searches `ranges` for the first entry starting past `offset`.
    while (low < high) {
        const int middle = low + (high - low) / 2;
        // Advances `low` when `middle` starts at or before `offset`.
        if (ranges.at(middle).first <= offset) {
            low = middle + 1;
        } else {
            // Shrinks `high` when `middle` starts strictly after `offset`.
            high = middle;
        }
    }
    return low;
}

} // namespace

/*!
    Returns the settings active at @a offset in the document.
*/
const FormatFileConfig &FormatDocument::configAt(int offset) const
{
    const int low = startsUpTo(m_fileConfigRegions, offset);
    return low > 0 ? m_fileConfigRegions.at(low - 1).second : m_fileConfig;
}

/*!
    Tells whether an inline directive changes @a key or may change an
    expression that it depends on.
*/
bool FormatDocument::isConfigInlined(const QString &key) const
{
    if (m_fileConfigRegions.isEmpty()) {
        return false;
    }
    const QString name = key.toLower();
    const bool expression = m_fileConfig.hasExpression(name);
    const Config::Settings &base = m_fileConfig.settings;
    const QRef<const Config::Schema > schema = FormatFileConfig::schema();
    const QString baseValue = base.value(*schema, name);
    const int count = m_fileConfigRegions.size();
    for (int i = 0; i < count; ++i) {
        const Config::Settings &settings = m_fileConfigRegions.at(i).second.settings;
        if (settings.origin(name) == QLL("Format rule")
            || settings.value(*schema, name) != baseValue
            || (expression && settings.values != base.values)
        ) {
            return true;
        }
    }
    return false;
}

namespace {

/*!
    Answers the functions of a `[Structure] joinArgs` condition (see
    FormatConditionContext) at one argument of a list that a rule lays out.
*/
class JoinArgsContext : public FormatConditionContext
{
    typedef FormatConditionContext super;
public:

    inline JoinArgsContext(
            FormatScopeConditions *conditions,
            int open,
            int argument,
            int last,
            bool isWrapping)
        : m_conditions(conditions), m_open(open), m_argument(argument)
        , m_last(last), m_isWrapping(isWrapping)
    {
    }

    bool argumentCount(
            int depth,
            int argument,
            qreal *count
        ) const Q_DECL_OVERRIDE;

    inline QStringList onNames() const Q_DECL_OVERRIDE_IL
    {
        return FormatScopeConditions::names();
    }

    inline bool predicate(
            const QString &name,
            bool *value
        ) const Q_DECL_OVERRIDE_IL
    {
        Config::Cache::skip();
        return m_conditions->nameHolds(m_open, name, value);
    }

    inline bool value(qreal *value) const Q_DECL_OVERRIDE_IL
    {
        *value = this->count();
        return true;
    }

    inline bool spaceRemaining(qreal *percent) const Q_DECL_OVERRIDE_IL
    {
        *percent = m_conditions->spaceRemaining(m_last);
        return true;
    }

    inline bool hasMoreArgs(bool *value) const Q_DECL_OVERRIDE_IL
    {
        *value = m_argument + 1 < this->count();
        return true;
    }

    inline bool isWrapping(bool *value) const Q_DECL_OVERRIDE_IL
    {
        *value = m_isWrapping;
        return true;
    }

    inline bool isTarget(
            const QString & kind,
            bool *value
        ) const Q_DECL_OVERRIDE_IL
    {
        return m_conditions->targetIs(m_open, kind, value);
    }

    inline const FormatFileConfig *fileConfig() const Q_DECL_OVERRIDE_IL
    {
        const FormatDocument *document = m_conditions->document();
        return &document->configAt(document->symbols().at(m_open).from);
    }

private:

    int count() const;

    FormatScopeConditions *m_conditions;
    int m_open;
    int m_argument;
    int m_last;
    bool m_isWrapping;
};

/*!
    Counts the arguments of the list in question, each time it is asked.
*/
int JoinArgsContext::count() const
{
    const FormatDocument *document = this->m_conditions->document();
    return splitArguments(
        document,
        this->m_open,
        document->match(this->m_open)
    ).size();
}

/*!
    Counts as FormatScopeConditions::argumentCount() does, except that a
    positive depth without an argument selects the argument in question; at
    depth 1, an argument that holds no call takes no arguments.
*/
bool JoinArgsContext::argumentCount(
        int depth,
        int argument,
        qreal *count
    ) const
{
    // Defaults positive relative depths with zero index to `m_argument + 1`.
    if (depth > 0 && argument == 0) {
        argument = this->m_argument + 1;
    }
    *count = this->m_conditions->argumentCount(
        this->m_open,
        depth,
        argument
    );
    // Clamps absent child calls at depth 1 from -1 to zero arguments.
    if (depth == 1 && *count < 0) {
        *count = 0;
    }
    return true;
}

} // namespace

/*!
    Builds how many arguments of the list opened at the token @a open may
    share a line, by `[Structure] joinArgs` at the argument @a argument
    (zero-based), which a rule lays out to end at the column @a column, and
    which would get a line of its own when @a isWrapping is set: the line
    may hold that argument and the ones before it on the line, up to the
    number this builds, and the argument after it when the number is larger.

    A plain number applies only where @a isWrapping is set; elsewhere the
    list keeps one argument per line of its own. A condition decides at
    every argument instead (see FormatConditionContext for the functions it
    calls). It reserves the line up to the argument's `,`, which a later
    argument follows, hence its `spaceRemaining` counts the space after that
    `,`. A condition that misses a value gives 1.
*/
int FormatDocument::joinArgsAt(
        int open,
        int argument,
        int column,
        bool isWrapping
    ) const
{
    const FormatFileConfig &fileConfig = this->configAt(
        this->symbols().at(open).from
    );
    // Uses the static numeric limit when no `joinArgsCondition` is set.
    if (fileConfig.joinArgsCondition.isEmpty()) {
        return isWrapping ? qMax(1, fileConfig.joinArgs) : 1;
    }
    const QList<QPair<int, int > > items = splitArguments(
        this,
        open,
        this->match(open)
    );
    // Falls back to one argument per line when `argument` is out of range.
    if (argument < 0 || argument >= items.size()) {
        return 1;
    }

    // Reserves the line up to the argument's `,`.
    const int last = items.at(argument).second;
    const bool hasComma = this->token(last + 1) == COMMA;
    FormatScopeConditions conditions(this);
    conditions.reserve(last, column + (hasComma ? 1 : 0));

    const JoinArgsContext context(
        &conditions,
        open,
        argument,
        last,
        isWrapping
    );
    const QSharedPointer<Config::Scopes::Scope > scope =
        FormatConditionContext::pushCountScope();
    const QVariant count = FormatFileConfig::resolve(
        QString(QLL("structure.joinArgs")),
        fileConfig.joinArgsCondition,
        &context
    );
    // Falls back to 1 when the condition fails to resolve cleanly.
    if ( ! context.lastResolvePassed()) {
        return 1;
    }
    return qMax(1, FormatFileConfig::countOf(count));
}

/*!
    Resolves the comment configuration over @a config, reporting errors in
    @a error.
*/
bool FormatDocument::setInlineConfiguration(
        const FormatConfig &config,
        QString *error)
{
    const bool hadRegions = ! m_fileConfigRegions.isEmpty();
    const QList<FormatConfigDirective > directives = configDirectives(this);
    // Clears region caches fast when the document has no inline directives.
    if (directives.isEmpty()) {
        m_fileConfigRegions.clear();
        m_inlineRanges.clear();
        m_disabledRanges.clear();
        m_inlineConfigured = false;
        m_inlineError.clear();
        m_ruleCaches.clear();
        if (hadRegions) {
            this->analyzeScopes();
        }
        return true;
    }
    QVector<QPair<int, int > > disabledRanges;
    bool disabledActive = false;
    int disabledStart = -1;
    // Pairs consecutive off and on directives into disabled byte spans.
    const int directivesCount = directives.size();
    for (int i = 0; i < directivesCount; ++i) {
        const FormatConfigDirective &directive = directives.at(i);
        // Tracks off starts and pairs matching on directives into spans.
        if (directive.kind == FormatConfigDirective::Off) {
            // Starts a new disabled span only when not already inside one.
            if ( ! disabledActive) {
                disabledStart = directive.offset;
                disabledActive = true;
            }
        } else if (directive.kind == FormatConfigDirective::On
            && disabledActive
        ) {
            // Closes the active disabled span at the matching on directive.
            disabledActive = false;
            disabledRanges.append(
                qMakePair(disabledStart, directive.endOffset)
            );
        }
    }
    // Extends an unclosed disabled region through the end of the file.
    if (disabledActive) {
        disabledRanges.append(qMakePair(disabledStart, m_text.size() + 1));
    }
    QVector<bool > matched(
        directives.size(),
        false
    );
    QList<int > openings;
    // Matches scoped begin and end rule directive pairs via a stack.
    for (int i = 0; i < directivesCount; ++i) {
        // Pushes begin entries or marks matching begin and end pairs.
        if (directives.at(i).kind == FormatConfigDirective::Begin) {
            openings.append(i);
        } else if (directives.at(i).kind == FormatConfigDirective::End
            && ! openings.isEmpty()
        ) {
            // Marks the paired begin and end directives as matched.
            matched[openings.takeLast()] = true;
            matched[i] = true;
        }
    }
    Config::Parser base(FormatFileConfig::schema());
    // Loads the base file configuration before pushing inline layers.
    if ( ! FormatFileConfig::readParser(m_path, config, &base, error)) {
        return false;
    }
    Config::LayeredParser layers(base);
    QVector<QPair<int, FormatFileConfig > > regions;
    QVector<QPair<int, int > > protectedRanges = disabledRanges;
    int firstComment = 0;
    // Protects every comment overlapped by an inline configuration directive.
    for (int i = 0; i < directivesCount; ++i) {
        const FormatConfigDirective &directive = directives.at(i);
        // Advances past comments ending strictly before this directive.
        const int commentsTotal = m_comments.size();
        while (firstComment < commentsTotal
            && m_comments.at(firstComment).offset + m_comments.at(firstComment).length
                <= directive.offset
        ) {
            ++firstComment;
        }
        // Appends each comment intersecting `[directive.offset, endOffset]`.
        const int commentsCount = m_comments.size();
        for (int j = firstComment; j < commentsCount; ++j) {
            const FormatComment &comment = m_comments.at(j);
            // Stops once subsequent comments start beyond this directive.
            if (comment.offset > directive.endOffset) {
                break;
            }
            // Records overlapping comments as protected ranges.
            if (comment.offset <= directive.endOffset
                && comment.offset + comment.length > directive.offset
            ) {
                protectedRanges.append(
                    qMakePair(
                        comment.offset,
                        comment.offset + comment.length
                    )
                );
            }
        }
    }
    std::sort(protectedRanges.begin(), protectedRanges.end());
    QVector<QPair<int, int > > mergedRanges;
    // Merges adjacent or overlapping protected spans into sorted intervals.
    const int protectedRangesCount = protectedRanges.size();
    for (int i = 0; i < protectedRangesCount; ++i) {
        // Coalesces overlapping spans or starts a new interval.
        if ( ! mergedRanges.isEmpty()
            && protectedRanges.at(i).first <= mergedRanges.last().second
        ) {
            mergedRanges.last().second = qMax(
                mergedRanges.last().second,
                protectedRanges.at(i).second
            );
        } else {
            // Starts a disjoint protected interval in `mergedRanges`.
            mergedRanges.append(protectedRanges.at(i));
        }
    }
    // Applies scoped and unscoped inline rule directives into `regions`.
    for (int i = 0; i < directivesCount; ++i) {
        const FormatConfigDirective &directive = directives.at(i);
        // Skips off, on, and invalid markers when resolving rule configs.
        if (directive.kind == FormatConfigDirective::Off
            || directive.kind == FormatConfigDirective::On
            || directive.kind == FormatConfigDirective::Invalid
        ) {
            continue;
        }
        // Pushes, pops, or mutates layered config according to directive kind.
        if (directive.kind == FormatConfigDirective::Begin) {
            // Ignores unmatched begin blocks rather than
            // corrupting stack depth.
            if ( ! matched.at(i)) {
                continue;
            }
            // Pushes scoped directive lines onto the config layer stack.
            if ( ! layers.pushLines(
                directive.lines,
                QString(QLL("Format rule")),
                error
            )) {
                return false;
            }
        } else if (directive.kind == FormatConfigDirective::End) {
            // Ignores unmatched end directives.
            if ( ! matched.at(i)) {
                continue;
            }
            // Pops the matching scoped rule layer from the parser stack.
            if ( ! layers.popLines(error)) {
                return false;
            }
        } else {
            // Applies unscoped rule directives permanently to the active layer.
            if ( ! layers.addLines(
                directive.lines,
                QString(QLL("Format rule")),
                error
            )) {
                return false;
            }
        }
        FormatFileConfig resolved;
        QString reason;
        // Materializes the updated active settings for `[endOffset, next)`.
        if ( ! FormatFileConfig::fromParser(layers, &resolved, &reason)) {
            *error = QString(QLL("Format rule: [Code] nameMismatch = critical: %1"))
                .arg(reason);
            return false;
        }
        regions.append(qMakePair(directive.endOffset, resolved));
    }
    m_fileConfigRegions = regions;
    m_inlineRanges = mergedRanges;
    m_disabledRanges = disabledRanges;
    m_inlineConfigured = ! directives.isEmpty();
    m_inlineError.clear();
    m_ruleCaches.clear();

    // Discover project headers only for inline regions that scan macros.
    QStringList includePaths = m_includePaths;
    const int regionsCount = regions.size();
    for (int i = 0; i < regionsCount; ++i) {
        const FormatFileConfig &region = regions.at(i).second;
        if (region.macroExpand == FormatFileConfig::MacroOff) {
            continue;
        }
        QStringList paths = region.resolvedIncludePaths();
        paths += FormatProjectPaths::includePaths(
            m_path, region.root, region.compilers, config.qmake
        );
        for (int j = 0; j < paths.size(); ++j) {
            if ( ! includePaths.contains(paths.at(j))) {
                includePaths.append(paths.at(j));
            }
        }
    }
    if (includePaths != m_includePaths) {
        this->setIncludePaths(includePaths);
    } else if (hadRegions || ! regions.isEmpty()) {
        // Inline macro settings can change the scope of an existing brace.
        this->analyzeScopes();
    }
    return true;
}

/*!
    Reports unmatched comment configuration markers, including unmatched
    openings when @a verbose is set.
*/
QList<FormatIssue > FormatDocument::inlineWarnings(bool verbose) const
{
    const QList<FormatConfigDirective > directives = configDirectives(this);
    QList<int > openings;
    QList<FormatIssue > warnings;
    // Emits warnings for invalid directives, unmatched ends, and off overrides.
    const int directivesCount = directives.size();
    for (int i = 0; i < directivesCount; ++i) {
        const FormatConfigDirective &directive = directives.at(i);
        // Warns in verbose mode when a rule directive sits in an off span.
        if (verbose && this->isFormattingDisabled(directive.offset)) {
            // Filters to active add and begin rule directives.
            if (directive.kind == FormatConfigDirective::Add
                || directive.kind == FormatConfigDirective::Begin
            ) {
                const int line = this->lineOf(directive.offset);
                warnings.append(FormatIssue(
                    line,
                    "format-warning",
                    QString(
                        QLL("#: format warning: configuration applied inside an off region at line %1.")
                    ).arg(line)
                ));
            }
        }
        // Emits diagnostics for invalid syntax or tracks begin and end nesting.
        if (directive.kind == FormatConfigDirective::Invalid) {
            const int line = this->lineOf(directive.offset);
            warnings.append(FormatIssue(
                line,
                "format-warning",
                QString(QLL("#: format warning: invalid config detected at line %1. "
                    "Maybe `@formatter: off` was meant.")).arg(line)
            ));
        } else if (directive.kind == FormatConfigDirective::Begin) {
            // Records the opening directive index until an end closes it.
            openings.append(i);
        } else if (directive.kind == FormatConfigDirective::End) {
            // Warns on stray end directives or closes the latest open block.
            if (openings.isEmpty()) {
                const int line = this->lineOf(directive.offset);
                warnings.append(FormatIssue(
                    line,
                    "format-warning",
                    QString(
                        QLL("#: format warning: unmatched \"Format rule end.\" at line %1")
                    ).arg(line)
                ));
            } else {
                // Pairs and pops the matching opening
                // directive from `openings`.
                openings.removeLast();
            }
        }
    }
    // Reports any unclosed begin directives when verbose warnings are enabled.
    if (verbose) {
        // Emits one hint per remaining entry left unclosed in `openings`.
        const int openingsCount = openings.size();
        for (int i = 0; i < openingsCount; ++i) {
            const int line = this->lineOf(directives.at(openings.at(i)).offset);
            warnings.append(FormatIssue(
                line,
                "format-warning",
                QString(QLL("#: format warning: consider replacing \"Format rule begin:\" with "
                    "\"Format rule:\" at line %1 (since it has no \"Format rule end.\" comment)."))
                    .arg(line)
            ));
        }
    }
    return warnings;
}

/*!
    Tokenizes the text, then lists its line starts, its code
    tokens, and its comments.
*/
void FormatDocument::analyze()
{
    this->m_symbols.clear();
    this->m_comments.clear();
    this->m_lineStarts.clear();
    this->m_lineHint = -1;
    this->m_codeNames.clear();
    this->m_codeNamesBuilt = false;

    // Finds the line starts.
    this->m_lineStarts.append(0);
    // Records the byte offset immediately after every `\n` newline.
    const int textCount = this->m_text.size();
    for (int i = 0; i < textCount; ++i) {
        // Appends the start offset of the next line.
        if (this->m_text.at(i) == '\n') {
            this->m_lineStarts.append(i + 1);
        }
    }

    m_language = FormatLanguageInfo::detect(this->m_path, this->m_text);
    this->m_knownMacros.reset(this->m_text, this->m_includePaths, false);
    this->m_knownMacrosFull.reset(this->m_text, this->m_includePaths, true);
    const FormatCommentStyle commentStyle = FormatLanguageInfo::commentStyle(
        m_language
    );
    const Symbols all = qMove(FormatLexer::tokenize(
        this->m_text,
        FormatLexer::Options(true, m_language)
    ));
    int previousCodeLine = 0;
    // Partitions lexed tokens into code `m_symbols` and `m_comments`.
    const int allCount = all.size();
    for (int i = 0; i < allCount; ++i) {
        const Symbol & symbol = all.at(i);
        // Drops zero-length, whitespace, and newline tokens.
        if (symbol.len <= 0
            || symbol.token == WHITESPACE
            || symbol.token == PP_WHITESPACE
            || symbol.token == NOTOKEN
            || symbol.token == PP_NEWLINE
            || symbol.token == NEWLINE
        ) {
            continue;
        }
        // Routes C and C++ comment tokens into the separate comment stream.
        if (symbol.token == CPP_COMMENT || symbol.token == C_COMMENT) {
            this->appendComment(symbol, previousCodeLine);
            continue;
        }
        // Treats standalone triple-quoted strings as `BlockDoc` comments.
        if (commentStyle.supportsTripleDocstring
            && symbol.token == STRING_LITERAL
            && symbol.len >= 6
            && this->lineOf(symbol.from) > previousCodeLine
        ) {
            const char q = this->m_text.at(symbol.from);
            // Records matching `"""` or `'''` literals as docstring comments.
            if ((q == '"'
                    || q == '\''
                )
                && this->m_text.mid(symbol.from, 3) == QByteArray(3, q)
            ) {
                FormatComment docComment;
                docComment.offset = symbol.from;
                docComment.length = symbol.len;
                docComment.kind = FormatComment::BlockDoc;
                docComment.trailing = false;
                this->m_comments.append(docComment);
                previousCodeLine = this->lineOf(
                    symbol.from + symbol.len - 1
                );
                continue;
            }
        }
        this->m_symbols.append(symbol);
        previousCodeLine = this->lineOf(symbol.from + symbol.len - 1);
    }

    this->analyzeLines();
    this->analyzeBrackets();
    this->analyzeScopes();
}

/*!
    Lists the plain names the code of the file uses, once per file: the
    lexem of every identifier token, which a comment rule looks up to tell a
    name of the code from a plain word.
*/
const QSet<QString > &FormatDocument::codeNames() const
{
    // Builds the set on the first ask, then reuses it for every later one.
    if ( ! this->m_codeNamesBuilt) {
        this->m_codeNames.reserve(this->m_symbols.size() / 2);
        // Collects each identifier token's text, skipping other token kinds.
        const int symbolsCount = this->m_symbols.size();
        for (int i = 0; i < symbolsCount; ++i) {
            // Keeps only identifiers, which a comment may name.
            if (this->m_symbols.at(i).token == IDENTIFIER) {
                this->m_codeNames.insert(QString::fromLatin1(this->lexem(i)));
            }
        }
        this->m_codeNamesBuilt = true;
    }
    return this->m_codeNames;
}

/*!
    Parses the analyzed token and comment streams into an AST in @a arena and
    marks protected comments.
*/
AstParseResult FormatDocument::buildAst(AstArena *arena) const
{
    AstParseResult ast = AstParser::parse(
        m_text,
        m_symbols,
        m_comments,
        m_lineStarts,
        m_directiveLines,
        m_matches,
        m_language,
        arena,
        this
    );
    // Propagates inline and license protection flags onto parsed AST comments.
    const int commentsCount = ast.comments.size();
    for (int i = 0; i < commentsCount; ++i) {
        ast.comments.at(i)->isProtected = this->isProtectedComment(i);
    }
    return ast;
}

/*!
    Lists the comment token @a symbol, which is trailing when it starts on
    @a previousCodeLine, the line where the code token before it ends (0
    when there is none before it).
*/
void FormatDocument::appendComment(
        const Symbol & symbol,
        int previousCodeLine)
{
    FormatComment comment;
    comment.offset = symbol.from;
    comment.length = symbol.len;
    const QByteArray head = this->m_text.mid(symbol.from, 4);
    // Classifies line-comment vs block-comment flavors and doc markers.
    if (symbol.token == CPP_COMMENT) {
        // Distinguishes `#` hash comments from C++ `///` or `//!` doc lines.
        if (head.startsWith('#')) {
            comment.kind = FormatComment::Line;
        } else {
            // Marks `///` and `//!` lines as `LineDoc` unless `////` banner.
            const bool doc = head.startsWith("///") || head.startsWith("//!");
            comment.kind = doc
                && ! head.startsWith("////")
                ? FormatComment::LineDoc : FormatComment::Line;
        }
    } else {
        // Marks non-empty `/**` and `/*!` blocks as `BlockDoc` comments.
        const bool doc = head.startsWith("/**") || head.startsWith("/*!");
        comment.kind = doc
            && head != "/**/"
            ? FormatComment::BlockDoc : FormatComment::Block;
    }
    comment.trailing = previousCodeLine > 0
        && this->lineOf(symbol.from) == previousCodeLine;
    this->m_comments.append(comment);
}

/*!
    Lists, for each line, its first and its last code token, and whether it
    belongs to a preprocessor directive (a line that starts with `#`, and each
    line that a backslash at the end of the line before joins to it).
*/
void FormatDocument::analyzeLines()
{
    const int lines = this->lineCount();
    this->m_lineFirstSymbols.fill(-1, lines + 1);
    this->m_lineLastSymbols.fill(-1, lines + 1);
    this->m_directiveLines.fill(false, lines + 1);

    // Finds the directive lines.
    bool continued = false;
    // Marks `#` lines and any backslash-continued follow-up lines.
    for (int line = 1; line <= lines; ++line) {
        const QByteArray text = this->lineText(line);
        const QByteArray trimmed = text.trimmed();
        this->m_directiveLines[line] = continued || trimmed.startsWith('#');
        continued = this->m_directiveLines.at(line) && text.endsWith('\\');
    }

    // Finds each line's first and last code token.
    // Records the first start token and last end token for every line.
    const int symbolsCount = this->m_symbols.size();
    for (int i = 0; i < symbolsCount; ++i) {
        const int line = this->symbolLine(i);
        // Records `i` as the line's first symbol only on first encounter.
        if (this->m_lineFirstSymbols.at(line) < 0) {
            this->m_lineFirstSymbols[line] = i;
        }
        this->m_lineLastSymbols[this->symbolEndLine(i)] = i;
    }
}

/*!
    Pairs each bracket of the code with the one that closes it; the tokens of
    the preprocessor directives take no part.
*/
void FormatDocument::analyzeBrackets()
{
    const int count = this->m_symbols.size();
    this->m_matches.fill(-1, count);
    QVector<int > open;
    // Matches `()`, `[]`, and `{}` pairs.
    for (int i = 0; i < count; ++i) {
        const Token token = this->m_symbols.at(i).token;
        // Excludes preprocessor directive lines from bracket pairing.
        if (this->isDirectiveLine(this->symbolLine(i))) {
            continue;
        }
        // Pushes every opening delimiter.
        if (token == LPAREN || token == LBRACK || token == LBRACE) {
            open.append(i);
            continue;
        }
        // Continues unless this symbol closes a parenthesized or braced group.
        if (token != RPAREN && token != RBRACK && token != RBRACE) {
            continue;
        }

        // Closes the nearest open bracket of the same kind; one left open in
        // between (such as in an `#if` branch) stays unmatched.
        const Token opening = token == RPAREN
            ? LPAREN : (token == RBRACK ? LBRACK : LBRACE);
        int k = open.size() - 1;
        // Searches backward on `open` for the nearest matching opener kind.
        while (k >= 0 && this->m_symbols.at(open.at(k)).token != opening) {
            --k;
        }
        // Leaves stray closing delimiters unmatched without popping stack.
        if (k < 0) {
            continue;
        }
        this->m_matches[i] = open.at(k);
        this->m_matches[open.at(k)] = i;
        // Pops the matched opener and any skipped inner unclosed delimiters.
        while (open.size() > k) {
            open.removeLast();
        }
    }
}

/*!
    Finds the scope each brace opens and the scope that holds each token; the
    tokens of the preprocessor directives take no part.
*/
void FormatDocument::analyzeScopes()
{
    const int count = this->m_symbols.size();
    this->m_scopes.fill(FileScope, count);
    this->m_braceScopes.fill(FileScope, count);
    this->m_functionBodies.fill(-1, count);
    this->m_classBodies.fill(-1, count);
    this->m_levels.fill(0, count);
    this->m_groupDepths.fill(0, count);
    struct Brace
    {
        /// The `{` token that opens the brace.
        int token;
        /// The function body that holds the tokens inside the brace.
        int body;
        /// The class body that holds the tokens inside the brace.
        int classBody;
        /// The padding steps the brace adds to its content.
        int step;
        /// Tells whether the brace opens a `switch` body.
        bool isSwitch;
        /// Tells whether that `switch` body already saw a case label.
        bool caseActive;
    };
    QVector<Brace > braces;
    // Holds the outermost function body that holds the token at hand.
    int body = -1;
    // Holds the innermost class body that holds the token at hand.
    int classBody = -1;
    // Holds the padding level that holds the token at hand.
    int level = 0;
    // Holds the number of `(` and `[` groups open at the token at hand.
    int groups = 0;
    // Classifies every `{` in the scope of the brace that holds it.
    for (int i = 0; i < count; ++i) {
        const Token token = this->m_symbols.at(i).token;
        this->m_scopes[i] = braces.isEmpty()
            ? int(FileScope) : this->m_braceScopes.at(braces.last().token);
        this->m_functionBodies[i] = body;
        this->m_classBodies[i] = classBody;
        this->m_levels[i] = level;
        this->m_groupDepths[i] = groups;
        // An access label sits at its class brace's padding.
        if (this->m_scopes[i] == ClassScope
            && (token == PUBLIC
                || token == PRIVATE
                || token == PROTECTED
                || token == SIGNALS
                || token == SLOTS
                || token == Q_SIGNALS_TOKEN
                || token == Q_SLOTS_TOKEN
            )
        ) {
            const int line = this->symbolLine(i);
            for (int k = i; k <= this->lastSymbolOfLine(line); ++k) {
                if (this->token(k) == COLON && this->isAccessLabel(k)) {
                    this->m_levels[i] = level - 1;
                    break;
                }
            }
        }
        // Excludes preprocessor directive lines from the scope stack.
        if (this->isDirectiveLine(this->symbolLine(i))) {
            continue;
        }
        // Tracks parenthesized and subscripted groups open at each token.
        if (token == LPAREN || token == LBRACK) {
            if (this->match(i) > i) {
                ++groups;
            }
            continue;
        }
        if (token == RPAREN || token == RBRACK) {
            if (groups > 0) {
                --groups;
            }
            continue;
        }
        // A case body steps in once; the next label steps back out.
        if ((token == CASE
                || token == DEFAULT
            )
            && ! braces.isEmpty()
            && braces.last().isSwitch
        ) {
            if (braces.last().caseActive) {
                level -= 1;
                // A later label stays at the switch's level, not its case's.
                this->m_levels[i] = level;
            }
            braces.last().caseActive = true;
            level += 1;
            continue;
        }
        // Classifies `{` scope kind and pushes it onto `braces`.
        if (token == LBRACE) {
            const Scope scope = this->classifyBrace(
                i,
                Scope(this->m_scopes.at(i))
            );
            this->m_braceScopes[i] = scope;
            const Token head = this->token(this->headStart(i));
            const Token lineLead = this->token(
                this->firstSymbolOfLine(this->symbolLine(i))
            );
            // A brace that opens a case label's body keeps its level.
            const bool caseBrace = i > 0
                && this->token(i - 1) == COLON
                && (lineLead == CASE
                    || lineLead == DEFAULT
                );
            const bool isSwitch = head == SWITCH;
            const int step = caseBrace
                || scope == NamespaceScope
                || scope == InitScope
                || isSwitch
                ? 0 : 1;
            // Keeps the outer body inside a nested function or a block, and
            // starts afresh in a class, a namespace, or a function body.
            if (scope == ClassScope || scope == NamespaceScope) {
                body = -1;
            } else if (scope == FunctionScope && body < 0) {
                body = i;
            }
            if (scope == ClassScope) {
                classBody = i;
            }
            Brace entry;
            entry.token = i;
            entry.body = body;
            entry.classBody = classBody;
            entry.step = step;
            entry.isSwitch = isSwitch;
            entry.caseActive = false;
            braces.append(entry);
            level += step;
            continue;
        }
        // Continues unless this symbol closes a braced group.
        if (token != RBRACE) {
            continue;
        }
        const int opener = this->m_matches.at(i);
        int k = braces.size() - 1;
        // Searches backward on `braces` for the opener this `}` closes.
        while (k >= 0 && braces.at(k).token != opener) {
            --k;
        }
        // Leaves stray closing braces unmatched without popping the stack.
        if (k < 0) {
            continue;
        }
        // Pops the matched brace and any skipped inner unclosed delimiters.
        while (braces.size() > k) {
            const Brace entry = braces.last();
            // A switch body leaves its case body's step behind.
            if (entry.isSwitch && entry.caseActive) {
                level -= 1;
            }
            level -= entry.step;
            braces.removeLast();
        }
        this->m_scopes[i] = braces.isEmpty()
            ? int(FileScope) : this->m_braceScopes.at(braces.last().token);
        body = braces.isEmpty() ? -1 : braces.last().body;
        classBody = braces.isEmpty() ? -1 : braces.last().classBody;
    }
}

/*!
    Answers the index of the `{` of the outermost function body that holds
    the token at @a index, or -1 when none does: a lambda's body, and a block
    or a braced initializer inside the body, count as part of its function's,
    while a class or a namespace body ends the search.
*/
int FormatDocument::enclosingFunctionBody(int index) const
{
    // Answers no body for an index outside the analyzed symbols.
    if (index < 0 || index >= this->m_functionBodies.size()) {
        return -1;
    }
    return this->m_functionBodies.at(index);
}

/*!
    Answers the index of the `{` of the innermost class body that holds the
    token at @a index, or -1 when none does.
*/
int FormatDocument::enclosingClassBody(int index) const
{
    // Answers no body for an index outside the analyzed symbols.
    if (index < 0 || index >= this->m_classBodies.size()) {
        return -1;
    }
    return this->m_classBodies.at(index);
}

/*!
    Answers the padding level that holds the token at @a index: one step for
    each enclosing block, except a namespace body or a `case` label, and one
    less for an access label.
*/
int FormatDocument::paddingLevel(int index) const
{
    if (index < 0 || index >= this->m_levels.size()) {
        return 0;
    }
    return this->m_levels.at(index);
}

/*!
    Answers the number of `(` and `[` groups open at the token at @a index.
*/
int FormatDocument::groupDepth(int index) const
{
    if (index < 0 || index >= this->m_groupDepths.size()) {
        return 0;
    }
    return this->m_groupDepths.at(index);
}

/*!
    Builds the index in symbols() where the head of the token at @a index
    starts: the first token after the end of the statement before it (a `;`,
    a brace, an access label such as `public:`, or a preprocessor
    directive), stepping over bracket groups.
*/
int FormatDocument::headStart(int index) const
{
    int start = index;
    // Walks backward across balanced groups to find the statement head start.
    while (start > 0) {
        const Token before = this->token(start - 1);
        // Jumps across braced initializer lists belonging to the same head.
        if (before == RBRACE) {
            const int opener = this->match(start - 1);
            // Skips matched `{ ... }` initializers while stopping on blocks.
            if (opener >= 0 && this->braceScope(opener) == InitScope) {
                start = opener;
                continue;
            }
        }
        // Stops at statement terminators, access labels, or directives.
        if (before == SEMIC
            || before == LBRACE
            || before == RBRACE
            || this->isAccessLabel(start - 1)
            || this->isDirectiveLine(this->symbolLine(start - 1))
        ) {
            break;
        }
        const int opener = this->match(start - 1);
        start = (before == RPAREN
                || before == RBRACK)
            && opener >= 0
            ? opener : start - 1;
    }
    return start;
}

/*!
    Tells whether the token at @a colon of symbols() is the `:` of an access
    label, such as `public:` or `public slots:`, which ends the declarations
    before it as a `;` would.
*/
bool FormatDocument::isAccessLabel(int colon) const
{
    // Requires a preceding keyword before the `:` token at `colon`.
    if (colon < 1 || this->token(colon) != COLON) {
        return false;
    }
    // Matches C++ access specifiers and Qt signal or slot keywords.
    switch (this->token(colon - 1)) {
    case PUBLIC:
    case PRIVATE:
    case PROTECTED:
    case SLOTS:
    case SIGNALS:
    case Q_SLOTS_TOKEN:
    case Q_SIGNALS_TOKEN:
        return true;
    default:
        return false;
    }
}

bool FormatDocument::isMacroKnown(int index, Token previous) const
{
    if (previous != IDENTIFIER) {
        return false;
    }
    const QByteArray name = this->lexem(index - 1);
    if (name.isEmpty()) {
        return false;
    }
    const int offset = this->symbols().at(index - 1).from;
    const FormatFileConfig &config = this->configAt(offset);
    if (config.macroBlocks.contains(QString::fromLatin1(name))) {
        return true;
    }
    if (config.macroExpand == FormatFileConfig::MacroOff) {
        return false;
    }
    return config.macroExpand == FormatFileConfig::MacroOn
        ? this->m_knownMacrosFull.contains(name)
        : this->m_knownMacros.contains(name);
}

bool FormatDocument::isMacroBlock(int index, Token previous) const
{
    if (previous != IDENTIFIER) {
        return false;
    }
    const QByteArray name = this->lexem(index - 1);
    if (name.isEmpty()) {
        return false;
    }
    const int offset = this->symbols().at(index - 1).from;
    const FormatFileConfig &config = this->configAt(offset);
    if (config.macroBlocks.contains(QString::fromLatin1(name))) {
        return true;
    }
    if (config.macroExpand == FormatFileConfig::MacroOff) {
        return false;
    }
    return config.macroExpand == FormatFileConfig::MacroOn
        ? this->m_knownMacrosFull.isBlock(name)
        : this->m_knownMacros.isBlock(name);
}

/*!
    Builds the scope that the brace at @a index of symbols() opens, inside the
    scope @a enclosing, from the tokens before it up to the end of the
    statement before them.

    ```cpp
    void run() { ... }        // FunctionScope
    if (ready) { ... }        // BlockScope
    int list[] = { 1, 2 };    // InitScope
    ```
*/
FormatDocument::Scope FormatDocument::classifyBrace(
        int index,
        Scope enclosing
    ) const
{
    const int start = this->headStart(index);

    // Reads the head's tokens, leaving out the template parameters and the
    // parenthesized groups.
    bool hasParen = false;
    bool hasAssign = false;
    bool hasClassKey = false;
    bool hasEnum = false;
    bool hasNamespace = false;
    bool hasExtern = false;
    bool hasColon = false;
    bool opensLambda = false;
    // Scans header tokens between `start` and `index` for scope cues.
    for (int i = start; i < index; ++i) {
        const Token token = this->token(i);
        // Records header structure flags while skipping parens and templates.
        if (token == LPAREN) {
            hasParen = true;
            i = qMax(i, this->match(i));
        } else if (token == LBRACK && lambdaBody(this, i) == index) {
            // Notes the body of a lambda, which opens a scope of its own.
            opensLambda = true;
        } else if (token == TEMPLATE && this->token(i + 1) == LANGLE) {
            // Skips balanced `<...>` template parameter lists cleanly.
            int depth = 0;
            // Tracks angle-bracket depth until the template header closes.
            for (++i; i < index; ++i) {
                const Token inner = this->token(i);
                depth += inner == LANGLE
                    ? 1 : (inner == RANGLE ? -1 : (inner == GTGT ? -2 : 0));
                // Exits once the closing `>` or `>>` finishes the list.
                if (depth <= 0) {
                    break;
                }
            }
        } else if (token == CLASS || token == STRUCT || token == UNION) {
            // Notes a class, struct, or union keyword in the brace head.
            hasClassKey = true;
        } else if (token == ENUM) {
            // Notes an `enum` declaration keyword in the brace head.
            hasEnum = true;
        } else if (token == NAMESPACE) {
            // Notes a `namespace` keyword in the brace head.
            hasNamespace = true;
        } else if (token == EQ) {
            // Notes an assignment operator signaling initializer braces.
            hasAssign = true;
        } else if (token == COLON) {
            // Notes `:` for base lists or ctor initializers.
            hasColon = true;
        } else if (token == EXTERN
            && this->token(i + 1) == STRING_LITERAL
        ) {
            // Notes linkage specifications such as `extern "C"`.
            hasExtern = true;
        }
    }

    // Gives a lambda body the scope of a function body wherever it sits,
    // such as inside an initializer list.
    if (opensLambda) {
        return FunctionScope;
    }

    // Treats braces nested inside enums or initializers as `InitScope`.
    if (enclosing == EnumScope || enclosing == InitScope) {
        return InitScope;
    }

    // Tells the scope by the head.
    const Token last = this->token(index - 1);
    // Classifies `namespace` and `extern "C"` blocks as `NamespaceScope`.
    if (hasNamespace || (hasExtern && ! hasParen)) {
        return NamespaceScope;
    }
    // Classifies enum definitions as `EnumScope`.
    if (hasEnum) {
        return EnumScope;
    }
    // Distinguishes control-flow blocks after `(...)` from function bodies.
    if (last == RPAREN) {
        const int match = this->match(index - 1);
        if (match >= 0) {
            const Token keyword = this->token(match - 1);
            // Identifies control-statement headers taking `BlockScope` bodies.
            if (keyword == IF
                || keyword == FOR
                || keyword == WHILE
                || keyword == SWITCH
                || keyword == CATCH
                || this->isMacroBlock(match, keyword)
            ) {
                return BlockScope;
            }
            return FunctionScope;
        }
    }
    // Classifies keyword-introduced `else`, `do`, and `try` as `BlockScope`.
    if (last == ELSE || last == DO || last == TRY) {
        return BlockScope;
    }
    // Classifies loop macros without parentheses such as `forever` as blocks.
    if (this->isMacroBlock(index, last)) {
        return BlockScope;
    }
    // Classifies assignment, return, comma, paren, and bracket as `InitScope`.
    if (hasAssign
        || last == RETURN
        || last == COMMA
        || last == LPAREN
        || last == LBRACK
    ) {
        return InitScope;
    }
    // Classifies remaining `class`, `struct`, and `union` as `ClassScope`.
    if (hasClassKey) {
        return ClassScope;
    }
    // Treats braces right after `(...) : member` as member `InitScope`.
    if (last == IDENTIFIER && hasParen && hasColon) {
        return InitScope;
    }
    // Classifies any remaining parenthesized declaration as `FunctionScope`.
    if (hasParen) {
        return FunctionScope;
    }

    // Takes a brace after a name for a braced initializer, and any other one
    // for a plain block.
    return last == IDENTIFIER ? InitScope : BlockScope;
}

/*!
    Builds the 1-based number of the line that holds @a offset.
*/
int FormatDocument::lineOf(int offset) const
{
    // Reuses the line found last while `offset` still falls inside it, which
    // a scan of the tokens or the lines asks for again and again.
    const int count = this->m_lineStarts.size();
    const int hint = this->m_lineHint;
    // Tests the last line found, and walks forward from it to `offset`.
    if (hint >= 0 && hint < count) {
        int line = hint;
        // Advances while the next line starts at or before `offset`.
        while (line + 1 < count
            && this->m_lineStarts.at(line + 1) <= offset
        ) {
            ++line;
        }
        // Walks back when `offset` lies before the hinted line.
        while (line > 0 && this->m_lineStarts.at(line) > offset) {
            --line;
        }
        this->m_lineHint = line;
        return line + 1;
    }

    int low = 0;
    int high = this->m_lineStarts.size() - 1;
    // Binary-searches `m_lineStarts` for the latest line starting <= `offset`.
    while (low < high) {
        const int middle = (low + high + 1) / 2;
        // Advances lower bound when `middle` begins at or before `offset`.
        if (this->m_lineStarts.at(middle) <= offset) {
            low = middle;
        } else {
            // Excludes `middle` when its start exceeds `offset`.
            high = middle - 1;
        }
    }
    this->m_lineHint = low;
    return low + 1;
}

/*!
    Builds the column that @a offset reaches on its line, counting the line's
    characters from one, without building the line's text.
*/
int FormatDocument::columnAt(int offset) const
{
    const int start = this->lineStart(this->lineOf(offset));
    // Measures the line's own bytes up to `offset` in place.
    return textWidth(this->m_text.constData() + start, offset - start);
}

/*!
    Builds the offset of the first character of the 1-based @a line.
*/
int FormatDocument::lineStart(int line) const
{
    return this->m_lineStarts.at(qBound(1, line, this->lineCount()) - 1);
}

/*!
    Builds the offset of the newline that ends the 1-based @a line, or the
    text's size for a last line with no newline.
*/
int FormatDocument::lineEnd(int line) const
{
    // Returns text size when inspecting the trailing line without newline.
    if (line >= this->lineCount()) {
        return this->m_text.size();
    }
    return this->m_lineStarts.at(line) - 1;
}

/*!
    Builds the text of the 1-based @a line, without its newline (and without
    a carriage return before it).
*/
QByteArray FormatDocument::lineText(int line) const
{
    const int start = this->lineStart(line);
    int length = this->lineEnd(line) - start;
    // Strips trailing `\r` from CRLF line endings.
    if (length > 0 && this->m_text.at(start + length - 1) == '\r') {
        --length;
    }
    return QByteArray(
        this->m_text.constData() + start,
        length
    );
}

/*!
    Builds the spaces and tabs that start the 1-based @a line.
*/
QByteArray FormatDocument::indentOf(int line) const
{
    const QByteArray text = this->lineText(line);
    int i = 0;
    // Advances across leading space and tab indentation bytes.
    const int textCount = text.size();
    while (i < textCount && (text.at(i) == ' ' || text.at(i) == '\t')) {
        ++i;
    }
    return text.left(i);
}

/*!
    Builds the offset right after the token at @a index of symbols().
*/
int FormatDocument::symbolEnd(int index) const
{
    const Symbol & symbol = this->m_symbols.at(index);
    return symbol.from + symbol.len;
}

/*!
    Builds the 1-based number of the line where the token at @a index
    of symbols() starts.
*/
int FormatDocument::symbolLine(int index) const
{
    return this->lineOf(this->m_symbols.at(index).from);
}

/*!
    Builds the 1-based number of the line where the token at @a index of
    symbols() ends, which differs from symbolLine() for a token that spans
    lines (such as a raw string).
*/
int FormatDocument::symbolEndLine(int index) const
{
    return this->lineOf(this->symbolEnd(index) - 1);
}

/*!
    Builds the text of the token at @a index of symbols().
*/
QByteArray FormatDocument::lexem(int index) const
{
    const Symbol & symbol = this->m_symbols.at(index);
    // Reads the token's bytes from the buffer it was lexed from, which the
    // token holds, not from the text that a splice may have replaced since.
    return symbol.source.mid(symbol.from, symbol.len);
}

/*!
    @fn Token FormatDocument::token(int index) const

    Builds the kind of the token at @a index of symbols(), or `NOTOKEN` for
    an index outside of them.
*/

/*!
    @fn int FormatDocument::match(int index) const

    Builds the index of the bracket that pairs with the bracket at @a index
    of symbols() (a parenthesis, a square bracket, or a brace), or -1 when
    the bracket has no pair.
*/


/*!
    Builds the index in symbols() of the first code token that starts at or
    after @a offset, or the count of symbols() when none does.
*/
int FormatDocument::symbolAfter(int offset) const
{
    int low = 0;
    int high = this->m_symbols.size();
    // Binary-searches `m_symbols` for the first token starting at `offset`.
    while (low < high) {
        const int middle = (low + high) / 2;
        // Advances past tokens ending strictly before `offset`.
        if (this->m_symbols.at(middle).from < offset) {
            low = middle + 1;
        } else {
            // Keeps `middle` as a candidate first symbol at or past `offset`.
            high = middle;
        }
    }
    return low;
}

/*!
    Builds the scope that holds the token at @a index of symbols(); for a
    brace, that is the scope around the one it opens or closes.
*/
FormatDocument::Scope FormatDocument::scopeOf(int index) const
{
    return Scope(this->m_scopes.at(index));
}

/*!
    Builds the scope that the brace at @a index of symbols() opens.
*/
FormatDocument::Scope FormatDocument::braceScope(int index) const
{
    return Scope(this->m_braceScopes.at(index));
}

/*!
    Builds the index in symbols() of the first code token that starts on the
    1-based @a line, or -1 when none does.
*/
int FormatDocument::firstSymbolOfLine(int line) const
{
    // Returns `-1` when `line` lies outside the indexed line range.
    if (line < 1 || line >= this->m_lineFirstSymbols.size()) {
        return -1;
    }
    return this->m_lineFirstSymbols.at(line);
}

/*!
    Builds the index in symbols() of the last code token that ends on the
    1-based @a line, or -1 when none does.
*/
int FormatDocument::lastSymbolOfLine(int line) const
{
    // Returns `-1` when `line` lies outside the indexed line range.
    if (line < 1 || line >= this->m_lineLastSymbols.size()) {
        return -1;
    }
    return this->m_lineLastSymbols.at(line);
}

/*!
    Tells whether the 1-based @a line belongs to a preprocessor directive.
*/
bool FormatDocument::isDirectiveLine(int line) const
{
    // Returns false when `line` is outside the analyzed directive mask.
    if (line < 1 || line >= this->m_directiveLines.size()) {
        return false;
    }
    return this->m_directiveLines.at(line);
}

/*!
    Tells whether a line of a preprocessor directive lies between the offsets
    @a from and @a to, the lines that hold them included; an edit that joins
    or moves code across such a line would break the directive.
*/
bool FormatDocument::spansDirective(
        int from,
        int to
    ) const
{
    const int last = this->lineOf(qMax(from, to));
    // Checks every source line overlapped by `[from, to]` for `#` directives.
    for (int line = this->lineOf(qMin(from, to)); line <= last; ++line) {
        // Stops immediately when any covered line is a preprocessor directive.
        if (this->isDirectiveLine(line)) {
            return true;
        }
    }
    return false;
}

/*!
    Builds the text of the comment at @a index of comments().
*/
QByteArray FormatDocument::commentText(int index) const
{
    const FormatComment & comment = this->m_comments.at(index);
    return this->m_text.mid(comment.offset, comment.length);
}

/*!
    Builds the 1-based number of the line where the comment at @a index of
    comments() starts.
*/
int FormatDocument::commentLine(int index) const
{
    return this->lineOf(this->m_comments.at(index).offset);
}

/*!
    Builds the 1-based number of the line where the comment at @a index
    of comments() ends.
*/
int FormatDocument::commentEndLine(int index) const
{
    const FormatComment & comment = this->m_comments.at(index);
    return this->lineOf(comment.offset + comment.length - 1);
}

/*!
    Tells whether the comment at @a index carries an inline setting.
*/
bool FormatDocument::isInlineConfigComment(int index) const
{
    const int offset = m_comments.at(index).offset;
    const int low = startsUpTo(m_inlineRanges, offset);
    return low > 0 && offset < m_inlineRanges.at(low - 1).second;
}

/*!
    Tells whether the comment at @a index is protected from formatting.
*/
bool FormatDocument::isProtectedComment(int index) const
{
    // Preserves comments carrying active inline configuration directives.
    if (this->isInlineConfigComment(index)) {
        return true;
    }
    const QByteArray text = this->commentText(index);
    return text.startsWith("#!")
        || text.contains("TRACE/")
        || text.contains("$QT_BEGIN_LICENSE")
        || text.contains("SPDX-License-Identifier:")
        || text.startsWith("/****");
}

/*!
    Builds the index in comments() of the first comment that starts at or
    after @a offset, or the count of comments() when none does.
*/
int FormatDocument::commentAfter(int offset) const
{
    int low = 0;
    int high = this->m_comments.size();
    // Binary-searches `m_comments` for the first comment at or after `offset`.
    while (low < high) {
        const int middle = low + (high - low) / 2;
        // Discards comments starting strictly before `offset`.
        if (this->m_comments.at(middle).offset < offset) {
            low = middle + 1;
        } else {
            // Keeps `middle` as a lower-bound candidate.
            high = middle;
        }
    }
    return low;
}

/*!
    Tells whether a comment starts between the offsets @a from and @a to.
*/
bool FormatDocument::hasCommentBetween(
        int from,
        int to
    ) const
{
    // Empty or inverted ranges contain no comments.
    if (to <= from) {
        return false;
    }
    const int first = this->commentAfter(from);
    return first < this->m_comments.size()
        && this->m_comments.at(first).offset < to;
}

/*!
    Tells whether a protected comment starts between the offsets @a from and
    @a to.
*/
bool FormatDocument::hasProtectedCommentBetween(
        int from,
        int to
    ) const
{
    // Empty or inverted ranges contain no protected comments.
    if (to <= from) {
        return false;
    }
    // Inspects each comment whose start falls inside `[from, to)`.
    const int commentsCount = this->m_comments.size();
    for (int i = this->commentAfter(from); i < commentsCount && this->m_comments.at(i).offset < to; ++i)
    {
        // Stops as soon as a protected comment appears inside the span.
        if (this->isProtectedComment(i)) {
            return true;
        }
    }
    return false;
}

/*!
    Tells whether any comment partially crosses either boundary of the
    half-open byte range [@a from, @a to).
*/
bool FormatDocument::overlapsComment(
        int from,
        int to
    ) const
{
    const int first = this->commentAfter(from);
    // Checks whether the comment starting before `from` extends past `from`.
    if (first > 0) {
        const FormatComment & previous = this->m_comments.at(first - 1);
        // Detects left-edge straddling across `from`.
        if (previous.offset < from
            && previous.offset + previous.length > from
        ) {
            return true;
        }
    }
    // Checks whether any comment inside the span extends past `to`.
    const int commentsCount = this->m_comments.size();
    for (int i = first; i < commentsCount && this->m_comments.at(i).offset < to; ++i)
    {
        const FormatComment & entry = this->m_comments.at(i);
        // Detects right-edge straddling across `to`.
        if (entry.offset + entry.length > to) {
            return true;
        }
    }
    return false;
}

/*!
    Tells whether the text between the offsets @a from and @a to is only
    spaces, tabs, carriage returns, and newlines.
*/
bool FormatDocument::isOnlyWhitespace(
        int from,
        int to
    ) const
{
    // Rejects the span at the first non-whitespace byte encountered.
    for (int i = from; i < to; ++i) {
        const char c = this->m_text.at(i);
        // Fails if `c` is not ASCII horizontal whitespace or line break.
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            return false;
        }
    }
    return true;
}

/*!
    Tells whether [@a from, @a to) holds only horizontal whitespace (plus line
    breaks when @a allowNewlines is set) and unprotected comments.
*/
bool FormatDocument::isCodeWhitespace(
        int from,
        int to,
        bool allowNewlines
    ) const
{
    int comment = this->commentAfter(from);
    // Steps back one entry when a comment straddles the `from` boundary.
    if (comment > 0
        && this->m_comments.at(comment - 1).offset + this->m_comments.at(
            comment - 1
        ).length
            > from
    ) {
        --comment;
    }
    int offset = from;
    // Walks `[from, to)`, allowing whitespace and unprotected comments only.
    while (offset < to) {
        // Advances `comment` past entries ending at or before `offset`.
        const int commentsCount = this->m_comments.size();
        while (comment < commentsCount
            && this->m_comments.at(comment).offset + this->m_comments.at(comment).length
                <= offset
        ) {
            ++comment;
        }
        // Consumes an unprotected comment body while enforcing newline policy.
        if (comment < this->m_comments.size()
            && this->m_comments.at(comment).offset <= offset
            && ! this->isProtectedComment(comment)
        ) {
            const int end = qMin(
                to,
                this->m_comments.at(comment).offset
                    + this->m_comments.at(comment).length
            );
            // Scans comment bytes so disallowed newlines still reject.
            while (offset < end) {
                const char c = this->m_text.at(offset);
                // Rejects multi-line comments when newlines are forbidden.
                if ( ! allowNewlines && (c == '\r' || c == '\n')) {
                    return false;
                }
                ++offset;
            }
            continue;
        }
        const char c = this->m_text.at(offset);
        // Fails if a byte outside unprotected comments is non-whitespace.
        if (c != ' '
            && c != '\t'
            && ( ! allowNewlines
                || (c != '\r'
                    && c != '\n'
                )
            )
        ) {
            return false;
        }
        ++offset;
    }
    return true;
}

/*!
    Builds the slice [@a from, @a to) with unprotected comments hidden from
    code layout: when @a keepWidth is set, comment bytes become spaces so
    column widths stay intact; otherwise unprotected comments are omitted.
    The note held between the arguments of a call is left out, and then
    takes the room it had:

    ```cpp
    foo(a, b)
    foo(a          , b)
    ```
*/
QByteArray FormatDocument::codeSlice(
        int from,
        int to,
        bool keepWidth
    ) const
{
    from = qBound(0, from, this->m_text.size());
    to = qBound(from, to, this->m_text.size());
    int comment = this->commentAfter(from);
    // Steps back when an existing comment starts before `from` and covers it.
    if (comment > 0
        && this->m_comments.at(comment - 1).offset + this->m_comments.at(
            comment - 1
        ).length
            > from
    ) {
        --comment;
    }
    // Returns the raw substring fast when no comment overlaps `[from, to)`.
    if (comment >= this->m_comments.size()
        || this->m_comments.at(comment).offset >= to
    ) {
        return this->m_text.mid(from, to - from);
    }

    QByteArray result;
    result.reserve(to - from);
    int offset = from;
    // Copies code bytes while blanking or eliding unprotected comments.
    while (offset < to) {
        // Skips comments that ended at or before `offset`.
        const int commentsCount = this->m_comments.size();
        while (comment < commentsCount
            && this->m_comments.at(comment).offset + this->m_comments.at(comment).length
                <= offset
        ) {
            ++comment;
        }
        // Copies the trailing code segment when no further comment lies inside.
        if (comment >= this->m_comments.size()
            || this->m_comments.at(comment).offset >= to
        ) {
            result += this->m_text.mid(offset, to - offset);
            break;
        }
        const FormatComment & entry = this->m_comments.at(comment);
        // Copies plain code bytes up to the next comment start.
        if (offset < entry.offset) {
            result += this->m_text.mid(offset, entry.offset - offset);
            offset = entry.offset;
        }
        const int end = qMin(to, entry.offset + entry.length);
        // Copies protected comments verbatim without width or text changes.
        if (this->isProtectedComment(comment)) {
            result += this->m_text.mid(offset, end - offset);
            offset = end;
            continue;
        }
        // Masks comment bytes with spaces to preserve source column alignment.
        if (keepWidth) {
            // Preserves line breaks while turning comment characters to spaces.
            for (; offset < end; ++offset) {
                const char c = this->m_text.at(offset);
                result += (c == '\r' || c == '\n') ? c : ' ';
            }
            continue;
        }
        const bool internalNewline =
            this->m_text.mid(offset, end - offset).contains('\n');
        // Inserts a separating space if dropping the comment merges tokens.
        if ( ! internalNewline
            && end < to
            && ! result.isEmpty()
            && ! QByteArray(" \t\r\n"
                "([{").contains(result.at(result.size() - 1))
            && ! QByteArray(" \t\r\n"
                ")]},;").contains(this->m_text.at(end))
        ) {
            result += ' ';
        }
        // Retains embedded line breaks from stripped multi-line comments.
        if (internalNewline) {
            // Copies only `\r` and `\n` characters to keep line numbering.
            for (int k = offset; k < end; ++k) {
                const char c = this->m_text.at(k);
                // Emits line-ending bytes from the stripped comment block.
                if (c == '\r' || c == '\n') {
                    result += c;
                }
            }
        }
        offset = end;
        // Collapses redundant horizontal spaces immediately after the comment.
        if ( ! internalNewline
            && ! result.isEmpty()
            && (result.endsWith(' ')
                || result.endsWith('\t')
            )
        ) {
            // Consumes horizontal whitespace trailing an inline block comment.
            while (offset < to
                && (this->m_text.at(offset) == ' '
                    || this->m_text.at(offset) == '\t'
                )
            ) {
                ++offset;
            }
        }
    }
    return result;
}

/*!
    Builds the 1-based @a line with unprotected comments replaced by spaces,
    keeping line width unchanged while hiding comment text from line checks.
*/
QByteArray FormatDocument::codeLineText(int line) const
{
    // Returns empty bytes when `line` is out of bounds.
    if (line < 1 || line > this->m_lineStarts.size()) {
        return QByteArray();
    }
    const int start = this->lineStart(line);
    int end = this->lineEnd(line);
    // Excludes trailing `\r` from CRLF lines before building the slice.
    if (end > start && this->m_text.at(end - 1) == '\r') {
        --end;
    }
    return this->codeSlice(start, end, true);
}

/*!
    Limits the edits and the issues to the 1-based, inclusive line @a ranges;
    an empty list selects the whole text.
*/
void FormatDocument::setLineRanges(const QVector<QPair<int, int > > & ranges)
{
    this->m_ranges = ranges;
}

/*!
    Tells whether the 1-based @a line is selected for formatting.
*/
bool FormatDocument::isLineSelected(int line) const
{
    // Rejects lines wholly enclosed by an off formatting directive region.
    if ( ! m_disabledRanges.isEmpty()
        && this->isFormattingDisabled(this->lineStart(line))
        && this->isFormattingDisabled(this->lineEnd(line))
    ) {
        return false;
    }
    // Selects every line when no line-range filter was supplied.
    if (this->m_ranges.isEmpty()) {
        return true;
    }
    // Checks whether `line` falls inside any requested inclusive range.
    const int rangesCount = this->m_ranges.size();
    for (int i = 0; i < rangesCount; ++i) {
        // Returns true at the first inclusive `[first, second]` match.
        if (line >= this->m_ranges.at(i).first
            && line <= this->m_ranges.at(i).second
        ) {
            return true;
        }
    }
    return false;
}

/*!
    Tells whether @a offset is inside a disabled formatting range.
*/
bool FormatDocument::isFormattingDisabled(int offset) const
{
    const int low = startsUpTo(m_disabledRanges, offset);
    return low > 0 && offset < m_disabledRanges.at(low - 1).second;
}

bool FormatDocument::isOffsetEditable(
        int offset,
        int length
    ) const
{
    // Requires the target offset line itself to be selected for edits.
    if ( ! this->isLineSelected(this->lineOf(offset))) {
        return false;
    }
    int low = 0;
    int high = m_inlineRanges.size();
    // Binary-searches protected inline ranges for one that may intersect.
    while (low < high) {
        const int middle = low + (high - low) / 2;
        // Skips inline ranges ending at or before `offset`.
        if (m_inlineRanges.at(middle).second <= offset) {
            low = middle + 1;
        } else {
            // Keeps `middle` as the earliest possibly overlapping range.
            high = middle;
        }
    }
    // Forbids editing inside a protected inline configuration directive span.
    if (low < m_inlineRanges.size()) {
        const QPair<int, int > & range = m_inlineRanges.at(low);
        // Rejects zero-length insertions inside or spans crossing the range.
        if ((length == 0
                && offset > range.first
                && offset < range.second
            )
            || (length > 0
                && offset < range.second
                && offset + length > range.first
            )
        ) {
            return false;
        }
    }
    return true;
}

/*!
    Tells whether [@a offset, @a offset + @a length) lies on a selected line
    and outside disabled or inline-configuration ranges.
*/
bool FormatDocument::isSpanEditable(
        int offset,
        int length
    ) const
{
    // Rejects negative or out-of-bounds spans safely.
    if (offset < 0 || length < 0 || offset > m_text.size() - length) {
        return false;
    }
    // Rejects spans whose start or inclusive end sits in a disabled block.
    if (this->isFormattingDisabled(offset)
        || (length > 0
            && this->isFormattingDisabled(offset + length - 1)
        )
    ) {
        return false;
    }
    return this->isOffsetEditable(offset, length);
}

/*!
    Replaces the buffer with @a text after code formatting finishes and
    optionally refreshes tokens and comments once for comment checks.
*/
void FormatDocument::resetTextAndAnalyze(
        const QByteArray & text,
        bool reanalyze)
{
    // Skips work when the formatted buffer already equals `text`.
    if (m_text == text) {
        return;
    }
    m_text = text;
    m_ruleCaches.clear();
    m_codeNames.clear();
    m_codeNamesBuilt = false;
    m_commentChanged = false;
    // Re-lexes tokens and refreshes inline directives when requested.
    if (reanalyze) {
        this->analyze();
        // Reloads inline config markers if the updated buffer mentions any.
        if (m_inlineConfigured || text.contains("Format rule")
            || text.contains('@'))
        {
            QString ignoredError;
            this->setInlineConfiguration(m_config, &ignoredError);
        }
    }
}

void FormatDocument::spliceTextKeepTokens(
        int offset,
        int length,
        const QByteArray & text)
{
    // Guards against invalid or out-of-bounds splice arguments.
    if (offset < 0 || length < 0 || offset > m_text.size() - length) {
        return;
    }
    // Avoids dirtying caches when the spliced bytes are identical.
    if (m_text.mid(offset, length) == text) {
        return;
    }

    const int line = this->lineOf(offset);
    const int oldLineStart = this->lineStart(line);
    const int oldEnd = offset + length;
    const int deltaBytes = text.size() - length;
    const int removedNewlines = m_text.mid(offset, length).count('\n');
    const int deltaLines = text.count('\n') - removedNewlines;

    m_text.replace(offset, length, text);
    this->m_lineHint = -1;

    // Updates line starts around `[offset, offset + text.size())` without
    // scanning the full file again.
    QVector<int > insertedStarts;
    // Collects offsets of every newline introduced by the replacement `text`.
    const int textCount = text.size();
    for (int i = 0; i < textCount; ++i) {
        // Records the start offset immediately following each inserted `\n`.
        if (text.at(i) == '\n') {
            insertedStarts.append(offset + i + 1);
        }
    }
    // Removes line-start entries corresponding to deleted newlines.
    if (removedNewlines > 0 && line < m_lineStarts.size()) {
        const int eraseCount = qMin(
            removedNewlines,
            m_lineStarts.size() - line
        );
        m_lineStarts.remove(line, eraseCount);
    }
    // Inserts new line-start entries for newlines added by `text`.
    const int insertedStartsCount = insertedStarts.size();
    for (int i = 0; i < insertedStartsCount; ++i) {
        m_lineStarts.insert(line + i, insertedStarts.at(i));
    }
    // Shifts subsequent line start offsets by the net byte length delta.
    const int lineStartsCount = m_lineStarts.size();
    const int insertedStartsTotal = insertedStarts.size();
    for (int k = line + insertedStartsTotal; k < lineStartsCount; ++k) {
        m_lineStarts[k] += deltaBytes;
    }

    // Updates per-line symbol tables and issue ranges when line count changes.
    if (deltaLines != 0) {
        const int symLinePos = (offset == oldLineStart && deltaLines > 0)
            ? line : qMin(line + 1, m_lineFirstSymbols.size());
        // Inserts blank per-line metadata entries or removes deleted ones.
        if (deltaLines > 0) {
            m_lineFirstSymbols.insert(symLinePos, deltaLines, -1);
            m_lineLastSymbols.insert(symLinePos, deltaLines, -1);
            m_directiveLines.insert(symLinePos, deltaLines, false);
        } else {
            // Erases per-line symbol placeholders for removed lines.
            const int eraseAt = qMin(line + 1, m_lineFirstSymbols.size());
            const int count = qMin(
                -deltaLines,
                m_lineFirstSymbols.size() - eraseAt
            );
            // Removes only as many entries as remain at `eraseAt`.
            if (count > 0) {
                m_lineFirstSymbols.remove(eraseAt, count);
                m_lineLastSymbols.remove(eraseAt, count);
                m_directiveLines.remove(eraseAt, count);
            }
        }
        const int shiftLine = (offset == oldLineStart) ? line - 1 : line;
        // Adjusts active selected line ranges for inserted or deleted lines.
        const int rangesCount = m_ranges.size();
        for (int r = 0; r < rangesCount; ++r) {
            QPair<int, int > *range = &(m_ranges[r]);
            // Shifts ranges starting below the splice or stretches straddlers.
            if (shiftLine < range->first) {
                range->first += deltaLines;
                range->second += deltaLines;
            } else if (shiftLine <= range->second) {
                // Extends or shrinks the closing bound when splicing inside.
                range->second += deltaLines;
            }
        }
        FormatDocument::shiftIssues(&m_issues, shiftLine, deltaLines);
        FormatDocument::shiftIssues(&m_requests, shiftLine, deltaLines);
    }

    // Rebinds all lexed symbol views and shifts downstream token offsets.
    const int symbolsCount = m_symbols.size();
    for (int s = 0; s < symbolsCount; ++s) {
        Symbol *sym = &(m_symbols[s]);
        sym->source = m_text;
        // Advances symbols starting at or after the replaced byte span.
        if (sym->from >= oldEnd || (length == 0 && sym->from >= offset)) {
            sym->from += deltaBytes;
            sym->lineNum += deltaLines;
        }
    }

    // Shifts comment spans after the edit and resizes enclosing comments.
    const int commentsCount = m_comments.size();
    for (int c = 0; c < commentsCount; ++c) {
        FormatComment *comment = &(m_comments[c]);
        // Shifts later comments or adjusts the length of an edited comment.
        if (comment->offset >= oldEnd
            || (length == 0
                && comment->offset >= offset
            )
        ) {
            comment->offset += deltaBytes;
        } else if (comment->offset <= offset
            && oldEnd <= comment->offset + comment->length
        ) {
            // Grows or shrinks the comment containing `[offset, oldEnd)`.
            comment->length += deltaBytes;
        }
    }

    // Shifts cached inline configuration region end offsets past the splice.
    const int fileConfigRegionsCount = m_fileConfigRegions.size();
    for (int i = 0; i < fileConfigRegionsCount; ++i) {
        // Moves boundary offsets that fall at or after the edit end.
        if (m_fileConfigRegions.at(i).first >= oldEnd
            || (length == 0
                && m_fileConfigRegions.at(i).first >= offset
            )
        ) {
            m_fileConfigRegions[i].first += deltaBytes;
        }
    }
    QVector<QPair<int, int > > *inlineLists[] = {
        &m_inlineRanges,
        &m_disabledRanges
    };
    // Shifts both protected inline-directive and off-region byte spans.
    for (int l = 0; l < 2; ++l) {
        // Updates every range entry in the active list by `deltaBytes`.
        const int inlineListsCount = inlineLists[l]->size();
        for (int i = 0; i < inlineListsCount; ++i) {
            QPair<int, int > *range = &((*inlineLists[l])[i]);
            // Shifts range starts strictly after the insertion point.
            if (range->first > offset
                || (range->first == offset
                    && length == 0
                )
            ) {
                range->first += deltaBytes;
            }
            // Shifts range ends located at or past the old splice end.
            if (range->second >= oldEnd) {
                range->second += deltaBytes;
            }
        }
    }
    m_ruleCaches.clear();
    m_commentChanged = true;
}

/*!
    Rewrites the @a length bytes inside a comment at @a offset with @a text
    without queueing delayed edits or re-lexing C++ code tokens.
*/
bool FormatDocument::rewriteCommentSpan(
        int offset,
        int length,
        const QByteArray & text)
{
    // Skips edits targeting uneditable or selected-out byte ranges.
    if ( ! this->isOffsetEditable(offset, length)) {
        return false;
    }
    // Reports no change when the target bytes already equal `text`.
    if (m_text.mid(offset, length) == text) {
        return false;
    }
    this->spliceTextKeepTokens(offset, length, text);
    return true;
}

/*!
    Moves a trailing comment removed at @a removeFrom .. @a removeLength onto
    its own line at @a insertOffset as @a leadingLine without re-lexing code.

    ```cpp
    // Before: int count = 0; // Total count.
    // After:  // Total count.
    //         int count = 0;
    ```
*/
bool FormatDocument::promoteTrailingComment(
        int removeFrom,
        int removeLength,
        int insertOffset,
        const QByteArray & leadingLine)
{
    // Rejects invalid orderings or uneditable source and destination spans.
    if (insertOffset > removeFrom
        || ! this->isOffsetEditable(removeFrom, removeLength)
        || ! this->isOffsetEditable(insertOffset, 0)
    ) {
        return false;
    }
    int movedIndex = -1;
    // Locates the comment entry inside `[removeFrom, removeFrom + len)`.
    const int commentsCount = m_comments.size();
    for (int i = 0; i < commentsCount; ++i) {
        const FormatComment & c = m_comments.at(i);
        // Picks the first comment starting inside the removal span.
        if (c.offset >= removeFrom
            && c.offset < removeFrom + removeLength
        ) {
            movedIndex = i;
            break;
        }
    }
    // Aborts when no tracked comment entry sits in the removal range.
    if (movedIndex < 0) {
        return false;
    }
    const FormatComment::Kind movedKind = m_comments.at(movedIndex).kind;
    this->spliceTextKeepTokens(removeFrom, removeLength, QByteArray());

    // Parks the removed entry at `insertOffset` before splicing the
    // leading line so later offset shifts do not double-count it, then
    // places it in order.
    m_comments[movedIndex].offset = insertOffset;
    m_comments[movedIndex].length = 0;
    this->spliceTextKeepTokens(insertOffset, 0, leadingLine);

    int ws = 0;
    // Measures leading indentation bytes on the inserted comment line.
    const int leadingLineCount = leadingLine.size();
    while (ws < leadingLineCount
        && (leadingLine.at(ws) == ' '
            || leadingLine.at(ws) == '\t'
        )
    ) {
        ++ws;
    }
    int cleanLen = leadingLine.size() - ws;
    // Strips trailing newline bytes so `length` covers comment text only.
    while (cleanLen > 0
        && (leadingLine.at(ws + cleanLen - 1) == '\n'
            || leadingLine.at(ws + cleanLen - 1) == '\r'
        )
    ) {
        --cleanLen;
    }
    m_comments[movedIndex].offset = insertOffset + ws;
    m_comments[movedIndex].length = cleanLen;
    m_comments[movedIndex].kind = movedKind;
    m_comments[movedIndex].trailing = false;
    // Bubbles the promoted entry backward to keep `m_comments` offset-sorted.
    while (movedIndex > 0
        && m_comments.at(movedIndex - 1).offset
            > m_comments.at(movedIndex).offset
    ) {
        m_comments.swap(movedIndex - 1, movedIndex);
        --movedIndex;
    }
    return true;
}

/*!
    Records an issue of @a rule at @a offset that the rule cannot fix on its
    own, with @a message, which prints to the error output when @a isError
    is set; an issue on a line that is not selected is dropped.
*/
void FormatDocument::report(
        int offset,
        const char *rule,
        const QString & message,
        bool isError)
{
    const int line = this->lineOf(offset);
    // Drops diagnostics on disabled spans or unselected diff lines.
    if (this->isFormattingDisabled(offset)
        || ! this->isLineSelected(line)
    ) {
        return;
    }
    FormatIssue issue(
        line,
        QByteArray(rule),
        message
    );
    issue.isError = isError;
    this->m_issues.append(issue);
}

/*!
    Asks the agent (in agent mode, see agentMode()) to handle @a message for
    the @a lineCount lines from the one at @a offset, as the rule @a rule
    names, each line within @a columnLimit columns when it is not 0; a
    request already asked for the same lines is not asked again.
*/
void FormatDocument::request(
        int offset,
        const char *rule,
        const QString & message,
        int lineCount,
        int columnLimit)
{
    const int line = this->lineOf(offset);
    // Ignores agent requests outside agent mode or on disabled
    // or unselected code.
    if ( ! this->m_agentMode
        || this->isFormattingDisabled(offset)
        || ! this->isLineSelected(line)
    ) {
        return;
    }
    const FormatIssue asked(
        line,
        QByteArray(rule),
        message,
        line + qMax(lineCount, 1) - 1,
        columnLimit
    );
    // Deduplicates identical rule requests emitted on the same line.
    const int requestsCount = this->m_requests.size();
    for (int i = 0; i < requestsCount; ++i) {
        const FormatIssue & other = this->m_requests.at(i);
        // Stops early when an identical agent request is already queued.
        if (other.line == asked.line
            && other.rule == asked.rule
            && other.message == asked.message
        ) {
            return;
        }
    }
    this->m_requests.append(asked);
}

/*!
    Drops the issues after the first @a count ones.
*/
void FormatDocument::truncateIssues(int count)
{
    // Pops trailing issues until `m_issues` shrinks to `count`.
    while (this->m_issues.size() > count) {
        this->m_issues.removeLast();
    }
}

/*!
    Starts the pass @a pass of a rule over the document (0 for the first
    one); the first pass also forgets the lines that the previous rule's
    replacements took (see onSetting()).
*/
void FormatDocument::setPass(int pass)
{
    this->m_pass = pass;
    // Clears per-rule replaced-line memory at the start of a new rule's passes.
    if (pass == 0) {
        this->m_replacedLines.clear();
    }
}

/*!
    Builds the spacing to follow at the token at @a index for @a setting; a
    null spacing (see FormatSpacing::isNull()) means a replacement by
    regular expression took the token's line (stored into @a replacedLine when
    non-null), hence the caller skips it.
*/
FormatSpacing FormatDocument::onSetting(
        const FormatSpacing & setting,
        int index,
        QByteArray *replacedLine)
{
    // Returns plain token spacings unchanged when no regex rule is attached.
    if ( ! setting.isRegExp()) {
        return setting;
    }
    FormatSpacing fallback = setting;
    fallback.pattern = QRegularExpression();
    fallback.replacement = Config::Replacement();
    const int line = this->symbolLine(index);
    // Skips tokens on lines already rewritten by an earlier regex replacement.
    if (this->m_replacedLines.contains(line)) {
        return FormatSpacing();
    }
    // Falls back to plain spacing rules on follow-up passes after pass 0.
    if (this->m_pass > 0) {
        return fallback;
    }
    const QByteArray text = this->lineText(line);
    const QString decoded = QString::fromUtf8(text);
    // Falls back to non-regex spacing when the line does not match `pattern`.
    if ( ! setting.pattern.match(decoded).hasMatch()) {
        return fallback;
    }
    const QString replaced = setting.replacement.apply(
        setting.pattern,
        decoded
    );
    // Outputs the rewritten UTF-8 line only when substitution changed it.
    if (replaced != decoded && replacedLine) {
        *replacedLine = replaced.toUtf8();
    }
    this->m_replacedLines.insert(line);
    return FormatSpacing();
}

/*!
    Moves @a issues by @a delta lines for an edit on the line @a line: an
    issue below it moves whole, and one whose range holds that line grows
    or shrinks with it.
*/
void FormatDocument::shiftIssues(
        QList<FormatIssue > *issues,
        int line,
        int delta)
{
    // Updates line numbers on each issue located at or below `line`.
    const int issuesCount = issues->size();
    for (int k = 0; k < issuesCount; ++k) {
        FormatIssue *issue = &((*issues)[k]);
        // Shifts issues strictly below `line` or resizes spanning ranges.
        if (issue->line > line) {
            issue->line += delta;
            issue->endLine += delta;
        } else if (issue->endLine >= line) {
            // Adjusts the end line when `line` lies within the issue span.
            issue->endLine = qMax(issue->line, issue->endLine + delta);
        }
    }
}

/*!
    Tells whether the document is a header: its file name ends in `.h`,
    `.hh`, `.hpp`, `.hxx` or `.h++`, or has no suffix at all, like the
    forwarding headers (`QString`); a document without a path counts as one.
*/
bool FormatDocument::isHeader() const
{
    const QString suffix = QFileInfo(this->m_path).suffix().toLower();
    return suffix.isEmpty()
        || suffix == QLL("h")
        || suffix == QLL("hh")
        || suffix == QLL("hpp")
        || suffix == QLL("hxx")
        || suffix == QLL("h++");
}

static QString findHeader(const QStringList &folders, const QString &name)
{
    // Checks each candidate search directory in include resolution order.
    const int foldersCount = folders.size();
    for (int i = 0; i < foldersCount; ++i) {
        const QString candidate = QDir(folders.at(i)).filePath(name);
        // Returns the cleaned path of the first existing file match.
        if (QFileInfo(candidate).isFile()) {
            return QDir::cleanPath(candidate);
        }
    }
    return QString();
}

/*!
    Finds the header that the quoted include @a name names, the way a
    compiler does: next to the document's file first, then in each folder of
    includePaths(), in order; an empty string when none holds it.
*/
QString FormatDocument::findInclude(const QString & name) const
{
    QStringList folders;
    // Searches the document's own directory before configured include dirs.
    if ( ! this->m_path.isEmpty()) {
        folders << QFileInfo(this->m_path).absolutePath();
    }
    folders << this->m_includePaths;
    const QString found = findHeader(folders, name);
    // Class lookup still needs project headers when macro scanning is off.
    if (found.isEmpty() && m_fileConfig.macroExpand == FormatFileConfig::MacroOff
        && ! m_fileConfig.compilers.isEmpty())
    {
        return findHeader(FormatProjectPaths::includePaths(
            m_path, m_fileConfig.root, m_fileConfig.compilers, m_config.qmake
        ), name);
    }
    return found;
}

/*!
    Lists the names that the quoted `#include` lines of the document name,
    in order (`"./widget.h"` gives `./widget.h`).
*/
QStringList FormatDocument::quotedIncludes() const
{
    QStringList names;
    const QRegularExpression include(
        QString(QLL("^\\s*#\\s*include\\s*\"([^\"]+)\"")),
        QRegularExpression::MultilineOption
    );
    QRegularExpressionMatchIterator found = include.globalMatch(
        QString::fromUtf8(this->m_text)
    );
    // Collects captured file paths from each quoted `#include` line in order.
    while (found.hasNext()) {
        names << found.next().captured(1);
    }
    return names;
}
