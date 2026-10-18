// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./comment-helpers.h"

#include "../lang/comment-line.h"

#include <QtCore/QByteArray>
#include <QtCore/QList>
#include <QtCore/QRegularExpression>
#include <QtCore/QPair>
#include <QtCore/QString>
#include <QtCore/QVector>

/*!
    Builds the content lines of the comment at @a index of @a document, at
    least one (an empty one for an empty comment).
*/
QList<FormatCommentLine > commentLines(
        const FormatDocument *document,
        int index)
{
    QList<FormatCommentLine > lines;
    const FormatComment & comment = document->comments().at(index);
    const QByteArray text = document->commentText(index);
    // Strips `//` or `#` prefix and outer spaces from single-line comments.
    if (comment.isLine()) {
        int start = 0;
        // Advances past `#` or `//` (`///`, `//!`, `//!<`) comment openers.
        if (text.startsWith('#')) {
            start = 1;
        } else {
            // Skips `//` and up to two trailing Doxygen marker characters.
            start = 2;
            // Consumes optional `/`, `!`, or `<` marker bytes after `//`.
            const int textCount = text.size();
            while (start < textCount
                && (text.at(start) == '/'
                    || text.at(start) == '!'
                    || text.at(start) == '<'
                )
                && start < 4
            ) {
                ++start;
            }
        }
        // Skips horizontal spaces or tabs immediately following the opener.
        const int textTotal = text.size();
        while (start < textTotal
            && (text.at(start) == ' '
                || text.at(start) == '\t'
            )
        ) {
            ++start;
        }
        QByteArray body = text.mid(start);
        // Trims trailing spaces, tabs, and `\r` bytes from the comment text.
        while (body.endsWith(' ')
            || body.endsWith('\t')
            || body.endsWith('\r')
        ) {
            body.chop(1);
        }
        lines << FormatCommentLine(comment.offset + start, body);
        return lines;
    }

    // Splits a block comment or triple-quoted docstring into its lines.
    int open = 2;
    int close = text.size();
    // Locates opening and closing bounds for triple quotes or `/* ... */`.
    if ((text.startsWith("\"\"\"")
            || text.startsWith("'''")
        )
        && text.size() >= 3
    ) {
        open = 3;
        const QByteArray quote = text.left(3);
        close = (text.size() >= 6 && text.endsWith(quote)) ? text.size() - 3
                                                           : text.size();
    } else {
        // Consumes optional `*` or `!` doc marker after `/*`.
        const int textSize = text.size();
        while (open < textSize
            && (text.at(open) == '*'
                || text.at(open) == '!'
            )
            && open < 3
        ) {
            ++open;
        }
        close = text.endsWith("*/") ? text.size() - 2 : text.size();
    }
    int from = open;
    // Extracts each line between `open` and `close`, stripping `*` gutters.
    while (from <= close) {
        int end = text.indexOf('\n', from);
        // Clamps the last line end to `close` when no newline remains.
        if (end < 0 || end > close) {
            end = close;
        }
        int start = from;
        // Skips leading spaces and tabs at the start of the line.
        while (start < end
            && (text.at(start) == ' '
                || text.at(start) == '\t'
            )
        ) {
            ++start;
        }
        // Strips a continuation `* ` margin prefix on subsequent block lines.
        if (from != open
            && start < end
            && text.at(start) == '*'
            && (start + 1 >= end
                || text.at(start + 1) == ' '
            )
        ) {
            ++start;
            // Skips horizontal spaces right after the continuation `*`.
            while (start < end && text.at(start) == ' ') {
                ++start;
            }
        }
        QByteArray body = text.mid(start, end - start);
        // Trims trailing spaces, tabs, and `\r` from the extracted line body.
        while (body.endsWith(' ')
            || body.endsWith('\t')
            || body.endsWith('\r')
        ) {
            body.chop(1);
        }
        lines << FormatCommentLine(comment.offset + start, body);
        from = end + 1;
    }

    // Gives a comment with no content its one empty line.
    if (lines.isEmpty()) {
        lines << FormatCommentLine(comment.offset + open, QByteArray());
    }
    return lines;
}

