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
    Walks backward from `token` to find the enclosing `ClassScope` `{` token.
*/
static int enclosingClassBrace(
        const FormatDocument *source,
        int token)
{
    int depth = 0;
    // Scans backward across balanced braces until a `ClassScope` `{` is hit.
    for (int k = token - 1; k >= 0; --k) {
        const Token tok = source->token(k);
        // Tracks nested closing braces while scanning backward
        // toward class head.
        if (tok == RBRACE) {
            ++depth;
        } else if (tok == LBRACE) {
            // Pops nested brace depth or returns the enclosing class `{` token.
            if (depth > 0) {
                --depth;
            } else if (source->braceScope(k) == FormatDocument::ClassScope) {
                // Returns the matching `ClassScope` opening brace token index.
                return k;
            } else {
                // Aborts when hitting a non-class outer brace scope boundary.
                break;
            }
        }
    }
    return -1;
}

/*!
    Returns the expected class-member indent relative to its enclosing `{` line.
*/
static QByteArray classMemberIndent(
        const FormatDocument *source,
        int token)
{
    const int brace = enclosingClassBrace(source, token);
    const int line = source->symbolLine(brace >= 0 ? brace : token);
    return source->indentOf(line) + "    ";
}

/*!
    Extracts the class or struct identifier naming the enclosing class body.
*/
static QByteArray enclosingClassName(
        const FormatDocument *source,
        int token)
{
    const int brace = enclosingClassBrace(source, token);
    // Needs an opening brace with at least one preceding header token.
    if (brace < 1) {
        return QByteArray();
    }
    // Scans backward from `brace` for the class or struct declaration keyword.
    for (int n = brace - 1; n >= 0; --n) {
        const Token t = source->token(n);
        // Scans forward from `class` or `struct` to collect the rightmost name.
        if (t == CLASS || t == STRUCT) {
            QByteArray name;
            // Skips template argument lists and stops at bases or `final`.
            for (int m = n + 1; m < brace; ++m) {
                const Token mt = source->token(m);
                // Jumps past nested `<...>` specialization
                // arguments on `class`.
                if (mt == LANGLE) {
                    const int end = templateClose(source, m, brace);
                    // Advances `m` to the matching closing
                    // angle bracket if found.
                    if (end > m) {
                        m = end;
                        continue;
                    }
                }
                // Stops scanning when reaching base-clause `:` or `final`.
                if (mt == COLON
                    || (mt == IDENTIFIER
                        && (source->lexem(m) == "final"
                            || source->lexem(m) == "Q_DECL_FINAL"
                        )
                    )
                ) {
                    break;
                }
                // Records the last identifier seen before bases or
                // `{` as class name.
                if (mt == IDENTIFIER) {
                    name = source->lexem(m);
                }
            }
            return name;
        }
        // Stops if an unrelated statement delimiter precedes the brace.
        if (t == SEMIC || t == RBRACE || t == LBRACE) {
            break;
        }
    }
    return QByteArray();
}

/*!
    Returns true when `first` begins a compact Qt or macro member line.
*/
static bool isClassMacroMember(
        const FormatDocument *source,
        int first)
{
    const int symbolEnd = source->symbols().size();
    // Guards `first` bounds before reading token metadata.
    if (first < 0 || first >= symbolEnd) {
        return false;
    }
    const Token lead = source->token(first);
    // Recognizes built-in Qt meta-object declaration macros immediately.
    if (lead == Q_OBJECT_TOKEN || lead == Q_GADGET_TOKEN) {
        return true;
    }
    // Rejects tokens other than all-uppercase macro identifiers.
    if (lead != IDENTIFIER || ! isMacroName(source->lexem(first))) {
        return false;
    }
    const int next = first + 1;
    // Treats an uppercase identifier at EOF as a standalone macro line.
    if (next >= symbolEnd) {
        return true;
    }
    const Token nextTok = source->token(next);
    // Accepts standalone or semicolon-terminated macro invocations.
    if (nextTok == SEMIC
        || nextTok == RBRACE
        || source->symbolLine(next) > source->symbolLine(first)
    ) {
        return true;
    }
    // Requires a following `(` when more tokens share the same line.
    if (nextTok != LPAREN) {
        return false;
    }
    const int close = source->match(next);
    // Excludes constructor declarations matching `enclosingClassName()`.
    if (close <= next
        || source->lexem(first) == enclosingClassName(source, first)
    ) {
        return false;
    }
    const int after = close + 1;
    return after >= symbolEnd
        || source->token(after) == SEMIC
        || source->token(after) == RBRACE
        || source->symbolLine(after) > source->symbolEndLine(close);
}

