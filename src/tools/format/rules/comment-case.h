// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef RULES_COMMENT_CASE_H
#define RULES_COMMENT_CASE_H

#include "./comment.h"

#include <QtCore/QList>

class FormatCommentCaseRule : public FormatCommentRule
{
    typedef FormatCommentRule super;
public:

    static const QString &staticName()
    {
        QStringLiteralStatic(name, "comment-case");
        return name;
    }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }


    inline FormatCommentCaseRule()
        : super(
            staticName(),
            "Starts each comment with an upper-case letter."
        )
    {
    }

protected:

    void runGroup(
            FormatDocument *document,
            const QList<int > & group
        ) const Q_DECL_OVERRIDE;
};

#endif // RULES_COMMENT_CASE_H
