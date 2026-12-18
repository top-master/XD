// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef CONFIG_SCANNER_H
#define CONFIG_SCANNER_H

#include <QtCore/QString>
#include <QtCore/QStringList>

namespace Config {

class Scanner
{
public:

    static QString findRoot(const QString & path);
    static QStringList levelFolders(
            const QString & root,
            const QString & path);
    static QStringList levelFiles(
            const QString & path,
            const QString & fileName);
};

/*!
    Replaces the root that Config::Scanner::findRoot() returns with @a root,
    from the construction until the destruction of the object, which puts
    back the root that findRoot() found for @a path before it took over.
    Tests use it so that the settings files of the project they run in do
    not reach the files they format.
*/
class RootOverride
{
public:

    RootOverride(
            const QString & path,
            const QString & root);
    ~RootOverride();

private:
    Q_DISABLE_COPY(RootOverride)

    QString m_previous;
};

} // Namespace `Config`.

#endif // CONFIG_SCANNER_H
