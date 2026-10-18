// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./condition-object.h"

#include "./condition-context.h"

#include "config-cache.h"

/*!
    @class FormatConditionObject
    @internal

    Offers the names that the tool's settings may use in a condition
    (see Config::Condition) at every place, each answered by the FormatConditionContext
    of the place in question (see Config::Object::context()):

    * `argCount(<depth>)` and `argCount(<depth>, <argument>)`: the
      arguments of the calls at that depth (see FormatConditionContext::argumentCount());
    * `chainContents(<index>)`: the width of the contents inside the
      delimiters of the `<index>`-th chain segment
      (see FormatConditionContext::chainContents());
    * `spaceRemaining`: the share of `[Structure] wrapMax` that is left on
      the line, from 0 to 1, as a percent reads (`20%` is 0.2); hence
      `spaceRemaining * cfg.wrapMax` gives its columns;
    * `spaceUsed`: the share of `[Structure] wrapMax` that the line uses,
      1 less `spaceRemaining`, as in `spaceUsed > 40%`;
    * `hasMoreArgs`: another argument follows the one in question; `isWrapping`:
    * the argument in question gets a line of its own, since
      the tool breaks its list;
    * `CONFIG_DIR`: the folder of the `.formatrc` that set the setting in
      question, such as the default of `[Code] includePrefix`;
    * `hasStd("<standard>")`: the project targets that C++ standard, such
      as `hasStd("C++11")` (see `[Lint] standards`);
    * `hasCompiler("<spec>")`: the project builds with that compiler, named
      by its qmake spec, such as `hasCompiler("win32-msvc2010")` (see
      `[Code] compilers`);
    * `is(<kind>)`: the list at the place is of that kind: `array`, a brace
      initializer list; `call`, a call's arguments; or `condition`, the
      condition of an `if` or a `while` (see FormatScopeConditions::targetIs());
    * `isOperator("<operator>")`: the token at the place is that operator,
      such as `isOperator("<<")` (see FormatScopeConditions::operatorIs());
    * `cfg.<key>`: the value that setting `<key>` of the condition's own
      section gives at the place, such as `cfg.wrapArgsOver`; and
      `cfg.<section>.<key>` gives the setting of another section, such as
      `cfg.comments.wrapMax` (see Config::CfgObject).

    FormatConditionContext::registerObjects() adds it to the global scope of
    Config::Scopes once, as the tool starts. A name the place cannot answer
    makes the condition miss a value; hence its setting's default decides.
*/

/*!
    Builds the share of `[Structure] wrapMax`, from 0 to 1, that is left on
    the line, as a percent of a condition reads (`20%` is 0.2); hence
    `spaceRemaining * cfg.wrapMax` gives its columns. Builds an invalid value
    where the place has no line to measure.
*/
QVariant FormatConditionObject::spaceRemaining() const
{
    Config::Cache::skip();
    const FormatConditionContext *format =
        static_cast<const FormatConditionContext * >(this->context());
    qreal percent = 0;
    // Returns invalid `QVariant` when context cannot measure remaining width.
    if ( ! format || ! format->spaceRemaining(&percent)) {
        return QVariant();
    }
    return percent / 100;
}

/*!
    Builds the share of `[Structure] wrapMax`, from 0 to 1, that the line
    uses at the place: 1 less spaceRemaining(), or an invalid value where
    the place does not know the line.
*/
QVariant FormatConditionObject::spaceUsed() const
{
    const QVariant remaining = this->spaceRemaining();
    // Propagates invalid `QVariant` when remaining width is unavailable.
    if ( ! remaining.isValid()) {
        return QVariant();
    }
    return 1 - remaining.toDouble();
}

/*!
    Builds whether another argument follows the one in question, or an
    invalid value where the place is no argument.
*/
QVariant FormatConditionObject::hasMoreArgs() const
{
    Config::Cache::skip();
    const FormatConditionContext *format =
        static_cast<const FormatConditionContext * >(this->context());
    bool value = false;
    // Returns invalid `QVariant` outside call or list argument positions.
    if ( ! format || ! format->hasMoreArgs(&value)) {
        return QVariant();
    }
    return value;
}

