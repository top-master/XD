// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./class-helpers.h"
#include "./code-helpers.h"

#include <QtCore/QByteArray>
#include <QtCore/QFile>
#include <QtCore/QList>

/*!
    Tells whether @a token can end the type in front of a declared name.
*/
bool endsType(Token token)
{
    // Matches identifiers, qualifiers, pointers, refs, and built-in types.
    switch (token) {
    case IDENTIFIER:
    case CONST:
    case RANGLE:
    case GTGT:
    case STAR:
    case AND:
    case AUTO:
    case CHAR:
    case WCHAR:
    case BOOL:
    case SHORT:
    case INT:
    case LONG:
    case SIGNED:
    case UNSIGNED:
    case FLOAT:
    case DOUBLE:
    case VOID:
        return true;
    default:
        return false;
    }
}

/*!
    Tells whether @a name is spelled the way a macro is: three or more
    upper-case letters, digits and underscores (a one- or two-letter name is
    more often a template parameter, such as `T`).
*/
bool isMacroName(const QByteArray & name)
{
    // Rejects short template parameter identifiers under three characters.
    if (name.size() < 3) {
        return false;
    }
    // Verifies every character is an uppercase ASCII letter, digit, or `_`.
    for (int i = 0; i < name.size(); ++i) {
        const char c = name.at(i);
        // Fails immediately on lowercase letters or punctuation inside `name`.
        if ( ! (c >= 'A'
                && c <= 'Z'
            )
            && ! (c >= '0'
                && c <= '9'
            )
            && c != '_'
        ) {
            return false;
        }
    }
    return true;
}

/*!
    Builds the indexes of the tokens that sit directly in the class body
    whose `{` is at @a brace of @a document, leaving out the
    bodies nested in it.
*/
QList<int > classBodyTokens(
        const FormatDocument *document,
        int brace)
{
    QList<int > tokens;
    const int close = document->match(brace);
    // Collects top-level class tokens and jumps across nested `{...}` spans.
    for (int i = brace + 1; i < close; ++i) {
        // Keeps nested `{` token index and skips past its balanced body.
        if (document->token(i) == LBRACE && document->match(i) > i) {
            tokens.append(i);
            i = document->match(i) - 1;
            continue;
        }
        tokens.append(i);
    }
    return tokens;
}

/*!
    Reads, from the head of the class body whose `{` is at @a brace of
    @a document, whether it is a template and the names of its base classes
    into @a members: each base's last name, without its namespace or class
    qualifiers and without its template arguments (`QHash` of
    `public QHash<K, V >`).
*/
static void readClassHead(
        const FormatDocument *document,
        int brace,
        FormatClassMembers *members)
{
    const int start = document->headStart(brace);
    int colon = -1;
    // Locates `template` prefix and the opening `:` of the base list.
    for (int k = start; k < brace; ++k) {
        const Token token = document->token(k);
        // Marks template classes and captures the inheritance separator `:`.
        if (token == TEMPLATE) {
            members->isTemplate = true;
        } else if (token == COLON && colon < 0) {
            // Records the first colon before `{` as the base-list starter.
            colon = k;
        }
    }
    // Exits immediately when the class declares no base classes.
    if (colon < 0) {
        return;
    }

    // Takes the name before each `,` or `<` at the head's own depth.
    int depth = 0;
    QByteArray last;
    // Extracts each base class short name across template arguments.
    for (int k = colon + 1; k <= brace; ++k) {
        const Token token = document->token(k);
        // Records unqualified identifier ahead of `<`, `,`, or `{` at depth 0.
        if (token == LANGLE) {
            // Commits the base identifier right before template `<` opens.
            if (depth == 0 && ! last.isEmpty()) {
                members->bases << last;
                last.clear();
            }
            ++depth;
        } else if (token == RANGLE) {
            // Decrements template argument nesting depth by one level.
            --depth;
        } else if (token == GTGT) {
            // Decrements template argument nesting depth by two on `>>`.
            depth -= 2;
        } else if (depth == 0 && token == IDENTIFIER) {
            // Tracks the rightmost identifier in the base specifier.
            last = document->lexem(k);
        } else if (depth == 0
            && (token == COMMA
                || token == LBRACE
            )
            && ! last.isEmpty()
        ) {
            // Commits the rightmost top-level base identifier at `,` or `{`.
            members->bases << last;
            last.clear();
        }
    }
}

