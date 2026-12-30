// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./format-lexer.h"

namespace {

inline bool isAsciiSpace(char c)
{
    return c == ' ' || c == '\t';
}

inline bool isIdentStart(char c)
{
    return (c >= 'a' && c <= 'z')
        || (c >= 'A'
            && c <= 'Z'
        )
        || c == '_'
        || c == '$'
        || static_cast<unsigned char >(c) >= 0x80;
}

inline bool isIdentChar(char c)
{
    return isIdentStart(c) || (c >= '0' && c <= '9');
}

inline bool isDigitChar(char c)
{
    return c >= '0' && c <= '9';
}

inline bool isHexChar(char c)
{
    return (c >= '0' && c <= '9')
        || (c >= 'a'
            && c <= 'f'
        )
        || (c >= 'A'
            && c <= 'F'
        );
}

inline bool matchKeywordLiteral(
        const char *text,
        int len,
        const char *literal,
        int literalLen)
{
    return len == literalLen && qstrncmp(text, literal, uint(len)) == 0;
}

#define FORMAT_KW(lit, tok) \
    if (matchKeywordLiteral(text, len, lit, int(sizeof(lit) - 1))) return tok;

Token lookupCppKeyword(
        const char *text,
        int len)
{
    // Rejects empty identifier slices before indexing `text[0]`.
    if (len <= 0) {
        return IDENTIFIER;
    }
    // Branches on first byte to match Qt macros and C++ keywords quickly.
    switch (text[0]) {
    case 'Q':
        FORMAT_KW("Q_OBJECT", Q_OBJECT_TOKEN)
        FORMAT_KW("Q_REMOTE", Q_REMOTE_TOKEN)
        FORMAT_KW("Q_GADGET", Q_GADGET_TOKEN)
        FORMAT_KW("Q_DEFAULT", Q_DEFAULT_TOKEN)
        FORMAT_KW("Q_REMOTE_INCLUDE", Q_REMOTE_INCLUDE_TOKEN)
        FORMAT_KW("Q_REMOTE_FORWARD", Q_REMOTE_FORWARD_TOKEN)
        FORMAT_KW("Q_PROPERTY", Q_PROPERTY_TOKEN)
        FORMAT_KW("Q_PLUGIN_METADATA", Q_PLUGIN_METADATA_TOKEN)
        FORMAT_KW("Q_ENUMS", Q_ENUMS_TOKEN)
        FORMAT_KW("Q_ENUM", Q_ENUM_TOKEN)
        FORMAT_KW("Q_FLAGS", Q_FLAGS_TOKEN)
        FORMAT_KW("Q_FLAG", Q_FLAG_TOKEN)
        FORMAT_KW("Q_DECLARE_FLAGS", Q_DECLARE_FLAGS_TOKEN)
        FORMAT_KW("Q_DECLARE_INTERFACE", Q_DECLARE_INTERFACE_TOKEN)
        FORMAT_KW("Q_DECLARE_METATYPE", Q_DECLARE_METATYPE_TOKEN)
        FORMAT_KW(
            "Q_DECLARE_EXTENSION_INTERFACE",
            Q_DECLARE_INTERFACE_TOKEN
        )
        FORMAT_KW("Q_SETS", Q_FLAGS_TOKEN)
        FORMAT_KW("Q_CLASSINFO", Q_CLASSINFO_TOKEN)
        FORMAT_KW("Q_INTERFACES", Q_INTERFACES_TOKEN)
        FORMAT_KW("Q_SIGNALS", Q_SIGNALS_TOKEN)
        FORMAT_KW("Q_SLOTS", Q_SLOTS_TOKEN)
        FORMAT_KW("Q_PRIVATE_SLOT", Q_PRIVATE_SLOT_TOKEN)
        FORMAT_KW("QT_MOC_COMPAT", Q_MOC_COMPAT_TOKEN)
        FORMAT_KW("Q_INVOKABLE", Q_INVOKABLE_TOKEN)
        FORMAT_KW("Q_SIGNAL", Q_SIGNAL_TOKEN)
        FORMAT_KW("Q_SLOT", Q_SLOT_TOKEN)
        FORMAT_KW("Q_SCRIPTABLE", Q_SCRIPTABLE_TOKEN)
        FORMAT_KW("Q_PRIVATE_PROPERTY", Q_PRIVATE_PROPERTY_TOKEN)
        FORMAT_KW("Q_REVISION", Q_REVISION_TOKEN)
        break;
    case 'a':
        FORMAT_KW("auto", AUTO)
        FORMAT_KW("asm", ASM)
        break;
    case 'b':
        FORMAT_KW("bool", BOOL)
        FORMAT_KW("break", BREAK)
        FORMAT_KW("bitand", AND)
        FORMAT_KW("bitor", OR)
        break;
    case 'c':
        FORMAT_KW("const", CONST)
        FORMAT_KW("class", CLASS)
        FORMAT_KW("case", CASE)
        FORMAT_KW("catch", CATCH)
        FORMAT_KW("char", CHAR)
        FORMAT_KW("compl", TILDE)
        FORMAT_KW("const_cast", CONST_CAST)
        FORMAT_KW("continue", CONTINUE)
        break;
    case 'd':
        FORMAT_KW("double", DOUBLE)
        FORMAT_KW("default", DEFAULT)
        FORMAT_KW("delete", DELETE)
        FORMAT_KW("do", DO)
        FORMAT_KW("dynamic_cast", DYNAMIC_CAST)
        break;
    case 'e':
        FORMAT_KW("else", ELSE)
        FORMAT_KW("enum", ENUM)
        FORMAT_KW("explicit", EXPLICIT)
        FORMAT_KW("export", EXPORT)
        FORMAT_KW("extern", EXTERN)
        break;
    case 'f':
        FORMAT_KW("float", FLOAT)
        FORMAT_KW("for", FOR)
        FORMAT_KW("friend", FRIEND)
        break;
    case 'g':
        FORMAT_KW("goto", GOTO)
        break;
    case 'i':
        FORMAT_KW("if", IF)
        FORMAT_KW("inline", INLINE)
        FORMAT_KW("int", INT)
        break;
    case 'l':
        FORMAT_KW("long", LONG)
        break;
    case 'm':
        FORMAT_KW("mutable", MUTABLE)
        break;
    case 'n':
        FORMAT_KW("namespace", NAMESPACE)
        FORMAT_KW("new", NEW)
        FORMAT_KW("not", NOT)
        FORMAT_KW("not_eq", NE)
        break;
    case 'o':
        FORMAT_KW("operator", OPERATOR)
        break;
    case 'p':
        FORMAT_KW("private", PRIVATE)
        FORMAT_KW("protected", PROTECTED)
        FORMAT_KW("public", PUBLIC)
        break;
    case 'r':
        FORMAT_KW("register", REGISTER)
        FORMAT_KW("reinterpret_cast", REINTERPRET_CAST)
        FORMAT_KW("return", RETURN)
        break;
    case 's':
        FORMAT_KW("short", SHORT)
        FORMAT_KW("signals", SIGNALS)
        FORMAT_KW("signed", SIGNED)
        FORMAT_KW("sizeof", SIZEOF)
        FORMAT_KW("slots", SLOTS)
        FORMAT_KW("static", STATIC)
        FORMAT_KW("static_cast", STATIC_CAST)
        FORMAT_KW("struct", STRUCT)
        FORMAT_KW("switch", SWITCH)
        break;
    case 't':
        FORMAT_KW("template", TEMPLATE)
        FORMAT_KW("this", THIS)
        FORMAT_KW("throw", THROW)
        FORMAT_KW("try", TRY)
        FORMAT_KW("typedef", TYPEDEF)
        FORMAT_KW("typeid", TYPEID)
        break;
    case 'u':
        FORMAT_KW("union", UNION)
        FORMAT_KW("unsigned", UNSIGNED)
        FORMAT_KW("using", USING)
        break;
    case 'v':
        FORMAT_KW("virtual", VIRTUAL)
        FORMAT_KW("void", VOID)
        FORMAT_KW("volatile", VOLATILE)
        break;
    case 'w':
        FORMAT_KW("wchar", WCHAR)
        FORMAT_KW("while", WHILE)
        break;
    default:
        break;
    }
    return IDENTIFIER;
}

Token lookupDirectiveKeyword(
        const char *text,
        int len)
{
    FORMAT_KW("define", PP_DEFINE)
    FORMAT_KW("elif", PP_ELIF)
    FORMAT_KW("else", PP_ELSE)
    FORMAT_KW("endif", PP_ENDIF)
    FORMAT_KW("if", PP_IF)
    FORMAT_KW("ifdef", PP_IFDEF)
    FORMAT_KW("ifndef", PP_IFNDEF)
    FORMAT_KW("import", PP_INCLUDE)
    FORMAT_KW("include", PP_INCLUDE)
    FORMAT_KW("undef", PP_UNDEF)
    return NOTOKEN;
}

#undef FORMAT_KW

const char *scanLineEnding(
        const char *cur,
        const char *end)
{
    // Consumes `\r` and optional paired `\n` for CRLF line endings.
    if (cur < end && *cur == '\r') {
        ++cur;
        // Advances over paired `\n` following `\r`.
        if (cur < end && *cur == '\n') {
            ++cur;
        }
        return cur;
    }
    // Consumes single `\n` line endings.
    if (cur < end && *cur == '\n') {
        return cur + 1;
    }
    return cur;
}

const char *scanQuotedString(
        const char *cur,
        const char *end,
        char quote)
{
    // Steps past the opening `"` or `'` quote character.
    if (cur < end && *cur == quote) {
        ++cur;
    }
    // Advances until the matching closing quote while honoring escapes.
    while (cur < end) {
        const char ch = *cur;

        // Stops immediately after the unescaped closing quote.
        if (ch == quote) {
            return cur + 1;
        }
        // Skips escaped byte or CRLF continuation inside quoted literals.
        if (ch == '\\') {
            ++cur;
            // Exits cleanly when trailing backslash reaches end of buffer.
            if (cur >= end) {
                break;
            }
            // Steps past paired `\r\n` escaped across a line continuation.
            if (*cur == '\r' && cur + 1 < end && cur[1] == '\n') {
                cur += 2;
                continue;
            }
            ++cur;
            continue;
        }
        ++cur;
    }
    return cur;
}

/*!
    Finds the end of a qmake line before its comment, up to @a end.
*/
const char *qmakeQuotedLimit(const char *cur, const char *end)
{
    while (cur < end && *cur != '#' && *cur != '\r' && *cur != '\n') {
        ++cur;
    }
    return cur;
}

/*!
    Scans a Rust raw string and its matching hash-delimited terminator.
*/
const char *scanRustRawString(const char *cur, const char *end)
{
    const char *p = cur;
    if (p < end && (*p == 'b' || *p == 'c')) {
        ++p;
    }
    if (p == end || *p++ != 'r') {
        return Q_NULLPTR;
    }
    const char *hashes = p;
    while (p < end && *p == '#') {
        ++p;
    }
    const int count = int(p - hashes);
    if (p == end || *p++ != '"') {
        return Q_NULLPTR;
    }
    while (p < end) {
        if (*p++ != '"') {
            continue;
        }
        const char *suffix = p;
        while (p < end && *p == '#' && p - suffix < count) {
            ++p;
        }
        if (p - suffix == count) {
            return p;
        }
    }
    return end;
}

/*!
    Scans a Rust character literal, leaving lifetime names to the lexer.
*/
const char *scanRustCharacter(const char *cur, const char *end)
{
    const char *p = cur + 1;
    if (p >= end || *p == '\r' || *p == '\n') {
        return Q_NULLPTR;
    }
    if (*p == '\\') {
        const char *after = scanQuotedString(cur, end, '\'');
        return after > p && after[-1] == '\'' ? after : Q_NULLPTR;
    }
    const unsigned char first = static_cast<unsigned char >(*p);
    const int length = first < 0x80 ? 1 : first < 0xe0 ? 2
        : first < 0xf0 ? 3 : 4;
    if (end - p > length && p[length] == '\'') {
        return p + length + 1;
    }
    return Q_NULLPTR;
}

const char *scanPhpString(const char *cur, const char *end);

/*!
    Scans an interpolated PHP expression beginning after its opening brace.
*/
const char *scanPhpInterpolation(const char *cur, const char *end)
{
    int depth = 1;
    while (cur < end && depth > 0) {
        if (*cur == '\'' || *cur == '"' || *cur == '`') {
            cur = scanPhpString(cur, end);
        } else if (*cur == '/' && cur + 1 < end && cur[1] == '*') {
            cur += 2;
            while (cur < end && ! (*cur == '*' && cur + 1 < end
                                  && cur[1] == '/')) {
                ++cur;
            }
            if (cur < end) {
                cur += 2;
            }
        } else if ((*cur == '/' && cur + 1 < end && cur[1] == '/')
                   || *cur == '#') {
            while (cur < end && *cur != '\r' && *cur != '\n') {
                ++cur;
            }
        } else {
            if (*cur == '{') {
                ++depth;
            } else if (*cur == '}') {
                --depth;
            }
            ++cur;
        }
    }
    return cur;
}

/*!
    Scans a PHP quoted string, including its interpolated expressions.
*/
const char *scanPhpString(const char *cur, const char *end)
{
    const char quote = *cur++;
    while (cur < end) {
        if (*cur == '\\') {
            ++cur;
            if (cur < end) {
                ++cur;
            }
        } else if (*cur == quote) {
            return cur + 1;
        } else if (quote != '\'' && cur + 1 < end
                   && ((*cur == '{' && cur[1] == '$')
                       || (*cur == '$' && cur[1] == '{'))) {
            cur = scanPhpInterpolation(cur + 2, end);
        } else {
            ++cur;
        }
    }
    return cur;
}

/*!
    Scans a PHP heredoc or nowdoc, or returns null when @a cur has no opener.
*/
const char *scanPhpHeredoc(const char *cur, const char *end)
{
    if (end - cur < 3 || qstrncmp(cur, "<<<", 3) != 0) {
        return Q_NULLPTR;
    }
    const char *p = cur + 3;
    while (p < end && isAsciiSpace(*p)) {
        ++p;
    }
    const char quote = p < end && (*p == '\'' || *p == '"') ? *p++ : 0;
    if (p == end || ! isIdentStart(*p) || *p == '$') {
        return Q_NULLPTR;
    }
    const char *name = p++;
    while (p < end && isIdentChar(*p) && *p != '$') {
        ++p;
    }
    const int length = int(p - name);
    if (quote && (p == end || *p++ != quote)) {
        return Q_NULLPTR;
    }
    while (p < end && isAsciiSpace(*p)) {
        ++p;
    }
    if (p == end || (*p != '\r' && *p != '\n')) {
        return Q_NULLPTR;
    }
    p = scanLineEnding(p, end);
    while (p < end) {
        const char *candidate = p;
        while (candidate < end && isAsciiSpace(*candidate)) {
            ++candidate;
        }
        if (end - candidate >= length
            && qstrncmp(candidate, name, uint(length)) == 0
            && (candidate + length == end
                || ! isIdentChar(candidate[length]))
        ) {
            return candidate + length;
        }
        while (p < end && *p != '\r' && *p != '\n') {
            ++p;
        }
        p = scanLineEnding(p, end);
    }
    return end;
}

/*!
    Finds a PHP opening tag, or @a end when the rest is markup.
*/
const char *findPhpOpening(const char *cur, const char *end, int *length)
{
    for (const char *p = cur; end - p >= 3; ++p) {
        if (p[0] != '<' || p[1] != '?') {
            continue;
        }
        if (p[2] == '=') {
            *length = 3;
            return p;
        }
        if (end - p >= 5 && qstrnicmp(p + 2, "php", 3) == 0
            && (end - p == 5 || p[5] == ' ' || p[5] == '\t'
                || p[5] == '\r' || p[5] == '\n')
        ) {
            *length = 5;
            return p;
        }
    }
    *length = 0;
    return end;
}

const char *scanShellExpansion(const char *cur, const char *end);

/*!
    Scans a shell quote, keeping substitutions inside it intact.
*/
const char *scanShellQuote(const char *cur, const char *end)
{
    const char quote = *cur++;
    while (cur < end) {
        if (*cur == quote) {
            return cur + 1;
        }
        if (quote != '\'' && *cur == '\\' && cur + 1 < end) {
            cur += 2;
        } else if (quote != '\'' && *cur == '$' && cur + 1 < end
                   && (cur[1] == '(' || cur[1] == '{')) {
            cur = scanShellExpansion(cur, end);
        } else {
            ++cur;
        }
    }
    return cur;
}

/*!
    Scans a shell parameter, command, or arithmetic expansion.
*/
const char *scanShellExpansion(const char *cur, const char *end)
{
    const char *begin = cur;
    const char opening = cur[1];
    const bool arithmetic = opening == '(' && end - cur >= 3 && cur[2] == '(';
    const char closing = opening == '(' ? ')' : '}';
    int depth = 1;
    cur += 2;
    while (cur < end && depth > 0) {
        if (*cur == '\'' || *cur == '"' || *cur == '`') {
            cur = scanShellQuote(cur, end);
        } else if (*cur == '\\' && cur + 1 < end) {
            cur += 2;
        } else if (*cur == '$' && cur + 1 < end
                   && (cur[1] == '(' || cur[1] == '{')) {
            cur = scanShellExpansion(cur, end);
        } else if (opening == '(' && ! arithmetic && *cur == '<'
                   && cur + 1 < end
                   && cur[1] == '<') {
            return end;
        } else if (opening == '(' && *cur == '#' && cur > begin
                   && (isAsciiSpace(cur[-1]) || cur[-1] == '\n'
                       || cur[-1] == '\r' || cur[-1] == ';'
                       || cur[-1] == '|' || cur[-1] == '&')) {
            while (cur < end && *cur != '\r' && *cur != '\n') {
                ++cur;
            }
        } else {
            if (*cur == opening) {
                ++depth;
            } else if (*cur == closing) {
                --depth;
            }
            ++cur;
        }
    }
    return cur;
}

struct ShellHeredoc
{
    QByteArray delimiter;
    bool stripTabs;
};

/*!
    Reads a shell heredoc delimiter without consuming the caller's tokens.
*/
bool shellHeredoc(const char *cur, const char *end, ShellHeredoc *heredoc)
{
    if (end - cur < 2 || cur[0] != '<' || cur[1] != '<'
        || (end - cur >= 3 && cur[2] == '<')
    ) {
        return false;
    }
    cur += 2;
    heredoc->stripTabs = cur < end && *cur == '-';
    if (heredoc->stripTabs) {
        ++cur;
    }
    while (cur < end && isAsciiSpace(*cur)) {
        ++cur;
    }
    bool present = false;
    char quote = 0;
    while (cur < end) {
        const char ch = *cur;
        if (quote) {
            if (ch == quote) {
                quote = 0;
            } else if (ch == '\\' && quote == '"' && cur + 1 < end) {
                heredoc->delimiter += *++cur;
            } else if (ch == '\r' || ch == '\n') {
                return false;
            } else {
                heredoc->delimiter += ch;
            }
            present = true;
        } else if (ch == '\'' || ch == '"') {
            quote = ch;
            present = true;
        } else if (ch == '\\' && cur + 1 < end) {
            heredoc->delimiter += *++cur;
            present = true;
        } else if (isAsciiSpace(ch) || ch == '\r' || ch == '\n'
                   || ch == ';' || ch == '|' || ch == '&'
                   || ch == '<' || ch == '>' || ch == '(' || ch == ')'
                   || (ch == '#' && ! present)) {
            break;
        } else {
            heredoc->delimiter += ch;
            present = true;
        }
        ++cur;
    }
    return present && ! quote;
}

/*!
    Scans the body and terminator of one shell heredoc.
*/
const char *scanShellHeredoc(const char *cur, const char *end,
                             const ShellHeredoc &heredoc)
{
    while (cur < end) {
        const char *line = cur;
        const char *content = line;
        if (heredoc.stripTabs) {
            while (content < end && *content == '\t') {
                ++content;
            }
        }
        while (cur < end && *cur != '\r' && *cur != '\n') {
            ++cur;
        }
        const bool terminator = cur - content == heredoc.delimiter.size()
            && qstrncmp(content, heredoc.delimiter.constData(),
                        uint(heredoc.delimiter.size())) == 0;
        cur = scanLineEnding(cur, end);
        if (terminator) {
            break;
        }
    }
    return cur;
}

int countNewlines(
        const char *from,
        const char *to)
{
    int count = 0;
    // Counts LF, CR, and CRLF line breaks across `[from, to)`.
    for (const char *p = from; p < to; ++p) {
        // Counts CR or CRLF once and consumes paired `\n` when present.
        if (*p == '\r') {
            ++count;
            // Skips `\n` immediately following `\r` so CRLF counts as one.
            if (p + 1 < to && p[1] == '\n') {
                ++p;
            }
        } else if (*p == '\n') {
            // Counts bare Unix LF newline byte.
            ++count;
        }
    }
    return count;
}

const char *tryScanRawString(
        const QByteArray & input,
        int startOffset,
        int *linesInside)
{
    const int size = input.size();
    // Requires at least `R"()"` characters to form a raw string literal.
    if (startOffset + 2 >= size) {
        return Q_NULLPTR;
    }
    const char *data = input.constData();
    // Verifies the `R"` raw literal introducer sequence.
    if (data[startOffset] != 'R' || data[startOffset + 1] != '"') {
        return Q_NULLPTR;
    }
    const int delimStart = startOffset + 2;
    int openParen = delimStart;
    // Scans valid up-to-16-byte delimiter characters up to `(`.
    while (openParen < size
        && openParen - delimStart <= 16
        && data[openParen] != '('
    ) {
        const char c = data[openParen];
        // Rejects delimiters containing whitespace, controls, `)`, or `\`.
        if (c <= ' ' || c > '~' || c == ')' || c == '\\') {
            return Q_NULLPTR;
        }
        ++openParen;
    }
    // Aborts if the delimiter overflowed 16 chars or lacked `(`.
    if (openParen >= size
        || openParen - delimStart > 16
        || data[openParen] != '('
    ) {
        return Q_NULLPTR;
    }
    const QByteArray delimiter = input.mid(
        delimStart,
        openParen - delimStart
    );
    const QByteArray closing = QByteArray(")") + delimiter + '"';
    const int closePos = input.indexOf(closing, openParen + 1);
    // Aborts if the matching `)delim"` closing delimiter is missing.
    if (closePos < 0) {
        return Q_NULLPTR;
    }
    const char *tokenStart = data + startOffset;
    const char *tokenEnd = data + closePos + closing.size();
    *linesInside = countNewlines(tokenStart, tokenEnd);
    return tokenEnd;
}

const char *tryScanTripleString(
        const char *cur,
        const char *end,
        char quote,
        int *linesInside)
{
    // Requires three consecutive `quote` characters at `cur`.
    if (cur + 2 >= end
        || cur[0] != quote
        || cur[1] != quote
        || cur[2] != quote
    ) {
        return Q_NULLPTR;
    }
    const char *p = cur + 3;
    // Scans triple-quoted string body counting escaped and raw newlines.
    while (p < end) {
        // Skips backslash escapes including multi-byte CRLF line escapes.
        if (*p == '\\') {
            // Counts escaped `\r\n` sequence as one embedded line break.
            if (p + 1 < end
                && p[1] == '\r'
                && p + 2 < end
                && p[2] == '\n'
            ) {
                ++(*linesInside);
                p += 3;
            } else if (p + 1 < end
                && (*p == '\n'
                    || p[1] == '\r'
                    || p[1] == '\n'
                )
            ) {
                // Counts single escaped CR or LF byte inside triple string.
                if (p[1] == '\n' || p[1] == '\r') {
                    ++(*linesInside);
                }
                p += 2;
            } else {
                // Skips standard two-byte escape sequence or EOF backslash.
                p += (p + 1 < end) ? 2 : 1;
            }
            continue;
        }
        // Counts unescaped CR or CRLF newline inside the triple string.
        if (*p == '\r') {
            ++(*linesInside);
            p += (p + 1 < end && p[1] == '\n') ? 2 : 1;
            continue;
        }
        // Counts unescaped LF newline inside the triple string.
        if (*p == '\n') {
            ++(*linesInside);
            ++p;
            continue;
        }
        // Returns pointer just past the closing triple quote delimiter.
        if (p + 2 < end
            && p[0] == quote
            && p[1] == quote
            && p[2] == quote
        ) {
            return p + 3;
        }
        ++p;
    }
    return end;
}

Token scanCStyleOperator(
        const char * & cur,
        const char *end,
        bool splitAngleScope)
{
    const char c0 = cur[0];
    const char c1 = (cur + 1 < end) ? cur[1] : '\0';
    const char c2 = (cur + 2 < end) ? cur[2] : '\0';

    // Splits `<::` outside directives into `<` plus `::` template tokens.
    if (splitAngleScope && c0 == '<' && c1 == ':' && c2 == ':') {
        cur += 1;
        return LANGLE;
    }
    // Recognizes three-byte `...` ellipsis token.
    if (c0 == '.' && c1 == '.' && c2 == '.') {
        cur += 3;
        return ELIPSIS;
    }
    // Recognizes three-byte `->*` pointer-to-member operator.
    if (c0 == '-' && c1 == '>' && c2 == '*') {
        cur += 3;
        return ARROW_STAR;
    }
    // Recognizes three-byte `<<=` left-shift assignment operator.
    if (c0 == '<' && c1 == '<' && c2 == '=') {
        cur += 3;
        return LTLT_EQ;
    }
    // Recognizes three-byte `>>=` right-shift assignment operator.
    if (c0 == '>' && c1 == '>' && c2 == '=') {
        cur += 3;
        return GTGT_EQ;
    }
    // Recognizes two-byte `::` scope resolution operator.
    if (c0 == ':' && c1 == ':') {
        cur += 2;
        return SCOPE;
    }
    // Recognizes two-byte `->` member access arrow operator.
    if (c0 == '-' && c1 == '>') {
        cur += 2;
        return ARROW;
    }
    // Recognizes two-byte `.*` pointer-to-member operator.
    if (c0 == '.' && c1 == '*') {
        cur += 2;
        return DOTSTAR;
    }
    // Recognizes two-byte `++` increment operator.
    if (c0 == '+' && c1 == '+') {
        cur += 2;
        return INCR;
    }
    // Recognizes two-byte `--` decrement operator.
    if (c0 == '-' && c1 == '-') {
        cur += 2;
        return DECR;
    }
    // Recognizes two-byte `<<` shift-left or stream operator.
    if (c0 == '<' && c1 == '<') {
        cur += 2;
        return LTLT;
    }
    // Recognizes two-byte `>>` shift-right or nested template closer.
    if (c0 == '>' && c1 == '>') {
        cur += 2;
        return GTGT;
    }
    // Recognizes two-byte `==` equality comparison operator.
    if (c0 == '=' && c1 == '=') {
        cur += 2;
        return EQEQ;
    }
    // Recognizes two-byte `!=` inequality comparison operator.
    if (c0 == '!' && c1 == '=') {
        cur += 2;
        return NE;
    }
    // Recognizes two-byte `<=` less-or-equal comparison operator.
    if (c0 == '<' && c1 == '=') {
        cur += 2;
        return LE;
    }
    // Recognizes two-byte `>=` greater-or-equal comparison operator.
    if (c0 == '>' && c1 == '=') {
        cur += 2;
        return GE;
    }
    // Recognizes two-byte `&&` logical AND operator.
    if (c0 == '&' && c1 == '&') {
        cur += 2;
        return ANDAND;
    }
    // Recognizes two-byte `||` logical OR operator.
    if (c0 == '|' && c1 == '|') {
        cur += 2;
        return OROR;
    }
    // Recognizes two-byte `+=` addition assignment operator.
    if (c0 == '+' && c1 == '=') {
        cur += 2;
        return PLUS_EQ;
    }
    // Recognizes two-byte `-=` subtraction assignment operator.
    if (c0 == '-' && c1 == '=') {
        cur += 2;
        return MINUS_EQ;
    }
    // Recognizes two-byte `*=` multiplication assignment operator.
    if (c0 == '*' && c1 == '=') {
        cur += 2;
        return STAR_EQ;
    }
    // Recognizes two-byte `/=` division assignment operator.
    if (c0 == '/' && c1 == '=') {
        cur += 2;
        return SLASH_EQ;
    }
    // Recognizes two-byte `%=` modulo assignment operator.
    if (c0 == '%' && c1 == '=') {
        cur += 2;
        return PERCENT_EQ;
    }
    // Recognizes two-byte `^=` bitwise XOR assignment operator.
    if (c0 == '^' && c1 == '=') {
        cur += 2;
        return HAT_EQ;
    }
    // Recognizes two-byte `&=` bitwise AND assignment operator.
    if (c0 == '&' && c1 == '=') {
        cur += 2;
        return AND_EQ;
    }
    // Recognizes two-byte `|=` bitwise OR assignment operator.
    if (c0 == '|' && c1 == '=') {
        cur += 2;
        return OR_EQ;
    }
    // Recognizes two-byte `##` preprocessor token-pasting operator.
    if (c0 == '#' && c1 == '#') {
        cur += 2;
        return PP_HASHHASH;
    }
    // Recognizes `<:` digraph spelling of `[`.
    if (c0 == '<' && c1 == ':') {
        cur += 2;
        return LBRACK;
    }
    // Recognizes `:>` digraph spelling of `]`.
    if (c0 == ':' && c1 == '>') {
        cur += 2;
        return RBRACK;
    }
    // Recognizes `<%` digraph spelling of `{`.
    if (c0 == '<' && c1 == '%') {
        cur += 2;
        return LBRACE;
    }
    // Recognizes `%>` digraph spelling of `}`.
    if (c0 == '%' && c1 == '>') {
        cur += 2;
        return RBRACE;
    }

    ++cur;
    // Maps single-byte punctuation and operator characters to Token enums.
    switch (c0) {
    case '<': return LANGLE;
    case '>': return RANGLE;
    case '(': return LPAREN;
    case ')': return RPAREN;
    case '[': return LBRACK;
    case ']': return RBRACK;
    case '{': return LBRACE;
    case '}': return RBRACE;
    case '=': return EQ;
    case ';': return SEMIC;
    case ':': return COLON;
    case '?': return QUESTION;
    case '.': return DOT;
    case '+': return PLUS;
    case '-': return MINUS;
    case '*': return STAR;
    case '/': return SLASH;
    case '%': return PERCENT;
    case '^': return HAT;
    case '&': return AND;
    case '|': return OR;
    case '~': return TILDE;
    case '!': return NOT;
    case ',': return COMMA;
    case '#': return HASH;
    case '\\': return BACKSLASH;
    case '@': return AT;
    default: return NOTOKEN;
    }
}

Token scanNumberLiteral(
        const char * & cur,
        const char *end)
{
    // Scans leading-dot floating-point literals such as `.5f`.
    if (*cur == '.' && cur + 1 < end && isDigitChar(cur[1])) {
        ++cur;
        // Consumes fractional digits after leading decimal point.
        while (cur < end && (isDigitChar(*cur) || *cur == '\'')) {
            ++cur;
        }
        // Consumes optional scientific exponent `e[+-]digits`.
        if (cur < end && (*cur == 'e' || *cur == 'E')) {
            ++cur;
            // Consumes optional exponent sign byte.
            if (cur < end && (*cur == '+' || *cur == '-')) {
                ++cur;
            }
            // Consumes exponent digit characters.
            while (cur < end && (isDigitChar(*cur) || *cur == '\'')) {
                ++cur;
            }
        }
        // Consumes trailing float or user-defined literal suffix chars.
        while (cur < end && isIdentChar(*cur)) {
            ++cur;
        }
        return FLOATING_LITERAL;
    }

    // Handles hexadecimal (`0x`) and binary (`0b`) integer prefixes.
    if (*cur == '0' && cur + 1 < end) {
        // Scans hexadecimal integer literals and width suffixes.
        if (cur[1] == 'x' || cur[1] == 'X') {
            cur += 2;
            // Consumes hex digits and `'` digit separators.
            while (cur < end && (isHexChar(*cur) || *cur == '\'')) {
                ++cur;
            }
            // Consumes integer signedness and length suffixes.
            while (cur < end
                && (*cur == 'u'
                    || *cur == 'U'
                    || *cur == 'l'
                    || *cur == 'L'
                )
            ) {
                ++cur;
            }
            return INTEGER_LITERAL;
        }
        // Scans binary integer literals and width suffixes.
        if (cur[1] == 'b' || cur[1] == 'B') {
            cur += 2;
            // Consumes binary digits and `'` digit separators.
            while (cur < end
                && (*cur == '0'
                    || *cur == '1'
                    || *cur == '\''
                )
            ) {
                ++cur;
            }
            // Consumes integer signedness and length suffixes.
            while (cur < end
                && (*cur == 'u'
                    || *cur == 'U'
                    || *cur == 'l'
                    || *cur == 'L'
                )
            ) {
                ++cur;
            }
            return INTEGER_LITERAL;
        }
    }

    // Scans remaining integer digits with optional `'` separators.
    while (cur < end && (isDigitChar(*cur) || *cur == '\'')) {
        ++cur;
    }
    bool isFloat = false;
    // Consumes fractional `.digits` sequence if a decimal point follows.
    if (cur < end && *cur == '.') {
        isFloat = true;
        ++cur;
        // Advances over fractional digits and digit separators.
        while (cur < end && (isDigitChar(*cur) || *cur == '\'')) {
            ++cur;
        }
    }
    // Consumes decimal scientific exponent `e[+-]digits` when present.
    if (cur < end && (*cur == 'e' || *cur == 'E')) {
        isFloat = true;
        ++cur;
        // Consumes optional sign before exponent digits.
        if (cur < end && (*cur == '+' || *cur == '-')) {
            ++cur;
        }
        // Advances over exponent digits and digit separators.
        while (cur < end && (isDigitChar(*cur) || *cur == '\'')) {
            ++cur;
        }
    }
    // Finishes floating literals with optional `f`/`l` width suffix.
    if (isFloat) {
        // Consumes optional single-char floating suffix.
        if (cur < end
            && (*cur == 'f'
                || *cur == 'F'
                || *cur == 'l'
                || *cur == 'L'
            )
        ) {
            ++cur;
        }
        return FLOATING_LITERAL;
    }
    // Consumes integer signedness and length suffixes (`u`, `U`, `l`, `L`).
    while (cur < end
        && (*cur == 'u'
            || *cur == 'U'
            || *cur == 'l'
            || *cur == 'L'
        )
    ) {
        ++cur;
    }
    return INTEGER_LITERAL;
}

} // namespace

