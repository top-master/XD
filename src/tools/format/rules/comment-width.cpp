// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./comment-width.h"

#include "../format-document.h"
#include "../parser/comment-helpers.h"
#include "../parser/condition-context.h"
#include "../parser/layout-helpers.h"
#include "../format-file-config.h"

#include "config-numbers.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QVector>

/*!
    Tells whether the unwrapped paragraph with @a columns columns may leave
    its multiline inline code spans as inline code (see FormatFileConfig
    `[Comments] unwrapCode`).
*/
static bool allowsUnwrapCode(
        const FormatDocument *document,
        int offset,
        const FormatFileConfig &config,
        qreal columns)
{
    if (config.unwrapCodeCondition.isEmpty()) {
        return config.unwrapCode;
    }
    const FormatOffsetContext context(
        document,
        offset,
        -1,
        columns
    );
    const QVariant resolved = FormatFileConfig::resolve(
        QString(QLL("comments.unwrapCode")),
        config.unwrapCodeCondition,
        &context
    );
    return resolved.isValid() ? resolved.toBool() : config.unwrapCode;
}

/*!
    Tells whether the @a count lines from @a first cross a line break while
    inside a single-backtick inline code span.
*/
static bool hasMultilineInlineCode(
        const QList<FormatCommentLine > &lines,
        int first,
        int count)
{
    bool inCode = false;
    for (int k = 0; k < count; ++k) {
        inCode ^= (lines.at(first + k).text.count('`') % 2) == 1;
        if (inCode && k + 1 < count) {
            return true;
        }
    }
    return false;
}

static QByteArray linePrefixAt(
        const FormatDocument *document,
        int offset)
{
    const int lineStart = document->lineStart(document->lineOf(offset));
    return document->text().mid(lineStart, offset - lineStart);
}

static void appendPart(
        QString &target,
        const QString &part)
{
    const bool hyphenated = target.size() >= 2
        && target.endsWith(QLatin1Char('-'))
        && target.at(target.size() - 2).isLetter()
        && ! part.isEmpty()
        && part.at(0).isLetter();
    if ( ! target.isEmpty() && ! hyphenated) {
        target += QLatin1Char(' ');
    }
    target += part;
}

/*!
    Wraps @p prose at @p column, appending lines to @p out with @p prosePrefix
    first and @p nextPrefix after, then clears @p prose.
*/
static void flushWrappedProse(
        QVector<QByteArray > *out,
        QByteArray *prosePrefix,
        QString *prose,
        const QByteArray &nextPrefix,
        int nextWidth,
        int column,
        const FormatFileConfig &fileConfig)
{
    if (prose->isEmpty()) {
        return;
    }
    const int firstWidth = QString::fromUtf8(*prosePrefix).size();
    const QStringList wrapped = FormatCommentWidthRule::wrap(
        *prose,
        firstWidth,
        nextWidth,
        column,
        fileConfig
    );
    for (int i = 0; i < wrapped.size(); ++i) {
        *out << (i == 0 ? *prosePrefix : nextPrefix) + wrapped.at(i).toUtf8();
    }
    prose->clear();
}

/*!
    Appends @p text to @p prose, remembering @p prefix for the first line of
    the paragraph when @p prose was empty.
*/
static void addWrappedProse(
        QByteArray *prosePrefix,
        QString *prose,
        const QByteArray &prefix,
        const QByteArray &text)
{
    if (text.isEmpty()) {
        return;
    }
    if (prose->isEmpty()) {
        *prosePrefix = prefix;
    }
    appendPart(*prose, QString::fromUtf8(text));
}

