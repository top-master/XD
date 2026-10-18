// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./ast-transform-internal.h"

#include "../format-document.h"
#include "../format-rules.h"
#include "../parser/class-helpers.h"
#include "../parser/class-relations.h"
#include "../parser/code-helpers.h"
#include "../parser/comment-helpers.h"
#include "../parser/comment-layout.h"
#include "../parser/condition-context.h"
#include "../parser/condition-layout.h"
#include "../parser/expression-layout.h"
#include "../parser/layout-helpers.h"
#include "../parser/scope-conditions.h"
#include "../parser/type-mapping.h"

#include "config-condition.h"
#include "config-object.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMap>
#include <QtCore/QRegularExpression>
#include <QtCore/QtAlgorithms>

/*!
    Splits a string literal @a token at its `\n` escapes when a line that
    follows one is at least @a minChars characters long, putting each part
    on its own line. @a prefix, when not empty, repeats before each
    continuation literal.
*/
QByteArray wrapStringToken(
        const QByteArray &token,
        const QByteArray &prefix,
        int minChars)
{
    // Handles plain quoted literals only.
    if (token.size() < 2
        || token.at(0) != '"'
        || token.at(token.size() - 1) != '"'
        || token.contains('\n')
    ) {
        return token;
    }
    const QByteArray content = token.mid(1, token.size() - 2);
    QList<int > ends;
    QList<int > lengths;
    int segmentStart = 0;
    // Records every unescaped `\n` escape, collecting the length of the
    // part before it.
    for (int i = 0; i < content.size(); ++i) {
        if (content.at(i) != '\\' || i + 1 >= content.size()) {
            continue;
        }
        if (content.at(i + 1) == 'n') {
            lengths << (i - segmentStart);
            ends << (i + 2);
            segmentStart = i + 2;
        }
        ++i;
    }
    if (ends.isEmpty()) {
        return token;
    }
    lengths << (content.size() - segmentStart);
    // Breaks before a part only when that part is at least `minChars` long.
    QByteArray out;
    int chunkStart = 0;
    const int endsCount = ends.size();
    for (int k = 0; k < endsCount; ++k) {
        if (lengths.at(k + 1) < minChars) {
            continue;
        }
        out += '"';
        out += content.mid(chunkStart, ends.at(k) - chunkStart);
        out += '"';
        out += '\n';
        out += prefix;
        chunkStart = ends.at(k);
    }
    if (chunkStart == 0) {
        return token;
    }
    out += '"';
    out += content.mid(chunkStart);
    out += '"';
    return out;
}

/*!
    Gives the target indentation of the string literal at @a index and
    @a line when it continues an adjacent string literal sequence, and
    returns false when the line is not such a continuation.
*/
bool adjacentStringContinuationTarget(
        const FormatDocument *source,
        const QHash<int, QByteArray > &indentOverrides,
        int index,
        int line,
        QByteArray *target)
{
    if (line <= 1
        || source->firstSymbolOfLine(line) != index
        || ! startsWithStringLiteral(source, index)
        || index <= 0
        || source->token(index - 1) != STRING_LITERAL
        || source->isDirectiveLine(line)
    ) {
        return false;
    }
    int headLine = line;
    // Walks back over earlier lines of the same literal sequence.
    while (headLine > 1) {
        const int headFirst = source->firstSymbolOfLine(headLine);
        if (headFirst <= 0
            || ! startsWithStringLiteral(source, headFirst)
            || source->token(headFirst - 1) != STRING_LITERAL
        ) {
            break;
        }
        --headLine;
    }
    const int headFirst = source->firstSymbolOfLine(headLine);
    if (headFirst < 0 || source->isDirectiveLine(headLine)) {
        return false;
    }
    const QByteArray headIndent = indentOverrides.contains(headLine)
        ? indentOverrides.value(headLine) : source->indentOf(headLine);
    *target = headIndent + continuationPad(0, 1);
    return true;
}

