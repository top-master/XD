// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef RULES_TEMPLATE_OBJECT_H
#define RULES_TEMPLATE_OBJECT_H

#include "./args-array.h"
#include "config-object.h"
#include "config-scopes.h"

#include <QtCore/QScopedPointer>
#include <QtCore/QString>

class FormatTemplateObject : public Config::Object
{
    Q_OBJECT
    typedef Config::Object super;
public slots:

    FormatArgsArray *args() const;
    bool isLiteral(const QVariant & value) const;
public:

    QVariant dynamicValue(const QByteArray & name) const Q_DECL_OVERRIDE;
    static QSharedPointer<Config::Scopes::Scope > argumentScope(
            const QString & text);

private:
    mutable QScopedPointer<FormatArgsArray > m_args;
};

#endif // RULES_TEMPLATE_OBJECT_H