/*!
    Builds the content lines of the comment group @a group of @a document.
*/
QList<FormatCommentLine > groupLines(
        const FormatDocument *document,
        const QList<int > & group)
{
    QList<FormatCommentLine > lines;
    // Appends extracted lines from every comment member in `group`.
    const int groupCount = group.size();
    for (int i = 0; i < groupCount; ++i) {
        lines << commentLines(document, group.at(i));
    }
    return lines;
}

/*!
    Tells whether the comment group @a lines is one word, with no space in
    it (such as the text of a data row, `// ept-enco`): such a comment
    is a label, not a sentence.
*/
bool isSingleWord(const QList<FormatCommentLine > & lines)
{
    int words = 0;
    // Scans lines checking whether exactly one non-empty spaceless word sits.
    const int linesCount = lines.size();
    for (int i = 0; i < linesCount; ++i) {
        const QByteArray & text = lines.at(i).text;
        // Ignores blank separator lines inside the comment group.
        if (text.isEmpty()) {
            continue;
        }
        // Rejects lines containing internal spaces or tabs as multi-word text.
        if (text.contains(' ') || text.contains('\t')) {
            return false;
        }
        ++words;
    }
    return words == 1;
}

/*!
    Tells whether the comment group @a lines reads as code put out of use
    (a line ends like a statement or a block does). A line that ends with a
    `;` while the next line goes on with its sentence (it starts lower-case
    and does not end like code) is prose; hence where a wrap breaks a
    sentence does not decide it.
*/
bool looksLikeCode(const QList<FormatCommentLine > & lines)
{
    // Checks each line for directive prefixes, braces, or statement `;`.
    const int linesCount = lines.size();
    for (int i = 0; i < linesCount; ++i) {
        const QByteArray & text = lines.at(i).text;
        // Treats `#`, brace endings, and `*/` endings as commented-out code.
        if (text.startsWith('#')
            || text.endsWith('{')
            || text.endsWith('}')
            || text.endsWith("*/")
        ) {
            return true;
        }
        // Ignores lines not ending with a semicolon statement terminator.
        if ( ! text.endsWith(';')) {
            continue;
        }

        // Reads a `;` that the next line's sentence goes on from as prose.
        const QByteArray next = i + 1 < lines.size() ? lines.at(i + 1).text
                                                     : QByteArray();
        const bool goesOn = ! next.isEmpty()
            && next.at(0) >= 'a'
            && next.at(0) <= 'z'
            && ! next.endsWith(';')
            && ! next.endsWith('{')
            && ! next.endsWith('}');
        // Flags trailing `;` as commented code unless prose clearly continues.
        if ( ! goesOn) {
            return true;
        }
    }
    return false;
}

/*!
    Tells, for each of @a lines, whether it sits in a fenced code block (or
    is one of the block's fences).
*/
QVector<bool > fencedLines(const QList<FormatCommentLine > & lines)
{
    QVector<bool > fenced(
        lines.size(),
        false
    );
    bool inFence = false;
    // Toggles fenced code block state across opening and closing ``` lines.
    const int linesCount = lines.size();
    for (int i = 0; i < linesCount; ++i) {
        const bool isFence = lines.at(i).text.startsWith("```");
        fenced[i] = inFence || isFence;
        // Flips `inFence` whenever encountering a triple-backtick delimiter.
        if (isFence) {
            inFence = ! inFence;
        }
    }
    return fenced;
}

