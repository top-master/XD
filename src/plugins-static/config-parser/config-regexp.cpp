// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-regexp.h"

#include <QtCore/QStringList>

/*!
    The text a replacement by regular expression starts with.
*/
static const char regExpPrefix[] = "regexp/";

/*!
    @class Config::RegExp
    @internal

    Matches a replacement by regular expression, written as
    `regexp/<pattern>/<replacement>/`: a tool that reads such a setting runs
    the replacement on the text that the setting governs, instead of a fixed
    value. A `\/` stands for a `/` inside the pattern or the replacement; the
    replacement names the whole match as `\0` and the pattern's groups as
    `\1` to `\99` (see Config::Replacement).

    A `| <value>` after it names the value that applies where the pattern
    matches nothing, such as `regexp/<pattern>/<replacement>/ | keep-as-is`;
    split() parts the two, and Config::Parser checks the fallback against the
    key's other matchers.

    ```ini
    [Types]
    custom = regexp/^Foo(.*)$/Bar\1/ | keep-as-is
    ```
*/

/*!
    Builds a shared matcher of `regexp/<pattern>/<replacement>/` values, for
    the matchers of a key.
*/
QSharedPointer<const Config::ValueMatcher > Config::RegExp::create()
{
    return QSharedPointer<const Config::ValueMatcher >(new Config::RegExp);
}

/*!
    Splits @a value, a `regexp/<pattern>/<replacement>/` that may go on with
    `| <fallback>`, into @a head (the part up to the closing `/`) and
    @a fallback (the trimmed value after the `|`, which may be empty), and
    whether there is a `|` into @a hasFallback; returns false for a
    value of any other form.
*/
bool Config::RegExp::split(
        const QString & value,
        QString *head,
        QString *fallback,
        bool *hasFallback)
{
    head->clear();
    fallback->clear();
    *hasFallback = false;
    const QString prefix = QString::fromLatin1(regExpPrefix);
    // Reject values that do not begin with the required `regexp/` prefix.
    if ( ! value.startsWith(prefix)) {
        return false;
    }

    // Finds the closing `/`, the second one that no backslash escapes; a
    // backslash takes the character after it along, a backslash included.
    int slashes = 0;
    int end = -1;
    // Scan past pattern and replacement delimiters
    // while skipping escaped characters.
    const int valueCount = value.size();
    const int prefixCount = prefix.size();
    for (int i = prefixCount; i < valueCount; ++i) {
        // Advance past backslash escapes, else
        // stop at the second unescaped slash.
        if (value.at(i) == QLatin1Char('\\') && i + 1 < value.size()) {
            ++i;
        } else if (value.at(i) == QLatin1Char('/') && ++slashes == 2) {
            // Mark the byte offset just past the closing slash delimiter.
            end = i + 1;
            break;
        }
    }
    // Fail when either the middle or closing unescaped slash is missing.
    if (end < 0) {
        return false;
    }
    const QString rest = value.mid(end).trimmed();
    // Reject trailing text after the closing slash unless introduced by `|`.
    if ( ! rest.isEmpty() && ! rest.startsWith(QLatin1Char('|'))) {
        return false;
    }
    *head = value.left(end);
    *fallback = rest.mid(1).trimmed();
    *hasFallback = ! rest.isEmpty();
    return true;
}

/*!
    Parses the pattern and the replacement of @a value (see split(); any
    fallback is left out) into @a pattern and @a replacement; returns false
    for a value of another form, for a pattern that is no valid regular
    expression, or for a replacement that names a group the pattern does not
    have (see Config::Replacement).
*/
bool Config::RegExp::parse(
        const QString & value,
        QRegularExpression *pattern,
        Config::Replacement *replacement)
{
    QString reason;
    return Config::RegExp::read(value, pattern, replacement, &reason);
}