/*!
    Gives adjacent string literal continuation lines their indentation
    before the layout rules run, and records the lines it changed.
*/
void collectStringContinuationIndents(
        const FormatDocument *source,
        QSet<QByteArray > *changed,
        SpanList *out)
{
    const QHash<int, QByteArray > indentOverrides;
    const int symbolEnd = source->symbols().size();
    for (int index = 0; index < symbolEnd; ++index) {
        const int line = source->symbolLine(index);
        QByteArray target;
        if ( ! adjacentStringContinuationTarget(
            source,
            indentOverrides,
            index,
            line,
            &target
        )) {
            continue;
        }
        const QByteArray current = source->indentOf(line);
        if (textWidth(current) >= textWidth(target)) {
            continue;
        }
        *changed << (target + '\0' + source->codeLineText(line).trimmed());
        const int lineStartOffset = source->lineStart(line);
        addSingleSpan(
            source,
            lineStartOffset,
            lineStartOffset + current.size(),
            target,
            out
        );
    }
}

/*!
    Wraps the string literals of @a source at their `\n` escapes according
    to each place's `[Structure] wrapStringLines` setting.
*/
void collectWrapStringLines(
        const FormatDocument *source,
        SpanList *out)
{
    const QList<QByteArray > prefixes = QList<QByteArray >()
        << "u8"
        << "u"
        << "U"
        << "L";
    const Symbols &symbols = source->symbols();
    const int count = symbols.size();
    for (int i = 0; i < count; ++i) {
        if (symbols.at(i).token != STRING_LITERAL) {
            continue;
        }
        const int from = symbols.at(i).from;
        const int to = source->symbolEnd(i);
        const int minChars = source->configAt(from).wrapStringLines;
        if (minChars <= 0 || ! source->isSpanEditable(from, to - from)) {
            continue;
        }
        QByteArray prefix;
        if (i > 0
            && symbols.at(i - 1).token == IDENTIFIER
            && source->symbolEnd(i - 1) == from
            && prefixes.contains(source->lexem(i - 1))
        ) {
            prefix = source->lexem(i - 1);
        }
        const QByteArray token = source->text().mid(from, to - from);
        // Joins adjacent newline-terminated string literals before wrapping,
        // so a line shorter than the setting joins the one before it.
        if (prefix.isEmpty()
            && token.size() >= 2
            && token.at(0) == '"'
            && token.at(token.size() - 1) == '"'
            && ! token.contains('\n')
            && stringLiteralEndsWithNewline(source, i)
        ) {
            QByteArray content = token.mid(1, token.size() - 2);
            int runEnd = i;
            // Takes each following literal that a newline escape connects.
            while (runEnd + 1 < count) {
                const int next = runEnd + 1;
                if (symbols.at(next).token != STRING_LITERAL
                    || ! stringLiteralEndsWithNewline(source, runEnd)
                ) {
                    break;
                }
                const int gapFrom = source->symbolEnd(runEnd);
                const int gapTo = symbols.at(next).from;
                if (gapTo < gapFrom
                    || ! source->text().mid(gapFrom, gapTo - gapFrom)
                        .trimmed().isEmpty()
                    || ! source->isSpanEditable(
                        from,
                        source->symbolEnd(next) - from
                    )
                ) {
                    break;
                }
                const QByteArray nextToken = source->lexem(next);
                if (nextToken.size() < 2
                    || nextToken.at(0) != '"'
                    || nextToken.at(nextToken.size() - 1) != '"'
                    || nextToken.contains('\n')
                ) {
                    break;
                }
                content += nextToken.mid(1, nextToken.size() - 2);
                runEnd = next;
            }
            if (runEnd > i) {
                QByteArray combined;
                combined += '"';
                combined += content;
                combined += '"';
                const QByteArray replacement = wrapStringToken(
                    combined,
                    QByteArray(),
                    minChars
                );
                const int runTo = source->symbolEnd(runEnd);
                const QByteArray current = source->text().mid(
                    from,
                    runTo - from
                );
                if (replacement != current) {
                    addSingleSpan(source, from, runTo, replacement, out);
                }
                i = runEnd;
                continue;
            }
        }
        const QByteArray replacement = wrapStringToken(
            token,
            prefix,
            minChars
        );
        if (replacement != token) {
            addSingleSpan(source, from, to, replacement, out);
        }
    }
}
