// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./template-object.h"

#include "./args-array.h"
#include "../parser/condition-context.h"

#include "config-cache.h"

#include <QtCore/QRegExp>

/*!
    @class FormatTemplateObject
    @internal

    Offers `args` to the call templates of `[Replace.types]`: the arguments
    of the call that a template turns, as a FormatArgsArray, which a
    template reaches on with `args[<index>]` or `args.<name>(...)`.
    FormatConditionContext::registerObjects() adds it to the global scope
    of Config::Scopes once, as the tool starts. The `isLiteral()` slot
    checks a call argument for string literals.
*/

/*!
    Builds the arguments of the call that the template in question turns;
    at any other place, an empty list, whose `lineCount` still answers for
    the list the tool lays out there. A condition that compiles does not
    ask this name, hence the list is not built to find its members: the
    compile walks `FormatArgsArray` through the slot's return type instead
    (see ExpressionCompiler::call()), and the name always answers for the
    place it is asked at.
*/
FormatArgsArray *FormatTemplateObject::args() const
{
    Config::Cache::skip();
    const FormatConditionContext *format =
        static_cast<const FormatConditionContext * >(this->context());
    FormatArgsArray *arguments = format ? format->callArguments() : Q_NULLPTR;
    // Offers an empty list where the place turns no call template, and where
    // the name is asked with no place at all.
    if ( ! arguments) {
        if (this->m_args.isNull()) {
            this->m_args.reset(new FormatArgsArray(QStringList()));
        }
        arguments = this->m_args.data();
    }
    return arguments;
}

/*!
    Answers the positional argument registered as @a name for this call.
*/
QVariant FormatTemplateObject::dynamicValue(const QByteArray & name) const
{
    bool valid = false;
    // Answers no name but a `$1`, `$2`, and the like: a lookup of another
    // name reads no place, and builds no arguments.
    if ( ! name.startsWith('$')) {
        return QVariant();
    }
    const int index = name.mid(1).toInt(&valid) - 1;
    FormatArgsArray *arguments = this->args();
    // Return invalid when the placeholder index is out of bounds or unset.
    if ( ! valid
        || index < 0
        || ! arguments
        || index >= arguments->items().size()
        || arguments->items().at(index).isNull()
    ) {
        return QVariant();
    }
    return arguments->items().at(index);
}

/*!
    Registers the positional names used by @a text in a thread-local scope.
*/
QSharedPointer<Config::Scopes::Scope > FormatTemplateObject::argumentScope(
        const QString & text)
{
    const QSharedPointer<Config::Scopes::Scope > scope = Config::Scopes::push();
    FormatTemplateObject *object = new FormatTemplateObject;
    QRegExp argument(QString(QLL("\\$[1-9][0-9]*")));
    int position = 0;
    // Expose each `$N` placeholder referenced by the template as a truthy flag.
    while ((position = argument.indexIn(text, position)) >= 0) {
        const QByteArray name = argument.cap(0).toLatin1();
        object->setProperty(name.constData(), true);
        position += argument.matchedLength();
    }
    scope->add(object);
    return scope;
}

/*!
    Tells whether @a value starts with a double quote.
*/
bool FormatTemplateObject::isLiteral(const QVariant & value) const
{
    return value.toString().startsWith(QLatin1Char('"'));
}