/*!
    Builds @a text with @a map applied to each part outside of backticks; the
    parts in backticks (inline code) stay as they are.
*/
QString mapProse(
        const QString & text,
        QString (*map)(const QString &, const void *),
        const void *context)
{
    QString result;
    int from = 0;
    // Alternates between unquoted prose spans and inline `` `...` `` spans.
    const int textCount = text.size();
    while (from <= textCount) {
        int tick = text.indexOf(QLatin1Char('`'), from);
        // Transforms the remaining tail when no opening backtick remains.
        if (tick < 0) {
            result += map(text.mid(from), context);
            break;
        }
        result += map(text.mid(from, tick - from), context);
        const int close = text.indexOf(QLatin1Char('`'), tick + 1);
        // Copies unclosed backtick tail literally without applying `map`.
        if (close < 0) {
            result += text.mid(tick);
            break;
        }
        result += text.mid(tick, close - tick + 1);
        from = close + 1;
    }
    return result;
}

/*!
    Groups the comments of @a document into whole comments: the `//`
    comments on lines of their own that follow each other at one column,
    with the same doc-comment marker, form one group, and every other
    comment forms a group of its own.
*/
QList<QList<int > > commentGroups(
        const FormatDocument *document,
        bool splitProtected)
{
    QList<QList<int > > groups;
    // Coalesces consecutive vertically aligned non-trailing `//` comments.
    const int commentsCount = document->comments().size();
    for (int i = 0; i < commentsCount; ++i) {
        const FormatComment & comment = document->comments().at(i);
        // Considers appending to prior group when current is a standalone `//`.
        if ( ! groups.isEmpty()
            && comment.isLine()
            && ! comment.trailing
        ) {
            const int previous = groups.last().last();
            const FormatComment & before = document->comments().at(previous);
            const int line = document->commentLine(i);
            // Appends when same column, kind, consecutive
            // lines, and split policy.
            if (before.isLine()
                && ! before.trailing
                && before.kind == comment.kind
                && ( ! splitProtected
                    || ( ! document->isInlineConfigComment(i)
                        && ! document->isInlineConfigComment(previous)
                    )
                )
                && document->commentLine(previous) == line - 1
                && comment.offset - document->lineStart(line)
                    == before.offset - document->lineStart(line - 1)
            ) {
                groups.last().append(i);
                continue;
            }
        }
        groups.append(QList<int >() << i);
    }
    return groups;
}

