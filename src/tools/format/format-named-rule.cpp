// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./format-named-rule.h"

/*!
    @class FormatNamedRule
    @internal

    Carries a check's name and summary for its subclasses.
*/

/*!
    Builds the rule named @a name, which @a summary describes in one line.
*/
FormatNamedRule::FormatNamedRule(
        const char *name,
        const char *summary)
    : m_name(QString::fromLatin1(name)), m_summary(QString::fromLatin1(summary))
{
}

FormatNamedRule::FormatNamedRule(
        const QString &name,
        const char *summary)
    : m_name(name), m_summary(QString::fromLatin1(summary))
{
}

/*!
    Names the rule, the way `--rules` and the issues print it.
*/
const QString &FormatNamedRule::name() const
{
    return this->m_name;
}

/*!
    Says in one line what the rule checks.
*/
QString FormatNamedRule::summary() const
{
    return this->m_summary;
}
