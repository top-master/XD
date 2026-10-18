// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-name.h"

#include <QtCore/QGlobalStatic>
#ifndef QT_NO_THREAD
#include <QtCore/QThreadStorage>
#endif
#include <QtCore/QRegExp>


namespace {

#ifndef QT_NO_THREAD
Q_GLOBAL_STATIC(QThreadStorage<QRegExp >, plainName)
Q_GLOBAL_STATIC(QThreadStorage<QRegExp >, callName)

QRegExp &namePattern(bool takesCall)
{
    QThreadStorage<QRegExp > *storage = takesCall ? callName() : plainName();
    if ( ! storage->hasLocalData()) {
        // Matches identifiers joined by `::`, optionally followed by a call.
        storage->setLocalData(QRegExp(takesCall
            ? QString(QLL("(::)?[A-Za-z_*][A-Za-z0-9_*]*(::[A-Za-z_*][A-Za-z0-9_*]*)*(\\(.*\\))?"))
            : QString(QLL("(::)?[A-Za-z_*][A-Za-z0-9_*]*(::[A-Za-z_*][A-Za-z0-9_*]*)*"))));
    }
    return storage->localData();
}
#else
/// Matches a C++ name: identifiers joined by `::`, `*` standing for any part.
Q_GLOBAL_STATIC_WITH_ARGS(
    QRegExp,
    plainName,
    (QString(QLL("(::)?[A-Za-z_*][A-Za-z0-9_*]*(::[A-Za-z_*][A-Za-z0-9_*]*)*")))
)

/// Matches such a name, with any arguments of a call in parentheses after it.
Q_GLOBAL_STATIC_WITH_ARGS(
    QRegExp,
    callName,
    (QString(QLL("(::)?[A-Za-z_*][A-Za-z0-9_*]*(::[A-Za-z_*][A-Za-z0-9_*]*)*(\\(.*\\))?")))
)

QRegExp &namePattern(bool takesCall)
{
    return takesCall ? *callName() : *plainName();
}
#endif

} // namespace

/*!
    @class Config::Name
    @internal

    Matches a C++ name, such as `QLatin1String` or `::Qt::CaseSensitive`: one
    identifier or more joined by `::`, which may start with `::` to name the
    global scope; a `*` in it stands for any part of a name, such as
    `dispose*`. It keeps the name as written, without the spaces around it.

    One that takes a call matches a call of such a name as well, with any
    arguments in its parentheses, such as `QLL($1)` (see the template of
    `[Replace.types]` in the format tool's README).

    ```cpp
    // Accepts: ::Qt::CaseSensitive, dispose*, QLL($1)
    ```
*/

/*!
    Builds a shared matcher of a name, for a key's matchers.
*/
QSharedPointer<const Config::ValueMatcher > Config::Name::create(bool takesCall)
{
    return QSharedPointer<const Config::ValueMatcher >(new Config::Name(takesCall));
}

/*!
    Matches @a value when it is a C++ name.
*/
Config::Match Config::Name::match(
        const QString & value,
        const Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    Q_UNUSED(context);
    Config::Match out;
    const QString trimmed = value.trimmed();
    // Each thread keeps its own mutable `QRegExp` match state.
    const QRegExp &name = namePattern(this->m_takesCall);
    // Rejects trimmed values that do not match the qualified name grammar.
    if ( ! name.exactMatch(trimmed)) {
        return out;
    }
    out.result = trimmed;
    out.isValid = true;
    return out;
}

/*!
    Builds the description of a name, for an error.
*/
QString Config::Name::describe() const
{
    // Advertise call-template syntax only when the matcher permits arguments.
    if (this->m_takesCall) {
        return QString(QLL("a C++ name, such as ::QLL, or a call of one, such as QLL($1)"));
    }
    return QString(QLL("a C++ name, such as ::QLatin1String"));
}