/*!
    Tokenizes @a input according to @a options without shared global state.
*/
Symbols FormatLexer::tokenize(
        const QByteArray & input,
        const Options & options)
{
    Symbols symbols;
    // Returns an empty token list immediately for empty input buffers.
    if (input.isEmpty()) {
        return symbols;
    }
    symbols.reserve(qMax(16, input.size() / 6));

    const FormatCommentStyle style = FormatLanguageInfo::commentStyle(
        options.language
    );
    const bool isCFamily = FormatLanguageInfo::supportsCodeFormatting(
        options.language
    );

    const char *begin = input.constData();
    const char *end = begin + input.size();
    const char *cur = begin;
    int lineNum = 1;
    bool atLineStart = true;
    bool inDirective = false;
    bool expectIncludeHeader = false;
    bool lineHasDirectiveToken = false;
    bool insidePhp = false;
    QList<ShellHeredoc > shellHeredocs;

    // Scans `input` byte by byte into tokens, comments, and directives.
    while (cur < end) {
        if (options.language == FormatLanguage::Php && ! insidePhp) {
            int tagLength = 0;
            const char *tag = findPhpOpening(cur, end, &tagLength);
            const char *after = tag == cur ? cur + tagLength : tag;
            const char *start = cur;
            const int startLine = lineNum;
            lineNum += countNewlines(start, after);
            cur = after;
            symbols.append(FormatSymbol(
                startLine, STRING_LITERAL, input,
                int(start - begin), int(after - start)));
            insidePhp = tag == start;
            atLineStart = false;
            continue;
        }
        if (options.language == FormatLanguage::Php && end - cur >= 2
            && cur[0] == '?' && cur[1] == '>'
        ) {
            symbols.append(FormatSymbol(
                lineNum, STRING_LITERAL, input, int(cur - begin), 2));
            cur += 2;
            insidePhp = false;
            atLineStart = false;
            continue;
        }
        const char ch = *cur;

        if (options.language == FormatLanguage::Rust
            && (ch == 'r' || ch == 'b' || ch == 'c')
        ) {
            const char *after = scanRustRawString(cur, end);
            if (after) {
                const int startLine = lineNum;
                lineNum += countNewlines(cur, after);
                symbols.append(FormatSymbol(
                    startLine, STRING_LITERAL, input,
                    int(cur - begin), int(after - cur)));
                cur = after;
                atLineStart = false;
                continue;
            }
        }
        if (options.language == FormatLanguage::Rust && ch == '\'') {
            const char *after = scanRustCharacter(cur, end);
            if (after) {
                symbols.append(FormatSymbol(
                    lineNum, CHARACTER_LITERAL, input,
                    int(cur - begin), int(after - cur)));
                cur = after;
            } else {
                ++cur;
            }
            atLineStart = false;
            continue;
        }

        if (options.language == FormatLanguage::Php && ch == '<') {
            const char *after = scanPhpHeredoc(cur, end);
            if (after) {
                const int startLine = lineNum;
                lineNum += countNewlines(cur, after);
                symbols.append(FormatSymbol(
                    startLine, STRING_LITERAL, input,
                    int(cur - begin), int(after - cur)));
                cur = after;
                atLineStart = false;
                continue;
            }
        }

        if (options.language == FormatLanguage::Shell && ch == '<') {
            ShellHeredoc heredoc;
            if (shellHeredoc(cur, end, &heredoc)) {
                shellHeredocs.append(heredoc);
            }
        }

        if (options.language == FormatLanguage::Shell
            && (ch == '\'' || ch == '"' || ch == '`'
                || (ch == '$' && end - cur >= 2
                    && (cur[1] == '(' || cur[1] == '{'))
                || (ch == '\\' && end - cur >= 2))
        ) {
            const char *start = cur;
            const int startLine = lineNum;
            if (ch == '$') {
                cur = scanShellExpansion(cur, end);
            } else if (ch == '\\') {
                cur += 2;
                if (cur[-1] == '\r' && cur < end && *cur == '\n') {
                    ++cur;
                }
            } else {
                cur = scanShellQuote(cur, end);
            }
            lineNum += countNewlines(start, cur);
            symbols.append(FormatSymbol(
                startLine, STRING_LITERAL, input,
                int(start - begin), int(cur - start)));
            atLineStart = false;
            continue;
        }

        // Horizontal whitespace. Emits or skips contiguous spaces and
        // tabs on the current line.
        if (isAsciiSpace(ch)) {
            const char *start = cur;
            // Consumes all adjacent spaces and tabs.
            while (cur < end && isAsciiSpace(*cur)) {
                ++cur;
            }
            // Preserves whitespace tokens only when requested by `options`.
            if (options.keepWhitespace) {
                symbols.append(
                    FormatSymbol(
                        lineNum,
                        WHITESPACE,
                        input,
                        int(start - begin),
                        int(cur - start)
                    )
                );
            }
            continue;
        }

        // Line endings. Handles `\r`, `\n`, and `\r\n` and resets
        // per-line lexer flags.
        if (ch == '\r' || ch == '\n') {
            const char *start = cur;
            cur = scanLineEnding(cur, end);
            // Emits newline tokens when caller requested line-break tokens.
            if (options.keepNewlines) {
                symbols.append(
                    FormatSymbol(
                        lineNum,
                        inDirective ? PP_NEWLINE : NEWLINE,
                        input,
                        int(start - begin),
                        int(cur - start)
                    )
                );
            }
            ++lineNum;
            atLineStart = true;
            inDirective = false;
            expectIncludeHeader = false;
            lineHasDirectiveToken = false;
            if ( ! shellHeredocs.isEmpty()) {
                const char *body = cur;
                const int startLine = lineNum;
                for (int i = 0; i < shellHeredocs.size(); ++i) {
                    cur = scanShellHeredoc(cur, end, shellHeredocs.at(i));
                }
                shellHeredocs.clear();
                lineNum += countNewlines(body, cur);
                if (cur > body) {
                    symbols.append(FormatSymbol(
                        startLine, STRING_LITERAL, input,
                        int(body - begin), int(cur - body)));
                }
            }
            continue;
        }

        // Backslash-newline line continuation inside C-family code and
        // directives. Skips line continuations in C-family sources
        // while counting lines.
        if (isCFamily && ch == '\\') {
            const char *peek = cur + 1;
            // Permits stray horizontal spaces between `\` and line break.
            while (peek < end && isAsciiSpace(*peek)) {
                ++peek;
            }
            // Joins escaped line endings seamlessly when a newline follows.
            if (peek < end && (*peek == '\r' || *peek == '\n')) {
                cur = scanLineEnding(peek, end);
                ++lineNum;
                continue;
            }
        }

        // Comments. Scans C++ `//...` line comments through
        // the end of the line.
        if (style.supportsSlashLine
            && ch == '/'
            && cur + 1 < end
            && cur[1] == '/'
        ) {
            const char *start = cur;
            cur += 2;
            // Advances until CR or LF ends the line comment.
            while (cur < end && *cur != '\r' && *cur != '\n'
                && ! (options.language == FormatLanguage::Php
                      && end - cur >= 2 && cur[0] == '?' && cur[1] == '>')
            ) {
                ++cur;
            }
            // Keeps `CPP_COMMENT` tokens when `options.keepComments` is set.
            if (options.keepComments) {
                symbols.append(
                    FormatSymbol(
                        lineNum,
                        CPP_COMMENT,
                        input,
                        int(start - begin),
                        int(cur - start)
                    )
                );
            }
            atLineStart = false;
            continue;
        }
        // Scans C `/* ... */` block comments across multiple lines.
        if (style.supportsSlashBlock
            && ch == '/'
            && cur + 1 < end
            && cur[1] == '*'
        ) {
            const char *start = cur;
            const int startLine = lineNum;
            cur += 2;
            int depth = 1;
            // Advances until matching `*/` while updating line counter.
            while (cur < end) {
                if (options.language == FormatLanguage::Rust
                    && *cur == '/' && cur + 1 < end && cur[1] == '*'
                ) {
                    ++depth;
                    cur += 2;
                    continue;
                }
                // Closes the outermost block comment after its final `*/`.
                if (*cur == '*' && cur + 1 < end && cur[1] == '/') {
                    cur += 2;
                    if (--depth == 0) {
                        break;
                    }
                    continue;
                }
                // Counts CRLF, CR, and LF line breaks inside block comments.
                if (*cur == '\r') {
                    ++lineNum;
                    cur += (cur + 1 < end && cur[1] == '\n') ? 2 : 1;
                } else if (*cur == '\n') {
                    // Counts standalone LF line break inside block comment.
                    ++lineNum;
                    ++cur;
                } else {
                    // Consumes regular byte inside block comment body.
                    ++cur;
                }
            }
            // Emits `C_COMMENT` token when caller retains comments.
            if (options.keepComments) {
                symbols.append(
                    FormatSymbol(
                        startLine,
                        C_COMMENT,
                        input,
                        int(start - begin),
                        int(cur - start)
                    )
                );
            }
            continue;
        }
        // Scans `#...` line comments for Python and shell languages.
        if (style.supportsHashLine && ch == '#'
            && ! (options.language == FormatLanguage::Php
                  && cur + 1 < end && cur[1] == '[')
            && ! (options.language == FormatLanguage::Shell && cur > begin
                  && ! isAsciiSpace(cur[-1]) && cur[-1] != '\r'
                  && cur[-1] != '\n' && cur[-1] != ';'
                  && cur[-1] != '|' && cur[-1] != '&'
                  && cur[-1] != '(' && cur[-1] != '<' && cur[-1] != '>')
        ) {
            const char *start = cur;
            ++cur;
            // Reads up to the end of the line for hash comments.
            while (cur < end && *cur != '\r' && *cur != '\n'
                && ! (options.language == FormatLanguage::Php
                      && end - cur >= 2 && cur[0] == '?' && cur[1] == '>')
            ) {
                ++cur;
            }
            // Stores script hash comments as `CPP_COMMENT` when requested.
            if (options.keepComments) {
                symbols.append(
                    FormatSymbol(
                        lineNum,
                        CPP_COMMENT,
                        input,
                        int(start - begin),
                        int(cur - start)
                    )
                );
            }
            atLineStart = false;
            continue;
        }

        // C-family preprocessor directives at line start.
        // Scans `#<keyword>` preprocessor tokens at start of C-family lines.
        if (isCFamily && atLineStart && ch == '#') {
            atLineStart = false;
            inDirective = true;
            lineHasDirectiveToken = true;
            const char *start = cur;
            const char *afterHash = cur + 1;
            // Skips horizontal whitespace between `#` and directive keyword.
            while (afterHash < end && isAsciiSpace(*afterHash)) {
                ++afterHash;
            }
            // Resolves directive keywords such as `#define` or `#include`.
            if (afterHash < end && isIdentStart(*afterHash)) {
                const char *identStart = afterHash;
                const char *identEnd = identStart + 1;
                // Consumes directive keyword identifier characters.
                while (identEnd < end && isIdentChar(*identEnd)) {
                    ++identEnd;
                }
                const Token directiveTok = lookupDirectiveKeyword(
                    identStart,
                    int(identEnd - identStart)
                );
                // Emits known directive keyword token and checks for include.
                if (directiveTok != NOTOKEN) {
                    cur = identEnd;
                    // Enables `<header>` scanning after `#include`/`#import`.
                    if (directiveTok == PP_INCLUDE) {
                        expectIncludeHeader = true;
                    }
                    symbols.append(
                        FormatSymbol(
                            lineNum,
                            directiveTok,
                            input,
                            int(start - begin),
                            int(cur - start)
                        )
                    );
                    continue;
                }
            }
            ++cur;
            symbols.append(
                FormatSymbol(
                    lineNum,
                    PP_HASH,
                    input,
                    int(start - begin),
                    1
                )
            );
            continue;
        }

        // Angle-bracket header name after `#include` / `#import`.
        // Reads `<path/header.h>` as one token directly after `#include`.
        if (expectIncludeHeader && ch == '<') {
            const char *start = cur;
            ++cur;
            // Consumes header path until `>` or premature end of line.
            while (cur < end
                && *cur != '>'
                && *cur != '\r'
                && *cur != '\n'
            ) {
                ++cur;
            }
            // Includes closing `>` inside the `STRING_LITERAL` span.
            if (cur < end && *cur == '>') {
                ++cur;
            }
            expectIncludeHeader = false;
            symbols.append(
                FormatSymbol(
                    lineNum,
                    STRING_LITERAL,
                    input,
                    int(start - begin),
                    int(cur - start)
                )
            );
            continue;
        }
        expectIncludeHeader = false;

        // Python / triple-quoted strings. Scans Python triple-quoted
        // `"""..."""` or `'''...'''` literals.
        if (style.supportsTripleDocstring && (ch == '"' || ch == '\'')) {
            int linesInside = 0;
            const int startLine = lineNum;
            const char *after = tryScanTripleString(
                cur,
                end,
                ch,
                &linesInside
            );
            // Emits multi-line triple-quoted string token when matched.
            if (after) {
                symbols.append(
                    FormatSymbol(
                        startLine,
                        STRING_LITERAL,
                        input,
                        int(cur - begin),
                        int(after - cur)
                    )
                );
                lineNum += linesInside;
                cur = after;
                atLineStart = false;
                continue;
            }
        }

        // C++11 raw string literals. Scans C++ `R"delim(...)delim"` raw
        // string literals across lines.
        if (isCFamily && ch == 'R') {
            int linesInside = 0;
            const int startLine = lineNum;
            const char *after = tryScanRawString(
                input,
                int(cur - begin),
                &linesInside
            );
            // Emits matched C++ raw string literal token when complete.
            if (after) {
                symbols.append(
                    FormatSymbol(
                        startLine,
                        STRING_LITERAL,
                        input,
                        int(cur - begin),
                        int(after - cur)
                    )
                );
                lineNum += linesInside;
                cur = after;
                atLineStart = false;
                continue;
            }
        }

        if (options.language == FormatLanguage::Php
            && (ch == '\'' || ch == '"' || ch == '`')
        ) {
            const char *start = cur;
            const int startLine = lineNum;
            cur = scanPhpString(cur, end);
            lineNum += countNewlines(start, cur);
            symbols.append(FormatSymbol(
                startLine, STRING_LITERAL, input,
                int(start - begin), int(cur - start)));
            atLineStart = false;
            continue;
        }

        // Regular double- and single-quoted literals.
        // Scans double-quoted `"..."` string literals.
        if (ch == '"') {
            const char *start = cur;
            const int startLine = lineNum;
            const char *limit = options.language == FormatLanguage::Qmake
                ? qmakeQuotedLimit(cur, end) : end;
            cur = scanQuotedString(cur, limit, '"');
            lineNum += countNewlines(start, cur);
            symbols.append(
                FormatSymbol(
                    startLine,
                    STRING_LITERAL,
                    input,
                    int(start - begin),
                    int(cur - start)
                )
            );
            atLineStart = false;
            continue;
        }
        // Scans single-quoted `'...'` character or script string literals.
        if (ch == '\'') {
            const char *start = cur;
            const int startLine = lineNum;
            const char *limit = options.language == FormatLanguage::Qmake
                ? qmakeQuotedLimit(cur, end) : end;
            cur = scanQuotedString(cur, limit, '\'');
            lineNum += countNewlines(start, cur);
            symbols.append(
                FormatSymbol(
                    startLine,
                    CHARACTER_LITERAL,
                    input,
                    int(start - begin),
                    int(cur - start)
                )
            );
            atLineStart = false;
            continue;
        }

        atLineStart = false;

        // Numeric literals (and `.5`-style floats when `.` precedes a digit).
        // Scans integer and floating numeric constants starting with digit/`.`.
        if (isDigitChar(ch)
            || (ch == '.'
                && cur + 1 < end
                && isDigitChar(cur[1])
            )
        ) {
            const char *start = cur;
            const Token tok = scanNumberLiteral(cur, end);
            symbols.append(
                FormatSymbol(
                    lineNum,
                    tok,
                    input,
                    int(start - begin),
                    int(cur - start)
                )
            );
            continue;
        }

        // Identifiers and C++/Qt keywords. Scans identifiers and maps
        // C-family or directive keywords.
        if (isIdentStart(ch)) {
            const char *start = cur;
            ++cur;
            // Consumes all continuing identifier characters.
            while (cur < end && isIdentChar(*cur)
                && ! (options.language == FormatLanguage::Shell && *cur == '$'
                      && end - cur >= 2 && (cur[1] == '(' || cur[1] == '{'))
            ) {
                ++cur;
            }
            const int len = int(cur - start);
            Token tok = IDENTIFIER;
            // Resolves preprocessor operators and keywords inside `#...` lines.
            if (inDirective) {
                // Recognizes `defined`, `and`, `or`, or general C++ keywords.
                if (len == 7 && qstrncmp(start, "defined", 7) == 0) {
                    tok = PP_DEFINED;
                } else if (len == 3 && qstrncmp(start, "and", 3) == 0) {
                    // Maps C++ alternative token `and` inside directives.
                    tok = AND;
                } else if (len == 2 && qstrncmp(start, "or", 2) == 0) {
                    // Maps C++ alternative token `or` inside directives.
                    tok = OR;
                } else {
                    // Resolves standard C++ keywords for directive contexts.
                    tok = lookupCppKeyword(start, len);
                }
            } else if (isCFamily) {
                // Resolves C++ and Qt keywords in regular C-family source.
                tok = lookupCppKeyword(start, len);
            }
            symbols.append(
                FormatSymbol(lineNum, tok, input, int(start - begin), len)
            );
            continue;
        }

        // Operators and punctuation.
        const char *start = cur;
        const Token tok = scanCStyleOperator(
            cur,
            end,
            ! inDirective
                && isCFamily
        );
        symbols.append(
            FormatSymbol(
                lineNum,
                tok,
                input,
                int(start - begin),
                int(cur - start)
            )
        );
    }

    Q_UNUSED(lineHasDirectiveToken);
    return symbols;
}

