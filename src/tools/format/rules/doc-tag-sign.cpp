// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./doc-tag-sign.h"

#include "../format-document.h"
#include "../parser/layout-helpers.h"

#include <QtCore/QByteArray>
#include <QtCore/QList>

/*!
    @class FormatDocTagSignRule
    @internal

    Writes the commands of a doc-comment (`\a`, `@p`, `\class`, `@return`,
    and the other Doxygen and QDoc commands) with one sign, `@` or a
    backslash, so that one file never mixes the two:

    * A doc-comment whose lines are all among the lines to format, while
      some lines of the file are not (a new one, with `-L` or `--git`),
      takes `[Comments] docTagSign` (`@` by default).
    * Any other doc-comment (an edited one, or each one when the whole file
      is formatted) takes the sign that most of the file's doc-comment
      commands use; with no command yet, or as many of each, it takes
      `[Comments] docTagSign`.

    A sign inside backticks stays as it is, and so does one before a word
    that names no command.

    ```cpp
    // Before: Uses @a path and @return count.
    // After:  Uses @a path and @return count.
    ```
*/

/*!
    Names the commands a sign may start; a sign before any other word stays.
*/
static const char *const commandNames[] = {
    "a",
    "b",
    "c",
    "e",
    "p",
    "em",
    "brief",
    "class",
    "struct",
    "union",
    "namespace",
    "enum",
    "value",
    "omitvalue",
    "fn",
    "macro",
    "var",
    "property",
    "typedef",
    "internal",
    "param",
    "tparam",
    "return",
    "returns",
    "retval",
    "sa",
    "see",
    "since",
    "note",
    "warning",
    "deprecated",
    "obsolete",
    "relates",
    "reimp",
    "overload",
    "ref",
    "link",
    "endlink",
    "l",
    "code",
    "endcode",
    "snippet",
    "include",
    "list",
    "li",
    "endlist",
    "inmodule",
    "module",
    "file",
    "threadsafe",
    "reentrant",
    "nonreentrant",
    "target",
    "keyword",
    "title",
    "page",
    "todo",
    "pre",
    "post",
    "invariant",
    "throws",
    "exception",
    "details",
    "image",
    "table",
    "row",
    "header",
    "endtable",
    "tt",
    "sub",
    "sup",
    "underline",
    "bold",
    "legalese",
    "endlegalese",
    "quotation",
    "endquotation",
    "dontinclude",
    "headerfile",
    "inheaderfile"
};

/*!
    Tells whether @p word names a command that commandNames lists.
*/
static bool isCommand(const QByteArray & word)
{
    // Match against the table of supported QDoc and Doxygen tag names.
    for (size_t i = 0; i < sizeof(commandNames) / sizeof(commandNames[0]); ++i) {
        // Return true on an exact ASCII tag name hit.
        if (word == commandNames[i]) {
            return true;
        }
    }
    return false;
}

/*!
    Rewrites the command signs of each doc-comment of @p group that differ
    from the sign the class picks for it.
*/
void FormatDocTagSignRule::runGroup(
        FormatDocument *document,
        const QList<int > & group
    ) const
{
    // Picks the sign: the setting's for a doc-comment whose lines are all
    // selected while others are not, else the file's.
    bool isNew = true;
    bool isRanged = false;
    const QList<FormatComment > & comments = document->comments();
    // Verify all comments in the group are doc comments and
    // check line selection.
    const int groupCount = group.size();
    for (int k = 0; k < groupCount; ++k) {
        // Bail out immediately if any entry in the group is a plain comment.
        if ( ! comments.at(group.at(k)).isDoc()) {
            return;
        }
        const int from = document->commentLine(group.at(k));
        const int to = document->commentEndLine(group.at(k));
        // Track whether every line spanning this doc comment lies
        // inside the selection.
        for (int line = from; line <= to; ++line) {
            isNew = isNew && document->isLineSelected(line);
        }
    }
    // Check whether formatting targets only a selected line range of the file.
    const int lineCount = document->lineCount();
    for (int line = 1; line <= lineCount && ! isRanged; ++line) {
        isRanged = ! document->isLineSelected(line);
    }
    const int offset = comments.at(group.first()).offset;
    const char fallback = document->configAt(offset).docTagSign;
    const QString configured = settingValueAt(
        document,
        offset,
        QString(QLL("comments.docTagSign")),
        QString(QLatin1Char(fallback))
    ).toString();
    const char setting = configured.isEmpty() ? fallback
                                              : configured.at(0).toLatin1();
    const char sign = isNew && isRanged ? setting
                                        : this->fileSign(document, setting);

    // Writes each command of the group with that sign from back to front so
    // earlier offsets stay valid.
    for (int k = groupCount - 1; k >= 0; --k) {
        const QList<int > offsets = this->tags(document, group.at(k));
        // Replace tag sigils in reverse offset order inside each comment block.
        const int offsetsCount = offsets.size();
        for (int t = offsetsCount - 1; t >= 0; --t) {
            // Rewrite only tags whose current prefix sign differs
            // from the chosen sign.
            if (document->text().at(offsets.at(t)) != sign) {
                document->rewriteCommentSpan(
                    offsets.at(t),
                    1,
                    QByteArray(1, sign)
                );
            }
        }
    }
}

