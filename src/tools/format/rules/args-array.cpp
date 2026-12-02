// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./args-array.h"

#include "../parser/condition-context.h"

#include "config-cache.h"

/*!
    @class FormatArgsArray
    @internal

    Offers the arguments of a call that `[Replace.types]` turns to its call
    template, as `args`: each argument as the source writes it, with the
    names of Config::ArrayObj, such as
    `args[0]` and `args.join(", ")`. At any place, `args.lineCount` gives the
    number of lines its arguments take once the tool has wrapped the list,
    where a line that holds only the `(` or the `)`, with no argument on it,
    gives no count (see FormatConditionContext::argumentLines()).
*/

/*!
    Builds the array of @a arguments, a child of @a parent.
*/
FormatArgsArray::FormatArgsArray(
        const QStringList & arguments,
        QObject *parent)
    : super(arguments, parent)
{
}

/*!
    Builds the number of lines the arguments at the place take once the tool
    has wrapped the list, or an invalid value where the place has no such
    list, or its line count is not known yet.
*/
QVariant FormatArgsArray::lineCount() const
{
    Config::Cache::skip();
    const FormatConditionContext *format =
        static_cast<const FormatConditionContext * >(this->context());
    int lines = 0;
    // Answers nothing where no list is being laid out.
    if ( ! format || ! format->argumentLines(&lines)) {
        return QVariant();
    }
    return lines;
}