/*!
    ```
    // Parses directives both from fenced blocks and single-line values:
    // Format rule: `structure.compact = always`.
    // @formatter: structure.compact = never
    ```

    Finds configuration directives in the comments of @a document.
*/
QList<FormatConfigDirective > configDirectives(const FormatDocument *document)
{
    QList<FormatConfigDirective > directives;
    const QList<QList<int > > groups = commentGroups(document, false);
    // Scans grouped comments for `Format rule` and `@formatter` directives.
    const int groupsCount = groups.size();
    for (int groupIndex = 0; groupIndex < groupsCount; ++groupIndex) {
        const QList<int > &group = groups.at(groupIndex);
        const QList<FormatCommentLine > lines = groupLines(
            document,
            group
        );
        const bool lineComments = document->comments()
            .at(group.first())
            .isLine();
        // Inspects each line inside `group` for recognized directive heads.
        const int linesCount = lines.size();
        for (int lineIndex = 0; lineIndex < linesCount; ++lineIndex) {
            // Stops inside block comments once header paragraph ends at text.
            if ( ! lineComments
                && lineIndex > 0
                && ! lines.at(lineIndex - 1).text.trimmed().isEmpty()
            ) {
                break;
            }
            const QByteArray text =
                QString::fromUtf8(lines.at(lineIndex).text).trimmed().toUtf8();
            FormatConfigDirective directive;
            directive.offset = lines.at(lineIndex).offset;
            directive.endOffset = directive.offset
                + lines.at(lineIndex).text.size();
            int prefix = 0;
            bool formatterAlias = false;
            // Dispatches native `Format rule` tags or `@formatter` aliases.
            if (text.startsWith("Format rule begin:")) {
                directive.kind = FormatConfigDirective::Begin;
                prefix = sizeof("Format rule begin:") - 1;
            } else if (text.startsWith("Format rule:")) {
                // Parses a single inline `Format rule:` scope addition.
                directive.kind = FormatConfigDirective::Add;
                prefix = sizeof("Format rule:") - 1;
            } else if (text == "Format rule end.") {
                // Emits explicit `Format rule end.` block
                // terminator immediately.
                directive.kind = FormatConfigDirective::End;
                directives.append(directive);
                continue;
            } else if (text.startsWith('@')) {
                // Parses `@formatter` and `@formatter.push/.pop` alias forms.
                const int colon = text.indexOf(':');
                QByteArray name = colon >= 0 ? text.left(colon) : text;
                Config::Lines compactName;
                compactName.appendCompact(name);
                name = compactName.text();
                // Strips optional trailing `.` from normalized directive name.
                if (name.endsWith('.')) {
                    name.chop(1);
                }
                // Accepts common `@formater` typo and
                // normalizes to `@formatter`.
                if (name.startsWith("@formater")) {
                    name.replace(0, sizeof("@formater") - 1, "@formatter");
                }
                // Handles standalone `@formatter.pop` and `.end` terminators.
                if (colon < 0
                    && (name == "@formatter.pop"
                        || name == "@formatter.end"
                    )
                ) {
                    directive.kind = FormatConfigDirective::End;
                    directives.append(directive);
                    continue;
                }
                // Ignores `@...` tags without `:` outside `.pop`/`.end`.
                if (colon < 0) {
                    continue;
                }
                // Maps normalized `@formatter` or `.push`/`.begin` head names.
                if (name == "@formatter") {
                    directive.kind = FormatConfigDirective::Add;
                } else if (name == "@formatter.push"
                    || name == "@formatter.begin"
                ) {
                    // Marks block-scoped `@formatter.push` or `.begin` entries.
                    directive.kind = FormatConfigDirective::Begin;
                } else {
                    // Ignores unrelated `@param`/`@return`
                    // Doxygen tags with `:`.
                    continue;
                }
                prefix = colon + 1;
                formatterAlias = true;
            } else {
                // Skips plain comment lines carrying no config directive head.
                continue;
            }
            QByteArray body = QString::fromUtf8(text.mid(prefix))
                .trimmed()
                .toUtf8();
            // Reads fenced multi-line body or parses single-line inline body.
            if (body.isEmpty()
                && lineIndex + 1 < lines.size()
                && QString::fromUtf8(lines.at(lineIndex + 1).text).trimmed()
                    == QLL("```")
            ) {
                int end = lineIndex + 2;
                // Collects config lines up to closing ``` fence delimiter.
                while (end < linesCount
                    && QString::fromUtf8(lines.at(end).text).trimmed()
                        != QLL("```")
                ) {
                    // Compacts `@formatter` alias lines or preserves raw lines.
                    if (formatterAlias) {
                        directive.lines.appendCompact(lines.at(end).text);
                    } else {
                        // Stores standard `Format rule` config
                        // body line verbatim.
                        directive.lines.append(lines.at(end).text);
                    }
                    ++end;
                }
                // Commits closing fence extent or clears unclosed body.
                if (end < lines.size()) {
                    directive.endOffset = lines.at(end).offset
                        + lines.at(end).text.size();
                    lineIndex = end;
                } else {
                    // Discards incomplete directive lines
                    // without closing fence.
                    directive.lines.clear();
                }
            } else if ( ! body.isEmpty()) {
                // Strips optional surrounding `` `...` `` and trailing period.
                if (body.startsWith('`') && body.endsWith("`.")) {
                    body.chop(2);
                    body.remove(0, 1);
                } else if (body.startsWith('`') && body.endsWith('`')) {
                    // Strips backtick quoting around single inline assignment.
                    body.chop(1);
                    body.remove(0, 1);
                }
                Config::Lines normalized;
                // Compacts inline `@formatter` assignment whitespace.
                if (formatterAlias) {
                    normalized.appendCompact(body);
                }
                const QByteArray command = formatterAlias ? normalized.text()
                                                          : QByteArray();
                // Detects `@formatter: off`/`on` toggles or `=` assignments.
                if (formatterAlias
                    && directive.kind == FormatConfigDirective::Add
                    && (command == "off"
                        || command == "on"
                    )
                ) {
                    directive.kind = command == "off"
                        ? FormatConfigDirective::Off
                        : FormatConfigDirective::On;
                } else if (formatterAlias && ! command.contains('=')) {
                    // Marks malformed `@formatter:` inline directives invalid.
                    directive.kind = FormatConfigDirective::Invalid;
                    directive.lines = normalized;
                } else if (formatterAlias) {
                    // Stores normalized `@formatter:` assignment line.
                    directive.lines = normalized;
                } else {
                    // Stores inline `Format rule:` config line as written.
                    directive.lines.append(body);
                }
            }
            directives.append(directive);
        }
    }
    return directives;
}

