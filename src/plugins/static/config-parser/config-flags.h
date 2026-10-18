// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef CONFIG_FLAGS_H
#define CONFIG_FLAGS_H

#include "./config-value-matcher.h"

#include <QtCore/QHash>
#include <QtCore/QStringList>

namespace Config {

class Flags : public ValueMatcher
{
    typedef ValueMatcher super;
public:

    explicit Flags(
            const QString & typeName,
            bool ignorePrefix = false);

    static QSharedPointer<const ValueMatcher > create(
            const QString & typeName,
            bool ignorePrefix = false);

    Match match(
            const QString & value,
            const Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE;
    QString describe() const Q_DECL_OVERRIDE;
    QStringList enumKeys() const Q_DECL_OVERRIDE;
    QVariant convert(const QVariant & resolved) const Q_DECL_OVERRIDE;
    QVariant settingValue(
            const QString & value,
            const Evaluator::Context *context
        ) const Q_DECL_OVERRIDE;

private:

    void load();

    QString m_typeName;
    bool m_ignorePrefix;
    QStringList m_keys;
    QHash<QString, QString > m_canonical;
};

} // Namespace `Config`.

#endif // CONFIG_FLAGS_H
