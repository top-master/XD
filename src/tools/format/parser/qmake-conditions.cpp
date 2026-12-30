// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./qmake-conditions.h"
#include "./code-helpers.h"

#include <QtCore/QVector>

namespace {

struct Edit
{
    int from;
    int length;
    QByteArray text;
};

bool isHorizontalSpace(char character)
{
    return character == ' ' || character == '\t';
}

bool readTerm(const FormatDocument &document, int last, int *index)
{
    if (*index <= last && document.token(*index) == NOT) {
        ++*index;
    }
    if (*index > last || document.token(*index) != IDENTIFIER) {
        return false;
    }
    ++*index;
    if (*index <= last && document.token(*index) == LPAREN) {
        const int close = document.match(*index);
        if (close <= *index || close > last) {
            return false;
        }
        *index = close + 1;
    }
    return true;
}

} // namespace

/*!
    Formats logical operators in single-line qmake scopes of @a document.
    Leaves quoted, expanded, continued, and commented lines untouched.
*/
QByteArray formatQmakeConditions(const FormatDocument &document)
{
    const QByteArray &source = document.text();
    QVector<Edit > edits;
    const int count = document.symbols().size();
    for (int first = 0; first < count;) {
        const int line = document.symbolLine(first);
        int last = first;
        while (last + 1 < count && document.symbolLine(last + 1) == line) {
            ++last;
        }
        const QByteArray text = document.lineText(line);
        const bool continuation = line > 1
            && document.lineText(line - 1).trimmed().endsWith('\\');
        if (continuation || text.contains('\\') || text.contains('#')
            || text.contains('$') || text.contains('\'') || text.contains('"')
            || ! document.isLineSelected(line)
        ) {
            first = last + 1;
            continue;
        }

        int index = first;
        if ( ! readTerm(document, last, &index)) {
            first = last + 1;
            continue;
        }
        while (index <= last
            && isLogicalOperator(document.token(index), document.language())
        ) {
            const int operatorIndex = index++;
            if ( ! readTerm(document, last, &index)) {
                break;
            }
            int from = document.symbols().at(operatorIndex).from;
            int to = document.symbolEnd(operatorIndex);
            while (from > document.lineStart(line)
                && isHorizontalSpace(source.at(from - 1))
            ) {
                --from;
            }
            while (to < document.lineEnd(line)
                && isHorizontalSpace(source.at(to))
            ) {
                ++to;
            }
            if (document.isSpanEditable(from, to - from)) {
                Edit edit;
                edit.from = from;
                edit.length = to - from;
                edit.text = ' ' + document.lexem(operatorIndex) + ' ';
                edits.append(edit);
            }
        }
        first = last + 1;
    }
    QByteArray result = source;
    for (int index = edits.size() - 1; index >= 0; --index) {
        const Edit &edit = edits.at(index);
        result.replace(edit.from, edit.length, edit.text);
    }
    return result;
}