/*!
    Tells whether the comment at @a index of @a document labels a closing
    line, which keeps its trailing comment: a line whose code is only braces
    and semicolons, or an `#else` or `#endif` directive.
*/
bool isClosingLabel(
        const FormatDocument *document,
        int index)
{
    const FormatComment & comment = document->comments().at(index);
    // Rejects own-line comments that do not trail code on the same line.
    if ( ! comment.trailing) {
        return false;
    }
    const int line = document->commentLine(index);
    const QByteArray code = document->text()
        .mid(
            document->lineStart(line),
            comment.offset - document->lineStart(line)
        ).trimmed();
    // Recognizes trailing `#else` and `#endif` conditional labels.
    if (code.startsWith('#')) {
        const QByteArray directive = code.mid(1).trimmed();
        return directive.startsWith("endif") || directive.startsWith("else");
    }
    // Ensures trailing code on non-directive lines is solely `}`, `;`, space.
    const int codeCount = code.size();
    for (int i = 0; i < codeCount; ++i) {
        const char c = code.at(i);
        // Rejects lines with real statements ahead of the trailing comment.
        if (c != '}' && c != ';' && c != ' ' && c != '\t') {
            return false;
        }
    }
    return ! code.isEmpty();
}

/*!
    Tells whether the comment at @a index of @a document labels a value
    inside a line of code (such as a block comment that names the parameter
    an argument passes): code stands on both sides of it.
*/
bool isInlineLabel(
        const FormatDocument *document,
        int index)
{
    const FormatComment & comment = document->comments().at(index);
    const int end = comment.offset + comment.length;
    return comment.trailing
        && ! document->isOnlyWhitespace(
            end,
            document->lineEnd(document->commentEndLine(index))
        );
}

/*!
    Builds the offset ranges of the data tables of @a document whose comments
    no rule touches: the braced initializer that follows a comment saying
    `format: table`, up to its closing brace.
*/
QList<QPair<int, int > > tableRanges(const FormatDocument *document)
{
    QList<QPair<int, int > > ranges;
    // Scans comments for `format: table` markers protecting following `{...}`.
    const int commentsCount = document->comments().size();
    for (int i = 0; i < commentsCount; ++i) {
        // Skips regular comments lacking the `format: table` marker phrase.
        if ( ! document->commentText(i).contains("format: table")) {
            continue;
        }
        const FormatComment & comment = document->comments().at(i);
        // Finds the opening `{` of the table initializer ahead of any `;`.
        const int symbolsCount = document->symbols().size();
        for (int k = document->symbolAfter(
                comment.offset + comment.length
            );
            k < symbolsCount;
            ++k
        ) {
            const Token token = document->token(k);
            // Aborts search if a semicolon precedes the table initializer.
            if (token == SEMIC) {
                break;
            }
            // Records `[from, end)` of the matched initializer `{...}` block.
            if (token == LBRACE && document->match(k) > k) {
                ranges << qMakePair(
                    document->symbols().at(k).from,
                    document->symbolEnd(document->match(k))
                );
                break;
            }
        }
    }
    return ranges;
}

