// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef CONFIG_KEY_H
#define CONFIG_KEY_H

#include "./config-value-matcher.h"
#include "./config-code.h"

#include <QtCore/QHash>
#include <QtCore/QString>
#include <QtCore/QStringList>

namespace Config {

namespace Scopes {
class Scope;
} // Namespace `Scopes`.

/*!
    @internal

    Describes one setting a tool supports: its name (`<section>.<key>`, in
    lower case), the matchers of the values it takes (see
    Config::ValueMatcher), the value it has when nothing sets it, the program
    that value runs when it is code (see Config::Code and programFor()),
    and the other spellings of a value (such as `none` for an empty one).

    A key that extends another one (see Config::Section::extend()) names it
    in `extends`: until a file or an assignment overrides the key itself, its
    value is the extended key's current value.

    A null key (see isNull()), one without a name, stands for a setting that
    the schema does not list.
*/
class Key
{
public:

    typedef void (*Setup)(Scopes::Scope *scope);
    inline Key() : setup(Q_NULLPTR), referenceThreshold(false), open(false) {}

    inline bool isNull() const { return name.isEmpty(); }
    inline bool allowsCode() const
    {
        // Require every value matcher to permit evaluated expressions.
        const int matchersCount = matchers.size();
        for (int i = 0; i < matchersCount; ++i) {
            // Disallow code if any matcher rejects expression evaluation.
            if ( ! matchers.at(i)->allowsCode()) {
                return false;
            }
        }
        return true;
    }

    /*!
        Answers the program that the default of this key runs, over
        @a context, when it is code (see Config::Code); an empty list for a
        default that stands for a value as it reads.
    */
    inline QStringList programFor(
            const Evaluator::CompileContext *context) const
    {
        return this->code.program(context);
    }

    QString name;
    /// Gives the key's spelling within its section, as the schema declared it.
    QString displayName;
    Matchers matchers;
    QString defaultValue;
    /// The code of a default that is one, which programFor() compiles;
    /// empty for a default that stands for a value as it reads.
    Code code;
    QHash<QString, QString > aliases;
    /// Other spellings of this key's name, `<section>.<key>` in lower case.
    QStringList aliasNames;
    Setup setup;
    bool referenceThreshold;
    /// Lets the key follow the key it extends, `<section>.<key>` in lower
    /// case, until it is overridden; empty for a key of its own.
    QString extends;
    /// Marks a key an open section takes without listing it (see
    /// Config::Section::setOpen()).
    bool open;
};

} // Namespace `Config`.

#endif // CONFIG_KEY_H
