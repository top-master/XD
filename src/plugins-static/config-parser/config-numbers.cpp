// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-numbers.h"
#include "./config-evaluator-context.h"

#include <QtCore/QStringList>
#include <QtCore/qmath.h>

#include <limits>

/*!
    @class Config::Numbers
    @internal

    Matches one whole number or more, joined by `|` (such as `75 | 51`), each
    within a range, and at most a given count of them (1 for a key that takes
    one number); a tool reads them in order, for instance as the runs of a
    task to try one after the other. It keeps them as `<n> | <n>`.
*/

/*!
    Builds the matcher of up to @a maximumCount numbers (any count for 0),
    each from @a minimum to @a maximum.
*/
Config::Numbers::Numbers(
        qint64 minimum,
        qint64 maximum,
        int maximumCount)
    : m_minimum(minimum), m_maximum(maximum), m_maximumCount(maximumCount)
{
}

/*!
    Builds a shared matcher of up to @a maximumCount numbers (any count for
    0), each from @a minimum to @a maximum, for a key's matchers.
*/
QSharedPointer<const Config::ValueMatcher > Config::Numbers::create(
        qint64 minimum,
        qint64 maximum,
        int maximumCount)
{
    return QSharedPointer<const Config::ValueMatcher >(
        new Config::Numbers(minimum, maximum, maximumCount)
    );
}

/*!
    Builds the numbers of @a value, in order; an empty list for a value with
    a part that is no whole number.
*/
QList<qint64 > Config::Numbers::parse(const QString & value)
{
    QList<qint64 > numbers;
    const QStringList parts = value.split(QLatin1Char('|'));
    // Parse each pipe-separated token into a signed 64-bit integer.
    const int partsCount = parts.size();
    for (int i = 0; i < partsCount; ++i) {
        bool ok = false;
        const qint64 number = parts.at(i).trimmed().toLongLong(&ok);
        // Abort and return an empty list if any part is not an integer.
        if ( ! ok) {
            return QList<qint64 >();
        }
        numbers << number;
    }
    return numbers;
}

/*!
    Matches @a value when each of its parts is a number within the range,
    and it has no more parts than the count allows.
*/
Config::Match Config::Numbers::match(
        const QString & value,
        const Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    Q_UNUSED(context);
    Config::Match out;
    const QList<qint64 > numbers = Config::Numbers::parse(value);
    // Fail when parsing failed or the list exceeds the allowed number count.
    if (numbers.isEmpty()
        || (this->m_maximumCount > 0
            && numbers.size() > this->m_maximumCount
        )
    ) {
        return out;
    }
    QStringList parts;
    // Validate bounds for each parsed integer
    // and rebuild normalized formatting.
    const int numbersCount = numbers.size();
    for (int i = 0; i < numbersCount; ++i) {
        // Reject values outside the inclusive minimum-to-maximum bounds.
        if (numbers.at(i) < this->m_minimum
            || numbers.at(i) > this->m_maximum
        ) {
            return out;
        }
        parts << QString::number(numbers.at(i));
    }
    out.result = parts.join(QString(QLL(" | ")));
    out.isValid = true;
    return out;
}

/*!
    Converts @a resolved, the number a key's program resolves to, such as
    the math `1 + 7 - 3`, into a whole number; text may hold a list of
    numbers. Builds an invalid value when the result is outside the range
    or count this matcher takes.
*/
QVariant Config::Numbers::convert(const QVariant & resolved) const
{
    // Re-validate and resolve pipe-separated integer lists returned as text.
    if (resolved.type() == QVariant::String) {
        const Evaluator::CompileContext empty;
        const Config::Match matched = this->match(
            resolved.toString(),
            &empty
        );
        // Convert only text values that match the
        // configured numeric list constraints.
        if (matched.isValid) {
            return this->settingValue(matched.result, Q_NULLPTR);
        }
        return QVariant();
    }
    // Reject non-numeric expression results that are neither string nor double.
    if (resolved.type() != QVariant::Double) {
        return QVariant();
    }
    // Removes the fractional part, such as from percent numbers, hence a
    // key of numbers takes whole ones.
    const qreal number = floor(resolved.toDouble());
    // Caps the number to the allowed range.
    if (number < qreal(this->m_minimum)) {
        return QVariant(this->m_minimum);
    }
    // Clamp evaluated values above `m_maximum` down to the configured ceiling.
    if (number > qreal(this->m_maximum)) {
        return QVariant(this->m_maximum);
    }
    return QVariant(qint64(number));
}

/*!
    Builds a number, or the original list when the setting holds several.
*/
QVariant Config::Numbers::settingValue(
        const QString & value,
        const Evaluator::Context *
    ) const
{
    const QList<qint64 > numbers = Config::Numbers::parse(value);
    return numbers.size() == 1 ? QVariant(double(numbers.first()))
                               : QVariant(value);
}

/*!
    Builds the description of the numbers this matcher takes.
*/
QString Config::Numbers::describe() const
{
    // Tailor phrasing to single numbers, bounded lists, or unbounded sequences.
    if (this->m_maximumCount == 1) {
        return QString(QLL("a number %1")).arg(this->range());
    }
    // Report the exact maximum count when more than one entry is permitted.
    if (this->m_maximumCount > 1) {
        return QString(QLL("up to %1 numbers %2, joined by |"))
            .arg(this->m_maximumCount)
            .arg(this->range());
    }
    return QString(QLL("numbers %1, joined by |")).arg(this->range());
}

/*!
    Builds the range of the numbers this matcher takes, as describe() names
    it: `from <minimum> to <maximum>`, or `of <minimum> or more` when only
    the size of a qint64 limits them.
*/
QString Config::Numbers::range() const
{
    // Format half-open upper bounds when `m_maximum` equals `qint64` max.
    if (this->m_maximum == std::numeric_limits<qint64 >::max()) {
        return QString(QLL("of %1 or more")).arg(this->m_minimum);
    }
    return QString(QLL("from %1 to %2")).arg(this->m_minimum)
        .arg(this->m_maximum);
}
