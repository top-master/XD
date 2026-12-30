// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./qmake-conditions.h"
#include "./code-helpers.h"
#include "./source-edits.h"

namespace {

bool isHorizontalSpace(char character)
{
    return character == ' ' || character == '\t';
}

QVector<bool > continuedLines(const FormatDocument &document)
{
    QVector<bool > continued(document.lineCount() + 1, false);
    bool pending = false;
    for (int line = 1; line <= document.lineCount(); ++line) {
        const QByteArray text = document.lineText(line);
        const int comment = text.indexOf('#');
        const QByteArray code = comment < 0 ? text : text.left(comment);
        if (code.trimmed().isEmpty()) {
            continued[line] = pending;
            if (comment < 0) {
                pending = false;
            }
            continue;
        }
        const bool next = code.trimmed().endsWith('\\');
        continued[line] = pending || next;
        pending = next;
    }
    return continued;
}

struct ConditionEdits
{
    const FormatDocument &document;
    SpanList &edits;
    bool operators;
    bool negation;
};

void collectCondition(ConditionEdits &context, int first, int last);

bool readTerm(ConditionEdits &context, int last, int *index,
              bool afterOperator)
{
    const FormatDocument &document = context.document;
    const int firstNot = *index;
    while (*index <= last && document.token(*index) == NOT) {
        ++*index;
    }
    if (*index > last || document.token(*index) != IDENTIFIER) {
        return false;
    }
    const int name = (*index)++;
    if (*index <= last && document.token(*index) == LPAREN) {
        const int close = document.match(*index);
        if (close <= *index || close > last) {
            return false;
        }
        if (document.lexem(name) == "if") {
            collectCondition(context, *index + 1, close - 1);
        }
        *index = close + 1;
    }
    if (context.negation) {
        for (int current = firstNot; current < name; ++current) {
            const bool leading = ! (afterOperator && context.operators
                                    && current == firstNot);
            collectNotSpaceAt(&document, current, &context.edits, leading);
        }
    }
    return true;
}

void collectCondition(ConditionEdits &context, int first, int last)
{
    const FormatDocument &document = context.document;
    const QByteArray &source = document.text();
    int index = first;
    if ( ! readTerm(context, last, &index, false)) {
        return;
    }
    while (index <= last
        && isLogicalOperator(document.token(index), document.language())
    ) {
        const int operatorIndex = index++;
        if ( ! readTerm(context, last, &index, true)) {
            break;
        }
        if ( ! context.operators) {
            continue;
        }
        const int line = document.symbolLine(operatorIndex);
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
        addSingleSpan(&document, from, to,
                      ' ' + document.lexem(operatorIndex) + ' ',
                      &context.edits);
    }
}

bool collectIndentation(const FormatDocument &document, int first, int last,
                        int *depth, SpanList *edits)
{
    const int line = document.symbolLine(first);
    int closing = first;
    while (closing <= last && document.token(closing) == RBRACE) {
        ++closing;
    }
    const int indent = *depth - (closing - first);
    if (indent < 0) {
        return false;
    }
    const int from = document.lineStart(line);
    const int to = document.symbols().at(first).from;
    if (document.text().mid(from, to - from).trimmed().isEmpty()) {
        addSingleSpan(&document, from, to,
                      document.configAt(from).padding.repeated(indent), edits);
    }

    bool value = false;
    int valueBraces = 0;
    for (int index = first; index <= last; ++index) {
        const Token token = document.token(index);
        if (token == LPAREN || token == LBRACK) {
            const int close = document.match(index);
            if (close <= index || close > last) {
                return false;
            }
            index = close;
        } else if (token == LBRACE && index > first
                   && document.token(index - 1) == IDENTIFIER
                   && document.lexem(index - 1).endsWith('$')
                   && document.symbolEnd(index - 1)
                       == document.symbols().at(index).from) {
            const int close = document.match(index);
            if (close <= index || close > last) {
                return false;
            }
            index = close;
        } else if (token == EQ || token == PLUS_EQ || token == MINUS_EQ
                   || token == STAR_EQ) {
            value = true;
        } else if (token == LBRACE) {
            if (value) {
                ++valueBraces;
            } else {
                ++*depth;
            }
        } else if (token == RBRACE) {
            if (value && valueBraces > 0) {
                --valueBraces;
            } else {
                if (*depth == 0) {
                    return false;
                }
                --*depth;
                value = false;
            }
        }
    }
    return valueBraces == 0;
}

} // namespace

/*!
    Formats logical @a operators, @a negation, and @a indentation in qmake
    scopes of @a document. Leaves continued lines untouched.
*/
QByteArray formatQmakeConditions(const FormatDocument &document,
                                 bool operators, bool negation,
                                 bool indentation)
{
    const QVector<bool > continued = continuedLines(document);
    SpanList edits;
    SpanList indentEdits;
    ConditionEdits context = { document, edits, operators, negation };
    const int count = document.symbols().size();
    int depth = 0;
    bool safeIndentation = true;
    for (int first = 0; first < count;) {
        const int line = document.symbolLine(first);
        int last = first;
        while (last + 1 < count && document.symbolLine(last + 1) == line) {
            ++last;
        }
        if (continued.at(line)) {
            for (int index = first; index <= last; ++index) {
                if (document.token(index) == LBRACE
                    || document.token(index) == RBRACE
                ) {
                    safeIndentation = false;
                    break;
                }
            }
            first = last + 1;
            continue;
        }
        if (document.isLineSelected(line)) {
            collectCondition(context, first, last);
        }
        if (indentation && safeIndentation
            && ! collectIndentation(document, first, last, &depth, &indentEdits)
        ) {
            safeIndentation = false;
        }
        first = last + 1;
    }
    if (indentation && safeIndentation && depth == 0) {
        edits += indentEdits;
    }
    return printSourceEdits(document, edits);
}
