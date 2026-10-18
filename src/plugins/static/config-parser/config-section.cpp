// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-section.h"

#include "./config-word.h"

/*!
    @class Config::Section
    @internal

    Lists the settings of one section of a tool's settings files, such as the
    `[Types]` of `[Types] refSuffix = " "`; a settings file may hold any
    number of sections. Each key's name is `<section>.<key>`, in lower case.

    A null section (see isNull()), one without a name, stands for a section
    that the schema does not list.
*/

/*!
    Builds the empty section @a name (in any case), for addKey() to fill.
*/
Config::Section::Section(const QString & name)
    : m_name(name)
{
}

/*!
    Adds the setting @a name (the key within the section, in any case),
    which takes each value one of @a matchers matches, and starts as
    @a defaultValue, a value as it reads; @a aliases maps another spelling
    of a value to the value it stands for. A default that is code takes
    Config::Code instead (see the overload).
*/
void Config::Section::addKey(
        const QString & name,
        const Config::Matchers & matchers,
        const QString & defaultValue,
        const QHash<QString, QString > & aliases,
        Config::Key::Setup setup,
        bool referenceThreshold)
{
    Config::Key key;
    key.name = (this->m_name + QLatin1Char('.') + name).toLower();
    key.displayName = name;
    key.matchers = matchers;
    key.defaultValue = defaultValue;
    key.setup = setup;
    key.referenceThreshold = referenceThreshold;
    QHash<QString, QString >::const_iterator alias = aliases.constBegin();
    // Normalize every alias spelling to lowercase for case-insensitive lookup.
    const auto aliasesEnd = aliases.constEnd();
    for (; alias != aliasesEnd; ++alias) {
        key.aliases.insert(alias.key().toLower(), alias.value());
    }
    this->m_keys.append(key);
}

/*!
    Adds the setting @a name, whose default @a defaultValue is code: it takes
    each value one of @a matchers matches, and starts as @a defaultValue,
    whose program the key's programFor() compiles once (see
    Config::Code); @a aliases maps another spelling of a value to the value
    it stands for, @a setup adds the objects its conditions may call, and
    @a referenceThreshold makes its value a referenced threshold.
*/
void Config::Section::addKey(
        const QString & name,
        const Config::Matchers & matchers,
        const Config::Code & defaultValue,
        const QHash<QString, QString > & aliases,
        Config::Key::Setup setup,
        bool referenceThreshold)
{
    this->addKey(
        name,
        matchers,
        QString(defaultValue),
        aliases,
        setup,
        referenceThreshold
    );
    this->m_keys.last().code = defaultValue;
}

/*!
    Adds @a alias (the key within the section, in any case) as another
    spelling of @a name, a key this section lists: a file or an assignment
    that names @a alias sets @a name, and no value is kept under @a alias.
*/
void Config::Section::addAlias(
        const QString & alias,
        const QString & name
    )
{
    const QString target = (this->m_name + QLatin1Char('.') + name).toLower();
    const int keysCount = this->m_keys.size();
    for (int k = 0; k < keysCount; ++k) {
        if (this->m_keys.at(k).name == target) {
            this->m_keys[k].aliasNames.append(
                (this->m_name + QLatin1Char('.') + alias).toLower()
            );
            return;
        }
    }
}

/*!
    Extends the keys @a names (in any case) of the section @a base into this
    section: each gets the same matchers, default, and aliases, and follows
    the base key's value until a file or an assignment overrides it here
    (see Config::Key::extends). Hence a section can be the override of
    another one for just those keys.
*/
void Config::Section::extend(
        const Config::Section & base,
        const QStringList & names)
{
    // Copy each requested base key definition into this section as an override.
    const int namesCount = names.size();
    for (int n = 0; n < namesCount; ++n) {
        const QString baseName = (base.name()
                + QLatin1Char('.')
                + names.at(n)
            ).toLower();
        // Search the base section keys for the target key matching `baseName`.
        const int keysCount = base.keys().size();
        for (int k = 0; k < keysCount; ++k) {
            Config::Key key = base.keys().at(k);
            // Skip unrelated keys in the base section.
            if (key.name != baseName) {
                continue;
            }
            key.name = (this->m_name + QLatin1Char('.') + names.at(n))
                .toLower();
            for (int i = 0; i < key.aliasNames.size(); ++i) {
                key.aliasNames[i] = this->m_name.toLower()
                    + key.aliasNames.at(i).mid(base.name().size());
            }
            key.extends = baseName;
            this->m_keys.append(key);
        }
    }
}

/*!
    Adds the setting @p name that follows this section's key @p baseName (in
    any case): it takes the same values, with the same aliases, and gives the
    base key's value until a file or an assignment sets it (see
    Config::Key::extends). Hence one key can be the default of another
    one of the same section. Nothing is added for a @p baseName that this
    section has not added yet.
*/
void Config::Section::addFollower(
        const QString & name,
        const QString & baseName)
{
    const QString base = (this->m_name + QLatin1Char('.') + baseName).toLower();
    // Locate the sibling key within this section to clone its schema rules.
    for (int k = 0; k < this->m_keys.size(); ++k) {
        // Continue scanning until the matching sibling key name is found.
        if (this->m_keys.at(k).name != base) {
            continue;
        }
        Config::Key key = this->m_keys.at(k);
        key.name = (this->m_name + QLatin1Char('.') + name).toLower();
        key.displayName = name;
        key.aliasNames.clear();
        key.extends = base;
        this->m_keys.append(key);
        return;
    }
}

/*!
    Extends each key of the section @p base whose name starts with
    @p prefix (in any case) into this section, the way extend() does; hence
    a key that @p base gains later with that prefix needs no change here,
    as long as @p base has it before this call.
*/
void Config::Section::extendPrefixed(
        const Config::Section & base,
        const QString & prefix)
{
    const QString start = (base.name() + QLatin1Char('.') + prefix).toLower();
    QStringList names;
    // Gather all keys in `base` whose names begin with the requested prefix.
    const int keysCount = base.keys().size();
    for (int k = 0; k < keysCount; ++k) {
        const QString & name = base.keys().at(k).name;
        // Strip the section prefix before queuing the key name for `extend()`.
        if (name.startsWith(start)) {
            names << name.mid(base.name().size() + 1);
        }
    }
    this->extend(base, names);
}

/*!
    Adds the setting @a name that takes one of the fixed @a words (in any
    case) as its values; see the overload that takes matchers.
*/
void Config::Section::addKey(
        const QString & name,
        const QStringList & words,
        const QString & defaultValue,
        const QHash<QString, QString > & aliases)
{
    Config::Matchers matchers;
    // Wrap each fixed keyword string into a `Config::Word` matcher instance.
    const int wordsCount = words.size();
    for (int i = 0; i < wordsCount; ++i) {
        matchers << Config::Word::create(words.at(i));
    }
    this->addKey(name, matchers, defaultValue, aliases);
}

/*!
    Opens the section to keys it does not list: each such key takes the
    values @a matchers match, and keeps its own spelling (see
    Config::Parser::openEntries()). Hence a section can map names a tool
    cannot know in advance, such as the types a project renames.
*/
void Config::Section::setOpen(const Config::Matchers & matchers)
{
    this->m_openMatchers = matchers;
}
