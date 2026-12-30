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
        const int offset = source->symbols().at(index).from;
        if ( ! source->configAt(offset).typeArgSpace) {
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
                source->symbolEnd(close)
            )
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
                source->symbols().at(open + 1).from
            )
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
                source->symbols().at(close).from
            )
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
            && ! (after == COLON
                && before == SEMIC
            )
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
        collectNotSpaceAt(source, index, out);
    }
}

/*!
    Adds spacing edits for the logical negation at @a index in @a source.
    Omits the leading edit when @a leading is false.
*/
void collectNotSpaceAt(const FormatDocument *source, int index, SpanList *out,
                       bool leading)
{
    const int symbolEnd = source->symbols().size();
    const int notStart = source->symbols().at(index).from;
    const int notEnd = source->symbolEnd(index);
    const int before = index > 0 ? source->symbolEnd(index - 1) : 0;
    const int after = index + 1 < symbolEnd
        ? source->symbols().at(index + 1).from : notEnd;
    // Ensures a space before the first `!` in a unary `!` sequence.
    if (leading && (index == 0 || source->token(index - 1) != NOT)) {
        // Adds a leading space when no whitespace precedes `notStart`.
        if (notStart > 0 && source->codeSlice(before, notStart).isEmpty()) {
            addSingleSpan(source, before, notStart, " ", out, true);
        }
    }
    // Ensures a space after `!` unless immediately followed by another `!`.
    if (index + 1 < symbolEnd && source->token(index + 1) != NOT) {
        // Inserts a trailing space when `after` directly abuts `notEnd`.
        if (source->codeSlice(notEnd, after).isEmpty()) {
            addSingleSpan(source, notEnd, after, " ", out, true);
        }
    }
}
/*!
    ```
    // Before: if(ok)
    // After:  if (ok)
    ```
    Adds the space between a control keyword and its `(` under target any.
*/
void collectControlKeywordSpaces(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    for (int index = 0; index + 1 < symbolEnd; ++index) {
        const Token token = source->token(index);
        const bool control = isControlKeyword(token)
            || token == CATCH
            || (token == IDENTIFIER
                && (source->lexem(index) == "foreach"
                    || source->lexem(index) == "Q_FOREACH"
                )
            );
        if ( ! control
            || source->token(index + 1) != LPAREN
            || source->isDirectiveLine(source->symbolLine(index))
        ) {
            continue;
        }
        const int from = source->symbolEnd(index);
        const int to = source->symbols().at(index + 1).from;
        if (from != to
            || ! codeTargetAnyAt(source, source->symbols().at(index).from)
        ) {
            continue;
        }
        addSingleSpan(source, from, to, " ", out, true);
    }
}
QByteArray namespaceEndLabel(
        const QByteArray &name,
        FormatFileConfig::MarkNamespaceStyle style)
{
    if (style == FormatFileConfig::MarkNamespaceStyleCode) {
        return "// namespace " + name;
    }
    return "// Namespace `" + name + "`.";
}

bool isNamespaceStyleComment(
        const QByteArray &comment,
        const QByteArray &name,
        FormatFileConfig::MarkNamespaceStyle style)
{
    const QString text = QString::fromUtf8(comment).simplified();
    const QString wanted = QString::fromUtf8(
        namespaceEndLabel(name, style)
    ).simplified();
    return text.compare(wanted, Qt::CaseInsensitive) == 0;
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
                    source->symbolEnd(close)
                )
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
                        const FormatFileConfig &config = source->configAt(
                            source->symbols().at(close).from
                        );
                        const bool keepStyle = config.markNamespaceEnd
                                .testFlag(FormatFileConfig::MarkNamespaceStyleKeepAsIs)
                            && ! comment.isEmpty()
                            && (isNamespaceStyleComment(
                                    comment,
                                    name,
                                    FormatFileConfig::MarkNamespaceStyleText
                                )
                                || isNamespaceStyleComment(
                                    comment,
                                    name,
                                    FormatFileConfig::MarkNamespaceStyleCode
                                )
                            );
                        // Preserves custom comments that
                        // already name `lastName`, and a style that
                        // `keep-as-is` asks to keep.
                        if ( ! keepStyle
                            && (name.isEmpty()
                                || ( ! namesAfter
                                    && ! namesAbove
                                )
                            )
                        ) {
                            QByteArray wanted;
                            // Formats the configured namespace end label.
                            if ( ! name.isEmpty()) {
                                wanted = " " + namespaceEndLabel(
                                    name,
                                    config.markNamespaceEndFallback
                                );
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
                    source->symbols().at(i).from
                )
                && ! source->spansDirective(
                    source->symbolEnd(i - 1),
                    source->symbols().at(i).from
                )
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
