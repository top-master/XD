// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-value-matcher.h"
#include "./config-evaluator-context.h"

/*!
    @class Config::ValueMatcher
    @internal

    Decides which values a setting takes: a key lists its matchers,
    and a value counts when one of them matches it.
    A tool subclasses it for a value form of its own;
    Config::Word and Config::AnySpace cover the common ones.
*/

/*!
    Destroys the matcher.
*/
Config::ValueMatcher::~ValueMatcher()
{
}

Config::Match Config::ValueMatcher::matchLiteral(
        const QString & value,
        const Evaluator::CompileContext *context
    ) const
{
    return this->match(value, context);
}

/*!
    Builds why this matcher does not take @a value, for the error of a value no
    matcher of the key takes, such as an undefined name a sign follows; empty
    when the description of the values it takes says enough (see describe()).
*/
QString Config::ValueMatcher::explain(
        const QString &,
        const Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    Q_UNUSED(context);
    return QString();
}

bool Config::ValueMatcher::allowsCode() const
{
    return true;
}

namespace {

class NoCode : public Config::ValueMatcher
{
public:

    Config::Match match(
            const QString &,
            const Config::Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE
    {
        Q_ASSERT(context != Q_NULLPTR);
        Q_UNUSED(context);
        return Config::Match();
    }
    QString describe() const Q_DECL_OVERRIDE { return QString(); }
    bool allowsCode() const Q_DECL_OVERRIDE { return false; }
};

} // namespace

/*!
    Builds a marker that restricts a setting to literal values.
*/
QSharedPointer<const Config::ValueMatcher > Config::forbidCode()
{
    return QSharedPointer<const Config::ValueMatcher >(new NoCode);
}

/*!
    Lists the words this matcher takes; a matcher that takes none lists
    none, hence a value of the key is an expression or a value as it reads
    (see Config::Choice::enumKeys()).
*/
QStringList Config::ValueMatcher::enumKeys() const
{
    return QStringList();
}

/*!
    Tells whether @a program uses a percent term, `p:<number>`.
*/
bool Config::ValueMatcher::usesPercents(const QStringList & program)
{
    // Scan compiled bytecode instructions for any `p:` percentage operand.
    const int programCount = program.size();
    for (int i = 0; i < programCount; ++i) {
        // Return true immediately when a percentage
        // threshold instruction appears.
        if (program.at(i).startsWith(QLL("p:"))) {
            return true;
        }
    }
    return false;
}

/*!
    Converts @a resolved, what a key's compiled program resolves to (see
    Config::Condition::resolve()), into the value of the type the key takes.
    An invalid value leaves the result to the next matcher of the key.
*/
bool Config::ValueMatcher::append(
        const QString &current,
        const QString &addition,
        QString *result) const
{
    Q_UNUSED(current);
    Q_UNUSED(addition);
    Q_UNUSED(result);
    return false;
}

QVariant Config::ValueMatcher::convert(const QVariant & resolved) const
{
    // Allow only scalar string, boolean, and
    // numeric variants for literal matching.
    if (resolved.type() != QVariant::String
        && resolved.type() != QVariant::Bool
        && resolved.type() != QVariant::Int
        && resolved.type() != QVariant::UInt
        && resolved.type() != QVariant::LongLong
        && resolved.type() != QVariant::ULongLong
        && resolved.type() != QVariant::Double
    ) {
        return QVariant();
    }
    const Evaluator::CompileContext empty;
    const Config::Match matched = this->matchLiteral(
        resolved.toString(),
        &empty
    );
    return matched.isValid ? QVariant(matched.result) : QVariant();
}

/*!
    Builds the value a setting exposes to another condition.
*/
QVariant Config::ValueMatcher::settingValue(
        const QString & value,
        const Evaluator::Context *
    ) const
{
    return value;
}

QSharedPointer<const Config::ValueMatcher > Config::Boolean::create()
{
    return QSharedPointer<const Config::ValueMatcher >(new Config::Boolean);
}

Config::Match Config::Boolean::match(
        const QString & value,
        const Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    Q_UNUSED(context);
    Config::Match out;
    // Accept `"true"` and its `"yes"` alias in any letter case.
    if (value.compare(QLL("true"), Qt::CaseInsensitive) == 0
        || value.compare(QLL("yes"), Qt::CaseInsensitive) == 0
    ) {
        out.result = QString(QLL("true"));
        out.isValid = true;
        return out;
    }
    // Accept `"false"` and its `"no"` alias in any letter case.
    if (value.compare(QLL("false"), Qt::CaseInsensitive) == 0
        || value.compare(QLL("no"), Qt::CaseInsensitive) == 0
    ) {
        out.result = QString(QLL("false"));
        out.isValid = true;
        return out;
    }
    return out;
}

QString Config::Boolean::describe() const
{
    return QString(QLL("true or false, or yes or no"));
}

/*!
    Converts @a resolved, what a key's program resolves to, into whether a
    condition holds: a number 1 or 0, as a condition, or a true or false.
    Builds an invalid value for a share, such as the 0.5 that `50%` reads as,
    since a yes-or-no key takes no percent.
*/
QVariant Config::Boolean::convert(const QVariant & resolved) const
{
    // Pass existing boolean variants straight through unchanged.
    if (resolved.type() == QVariant::Bool) {
        return resolved;
    }
    // Accept integer 0 and 1 numbers while rejecting fractional shares.
    if (resolved.type() == QVariant::Double) {
        const double number = resolved.toDouble();
        return number == 0 || number == 1 ? QVariant(number != 0) : QVariant();
    }
    // Parse `"true"` or `"false"` string literals as boolean values.
    if (resolved.type() == QVariant::String) {
        const Evaluator::CompileContext empty;
        const Config::Match matched = this->match(
            resolved.toString(),
            &empty
        );
        // Convert valid normalized boolean strings into
        // `QVariant` boolean values.
        if (matched.isValid) {
            return QVariant(matched.result == QLL("true"));
        }
    }
    return QVariant();
}

QVariant Config::Boolean::settingValue(
        const QString & value,
        const Evaluator::Context *
    ) const
{
    return this->convert(value);
}
