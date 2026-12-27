// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./preprocessor.h"
#include "../lexer/format-lexer.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QGlobalStatic>
#include <QtCore/QReadWriteLock>
#include <QtCore/QSharedPointer>

namespace {

struct TokenCacheEntry
{
    inline TokenCacheEntry() : initialized(false) {}
    QReadWriteLock lock;
    QByteArray text;
    Symbols symbols;
    bool initialized;
};

struct TokenCache
{
    QReadWriteLock lock;
    QHash<QString, QSharedPointer<TokenCacheEntry > > entries;
};

Q_GLOBAL_STATIC(TokenCache, tokenCache)

Symbols tokenize(const QByteArray &text)
{
    FormatLexer::Options options;
    options.keepNewlines = true;
    return FormatLexer::tokenize(text, options);
}

Symbols cachedTokens(const QString &path, const QByteArray &text)
{
    if (path.isEmpty()) {
        return tokenize(text);
    }
    const QString key = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    QSharedPointer<TokenCacheEntry > entry;
    {
        QReadLocker guard(&tokenCache->lock);
        entry = tokenCache->entries.value(key);
    }
    if (entry.isNull()) {
        QWriteLocker guard(&tokenCache->lock);
        entry = tokenCache->entries.value(key);
        if (entry.isNull()) {
            entry.reset(new TokenCacheEntry);
            tokenCache->entries.insert(key, entry);
        }
    }
    {
        QReadLocker guard(&entry->lock);
        if (entry->initialized && entry->text == text) {
            return entry->symbols;
        }
    }
    QWriteLocker guard(&entry->lock);
    if ( ! entry->initialized || entry->text != text) {
        entry->text = text;
        entry->symbols = tokenize(text);
        entry->initialized = true;
    }
    return entry->symbols;
}

Symbols cachedSnapshotTokens(const QString &path, bool *ok)
{
    QSharedPointer<TokenCacheEntry > entry;
    {
        QReadLocker guard(&tokenCache->lock);
        entry = tokenCache->entries.value(path);
    }
    if (entry.isNull()) {
        QWriteLocker guard(&tokenCache->lock);
        entry = tokenCache->entries.value(path);
        if (entry.isNull()) {
            entry.reset(new TokenCacheEntry);
            tokenCache->entries.insert(path, entry);
        }
    }
    {
        QReadLocker guard(&entry->lock);
        if (entry->initialized) {
            *ok = true;
            return entry->symbols;
        }
    }
    QWriteLocker guard(&entry->lock);
    if ( ! entry->initialized) {
        QFile file(path);
        if ( ! file.open(QIODevice::ReadOnly)) {
            *ok = false;
            return Symbols();
        }
        entry->text = file.readAll();
        entry->symbols = tokenize(entry->text);
        entry->initialized = true;
    }
    *ok = true;
    return entry->symbols;
}

bool sameTokens(const Symbols &left, const Symbols &right)
{
    if (left.size() != right.size()) {
        return false;
    }
    for (int i = 0; i < left.size(); ++i) {
        if (left.at(i).token != right.at(i).token
            || left.at(i).lexem() != right.at(i).lexem()
        ) {
            return false;
        }
    }
    return true;
}

class ConditionalEvaluator
{
public:
    ConditionalEvaluator(const Symbols &symbols, int index,
                         const QSet<QByteArray > &defined,
                         const QSet<QByteArray > &undefined)
        : m_symbols(symbols), m_index(index), m_defined(defined),
          m_undefined(undefined), m_valid(true) {}

    int evaluate()
    {
        const int result = parseOr();
        if ( ! m_valid || token() != PP_NEWLINE) {
            return -1;
        }
        return result;
    }

private:
    Token token() const
    {
        return m_index < m_symbols.size() ? m_symbols.at(m_index).token : NOTOKEN;
    }

    int parseOr()
    {
        int result = parseAnd();
        while (token() == OROR || (token() == OR
               && m_symbols.at(m_index).lexem() == "or")) {
            ++m_index;
            const int right = parseAnd();
            result = result == 1 || right == 1 ? 1
                : result == 0 && right == 0 ? 0 : -1;
        }
        return result;
    }

    int parseAnd()
    {
        int result = parseUnary();
        while (token() == ANDAND || (token() == AND
               && m_symbols.at(m_index).lexem() == "and")) {
            ++m_index;
            const int right = parseUnary();
            result = result == 0 || right == 0 ? 0
                : result == 1 && right == 1 ? 1 : -1;
        }
        return result;
    }

