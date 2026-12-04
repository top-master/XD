// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-scanner.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QStringList>

/*!
    @class Config::Scanner
    @internal

    Finds a project's settings files level by level, the way git reads its
    `.gitignore` files: the project's root is the folder of the closest
    `.git`, and a file in each folder from that root down to a path's folder
    applies, a deeper one over the ones above it.
*/

/// Holds the root that findRoot() returns in place of the one it finds.
Q_GLOBAL_STATIC(QString, rootOverride)

namespace {

/// Keeps what one run found on disk, which it asks about for each file again.
struct PathCache
{
    QMutex mutex;
    QHash<QString, QString > roots;
    QHash<QString, QStringList > files;
};

Q_GLOBAL_STATIC(PathCache, pathCache)

/// Forgets what the cache kept, for a root that another place replaces.
void clearPathCache()
{
    QMutexLocker locker(&pathCache()->mutex);
    pathCache()->roots.clear();
    pathCache()->files.clear();
}

} // namespace

/*!
    Builds the root of the project that @a path belongs to: the folder that
    holds the closest `.git` (a folder, or a file as in a worktree) at or
    above it, or else the folder @a path names or sits in.
*/
QString Config::Scanner::findRoot(const QString & path)
{
    // Returns the root a `Config::RootOverride` named for its lifetime.
    if ( ! rootOverride->isEmpty()) {
        return *rootOverride;
    }
    const QFileInfo info(path);
    const QString start = QDir::cleanPath(info.isDir() ? info.absoluteFilePath()
                                                       : info.absolutePath());
    // Answers the folder's root again without walking up to it once more.
    {
        QMutexLocker locker(&pathCache()->mutex);
        const QHash<QString, QString >::const_iterator known =
            pathCache()->roots.constFind(start);
        // Returns the root that the folder's earlier ask found.
        if (known != pathCache()->roots.constEnd()) {
            return *known;
        }
    }
    QDir dir(start);
    // Ascend ancestor directories until a `.git`
    // root marker or filesystem root appears.
    for (;;) {
        // Stop at the first ancestor holding a `.git` file or directory.
        if (QFileInfo(dir.filePath(QString(QLL(".git")))).exists()) {
            const QString root = QDir::cleanPath(dir.absolutePath());
            QMutexLocker locker(&pathCache()->mutex);
            pathCache()->roots.insert(start, root);
            return root;
        }
        // Fall back to the starting directory
        // if no repository root exists above.
        if ( ! dir.cdUp()) {
            QMutexLocker locker(&pathCache()->mutex);
            pathCache()->roots.insert(start, start);
            return start;
        }
    }
}

/*!
    Lists the folders from @a root down to the folder that holds @a path, or
    down to @a path itself when it is a folder, in that order, both ends
    included; @a path outside of @a root has only @a root.
*/
QStringList Config::Scanner::levelFolders(
        const QString & root,
        const QString & path)
{
    QStringList folders;
    folders << root;
    const QString absolute = QDir::cleanPath(QFileInfo(path)
        .absoluteFilePath());

    // Takes a root that already ends in `/`, such as `/` or `C:/`, as it is.
    const QString base = root.endsWith(QLatin1Char('/'))
        ? root : root + QLatin1Char('/');
    // Return only the root directory when target lies outside the project tree.
    if ( ! absolute.startsWith(base)) {
        return folders;
    }
    const QStringList parts = absolute.mid(base.size()).split(
        QLatin1Char('/'),
        QString::SkipEmptyParts
    );

    // Ends at a folder path itself, and at the folder that holds a file.
    const int count = QFileInfo(absolute).isDir() ? parts.size()
                                                  : parts.size() - 1;
    QString current = base;
    // Append each nested folder segment from root down to the target directory.
    for (int i = 0; i < count; ++i) {
        current += parts.at(i);
        folders << current;
        current += QLatin1Char('/');
    }
    return folders;
}

/*!
    Takes over the root of @a path with @a root, after keeping the root that
    Config::Scanner::findRoot() finds for it now, which it puts back.
*/
Config::RootOverride::RootOverride(
        const QString & path,
        const QString & root)
    : m_previous(Config::Scanner::findRoot(path))
{
    *rootOverride = root;
    // Drops what the cache kept for another root, which no longer holds.
    clearPathCache();
}

/*!
    Puts back the root that Config::Scanner::findRoot() found before this
    override took over.
*/
Config::RootOverride::~RootOverride()
{
    *rootOverride = m_previous;
    // Drops what the cache kept under this override's root.
    clearPathCache();
}

/*!
    Lists the files named @a fileName that apply to @a path: the one in each
    folder from its project's root down to the folder that holds it, that
    exist, in that order.
*/
QStringList Config::Scanner::levelFiles(
        const QString & path,
        const QString & fileName)
{
    const QFileInfo info(path);
    const QString folder = QDir::cleanPath(
        info.isDir() ? info.absoluteFilePath() : info.absolutePath()
    );
    const QString key = folder + QLatin1Char('\n') + fileName;
    // Answers again with the files that this folder's earlier ask found.
    {
        QMutexLocker locker(&pathCache()->mutex);
        const QHash<QString, QStringList >::const_iterator known =
            pathCache()->files.constFind(key);
        // Returns the files linked along the folder's levels, now found.
        if (known != pathCache()->files.constEnd()) {
            return *known;
        }
    }
    QStringList files;
    const QString root = Config::Scanner::findRoot(folder);
    const QStringList folders = Config::Scanner::levelFolders(root, folder);
    // Collect existing config files along the
    // hierarchy from root to deepest level.
    for (int i = 0; i < folders.size(); ++i) {
        const QString file = folders.at(i) + QLatin1Char('/') + fileName;
        // Skip directory levels that have no matching config file on disk.
        if (QFileInfo(file).isFile()) {
            files << file;
        }
    }
    QMutexLocker locker(&pathCache()->mutex);
    pathCache()->files.insert(key, files);
    return files;
}
