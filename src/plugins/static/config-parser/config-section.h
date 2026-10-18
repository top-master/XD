// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef CONFIG_SECTION_H
#define CONFIG_SECTION_H

#include "./config-choice.h"
#include "./config-key.h"
#include "./config-code.h"

#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>

namespace Config {

class Section
{
public:

    inline Section() {}
    explicit Section(const QString & name);

    inline bool isNull() const { return m_name.isEmpty(); }
    inline const QString &name() const { return m_name; }
    inline const QList<Key > &keys() const { return m_keys; }
    void addKey(
            const QString & name,
            const Matchers & matchers,
            const QString & defaultValue,
            const QHash<QString, QString > & aliases = QHash<QString, QString >(),
            Key::Setup setup = Q_NULLPTR,
            bool referenceThreshold = false);
    void addKey(
            const QString & name,
            const Matchers & matchers,
            const Code & defaultValue,
            const QHash<QString, QString > & aliases = QHash<QString, QString >(),
            Key::Setup setup = Q_NULLPTR,
            bool referenceThreshold = false);
    void addKey(
            const QString & name,
            const QStringList & words,
            const QString & defaultValue,
            const QHash<QString, QString > & aliases = QHash<QString, QString >());
    inline void addKey(
            const QString & name,
            const QStringList & choices,
            const Code & defaultValue,
            const QHash<QString, QString > & aliases = QHash<QString, QString >(),
            Key::Setup setup = Q_NULLPTR,
            bool referenceThreshold = false);
    void addAlias(
            const QString & alias,
            const QString & name
        );
    void extend(
            const Section & base,
            const QStringList & names);
    void extendPrefixed(
            const Section & base,
            const QString & prefix);
    void addFollower(
            const QString & name,
            const QString & baseName);
    void setOpen(const Matchers & matchers);

    inline bool isOpen() const { return ! m_openMatchers.isEmpty(); }
    inline const Matchers &openMatchers() const { return m_openMatchers; }

private:
    QString m_name;
    QList<Key > m_keys;
    Matchers m_openMatchers;
};

inline void Section::addKey(
        const QString & name,
        const QStringList & choices,
        const Code & defaultValue,
        const QHash<QString, QString > & aliases,
        Key::Setup setup,
        bool referenceThreshold)
{
    this->addKey(
        name,
        Matchers() << Choice::create(choices),
        defaultValue,
        aliases,
        setup,
        referenceThreshold
    );
}

} // Namespace `Config`.

#endif // CONFIG_SECTION_H
