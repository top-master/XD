// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./class-relations.h"

#include "../format-document.h"
#include "../format-line-spec.h"
#include "./class-helpers.h"
#include "./code-helpers.h"
#include "./condition-context.h"
#include "./layout-helpers.h"
#include "./scope-conditions.h"

#include "config-cache.h"
#include "config-choice.h"
#include "config-condition.h"

#include <QtCore/QByteArray>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QScopedPointer>
#include <QtCore/QSharedPointer>
#include <QtCore/QString>

namespace FormatRelations {

static bool superIsBase(
        const FormatDocument *document,
        int brace,
        const QByteArray &base);
static bool isNewClass(
        const FormatDocument *document,
        int brace);
static bool isNeeded(
        const FormatDocument *document,
        int brace,
        const QByteArray &base);
static bool willHaveSuper(
        const FormatDocument *document,
        int brace,
        const QByteArray &base,
        const FormatConfig &config);

class FormatSuperContext : public FormatConditionContext
{
    typedef FormatConditionContext super;
public:

    inline FormatSuperContext(
            const FormatDocument *document,
            int brace,
            const QByteArray &base,
            const FormatConfig *runConfig = Q_NULLPTR,
            const FormatDocument *place = Q_NULLPTR,
            int token = -1)
        : m_document(document), m_brace(brace), m_base(base)
        , m_runConfig(runConfig), m_place(place ? place : document)
        , m_token(token >= 0 ? token : brace) {}

    inline QStringList onNames() const Q_DECL_OVERRIDE_IL
    { return FormatFileConfig::superConditionNames() + FormatScopeConditions::names(); }

    inline const FormatFileConfig *fileConfig() const Q_DECL_OVERRIDE_IL
    { return &m_place->configAt(m_place->symbols().at(m_token).from); }

    inline bool argumentCount(
            int depth,
            int argument,
            qreal *count
        ) const Q_DECL_OVERRIDE_IL
    {
        FormatScopeConditions conditions(m_place);
        *count = conditions.argumentCount(m_token, depth, argument);
        return true;
    }

    inline bool spaceRemaining(qreal *percent) const Q_DECL_OVERRIDE_IL
    {
        FormatScopeConditions conditions(m_place);
        *percent = conditions.spaceRemaining(m_token);
        return true;
    }

    inline bool isTarget(
            const QString & kind,
            bool *value
        ) const Q_DECL_OVERRIDE_IL
    {
        FormatScopeConditions conditions(m_place);
        return conditions.targetIs(m_token, kind, value);
    }