/*!
    Parses @a value as parse() does, and gives why it fails to @a reason: a
    missing closing `/`, text after the value other than a fallback, an empty
    pattern, a pattern that is no valid regular expression (with what is wrong,
    and where), or a replacement that names a group the pattern does not have.
*/
bool Config::RegExp::read(
        const QString & value,
        QRegularExpression *pattern,
        Config::Replacement *replacement,
        QString *reason)
{
    QString head;
    QString fallback;
    bool hasFallback = false;
    // Split `value` into its `regexp/.../.../` body and any trailing fallback.
    if ( ! Config::RegExp::split(value, &head, &fallback, &hasFallback)) {
        *reason = QString(QLL("the regexp needs a closing `/`, and only a "
                              "`| <value>` after it."));
        return false;
    }

    // Parts the pattern from the replacement at the first `/` that no
    // backslash escapes, and turns each `\/` back into a `/`; any other
    // backslash pair stays, for the pattern or the replacement to read.
    QStringList parts;
    QString part;
    // Split head into pattern and replacement sections while unescaping `\/`.
    const int headCount = head.size();
    for (int i = int(sizeof(regExpPrefix) - 1); i < headCount - 1; ++i) {
        const QChar c = head.at(i);
        // Handle escaped chars, unescaped section
        // separator slashes, else copy char.
        if (c == QLatin1Char('\\') && i + 1 < head.size() - 1) {
            const QChar next = head.at(++i);
            // Keep the backslash unless it specifically
            // escapes a slash separator.
            if (next != QLatin1Char('/')) {
                part += c;
            }
            part += next;
        } else if (c == QLatin1Char('/')) {
            // Finalize the current pattern segment
            // before starting replacement text.
            parts << part;
            part.clear();
        } else {
            part += c;
        }
    }
    parts << part;
    // Require exactly two sections with a non-empty regular expression pattern.
    if (parts.size() != 2 || parts.at(0).isEmpty()) {
        *reason = QString(QLL("the regexp needs a pattern and a replacement."));
        return false;
    }
    *pattern = QRegularExpression(parts.at(0));
    // Report syntax diagnostics if the compiled pattern is invalid.
    if ( ! pattern->isValid()) {
        *reason = QString(QLL("the pattern `%1` is no valid regular expression: "
                              "%2 at offset %3.")).arg(
                                  parts.at(0),
                                  pattern->errorString(),
                                  QString::number(pattern->patternErrorOffset())
                              );
        return false;
    }
    // Validate that all replacement capture backreferences exist in `pattern`.
    if ( ! Config::Replacement::parse(
        parts.at(1),
        pattern->captureCount(),
        replacement
    )) {
        *reason = QString(QLL("the replacement `%1` names a group that the "
                              "pattern does not have (it has %2).")).arg(
                                  parts.at(1),
                                  QString::number(pattern->captureCount())
                              );
        return false;
    }
    return true;
}

/*!
    Matches @a value when it is a `regexp/<pattern>/<replacement>/` with a
    valid pattern and no fallback (Config::Parser matches a fallback on its
    own), and keeps it as it is.
*/
Config::Match Config::RegExp::match(
        const QString & value,
        const Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    Config::Match out;
    QString head;
    QString fallback;
    bool hasFallback = false;
    QRegularExpression pattern;
    Config::Replacement replacement;
    // Reject values that fail splitting, carry a fallback, or fail parsing.
    if ( ! Config::RegExp::split(value, &head, &fallback, &hasFallback)
        || hasFallback
        || ! Config::RegExp::parse(value, &pattern, &replacement)
    ) {
        out.error = this->explain(value, context);
        return out;
    }
    out.result = value;
    out.isValid = true;
    return out;
}

/*!
    Builds why @a value, which starts with `regexp/`, is no replacement by
    regular expression (see read()), or why its fallback is none, being one
    more such replacement; empty for any other value, which the other
    matchers of the key describe.
*/
QString Config::RegExp::explain(
        const QString & value,
        const Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    Q_UNUSED(context);
    QString head;
    QString fallback;
    bool hasFallback = false;
    const QString text = value.trimmed();
    // Skip values that do not attempt `regexp/` syntax.
    if ( ! text.startsWith(QLatin1String(regExpPrefix))) {
        return QString();
    }
    const QString pattern =
        Config::RegExp::split(text, &head, &fallback, &hasFallback)
        ? head : text;
    QRegularExpression parsed;
    Config::Replacement replacement;
    QString reason;
    // Explain parse or regex compilation failures in the head expression first.
    if ( ! Config::RegExp::read(pattern, &parsed, &replacement, &reason)) {
        return reason;
    }
    // Reject chained `regexp/` expressions supplied as a fallback clause.
    if (hasFallback && fallback.startsWith(QLatin1String(regExpPrefix))) {
        return QString(QLL("the fallback `%1` is a regexp, which no fallback "
                           "may be.")).arg(fallback);
    }
    return QString();
}

/*!
    Builds the description of a replacement by regular expression.
*/
QString Config::RegExp::describe() const
{
    return QString(QLL("\"regexp/<pattern>/<replacement>/\" (with \" | <value>\" for "
                       "where it matches nothing)"));
}
