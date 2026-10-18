// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef FORMAT_RULE_H
#define FORMAT_RULE_H

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QVariant>

class FormatDocument;
struct AstRuleOptions;

class FormatRule
{
public:

    virtual ~FormatRule();

    virtual const QString &name() const = 0;
    virtual QString summary() const = 0;
    virtual void run(FormatDocument *document) const = 0;
    virtual bool readsOtherFiles() const;
    virtual void applyIfEnabled(AstRuleOptions *options) const;
    virtual bool isCommentRule() const;

protected:

    QVariant cache(
            const FormatDocument *document,
            const QByteArray &key
        ) const;
    void setCache(
            FormatDocument *document,
            const QByteArray &key,
            const QVariant &value
        ) const;
};

#endif // FORMAT_RULE_H