/*!
    Builds @a text with each part outside of backticks cleared to spaces,
    so that a check reads only prose, at the same offsets.
*/
QString proseOnly(const QString & text)
{
    QString result = text;
    bool inCode = false;
    // Blanks backtick delimiters and quoted inline code characters to space.
    const int resultCount = result.size();
    for (int i = 0; i < resultCount; ++i) {
        // Toggles inline code state at backticks and blanks code characters.
        if (result.at(i) == QLatin1Char('`')) {
            inCode = ! inCode;
            result[i] = QLatin1Char(' ');
        } else if (inCode) {
            // Masks backtick-quoted character with a space to preserve offsets.
            result[i] = QLatin1Char(' ');
        }
    }
    return result;
}

/*!
    Matches the marks of a code name in a word: `::`, `->`, `()`, an
    underscore, or a lower-case letter followed by an upper-case one.
*/
Q_GLOBAL_STATIC_WITH_ARGS(
    QRegularExpression,
    codeWordPattern,
    (QString(QLL("::|->|\\(\\)|_|[a-z][A-Z]")))
)

/*!
    Tells whether @a word of a comment (with any punctuation around it)
    is a code keyword rather than a plain word: a name in backticks,
    or one that carries the marks of code, such as `readAll()` or
    `QSslConfiguration::setSessionTicketKey`.
*/
bool isCodeWord(const QString & word)
{
    return word.contains(QLatin1Char('`'))
        || codeWordPattern()->match(word).hasMatch();
}

/*!
    Tells whether @a word (in any case) points to what follows it, as an
    article (`a`, `an`, `the`), a conjunction (`and`, `or`, `but`, `nor`),
    or a relative word (`where`, `which`, `that`, `when`, `while`, `whose`,
    `whom`) does; a wrapped line may end on such a word, since the reader
    reads on to the next line for it anyway.
*/
bool pointsAhead(const QString & word)
{
    static const char *const words[] = {
        "a",
        "an",
        "the",
        "and",
        "or",
        "but",
        "nor",
        "where",
        "which",
        "that",
        "when",
        "while",
        "whose",
        "whom"
    };
    const QString lower = word.toLower();
    // Checks lowercased word against the fixed list of forward words.
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); ++i) {
        // Accepts matching forward-pointing articles and conjunctions.
        if (lower == QLatin1String(words[i])) {
            return true;
        }
    }
    return false;
}

/*!
    Matches a Doxygen or QDoc command whose arguments run to the end of its
    line: a `(round)` argument of the Doxygen manual, such as the
    declaration of `@fn`, or the `<word>` and `[optional]` ones of a block
    command, such as `@class <name> [<header-file>]`.
*/
Q_GLOBAL_STATIC_WITH_ARGS(
    QRegularExpression,
    docLineCommandPattern,
    (QString(QLL("^[\\\\@](fn|var|variable|typedef|property|overload|macro|def"
        "|class|struct|union|record|enum|namespace|concept|interface|protocol"
        "|category|package|module|inmodule|file|dir|headerfile|idlexcept"
        "|memberof|relates|related|relatesalso|relatedalso|extends|implements"
        "|page|mainpage|section|subsection|subsubsection|paragraph"
        "|subparagraph|subsubparagraph|name|defgroup|addtogroup|weakgroup"
        "|ingroup|if|ifnot|elseif|cond|addindex|noop|raisewarning|qualifier"
        "|requirement|satisfies|verifies|vhdlflow|showdate|doxyconfig"
        "|example|include|includelineno|includedoc|dontinclude|verbinclude"
        "|htmlinclude|latexinclude|rtfinclude|maninclude|docbookinclude"
        "|xmlinclude|snippet|snippetlineno|snippetdoc|line|skip|skipline|until"
        "|image|dotfile|mscfile|diafile|mermaidfile|plantumlfile"
        "|qmltype|qmlproperty|qmlmethod|qmlsignal)(?![A-Za-z0-9_])")))
)

