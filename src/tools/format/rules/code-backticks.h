// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef RULES_CODE_BACKTICKS_H
#define RULES_CODE_BACKTICKS_H

#include "./comment.h"

#include <QtCore/QList>

class FormatCodeBackticksRule : public FormatCommentRule
{
    typedef FormatCommentRule super;
public:

    static const QString &staticName()
    {
        QStringLiteralStatic(name, "code-backticks");
        return name;
    }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }


    inline FormatCodeBackticksRule()
        : super(
            staticName(),
            "Wraps each code name of a plain comment, and each access chain of "
                "a doc-comment, in backticks."
        )
    {
    }

protected:

    void runGroup(
            FormatDocument *document,
            const QList<int > & group
        ) const Q_DECL_OVERRIDE;
};

#endif // RULES_CODE_BACKTICKS_H
