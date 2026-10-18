// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef RULES_MARK_BANNER_H
#define RULES_MARK_BANNER_H

#include "./comment.h"

#include <QtCore/QList>

class FormatMarkBannerRule : public FormatCommentRule
{
    typedef FormatCommentRule super;
public:

    static const QString &staticName()
    {
        QStringLiteralStatic(name, "mark-banner");
        return name;
    }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }


    inline FormatMarkBannerRule()
        : super(
            staticName(),
            "Writes a section divider as // MARK: <label>."
        )
    {
    }

protected:

    void runGroup(
            FormatDocument *document,
            const QList<int > & group
        ) const Q_DECL_OVERRIDE;
};

#endif // RULES_MARK_BANNER_H
