// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./format-project-files.h"

#include <QtCore/QMutexLocker>

/*!
    @class FormatProjectFiles
    @internal

    Hands the files of the `--project` readings to the formatting, batch by
    batch, while later readings still add to them: each spec's qmake run adds
    its files, and each batch takes the ones no batch took yet. A file that
    several specs list is formatted once.
*/

/*!
    Adds each of @a files that no reading added yet, and each of
    @a includePaths not known yet, then wakes a takeUnparsed() that waits.
*/
void FormatProjectFiles::add(
        const QStringList & files,
        const QStringList & includePaths)
{
    QMutexLocker locker(&this->m_mutex);
    // Queues each newly discovered file path once, preserving arrival order.
    const int filesCount = files.size();
    for (int i = 0; i < filesCount; ++i) {
        // Deduplicates paths shared across multiple build specs.
        if ( ! this->m_isParsed.contains(files.at(i))) {
            this->m_isParsed.insert(files.at(i), false);
            this->m_order << files.at(i);
        }
    }
    // Merges newly discovered include directories without duplicates.
    const int includePathsCount = includePaths.size();
    for (int i = 0; i < includePathsCount; ++i) {
        // Appends unseen include folders in discovery order.
        if ( ! this->m_includePaths.contains(includePaths.at(i))) {
            this->m_includePaths << includePaths.at(i);
        }
    }
    this->m_changed.wakeAll();
}

/*!
    Marks the reading done, then wakes a takeUnparsed() that waits.
*/
void FormatProjectFiles::finish()
{
    QMutexLocker locker(&this->m_mutex);
    this->m_finished = true;
    this->m_changed.wakeAll();
}

/*!
    Builds the list of the files that no batch took yet, in the order they
    arrived, and marks them taken. With @a wait, it waits for files while
    none are left and the reading goes on; hence an empty list then means
    that the reading ended.
*/
QStringList FormatProjectFiles::takeUnparsed(bool wait)
{
    QMutexLocker locker(&this->m_mutex);
    QStringList taken;
    // Collects an unparsed batch or blocks until more files or finish arrive.
    for (;;) {
        // Sweeps queued files and marks any not yet formatted paths as taken.
        const int orderCount = this->m_order.size();
        for (int i = 0; i < orderCount; ++i) {
            const QString & path = this->m_order.at(i);
            // Claims `path` exclusively for the calling worker batch.
            if ( ! this->m_isParsed.value(path)) {
                this->m_isParsed.insert(path, true);
                taken << path;
            }
        }
        // Returns claimed files, or returns empty if non-blocking or done.
        if ( ! taken.isEmpty() || ! wait || this->m_finished) {
            return taken;
        }
        this->m_changed.wait(&this->m_mutex);
    }
}

/*!
    Builds the list of the include folders that the readings found so far.
*/
QStringList FormatProjectFiles::includePaths()
{
    QMutexLocker locker(&this->m_mutex);
    return this->m_includePaths;
}

/*!
    Tells whether the reading ended, hence no more files arrive.
*/
bool FormatProjectFiles::isFinished()
{
    QMutexLocker locker(&this->m_mutex);
    return this->m_finished;
}