/*!
    Lists the members of the class body whose `{` is at @a brace of
    @a document, named @a className, with its bases and whether it is a
    template (see FormatClassMembers).
*/
FormatClassMembers collectMembers(
        const FormatDocument *document,
        int brace,
        const QByteArray & className)
{
    FormatClassMembers members;
    readClassHead(document, brace, &members);
    const QList<int > tokens = classBodyTokens(document, brace);
    bool isStatic = false;
    bool skip = false;
    // Scans direct class tokens collecting member and static member names.
    for (int t = 0; t < tokens.size(); ++t) {
        const int i = tokens.at(t);
        const Token token = document->token(i);
        // Resets per-declaration state at semicolons, braces, and labels.
        if (token == SEMIC
            || token == RBRACE
            || (token == LBRACE
                && document->match(i) > i
            )
            || document->isAccessLabel(i)
        ) {
            isStatic = false;
            skip = false;
            continue;
        }
        // Records `static` linkage or flags nested type or
        // friend specs to skip.
        if (token == STATIC) {
            isStatic = true;
        } else if (token == TYPEDEF
            || token == USING
            || token == FRIEND
            || token == ENUM
            || token == CLASS
            || token == STRUCT
            || token == UNION
        ) {
            // Skips non-member declarations inside the class body.
            skip = true;
        }
        // Continues past skipped declarations and non-identifier tokens.
        if (skip || token != IDENTIFIER) {
            continue;
        }
        const QByteArray name = document->lexem(i);
        const Token after = document->token(i + 1);
        const bool declares = after == LPAREN
            || after == SEMIC
            || after == EQ
            || after == LBRACK
            || after == COLON
            || after == COMMA;
        // Ignores return-type names, ctors, dtors, macros, and non-members.
        if ( ! declares
            || name == className
            || isMacroName(name)
            || ! endsType(document->token(i - 1))
            || document->token(i - 1) == TILDE
        ) {
            continue;
        }
        // Routes declared identifier to static or instance member set.
        if (isStatic) {
            members.statics.insert(name);
        } else {
            // Inserts instance member or method name into `members.names`.
            members.names.insert(name);
        }
        // Skips parameter declaration names inside method parameter lists.
        if (after == LPAREN && document->match(i + 1) > 0) {
            // Steps over the parameters, whose names are no members.
            while (t + 1 < tokens.size()
                && tokens.at(t + 1) <= document->match(i + 1)
            ) {
                ++t;
            }
        }
    }
    return members;
}

/*!
    Tells whether the token at @a index of @a document sits in the arguments
    of a macro (a call whose name is spelled the way a macro is), up to the
    start of its statement; a macro may paste or quote the name, such as
    `SIGNAL(valueChanged(int))` or `QT_PREPEND_NAMESPACE(qHash)`.
*/
bool isMacroArgument(
        const FormatDocument *document,
        int index)
{
    // Walks backward skipping nested balanced groups to an enclosing `(`.
    for (int k = index - 1; k >= 0; --k) {
        const Token token = document->token(k);
        // Jumps backward over closed sibling parenthesized or indexed spans.
        if ((token == RPAREN
                || token == RBRACK
            )
            && document->match(k) >= 0
        ) {
            k = document->match(k);
            continue;
        }
        // Stops upon hitting enclosing statement or block delimiters.
        if (token == SEMIC || token == LBRACE || token == RBRACE) {
            return false;
        }
        // Accepts when the enclosing `(` is immediately named by a macro.
        if (token == LPAREN
            && k > 0
            && isMacroName(document->lexem(k - 1))
        ) {
            return true;
        }
    }
    return false;
}

