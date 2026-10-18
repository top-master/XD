// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef RULES_AS_WITH_H
#define RULES_AS_WITH_H

#include "./prose.h"

class FormatAsWithRule : public FormatProseRule
{
    typedef FormatProseRule super;
public:

    static const QString &staticName()
    {
        QStringLiteralStatic(name, "as-with");
        return name;
    }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }


    FormatAsWithRule();
};

#endif // RULES_AS_WITH_H