    int parseUnary()
    {
        if (token() == NOT) {
            ++m_index;
            const int result = parseUnary();
            return result < 0 ? -1 : ! result;
        }
        if (token() == LPAREN) {
            ++m_index;
            const int result = parseOr();
            if (token() != RPAREN) {
                m_valid = false;
                return -1;
            }
            ++m_index;
            return result;
        }
        if (token() == PP_DEFINED) {
            ++m_index;
            const bool parenthesized = token() == LPAREN;
            if (parenthesized) {
                ++m_index;
            }
            if (token() != IDENTIFIER) {
                m_valid = false;
                return -1;
            }
            const QByteArray name = m_symbols.at(m_index++).lexem();
            if (parenthesized) {
                if (token() != RPAREN) {
                    m_valid = false;
                    return -1;
                }
                ++m_index;
            }
            return m_defined.contains(name) ? 1
                : m_undefined.contains(name) ? 0 : -1;
        }
        if (token() == INTEGER_LITERAL) {
            bool ok = false;
            const qlonglong number = m_symbols.at(m_index++).lexem().toLongLong(&ok, 0);
            return ok ? (number != 0) : -1;
        }
        if (token() == IDENTIFIER) {
            ++m_index;
            return -1;
        }
        m_valid = false;
        return -1;
    }

    const Symbols &m_symbols;
    int m_index;
    const QSet<QByteArray > &m_defined;
    const QSet<QByteArray > &m_undefined;
    bool m_valid;
};

bool knownCondition(const Symbols &symbols, int index,
                    const QSet<QByteArray > &certainMacros,
                    const QSet<QByteArray > &certainUndefined, bool *value)
{
    ConditionalEvaluator evaluator(symbols, index, certainMacros, certainUndefined);
    const int result = evaluator.evaluate();
    if (result < 0) {
        return false;
    }
    *value = result != 0;
    return true;
}

bool endsWithOpenControl(const Symbols &body)
{
    if (body.isEmpty()) {
        return false;
    }
    int last = body.size() - 1;
    const Token tail = body.at(last).token;
    if (tail == ELSE || tail == DO || tail == TRY) {
        return true;
    }
    if (tail == LBRACE) {
        return true;
    }
    if (tail != RPAREN) {
        return false;
    }
    int depth = 1;
    while (--last >= 0 && depth > 0) {
        if (body.at(last).token == RPAREN) {
            ++depth;
        } else if (body.at(last).token == LPAREN) {
            --depth;
        }
    }
    if (depth != 0 || last < 0) {
        return false;
    }
    const Token control = body.at(last).token;
    return control == IF || control == FOR || control == WHILE
        || control == SWITCH || control == CATCH;
}

} // namespace

/*!
    Builds a preprocessor that reads includes relative to the document at
    @a path and @a includePaths, the way the compiler does.
*/
FormatPreprocessor::FormatPreprocessor(
        const QString &path, const QStringList &includePaths,
        const QHash<QString, QString > &snapshots)
    : m_snapshots(snapshots), m_path(path), m_includePaths(includePaths), m_macroExpand(false), m_scanned(false)
{
}

void FormatPreprocessor::reset(
        const QByteArray &text, const QStringList &includePaths, bool macroExpand)
{
    m_text = text;
    m_macroExpand = macroExpand;
    m_includePaths = includePaths;
    m_scanned = false;
    m_macros.clear();
    m_legacyDefinitions.clear();
    m_certainMacros.clear();
    m_certainUndefined.clear();
    m_ambiguousMacros.clear();
}

bool FormatPreprocessor::contains(const QByteArray &name) const
{
    this->ensureScanned();
    return m_macros.contains(name);
}