/*!
    Lists the offsets, in the text of @p document, of the signs that start a
    command in the doc-comment at @p comment: a `@` or a backslash after a
    space, an opening bracket, or the comment's marker, outside of
    backticks, before a word that isCommand() takes.
*/
QList<int > FormatDocTagSignRule::tags(
        const FormatDocument *document,
        int comment
    ) const
{
    QList<int > offsets;
    const FormatComment & entry = document->comments().at(comment);
    const QByteArray & text = document->text();
    bool inTicks = false;
    // Scan character by character through the doc-comment body for tag sigils.
    for (int i = entry.offset; i < entry.offset + entry.length; ++i) {
        const char c = text.at(i);
        // Reset inline code-span state at line breaks.
        if (c == '\n') {
            inTicks = false;
            continue;
        }
        // Toggle backtick span state when encountering inline code delimiters.
        if (c == '`') {
            inTicks = ! inTicks;
            continue;
        }
        // Ignore characters inside backticks and anything
        // other than `@` or `\`.
        if (inTicks || (c != '@' && c != '\\')) {
            continue;
        }
        const char before = i > entry.offset ? text.at(i - 1) : ' ';
        // Require a word boundary or comment delimiter
        // immediately before the sigil.
        if (before != ' '
            && before != '\t'
            && before != '('
            && before != '!'
            && before != '*'
            && before != '/'
        ) {
            continue;
        }
        int end = i + 1;
        // Consume lowercase command characters and digits after the sigil.
        while (end < entry.offset + entry.length
            && ((text.at(end) >= 'a'
                    && text.at(end) <= 'z'
                )
                || (text.at(end) >= '0'
                    && text.at(end) <= '9'
                )
            )
        ) {
            ++end;
        }
        // Record the sigil offset when the trailing word is a known doc tag.
        if (isCommand(text.mid(i + 1, end - i - 1))) {
            offsets << i;
        }
    }
    return offsets;
}

/*!
    Builds the sign that most of the commands of the doc-comments of
    @p document use; @p fallback when they use none, or as many of each.
*/
char FormatDocTagSignRule::fileSign(
        const FormatDocument *document,
        char fallback
    ) const
{
    int ats = 0;
    int backslashes = 0;
    const QList<FormatComment > & comments = document->comments();
    // Tally existing `@` vs backslash doc tags across the entire file.
    const int commentsCount = comments.size();
    for (int i = 0; i < commentsCount; ++i) {
        // Skip non-doc comments when computing the dominant file tag style.
        if ( ! comments.at(i).isDoc()) {
            continue;
        }
        const QList<int > offsets = this->tags(document, i);
        // Count each recognized tag sigil in the current doc comment.
        const int offsetsCount = offsets.size();
        for (int t = 0; t < offsetsCount; ++t) {
            // Increment `@` count on at-sign tags, else
            // increment backslash count.
            if (document->text().at(offsets.at(t)) == '@') {
                ++ats;
            } else {
                ++backslashes;
            }
        }
    }
    // Use the configured default when counts tie or no tags appear yet.
    if (ats == backslashes) {
        return fallback;
    }
    return ats > backslashes ? '@' : '\\';
}