/*!
    Extracts every comment and Python-style docstring from @a input for @a
    language, marking trailing comments relative to preceding code tokens.
*/
QList<FormatComment > FormatLexer::scanComments(
        const QByteArray & input,
        FormatLanguage::Id language)
{
    QList<FormatComment > result;
    // Returns an empty comment list immediately for empty inputs.
    if (input.isEmpty()) {
        return result;
    }

    const FormatCommentStyle style = FormatLanguageInfo::commentStyle(language);
    Options opts(
        true,
        language
    );
    const Symbols all = FormatLexer::tokenize(input, opts);

    QVector<int > lineStarts;
    lineStarts.append(0);
    // Records byte start offset of every source line after `\n`.
    const int inputCount = input.size();
    for (int i = 0; i < inputCount; ++i) {
        // Appends offset immediately past each newline byte.
        if (input.at(i) == '\n') {
            lineStarts.append(i + 1);
        }
    }

    int previousCodeLine = 0;
    // Walks lexed tokens extracting comments and standalone docstrings.
    const int allCount = all.size();
    for (int i = 0; i < allCount; ++i) {
        const FormatSymbol & symbol = all.at(i);
        // Ignores invalid or zero-length sentinel tokens.
        if (symbol.len <= 0 || symbol.token == NOTOKEN) {
            continue;
        }
        bool isComment = symbol.token == CPP_COMMENT
            || symbol.token == C_COMMENT;
        bool isDocstring = false;
        // Promotes Python triple-quoted strings on own line to docstrings.
        if (style.supportsTripleDocstring
            && symbol.token == STRING_LITERAL
            && symbol.len >= 6
        ) {
            const char q = input.at(symbol.from);
            // Checks matching `"""` or `'''` delimiter prefix at `symbol.from`.
            if ((q == '"'
                    || q == '\''
                )
                && input.mid(symbol.from, 3) == QByteArray(3, q)
            ) {
                const bool ownLine = symbol.lineNum > previousCodeLine;
                // Treats literal as docstring only when starting on own line.
                if (ownLine) {
                    // Only standalone statements (no operator or
                    // assignment before it on the same expression)
                    // act as docstrings.
                    isComment = true;
                    isDocstring = true;
                }
            }
        }
        // Appends comment metadata and preserves trailing-line flag.
        if (isComment) {
            FormatComment comment;
            comment.offset = symbol.from;
            comment.length = symbol.len;
            const QByteArray head = input.mid(symbol.from, 4);
            // Classifies docstring, `///`/`//!`, and `/**`/`/*!` kinds.
            if (isDocstring) {
                comment.kind = FormatComment::BlockDoc;
            } else if (symbol.token == CPP_COMMENT) {
                // Classifies `///` and `//!` lines as doc unless `////` banner.
                const bool doc = head.startsWith("///")
                    || head.startsWith("//!");
                comment.kind = doc
                    && ! head.startsWith("////")
                    ? FormatComment::LineDoc : FormatComment::Line;
            } else {
                // Classifies non-empty `/**` and `/*!` blocks as `BlockDoc`.
                const bool doc = head.startsWith("/**")
                    || head.startsWith("/*!");
                comment.kind = doc
                    && head != "/**/"
                    ? FormatComment::BlockDoc : FormatComment::Block;
            }
            comment.trailing = previousCodeLine > 0
                && symbol.lineNum == previousCodeLine;
            result.append(comment);
            continue;
        }
        int endLine = symbol.lineNum;
        // Advances `endLine` past multi-line non-comment tokens.
        for (int pos = symbol.from; pos < symbol.from + symbol.len; ++pos) {
            // Increments line count on each embedded newline byte.
            if (input.at(pos) == '\n') {
                ++endLine;
            }
        }
        previousCodeLine = endLine;
    }
    return result;
}
