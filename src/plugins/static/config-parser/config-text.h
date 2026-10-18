// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef CONFIG_TEXT_H
#define CONFIG_TEXT_H

#include <QtCore/QHash>
#include <QtCore/QSharedPointer>
#include <QtCore/QString>
#include <QtCore/QVariant>

namespace Config {

/*!
    @internal

    Carries the text of a setting as a value that a condition compares:
    compare() tells how this text stands to @a other, the way
    QString::compare() does. A plain text compares byte by byte, which the
    default compare() does; a subclass may override it to count another
    spelling equal, such as the alias of a choice word.
*/
class Text
{
public:

    inline Text() {}
    explicit inline Text(const QString & value) : m_value(value) {}
    inline virtual ~Text() {}

    inline virtual int compare(const QString & other) const
    { return m_value.compare(other); }
    inline QString value() const { return m_value; }
    inline QString toString() const { return m_value; }
    inline operator QString() const { return m_value; }

private:
    QString m_value;
};

/*!
    @internal

    Carries a word of a choice, where @a aliases maps another spelling (in
    lower case) to the word it stands for; hence compare() counts every
    alias equal to its word, as `open` and `wrap`, in any case.
*/
class AliasedText : public Text
{
public:

    inline AliasedText(
            const QString & value,
            const QHash<QString, QString > & aliases)
        : Text(value), m_aliases(aliases) {}
    inline virtual ~AliasedText() {}

    inline int compare(const QString & other) const Q_DECL_OVERRIDE_IL
    {
        return this->canonical(this->value()).compare(
            this->canonical(other),
            Qt::CaseInsensitive
        );
    }

private:

    inline QString canonical(const QString & word) const
    {
        const QString trimmed = word.trimmed();
        return m_aliases.value(trimmed.toLower(), trimmed);
    }

    QHash<QString, QString > m_aliases;
};

} // Namespace `Config`.

Q_DECLARE_METATYPE(QSharedPointer<Config::Text >)

#endif // CONFIG_TEXT_H
