// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-flags.h"
#include "./config-evaluator-context.h"

#include <QtCore/QMetaEnum>
#include <QtCore/QMetaObject>
#include <QtCore/QMetaType>

/*!
    @class Config::Flags
    @internal

    Matches a choice of the values of a Qt registered enum or flag type,
    given by its meta type name such as `MyClass::MyFlags`, alone or joined
    by `|` as a list. With @a ignorePrefix true, a leading enum name is
    dropped from each key (`MarkNamespaceStyleKeepAsIs` becomes
    `keep-as-is`); CamelCase keys become kebab-case. It keeps the matched
    keys in the schema's spelling, joined by ` | `.
*/

/*!
    Builds the matcher of the values of the Qt enum type @a typeName.
*/
Config::Flags::Flags(
        const QString & typeName,
        bool ignorePrefix)
    : m_typeName(typeName), m_ignorePrefix(ignorePrefix)
{
    this->load();
}

/*!
    Builds a shared matcher of the values of the Qt enum type @a typeName.
*/
QSharedPointer<const Config::ValueMatcher > Config::Flags::create(
        const QString & typeName,
        bool ignorePrefix)
{
    return QSharedPointer<const Config::ValueMatcher >(
        new Config::Flags(typeName, ignorePrefix)
    );
}

namespace {

/*!
    Builds @a name in kebab case: each uppercase letter that starts a new
    word is lower-cased and led by `-`, and `_` becomes `-`.
*/
QString kebabCase(const QString & name)
{
    QString out;
    const int count = name.size();
    for (int i = 0; i < count; ++i) {
        const QChar c = name.at(i);
        if (c == QLatin1Char('_')) {
            if ( ! out.isEmpty() && ! out.endsWith(QLatin1Char('-'))) {
                out += QLatin1Char('-');
            }
            continue;
        }
        if (c.isUpper()) {
            const bool prevLower = i > 0
                && (name.at(i - 1).isLower() || name.at(i - 1).isDigit());
            const bool nextLower = i + 1 < count
                && name.at(i + 1).isLower();
            if ( ! out.isEmpty()
                && ! out.endsWith(QLatin1Char('-'))
                && (prevLower || nextLower)
            ) {
                out += QLatin1Char('-');
            }
            out += c.toLower();
            continue;
        }
        out += c.toLower();
    }
    return out;
}

} // namespace

/*!
    Finds the Qt enum type and fills the key list and lookup table.
*/
void Config::Flags::load()
{
    const QByteArray typeName = m_typeName.toUtf8();
    const int id = QMetaType::type(typeName.constData());
    if (id <= 0) {
        return;
    }
    const QMetaType meta(id);
    if ( ! meta.isValid() || ! meta.isEnum()) {
        return;
    }
    const QMetaObject *object = meta.metaObject();
    if ( ! object) {
        return;
    }
    const QByteArray normalizedType = QMetaObject::normalizedType(
        typeName.constData()
    );
    QMetaEnum found;
    const int count = object->enumeratorCount();
    for (int i = 0; i < count; ++i) {
        const QMetaEnum candidate = object->enumerator(i);
        if (QMetaObject::normalizedType(
                object->enumeratorTypeName(candidate.name()).constData()
            )
                == normalizedType
        ) {
            found = candidate;
            break;
        }
    }
    if ( ! found.isValid()) {
        const int separator = typeName.lastIndexOf("::");
        const QByteArray shortName = separator < 0
            ? typeName : typeName.mid(separator + 2);
        const int index = object->indexOfEnumerator(shortName.constData());
        if (index >= 0) {
            found = object->enumerator(index);
        }
    }
    if ( ! found.isValid()) {
        return;
    }
    const QByteArray enumName = found.name();
    const int keysCount = found.keyCount();
    for (int i = 0; i < keysCount; ++i) {
        QByteArray key = found.key(i);
        if (m_ignorePrefix && key.startsWith(enumName)) {
            const QByteArray rest = key.mid(enumName.size());
            if ( ! rest.isEmpty()) {
                key = rest;
            }
        }
        const QString canonical = kebabCase(QString::fromLatin1(key));
        if (canonical.isEmpty()) {
            continue;
        }
        m_keys << canonical;
        m_canonical.insert(canonical, canonical);
    }
}

/*!
    Matches @a value as one key or a `|` joined list of keys.
*/
Config::Match Config::Flags::match(
        const QString & value,
        const Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    Q_UNUSED(context);
    Config::Match out;
    if (m_canonical.isEmpty()) {
        return out;
    }
    const QStringList parts = value.split(QLatin1Char('|'));
    QStringList matched;
    const int partsCount = parts.size();
    for (int i = 0; i < partsCount; ++i) {
        const QString key = parts.at(i).trimmed().toLower();
        const QHash<QString, QString >::const_iterator found =
            m_canonical.constFind(key);
        if (key.isEmpty() || found == m_canonical.constEnd()) {
            return Config::Match();
        }
        matched << *found;
    }
    out.result = matched.join(QString(QLL(" | ")));
    out.isValid = true;
    return out;
}

/*!
    Builds the description of the keys this matcher takes.
*/
QString Config::Flags::describe() const
{
    if (m_keys.isEmpty()) {
        return QString(QLL("a value of %1")).arg(m_typeName);
    }
    return QString(QLL("one or more of %1, joined by |"))
        .arg(m_keys.join(QString(QLL(", "))));
}

QStringList Config::Flags::enumKeys() const
{
    return m_keys;
}

/*!
    Converts a resolved list to the schema spelling of its keys.
*/
QVariant Config::Flags::convert(const QVariant & resolved) const
{
    if (resolved.type() == QVariant::String) {
        const Evaluator::CompileContext empty;
        const Config::Match matched = this->match(
            resolved.toString(),
            &empty
        );
        if (matched.isValid) {
            return QVariant(matched.result);
        }
    }
    return QVariant();
}

QVariant Config::Flags::settingValue(
        const QString & value,
        const Evaluator::Context *context
    ) const
{
    Q_UNUSED(context);
    return this->convert(QVariant(value));
}