/*!
    Returns true when `first` starts a data member declaration
    instead of a method.
*/
static bool isClassVariableMember(
        const FormatDocument *source,
        int first)
{
    const int symbolEnd = source->symbols().size();
    // Checks bounds of `first` before reading the leading declaration token.
    if (first < 0 || first >= symbolEnd) {
        return false;
    }
    const Token lead = source->token(first);
    // Excludes type definitions, templates, constructors,
    // operators, and macros.
    if (lead == CLASS
        || lead == STRUCT
        || lead == UNION
        || lead == ENUM
        || lead == TYPEDEF
        || lead == USING
        || lead == FRIEND
        || lead == TEMPLATE
        || lead == OPERATOR
        || lead == TILDE
        || lead == VIRTUAL
        || lead == EXPLICIT
        || lead == INLINE
        || lead == Q_OBJECT_TOKEN
        || lead == Q_GADGET_TOKEN
        || lead == RBRACE
    ) {
        return false;
    }
    // Scans forward past templates and function-pointer `(*name)` declarators.
    for (int k = first; k < symbolEnd; ++k) {
        const Token tok = source->token(k);
        // Skips balanced `<...>` template argument lists
        // within the member type.
        if (tok == LANGLE) {
            const int end = templateClose(source, k, symbolEnd);
            // Jumps directly to the closing template token when balanced.
            if (end > k) {
                k = end;
                continue;
            }
        }
        // Allows function-pointer declarators `(*fp)` while rejecting methods.
        if (tok == LPAREN) {
            // Skips parenthesized pointer-to-member or
            // function declarator names.
            if (k + 1 < symbolEnd
                && source->token(k + 1) == STAR
            ) {
                const int match = source->match(k);
                // Advances past the matching `)` before
                // scanning parameter lists.
                if (match > k) {
                    k = match;
                    continue;
                }
            }
            return false;
        }
        // Identifies variable declarators ending or initialized before `(`.
        if (tok == SEMIC
            || tok == EQ
            || tok == LBRACK
            || tok == COMMA
            || tok == COLON
        ) {
            return true;
        }
        // Treats brace initialization as a variable only inside `InitScope`.
        if (tok == LBRACE) {
            return source->braceScope(k) == FormatDocument::InitScope;
        }
        // Stops safely when reaching the closing brace of the class body.
        if (tok == RBRACE) {
            return false;
        }
    }
    return false;
}