bool FormatPreprocessor::isBlock(const QByteArray &name) const
{
    this->ensureScanned();
    if ( ! m_macroExpand) {
        QSet<QByteArray > visited;
        QList<QByteArray > pending;
        pending.append(name);
        while ( ! pending.isEmpty()) {
            const QByteArray current = pending.takeLast();
            if (visited.contains(current)) {
                continue;
            }
            visited.insert(current);
            const QList<Symbols > bodies = m_legacyDefinitions.values(current);
            for (int i = 0; i < bodies.size(); ++i) {
                const Symbols &body = bodies.at(i);
                if (endsWithOpenControl(body)) {
                    return true;
                }
                if (body.size() == 1 && body.first().token == IDENTIFIER) {
                    pending.append(body.first().lexem());
                }
            }
        }
        return false;
    }
    QSet<QByteArray > visited;
    QByteArray current = name;
    while (m_macros.contains(current) && ! visited.contains(current)) {
        visited.insert(current);
        if (m_ambiguousMacros.contains(current)) {
            return false;
        }
        const Symbols body = m_macros.value(current);
        if (endsWithOpenControl(body)) {
            return true;
        }
        if (body.size() != 1 || body.first().token != IDENTIFIER) {
            break;
        }
        current = body.first().lexem();
    }
    return false;
}

void FormatPreprocessor::ensureScanned() const
{
    if (m_scanned) {
        return;
    }
    m_scanned = true;
    QSet<QString > visited;
    // Records the document itself so a cyclic include ends.
    if ( ! m_path.isEmpty()) {
        visited.insert(QDir::cleanPath(QFileInfo(m_path).absoluteFilePath()));
    }
    this->scan(cachedTokens(m_path, m_text), m_path, &visited);
}

