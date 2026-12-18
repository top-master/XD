// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./comment-case.h"

#include "../format-document.h"
#include "../lang/comment-line.h"
#include "../parser/comment-helpers.h"

#include <QtCore/QByteArray>
#include <QtCore/QList>
#include <QtCore/QString>

/*!
    @class FormatCommentCaseRule
    @internal

    Starts each comment with an upper-case letter; a comment that starts with
    a code name is reported instead, since the name keeps its spelling.

    ```cpp
    // Before: // builds the cache.
    // After:  // Builds the cache.
    ```
*/

/*!
    Upper-cases the first letter of @a group, when its first word is a
    plain English word and the group is more than that one word.
*/
void FormatCommentCaseRule::runGroup(
        FormatDocument *document,
        const QList<int > & group
    ) const
{
    const QList<FormatCommentLine > lines = groupLines(document, group);
    // Ignore commented-out code blocks and single-word marker labels.
    if (looksLikeCode(lines) || isSingleWord(lines)) {
        return;
    }
    int first = 0;
    // Skip leading blank lines inside the comment block.
    const int linesCount = lines.size();
    while (first < linesCount && lines.at(first).text.isEmpty()) {
        ++first;
    }
    // Exit when the comment group contains no non-empty text lines.
    if (first >= lines.size()) {
        return;
    }
    const QByteArray & text = lines.at(first).text;
    const char lead = text.at(0);
    // Do nothing if the opening character is not a lowercase ASCII letter.
    if (lead < 'a' || lead > 'z') {
        return;
    }
    int end = 0;
    // Scan the leading identifier-like word to inspect casing and punctuation.
    const int textCount = text.size();
    while (end < textCount
        && (QChar::isLetterOrNumber(uchar(text.at(end)))
            || text.at(end) == '_'
        )
    ) {
        ++end;
    }
    const QByteArray word = text.left(end);
    const char next = end < text.size() ? text.at(end) : ' ';
    bool isCode = next == '('
        || next == ':'
        || next == '.'
        || next == '-'
        || next == '>'
        || next == '='
        || next == '/'
        || next == '*'
        || next == '['
        || next == '<'
        || next == '#'
        || word.contains('_');
    // Treat mixed-case or digit-bearing tokens as code names rather than prose.
    const int wordCount = word.size();
    for (int i = 1; i < wordCount && ! isCode; ++i) {
        isCode = QChar::isUpper(uchar(word.at(i)))
            || QChar::isDigit(uchar(word.at(i)));
    }
    // Report leading code identifiers instead of altering their exact spelling.
    if (isCode) {
        document->report(
            lines.at(first).offset,
            "comment-case",
            QString(QLL("start the comment with an upper-case word"))
        );
        return;
    }
    document->rewriteCommentSpan(
        lines.at(first).offset,
        1,
        QByteArray(1, char(lead - 'a' + 'A'))
    );
}
