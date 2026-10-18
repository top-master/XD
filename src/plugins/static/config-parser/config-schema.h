// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef CONFIG_SCHEMA_H
#define CONFIG_SCHEMA_H

#include "./config-section.h"
#include "./config-evaluator-context.h"

#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QReadWriteLock>
#include <QtCore/QSharedPointer>
#include <QtCore/QString>
#include <QtCore/qglobal.h>

namespace Config {

class Schema
{
public:

    /// A setting that a settings file holds, as Parser::store() takes it.
    struct StoredSetting
    {
        inline StoredSetting() : append(false) {}
        QString name;
        QString section;
        QString entry;
        QString value;
        bool append;
    };

    /// The settings of one settings file, which the schema checked once.
    struct FileSettings
    {
        QList<StoredSetting > settings;
        QString error;
        bool valid;
    };

    inline Schema() : m_initialNames(true) {}
    inline virtual ~Schema() {}
    inline explicit Schema(const Evaluator::CompileContext &context)
        : m_context(context), m_initialNames(true) {}

    void addSection(const Section & section);
    void setNames(const QStringList & names);
    inline const Evaluator::CompileContext *context() const { return &m_context; }
    inline Evaluator::CompileContext *context() { return &m_context; }
    Section section(const QString & name) const;
    Section sectionOf(const QString & name) const;
    inline const QList<Section > &sections() const { return m_sections; }
    Key key(const QString & name) const;
    bool isExpression(
            const QString & name,
            const QString & text,
            const Evaluator::CompileContext *context
        ) const;
    inline QStringList compile(
            const QString & name,
            const QString & text,
            const Evaluator::CompileContext *context
        ) const
    {
        return this->compile(this->key(name), text, context);
    }
    QStringList compile(
            const Key & found,
            const QString & text,
            const Evaluator::CompileContext *context
        ) const;
    QVariant eval(
            const QString & name,
            const QString & text,
            const Evaluator::Context *context
        ) const;
    QVariant reference(
            const QString & name,
            const QString & text,
            const Evaluator::Context *context
        ) const;
    QVariant resolve(
            const QString & name,
            const QStringList & program,
            const Evaluator::Context *context
        ) const;
    QVariant convert(
            const QString & name,
            const QVariant & resolved
        ) const;

    QStringList programFor(const QString & name) const;
    QSharedPointer<const FileSettings > settingsOfFile(
            const QString & path,
            qint64 size,
            qint64 modified,
            bool *found
        ) const;
    void keepFileSettings(
            const QString & path,
            qint64 size,
            qint64 modified,
            const QSharedPointer<const FileSettings > & settings
        ) const;

private:
    Q_DISABLE_COPY(Schema)

    /// The programs of the defaults, by the name of their setting, which
    /// every thread shares until one of them sets names of its own.
    struct Programs
    {
        inline Programs() {}
        /// Guards `values`, which several threads read at once.
        mutable QReadWriteLock lock;
        QHash<QString, QStringList > values;
    };

    /// The settings file that `settingsOfFile()` compares a file to.
    struct FileEntry
    {
        qint64 size;
        qint64 modified;
        QSharedPointer<const FileSettings > settings;
    };

    QSharedPointer<Programs > programs() const;
    static QSharedPointer<Programs > &threadPrograms(const Schema *schema);

    QList<Section > m_sections;
    /// The context that the schema's defaults compile over (see programFor()).
    Evaluator::CompileContext m_context;
    /// The programs that the schema was built with, which this thread
    /// overrides when it sets names (see setNames()).
    mutable QSharedPointer<Programs > m_programs;
    /// Tells whether setNames() has built the schema's own names yet.
    mutable bool m_initialNames;
    /// Guards `m_files` and `m_references`, which several threads read at once.
    mutable QReadWriteLock m_filesLock;
    /// The settings of the files that have been read, by absolute path.
    mutable QHash<QString, FileEntry > m_files;
    /// Threshold references whose answer depends only on `spaceUsed`, by name
    /// and compiled program.
    mutable QHash<QString, QVariant > m_references;
};

} // Namespace `Config`.

#endif // CONFIG_SCHEMA_H