/*!
    Finds the body of the class named @a className in @a document, and builds
    the index of its `{`, or -1 when the document defines no such class.
*/
int findClassBody(
        const FormatDocument *document,
        const QByteArray & className)
{
    // Searches all `ClassScope` braces for the class matching `className`.
    for (int i = 0; i < document->symbols().size(); ++i) {
        // Returns the opening brace token once `className` matches.
        if (document->token(i) == LBRACE
            && document->braceScope(i) == FormatDocument::ClassScope
            && classNameOf(document, i) == className
        ) {
            return i;
        }
    }
    return -1;
}

/*!
    Builds the index of the `{` of the innermost class body of @a document
    that holds the token at @a index, or -1 when none does.
*/
int enclosingClassBody(
        const FormatDocument *document,
        int index)
{
    int depth = 0;
    // Walks backward tracking brace nesting until hitting a `ClassScope` `{`.
    for (int k = index - 1; k >= 0; --k) {
        const Token token = document->token(k);
        // Tracks brace depth and checks depth-0 `{` for `ClassScope`.
        if (token == RBRACE) {
            ++depth;
        } else if (token == LBRACE) {
            // Pops nested brace depth or inspects enclosing scope kind.
            if (depth > 0) {
                --depth;
            } else if (document->braceScope(k) == FormatDocument::ClassScope) {
                // Returns the innermost enclosing class body opening brace.
                return k;
            }
        }
    }
    return -1;
}

/*!
    Builds the name of the class whose body's `{` is at @a brace of
    @a document, after any export macro (`class Q_CORE_EXPORT QFile`); empty
    for an unnamed class.
*/
QByteArray classNameOf(
        const FormatDocument *document,
        int brace)
{
    int templateDepth = 0;
    // Scans the class header ahead of `{` for `class` or `struct` and name.
    for (int k = document->headStart(brace); k + 1 < brace; ++k) {
        const Token token = document->token(k);
        // Skips template heads and picks the last identifier after `class`.
        if (token == LANGLE) {
            ++templateDepth;
        } else if (token == RANGLE) {
            // Decrements template depth by one on closing `>`.
            --templateDepth;
        } else if (token == GTGT) {
            // Decrements template depth by two on closing `>>`.
            templateDepth -= 2;
        } else if (templateDepth == 0
            && (token == CLASS
                || token == STRUCT
            )
            && document->token(k + 1) == IDENTIFIER
        ) {
            // Skips intermediate export macros to return the final identifier.
            int name = k + 1;
            // Advances past leading export macros to the rightmost class name.
            while (document->token(name + 1) == IDENTIFIER) {
                ++name;
            }
            return document->lexem(name);
        }
    }
    return QByteArray();
}

/*!
    Builds the offset where the line of the token at @a index of @a document
    ends, before its carriage return when it has one.
*/
int contentEndOf(
        const FormatDocument *document,
        int index)
{
    const int line = document->symbolEndLine(index);
    int end = document->lineEnd(line);
    // Strips a preceding `\r` on CRLF lines so callers see content end.
    if (end > document->lineStart(line)
        && document->text().at(end - 1) == '\r'
    ) {
        --end;
    }
    return end;
}