/*!
    Builds the replacement for the @a count lines from @a first with every
    multiline inline code span fenced by triple backticks, keeping the
    original code lines; prose around the fences is wrapped at @a column.
*/
static QByteArray fencedInlineCode(
        const FormatDocument *document,
        const QList<FormatCommentLine > &lines,
        int first,
        int count,
        const QByteArray &nextPrefix,
        int column,
        const FormatFileConfig &fileConfig,
        const QByteArray &newline)
{
    QVector<QByteArray > out;
    QByteArray prosePrefix;
    QString prose;
    const int nextWidth = QString::fromUtf8(nextPrefix).size();
    bool inCode = false;
    for (int k = 0; k < count; ++k) {
        const FormatCommentLine &entry = lines.at(first + k);
        const QByteArray prefix = linePrefixAt(document, entry.offset);
        const QByteArray text = entry.text;
        const int tick = text.indexOf('`');
        if ( ! inCode) {
            if (tick < 0 || (text.count('`') % 2) == 0) {
                addWrappedProse(&prosePrefix, &prose, prefix, text);
                continue;
            }
            flushWrappedProse(
                &out,
                &prosePrefix,
                &prose,
                nextPrefix,
                nextWidth,
                column,
                fileConfig
            );
            addWrappedProse(
                &prosePrefix,
                &prose,
                prefix,
                text.left(tick).trimmed()
            );
            flushWrappedProse(
                &out,
                &prosePrefix,
                &prose,
                nextPrefix,
                nextWidth,
                column,
                fileConfig
            );
            out << prefix + "```";
            const QByteArray content = text.mid(tick + 1);
            if ( ! content.isEmpty()) {
                out << prefix + content;
            }
            inCode = true;
        } else {
            if (tick < 0) {
                out << prefix + text;
                continue;
            }
            const QByteArray content = text.left(tick);
            if ( ! content.isEmpty()) {
                out << prefix + content;
            }
            out << prefix + "```";
            addWrappedProse(
                &prosePrefix,
                &prose,
                prefix,
                text.mid(tick + 1).trimmed()
            );
            inCode = false;
        }
    }
    flushWrappedProse(
        &out,
        &prosePrefix,
        &prose,
        nextPrefix,
        nextWidth,
        column,
        fileConfig
    );
    QByteArray result;
    if ( ! out.isEmpty()) {
        const QByteArray firstPrefix = linePrefixAt(
            document,
            lines.at(first).offset
        );
        result = out.first().mid(firstPrefix.size());
        for (int i = 1; i < out.size(); ++i) {
            result += newline + out.at(i);
        }
    }
    return result;
}

/*!
    Builds the comment settings at @a offset in @a document.
*/
static FormatFileConfig commentSettingsAt(
        const FormatDocument *document,
        int offset)
{
    FormatFileConfig config = document->configAt(offset);
    const QVariant begin = settingValueAt(
        document,
        offset,
        QString(QLL("comments.wrapBegin")),
        QVariant()
    );
    // Override default wrap columns when the comment block
    // configures wrapBegin.
    if (begin.isValid()) {
        config.commentWrapBegin.clear();
        const QList<qint64 > columns = Config::Numbers::parse(begin.toString());
        // Convert each parsed column offset to a bounded comment count.
        const int columnsCount = columns.size();
        for (int i = 0; i < columnsCount; ++i) {
            config.commentWrapBegin << FormatFileConfig::countOf(columns.at(i));
        }
    }
    config.commentWrapMax = FormatFileConfig::countOf(
        settingValueAt(
            document,
            offset,
            QString(QLL("comments.wrapMax")),
            config.commentWrapMax
        )
    );
    config.wrapExtendsForKeywords = FormatFileConfig::countOf(
        settingValueAt(
            document,
            offset,
            QString(QLL("comments.wrapExtendsForKeywords")),
            config.wrapExtendsForKeywords
        )
    );
    config.wrapEmptyLimit = FormatFileConfig::countOf(
        settingValueAt(
            document,
            offset,
            QString(QLL("comments.wrapEmptyLimit")),
            config.wrapEmptyLimit
        )
    );
    const QString comma = settingValueAt(
        document,
        offset,
        QString(QLL("comments.wrapComma")),
        QString(config.wrapComma == FormatFileConfig::WrapCommaHard
            ? QLL("hard") : QLL("soft"))
    ).toString();
    config.wrapComma = comma == QLL("hard") ? FormatFileConfig::WrapCommaHard
                                            : FormatFileConfig::WrapCommaSoft;
    const QString dot = settingValueAt(
        document,
        offset,
        QString(QLL("comments.wrapDot")),
        QString(config.wrapDot == FormatFileConfig::WrapDotAlways
            ? QLL("always")
            : config.wrapDot == FormatFileConfig::WrapDotKeep
                ? QLL("keep-as-is")
                : config.wrapDot == FormatFileConfig::WrapDotSoft
                    ? QLL("soft") : QLL("hard"))
    ).toString();
    config.wrapDot = FormatFileConfig::wrapDotOf(dot);
    const QString target = settingValueAt(
        document,
        offset,
        QString(QLL("comments.target")),
        QString(config.commentTarget == FormatFileConfig::CommentTargetAny
            ? QLL("any")
            : config.commentTarget == FormatFileConfig::CommentTargetNone
                ? QLL("none") : QLL("long"))
    ).toString();
    config.commentTarget = target == QLL("any")
        ? FormatFileConfig::CommentTargetAny : target == QLL("none")
            ? FormatFileConfig::CommentTargetNone
            : FormatFileConfig::CommentTargetLong;
    return config;
}

