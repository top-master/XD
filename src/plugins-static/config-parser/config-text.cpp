// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-text.h"

/*!
    Answers how this text stands to @a other: the binary compare of the
    texts, as QString::compare() gives it; a subclass may override it.
*/
int Config::Text::compare(const QString & other) const
{
    return m_value.compare(other);
}

/*!
    Builds the word @a value with @a aliases, which map another spelling, in
    lower case, to the word it stands for.
*/
Config::AliasedText::AliasedText(
        const QString & value,
        const QHash<QString, QString > & aliases)
    : Text(value), m_aliases(aliases)
{
}

/*!
    Answers @a word as the word it stands for when @a word is an alias, in
    any case, else @a word itself.
*/
QString Config::AliasedText::canonical(const QString & word) const
{
    const QString trimmed = word.trimmed();
    return m_aliases.value(trimmed.toLower(), trimmed);
}

/*!
    Answers how this word stands to @a other, counting the alias of either
    spelling equal to the word it stands for, in any case.
*/
int Config::AliasedText::compare(const QString & other) const
{
    return this->canonical(this->value()).compare(
        this->canonical(other),
        Qt::CaseInsensitive
    );
}
