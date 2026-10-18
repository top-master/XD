// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef CONFIG_CHOICE_H
#define CONFIG_CHOICE_H

#include "./config-value-matcher.h"

#include <QtCore/QVariant>

namespace Config {

class Choice : public ValueMatcher
{
    typedef ValueMatcher super;
public:

    explicit Choice(const QStringList & values = QStringList());
    static QSharedPointer<const ValueMatcher > create(
            const QStringList & values = QStringList());
    Match match(
            const QString & value,
            const Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE;
    Match matchLiteral(
            const QString & value,
            const Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE;
    QString describe() const Q_DECL_OVERRIDE;
    QString explain(
            const QString & value,
            const Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE;
    QStringList enumKeys() const Q_DECL_OVERRIDE;
    QVariant convert(const QVariant & resolved) const Q_DECL_OVERRIDE;
    QVariant settingValue(
            const QString & value,
            const Evaluator::Context *context
        ) const Q_DECL_OVERRIDE;
    static QVariant resolve(
            const QString & expression,
            const Evaluator::Context *context);

private:
    QStringList m_values;
};

} // Namespace `Config`.

#endif // CONFIG_CHOICE_H