/*!
    Matches the marker that opens a list item of a comment (`*`, `-`, or a
    number with a period), with the spaces after it.
*/
Q_GLOBAL_STATIC_WITH_ARGS(
    QRegularExpression,
    itemPattern,
    (QString(QLL("^(?:[*-]|\\d+\\.)\\s+")))
)

/*!
    Matches a separator line of a comment: a rule of dashes, equal signs,
    stars, or the like, with no word in it.
*/
Q_GLOBAL_STATIC_WITH_ARGS(
    QRegularExpression,
    separatorPattern,
    (QString(QLL("^[-=*_~#/+]+$")))
)

/*!
    Tells whether the comment line @a text ends a paragraph and is never
    wrapped into one: a blank line, a command line (`\class`, `@file`), or
    a separator line (a rule of dashes).
*/
static bool isParagraphBreak(const QByteArray & text)
{
    return text.isEmpty()
        || text.startsWith('\\')
        || text.startsWith('@')
        || separatorPattern()->match(QString::fromUtf8(text)).hasMatch();
}

/*!
    @class FormatCommentWidthRule
    @internal

    Wraps each paragraph of a comment that has a line past the column limit
    (`[Comments] wrapMax`, 80 by default), from its first line on.
    Each line breaks at the space nearest the wrap column (`[Comments] wrapBegin`,
    75 by default) that follows a `,`, `;`, `)` or `.`, or comes before a `(`,
    since a line reads best when it ends there. Such a space counts only
    within 25 columns before the wrap column and not past the limit
    (with `[Comments] wrapComma = soft`, the default, within `[Comments] wrapEmptyLimit`
    columns for a `,` after a word, which a sentence holds many of;
    a `),` counts as the `)`).

    Without such a space, a word that points to what follows (see pointsAhead(),
    such as `the` or `where`) ends the line, when it ends within `wrapEmptyLimit`
    columns before the wrap column; else the last plain space up to the
    wrap column breaks the line, or, when a word reaches past it, the
    first one within the limit. No break falls inside a backtick code span,
    a word too long for any line gets a line of its own, and a last line of
    17 characters or fewer takes words from the line before it. No break
    parts a command that takes one word, such as `@a` or `@ref`, from its
    word, and a line opened by a command whose arguments run to the end of
    the line, such as `@fn <declaration>` or `@class <name>`, is neither
    wrapped nor reported (see isDocLineCommand()).

    A code keyword (see isCodeWord()) that the break would push to the
    next line, while the break leaves at least `[Comments] wrapEmptyLimit`
    columns free before the wrap column (8 by default),
    stays on the line instead: the line may then pass the limit by up to
    `[Comments] wrapExtendsForKeywords` columns (20 by default), and fits()
    counts it as fitting.

    `wrapBegin` may list several columns (`75 | 51`): when the last line of
    one run fills less than half of its width, the next column runs, and the
    first run whose last line fills at least half wins (else the one whose
    last line fills the most).

    With `[Comments] target = any` (or `--any-comment`), a paragraph also
    wraps again when one of its lines ends `wrapEmptyLimit` columns or more
    short of the wrap column while the first word of the next line would
    still fit on it (a code keyword within the extension), since such a break
    wastes the room. The default, `target = long`, leaves such a paragraph
    as it is; hence a diff touches only the comments that are too long.

    A paragraph is a run of the comment's lines with one prefix (the code and
    markers before the text), up to a blank line, a fenced block, a command
    line (`\class`, `@file`), a separator line (a rule of dashes), or a list
    item, whose own lines go on under its text; a line that ends with a
    hyphen after a letter joins the next one without a space. A comment at
    the end of a line of code is not wrapped, and a line that no break brings
    within the limit is reported.

    ```cpp
    // Before: // Overlong line passing column 80.
    // After:
    // Line wrapped cleanly before column
    // 75 or 80.
    ```
*/