// ```
// // Before:
// public: void f();
// // After:
// public:
//
//     void f();
// ```
//
// ```
// // Before:
// a = 1; b = 2;
// // After:
// a = 1;
// b = 2;
// ```
// Splits same-line statements and normalizes access-specifier blank lines.
void collectSplitStatements(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    // Scans all tokens for access labels or same-line semicolon splits.
    for (int index = 0; index + 1 < symbolEnd; ++index) {
        // Formats spacing and line breaks right after class access specifiers.
        if (source->isAccessLabel(index)) {
            const int line = source->symbolLine(index);
            const int next = index + 1;
            const Token nextTok = source->token(next);
            const bool nextIsAccess = next + 1 < symbolEnd
                && source->isAccessLabel(next + 1);
            // Leaves directives, empty sections before `}`,
            // and adjacent labels.
            if (source->isDirectiveLine(line)
                || nextTok == RBRACE
                || nextIsAccess
            ) {
                continue;
            }
            const bool isCompactMember = isClassVariableMember(
                source,
                next
            )
                || isClassMacroMember(source, next);
            const int end = source->symbolEnd(index);
            const int nextFrom = source->symbols().at(next).from;
            const int lineEndOff = source->lineEnd(line);
            const QByteArray eol =
                source->text().mid(lineEndOff - 1, 1) == "\r"
                ? QByteArray("\r\n") : QByteArray("\n");
            const int nextLine = source->symbolLine(next);
            // Breaks members sharing the access label line or
            // adjusts blank lines.
            if (nextLine == line) {
                // Moves the following member down when separated
                // only by inline gap.
                if (isSameLineGap(source, index, next)) {
                    const QByteArray gap = (isCompactMember ? eol : eol + eol)
                        + classMemberIndent(source, index);
                    addSingleSpan(source, end, nextFrom, gap, out, true);
                }
            } else if ( ! source->hasCommentBetween(end, nextFrom)) {
                // Normalizes empty lines between access labels and
                // un-commented members.
                bool hasDirective = false;
                // Checks intermediate lines so preprocessor
                // gaps stay untouched.
                for (int l = line + 1; l < nextLine && ! hasDirective; ++l) {
                    hasDirective = source->isDirectiveLine(l);
                }
                // Rewrites the blank gap when no directive sits between
                // `line` and `nextLine`.
                if ( ! hasDirective) {
                    const int emptyLines = nextLine - line - 1;
                    int wantedEmpty = emptyLines;
                    // Uses one blank line before methods and zero
                    // before data members.
                    if ( ! isCompactMember) {
                        wantedEmpty = 1;
                    } else if (emptyLines > 0
                        && codeTargetAnyAt(source, end)
                    ) {
                        // Collapses extra blank lines above
                        // variable or macro members.
                        wantedEmpty = 0;
                    } else if (emptyLines > 1) {
                        // Caps extra blank lines at one in
                        // partially targeted blocks.
                        wantedEmpty = 1;
                    }
                    // Emits a whitespace rewrite when actual empty
                    // line count differs.
                    if (wantedEmpty != emptyLines) {
                        const int fromOff = contentEnd(source, line);
                        const int toOff = source->lineStart(nextLine);
                        const QByteArray gap = wantedEmpty == 1 ? eol + eol
                                                                : eol;
                        addSingleSpan(
                            source,
                            fromOff,
                            toOff,
                            gap,
                            out,
                            true
                        );
                    }
                }
            }
            continue;
        }
        // Only considers semicolon tokens when splitting same-line statements.
        if (source->token(index) != SEMIC) {
            continue;
        }
        const int line = source->symbolLine(index);
        const int first = source->firstSymbolOfLine(line);
        const int last = source->lastSymbolOfLine(line);
        bool eligible = first >= 0
            && last > index
            && ! source->isDirectiveLine(line)
            && source->token(first) != CASE
            && source->token(first) != DEFAULT;
        // Excludes enum bodies and brace initializer lists from
        // statement splitting.
        if (eligible) {
            const FormatDocument::Scope scope = source->scopeOf(first);
            eligible = scope != FormatDocument::EnumScope
                && scope != FormatDocument::InitScope;
        }
        // Keeps single-line braced blocks untouched when splitting statements.
        for (int token = first; token <= last && eligible; ++token) {
            const Token kind = source->token(token);
            // Marks the line ineligible once `{` or `}`
            // appears on the same line.
            if (kind == LBRACE || kind == RBRACE) {
                eligible = false;
            }
        }
        // Rejects semicolons inside `(...)`, such as `for (a; b; c)` headers.
        for (int token = first; token < index && eligible; ++token) {
            // Skips over any complete `(...)` span preceding `index`.
            if (source->token(token) == LPAREN) {
                const int close = source->match(token);
                // Rejects when `index` falls inside `( ... )`;
                // else advances past `)`.
                if (close >= index) {
                    eligible = false;
                } else if (close > token) {
                    // Advances `token` past the balanced closing parenthesis.
                    token = close;
                }
            }
        }
        // Splits the statement after `;` onto its own line
        // with matching indent.
        if (eligible) {
            const int end = source->symbolEnd(index);
            const int next = source->symbols().at(index + 1).from;
            // Only inserts a newline across clean whitespace
            // gaps between tokens.
            if (isSameLineGap(source, index, index + 1)) {
                addSingleSpan(
                    source,
                    end,
                    next,
                    "\n" + source->indentOf(line),
                    out,
                    true
                );
            }
        }
    }
}
