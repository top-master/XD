// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef RULES_ARGS_ARRAY_H
#define RULES_ARGS_ARRAY_H

#include "config-array-obj.h"

#include <QtCore/QVariant>

class FormatArgsArray : public Config::ArrayObj
{
    Q_OBJECT
    typedef Config::ArrayObj super;
    Q_PROPERTY(QVariant lineCount READ lineCount)
public:

    explicit FormatArgsArray(
            const QStringList & arguments,
            QObject *parent = Q_NULLPTR);

    QVariant lineCount() const;
};

#endif // RULES_ARGS_ARRAY_H
