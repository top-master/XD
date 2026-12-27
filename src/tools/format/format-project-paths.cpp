// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./format-project-paths.h"

#include "project-parser.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QDebug>
#include <QtCore/QFileInfo>
#include <QtCore/QLibraryInfo>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSharedPointer>

/*!
    Builds the path of the qmake that reads a project: the one beside the
    tool, then the one of the Qt the tool runs with, then the first
    `qmake` that appears on the `PATH`.
*/
QString FormatProjectPaths::defaultQmake()
{
#if defined(Q_OS_WIN)
    const QString name = QString(QLL("qmake.exe"));
#else
    const QString name = QString(QLL("qmake"));
#endif
    const QString beside = QCoreApplication::instance()
        ? QCoreApplication::applicationDirPath() + QLatin1Char('/') + name
        : QString();
    // Uses the qmake that sits beside the tool first.
    if ( ! beside.isEmpty() && QFileInfo(beside).isFile()) {
        return beside;
    }
    const QString installed = QLibraryInfo::location(
        QLibraryInfo::BinariesPath
    ) + QLatin1Char('/') + name;
    // Falls back to the bin folder of the Qt that built the tool.
    if (QFileInfo(installed).isFile()) {
        return installed;
    }
    return name;
}

/*!
    Builds the path of the `.pro` file in the closest folder at or above
    @a path that holds one, or an empty string when none does.
*/
QString FormatProjectPaths::closestProject(const QString &path)
{
    if (path.isEmpty()) {
        return QString();
    }
    const QFileInfo info(path);
    QDir folder = info.isDir() ? QDir(info.absoluteFilePath())
                               : info.absoluteDir();
    for (;;) {
        const QStringList files = folder.entryList(
            QStringList() << QString(QLL("*.pro")),
            QDir::Files,
            QDir::Name
        );
        if ( ! files.isEmpty()) {
            const QString preferred = folder.dirName() + QLL(".pro");
            return QDir::cleanPath(folder.filePath(
                files.contains(preferred) ? preferred : files.first()
            ));
        }
        if ( ! folder.cdUp()) {
            break;
        }
    }
    return QString();
}

namespace {

struct QmakeCacheEntry
{
    QmakeCacheEntry() : loaded(false) {}

    QMutex mutex;
    QStringList paths;
    bool loaded;
};

struct QmakeCache
{
    QMutex mutex;
    QHash<QString, QSharedPointer<QmakeCacheEntry > > entries;
};

Q_GLOBAL_STATIC(QmakeCache, qmakeCache)

/*!
    Lists the include folders that @a project gives under @a spec, from
    @a qmake, caching each project and spec pair.
*/
QStringList projectSpecIncludePaths(
        const QString &project,
        const QString &spec,
        const QString &qmake)
{
    const QString key = project + QLatin1Char('\n') + spec
        + QLatin1Char('\n') + qmake;
    QSharedPointer<QmakeCacheEntry > entry;
    {
        QMutexLocker locker(&qmakeCache()->mutex);
        entry = qmakeCache()->entries.value(key);
        if (entry.isNull()) {
            entry.reset(new QmakeCacheEntry);
            qmakeCache()->entries.insert(key, entry);
        }
    }
    QMutexLocker locker(&entry->mutex);
    if (entry->loaded) {
        return entry->paths;
    }
    Project::Parser parser;
    QString error;
    QStringList paths;
    if (parser.run(
        project,
        qmake,
        QStringList() << QString(QLL("-spec")) << spec,
        &error
    )) {
        paths = parser.includePaths();
        entry->paths = paths;
        entry->loaded = true;
    } else {
        qWarning() << "Cannot obtain project include paths for" << project
                   << "with spec" << spec << error;
    }
    return paths;
}

} // namespace

/*!
    Lists the include folders that qmake reports for the project of
    @a path, or for the closest project at or above it when @a root is
    empty, under each spec of @a compilers, using @a qmake; each folder
    appears once, in order.
*/
QStringList FormatProjectPaths::includePaths(
        const QString &path,
        const QString &root,
        const QStringList &compilers,
        const QString &qmake)
{
    QStringList result;
    if (compilers.isEmpty()) {
        return result;
    }
    QString project;
    if ( ! root.trimmed().isEmpty()) {
        project = QDir::fromNativeSeparators(root.trimmed());
        if (QFileInfo(project).isRelative()) {
            project = QDir(QFileInfo(path).absolutePath()).filePath(project);
        }
        project = QDir::cleanPath(QFileInfo(project).absoluteFilePath());
        if ( ! QFileInfo(project).isFile()) {
            return result;
        }
    } else {
        project = FormatProjectPaths::closestProject(path);
    }
    if (project.isEmpty()) {
        return result;
    }
    const QString qmakePath = qmake.isEmpty()
        ? FormatProjectPaths::defaultQmake() : qmake;
    const int compilersCount = compilers.size();
    for (int i = 0; i < compilersCount; ++i) {
        const QStringList found = projectSpecIncludePaths(
            project,
            compilers.at(i),
            qmakePath
        );
        const int foundCount = found.size();
        for (int k = 0; k < foundCount; ++k) {
            if ( ! result.contains(found.at(k))) {
                result << found.at(k);
            }
        }
    }
    return result;
}
