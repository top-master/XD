// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./code-helpers.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>

namespace {

/// Lists the types whose constructor call cannot be copied, but is built.
const char *const uncopyableTypes[] = {
    "QFile",
    "QSaveFile",
    "QScopedPointer",
    "QMutexLocker",
    "QReadLocker",
    "QWriteLocker",
    "QDirIterator",
    "QTextStream",
    "QDataStream",
    "QProcess",
    "QSettings",
    "QEventLoop",
    "QFileInfo",
    "QDir",
    "QRegularExpression",
    "QRegExp"
};

} // namespace

/*!
    Tells whether @a token can end a type's name before a `&` or a `>`: a
    name, a built-in type, a qualifier, or a template's closing bracket.
*/
bool isTypeEnd(Token token)
{
    // Checks names, qualifiers, template closers, pointers, and built-in types.
    switch (token) {
    case IDENTIFIER:
    case CONST:
    case VOLATILE:
    case RANGLE:
    case GTGT:
    case STAR:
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
    Tells whether @a token is a built-in type's keyword.
*/
bool isBuiltinType(Token token)
{
    return token == CHAR
        || token == WCHAR
        || token == BOOL
        || token == SHORT
        || token == INT
        || token == LONG
        || token == SIGNED
        || token == UNSIGNED
        || token == FLOAT
        || token == DOUBLE
        || token == VOID;
}

/*!
    Tells whether the gap between the tokens at @a before and @a after of
    @a document holds only spaces, tabs, and unprotected inline comments.
*/
bool isSameLineGap(
        const FormatDocument *document,
        int before,
        int after)
{
    return document->isCodeWhitespace(
        document->symbolEnd(before),
        document->symbols().at(after).from,
        false
    );
}

/*!
    Builds the offset where the 1-based @a line of @a document ends, before
    its carriage return when it has one.
*/
int contentEnd(
        const FormatDocument *document,
        int line)
{
    int end = document->lineEnd(line);
    // Strips the trailing CR from a CRLF line ending.
    if (end > document->lineStart(line)
        && document->text().at(end - 1) == '\r'
    ) {
        --end;
    }
    return end;
}

/*!
    Builds the index of the semicolon that ends the statement starting at the
    token @a index of @a document, stepping over bracket groups, or -1 when a
    brace or the end of the code comes first.
*/
int statementEnd(
        const FormatDocument *document,
        int index)
{
    // Scans forward from `index` until `;` or an enclosing block delimiter.
    const int symbolsCount = document->symbols().size();
    for (int i = index; i < symbolsCount; ++i) {
        const Token token = document->token(i);
        // Returns as soon as the top-level `;` terminator appears.
        if (token == SEMIC) {
            return i;
        }
        // Jumps past balanced `(...)` and `[...]` sub-expressions.
        if (token == LPAREN || token == LBRACK) {
            // Stops with -1 when the opening delimiter has no match.
            if (document->match(i) < 0) {
                return -1;
            }
            i = document->match(i);
            continue;
        }
        // Aborts on unmatched closers or brace boundaries.
        if (token == LBRACE
            || token == RBRACE
            || token == RPAREN
            || token == RBRACK
        ) {
            return -1;
        }
    }
    return -1;
}

/*!
    Builds the index of the `{` that opens the body of the lambda whose
    capture list the `[` at @a bracket of @a document opens, or -1 when that
    `[` opens no lambda: a lambda's `[` stands where an expression starts,
    and its parameters and specifiers, if any, come before its body.

    ```
    // Before:
    auto fn = [x](int y) mutable { return x + y; };
    // Returns index of `{`, skipping `[x]` and `(int y) mutable`.
    ```
*/
int lambdaBody(
        const FormatDocument *document,
        int bracket)
{
    // Rejects tokens other than a matched `[`.
    if (document->token(bracket) != LBRACK
        || document->match(bracket) < 0
    ) {
        return -1;
    }
    const Token before = document->token(bracket - 1);
    // Requires an expression-start delimiter before the capture `[`.
    if (before != EQ
        && before != LPAREN
        && before != COMMA
        && before != RETURN
        && before != LBRACE
        && before != SEMIC
    ) {
        return -1;
    }
    int body = document->match(bracket) + 1;
    // Steps over the optional lambda parameter list after `[...]`.
    if (document->token(body) == LPAREN && document->match(body) >= 0) {
        body = document->match(body) + 1;
    }
    // Skips trailing specifiers such as `mutable` or return type to `{`.
    const int symbolsCount = document->symbols().size();
    while (body < symbolsCount
        && document->token(body) != LBRACE
        && document->token(body) != SEMIC
        && document->token(body) != RPAREN
    ) {
        ++body;
    }
    // Ensures the scan landed on a matched `{` body delimiter.
    if (document->token(body) != LBRACE || document->match(body) < 0) {
        return -1;
    }
    return body;
}

/*!
    Tells whether @a token is a binary operator that may lead a continuation
    line of an expression.
*/
bool isLeadingOperator(Token token)
{
    return token == ANDAND
        || token == OROR
        || token == LTLT
        || token == PLUS
        || token == MINUS
        || token == OR
        || token == HAT
        || token == QUESTION
        || token == STAR
        || token == SLASH
        || token == PERCENT
        || token == EQEQ
        || token == NE;
}

bool isLogicalOperator(Token token)
{
    return token == ANDAND || token == OROR;
}

bool isLogicalOperator(Token token, FormatLanguage::Id language)
{
    if (language == FormatLanguage::Qmake) {
        const Token logicAnd = COLON;
        const Token logicOr = OR;
        return token == logicAnd || token == logicOr;
    }
    return isLogicalOperator(token);
}

bool isClosingBracket(Token token)
{
    return token == RPAREN || token == RBRACK || token == RBRACE;
}

bool isControlKeyword(Token token)
{
    return token == IF || token == WHILE || token == FOR || token == SWITCH;
}

/*!
    Tells whether @a token assigns a value, including a compound assignment.
*/
bool isAssignmentOperator(Token token)
{
    return token == EQ
        || token == PLUS_EQ
        || token == MINUS_EQ
        || token == STAR_EQ
        || token == SLASH_EQ
        || token == PERCENT_EQ
        || token == AND_EQ
        || token == OR_EQ
        || token == HAT_EQ
        || token == LTLT_EQ
        || token == GTGT_EQ;
}

/*!
    Tells whether @a token ends an operand, hence an operator right after it
    is a binary one (not a unary minus, say).
*/
bool isOperandEnd(Token token)
{
    return token == IDENTIFIER
        || token == INTEGER_LITERAL
        || token == FLOATING_LITERAL
        || token == CHARACTER_LITERAL
        || token == STRING_LITERAL
        || token == BOOLEAN_LITERAL
        || token == RPAREN
        || token == RBRACK
        || token == THIS;
}

/*!
    Tells whether @p token reaches a member: a `.` or a `->`.
*/
bool isMemberAccess(Token token)
{
    return token == DOT || token == ARROW;
}

/*!
    Builds how tightly the binary operator @a token binds its operands, as
    C++ ranks it: 1 for `||`, up to 10 for `*`, `/` and `%`; 0 for a token
    that is no operator a chain or a continuation line breaks at.

    ```
    // Loosest break wins in mixed relational and additive chains:
    //   `a + b <= c` -> rank(`+`) = 9, rank(`<=`) = 7 -> splits at `<=`.
    ```
*/
int operatorPrecedence(Token token)
{
    // Maps each breakable binary operator token to its C++ precedence level.
    switch (token) {
    case OROR:
        return 1;
    case ANDAND:
        return 2;
    case OR:
        return 3;
    case HAT:
        return 4;
    case AND:
        return 5;
    case EQEQ:
    case NE:
        return 6;
    case LE:
    case GE:
        return 7;
    case LTLT:
    case GTGT:
        return 8;
    case PLUS:
    case MINUS:
        return 9;
    case STAR:
    case SLASH:
    case PERCENT:
        return 10;
    default:
        return 0;
    }
}

/*!
    Builds the width of @a text in characters.
*/
int textWidth(
        const char *data,
        int size)
{
    int width = 0;
    const char *cur = data;
    const char *end = data + size;
    // Counts the ASCII bytes directly, which code text holds most of.
    while (cur < end && static_cast<unsigned char >(*cur) < 0x80) {
        ++cur;
        ++width;
    }
    // Counts each later character once per lead byte, and a character past the
    // basic plane as the two UTF-16 units that it takes.
    for (; cur < end; ++cur) {
        const unsigned char byte = static_cast<unsigned char >(*cur);
        // Skips the continuation bytes that a longer character holds.
        if ((byte & 0xC0) != 0x80) {
            width += byte >= 0xF0 ? 2 : 1;
        }
    }
    return width;
}

/*!
    Builds the width of @a text in the characters it shows.
*/
int textWidth(const QByteArray & text)
{
    return textWidth(text.constData(), text.size());
}

/*!
    Tells whether the `&` at @a ampersand of @a document declares a name: the
    type before it holds `const` or a template, or it starts a statement, or
    it is a parameter of a function's declaration or definition (a list whose
    name follows a type, or a constructor's own class name).

    ```
    // Before (reference declaration, needs `Type & name`):
    void setName(const QString &name);

    // Non-declaration bitwise `&`, stays binary:
    int masked = flags & mask;
    ```
*/
bool isReferenceDeclaration(
        const FormatDocument *document,
        int ampersand)
{
    // Walks back over the type's tokens.
    int start = ampersand - 1;
    bool hasQualifier = false;
    // Scans backwards through qualifiers, template brackets, and pointers.
    while (start >= 0) {
        const Token token = document->token(start);
        // Records qualifiers and built-in types that never precede bitwise `&`.
        if (token == CONST
            || token == VOLATILE
            || token == RANGLE
            || token == GTGT
            || isBuiltinType(token)
        ) {
            hasQualifier = true;
        }
        // Steps past a closing template argument list to the
        // base template name.
        if (token == RANGLE || token == GTGT) {
            // Steps back to the template's `<`.
            int depth = 0;
            // Tracks nested `<` and `>` delimiters while scanning backward.
            for (; start >= 0; --start) {
                const Token inner = document->token(start);
                depth += inner == RANGLE
                    ? 1 : (inner == GTGT ? 2 : (inner == LANGLE ? -1 : 0));
                // Stops once the matching opening `<` balances `depth`.
                if (depth <= 0) {
                    break;
                }
            }
            --start;
            continue;
        }
        // Continues backward across identifiers, scopes,
        // pointers, and qualifiers.
        if (token == IDENTIFIER
            || token == SCOPE
            || token == CONST
            || token == VOLATILE
            || token == STAR
            || isBuiltinType(token)
        ) {
            --start;
            continue;
        }
        break;
    }
    // Accepts immediately when any explicit type qualifier was seen.
    if (hasQualifier) {
        return true;
    }
    const Token before = start >= 0 ? document->token(start) : SEMIC;
    // Treats a statement-leading `Type & name = ...` as a declaration.
    if (before == SEMIC || before == LBRACE || before == RBRACE) {
        return document->token(ampersand + 2) == EQ;
    }
    // Rejects uses not inside a parenthesized or comma-separated list.
    if (before != LPAREN && before != COMMA) {
        return false;
    }

    // Finds the parameter list's `(`, then what it follows.
    int paren = start;
    // Walks backward across nested brackets to the enclosing `(` opener.
    while (paren >= 0 && document->token(paren) != LPAREN) {
        const Token token = document->token(paren);
        // Jumps to the matching opener for inner paren or index groups.
        if (token == RPAREN || token == RBRACK) {
            paren = document->match(paren);
            // Fails when a nested group has no matching opening token.
            if (paren < 0) {
                return false;
            }
        } else if (token == SEMIC || token == LBRACE || token == RBRACE) {
            // Stops with false when a statement or block boundary comes first.
            return false;
        }
        --paren;
    }
    // Ensures a valid matched `(` preceded by a token exists.
    if (paren < 1 || document->match(paren) < 0) {
        return false;
    }
    // Treats range-for declarations such as `for (Item & item : list)` as refs.
    if (document->token(paren - 1) == FOR) {
        return true;
    }
    // Requires a named declarator before the opening `(`.
    if (document->token(paren - 1) != IDENTIFIER) {
        return false;
    }
    int name = paren - 1;
    // Walks back over qualified `Ns::Class::method` segments to the root name.
    while (name >= 2
        && document->token(name - 1) == SCOPE
        && document->token(name - 2) == IDENTIFIER
    ) {
        name -= 2;
    }
    const Token typeEnd = document->token(name - 1);
    // Recognizes function parameter lists preceded by a return type or `~`.
    if (isTypeEnd(typeEnd) || typeEnd == AND || typeEnd == TILDE) {
        return true;
    }

    // Takes a constructor: its name repeats its class, or it sits in the class.
    if (name < paren - 1) {
        return document->lexem(paren - 1) == document->lexem(paren - 3);
    }
    return (typeEnd == SEMIC || typeEnd == LBRACE || typeEnd == RBRACE || typeEnd == COLON || typeEnd == EXPLICIT || typeEnd == INLINE)
        && document->scopeOf(paren) == FormatDocument::ClassScope;
}

/*!
    Tells whether the `static` at @a index of @a document declares a
    variable: its type is followed by a name and then by a `;`, `=`, `[`,
    `{` or `(` (which may start the variable's initializer).
*/
bool isStaticVariable(
        const FormatDocument *document,
        int index)
{
    int depth = 0;
    // Scans after `static` over a possibly templated type until the declarator.
    const int symbolsCount = document->symbols().size();
    for (int k = index + 1; k + 1 < symbolsCount; ++k) {
        const Token token = document->token(k);
        // Tracks template nesting depth across `<`, `>`, and `>>` tokens.
        if (token == LANGLE) {
            ++depth;
        } else if (token == RANGLE || token == GTGT) {
            // Decrements template depth by two for `>>` or one for `>`.
            depth -= token == GTGT ? 2 : 1;
        } else if (depth <= 0 && token == IDENTIFIER) {
            // Checks whether this outer identifier precedes a
            // declarator boundary.
            const Token next = document->token(k + 1);
            // Accepts `static Type var;` and initialized declarations.
            if (k > index + 1
                && (next == SEMIC
                    || next == EQ
                    || next == LBRACK
                    || next == LBRACE
                    || next == LPAREN
                )
            ) {
                return true;
            }
        } else if (depth <= 0
            && token != SCOPE
            && token != STAR
            && token != AND
            && token != CONST
            && token != VOLATILE
            && ! isBuiltinType(token)
        ) {
            // Rejects non-type tokens such as `inline` methods or class heads.
            return false;
        }
    }
    return false;
}

/*!
    Reports a dereferenced call result and a direct-initialized local in the
    statement that starts at the token @a start of @a document.

    ```
    // Reported:
    *buf.reserveFront(1) = c;
    MyType value(other.takeValue());

    // Expected:
    char *writePtr = buf.reserveFront(1);
    *writePtr = c;
    MyType value = qMove(other.takeValue());
    ```
*/
void reportStatementShapes(
        FormatDocument *document,
        int start)
{
    const FormatDocument::Scope scope = document->scopeOf(start);
    // Ignores declarations and file-scope tokens outside function bodies.
    if (scope != FormatDocument::FunctionScope
        && scope != FormatDocument::BlockScope
    ) {
        return;
    }

    // Finds `*<chain>(...) =`.
    if (document->token(start) == STAR) {
        int k = start + 1;
        // Advances across member-access chain segments `obj.sub->call`.
        while (document->token(k) == IDENTIFIER
            && (document->token(k + 1) == DOT
                || document->token(k + 1) == ARROW
            )
        ) {
            k += 2;
        }
        // Verifies the chain ends in a matched call `( ... )`.
        if (document->token(k) == IDENTIFIER
            && document->token(k + 1) == LPAREN
            && document->match(k + 1) > 0
        ) {
            const Token after = document->token(
                document->match(k + 1) + 1
            );
            // Reports assignment directly through the dereferenced call result.
            if (after == EQ
                || after == PLUS_EQ
                || after == MINUS_EQ
                || after == OR_EQ
                || after == AND_EQ
            ) {
                document->report(
                    document->symbols().at(start).from,
                    "code-shape",
                    QString(QLL("store the returned pointer in a named local, "
                        "then dereference that"))
                );
            }
        }
        return;
    }

    // Finds `<Type> <name>(<call>);`.
    int k = start;
    // Skips an optional leading `const` qualifier on the local declaration.
    if (document->token(k) == CONST) {
        ++k;
    }
    // Requires a type identifier next to continue parsing `<Type> <name>(...)`.
    if (document->token(k) != IDENTIFIER) {
        return;
    }
    ++k;
    // Consumes namespace and nested-class `::Ident` segments in the type name.
    while (document->token(k) == SCOPE
        && document->token(k + 1) == IDENTIFIER
    ) {
        k += 2;
    }
    // Steps past any template argument list on the local's type.
    if (document->token(k) == LANGLE) {
        int depth = 0;
        // Scans until template angle brackets balance or a delimiter ends it.
        const int symbolsCount = document->symbols().size();
        for (; k < symbolsCount; ++k) {
            const Token token = document->token(k);
            depth += token == LANGLE
                ? 1 : (token == RANGLE ? -1 : (token == GTGT ? -2 : 0));
            // Breaks once the template closes or hits `(` or `;`.
            if (depth <= 0 || token == SEMIC || token == LPAREN) {
                break;
            }
        }
        // Aborts when the `<` never closed.
        if (depth > 0) {
            return;
        }
        ++k;
    }
    // Ensures the declaration has `<name>(` after the type.
    if (document->token(k) != IDENTIFIER
        || document->token(k + 1) != LPAREN
    ) {
        return;
    }
    const int close = document->match(k + 1);
    // Requires the constructor-style initializer to form the whole statement.
    if (close < 0 || document->token(close + 1) != SEMIC) {
        return;
    }
    // Takes one argument that is a member call, such as `server->url(x)`,
    // and leaves out the types that cannot be copied, and the ones built
    // from a path or a pattern.
    const QByteArray type = document->lexem(document->token(start) == CONST
        ? start + 1 : start);
    // Excludes non-copyable RAII Qt classes that require direct construction.
    for (size_t u = 0;
        u < sizeof(uncopyableTypes) / sizeof(uncopyableTypes[0]);
        ++u
    ) {
        // Returns without warning when `type` matches an uncopyable class.
        if (type == uncopyableTypes[u]) {
            return;
        }
    }
    const int last = close - 1;
    // Checks that the single argument ends with a matched call `)`.
    if (document->token(last) != RPAREN || document->match(last) < k + 2) {
        return;
    }
    bool isMemberCall = false;
    // Scans the initializer up to the trailing call `(` for commas or `.`/`->`.
    for (int i = k + 2; i < document->match(last); ++i) {
        const Token token = document->token(i);
        // Stops if top-level commas indicate multiple constructor arguments.
        if (token == COMMA) {
            return;
        }
        // Jumps past nested parentheses to skip inner argument commas.
        if (token == LPAREN) {
            i = qMax(i, document->match(i));
            continue;
        }
        isMemberCall = isMemberCall || token == DOT || token == ARROW;
    }
    // Reports direct-init from a member call where copy-init applies.
    if (isMemberCall
        && document->token(document->match(last) - 1) == IDENTIFIER
    ) {
        document->report(
            document->symbols().at(start).from,
            "code-shape",
            QString(QLL("when the call returns the local's type, copy-initialize "
                "it: <Type> %1 = qMove(...);"))
                .arg(QString::fromLatin1(document->lexem(k)))
        );
    }
}

/*!
    Reports an inline body of more than 5 lines: a function body in a class
    body, or one whose head says `inline` or `Q_ALWAYS_INLINE`; @a brace is
    the body's `{` in @a document.
*/
void reportLongInlineBody(
        FormatDocument *document,
        int brace)
{
    bool isInline = document->scopeOf(brace) == FormatDocument::ClassScope;
    // Scans the function head for explicit `inline` or `Q_ALWAYS_INLINE`.
    for (int i = document->headStart(brace); i < brace && ! isInline; ++i) {
        isInline = document->token(i) == INLINE
            || (document->token(i) == IDENTIFIER
                && document->lexem(i) == "Q_ALWAYS_INLINE"
            );
    }
    const int close = document->match(brace);
    // Skips non-inline bodies and unmatched braces.
    if ( ! isInline || close < 0) {
        return;
    }
    int lines = 0;
    // Counts non-empty code lines strictly between `{` and `}`.
    for (int line = document->symbolLine(brace) + 1; line < document->symbolLine(close); ++line) {
        // Increments only when the line contains at least one
        // non-comment symbol.
        if (document->firstSymbolOfLine(line) >= 0) {
            ++lines;
        }
    }
    // Reports inline bodies exceeding the 5-line cap.
    if (lines > 5) {
        document->report(
            document->symbols().at(brace).from,
            "code-shape",
            QString(QLL("define the function in its source file: the inline "
                "body has %1 lines (at most 5)")).arg(lines)
        );
    }
}
