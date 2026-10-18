// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef RULES_US_SPELLING_H
#define RULES_US_SPELLING_H

#include "./prose.h"

class FormatUsSpellingRule : public FormatProseRule
{
    typedef FormatProseRule super;
public:

    static const QString &staticName()
    {
        QStringLiteralStatic(name, "us-spelling");
        return name;
    }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }


    FormatUsSpellingRule();
};

#endif // RULES_US_SPELLING_H