/*!
    Builds the index of the first token of the declaration whose body opens
    at @a body of @a document (after an access specifier and a template
    head, and the macros that lead it), and sets @a hasInline when it says
    `inline` or names a macro with `INLINE` in it (such as `Q_ALWAYS_INLINE`),
    @a exempt for a `friend` or `constexpr` one, which needs no keyword, and
    @a overrideToken to the index of an `override` or `Q_DECL_OVERRIDE`
    after its parameters.
*/
int functionDeclarationStart(
        const FormatDocument *document,
        int body,
        bool *hasInline,
        bool *exempt,
        int *overrideToken)
{
    int start = document->headStart(body);

    // Leaves a head that a directive cuts short: its start is not known.
    if (start > 0
        && document->isDirectiveLine(document->symbolLine(start - 1))
    ) {
        return -1;
    }
    // Steps over what leads the declaration, in any order, until nothing
    // more does: access specifiers, template heads, and macros.
    for (;;) {
        const int before = start;
        // Advances past access specifiers and `template <...>` clauses.
        for (;;) {
            const Token token = document->token(start);
            const bool isAccess = token == PUBLIC
                || token == PRIVATE
                || token == PROTECTED;
            int label = start + (isAccess ? 1 : 0);
            const Token kind = document->token(label);
            // Accounts for optional Qt `slots` or `signals` label keywords.
            if (kind == SLOTS
                || kind == SIGNALS
                || kind == Q_SLOTS_TOKEN
                || kind == Q_SIGNALS_TOKEN
            ) {
                ++label;
            }
            // Advances past `label:` or balanced `template<...>` heads.
            if (label > start && document->token(label) == COLON) {
                start = label + 1;
            } else if (token == TEMPLATE
                && document->token(start + 1) == LANGLE
            ) {
                // Balances template angle brackets until depth returns to zero.
                int depth = 0;
                // Advances `start` past the closing `>` or `>>` of `template`.
                for (++start; start < body; ++start) {
                    const Token inner = document->token(start);
                    depth += inner == LANGLE
                        ? 1 : (inner == RANGLE ? -1 : (inner == GTGT ? -2 : 0));
                    // Stops once the template argument list balances cleanly.
                    if (depth <= 0) {
                        break;
                    }
                }
                ++start;
            } else {
                // Exits inner prefix loop when neither label nor template sits.
                break;
            }
        }
        // Steps over the macros that lead the declaration (moc gives some of
        // them tokens of their own): one that expands to a template head, and a
        // statement-like macro call that ends its line (such as
        // `Q_DECLARE_FLAGS(...)`, which takes no `;`).
        while (start < body
            && isMacroName(document->lexem(start))
            && document->token(start + 1) != SCOPE
        ) {
            const QByteArray name = document->lexem(start);
            // Skips function-like header macros ending their own source line.
            if (document->token(start + 1) == LPAREN) {
                const int close = document->match(start + 1);
                // Stops if call is unmatched or continues inline on same line.
                if (close < 0
                    || close + 1 >= body
                    || document->symbolLine(close + 1)
                        == document->symbolLine(close)
                ) {
                    break;
                }
                start = close + 1;
                continue;
            }
            // Treats `INLINE` spelling inside leading macro names as inline.
            if (name.contains("INLINE")) {
                *hasInline = true;
            }
            ++start;
        }
        // Stops iterating once neither prefixes nor macros advance `start`.
        if (start == before) {
            break;
        }
    }
    int parameters = -1;
    // Scans declaration head from `start` to `(` tracking inline and friend.
    for (int i = start; i < body; ++i) {
        const Token token = document->token(i);
        // Stops at the opening parameter parenthesis `(` of the method.
        if (token == LPAREN) {
            parameters = i;
            break;
        }
        const QByteArray name = token == IDENTIFIER ? document->lexem(i)
                                                    : QByteArray();
        // Marks explicit `inline` keyword or `INLINE` macro attributes.
        if (token == INLINE || name.contains("INLINE")) {
            *hasInline = true;
        }
        // Exempts `friend` and `constexpr` declarations from inline rules.
        if (token == FRIEND
            || name == "constexpr"
            || name == "Q_DECL_CONSTEXPR"
            || name == "Q_DECL_RELAXED_CONSTEXPR"
        ) {
            *exempt = true;
        }
    }

    // Looks for `override` between the parameters and the body.
    const int close = parameters >= 0 ? document->match(parameters) : -1;
    // Records any trailing `override` or `Q_DECL_OVERRIDE` specifier token.
    for (int i = close + 1; close > 0 && i < body; ++i) {
        const QByteArray name = document->lexem(i);
        // Stores the specifier token index when matching override keywords.
        if (name == "override" || name == "Q_DECL_OVERRIDE") {
            *overrideToken = i;
        }
    }
    return start < body ? start : -1;
}