/*!
    Adds the definitions in @a symbols at @a path, then reads each header it
    includes and does the same.
*/
void FormatPreprocessor::scan(
        const Symbols &symbols, const QString &path,
        QSet<QString > *visited, bool uncertain) const
{
    const int count = symbols.size();
    struct Conditional { bool parentActive; bool active; bool taken; bool unknown; };
    QVector<Conditional > conditions;
    bool active = true;
    for (int i = 0; i < count; ++i) {
        const Token token = symbols.at(i).token;
        if (m_macroExpand) {
            // Evaluate literal conditions while retaining branches whose values
            // depend on compiler definitions.
            if (token == PP_IF || token == PP_IFDEF || token == PP_IFNDEF) {
                bool value = false;
                bool known = token == PP_IF
                    && knownCondition(symbols, i + 1, m_certainMacros,
                                      m_certainUndefined, &value);
                if ((token == PP_IFDEF || token == PP_IFNDEF)
                    && i + 1 < count
                    && (m_certainMacros.contains(symbols.at(i + 1).lexem())
                        || m_certainUndefined.contains(symbols.at(i + 1).lexem()))
                ) {
                    known = true;
                    const bool present = m_certainMacros.contains(symbols.at(i + 1).lexem());
                    value = present == (token == PP_IFDEF);
                }
                Conditional condition = { active, active && (! known || value),
                                          known && value, ! known };
                conditions.append(condition);
                active = condition.active;
                continue;
            }
            if (token == PP_ENDIF && ! conditions.isEmpty()) {
                active = conditions.takeLast().parentActive;
                continue;
            }
            if ((token == PP_ELSE || token == PP_ELIF) && ! conditions.isEmpty()) {
                Conditional &condition = conditions.last();
                if (token == PP_ELSE) {
                    condition.active = condition.parentActive
                        && (condition.unknown || ! condition.taken);
                    condition.taken = true;
                } else {
                    bool value = false;
                    const bool known = knownCondition(
                        symbols, i + 1, m_certainMacros, m_certainUndefined, &value);
                    condition.active = condition.parentActive
                        && (condition.unknown || ! condition.taken)
                        && (! known || value);
                    condition.taken = condition.taken || (known && value);
                    condition.unknown = condition.unknown || ! known;
                }
                active = condition.active;
                continue;
            }
            if ( ! active) {
                continue;
            }
        }
        bool uncertainBranch = uncertain;
        for (int branch = 0; branch < conditions.size(); ++branch) {
            uncertainBranch = uncertainBranch || conditions.at(branch).unknown;
        }
        // Takes the identifier that a `#define` names.
        if (token == PP_DEFINE && i + 1 < count
            && symbols.at(i + 1).token == IDENTIFIER
        ) {
            const Symbol name = symbols.at(++i);
            int bodyStart = i + 1;
            if (bodyStart < count && symbols.at(bodyStart).token == LPAREN
                && symbols.at(bodyStart).from == name.from + name.len
            ) {
                int depth = 0;
                do {
                    const Token part = symbols.at(bodyStart++).token;
                    if (part == LPAREN) {
                        ++depth;
                    } else if (part == RPAREN) {
                        --depth;
                    }
                } while (bodyStart < count && depth > 0
                         && symbols.at(bodyStart).token != PP_NEWLINE);
            }
            int end = bodyStart;
            while (end < count && symbols.at(end).token != PP_NEWLINE) {
                ++end;
            }
            const QByteArray macroName = name.lexem();
            const Symbols body = symbols.mid(bodyStart, end - bodyStart);
            if (m_macroExpand) {
                // Conflicting possible definitions cannot safely classify a block.
                if (uncertainBranch && m_macros.contains(macroName)
                    && ! sameTokens(m_macros.value(macroName), body)
                    && ! (endsWithOpenControl(m_macros.value(macroName))
                          && endsWithOpenControl(body))
                ) {
                    m_ambiguousMacros.insert(macroName);
                }
                m_macros.insert(macroName, body);
                m_certainUndefined.remove(macroName);
                if (uncertainBranch) {
                    m_certainMacros.remove(macroName);
                } else {
                    m_certainMacros.insert(macroName);
                    m_ambiguousMacros.remove(macroName);
                }
            } else {
                m_legacyDefinitions.insert(macroName, body);
                m_macros.insert(macroName, body);
            }
            i = end - 1;
            continue;
        }
        // A removed macro no longer classifies a subsequent block.
        if (m_macroExpand && token == PP_UNDEF && i + 1 < count
            && symbols.at(i + 1).token == IDENTIFIER
        ) {
            const QByteArray name = symbols.at(++i).lexem();
            if (uncertainBranch) {
                // The definition may survive when this branch is inactive.
                m_ambiguousMacros.insert(name);
            } else {
                m_ambiguousMacros.remove(name);
                m_macros.remove(name);
            }
            m_certainMacros.remove(name);
            if (uncertainBranch) {
                m_certainUndefined.remove(name);
            } else {
                m_certainUndefined.insert(name);
            }
            continue;
        }
        // Resolves the header that a `#include` names and scans it in turn.
        if (token != PP_INCLUDE || i + 1 >= count) {
            continue;
        }
        const Symbol name = symbols.at(i + 1);
        if (name.token != STRING_LITERAL && name.token != HEADER_NAME) {
            continue;
        }
        const QByteArray lexem = name.lexem();
        if (lexem.size() < 2) {
            continue;
        }
        const QString include = this->resolveInclude(
            QString::fromUtf8(lexem.mid(1, lexem.size() - 2)), path);
        if (include.isEmpty() || visited->contains(include)) {
            continue;
        }
        // An include in an unresolved branch must not hide a later include.
        QSet<QString > branchVisited;
        QSet<QString > *includeVisited = visited;
        if (uncertainBranch) {
            branchVisited = *visited;
            includeVisited = &branchVisited;
        }
        includeVisited->insert(include);
        const QString snapshot = m_snapshots.value(include);
        if ( ! snapshot.isEmpty()) {
            bool ok = false;
            const Symbols tokens = cachedSnapshotTokens(snapshot, &ok);
            if (ok) {
                this->scan(tokens, include, includeVisited, uncertainBranch);
            }
            continue;
        }
        QFile file(include);
        if ( ! file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QByteArray text = file.readAll();
        this->scan(cachedTokens(include, text), include, includeVisited, uncertainBranch);
    }
}

/*!
    Builds the path of the header that @a name names, next to @a fromPath
    first, then in each include folder, or an empty string when search
    finds no file for it.
*/
QString FormatPreprocessor::resolveInclude(
        const QString &name, const QString &fromPath) const
{
    // Returns an absolute include name directly when it exists.
    if (QFileInfo(name).isAbsolute()) {
        return QFileInfo(name).isFile()
            ? QDir::cleanPath(QFileInfo(name).absoluteFilePath()) : QString();
    }
    QStringList folders;
    // Searches the including file's folder before the configured folders.
    if ( ! fromPath.isEmpty()) {
        folders << QFileInfo(fromPath).absolutePath();
    }
    folders << m_includePaths;
    for (int i = 0; i < folders.size(); ++i) {
        const QFileInfo candidate(QDir(folders.at(i)).filePath(name));
        // Returns the first candidate that names an existing file.
        if (candidate.isFile()) {
            return QDir::cleanPath(candidate.absoluteFilePath());
        }
    }
    return QString();
}