/*!
    Builds whether the argument in question gets a line of its own, or an
    invalid value where the place is no argument.
*/
QVariant FormatConditionObject::isWrapping() const
{
    Config::Cache::skip();
    const FormatConditionContext *format =
        static_cast<const FormatConditionContext * >(this->context());
    bool value = false;
    // Returns invalid `QVariant` when not evaluating inside an argument list.
    if ( ! format || ! format->isWrapping(&value)) {
        return QVariant();
    }
    return value;
}

/*!
    Builds the number of arguments that the calls at @a depth take, of the
    argument @a argument (one-based, or zero for every argument), or an
    invalid value where the place has no argument list.
*/
QVariant FormatConditionObject::argCount(
        int depth,
        int argument)
{
    Config::Cache::skip();
    const FormatConditionContext *format =
        static_cast<const FormatConditionContext * >(this->context());
    qreal count = 0;
    // Returns invalid `QVariant` when no argument list matches `depth`.
    if ( ! format || ! format->argumentCount(depth, argument, &count)) {
        return QVariant();
    }
    return count;
}

/*!
    Builds the number of `&&` and `||` operands in the range named by @a per
    (such as `pair-bundle`), or an invalid value where the place has none.
*/
QVariant FormatConditionObject::count(const QString & per)
{
    Config::Cache::skip();
    const FormatConditionContext *format =
        static_cast<const FormatConditionContext * >(this->context());
    qreal operands = 0;
    // Returns invalid `QVariant` when condition count is unknown for `per`.
    if ( ! format || ! format->conditionCount(per, &operands)) {
        return QVariant();
    }
    return operands;
}

/*!
    Builds the width of the contents inside delimiters of chain segment
    @a index, or an invalid value where the place is not a chain.
*/
QVariant FormatConditionObject::chainContents(int index)
{
    Config::Cache::skip();
    const FormatConditionContext *format =
        static_cast<const FormatConditionContext * >(this->context());
    qreal length = 0;
    // Returns invalid `QVariant` when the place is not a member chain.
    if ( ! format || ! format->chainContents(index, &length)) {
        return QVariant();
    }
    return length;
}

/*!
    Builds the folder of the `.formatrc` that set the setting in question,
    or an invalid value where no file set it.
*/
QVariant FormatConditionObject::CONFIG_DIR()
{
    Config::Cache::skip();
    const FormatConditionContext *format =
        static_cast<const FormatConditionContext * >(this->context());
    QString path;
    if ( ! format || ! format->configDir(&path)) {
        return QVariant();
    }
    return path;
}

/*!
    Builds whether the project targets the C++ standard @a standard, such as
    `C++11`, in any case, or an invalid value where the place does not know
    the project's standards.
*/
QVariant FormatConditionObject::hasStd(const QString & standard)
{
    return this->ask(&FormatConditionContext::hasStandard, standard);
}

/*!
    Builds whether the project builds with the compiler @a compiler, named by
    its qmake spec, such as `win32-msvc2010`, in any case, or an invalid
    value where the place does not know the project's compilers.
*/
QVariant FormatConditionObject::hasCompiler(const QString & compiler)
{
    return this->ask(&FormatConditionContext::hasCompiler, compiler);
}

/*!
    Builds whether the list at the place is of the kind @a kind, such as
    `array` (see FormatScopeConditions::targetIs()), or an invalid value
    where the place is no list, or the kind is unknown.
*/
QVariant FormatConditionObject::is(const QString & kind)
{
    Config::Cache::skip();
    return this->ask(&FormatConditionContext::isTarget, kind);
}

/*!
    Builds whether the token at the place is the operator @a operatorText,
    such as `<<`, or an invalid value where the place has no token.
*/
QVariant FormatConditionObject::isOperator(const QString & operatorText)
{
    Config::Cache::skip();
    return this->ask(&FormatConditionContext::isOperator, operatorText);
}

/*!
    Builds the answer of the context at the place to @a question about
    @a name, or an invalid value where the place has no such context, or
    the context does not know the answer.
*/
QVariant FormatConditionObject::ask(
        Question question,
        const QString & name
    ) const
{
    const FormatConditionContext *format =
        static_cast<const FormatConditionContext * >(this->context());
    bool value = false;
    // Returns invalid `QVariant` if context is absent or declines to answer.
    if ( ! format || ! (format->*question)(name, &value)) {
        return QVariant();
    }
    return value;
}