/*!
    Finds the first space of @a text after @a from that is outside backtick
    code and parts no command from its word (see endsWithDocWordCommand()),
    or the end of @a text.
*/
static int nextSpace(
        const QString & text,
        int from)
{
    bool inCode = false;
    // Track inline backtick pairing from the beginning of text through from.
    const int textCount = text.size();
    for (int i = 0; i <= from && i < textCount; ++i) {
        // Flip the inline-code flag whenever an unescaped backtick is crossed.
        if (text.at(i) == QLatin1Char('`')) {
            inCode = ! inCode;
        }
    }
    // Scan forward for the first unquoted space that can
    // serve as a break point.
    for (int i = from + 1; i < textCount; ++i) {
        // Toggle backtick state on code quotes, else check for
        // a breakable space.
        if (text.at(i) == QLatin1Char('`')) {
            inCode = ! inCode;
        } else if (text.at(i) == QLatin1Char(' ')
            && ! inCode
            && ! endsWithDocWordCommand(text.left(i))
            && ! continuesDocWordCommand(
                text.left(i),
                text.mid(i + 1)
            )
        ) {
            // Stops at the first plain space outside inline code or commands.
            return i;
        }
    }
    return text.size();
}

/*!
    Builds the lines of @a text wrapped at @a column, the first line after a
    prefix of @a firstWidth columns and every other line after one of
    @a nextWidth columns, within the limits of @a fileConfig (see
    FormatCommentWidthRule).
*/
QStringList FormatCommentWidthRule::wrap(
        const QString & text,
        int firstWidth,
        int nextWidth,
        int column,
        const FormatFileConfig & fileConfig)
{
    const int limit = fileConfig.commentWrapMax;
    QStringList lines;
    QString rest = text;
    int width = firstWidth;
    // Keep splitting wrapped lines while the remaining text exceeds
    // the column target.
    while (width + rest.size() > column) {
        // Finds each space a line may break at, outside of backtick code.
        int punctuation = -1;
        int pointing = -1;
        int plainBefore = -1;
        int plainAfter = -1;
        int wordStart = 0;
        bool inCode = false;
        // Evaluate candidate space positions within the remaining line text.
        const int restCount = rest.size();
        for (int i = 0; i < restCount; ++i) {
            const QChar c = rest.at(i);
            // Toggle code-span tracking when crossing a backtick delimiter.
            if (c == QLatin1Char('`')) {
                inCode = ! inCode;
                continue;
            }
            // Skip non-spaces, inline code spans, leading index
            // 0, and doc-tag args.
            if (c != QLatin1Char(' ')
                || inCode
                || i == 0
                || endsWithDocWordCommand(rest.left(i))
                || continuesDocWordCommand(
                    rest.left(i),
                    rest.mid(i + 1)
                )
            ) {
                continue;
            }
            const int end = width + i;
            // Stop scanning once candidate breaks move past the
            // hard column limit.
            if (end > limit) {
                break;
            }
            const QChar before = rest.at(i - 1);
            const bool afterPunctuation = before == QLatin1Char(',')
                || before == QLatin1Char(';')
                || before == QLatin1Char(')')
                || before == QLatin1Char('.');
            const bool beforeParenthesis = i + 1 < rest.size()
                && rest.at(i + 1) == QLatin1Char('(');
            const bool wordComma = before == QLatin1Char(',')
                && (i < 2
                    || rest.at(i - 2) != QLatin1Char(')')
                )
                && fileConfig.wrapComma == FormatFileConfig::WrapCommaSoft;
            // A `.` reaches here only when a space follows it, hence it
            // ends a sentence, also after a `)` that closes code or a `"`
            // that ends a quoted word. A dot of a name such as
            // `section.key`, or of code such as `"text".equals(...)`,
            // carries no space after it, and a run of dots such as `...`
            // ends no sentence.
            const bool sentenceDot = fileConfig.wrapDot
                    != FormatFileConfig::WrapDotKeep
                && before == QLatin1Char('.')
                && (i < 2
                    || rest.at(i - 2) != QLatin1Char('.')
                );
            // `soft` treats a sentence's `.` like a word's `,`, `hard` like
            // the other punctuation, and `always` ends the line after it.
            int window = 25;
            if (wordComma
                || (sentenceDot
                    && fileConfig.wrapDot == FormatFileConfig::WrapDotSoft
                )
            ) {
                window = fileConfig.wrapEmptyLimit;
            } else if (sentenceDot
                && fileConfig.wrapDot == FormatFileConfig::WrapDotAlways
            ) {
                window = column;
            }
            // Record the punctuation break closest to column inside
            // the preferred window.
            if ((afterPunctuation
                    || beforeParenthesis
                )
                && end >= column - window
                && (punctuation < 0
                    || qAbs(end - column)
                        < qAbs(width + punctuation - column)
                )
            ) {
                punctuation = i;
            }
            // Prefer the last space at or before column, else save
            // the first overrun.
            if (end <= column) {
                plainBefore = i;
            } else if (plainAfter < 0) {
                // Save the first overrun break inside the limit as fallback.
                plainAfter = i;
            }
            // Remember a forward-pointing word break near the right margin.
            if (end <= column
                && end >= column - fileConfig.wrapEmptyLimit
                && pointsAhead(rest.mid(wordStart, i - wordStart))
            ) {
                pointing = i;
            }
            wordStart = i + 1;
        }
        int at = punctuation >= 0 ? punctuation : pointing >= 0
            ? pointing : plainBefore >= 0
                ? plainBefore : plainAfter;
        // `wrapDot = always` keeps the break after a sentence's `.` even
        // when the prefix before it is short.
        const bool atSentenceDot = fileConfig.wrapDot
                == FormatFileConfig::WrapDotAlways
            && at > 0
            && at < rest.size()
            && rest.at(at - 1) == QLatin1Char('.')
            && (at < 2
                || rest.at(at - 2) != QLatin1Char('.')
            );

        // Gives a word too long for any line (such as a long code keyword)
        // a line of its own.
        if (at < 0) {
            at = nextSpace(rest, 0);
        }

        // Keeps a code keyword that the break would push to the next line,
        // when the break leaves enough room unused.
        const int after = nextSpace(rest, at);
        // Extend past `at` to keep trailing code identifiers
        // together when room allows.
        if (column - (width + at) >= fileConfig.wrapEmptyLimit
            && width + after > column
            && width + after <= limit + fileConfig.wrapExtendsForKeywords
            && isCodeWord(rest.mid(at + 1, after - at - 1))
        ) {
            at = after;
        }

        // Keeps a line of 17 characters or fewer from standing alone, when
        // the next word fits on it.
        if (at < rest.size() && at <= 17 && ! atSentenceDot) {
            const int next = nextSpace(rest, at);
            const QString word = rest.mid(at + 1, next - at - 1);
            const int room = limit + (isCodeWord(word)
                ? fileConfig.wrapExtendsForKeywords : 0);
            // Advance the break past the short prefix when the next word
            // stays inside room.
            if (width + next <= room) {
                at = next;
            }
        }

        // Keeps the rest on this line, up to the limit, rather than leave a
        // last line of 17 characters or fewer.
        if (at < rest.size()
            && rest.size() - at - 1 <= 17
            && width + rest.size() <= limit
        ) {
            break;
        }
        // Finish when the chosen break reaches or passes the end of the text.
        if (at >= rest.size()) {
            break;
        }
        lines << rest.left(at);
        rest = rest.mid(at + 1);
        width = nextWidth;
    }
    lines << rest;

    // Moves words down from the line before a last line of 17 characters
    // or fewer, while that line keeps more than 17 and the last one fits.
    while (lines.size() > 1 && lines.last().size() <= 17) {
        const QString & before = lines.at(lines.size() - 2);
        int space = -1;
        bool inCode = false;
        // Find the last breakable space on the penultimate line
        // outside backticks.
        const int beforeCount = before.size();
        for (int i = 0; i < beforeCount; ++i) {
            // Track backtick pairs, else update the last valid split point.
            if (before.at(i) == QLatin1Char('`')) {
                inCode = ! inCode;
            } else if (before.at(i) == QLatin1Char(' ')
                && ! inCode
                && ! endsWithDocWordCommand(before.left(i))
                && ! continuesDocWordCommand(
                    before.left(i),
                    before.mid(i + 1)
                )
            ) {
                // Record the rightmost space outside backtick code spans.
                space = i;
            }
        }
        const QString moved = before.mid(space + 1)
            + QLatin1Char(' ')
            + lines.last();
        // Abort rebalancing if moving a word leaves a stub above
        // or overflows limit.
        if (space <= 17 || nextWidth + moved.size() > limit) {
            break;
        }
        lines[lines.size() - 2] = before.left(space);
        lines.last() = moved;
    }
    return lines;
}