/*!
    Tells whether the lambda capture list that the `[` at @a bracket of
    @a document opens captures `this`: it names `this` or `*this`, or it
    starts with the default capture `=` or `&`.
*/
static bool capturesThis(
        const FormatDocument *document,
        int bracket)
{
    const int close = document->match(bracket);
    const Token first = document->token(bracket + 1);
    // Recognizes default `[=]`, `[&]`, and `[&, ...]` captures immediately.
    if (first == EQ
        || (first == AND
            && (bracket + 2 == close
                || document->token(bracket + 2) == COMMA
            )
        )
    ) {
        return true;
    }
    // Scans explicit capture items inside `[...]` looking for `this`/`*this`.
    for (int k = bracket + 1; k < close; ++k) {
        // Skips capture tokens other than explicit `this`.
        if (document->token(k) != THIS) {
            continue;
        }
        const int start = document->token(k - 1) == STAR ? k - 1 : k;
        const Token before = document->token(start - 1);
        // Accepts `this` or `*this` standing directly after `[` or `,`.
        if (before == LBRACK || before == COMMA) {
            return true;
        }
    }
    return false;
}


/*!
    Tells whether a token is inside a lambda that does not capture `this`.
*/
bool insideUncapturedLambda(
        const FormatDocument *document,
        int body,
        int index)
{
    // Scans forward from `body` checking lambda bodies wrapping `index`.
    for (int token = body + 1; token < index; ++token) {
        const int lambda = lambdaBody(document, token);
        // Inspects the body range whenever a lambda omits `this` capture.
        if (lambda >= 0 && ! capturesThis(document, token)) {
            const int close = document->match(lambda);
            // Returns true if `index` lies inside the uncaptured lambda body.
            if (close >= index) {
                return true;
            }
            // Jumps past disjoint earlier lambdas to avoid re-scanning them.
            if (close > token) {
                token = close;
            }
        }
    }
    return false;
}

/*!
    Builds the names that the tokens from @a from up to @a to of @a document
    declare: a name right after a type, followed by what may end a
    declaration (`;`, `=`, `,`, `)`, `(`, `[`, or a range-for's `:`), and
    the names that declaration lists after commas.
*/
QSet<QByteArray > declaredLocalNames(
        const FormatDocument *document,
        int from,
        int to)
{
    QSet<QByteArray > names;
    // Scans `from..to` collecting typed local or parameter identifiers.
    for (int i = from; i < to; ++i) {
        // Requires an identifier immediately preceded by a type-ending token.
        if (document->token(i) != IDENTIFIER
            || ! endsType(document->token(i - 1))
        ) {
            continue;
        }
        const Token before = document->token(i - 2);
        // Rejects member accesses like `obj.field` where `field` follows `.`.
        if (document->token(i - 1) == IDENTIFIER
            && (before == DOT
                || before == ARROW
            )
        ) {
            continue;
        }
        const Token after = document->token(i + 1);
        // Requires declarator punctuation directly after the candidate name.
        if (after != SEMIC
            && after != EQ
            && after != COMMA
            && after != RPAREN
            && after != LPAREN
            && after != LBRACK
            && after != COLON
        ) {
            continue;
        }
        names.insert(document->lexem(i));

        // Takes the names the same declaration lists after commas, such as
        // `m` and `d` of `int y, m, d;`.
        for (int k = i + 1; k < to; ++k) {
            const Token token = document->token(k);
            // Skips over parenthesized initializers, subscripts, or braces.
            if (token == LPAREN || token == LBRACK || token == LBRACE) {
                k = qMax(k, document->match(k));
                continue;
            }
            // Stops collecting sibling names when reaching `;`, `)`, or `}`.
            if (token == SEMIC || token == RPAREN || token == RBRACE) {
                break;
            }
            // Ignores non-comma tokens between declarator separators.
            if (token != COMMA) {
                continue;
            }
            int name = k + 1;
            // Steps past pointer `*` and reference `&` declarator prefixes.
            while (document->token(name) == STAR
                || document->token(name) == AND
            ) {
                ++name;
            }
            // Inserts the trailing declared identifier if one follows `,`.
            if (document->token(name) == IDENTIFIER) {
                names.insert(document->lexem(name));
            }
        }
    }
    return names;
}
