// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef FORMAT_PROJECT_PATHS_H
#define FORMAT_PROJECT_PATHS_H

#include <QtCore/QString>
#include <QtCore/QStringList>

/*!
    @class FormatProjectPaths
    @internal

    Finds the qmake project closest to a file and asks qmake for that
    project's include folders, once for each compiler spec.
*/
class FormatProjectPaths
{
public:

    static QString defaultQmake();
    static QString closestProject(const QString &path);
    static QStringList includePaths(
            const QString &path,
            const QString &root,
            const QStringList &compilers,
            const QString &qmake);
};

#endif // FORMAT_PROJECT_PATHS_H