/*!
    Tells whether @a line, a whole line of the document, fits the limits of
    @a fileConfig: within `wrapMax` columns, or, when it ends on a code keyword
    (see isCodeWord()), within `wrapMax` and `wrapExtendsForKeywords` columns.
*/
bool FormatCommentWidthRule::fits(
        const QString & line,
        const FormatFileConfig & fileConfig)
{
    // Accept any line whose length stays within the base maximum column width.
    if (line.size() <= fileConfig.commentWrapMax) {
        return true;
    }
    // Reject lines exceeding even the extended tolerance for trailing keywords.
    if (line.size() > fileConfig.commentWrapMax
            + fileConfig.wrapExtendsForKeywords
    ) {
        return false;
    }
    const QString trimmed = line.trimmed();
    return isCodeWord(
        trimmed.mid(trimmed.lastIndexOf(QLatin1Char(' ')) + 1)
    );
}

/*!
    Wraps the paragraphs of @a group that have a line past the column limit,
    and reports each such line that no wrap fixes.
*/
void FormatCommentWidthRule::runGroup(
        FormatDocument *document,
        const QList<int > & group
    ) const
{
    bool trailing = false;
    // Detect whether any comment in the group trails code on the same line.
    const int groupCount = group.size();
    for (int g = 0; g < groupCount; ++g) {
        trailing = trailing || document->comments().at(group.at(g)).trailing;
    }
    const QList<FormatCommentLine > lines = groupLines(document, group);
    const QVector<bool > fenced = fencedLines(lines);

    // Splits the lines into paragraphs, and wraps each one that runs long.
    bool wrapped = false;
    int i = trailing ? lines.size() : 0;
    // Walk consecutive non-fenced paragraphs and rewrap oversized ones.
    const int linesTotal = lines.size();
    while (i < linesTotal) {
        const QByteArray & text = lines.at(i).text;
        const int start = document->lineStart(
            document->lineOf(lines.at(i).offset)
        );
        const QByteArray prefix = document->text().mid(
            start,
            lines.at(i).offset - start
        );
        // Skip fenced example blocks and explicit paragraph break lines.
        if (fenced.at(i) || isParagraphBreak(text)) {
            ++i;
            continue;
        }
        const QRegularExpressionMatch item = itemPattern()
            ->match(QString::fromUtf8(text));
        const QByteArray nextPrefix = item.hasMatch()
            ? prefix + QByteArray(item.capturedLength(), ' ') : prefix;
        int count = 1;
        // Group consecutive continuation lines sharing the
        // paragraph's indent prefix.
        const int linesSize = lines.size();
        while (i + count < linesSize) {
            const FormatCommentLine & next = lines.at(i + count);
            const int nextStart = document->lineStart(
                document->lineOf(next.offset)
            );
            // End the paragraph at fences, blank lines, nested list items,
            // or prefix changes.
            if (fenced.at(i + count)
                || isParagraphBreak(next.text)
                || itemPattern()->match(QString::fromUtf8(next.text)).hasMatch()
                || document->text().mid(nextStart, next.offset - nextStart)
                    != nextPrefix
            ) {
                break;
            }
            ++count;
        }
        wrapped = this->rewrap(document, lines, i, count, nextPrefix)
            || wrapped;
        i += count;
    }
    // Defer remaining line-length diagnostics until a subsequent
    // pass if text changed.
    if (wrapped) {
        return;
    }

    // Reports each line that stays past the column limit, but for one whose
    // command takes the rest of the line, which no break may cut.
    QSet<int > commandLines;
    // Index line numbers holding unbreakable doc-line commands.
    const int linesCount = lines.size();
    for (int k = 0; k < linesCount; ++k) {
        // Record lines starting with single-line commands like
        // `@fn` or `@brief`.
        if (isDocLineCommand(QString::fromUtf8(lines.at(k).text))) {
            commandLines << document->lineOf(lines.at(k).offset);
        }
    }
    // Report every remaining over-long physical line across
    // each comment in group.
    for (int g = 0; g < groupCount; ++g) {
        const int first = document->commentLine(group.at(g));
        const int last = document->commentEndLine(group.at(g));
        // Validate every physical line inside the current comment token.
        for (int line = first; line <= last; ++line) {
            // Exempt unbreakable doc-line command lines from width errors.
            if (commandLines.contains(line)) {
                continue;
            }
            const QString text = QString::fromUtf8(document->lineText(line));
            const FormatFileConfig fileConfig = commentSettingsAt(
                document,
                document->lineStart(line)
            );
            // Report the line when it exceeds the allowed wrap column bounds.
            if ( ! FormatCommentWidthRule::fits(text, fileConfig)) {
                document->report(
                    document->lineStart(line),
                    "comment-width",
                    QString(QLL("wrap the comment at %1 columns (it has %2)"))
                        .arg(fileConfig.commentWrapMax)
                        .arg(text.size())
                );
            }
        }
    }
}