/*!
    Matches a Doxygen or QDoc command that takes the one word after it, such
    as `@a <word>`, at the end of a text.
*/
Q_GLOBAL_STATIC_WITH_ARGS(
    QRegularExpression,
    docWordCommandPattern,
    (QString(QLL("(?:^|\\s)[\\\\@](a|b|c|e|em|p|anchor|ref|link|l|copydoc|copybrief"
        "|copydetails|emoji|refitem)$")))
)

/*!
    Tells whether the comment text @a text (the text of one comment line,
    without its markers) opens with a command whose arguments run to the end
    of its line, such as `@fn <declaration>`: a break inside them would cut
    the command's argument; hence such a line is never wrapped, and counts
    as fitting at any width.
*/
bool isDocLineCommand(const QString & text)
{
    return docLineCommandPattern()->match(text).hasMatch();
}

/*!
    Tells whether @a text ends with a command that takes the word after it,
    such as `@a` or `@ref`: a line break right after @a text would part the
    command from its word.
*/
bool endsWithDocWordCommand(const QString & text)
{
    return docWordCommandPattern()->match(text).hasMatch();
}

namespace {

bool endsWithDocWordCommandTarget(const QString & text)
{
    const int space = text.lastIndexOf(QLatin1Char(' '));
    if (space <= 0 || space + 1 >= text.size()) {
        return false;
    }
    return endsWithDocWordCommand(text.left(space));
}

} // namespace

/*!
    Tells whether a break between @a text and @a following would part a doc
    command from its target or quoted argument, or fall inside that quoted
    argument.
*/
bool continuesDocWordCommand(
        const QString & text,
        const QString & following)
{
    if (following.startsWith(QLatin1Char('"'))
        && endsWithDocWordCommandTarget(text)
    ) {
        return true;
    }
    int quotes = 0;
    int lastQuote = -1;
    for (int i = 0; i < text.size(); ++i) {
        if (text.at(i) == QLatin1Char('"')
            && (i == 0 || text.at(i - 1) != QLatin1Char('\\'))
        ) {
            ++quotes;
            lastQuote = i;
        }
    }
    return lastQuote > 0
        && quotes % 2 == 1
        && endsWithDocWordCommandTarget(text.left(lastQuote).trimmed());
}

Q_GLOBAL_STATIC_WITH_ARGS(
    QRegularExpression,
    knownLabelPattern,
    (
        QString(QLL("^//\\s*(end\\s+(of\\s+)?)?namespace(\\s+[`'\"]?[\\w:]*[`'\"]?)?\\s*\\.?$")), QRegularExpression::CaseInsensitiveOption
    )
)

/*!
    Tells whether @a comment is a label of a known form for the `}` of a
    namespace: `// namespace`, `// end namespace xyz`, or `// end of namespace xyz`,
    in any case, with the name in quotes or none, and with or without a period.
*/
bool isNamespaceLabel(const QByteArray & comment)
{
    return knownLabelPattern()->match(QString::fromUtf8(comment)).hasMatch();
}

/*!
    Tells whether @a comment names @a name as a whole word, as a comment
    that someone wrote for the `}` of that namespace does.
*/
bool commentNamesNamespace(
        const QByteArray & comment,
        const QByteArray & name)
{
    const QString escaped = QRegularExpression::escape(QString::fromUtf8(name));
    const QRegularExpression word(QLL("\\b") + escaped + QLL("\\b"));
    return word.match(QString::fromUtf8(comment)).hasMatch();
}
