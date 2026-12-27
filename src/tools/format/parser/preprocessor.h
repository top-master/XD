// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef PARSER_PREPROCESSOR_H
#define PARSER_PREPROCESSOR_H

#include "../lexer/format-token.h"

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>

/*!
    @class FormatPreprocessor
    @internal

    Tracks macro definitions in a C/C++ file and its included headers.
    By default, any block definition counts and conditions are ignored.
    With macro expansion enabled, `#undef` and known conditions are applied.
    Conditions depending on unknown compiler definitions remain unresolved.
*/
class FormatPreprocessor
{
public:
    FormatPreprocessor(
            const QString &path,
            const QStringList &includePaths,
            const QHash<QString, QString > &snapshots = QHash<QString, QString >());

    void reset(const QByteArray &text, const QStringList &includePaths,
               bool macroExpand = false);
    bool contains(const QByteArray &name) const;
    bool isBlock(const QByteArray &name) const;

private:
    void ensureScanned() const;
    void scan(const Symbols &symbols, const QString &path,
              QSet<QString > *visited, bool uncertain = false) const;
    QString resolveInclude(const QString &name, const QString &fromPath) const;

    QHash<QString, QString > m_snapshots;
    QString m_path;
    QStringList m_includePaths;
    QByteArray m_text;
    bool m_macroExpand;
    mutable bool m_scanned;
    mutable QHash<QByteArray, Symbols > m_macros;
    mutable QMultiHash<QByteArray, Symbols > m_legacyDefinitions;
    mutable QSet<QByteArray > m_certainMacros;
    mutable QSet<QByteArray > m_certainUndefined;
    mutable QSet<QByteArray > m_ambiguousMacros;
};

#endif // PARSER_PREPROCESSOR_H
