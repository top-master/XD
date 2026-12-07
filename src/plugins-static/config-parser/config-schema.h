// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef CONFIG_SCHEMA_H
#define CONFIG_SCHEMA_H

#include "./config-section.h"
#include "./config-evaluator-context.h"

#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QMutex>
#include <QtCore/QString>
#include <QtCore/qglobal.h>

namespace Config {

class Schema
{
public:

    inline Schema() {}
    inline virtual ~Schema() {}
    inline explicit Schema(const Evaluator::CompileContext &context)
        : m_context(context) {}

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

private:
    Q_DISABLE_COPY(Schema)
    QList<Section > m_sections;
    /// The context that the schema's defaults compile over (see programFor()).
    Evaluator::CompileContext m_context;
    /// Guards `m_programs`, which several threads read at once.
    mutable QMutex m_programMutex;
    /// The programs of the defaults, by the name of their setting.
    mutable QHash<QString, QStringList > m_programs;
};

} // Namespace `Config`.

#endif // CONFIG_SCHEMA_H
