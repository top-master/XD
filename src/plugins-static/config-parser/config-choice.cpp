// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-choice.h"
#include "./config-condition.h"
#include "./config-escape.h"
#include "./config-name.h"


/*!
    @class Config::Choice
    @internal

    Validates a choice between words selected by conditional expressions,
    such as `hasStd("C++11") ? warn : ignore`, which Config::Condition
    compiles as a whole (see Condition::compile()); resolution runs
    only the condition and the branch it selects. A branch may spell its
    word in double quotes too, with the escapes of a C++ string literal
    (see Config::Escape), and may give a number instead, such as `2` or
    `cfg.joinArgs`. A choice without words takes any text in double quotes,
    and a bare name that nothing defines (no function of Config::Scopes, and
    no name of the condition), such as
    `hasCompiler("win32-msvc2010") ? Q_DECL_OVERRIDE_IL : override`; a name
    with signs, such as `win32-msvc2010`, needs the quotes.

    ```ini
    [Hints]
    keywordOverride = hasStd("C++11") ? warn : ignore
    ```
*/
Config::Choice::Choice(const QStringList & values)
    : m_values(values)
{
}

QSharedPointer<const Config::ValueMatcher > Config::Choice::create(
        const QStringList & values)
{
    return QSharedPointer<const Config::ValueMatcher >(new Choice(values));
}

QStringList Config::Choice::enumKeys() const
{
    return this->m_values.isEmpty() ? Evaluator::CompileContext::anyEnumKeys()
                                    : this->m_values;
}

/*!
    Validates @a value and preserves it in @a matched.
*/
Config::Match Config::Choice::match(
        const QString & value,
        const Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    Config::Match out;
    const Evaluator::CompileContext compiler(
        context->names(),
        &this->m_values,
        context->mismatchMode()
    );
    const QStringList program = Condition::compile(value, &compiler);
    // Reject expressions that fail compilation
    // or rely on percentage thresholds.
    if ( ! compiler.lastCompiled()) {
        out.error = compiler.lastErrorForCompile();
        return out;
    }
    // Reject choices relying on percentage thresholds without
    // overwriting error.
    if (Config::ValueMatcher::usesPercents(program)) {
        return out;
    }
    out.result = value.trimmed();
    out.isValid = true;
    return out;
}

Config::Match Config::Choice::matchLiteral(
        const QString & value,
        const Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    Config::Match out;
    const QString text = value.trimmed();
    QString literal;
    QString error;
    // Unquote escaped string literals, validate
    // bare names when open, else use raw text.
    if (Config::Escape::isQuoted(text)) {
        // Reject malformed escape sequences inside
        // double-quoted choice literals.
        if ( ! Config::Escape::unquote(text, &literal, &error)) {
            return out;
        }
    } else if (this->m_values.isEmpty()) {
        const Config::Match nameMatch = Config::Name().match(
            text,
            context
        );
        // Require bare open-choice literals to
        // form a valid C++ identifier or name.
        if ( ! nameMatch.isValid) {
            return out;
        }
        literal = nameMatch.result;
    } else {
        literal = text;
    }
    bool number = false;
    const double numeric = literal.toDouble(&number);
    const QVariant converted = this->convert(number ? QVariant(numeric)
                                                    : QVariant(literal));
    // Reject values that do not map to an integer or an accepted enum choice.
    if ( ! converted.isValid()) {
        return out;
    }
    out.result = text;
    out.isValid = true;
    return out;
}

/*!
    Builds why the choice does not take @a value, such as a bare branch with
    signs after a name nothing defines, or a condition that does not compile
    (see Condition::compile()); empty when it takes it, or no reason is known.
*/
QString Config::Choice::explain(
        const QString & value,
        const Evaluator::CompileContext *context
    ) const
{
    return this->match(value, context).error;
}

/*!
    Converts @a resolved, what the choice resolves to (see resolve()), to a
    listed word in its own spelling, any text when no word is listed, or a
    number as a qreal. Builds an invalid value for any other result, such as
    the 0.5 that `50%` reads as, since a choice of words takes no percent.
*/
QVariant Config::Choice::convert(const QVariant & resolved) const
{
    // Accept exact whole numbers while rejecting fractional percentages.
    if (resolved.type() == QVariant::Double) {
        const qreal number = resolved.toDouble();
        // Reject non-integer doubles such as evaluated percentages.
        if (number != qreal(qint64(number))) {
            return QVariant();
        }
        return resolved;
    }
    const QString word = resolved.toString();
    // Canonicalize case-insensitive matches against the enum key list.
    const int valuesCount = this->m_values.size();
    for (int i = 0; i < valuesCount; ++i) {
        // Return the canonical spelling defined in `m_values` on first match.
        if (this->m_values.at(i).compare(word, Qt::CaseInsensitive) == 0) {
            return this->m_values.at(i);
        }
    }
    // Reject non-string results and unknown words
    // when constrained by an enum list.
    if (resolved.type() != QVariant::String
        || ! this->m_values.isEmpty()
    ) {
        return QVariant();
    }
    return word;
}

/*!
    Describes the accepted words and conditional choices.
*/
QString Config::Choice::describe() const
{
    // Describe open-ended string choices separately from fixed keyword lists.
    if (this->m_values.isEmpty()) {
        return QString(QLL("a text in double quotes, optionally selected by a "
            "condition"));
    }
    return QString(QLL("a choice of %1, optionally selected by a condition"))
        .arg(this->m_values.join(QString(QLL(", "))));
}

/*!
    Resolves a choice referenced by another setting.
*/
QVariant Config::Choice::settingValue(
        const QString & value,
        const Evaluator::Context *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    const Evaluator::CompileContext compiler(
        context->names(),
        &m_values,
        context->mismatchMode()
    );
    const QStringList program = Config::Condition::compile(
        value,
        &compiler
    );
    // Abort resolution if compilation fails
    // or references disallowed percentages.
    if ( ! compiler.lastCompiled()
        || Config::ValueMatcher::usesPercents(program)
    ) {
        return QVariant();
    }
    const QVariant resolved = Config::Condition::resolve(
        program,
        QSet<QString >(),
        context
    );
    return context->lastResolvePassed() ? this->convert(resolved) : QVariant();
}

/*!
    Resolves @a expression at @a context: a word as a QString or a number
    as a qreal. The context records whether resolution passed and any error.
*/
QVariant Config::Choice::resolve(
        const QString & expression,
        const Evaluator::Context *context)
{
    Q_ASSERT(context);
    const QString text = expression.trimmed();
    Evaluator::MismatchScope scope(
        context,
        NameMismatchIgnore
    );
    const QStringList program = Condition::compile(text, context);
    scope.close();
    // Record a formatted compile failure on
    // `context` and stop before evaluation.
    if ( ! context->lastCompiled()) {
        context->m_lastResolvePassed = false;
        context->m_lastError = QString(QLL("invalid conditional choice: %1"))
            .arg(text);
        // Append the underlying parser error detail when available.
        if ( ! context->lastErrorForCompile().isEmpty()) {
            context->m_lastError += QLL(": ") + context->lastErrorForCompile();
        }
        return QVariant();
    }
    const QVariant result = Condition::resolve(
        program,
        QSet<QString >(),
        context
    );
    // Attach an evaluation error message if
    // runtime condition resolution failed.
    if ( ! context->lastResolvePassed()) {
        context->m_lastError = QString(QLL("cannot evaluate condition: %1"))
            .arg(text);
    }
    return result;
}