/*!
    Wraps the @a count lines of @a lines from @a first on, a paragraph whose
    lines after the first start with @a nextPrefix, when one of them runs
    past the column limit, or, with `[Comments] target = any`, when one ends
    `wrapEmptyLimit` columns or more short of the wrap column while the first
    word of the next line would fit on it. Returns true when it queued a
    change to the lines.
*/
bool FormatCommentWidthRule::rewrap(
        FormatDocument *document,
        const QList<FormatCommentLine > & lines,
        int first,
        int count,
        const QByteArray & nextPrefix
    ) const
{
    // Checks for a line past the column limit.
    const FormatFileConfig fileConfig = commentSettingsAt(
        document,
        lines.at(first).offset
    );
    const int firstLine = document->lineOf(lines.at(first).offset);
    bool tooLong = false;
    // Detect whether any line in the paragraph overflows the column limit.
    for (int k = 0; k < count && ! tooLong; ++k) {
        const int line = document->lineOf(lines.at(first + k).offset);
        tooLong = ! FormatCommentWidthRule::fits(
            QString::fromUtf8(document->lineText(line)),
            fileConfig
        );
    }

    // Checks, for `[Comments] target = any`, for a line that ends well short
    // of the wrap column while the first word of the next line would still
    // fit on it, where the wrap would place it: up to the wrap column, or
    // past the limit as far as a code keyword may go.
    const int column = qMin(
        fileConfig.commentWrapBegin.first(),
        fileConfig.commentWrapMax
    );
    const int lineStart = document->lineStart(firstLine);
    const int firstPrefix = QString::fromUtf8(
        document->text().mid(lineStart, lines.at(first).offset - lineStart)
    ).size();
    const bool anyTarget = fileConfig.commentTarget
            == FormatFileConfig::CommentTargetAny;
    bool underfilled = false;
    // Check underfilled lines when greedy filling across
    // adjacent lines is enabled.
    for (int k = 0; anyTarget && k + 1 < count && ! tooLong && ! underfilled; ++k) {
        const QString text = QString::fromUtf8(lines.at(first + k).text);
        const QString next = QString::fromUtf8(
            lines.at(first + k + 1).text
        );
        const int width = (k == 0 ? firstPrefix
                                  : QString::fromUtf8(nextPrefix).size())
            + text.size();
        const QString word = next.left(nextSpace(next, -1));
        const int room = isCodeWord(word)
            ? fileConfig.commentWrapMax + fileConfig.wrapExtendsForKeywords
            : column;
        underfilled = column - width >= fileConfig.wrapEmptyLimit
            && width + 1 + word.size() <= room;
    }
    // Skip rewrapping when every line in the paragraph is already
    // well-proportioned.
    if ( ! tooLong && ! underfilled) {
        return false;
    }

    const int start = document->lineStart(firstLine);
    const QByteArray firstPrefixBytes = document->text().mid(
        start,
        lines.at(first).offset - start
    );
    const int firstWidth = QString::fromUtf8(firstPrefixBytes).size();
    const int nextWidth = QString::fromUtf8(nextPrefix).size();
    const QByteArray newline =
        document->text().mid(document->lineEnd(firstLine) - 1, 2).startsWith('\r')
        ? QByteArray("\r\n") : QByteArray("\n");
    const int from = lines.at(first).offset;
    const int to = lines.at(first + count - 1).offset
        + lines.at(first + count - 1).text.size();

    // Joins the paragraph's text into one line; a word that a hyphen split
    // over two lines joins whole.
    QString text;
    for (int k = 0; k < count; ++k) {
        appendPart(text, QString::fromUtf8(lines.at(first + k).text));
    }

    // Keeps multiline inline code as a fenced block when unwrapping it would
    // pass the `[Comments] unwrapCode` condition.
    if (hasMultilineInlineCode(lines, first, count)
        && ! allowsUnwrapCode(
            document,
            from,
            fileConfig,
            qreal(firstWidth + text.size())
        )
    ) {
        const int fenceColumn = qMin(
            fileConfig.commentWrapBegin.first(),
            fileConfig.commentWrapMax
        );
        const QByteArray replacement = fencedInlineCode(
            document,
            lines,
            first,
            count,
            nextPrefix,
            fenceColumn,
            fileConfig,
            newline
        );
        if (document->text().mid(from, to - from) == replacement) {
            return false;
        }
        return document->rewriteCommentSpan(from, to - from, replacement);
    }

    // With `wrapDot = keep-as-is`, only existing sentence-dot line breaks
    // separate the paragraph into independently wrapped segments.
    QVector<QString > segments;
    if (fileConfig.wrapDot == FormatFileConfig::WrapDotKeep) {
        QString current;
        for (int k = 0; k < count; ++k) {
            const QByteArray &raw = lines.at(first + k).text;
            appendPart(current, QString::fromUtf8(raw));
            if (raw.endsWith('.')
                && ! raw.endsWith("..")
                && k + 1 < count
            ) {
                segments << current;
                current.clear();
            }
        }
        segments << current;
    } else {
        segments << text;
    }

    // Wraps it at each column in turn, until the last line of a run fills
    // half of its width.
    const QList<int > & columns = fileConfig.commentWrapBegin;
    QStringList best;
    double bestFill = -1;
    // Try candidate wrap columns in preference order until fill ratio hits 50%.
    const int columnsCount = columns.size();
    for (int c = 0; c < columnsCount; ++c) {
        const int column = qMin(columns.at(c), fileConfig.commentWrapMax);
        QStringList wrapped;
        for (int s = 0; s < segments.size(); ++s) {
            wrapped += FormatCommentWidthRule::wrap(
                segments.at(s),
                s == 0 ? firstWidth : nextWidth,
                nextWidth,
                column,
                fileConfig
            );
        }
        const int room = column - (wrapped.size() == 1 ? firstWidth
                                                       : nextWidth);
        const double fill = room > 0 ? double(wrapped.last().size()) / room : 1;
        // Keep the candidate layout with the fullest final line seen so far.
        if (fill > bestFill) {
            best = wrapped;
            bestFill = fill;
        }
        // Stop probing narrower columns once the tail line is
        // at least half full.
        if (fill >= 0.5) {
            break;
        }
    }

    // Writes the lines, unless they are the ones there already.
    QByteArray replacement;
    // Rebuild the wrapped paragraph using the original prefix and line ending.
    const int bestCount = best.size();
    for (int k = 0; k < bestCount; ++k) {
        // Prepend the continuation comment prefix before every wrapped
        // line after the first.
        if (k > 0) {
            replacement += newline + nextPrefix;
        }
        replacement += best.at(k).toUtf8();
    }
    // Skip scheduling an edit when rewrapping reproduced the
    // exact source bytes.
    if (document->text().mid(from, to - from) == replacement) {
        return false;
    }
    return document->rewriteCommentSpan(from, to - from, replacement);
}
