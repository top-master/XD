// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./shell-layout.h"
#include "./source-edits.h"

#include <QtCore/QSet>
#include <QtCore/QVector>

namespace {

struct Scope
{
    enum Kind { Conditional, Loop, Brace, Case };
    Kind kind;
    bool body;
    bool branch;
    bool subject;
    bool patternStarted;
    int patternDepth;
};

bool standaloneBrace(const FormatDocument &document, int index)
{
    const QByteArray &text = document.text();
    const int from = document.symbols().at(index).from;
    const int to = document.symbolEnd(index);
    const char before = from > 0 ? text.at(from - 1) : '\n';
    const char after = to < text.size() ? text.at(to) : '\n';
    return (before == ' ' || before == '\t' || before == '\n'
            || before == '\r' || before == ';' || before == ')')
        && (after == ' ' || after == '\t' || after == '\n'
            || after == '\r' || after == ';' || after == '#');
}

bool matches(const QVector<Scope > &scopes, Scope::Kind kind, bool body)
{
    return ! scopes.isEmpty() && scopes.last().kind == kind
        && scopes.last().body == body;
}

bool continues(const FormatDocument &document, int line)
{
    return line > 1 && document.lineText(line - 1).endsWith('\\');
}

} // namespace

/*!
    Indents recognized shell blocks of @a document with its configured padding.
    Leaves the source unchanged when its block structure is not recognized.
*/
QByteArray formatShellLayout(const FormatDocument &document)
{
    const QByteArray &source = document.text();
    const int count = document.symbols().size();
    QSet<int > protectedLines;
    for (int index = 0; index < count; ++index) {
        const Token token = document.token(index);
        if (token != STRING_LITERAL && token != CHARACTER_LITERAL) {
            continue;
        }
        const int first = document.symbolLine(index);
        const int last = document.symbolEndLine(index);
        const int from = document.symbols().at(index).from;
        const int to = document.symbolEnd(index);
        const bool wholeLines = from == document.lineStart(first) && to > from
            && source.at(to - 1) == '\n';
        if (last > first || wholeLines) {
            for (int line = first; line <= last; ++line) {
                protectedLines.insert(line);
            }
        }
    }

    SpanList edits;
    QVector<Scope > scopes;
    int depth = 0;
    bool commandStart = true;
    bool doubleBracket = false;
    bool functionDeclaration = false;
    int skipThrough = -1;
    for (int first = 0; first < count;) {
        const int line = document.symbolLine(first);
        int last = first;
        while (last + 1 < count && document.symbolLine(last + 1) == line) {
            ++last;
        }
        if ( ! continues(document, line)) {
            commandStart = true;
        }

        int indent = depth;
        const QByteArray firstWord = document.lexem(first);
        if ((firstWord == "fi" || firstWord == "elif" || firstWord == "else")
            && matches(scopes, Scope::Conditional, true)
        ) {
            --indent;
        } else if (firstWord == "done" && matches(scopes, Scope::Loop, true)) {
            --indent;
        } else if (document.token(first) == RBRACE
                   && matches(scopes, Scope::Brace, true)) {
            --indent;
        } else if (firstWord == "esac" && matches(scopes, Scope::Case, true)) {
            indent -= scopes.last().branch ? 2 : 1;
        }
        if ( ! protectedLines.contains(line) && ! continues(document, line)
            && ! doubleBracket && first > skipThrough
        ) {
            const int from = document.lineStart(line);
            const int to = document.symbols().at(first).from;
            const QByteArray before = source.mid(from, to - from);
            if (before.trimmed().isEmpty()) {
                const QByteArray padding = document.configAt(from).padding;
                addSingleSpan(&document, from, to,
                              padding.repeated(qMax(0, indent)), &edits);
            }
        }

        for (int index = first; index <= last; ++index) {
            if (index <= skipThrough) {
                continue;
            }
            const Token token = document.token(index);
            if ( ! scopes.isEmpty() && scopes.last().kind == Scope::Case
                && ! scopes.last().body
            ) {
                Scope &scope = scopes.last();
                const int from = document.symbols().at(index).from;
                if (scope.subject && token == IDENTIFIER
                    && document.lexem(index) == "in" && from > 0
                    && (source.at(from - 1) == ' '
                        || source.at(from - 1) == '\t'
                        || source.at(from - 1) == '\n'
                        || source.at(from - 1) == '\r')
                ) {
                    scope.body = true;
                    ++depth;
                    commandStart = true;
                } else {
                    scope.subject = true;
                }
                continue;
            }
            if ( ! scopes.isEmpty() && scopes.last().kind == Scope::Case
                && scopes.last().body && ! scopes.last().branch
            ) {
                if (commandStart && ! scopes.last().patternStarted
                    && token == IDENTIFIER
                    && document.lexem(index) == "esac"
                ) {
                    scopes.removeLast();
                    --depth;
                    commandStart = false;
                } else if (token == LPAREN) {
                    if (scopes.last().patternStarted) {
                        ++scopes.last().patternDepth;
                    }
                    scopes.last().patternStarted = true;
                } else if (token == RPAREN) {
                    if (scopes.last().patternDepth > 0) {
                        --scopes.last().patternDepth;
                    } else {
                        scopes.last().branch = true;
                        ++depth;
                        commandStart = true;
                    }
                } else {
                    scopes.last().patternStarted = true;
                }
                continue;
            }
            if ( ! scopes.isEmpty() && scopes.last().kind == Scope::Case
                && scopes.last().body && scopes.last().branch
                && token == SEMIC && index + 1 <= last
                && document.symbolEnd(index)
                    == document.symbols().at(index + 1).from
                && (document.token(index + 1) == SEMIC
                    || document.token(index + 1) == AND)
            ) {
                ++index;
                if (document.token(index) == SEMIC && index + 1 <= last
                    && document.token(index + 1) == AND
                    && document.symbolEnd(index)
                        == document.symbols().at(index + 1).from
                ) {
                    ++index;
                }
                scopes.last().branch = false;
                scopes.last().patternStarted = false;
                scopes.last().patternDepth = 0;
                --depth;
                commandStart = true;
                continue;
            }
            if (doubleBracket) {
                if (token == RBRACK && index + 1 < count
                    && document.token(index + 1) == RBRACK
                    && document.symbolEnd(index)
                        == document.symbols().at(index + 1).from
                ) {
                    ++index;
                    doubleBracket = false;
                }
                continue;
            }
            if (token == LBRACK && index + 1 < count
                && document.token(index + 1) == LBRACK
                && document.symbolEnd(index)
                    == document.symbols().at(index + 1).from
            ) {
                ++index;
                doubleBracket = true;
                commandStart = false;
                continue;
            }
            if (token == LPAREN && index + 1 < count
                && document.token(index + 1) == LPAREN
                && document.symbolEnd(index)
                    == document.symbols().at(index + 1).from
            ) {
                skipThrough = document.match(index);
                if (skipThrough <= index) {
                    return source;
                }
                commandStart = false;
                continue;
            }
            if (token == SEMIC || token == ANDAND || token == OROR
                || token == OR || token == AND
            ) {
                commandStart = true;
                continue;
            }
            if (token == LBRACE && standaloneBrace(document, index)
                && (commandStart || functionDeclaration
                    || document.token(index - 1) == RPAREN)
            ) {
                Scope scope = { Scope::Brace, true, false, false, false, 0 };
                scopes.append(scope);
                ++depth;
                functionDeclaration = false;
                commandStart = true;
                continue;
            }
            if (commandStart && token == RBRACE
                && standaloneBrace(document, index)
            ) {
                if ( ! matches(scopes, Scope::Brace, true)) {
                    return source;
                }
                scopes.removeLast();
                --depth;
                commandStart = false;
                continue;
            }
            if ( ! commandStart || token != IDENTIFIER) {
                if (token != NOT) {
                    commandStart = false;
                }
                continue;
            }
            const QByteArray word = document.lexem(index);
            if (word == "function") {
                functionDeclaration = true;
                commandStart = false;
            } else if (word == "case") {
                Scope scope = { Scope::Case, false, false, false, false, 0 };
                scopes.append(scope);
                commandStart = false;
            } else if (word == "esac") {
                if ( ! matches(scopes, Scope::Case, true)) {
                    return source;
                }
                if (scopes.last().branch) {
                    --depth;
                }
                scopes.removeLast();
                --depth;
                commandStart = false;
            } else if (word == "if" || word == "for" || word == "while"
                || word == "until" || word == "select"
            ) {
                Scope scope = { word == "if" ? Scope::Conditional : Scope::Loop,
                                false, false, false, false, 0 };
                scopes.append(scope);
                commandStart = word == "if" || word == "while"
                    || word == "until";
            } else if (word == "then" || word == "do") {
                const Scope::Kind kind = word == "then"
                    ? Scope::Conditional : Scope::Loop;
                if ( ! matches(scopes, kind, false)) {
                    return source;
                }
                scopes.last().body = true;
                ++depth;
                commandStart = true;
            } else if (word == "elif") {
                if ( ! matches(scopes, Scope::Conditional, true)) {
                    return source;
                }
                scopes.last().body = false;
                --depth;
                commandStart = true;
            } else if (word == "else") {
                if ( ! matches(scopes, Scope::Conditional, true)) {
                    return source;
                }
                commandStart = true;
            } else if (word == "fi" || word == "done") {
                const Scope::Kind kind = word == "fi"
                    ? Scope::Conditional : Scope::Loop;
                if ( ! matches(scopes, kind, true)) {
                    return source;
                }
                scopes.removeLast();
                --depth;
                commandStart = false;
            } else {
                commandStart = false;
            }
        }
        first = last + 1;
    }
    if ( ! scopes.isEmpty() || doubleBracket || functionDeclaration) {
        return source;
    }
    return printSourceEdits(document, edits);
}
