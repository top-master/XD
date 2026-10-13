#ifndef FIND_QMAKE_H
#define FIND_QMAKE_H

#include <QtCore/QFile>
#include <QtCore/QLibraryInfo>
#include <QtCore/QDebug>

/// Finds the qmake that built this test, else the one of the Qt build, else
/// the one on `PATH`.
class QExternalBuild
{
public:
    static QString findQMake();
};

inline QString QExternalBuild::findQMake()
{
#ifdef EXTERNAL_TESTS_QMAKE
    const QString recorded = QString::fromLocal8Bit(EXTERNAL_TESTS_QMAKE);
#ifdef Q_OS_WIN
    if (!recorded.isEmpty() && QFile::exists(recorded + QLL(".exe"))) {
        return recorded + QLL(".exe");
    }
    if (recorded.endsWith(QLL(".exe"), Qt::CaseInsensitive)
        && QFile::exists(recorded))
    {
        return recorded;
    }
#else
    if (!recorded.isEmpty() && QFile::exists(recorded)) {
        return recorded;
    }
#endif
#endif
    QString cmd = QLibraryInfo::location(QLibraryInfo::BinariesPath) + QLL("/qmake");
#ifdef Q_OS_WIN
    cmd.append(QLL(".exe"));
#endif
    if (QFile::exists(cmd)) {
        return cmd;
    }
    qWarning("qmake from build not found, fallback to PATH's qmake");
    return QLL("qmake");
}

/// An alias for `QExternalBuild::findQMake()`.
inline QString externalBuildQmake()
{
    return QExternalBuild::findQMake();
}

#endif