    inline bool predicate(
            const QString &name,
            bool *value
        ) const Q_DECL_OVERRIDE_IL
    {
        Config::Cache::skip();
        // Resolves `isNewClass`, `isNeeded`, `hasSuperTypedef`, or scope flag.
        if (name == QLL("isNewClass")) {
            *value = isNewClass(m_document, m_brace);
        } else if (name == QLL("isNeeded")) {
            // Reports whether qualified base references require `typedef super`.
            *value = isNeeded(m_document, m_brace, m_base);
        } else if (name == QLL("hasSuperTypedef")) {
            // Checks existing `super` typedef or predicts planned insertion.
            *value = superIsBase(m_document, m_brace, m_base);
            // Predicts pending `super` typedef when editing
            // isn't already there.
            if ( ! *value && m_runConfig) {
                *value = willHaveSuper(
                    m_document,
                    m_brace,
                    m_base,
                    *m_runConfig
                );
            }
        } else {
            // Delegates generic scope predicates to `FormatScopeConditions`.
            FormatScopeConditions conditions(m_place);
            return conditions.nameHolds(m_token, name, value);
        }
        return true;
    }

private:
    const FormatDocument *m_document;
    int m_brace;
    QByteArray m_base;
    const FormatConfig *m_runConfig;
    const FormatDocument *m_place;
    int m_token;
};

static QString cleanPath(const QString &path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

/*!
    Finds sibling header and source files and quoted `#include` targets.
*/
QStringList relatedFiles(
        const FormatDocument *document,
        const FormatFileConfig &fileConfig)
{
    // Returns empty when scanning an unsaved or in-memory buffer.
    if (document->path().isEmpty()) {
        return QStringList();
    }
    const QFileInfo current(document->path());
    QString stem = current.completeBaseName();
    // Strips `_p` private-header suffix so `foo_p.h` pairs with `foo.h`.
    if (stem.endsWith(QLL("_p"))) {
        stem.chop(2);
    }
    const QFileInfoList entries = current.dir().entryInfoList(
        QDir::Files,
        QDir::Name
    );
    QStringList paths;
    // Collects same-directory files sharing `stem` accepted by extensions.
    const int entriesCount = entries.size();
    for (int i = 0; i < entriesCount; ++i) {
        const QFileInfo entry = entries.at(i);
        // Appends matching stem or `_p` sibling other than `document` itself.
        if ((entry.completeBaseName() == stem
                || entry.completeBaseName() == stem + QLL("_p")
            )
            && fileConfig.acceptsFile(entry.fileName())
            && cleanPath(entry.filePath()) != cleanPath(document->path())
        ) {
            paths << entry.absoluteFilePath();
        }
    }
    const QStringList includes = document->quotedIncludes();
    // Appends resolvable quoted `#include` paths accepted by `fileConfig`.
    const int includesCount = includes.size();
    for (int i = 0; i < includesCount; ++i) {
        const QString path = document->findInclude(includes.at(i));
        // Deduplicates resolved include files before appending to `paths`.
        if ( ! path.isEmpty()
            && fileConfig.acceptsFile(path)
            && ! paths.contains(path)
            && cleanPath(path) != cleanPath(document->path())
        ) {
            paths << path;
        }
    }
    return paths;
}

/*!
    Reads and parses a related file, loading config and line
    selection if requested.
*/
FormatDocument *readRelated(
        const QString &path,
        const FormatConfig &config,
        bool withSelection)
{
    const QString snap = config.snapshots.value(cleanPath(path), path);
    QByteArray text;
    {
        QFile file(snap);
        // Returns null when the snapshot or related file cannot be opened.
        if ( ! file.open(QIODevice::ReadOnly)) {
            return Q_NULLPTR;
        }
        text = file.readAll();
        file.close();
    }
    QScopedPointer<FormatDocument > document(new FormatDocument(
        text,
        path,
        config.includePaths,
        config.snapshots
    ));
    document->setFormatConfig(config);
    // Returns immediately when only raw symbol and class structure is needed.
    if ( ! withSelection) {
        return document.take();
    }
    FormatFileConfig fileConfig;
    QString error;
    // Aborts if folder configuration fails to load for the related file.
    if ( ! FormatFileConfig::load(path, config, &fileConfig, &error)) {
        return Q_NULLPTR;
    }
    document->setConfig(fileConfig);
    QStringList includePaths = config.includePaths;
    const QStringList configuredPaths = fileConfig.resolvedIncludePaths();
    const int configuredPathsCount = configuredPaths.size();
    for (int i = 0; i < configuredPathsCount; ++i) {
        if ( ! includePaths.contains(configuredPaths.at(i))) {
            includePaths << configuredPaths.at(i);
        }
    }
    const int projectPathsCount = fileConfig.projectIncludePaths.size();
    for (int i = 0; i < projectPathsCount; ++i) {
        if ( ! includePaths.contains(fileConfig.projectIncludePaths.at(i))) {
            includePaths << fileConfig.projectIncludePaths.at(i);
        }
    }
    document->setIncludePaths(includePaths);
    // Evaluates inline `@Format rule` blocks when present in `text`.
    if ((text.contains("Format rule")
            || text.contains('@')
        )
        && ! document->setInlineConfiguration(config, &error)
    ) {
        return Q_NULLPTR;
    }
    const QString key = cleanPath(path);
    bool scheduled = false;
    // Checks whether `path` belongs to the scheduled file batch.
    const int scheduledFilesCount = config.scheduledFiles.size();
    for (int i = 0; i < scheduledFilesCount; ++i) {
        // Sets `scheduled` when normalized entry path matches `key`.
        if (cleanPath(config.scheduledFiles.at(i)) == key) {
            scheduled = true;
            break;
        }
    }
    const QStringList specs = config.fileLineSpecs.value(
        key,
        scheduled ? config.lineSpecs : QStringList()
    );
    // Resolves active `--lines` specs onto `document` when non-empty.
    if ( ! specs.isEmpty()) {
        QList<QByteArray > lines = text.split('\n');
        // Drops empty trailing split element after a final newline byte.
        if (text.endsWith('\n')) {
            lines.removeLast();
        }
        QVector<QPair<int, int > > ranges;
        // Marks an empty sentinel range if resolving line specs failed.
        if ( ! FormatLineSpec::resolveAll(specs, lines, &ranges, &error)) {
            ranges.clear();
            ranges.append(qMakePair(0, 0));
        }
        document->setLineRanges(ranges);
    }
    return document.take();
}

/*!
    Matches qualified or unqualified base specifier ending
    before `::` at `first`.
*/
int matchBase(
        const FormatDocument *document,
        int first,
        const QByteArray &base,
        bool allowGlobal)
{
    // Ensures `first` starts at a valid qualifier root, never mid-chain.
    if ((document->token(first) != IDENTIFIER
            && document->token(first) != SCOPE
        )
        || (document->token(first) == IDENTIFIER
            && first > 0
            && document->token(first - 1) == SCOPE
        )
        || (document->token(first) == SCOPE
            && (document->token(first - 1) == IDENTIFIER
                || document->token(first - 1) == RANGLE
                || document->token(first - 1) == GTGT
            )
        )
    ) {
        return -1;
    }
    const FormatDocument baseDocument(base);
    // Aborts when `base` fails to tokenize into valid symbols.
    if (baseDocument.symbols().isEmpty()) {
        return -1;
    }
    QList<int > starts;
    starts << 0;
    int depth = 0;
    // Collects top-level `::` segment starts in `baseDocument`.
    const int symbolsCount = baseDocument.symbols().size();
    for (int i = 0; i < symbolsCount; ++i) {
        const Token token = baseDocument.token(i);
        // Tracks angle depth so `::` inside template args stays grouped.
        if (token == LANGLE) {
            ++depth;
        } else if (token == RANGLE) {
            // Decrements template angle bracket depth by one.
            --depth;
        } else if (token == GTGT) {
            // Decrements template angle bracket depth by two on `>>`.
            depth -= 2;
        } else if (token == SCOPE && depth == 0) {
            // Records segment start right after top-level `::` separator.
            starts << i + 1;
        }
    }
    // Tries matching full or suffix qualifier paths ending at `::`.
    const int startsCount = starts.size();
    for (int candidate = 0; candidate < startsCount; ++candidate) {
        int last = first;
        // Accepts leading global `::` only at full root when permitted.
        if (document->token(first) == SCOPE
            && baseDocument.token(starts.at(candidate)) != SCOPE
        ) {
            // Skips non-root suffixes or global matches when disabled.
            if (starts.at(candidate) != 0 || ! allowGlobal) {
                continue;
            }
            ++last;
        }
        bool matches = true;
        // Compares each token lexeme in the candidate suffix slice against doc.
        const int symbolsTotal = baseDocument.symbols().size();
        for (int i = starts.at(candidate); i < symbolsTotal; ++i, ++last) {
            // Fails match as soon as bounds or token spellings diverge.
            if (last >= document->symbols().size()
                || document->lexem(last) != baseDocument.lexem(i)
            ) {
                matches = false;
                break;
            }
        }
        // Returns the trailing `::` token index when all tokens matched.
        if (matches && document->token(last) == SCOPE) {
            return last;
        }
    }
    return -1;
}

/*!
    Extracts the trailing unqualified class name from a base specifier string.
*/
QByteArray baseIdentifier(const QByteArray &base)
{
    const FormatDocument document(base);
    QByteArray name;
    int depth = 0;
    // Finds the last top-level identifier outside template arguments.
    const int symbolsCount = document.symbols().size();
    for (int i = 0; i < symbolsCount; ++i) {
        const Token token = document.token(i);
        // Updates template nesting depth or stores depth-0 identifier text.
        if (token == LANGLE) {
            ++depth;
        } else if (token == RANGLE) {
            // Decrements template angle nesting by one level.
            --depth;
        } else if (token == GTGT) {
            // Decrements template angle nesting by two levels on `>>`.
            depth -= 2;
        } else if (depth == 0 && token == IDENTIFIER) {
            // Saves the rightmost top-level identifier in `base`.
            name = document.lexem(i);
        }
    }
    return name;
}

/*!
    Builds the text of the first base class of the class whose body opens at
    @a brace of @a document, or an empty one when it has no base;
    @a isStruct tells whether it is a `struct`.
*/
QByteArray baseName(
        const FormatDocument *document,
        int brace,
        bool *isStruct)
{
    // Finds the class key, then the `:` of the base list after it.
    int key = -1;
    int templateDepth = 0;
    // Locates `class` or `struct` keyword outside `template<...>` clauses.
    for (int i = document->headStart(brace); i < brace && key < 0; ++i) {
        const Token token = document->token(i);
        // Tracks template nesting and captures `class`/`struct` declaration.
        if (token == LANGLE) {
            ++templateDepth;
        } else if (token == RANGLE) {
            // Decrements template angle depth by one.
            --templateDepth;
        } else if (token == GTGT) {
            // Decrements template angle depth by two on `>>`.
            templateDepth -= 2;
        } else if (templateDepth == 0
            && (token == CLASS
                || token == STRUCT
            )
        ) {
            // Records keyword token index and whether the record is a struct.
            key = i;
            *isStruct = token == STRUCT;
        }
    }
    int colon = -1;
    int depth = 0;
    // Scans forward from `key` for the base-clause `:` outside templates.
    for (int i = key + 1; key >= 0 && i < brace; ++i) {
        const Token token = document->token(i);
        depth += token == LANGLE
            ? 1 : (token == RANGLE ? -1 : (token == GTGT ? -2 : 0));
        // Stops at the base-clause separator `:` when angle depth is zero.
        if (token == COLON && depth == 0) {
            colon = i;
            break;
        }
    }
    // Returns empty when the class head contains no base-class clause.
    if (colon < 0) {
        return QByteArray();
    }
    int first = colon + 1;
    // Skips inheritance access and virtual specifiers on the first base.
    while (document->token(first) == PUBLIC
        || document->token(first) == PRIVATE
        || document->token(first) == PROTECTED
        || document->token(first) == VIRTUAL
    ) {
        ++first;
    }
    int last = first;
    depth = 0;
    // Scans to `,` (multiple bases) or `{` to bound the first base type.
    for (int i = first; i < brace; ++i) {
        const Token token = document->token(i);
        depth += token == LANGLE
            ? 1 : (token == RANGLE ? -1 : (token == GTGT ? -2 : 0));
        // Stops before `,` separating additional base classes at depth 0.
        if (token == COMMA && depth == 0) {
            break;
        }
        last = i;
    }
    // Aborts if no base type token sits between specifiers and `{`.
    if (first >= brace) {
        return QByteArray();
    }
    QByteArray result = document->lexem(first);
    // Joins base tokens collapsing newlines or comments to a single space.
    for (int i = first + 1; i <= last; ++i) {
        const int previousEnd = document->symbolEnd(i - 1);
        const int currentStart = document->symbols().at(i).from;
        const QByteArray gap = document->text().mid(
            previousEnd,
            currentStart - previousEnd
        );
        result += gap.contains('\n')
            || gap.contains('\r')
            || document->hasCommentBetween(previousEnd, currentStart)
            ? QByteArray(" ") : gap;
        result += document->lexem(i);
    }
    return result;
}

/*!
    Tells whether the class body that opens at @a brace of @a document
    already declares `super` (with `typedef` or `using`), leaving out the
    bodies nested in it.
*/
bool hasSuper(
        const FormatDocument *document,
        int brace)
{
    const int close = document->match(brace);
    // Scans direct class tokens skipping nested brace scopes for `super`.
    for (int i = brace + 1; i < close; ++i) {
        // Skips nested class or method brace bodies inside the outer class.
        if (document->token(i) == LBRACE && document->match(i) > i) {
            i = document->match(i);
            continue;
        }
        // Recognizes `typedef ... super;` and `using super = ...;`.
        if (document->token(i) == IDENTIFIER
            && document->lexem(i) == "super"
            && (document->token(i + 1) == SEMIC
                || document->token(i + 1) == EQ
            )
        ) {
            return true;
        }
    }
    return false;
}

/*!
    Compares tokenized declaration slice `first..last` against expected `base`.
*/
static bool sameType(
        const FormatDocument *document,
        int first,
        int last,
        const QByteArray &base)
{
    const FormatDocument expected(base);
    // Rejects immediately when symbol counts differ between slice and `base`.
    if (last - first != expected.symbols().size()) {
        return false;
    }
    // Compares every token lexeme across the normalized base declaration.
    const int symbolsCount = expected.symbols().size();
    for (int i = 0; i < symbolsCount; ++i) {
        // Fails on any token spelling mismatch against `expected`.
        if (document->lexem(first + i) != expected.lexem(i)) {
            return false;
        }
    }
    return true;
}

/*!
    Verifies that `brace` declares `typedef <base> super;` or `using super = <base>;`.
*/
static bool superIsBase(
        const FormatDocument *document,
        int brace,
        const QByteArray &base)
{
    const int close = document->match(brace);
    // Scans direct class declarations looking for `typedef`/`using super`.
    for (int i = brace + 1; i < close; ++i) {
        // Jumps over nested brace blocks inside the class body.
        if (document->token(i) == LBRACE && document->match(i) > i) {
            i = document->match(i);
            continue;
        }
        // Handles `typedef <type> super;` and `using super = <type>;`.
        if (document->token(i) == TYPEDEF) {
            // Scans forward to `;` looking for trailing `super;` alias name.
            for (int end = i + 1; end < close && document->token(end) != SEMIC; ++end) {
                // Checks aliased type slice when ending on `super;`.
                if (document->token(end) == IDENTIFIER
                    && document->lexem(end) == "super"
                    && document->token(end + 1) == SEMIC
                ) {
                    return sameType(document, i + 1, end, base);
                }
            }
        } else if (document->token(i) == USING
            && document->lexem(i + 1) == "super"
            && document->token(i + 2) == EQ
        ) {
            // Scans `using super = ...;` target type up to `;`.
            int end = i + 3;
            // Advances until reaching the terminating `;` of the `using` decl.
            while (end < close && document->token(end) != SEMIC) {
                ++end;
            }
            // Checks aliased type slice when `;` closed cleanly inside class.
            if (end < close) {
                return sameType(document, i + 3, end, base);
            }
        }
    }
    return false;
}

/*!
    Returns true when the entire class `brace` sits inside selected lines.
*/
static bool isNewClass(
        const FormatDocument *document,
        int brace)
{
    // Returns false when no explicit `--lines` selection limits the run.
    if ( ! document->hasSelectedRanges()) {
        return false;
    }
    const int start = document->headStart(brace);
    const int close = document->match(brace);
    // Aborts when the class brace lacks a balanced closer.
    if (close < brace) {
        return false;
    }
    // Requires every source line from class header to closing `}` selected.
    for (int line = document->symbolLine(start); line <= document->symbolEndLine(close); ++line) {
        // Rejects the class as partial once an unselected line is found.
        if ( ! document->isLineSelected(line)) {
            return false;
        }
    }
    return true;
}

/*!
    Collects enclosing namespace and optional class names wrapping `token`.
*/
static QList<QByteArray > enclosingNames(
        const FormatDocument *document,
        int token,
        bool includeClasses)
{
    QList<QByteArray > names;
    // Scans earlier brace scopes that enclose `token`.
    for (int i = 0; i < token; ++i) {
        // Skips braces other than outer scopes wrapping `token`.
        if (document->token(i) != LBRACE || document->match(i) < token) {
            continue;
        }
        const FormatDocument::Scope scope = document->braceScope(i);
        // Appends enclosing class name when requested or namespace chain.
        if (scope == FormatDocument::ClassScope && includeClasses) {
            const QByteArray name = classNameOf(document, i);
            // Appends non-empty named class identifiers to the qualifier list.
            if ( ! name.isEmpty()) {
                names << name;
            }
        } else if (scope == FormatDocument::NamespaceScope) {
            // Reads namespace header components or marks `@anonymous`.
            for (int head = document->headStart(i); head < i; ++head) {
                // Advances until reaching the `namespace` keyword token.
                if (document->token(head) != NAMESPACE) {
                    continue;
                }
                bool named = false;
                // Appends nested namespace path parts between
                // `namespace` and `{`.
                for (++head; head < i; ++head) {
                    // Collects each identifier segment of `namespace A::B`.
                    if (document->token(head) == IDENTIFIER) {
                        names << document->lexem(head);
                        named = true;
                    }
                }
                // Tags unnamed `namespace { ... }` blocks distinctly.
                if ( ! named) {
                    names << QByteArray("@anonymous");
                }
                break;
            }
        }
    }
    return names;
}

/*!
    Joins qualifier name components using C++ `::` scope separators.
*/
static QByteArray joinNames(const QList<QByteArray > &names)
{
    QByteArray result;
    // Concatenates namespace and class parts with `::` between items.
    const int namesCount = names.size();
    for (int i = 0; i < namesCount; ++i) {
        // Inserts `::` ahead of every segment after the first.
        if ( ! result.isEmpty()) {
            result += "::";
        }
        result += names.at(i);
    }
    return result;
}

/*!
    Builds the fully namespace- and class-qualified name of class `brace`.
*/
static QByteArray qualifiedClass(
        const FormatDocument *document,
        int brace)
{
    QList<QByteArray > names = enclosingNames(document, brace, true);
    const QByteArray name = classNameOf(document, brace);
    // Returns empty qualifier for anonymous classes or structs.
    if (name.isEmpty()) {
        return QByteArray();
    }
    names << name;
    return joinNames(names);
}

/*!
    Finds the `ClassScope` brace matching qualified class `name` in `document`.
*/
int findQualifiedClass(
        const FormatDocument *document,
        const QByteArray &name)
{
    // Scans class scopes comparing each qualified name against `name`.
    const int symbolsCount = document->symbols().size();
    for (int i = 0; i < symbolsCount; ++i) {
        // Returns matching opening `{` token index once found.
        if (document->token(i) == LBRACE
            && document->braceScope(i) == FormatDocument::ClassScope
            && qualifiedClass(document, i) == name
        ) {
            return i;
        }
    }
    return -1;
}

/*!
    Resolves the fully qualified owning class name of an out-of-line `member`.
*/
static QByteArray qualifiedMemberOwner(
        const FormatDocument *document,
        int member,
        int position)
{
    int cursor = member - 1;
    // Steps left over `~` on out-of-line destructor definitions.
    if (document->token(cursor) == TILDE) {
        --cursor;
    }
    // Requires a `::` qualifier separator directly left of `member`.
    if (document->token(cursor) != SCOPE) {
        return QByteArray();
    }
    --cursor;
    QList<QByteArray > names;
    bool global = false;
    // Walks leftward over `Class<...>::Nested::` owner qualifier segments.
    for (;;) {
        // Skips balanced `<...>` template specialization args on the owner.
        if (document->token(cursor) == RANGLE
            || document->token(cursor) == GTGT
        ) {
            int depth = document->token(cursor) == GTGT ? 2 : 1;
            // Decrements cursor leftward until matching `<`
            // closes template args.
            while (--cursor >= 0 && depth > 0) {
                const Token kind = document->token(cursor);
                depth += kind == RANGLE
                    ? 1 : (kind == GTGT ? 2 : (kind == LANGLE ? -1 : 0));
            }
            --cursor;
        }
        // Stops if the expected owner segment is not an identifier.
        if (document->token(cursor) != IDENTIFIER) {
            break;
        }
        names.prepend(document->lexem(cursor));
        // Stops once no further `::` qualifier precedes this segment.
        if (document->token(cursor - 1) != SCOPE) {
            break;
        }
        cursor -= 2;
        // Stops and marks global `::` when left of `::` has no type segment.
        if (document->token(cursor) != IDENTIFIER
            && document->token(cursor) != RANGLE
            && document->token(cursor) != GTGT
        ) {
            global = true;
            break;
        }
    }
    // Returns empty when no owner identifier preceded `::`.
    if (names.isEmpty()) {
        return QByteArray();
    }
    // Prepends enclosing namespaces when qualifier was not rooted at `::`.
    if ( ! global) {
        const QList<QByteArray > prefix = enclosingNames(
            document,
            position,
            false
        );
        // Inserts outer namespace names in reverse so outer sits leftmost.
        const int prefixCount = prefix.size();
        for (int i = prefixCount - 1; i >= 0; --i) {
            names.prepend(prefix.at(i));
        }
    }
    return joinNames(names);
}

/*!
    Determines the qualified owning class for reference token `token`.
*/
QByteArray ownerOf(
        const FormatDocument *document,
        FormatScopeConditions *scopes,
        int token)
{
    const int classBody = enclosingClassBody(document, token);
    // Uses the innermost enclosing class body when `token` sits inline.
    if (classBody >= 0) {
        return qualifiedClass(document, classBody);
    }
    const FormatMemberScope scope = scopes->scopeOf(token);
    // Uses resolved member function scope owner for regular method bodies.
    if (scope.memberToken >= 0) {
        return qualifiedMemberOwner(
            document,
            scope.memberToken,
            scope.body
        );
    }
    int headerStart = document->headStart(token);
    // Scans forward to detect out-of-line headers and ctor initializer lists.
    const int symbolsCount = document->symbols().size();
    for (int next = token + 1; next < symbolsCount; ++next) {
        // Stops forward scan upon hitting statement semicolon terminator.
        if (document->token(next) == SEMIC) {
            break;
        }
        // Steps past initializer braces belonging earlier than `token`.
        if (document->token(next) == RBRACE) {
            const int open = document->match(next);
            // Merges initializer list header start when enclosing `token`.
            if (open >= 0
                && open < token
                && document->braceScope(open) == FormatDocument::InitScope
            ) {
                headerStart = qMin(headerStart, document->headStart(open));
                continue;
            }
            break;
        }
        // Inspects opening `{` for function scope or init-list head owner.
        if (document->token(next) == LBRACE) {
            // Skips nested brace-initializer expressions on the way to `{`.
            if (document->braceScope(next) == FormatDocument::InitScope
                && document->match(next) > next
            ) {
                next = document->match(next);
                continue;
            }
            // Resolves owner from function body `{` if `token` sits in header.
            if (document->headStart(next) <= token) {
                const FormatMemberScope function = scopes->functionScope(next);
                // Returns owning class when `token` follows method declarator.
                if (function.memberToken >= 0
                    && token > function.memberToken
                ) {
                    return qualifiedMemberOwner(
                        document,
                        function.memberToken,
                        next
                    );
                }
            }
            // Checks declaration head for `Owner::member(...)` ahead of `{`.
            for (int head = headerStart; head < token; ++head) {
                // Extracts owner from `Class::method(` ctor or head pattern.
                if (document->token(head) == IDENTIFIER
                    && document->token(head + 1) == SCOPE
                    && document->token(head + 2) == IDENTIFIER
                    && document->token(head + 3) == LPAREN
                ) {
                    return qualifiedMemberOwner(document, head + 2, next);
                }
            }
            break;
        }
    }
    const int start = document->headStart(token);
    bool assignment = false;
    int member = -1;
    // Checks out-of-line static member initializer `Owner::var = ...`.
    for (int i = start; i < token; ++i) {
        // Tracks `=` transition or records the qualified static member token.
        if (document->token(i) == EQ) {
            assignment = true;
        } else if ( ! assignment
            && document->token(i) == IDENTIFIER
            && document->token(i + 1) == SCOPE
            && document->token(i + 2) == IDENTIFIER
        ) {
            // Captures `var` index in `Owner::var` before initializer `=`.
            member = i + 2;
        }
    }
    return assignment
        && member >= 0
        ? qualifiedMemberOwner(document, member, token) : QByteArray();
}

/*!
    Returns true when local `using`, `typedef`, `class`, or template
    param hides `base`.
*/
bool isShadowed(
        const FormatDocument *document,
        FormatScopeConditions *scopes,
        int token,
        const QByteArray &base)
{
    const QByteArray name = baseIdentifier(base);
    // Skips shadow check unless `token` identifier matches `base`'s name.
    if (name.isEmpty() || document->lexem(token) != name) {
        return false;
    }
    const FormatMemberScope scope = scopes->scopeOf(token);
    // Checks template parameter names on the enclosing member function head.
    if (scope.body >= 0
        && document->braceScope(scope.body) == FormatDocument::FunctionScope
    ) {
        const int head = document->headStart(scope.body);
        int templateDepth = 0;
        // Scans `template <...>` clauses ahead of `scope.body` for `name`.
        for (int i = head; i < scope.body; ++i) {
            const Token kind = document->token(i);
            // Tracks template angle nesting and detects `class`/`typename Name`.
            if (kind == TEMPLATE && document->token(i + 1) == LANGLE) {
                ++i;
                templateDepth = 1;
            } else if (templateDepth > 0 && kind == LANGLE) {
                // Increments template angle bracket nesting depth.
                ++templateDepth;
            } else if (templateDepth > 0 && kind == RANGLE) {
                // Decrements template angle bracket nesting depth.
                --templateDepth;
            } else if (templateDepth > 0 && kind == GTGT) {
                // Decrements template angle nesting by two on `>>`.
                templateDepth -= 2;
            } else if (templateDepth > 0
                && kind == IDENTIFIER
                && document->lexem(i) == name
                && (document->token(i - 1) == CLASS
                    || document->lexem(i - 1) == "typename"
                )
            ) {
                // Reports shadowed once a template type
                // parameter reuses `name`.
                return true;
            }
        }
    }
    const int start = scope.body >= 0 ? scope.body + 1
                                      : document->headStart(token);
    // Scans prior statements in scope for local declarations named `name`.
    for (int i = start; i < token; ++i) {
        // Skips tokens not matching `name` identifier.
        if (document->token(i) != IDENTIFIER
            || document->lexem(i) != name
        ) {
            continue;
        }
        bool declaration = (document->token(i - 1) == USING
                && document->token(i + 1) == EQ
            )
            || document->token(i - 1) == CLASS
            || document->token(i - 1) == STRUCT;
        // Checks backward to confirm trailing `typedef ... Name;` form.
        if (document->token(i + 1) == SEMIC) {
            // Scans current statement for `typedef` keyword.
            for (int before = i - 1; before >= start; --before) {
                const Token kind = document->token(before);
                // Stops at prior statement delimiter before `typedef`.
                if (kind == SEMIC || kind == LBRACE || kind == RBRACE) {
                    break;
                }
                declaration = declaration || kind == TYPEDEF;
            }
        }
        // Continues when matching token is not a type alias or declaration.
        if ( ! declaration) {
            continue;
        }
        int depth = 0;
        int enclosing = -1;
        // Checks whether that declaration sits in a brace
        // scope wrapping `token`.
        for (int before = i - 1; before >= start; --before) {
            const Token kind = document->token(before);
            // Tracks brace depth backward until finding enclosing `{`.
            if (kind == RBRACE) {
                ++depth;
            } else if (kind == LBRACE) {
                // Captures enclosing `{` at depth 0 or pops nested brace pair.
                if (depth == 0) {
                    enclosing = before;
                    break;
                }
                --depth;
            }
        }
        // Shadows `base` if declared at body level or enclosing inner block.
        if (enclosing < 0 || document->match(enclosing) >= token) {
            return true;
        }
    }
    return false;
}

/*!
    Returns true if any method of `className` qualifies members via
    `base` or `super`.
*/
static bool usesBase(
        const FormatDocument *document,
        const QByteArray &className,
        const QByteArray &base)
{
    FormatScopeConditions scopes(document);
    // Scans identifiers and `::` prefixes for `super::` or `Base::` accesses.
    const int symbolsCount = document->symbols().size();
    for (int i = 0; i < symbolsCount; ++i) {
        // Pre-filters to non-directive `Name::` / `Name<` / `::Name` tokens.
        if ((document->token(i) != IDENTIFIER
                && document->token(i) != SCOPE
            )
            || (document->token(i) == IDENTIFIER
                && document->token(i + 1) != SCOPE
                && document->token(i + 1) != LANGLE
            )
            || (document->token(i) == SCOPE
                && document->token(i + 1) != IDENTIFIER
            )
            || document->isDirectiveLine(document->symbolLine(i))
        ) {
            continue;
        }
        // Requires either explicit `super::` or a valid `matchBase()` hit.
        if ((document->lexem(i) != "super"
                || document->token(i + 1) != SCOPE
            )
            && matchBase(document, i, base, ! className.contains("::")) < 0
        ) {
            continue;
        }
        // Accepts once the qualifier belongs to `className` and is unshadowed.
        if (ownerOf(document, &scopes, i) == className
            && ! isShadowed(document, &scopes, i, base)
        ) {
            return true;
        }
    }
    return false;
}

/*!
    Returns true when `class` uses its base qualifier in self or related files.
*/
static bool isNeeded(
        const FormatDocument *document,
        int brace,
        const QByteArray &base)
{
    const QByteArray className = qualifiedClass(document, brace);
    // Cannot check out-of-line references on unnamed classes.
    if (className.isEmpty()) {
        return false;
    }
    // Succeeds immediately when `base` or `super` appears in `document`.
    if (usesBase(document, className, base)) {
        return true;
    }
    const int offset = document->symbols().at(brace).from;
    FormatFileConfig fileConfig = document->configAt(offset);
    fileConfig.extensions = settingValueAt(
        document,
        offset,
        QString(QLL("general.extensions")),
        fileConfig.extensions
    ).toString();
    const QStringList paths = relatedFiles(document, fileConfig);
    // Checks related sibling `.cpp` and header files for `usesBase()`.
    const int pathsCount = paths.size();
    for (int i = 0; i < pathsCount; ++i) {
        QScopedPointer<FormatDocument > related(
                readRelated(paths.at(i), document->formatConfig(), false));
        // Succeeds if a readable sibling file references `base` in `className`.
        if (related && usesBase(related.data(), className, base)) {
            return true;
        }
    }
    return false;
}

/*!
    Evaluates `structure.typedefSuper` (`always`, `never`, or `if-needed`).
*/
bool wantsTypedef(
        const FormatDocument *document,
        int brace,
        const QByteArray &base)
{
    const int offset = document->symbols().at(brace).from;
    const FormatFileConfig &fileConfig = document->configAt(offset);
    const FormatSuperContext context(
        document,
        brace,
        base
    );
    const QString choice = fileConfig.resolveCached(
        QString(QLL("structure.typedefSuper")),
        fileConfig.typedefSuperProgram,
        &context
    ).toString();
    return choice == QLL("always")
        || (choice == QLL("if-needed")
            && isNeeded(document, brace, base)
        );
}

/*!
    Predicts whether the active run schedules adding `typedef Base super;`.
*/
static bool willHaveSuper(
        const FormatDocument *document,
        int brace,
        const QByteArray &base,
        const FormatConfig &config)
{
    // Skips classes that already declare `super` or come from memory buffers.
    if (hasSuper(document, brace) || document->path().isEmpty()) {
        return false;
    }
    bool scheduled = false;
    const QString path = cleanPath(document->path());
    // Verifies `document` is among files scheduled for transformation.
    const int scheduledFilesCount = config.scheduledFiles.size();
    for (int i = 0; i < scheduledFilesCount; ++i) {
        // Marks scheduled once normalized path matches an active target file.
        if (cleanPath(config.scheduledFiles.at(i)) == path) {
            scheduled = true;
            break;
        }
    }
    bool isStruct = false;
    // Skips unscheduled headers, base-less classes, and structs.
    if ( ! scheduled
        || baseName(document, brace, &isStruct).isEmpty()
        || isStruct
    ) {
        return false;
    }
    const int first = brace + 1;
    // Aborts when the class brace body is empty or unmatched.
    if (first > document->match(brace)) {
        return false;
    }
    const int firstLine = document->symbolLine(first);
    int offset = document->lineStart(firstLine);
    // Selects the insertion offset after `{`, `Q_OBJECT`, or first member.
    if (firstLine == document->symbolLine(brace)) {
        offset = document->symbolEnd(brace);
    } else if (document->token(first) == Q_OBJECT_TOKEN
        || document->token(first) == Q_GADGET_TOKEN
    ) {
        // Places expected `super` insertion right after `Q_OBJECT`/`Q_GADGET`.
        offset = contentEnd(document, firstLine);
    }
    // Returns false if the planned `super` insertion offset is read-only.
    if ( ! document->isSpanEditable(offset, 0)) {
        return false;
    }
    return wantsTypedef(document, brace, base);
}

/*!
    Checks `structure.replaceSuperSites` and base-typedef
    availability at `token`.
*/
bool permitsSuperReference(
        const FormatDocument *owner,
        int brace,
        const QByteArray &base,
        const FormatDocument *place,
        int token)
{
    const FormatFileConfig &config = place->configAt(
        place->symbols().at(token).from
    );
    const FormatSuperContext context(
        owner,
        brace,
        base,
        &place->formatConfig(),
        place,
        token
    );
    const QVariant replace = config.resolveCached(
        QString(QLL("structure.replaceSuperSites")),
        config.replaceSuperSitesProgram,
        &context
    );
    bool available = false;
    return replace.toBool()
        && context.predicate(QString(QLL("hasSuperTypedef")), &available)
        && available;
}

} // Namespace `FormatRelations`.
