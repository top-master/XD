// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./ast-parser.h"
#include "./comment-attacher.h"
#include "../format-document.h"

namespace {

int lineOfOffset(
        const QVector<int > & lineStarts,
        int offset)
{
    int low = 0;
    int high = lineStarts.size();
    // Binary-searches `lineStarts` for the first line starting past `offset`.
    while (low < high) {
        const int mid = low + (high - low) / 2;
        // Advances `low` when line `mid` starts at or before `offset`.
        if (lineStarts.at(mid) <= offset) {
            low = mid + 1;
        } else {
            // Shrinks `high` when line `mid` starts strictly past `offset`.
            high = mid;
        }
    }
    return qMax(1, low);
}

bool isAccessKeyword(Token tok)
{
    return tok == PUBLIC
        || tok == PROTECTED
        || tok == PRIVATE
        || tok == SIGNALS
        || tok == SLOTS
        || tok == Q_SIGNALS_TOKEN
        || tok == Q_SLOTS_TOKEN;
}

bool isQtMacroToken(Token tok)
{
    return tok >= Q_OBJECT_TOKEN && tok <= Q_REVISION_TOKEN;
}

bool isCastKeyword(Token tok)
{
    return tok == STATIC_CAST
        || tok == DYNAMIC_CAST
        || tok == REINTERPRET_CAST
        || tok == CONST_CAST;
}

int binaryPrecedence(Token tok)
{
    // Maps assignment, logical, bitwise, relational, and arithmetic ops.
    switch (tok) {
    case EQ:
    case PLUS_EQ:
    case MINUS_EQ:
    case STAR_EQ:
    case SLASH_EQ:
    case PERCENT_EQ:
    case HAT_EQ:
    case AND_EQ:
    case OR_EQ:
    case LTLT_EQ:
    case GTGT_EQ:
        return 1;
    case OROR:
        return 2;
    case ANDAND:
        return 3;
    case OR:
        return 4;
    case HAT:
        return 5;
    case AND:
        return 6;
    case EQEQ:
    case NE:
        return 7;
    case LANGLE:
    case RANGLE:
    case LE:
    case GE:
        return 8;
    case LTLT:
    case GTGT:
        return 9;
    case PLUS:
    case MINUS:
        return 10;
    case STAR:
    case SLASH:
    case PERCENT:
        return 11;
    default:
        return 0;
    }
}

class ParserContext
{
public:

    inline ParserContext(
            const QByteArray & text,
            const Symbols & symbols,
            const QVector<int > & lineStarts,
            const QVector<bool > & directiveLines,
            const QVector<int > & matches,
            FormatLanguage::Id language,
            AstArena *arena,
            const FormatDocument *document)
        : m_text(text)
        , m_symbols(symbols)
        , m_lineStarts(lineStarts)
        , m_directiveLines(directiveLines)
        , m_matches(matches)
        , m_language(language)
        , m_arena(arena)
        , m_document(document)
    {
    }

    inline AstNode *parseTranslationUnit(
            int firstTok,
            int lastTok,
            AstNode::Kind containerKind)
    {
        AstNode *unit = m_arena->createNode(containerKind);
        // Sets span from valid token bounds, else covers the full file text.
        if (firstTok <= lastTok
            && firstTok >= 0
            && lastTok < m_symbols.size()
        ) {
            this->setTokenSpan(unit, firstTok, lastTok);
        } else {
            // Covers empty or whole-file containers across `[0, m_text.size())`.
            unit->setSpan(0, m_text.size(), -1, -1);
        }

        int i = firstTok;
        // Dispatches each top-level construct within `[firstTok, lastTok]`.
        while (i <= lastTok) {
            // Parses contiguous preprocessor directive tokens as a single node.
            if (this->isDirectiveToken(i)) {
                unit->addChild(this->parseDirective(i, lastTok, &i));
                continue;
            }
            const Token tok = this->tokenAt(i);
            // Skips stray empty top-level semicolons between declarations.
            if (tok == SEMIC) {
                ++i;
                continue;
            }
            // Parses standalone `{ ... }` compound blocks at the current level.
            if (tok == LBRACE) {
                const int close = this->matchToken(i, lastTok);
                // Attaches balanced compound blocks and skips past closing `}`.
                if (close > i) {
                    unit->addChild(this->parseCompound(i, close));
                    i = close + 1;
                    continue;
                }
            }
            // Parses `namespace ... { ... }` blocks, excluding `using`.
            if (tok == NAMESPACE && this->tokenAt(i - 1) != USING) {
                unit->addChild(this->parseNamespace(i, lastTok, &i));
                continue;
            }
            // Parses linkage blocks such as `extern "C" { ... }`.
            if (tok == EXTERN && this->tokenAt(i + 1) == STRING_LITERAL) {
                unit->addChild(this->parseLinkageSpec(i, lastTok, &i));
                continue;
            }
            // Parses `template <...> ...` parameterized declarations.
            if (tok == TEMPLATE && this->tokenAt(i + 1) == LANGLE) {
                unit->addChild(this->parseTemplateDecl(i, lastTok, &i));
                continue;
            }
            // Attempts parsing class, struct, union, or enum declarations.
            if (tok == CLASS
                || tok == STRUCT
                || tok == UNION
                || tok == ENUM
            ) {
                AstNode *cls = this->tryParseClassOrEnum(i, lastTok, &i);
                // Uses the class or enum AST when not an
                // elaborated return type.
                if (cls) {
                    unit->addChild(cls);
                    continue;
                }
            }
            // Attempts parsing `public:`, `private:`, or slot access labels.
            if (containerKind == AstNode::ClassDecl
                && isAccessKeyword(tok)
            ) {
                AstNode *acc = this->tryParseAccessSpec(i, lastTok, &i);
                // Emits the access specifier node when followed by `:`.
                if (acc) {
                    unit->addChild(acc);
                    continue;
                }
            }
            // Parses Qt class meta-object macros such as `Q_OBJECT`.
            if (isQtMacroToken(tok)
                && tok != Q_SIGNALS_TOKEN
                && tok != Q_SLOTS_TOKEN
                && tok != Q_SIGNAL_TOKEN
                && tok != Q_SLOT_TOKEN
                && tok != Q_INVOKABLE_TOKEN
                && tok != Q_SCRIPTABLE_TOKEN
                && tok != Q_MOC_COMPAT_TOKEN
            ) {
                unit->addChild(this->parseQtMacro(i, lastTok, &i));
                continue;
            }
            // Parses `typedef` or `using` type aliases and declarations.
            if (tok == TYPEDEF || tok == USING) {
                unit->addChild(this->parseTypedefOrUsing(i, lastTok, &i));
                continue;
            }
            AstNode *declOrStmt = this->parseDeclarationOrStatement(
                i,
                lastTok,
                &i,
                containerKind == AstNode::CompoundStmt
            );
            unit->addChild(declOrStmt);
        }
        return unit;
    }

private:

    inline Token tokenAt(int index) const
    {
        return (index >= 0 && index < m_symbols.size())
            ? m_symbols.at(index).token : NOTOKEN;
    }

    inline int tokenLine(int index) const
    {
        return (index >= 0 && index < m_symbols.size())
            ? m_symbols.at(index).lineNum : 0;
    }

    inline int tokenStart(int index) const
    {
        return (index >= 0 && index < m_symbols.size())
            ? m_symbols.at(index).from : 0;
    }

    inline int tokenEnd(int index) const
    {
        return (index >= 0 && index < m_symbols.size())
            ? (m_symbols.at(index).from + m_symbols.at(index).len) : 0;
    }

    inline bool isDirectiveToken(int index) const
    {
        const int line = this->tokenLine(index);
        return line > 0
            && line < m_directiveLines.size()
            && m_directiveLines.at(line);
    }

    inline void setTokenSpan(
            AstNode *node,
            int firstTok,
            int lastTok
        ) const
    {
        // Skips span assignment when the token bounds are empty or invalid.
        if (firstTok < 0
            || lastTok < firstTok
            || lastTok >= m_symbols.size()
        ) {
            return;
        }
        node->setSpan(
            this->tokenStart(firstTok),
            this->tokenEnd(lastTok),
            firstTok,
            lastTok
        );
    }

    inline int matchToken(
            int openTok,
            int limitTok
        ) const
    {
        // Reuses precomputed bracket matches when within `limitTok`.
        if (openTok >= 0 && openTok < m_matches.size()) {
            const int paired = m_matches.at(openTok);
            // Accepts the cached closing delimiter when strictly inside limit.
            if (paired > openTok && paired <= limitTok) {
                return paired;
            }
        }
        const Token open = this->tokenAt(openTok);
        Token close = RPAREN;
        // Picks the closing token paired with `open`.
        if (open == LBRACE) {
            close = RBRACE;
        } else if (open == LBRACK) {
            // Pairs square brackets `[` with `]`.
            close = RBRACK;
        }
        int depth = 1;
        // Scans forward counting matching openers and closers up to `limitTok`.
        for (int k = openTok + 1; k <= limitTok; ++k) {
            // Skips tokens belonging to preprocessor directives.
            if (this->isDirectiveToken(k)) {
                continue;
            }
            const Token t = this->tokenAt(k);
            // Tracks nested opener depth until returning to depth 0.
            if (t == open) {
                ++depth;
            } else if (t == close) {
                // Pops one level on matching closer and returns when balanced.
                --depth;
                // Returns the closing token index once nesting balances at 0.
                if (depth == 0) {
                    return k;
                }
            }
        }
        return -1;
    }

    inline int skipTemplateArgs(
            int langleTok,
            int limitTok
        ) const
    {
        // Requires `langleTok` to start on `<`.
        if (this->tokenAt(langleTok) != LANGLE) {
            return -1;
        }
        int depth = 0;
        int parenDepth = 0;
        // Balances nested `<...>` outside `(...)` and `[...]` up to `limit`.
        for (int k = langleTok; k <= limitTok; ++k) {
            const Token t = this->tokenAt(k);
            // Counts parens and brackets so `<` inside them is ignored.
            if (t == LPAREN || t == LBRACK) {
                ++parenDepth;
            } else if ((t == RPAREN || t == RBRACK) && parenDepth > 0) {
                // Exits one level of parenthesized or subscripted grouping.
                --parenDepth;
            } else if (parenDepth == 0) {
                // Evaluates top-level angle brackets and bailout terminators.
                if (t == LANGLE) {
                    // Enters another level of `<...>` template nesting.
                    ++depth;
                } else if (t == RANGLE) {
                    // Closes one template argument list level on `>`.
                    --depth;
                    // Returns `>` once outermost template brackets balance.
                    if (depth <= 0) {
                        return k;
                    }
                } else if (t == GTGT) {
                    // Closes two nested template levels at a fused `>>` token.
                    depth -= 2;
                    // Returns `>>` once outermost template brackets balance.
                    if (depth <= 0) {
                        return k;
                    }
                } else if (t == SEMIC || t == LBRACE || t == RBRACE) {
                    // Aborts when hitting `;`, `{`, or `}` without closing `>`.
                    return -1;
                }
            }
        }
        return -1;
    }

    inline AstNode *parseDirective(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        int endTok = startTok;
        // Consumes adjacent directive tokens belonging to the same directive.
        while (endTok + 1 <= limitTok
            && this->isDirectiveToken(endTok + 1)
        ) {
            ++endTok;
        }
        AstNode *dir = m_arena->createNode(AstNode::Directive);
        dir->name = m_symbols.at(startTok).lexem();
        this->setTokenSpan(dir, startTok, endTok);
        *nextTok = endTok + 1;
        return dir;
    }

    inline AstNode *parseNamespace(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        int k = startTok + 1;
        QByteArray nsName;
        // Accumulates the qualified namespace name before `{`, `=`, or `;`.
        while (k <= limitTok
            && this->tokenAt(k) != LBRACE
            && this->tokenAt(k) != EQ
            && this->tokenAt(k) != SEMIC
        ) {
            nsName.append(m_symbols.at(k).lexem());
            ++k;
        }
        // Parses brace-delimited `namespace` definition body when `{` follows.
        if (k <= limitTok && this->tokenAt(k) == LBRACE) {
            const int close = this->matchToken(k, limitTok);
            // Builds `NamespaceDecl` with parsed inner body when `{` closes.
            if (close > k) {
                AstNode *ns = m_arena->createNode(AstNode::NamespaceDecl);
                ns->name = nsName;
                ns->openToken = k;
                ns->closeToken = close;
                // Parses nested declarations inside non-empty namespace body.
                if (close - k > 1) {
                    ns->body = this->parseTranslationUnit(
                        k + 1,
                        close - 1,
                        AstNode::NamespaceDecl
                    );
                    ns->addChild(ns->body);
                }
                this->setTokenSpan(ns, startTok, close);
                *nextTok = close + 1;
                return ns;
            }
        }
        return this->parseRawStatement(
            startTok,
            limitTok,
            nextTok,
            AstNode::NamespaceDecl
        );
    }

    inline AstNode *parseLinkageSpec(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        int k = startTok + 2;
        // Parses `extern "C" { ... }` when a brace follows the ABI string.
        if (k <= limitTok && this->tokenAt(k) == LBRACE) {
            const int close = this->matchToken(k, limitTok);
            // Builds `LinkageSpec` when `{` matches `}` inside the range.
            if (close > k) {
                AstNode *link = m_arena->createNode(AstNode::LinkageSpec);
                link->name = m_symbols.at(startTok + 1).lexem();
                link->openToken = k;
                link->closeToken = close;
                // Parses inner declarations when the linkage body is non-empty.
                if (close - k > 1) {
                    link->body = this->parseTranslationUnit(
                        k + 1,
                        close - 1,
                        AstNode::LinkageSpec
                    );
                    link->addChild(link->body);
                }
                this->setTokenSpan(link, startTok, close);
                *nextTok = close + 1;
                return link;
            }
        }
        return this->parseRawStatement(
            startTok,
            limitTok,
            nextTok,
            AstNode::LinkageSpec
        );
    }

    inline AstNode *parseTemplateDecl(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        const int rangle = this->skipTemplateArgs(startTok + 1, limitTok);
        // Falls back to a raw statement if `<...>` does not close cleanly.
        if (rangle < 0 || rangle >= limitTok) {
            return this->parseRawStatement(
                startTok,
                limitTok,
                nextTok,
                AstNode::TemplateDecl
            );
        }
        int innerNext = rangle + 1;
        AstNode *inner = Q_NULLPTR;
        const Token after = this->tokenAt(rangle + 1);
        // Parses templated class, enum, alias, or function declarations.
        if (after == CLASS
            || after == STRUCT
            || after == UNION
            || after == ENUM
        ) {
            inner = this->tryParseClassOrEnum(
                rangle + 1,
                limitTok,
                &innerNext
            );
        } else if (after == USING || after == TYPEDEF) {
            // Parses `template <...> using ...` or `typedef` declarations.
            inner = this->parseTypedefOrUsing(
                rangle + 1,
                limitTok,
                &innerNext
            );
        }
        // Parses the remaining templated declaration when not class or alias.
        if ( ! inner) {
            inner = this->parseDeclarationOrStatement(
                rangle + 1,
                limitTok,
                &innerNext,
                false
            );
        }
        AstNode *tpl = m_arena->createNode(AstNode::TemplateDecl);
        tpl->openToken = startTok + 1;
        tpl->closeToken = rangle;
        tpl->inner = inner;
        tpl->addChild(inner);
        this->setTokenSpan(tpl, startTok, innerNext - 1);
        *nextTok = innerNext;
        return tpl;
    }

    inline AstNode *tryParseClassOrEnum(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        const Token key = this->tokenAt(startTok);
        bool isClass = key == CLASS
            || key == STRUCT
            || key == UNION
            || key == ENUM;
        // Requires a `class`, `struct`, `union`, or `enum` keyword at start.
        if ( ! isClass) {
            return Q_NULLPTR;
        }
        // Scans header until `;` (forward decl / elaborated type) or `{`
        // unless `(` appears before `{` (e.g. function returning `struct S`).
        int k = startTok + 1;
        QByteArray className;
        int parenDepth = 0;
        // Inspects the header tokens to capture `className`
        // and find `{` or `;`.
        while (k <= limitTok) {
            const Token t = this->tokenAt(k);
            // Bails out on unnested `(` (function returning elaborated type).
            if (t == LPAREN) {
                ++parenDepth;
                // Aborts class parsing when `(` appears in a non-enum head.
                if (parenDepth == 1 && key != ENUM) {
                    return Q_NULLPTR;
                }
            } else if (t == RPAREN && parenDepth > 0) {
                // Exits one parenthesized group inside the header.
                --parenDepth;
            } else if (parenDepth == 0) {
                // Stops at `{` body, emits forward `;`, or captures the name.
                if (t == LBRACE) {
                    // Reached the opening brace of the class or enum body.
                    break;
                }
                // Builds a forward declaration node when `;` ends the header.
                if (t == SEMIC) {
                    AstNode *fwd = m_arena->createNode(AstNode::ClassDecl);
                    fwd->name = className;
                    fwd->isEnum = (key == ENUM);
                    fwd->isForward = true;
                    this->setTokenSpan(fwd, startTok, k);
                    *nextTok = k + 1;
                    return fwd;
                }
                // Bails out on `=` (variable initialized from elaborated type).
                if (t == EQ && key != ENUM) {
                    return Q_NULLPTR;
                }
                // Captures the declared tag name right before
                // `:`, `{`, `;`, final.
                if (className.isEmpty()
                    && t == IDENTIFIER
                    && (this->tokenAt(k + 1) == COLON
                        || this->tokenAt(k + 1) == LBRACE
                        || this->tokenAt(k + 1) == SEMIC
                        || (this->tokenAt(k + 1) == IDENTIFIER
                            && m_symbols.at(k + 1).lexem() == "final"
                        )
                    )
                ) {
                    className = m_symbols.at(k).lexem();
                }
            }
            ++k;
        }
        // Aborts when the header never reached a body opening `{`.
        if (k > limitTok || this->tokenAt(k) != LBRACE) {
            return Q_NULLPTR;
        }
        const int close = this->matchToken(k, limitTok);
        // Aborts when the body opening `{` has no matching `}`.
        if (close <= k) {
            return Q_NULLPTR;
        }
        int endTok = close;
        // Includes the trailing `;` ending the class or enum declaration.
        if (endTok + 1 <= limitTok && this->tokenAt(endTok + 1) == SEMIC) {
            ++endTok;
        }
        AstNode *cls = m_arena->createNode(AstNode::ClassDecl);
        cls->name = className;
        cls->isEnum = (key == ENUM);
        cls->openToken = k;
        cls->closeToken = close;
        // Parses nested members inside non-empty class, struct, or union body.
        if (key != ENUM && close - k > 1) {
            cls->body = this->parseTranslationUnit(
                k + 1,
                close - 1,
                AstNode::ClassDecl
            );
            cls->addChild(cls->body);
        }
        this->setTokenSpan(cls, startTok, endTok);
        *nextTok = endTok + 1;
        return cls;
    }

    inline AstNode *tryParseAccessSpec(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        int k = startTok + 1;
        // Advances past optional `slots` keyword after access specifier.
        if (k <= limitTok && this->tokenAt(k) == SLOTS) {
            ++k;
        }
        // Advances past optional `Q_SLOTS` macro after access specifier.
        if (k <= limitTok && this->tokenAt(k) == Q_SLOTS_TOKEN) {
            ++k;
        }
        // Emits `AccessSpec` when `:` closes the access label.
        if (k <= limitTok && this->tokenAt(k) == COLON) {
            AstNode *spec = m_arena->createNode(AstNode::AccessSpec);
            spec->opToken = startTok;
            this->setTokenSpan(spec, startTok, k);
            *nextTok = k + 1;
            return spec;
        }
        return Q_NULLPTR;
    }

    inline AstNode *parseQtMacro(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        int endTok = startTok;
        // Includes optional `(...)` arguments after Qt meta-object macro.
        if (startTok + 1 <= limitTok
            && this->tokenAt(startTok + 1) == LPAREN
        ) {
            const int close = this->matchToken(startTok + 1, limitTok);
            // Extends span through closing `)` when balanced.
            if (close > startTok + 1) {
                endTok = close;
            }
        }
        AstNode *macro = m_arena->createNode(AstNode::QtMacroDecl);
        macro->name = m_symbols.at(startTok).lexem();
        this->setTokenSpan(macro, startTok, endTok);
        *nextTok = endTok + 1;
        return macro;
    }

    inline AstNode *parseTypedefOrUsing(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        int endTok = startTok;
        int depth = 0;
        // Advances across balanced groups to the `;` ending `typedef`/`using`.
        while (endTok <= limitTok) {
            const Token t = this->tokenAt(endTok);
            // Tracks bracket depth or exits at top-level semicolon.
            if (t == LPAREN || t == LBRACK || t == LBRACE) {
                ++depth;
            } else if ((t == RPAREN
                    || t == RBRACK
                    || t == RBRACE
                )
                && depth > 0
            ) {
                // Pops one nesting level on matching closing delimiter.
                --depth;
            } else if (depth == 0 && t == SEMIC) {
                // Stops at top-level semicolon ending the alias declaration.
                break;
            }
            ++endTok;
        }
        // Clamps `endTok` inside `limitTok` when hitting container end.
        if (endTok > limitTok) {
            endTok = limitTok;
        }
        AstNode *decl = m_arena->createNode(AstNode::TypedefUsingDecl);
        this->setTokenSpan(decl, startTok, endTok);
        *nextTok = endTok + 1;
        return decl;
    }

    inline AstNode *parseDeclarationOrStatement(
            int startTok,
            int limitTok,
            int *nextTok,
            bool insideBlock)
    {
        const Token tok = this->tokenAt(startTok);
        // Dispatches control-flow statements when inside a compound body.
        if (insideBlock) {
            // Parses `if (...) ... [else ...]`.
            if (tok == IF) {
                return this->parseIfStmt(startTok, limitTok, nextTok);
            }
            // Parses `for (...) ...`.
            if (tok == FOR) {
                return this->parseForStmt(startTok, limitTok, nextTok);
            }
            // Parses `while (...) ...`.
            if (tok == WHILE) {
                return this->parseWhileStmt(startTok, limitTok, nextTok);
            }
            // Parses `do ... while (...);`.
            if (tok == DO) {
                return this->parseDoWhileStmt(startTok, limitTok, nextTok);
            }
            // Parses `switch (...) { ... }`.
            if (tok == SWITCH) {
                return this->parseSwitchStmt(startTok, limitTok, nextTok);
            }
            // Parses `try { ... } catch (...) { ... }`.
            if (tok == TRY) {
                return this->parseTryStmt(startTok, limitTok, nextTok);
            }
            // Parses a macro-prefixed block such as `QT_TRY { ... }`.
            if (tok == IDENTIFIER
                && this->isMacroBlock(startTok)
                && this->macroBlockBrace(startTok, limitTok) > startTok
            ) {
                return this->parseMacroBlockStmt(startTok, limitTok, nextTok);
            }
            // Parses `return [expr];`.
            if (tok == RETURN) {
                return this->parseReturnStmt(startTok, limitTok, nextTok);
            }
            // Parses `case <expr>:` and `default:` labels inside switches.
            if (tok == CASE || tok == DEFAULT) {
                return this->parseCaseLabel(startTok, limitTok, nextTok);
            }
        }

        // Checks whether this span opens a top-level / member function decl
        // or definition (has a top-level `(params)` before `;` or `=`).
        int parenOpen = -1;
        int eqBeforeParen = -1;
        int depth = 0;
        int scan = startTok;
        // Scans ahead for an unparenthesized `(` or `=` before `;` or `{`.
        for (; scan <= limitTok; ++scan) {
            // Stops scanning if a preprocessor directive interrupts the head.
            if (this->isDirectiveToken(scan)) {
                break;
            }
            const Token t = this->tokenAt(scan);
            // Stops scanning at statement or brace delimiters.
            if (t == SEMIC || t == LBRACE || t == RBRACE) {
                break;
            }
            // Steps past `operator()` so its call paren is not parameter list.
            if (t == OPERATOR
                && scan + 2 <= limitTok
                && this->tokenAt(scan + 1) == LPAREN
                && this->tokenAt(scan + 2) == RPAREN
            ) {
                scan += 2;
                continue;
            }
            // Jumps over `[...]` attribute blocks preceding the declarator.
            if (t == LBRACK) {
                const int rbrack = this->matchToken(scan, limitTok);
                // Skips balanced `[...]` spans in one step.
                if (rbrack > scan) {
                    scan = rbrack;
                    continue;
                }
            }
            // Records parameter list opener at depth 0 or assignment before it.
            if (t == LPAREN) {
                // Captures the first `(` unless preceded by `=` or `if (`.
                if (depth == 0) {
                    // Distinguishes declarator `(` from RHS init or `if`.
                    if (eqBeforeParen < 0
                        && scan > startTok
                        && ! (insideBlock
                            && this->tokenAt(scan - 1) == IF
                        )
                    ) {
                        parenOpen = scan;
                    }
                    break;
                }
                ++depth;
            } else if (t == EQ) {
                // Marks `=` before `(` so initializations parse as `ExprStmt`.
                eqBeforeParen = scan;
                break;
            }
        }

        // Checks trailing qualifiers after `(...)` to confirm a function decl.
        if (parenOpen > startTok) {
            const int parenClose = this->matchToken(parenOpen, limitTok);
            // Scans past trailing `const`, initializers, and return arrows.
            if (parenClose > parenOpen) {
                // Checks whether token after qualifiers is `{` or `;`.
                int k = parenClose + 1;
                int colonTok = -1;
                bool hasArrowReturn = false;
                // Walks trailing declaration qualifiers until `;`, `{`, or `}`.
                while (k <= limitTok) {
                    // Stops scanning at preprocessor directives.
                    if (this->isDirectiveToken(k)) {
                        break;
                    }
                    const Token t = this->tokenAt(k);
                    // Stops at body `{` or declaration `;`.
                    if (t == SEMIC || t == LBRACE) {
                        break;
                    }
                    // Records ctor initializer `:` or skips trailing groups.
                    if (t == COLON && colonTok < 0) {
                        colonTok = k;
                    } else if (t == ARROW) {
                        // Notes trailing return type arrow `->`.
                        hasArrowReturn = true;
                    } else if (t == LPAREN || t == LBRACE) {
                        // Skips matched groups such as `noexcept(...)` or `{}`.
                        const int paired = this->matchToken(k, limitTok);
                        // Jumps to matching closing token when found.
                        if (paired > k) {
                            k = paired;
                        }
                    } else if (t == RBRACE) {
                        // Stops before enclosing container closing brace.
                        break;
                    }
                    ++k;
                }
                // Parses as `FunctionDecl` outside blocks when
                // `{` or `;` ends it.
                if ( ! insideBlock
                    && k <= limitTok
                    && (this->tokenAt(k) == LBRACE
                        || this->tokenAt(k) == SEMIC
                    )
                ) {
                    Q_UNUSED(hasArrowReturn);
                    return this->parseFunctionDecl(
                        startTok,
                        parenOpen,
                        parenClose,
                        colonTok,
                        k,
                        limitTok,
                        nextTok
                    );
                }
            }
        }

        // Otherwise parses statement / expression up to `;`.
        return this->parseExprStatement(startTok, limitTok, nextTok);
    }

    inline AstNode *parseFunctionDecl(
            int startTok,
            int parenOpen,
            int parenClose,
            int colonTok,
            int termTok,
            int limitTok,
            int *nextTok)
    {
        AstNode *fn = m_arena->createNode(AstNode::FunctionDecl);
        fn->openToken = parenOpen;
        fn->closeToken = parenClose;
        fn->opToken = colonTok;

        // Detects `inline` specifier anywhere in the declaration prefix.
        for (int k = startTok; k < parenOpen; ++k) {
            // Marks function node inline when `inline` precedes parameter list.
            if (this->tokenAt(k) == INLINE) {
                fn->isInline = true;
            }
        }
        // Detects `const` qualifier between `)` and terminator `;` or `{`.
        for (int k = parenClose + 1; k < termTok; ++k) {
            // Marks method node const when `const` trails parameters.
            if (this->tokenAt(k) == CONST) {
                fn->isConst = true;
            }
        }

        // Parses comma-separated parameters. Splits parameter declarations
        // inside `(...)` when non-empty.
        if (parenClose - parenOpen > 1) {
            this->parseCommaItems(
                parenOpen + 1,
                parenClose - 1,
                AstNode::ParamDecl,
                &fn->items,
                fn
            );
        }

        // Parses constructor member initializers if `: init1, init2` exists.
        // Splits ctor initializer clauses between `:` and `{`.
        if (colonTok > parenClose && termTok > colonTok) {
            this->parseCommaItems(
                colonTok + 1,
                termTok - 1,
                AstNode::CtorInitializer,
                &fn->initializers,
                fn
            );
        }

        int endTok = termTok;
        // Parses the function compound body when `termTok` is `{`.
        if (this->tokenAt(termTok) == LBRACE) {
            const int bodyClose = this->matchToken(termTok, limitTok);
            // Attaches the compound body AST when its `{` matches `}`.
            if (bodyClose > termTok) {
                fn->body = this->parseCompound(termTok, bodyClose);
                fn->addChild(fn->body);
                endTok = bodyClose;
            }
        }
        this->setTokenSpan(fn, startTok, endTok);
        *nextTok = endTok + 1;
        return fn;
    }

    inline void parseCommaItems(
            int firstTok,
            int lastTok,
            AstNode::Kind itemKind,
            QVector<AstNode * > *out,
            AstNode *owner)
    {
        int itemStart = firstTok;
        int parenDepth = 0;
        int angleDepth = 0;
        int braceDepth = 0;
        // Splits `[firstTok, lastTok]` at top-level `,` outside brackets.
        for (int k = firstTok; k <= lastTok; ++k) {
            const Token t = this->tokenAt(k);
            // Tracks nesting across `()`, `[]`, `{}`, and `<...>` until `,`.
            if (t == LPAREN || t == LBRACK) {
                ++parenDepth;
            } else if ((t == RPAREN || t == RBRACK) && parenDepth > 0) {
                // Exits one parenthesized or subscripted level.
                --parenDepth;
            } else if (t == LBRACE) {
                // Enters one braced initializer level.
                ++braceDepth;
            } else if (t == RBRACE && braceDepth > 0) {
                // Exits one braced initializer level.
                --braceDepth;
            } else if (t == LANGLE && parenDepth == 0 && braceDepth == 0) {
                // Opens top-level template angle nesting.
                ++angleDepth;
            } else if ((t == RANGLE
                    || t == GTGT
                )
                && angleDepth > 0
                && parenDepth == 0
                && braceDepth == 0
            ) {
                // Closes 1 or 2 open template angle levels cleanly.
                angleDepth = qMax(0, angleDepth - (t == GTGT ? 2 : 1));
            } else if (t == COMMA
                && parenDepth == 0
                && angleDepth == 0
                && braceDepth == 0
            ) {
                // Emits the item ending just before this top-level comma.
                if (k > itemStart) {
                    AstNode *item = (itemKind == AstNode::RawSpan)
                        ? this->parseExpression(itemStart, k - 1)
                        : this->makeSpanNode(itemKind, itemStart, k - 1);
                    out->append(item);
                    owner->addChild(item);
                }
                itemStart = k + 1;
            }
        }
        // Emits the final comma-delimited item up to `lastTok` when non-empty.
        if (itemStart <= lastTok) {
            AstNode *item = (itemKind == AstNode::RawSpan)
                ? this->parseExpression(itemStart, lastTok)
                : this->makeSpanNode(itemKind, itemStart, lastTok);
            out->append(item);
            owner->addChild(item);
        }
    }

    inline AstNode *parseCompound(
            int openBrace,
            int closeBrace)
    {
        AstNode *block = this->parseTranslationUnit(
            openBrace + 1,
            closeBrace - 1,
            AstNode::CompoundStmt
        );
        block->openToken = openBrace;
        block->closeToken = closeBrace;
        block->isBlock = true;
        this->setTokenSpan(block, openBrace, closeBrace);
        return block;
    }

    inline AstNode *parseStatement(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        // Returns null when no tokens remain before `limitTok`.
        if (startTok > limitTok) {
            *nextTok = limitTok + 1;
            return Q_NULLPTR;
        }
        // Parses a braced block `{ ... }` directly as `CompoundStmt`.
        if (this->tokenAt(startTok) == LBRACE) {
            const int close = this->matchToken(startTok, limitTok);
            // Advances past the matched closing `}` after parsing block.
            if (close > startTok) {
                *nextTok = close + 1;
                return this->parseCompound(startTok, close);
            }
        }
        return this->parseDeclarationOrStatement(
            startTok,
            limitTok,
            nextTok,
            true
        );
    }

    inline AstNode *parseIfStmt(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        int lparen = startTok + 1;
        // Advances over optional `constexpr` token to the `(` of `if (...)`.
        while (lparen <= limitTok
            && this->tokenAt(lparen) != LPAREN
            && this->tokenAt(lparen) != LBRACE
            && this->tokenAt(lparen) != SEMIC
        ) {
            ++lparen;
        }
        const int rparen = (lparen <= limitTok
            && this->tokenAt(lparen) == LPAREN)
            ? this->matchToken(lparen, limitTok) : -1;
        // Falls back to a raw statement if `if (...)` is unmatched.
        if (rparen < 0) {
            return this->parseRawStatement(
                startTok,
                limitTok,
                nextTok,
                AstNode::IfStmt
            );
        }

        AstNode *stmt = m_arena->createNode(AstNode::IfStmt);
        stmt->openToken = lparen;
        stmt->closeToken = rparen;
        // Parses the condition expression inside `if (...)`.
        if (rparen - lparen > 1) {
            stmt->cond = this->parseExpression(lparen + 1, rparen - 1);
            stmt->addChild(stmt->cond);
        }
        int cursor = rparen + 1;
        // Skips preprocessor directives between `)` and the `then` branch.
        while (cursor <= limitTok && this->isDirectiveToken(cursor)) {
            ++cursor;
        }
        // Parses the `then` branch statement following `)`.
        if (cursor <= limitTok) {
            stmt->body = this->parseStatement(cursor, limitTok, &cursor);
            stmt->addChild(stmt->body);
        }
        int afterElse = cursor;
        // Skips preprocessor directives between the `then` body and `else`.
        while (afterElse <= limitTok
            && this->isDirectiveToken(afterElse)
        ) {
            ++afterElse;
        }
        // Parses an attached `else` branch statement when `else` follows.
        if (afterElse <= limitTok && this->tokenAt(afterElse) == ELSE) {
            int elseStart = afterElse + 1;
            // Skips directives between `else` and the branch statement.
            while (elseStart <= limitTok
                && this->isDirectiveToken(elseStart)
            ) {
                ++elseStart;
            }
            // Parses the `else` branch body when tokens remain.
            if (elseStart <= limitTok) {
                stmt->elseBranch = this->parseStatement(
                    elseStart,
                    limitTok,
                    &cursor
                );
                stmt->addChild(stmt->elseBranch);
            }
        }
        const int endTok = qMax(startTok, cursor - 1);
        this->setTokenSpan(stmt, startTok, endTok);
        *nextTok = cursor;
        return stmt;
    }

    inline AstNode *parseForStmt(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        const int lparen = startTok + 1;
        const int rparen = (lparen <= limitTok
            && this->tokenAt(lparen) == LPAREN)
            ? this->matchToken(lparen, limitTok) : -1;
        // Falls back to a raw statement if the `for (...)` paren is missing.
        if (rparen < 0) {
            return this->parseRawStatement(
                startTok,
                limitTok,
                nextTok,
                AstNode::ForStmt
            );
        }
        AstNode *stmt = m_arena->createNode(AstNode::ForStmt);
        stmt->openToken = lparen;
        stmt->closeToken = rparen;
        // Captures non-empty header clauses inside `for (...)` as `RawSpan`.
        if (rparen - lparen > 1) {
            stmt->cond = this->makeSpanNode(
                AstNode::RawSpan,
                lparen + 1,
                rparen - 1
            );
            stmt->addChild(stmt->cond);
        }
        int cursor = rparen + 1;
        // Parses the loop body statement when tokens follow `)`.
        if (cursor <= limitTok) {
            stmt->body = this->parseStatement(cursor, limitTok, &cursor);
            stmt->addChild(stmt->body);
        }
        this->setTokenSpan(stmt, startTok, qMax(startTok, cursor - 1));
        *nextTok = cursor;
        return stmt;
    }

    inline AstNode *parseWhileStmt(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        const int lparen = startTok + 1;
        const int rparen = (lparen <= limitTok
            && this->tokenAt(lparen) == LPAREN)
            ? this->matchToken(lparen, limitTok) : -1;
        // Falls back to a raw statement if `while (...)` lacks a match.
        if (rparen < 0) {
            return this->parseRawStatement(
                startTok,
                limitTok,
                nextTok,
                AstNode::WhileStmt
            );
        }
        AstNode *stmt = m_arena->createNode(AstNode::WhileStmt);
        stmt->openToken = lparen;
        stmt->closeToken = rparen;
        // Parses the non-empty condition expression inside `while (...)`.
        if (rparen - lparen > 1) {
            stmt->cond = this->parseExpression(lparen + 1, rparen - 1);
            stmt->addChild(stmt->cond);
        }
        int cursor = rparen + 1;
        // Parses the loop body statement following the closing `)`.
        if (cursor <= limitTok) {
            stmt->body = this->parseStatement(cursor, limitTok, &cursor);
            stmt->addChild(stmt->body);
        }
        this->setTokenSpan(stmt, startTok, qMax(startTok, cursor - 1));
        *nextTok = cursor;
        return stmt;
    }

    inline AstNode *parseDoWhileStmt(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        AstNode *stmt = m_arena->createNode(AstNode::WhileStmt);
        stmt->isDoWhile = true;
        int cursor = startTok + 1;
        // Parses the loop body immediately following `do`.
        if (cursor <= limitTok) {
            stmt->body = this->parseStatement(cursor, limitTok, &cursor);
            stmt->addChild(stmt->body);
        }
        // Parses the trailing `while (cond);` footer when present after body.
        if (cursor <= limitTok && this->tokenAt(cursor) == WHILE) {
            const int lparen = cursor + 1;
            const int rparen = (lparen <= limitTok
                && this->tokenAt(lparen) == LPAREN)
                ? this->matchToken(lparen, limitTok) : -1;
            // Captures the condition span and optional `;` terminator.
            if (rparen > lparen) {
                stmt->openToken = lparen;
                stmt->closeToken = rparen;
                // Parses the non-empty trailing `while` condition expression.
                if (rparen - lparen > 1) {
                    stmt->cond = this->parseExpression(
                        lparen + 1,
                        rparen - 1
                    );
                    stmt->addChild(stmt->cond);
                }
                cursor = rparen + 1;
                // Consumes the trailing semicolon after `do { ... } while ()`.
                if (cursor <= limitTok && this->tokenAt(cursor) == SEMIC) {
                    ++cursor;
                }
            }
        }
        this->setTokenSpan(stmt, startTok, qMax(startTok, cursor - 1));
        *nextTok = cursor;
        return stmt;
    }

    inline AstNode *parseSwitchStmt(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        const int lparen = startTok + 1;
        const int rparen = (lparen <= limitTok
            && this->tokenAt(lparen) == LPAREN)
            ? this->matchToken(lparen, limitTok) : -1;
        // Falls back to a raw statement if `switch (...)` is incomplete.
        if (rparen < 0) {
            return this->parseRawStatement(
                startTok,
                limitTok,
                nextTok,
                AstNode::SwitchStmt
            );
        }
        AstNode *stmt = m_arena->createNode(AstNode::SwitchStmt);
        stmt->openToken = lparen;
        stmt->closeToken = rparen;
        // Parses the non-empty switch selector inside parentheses.
        if (rparen - lparen > 1) {
            stmt->cond = this->parseExpression(lparen + 1, rparen - 1);
            stmt->addChild(stmt->cond);
        }
        int cursor = rparen + 1;
        // Parses the compound statement holding switch cases.
        if (cursor <= limitTok) {
            stmt->body = this->parseStatement(cursor, limitTok, &cursor);
            stmt->addChild(stmt->body);
        }
        this->setTokenSpan(stmt, startTok, qMax(startTok, cursor - 1));
        *nextTok = cursor;
        return stmt;
    }

    inline bool isMacroBlock(int index) const
    {
        if ( ! m_document || this->tokenAt(index) != IDENTIFIER) {
            return false;
        }
        if (m_document->isMacroKnown(index + 1, IDENTIFIER)) {
            return m_document->isMacroBlock(index + 1, IDENTIFIER);
        }
        // Qt control macros retain their block role without visible headers.
        const QByteArray name = m_symbols.at(index).lexem();
        return name == "QT_TRY" || name == "QT_CATCH";
    }

    inline int macroBlockBrace(
            int startTok,
            int limitTok) const
    {
        int cursor = startTok;
        // Finds the `{` that opens a macro-prefixed block.
        while (cursor <= limitTok) {
            const Token token = this->tokenAt(cursor);
            if (token == LBRACE) {
                const int close = this->matchToken(cursor, limitTok);
                return close > cursor ? cursor : -1;
            }
            if (token == LPAREN) {
                const int close = this->matchToken(cursor, limitTok);
                if (close <= cursor) {
                    return -1;
                }
                cursor = close + 1;
                continue;
            }
            if (token == IDENTIFIER
                || token == CONST
                || token == VOLATILE
            ) {
                ++cursor;
                continue;
            }
            return -1;
        }
        return -1;
    }

    inline AstNode *parseMacroBlockStmt(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        AstNode *stmt = m_arena->createNode(AstNode::MacroBlock);
        int open = this->macroBlockBrace(startTok, limitTok);
        int close = this->matchToken(open, limitTok);
        AstNode *body = this->parseCompound(open, close);
        stmt->body = body;
        stmt->addChild(body);
        int endTok = close;
        int cursor = close + 1;
        // Parses trailing macro blocks such as `QT_CATCH(...) { ... }`.
        while (cursor <= limitTok
            && this->tokenAt(cursor) == IDENTIFIER
            && this->isMacroBlock(cursor)
        ) {
            const int handlerOpen = this->macroBlockBrace(cursor, limitTok);
            if (handlerOpen <= cursor) {
                break;
            }
            const int handlerClose = this->matchToken(handlerOpen, limitTok);
            if (handlerClose <= handlerOpen) {
                break;
            }
            AstNode *handler = this->parseCompound(
                handlerOpen,
                handlerClose
            );
            stmt->items.append(handler);
            stmt->addChild(handler);
            endTok = handlerClose;
            cursor = handlerClose + 1;
        }
        this->setTokenSpan(stmt, startTok, endTok);
        *nextTok = endTok + 1;
        return stmt;
    }

    inline AstNode *parseTryStmt(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        AstNode *stmt = m_arena->createNode(AstNode::TryStmt);
        int cursor = startTok + 1;
        // Parses the guarded compound body following `try`.
        if (cursor <= limitTok) {
            stmt->body = this->parseStatement(cursor, limitTok, &cursor);
            stmt->addChild(stmt->body);
        }
        // Attaches every consecutive `catch (...) { ... }` handler block.
        while (cursor <= limitTok && this->tokenAt(cursor) == CATCH) {
            int catchEnd = cursor + 1;
            // Steps over the `catch (...)` parameter list when parenthesized.
            if (catchEnd <= limitTok
                && this->tokenAt(catchEnd) == LPAREN
            ) {
                const int rparen = this->matchToken(catchEnd, limitTok);
                // Advances past the matched closing `)` of `catch`.
                if (rparen > catchEnd) {
                    catchEnd = rparen + 1;
                }
            }
            // Parses the handler block body or aborts on malformed `catch`.
            if (catchEnd <= limitTok
                && this->tokenAt(catchEnd) == LBRACE
            ) {
                AstNode *catchBody = this->parseStatement(
                    catchEnd,
                    limitTok,
                    &catchEnd
                );
                stmt->items.append(catchBody);
                stmt->addChild(catchBody);
            } else {
                // Stops scanning handlers when no `{` block follows `catch`.
                break;
            }
            cursor = catchEnd;
        }
        this->setTokenSpan(stmt, startTok, qMax(startTok, cursor - 1));
        *nextTok = cursor;
        return stmt;
    }

    inline AstNode *parseReturnStmt(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        int endTok = startTok + 1;
        int depth = 0;
        // Scans forward to top-level `;` or enclosing block close `}`.
        while (endTok <= limitTok) {
            const Token t = this->tokenAt(endTok);
            // Tracks nested delimiter depth or terminates at depth zero.
            if (t == LPAREN || t == LBRACK || t == LBRACE) {
                ++depth;
            } else if ((t == RPAREN
                    || t == RBRACK
                    || t == RBRACE
                )
                && depth > 0
            ) {
                // Pops one nesting level on matching closing delimiter.
                --depth;
            } else if (depth == 0 && (t == SEMIC || t == RBRACE)) {
                // Stops at top-level semicolon or enclosing closing brace.
                break;
            }
            ++endTok;
        }
        AstNode *ret = m_arena->createNode(AstNode::ReturnStmt);
        // Parses the optional returned expression between `return` and `;`.
        if (endTok > startTok + 1) {
            ret->inner = this->parseExpression(startTok + 1, endTok - 1);
            ret->addChild(ret->inner);
        }
        const int spanEnd = (endTok <= limitTok
            && this->tokenAt(endTok) == SEMIC)
            ? endTok : (endTok - 1);
        this->setTokenSpan(ret, startTok, qMax(startTok, spanEnd));
        *nextTok = spanEnd + 1;
        return ret;
    }

    inline AstNode *parseCaseLabel(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        int k = startTok + 1;
        // Scans up to `:` or a recovery delimiter ending a label header.
        while (k <= limitTok
            && this->tokenAt(k) != COLON
            && this->tokenAt(k) != SEMIC
            && this->tokenAt(k) != LBRACE
        ) {
            ++k;
        }
        const int endTok = (k <= limitTok && this->tokenAt(k) == COLON)
            ? k : qMax(startTok, k - 1);
        AstNode *c = m_arena->createNode(AstNode::CaseStmt);
        c->isForward = (this->tokenAt(startTok) == DEFAULT);
        // Parses the constant expression of `case <expr>:` labels.
        if (endTok > startTok + 1 && ! c->isForward) {
            c->cond = this->parseExpression(startTok + 1, endTok - 1);
            c->addChild(c->cond);
        }
        this->setTokenSpan(c, startTok, endTok);
        *nextTok = endTok + 1;
        return c;
    }

    inline AstNode *parseExprStatement(
            int startTok,
            int limitTok,
            int *nextTok)
    {
        int endTok = startTok;
        int depth = 0;
        bool hasAssignmentOrParen = false;
        // Scans statement tokens until top-level `;` or block terminator.
        while (endTok <= limitTok) {
            const Token t = this->tokenAt(endTok);
            // Stops standalone tokens before a directive; skips inside calls.
            if (this->isDirectiveToken(endTok)) {
                // Splits off declaration tokens preceding `#...` directives.
                if (endTok > startTok
                    && ! hasAssignmentOrParen
                    && depth == 0
                ) {
                    --endTok;
                    break;
                }
                ++endTok;
                continue;
            }
            // Remembers `=` so multi-line initializers do not stop early.
            if (t == EQ) {
                hasAssignmentOrParen = true;
            }
            // Balances delimiters or exits at an unmatched close or semicolon.
            if (t == LPAREN || t == LBRACK || t == LBRACE) {
                hasAssignmentOrParen = true;
                ++depth;
            } else if (t == RPAREN || t == RBRACK || t == RBRACE) {
                // Stops before an unmatched closing delimiter of an outer node.
                if (depth == 0) {
                    // Excludes the outer delimiter itself when
                    // content came before.
                    if (endTok > startTok) {
                        --endTok;
                    }
                    break;
                }
                --depth;
            } else if (depth == 0 && t == SEMIC) {
                // Ends the expression statement cleanly at top-level `;`.
                break;
            }
            ++endTok;
        }
        // Clamps `endTok` inside `[startTok, limitTok]` on EOF recovery.
        if (endTok > limitTok) {
            endTok = limitTok;
        }
        const int exprEnd = (this->tokenAt(endTok) == SEMIC) ? endTok - 1
                                                             : endTok;
        AstNode *stmt = m_arena->createNode(AstNode::ExprStmt);
        // Parses inner expression AST when any token precedes `;`.
        if (exprEnd >= startTok) {
            stmt->inner = this->parseExpression(startTok, exprEnd);
            stmt->addChild(stmt->inner);
        }
        this->setTokenSpan(stmt, startTok, endTok);
        *nextTok = endTok + 1;
        return stmt;
    }

    inline AstNode *parseRawStatement(
            int startTok,
            int limitTok,
            int *nextTok,
            AstNode::Kind kind)
    {
        int endTok = startTok;
        int depth = 0;
        // Scans balanced tokens until top-level `;` or an outer closer.
        while (endTok <= limitTok) {
            const Token t = this->tokenAt(endTok);
            // Updates nesting depth or breaks at top-level `;` or closer.
            if (t == LPAREN || t == LBRACK || t == LBRACE) {
                ++depth;
            } else if (t == RPAREN || t == RBRACK || t == RBRACE) {
                // Matches nested closer or breaks before outer closing token.
                if (depth > 0) {
                    --depth;
                } else {
                    // Stops at the outer closing token at depth zero.
                    break;
                }
            } else if (depth == 0 && t == SEMIC) {
                // Stops at the statement-terminating semicolon.
                break;
            }
            ++endTok;
        }
        // Clamps `endTok` inside `limitTok` when hitting container end.
        if (endTok > limitTok) {
            endTok = limitTok;
        }
        AstNode *node = this->makeSpanNode(kind, startTok, endTok);
        *nextTok = endTok + 1;
        return node;
    }

    inline AstNode *makeSpanNode(
            AstNode::Kind kind,
            int firstTok,
            int lastTok)
    {
        AstNode *node = m_arena->createNode(kind);
        this->setTokenSpan(node, firstTok, lastTok);
        return node;
    }

    inline AstNode *parseExpression(
            int firstTok,
            int lastTok)
    {
        // Produces an empty `RawSpan` placeholder for zero-length slices.
        if (firstTok > lastTok) {
            return m_arena->createNode(AstNode::RawSpan);
        }
        // Builds a typed `LiteralExpr` or `IdentExpr` leaf for single tokens.
        if (firstTok == lastTok) {
            const Token t = this->tokenAt(firstTok);
            AstNode *leaf = m_arena->createNode(
                (t == INTEGER_LITERAL
                    || t == FLOATING_LITERAL
                    || t == STRING_LITERAL
                    || t == CHARACTER_LITERAL
                    || t == BOOLEAN_LITERAL)
                    ? AstNode::LiteralExpr : AstNode::IdentExpr
            );
            leaf->name = m_symbols.at(firstTok).lexem();
            this->setTokenSpan(leaf, firstTok, firstTok);
            return leaf;
        }
        return this->parseBinaryOrTernary(firstTok, lastTok);
    }

    inline AstNode *parseBinaryOrTernary(
            int firstTok,
            int lastTok)
    {
        // Finds lowest-precedence top-level operator (assignment,
        // binary, or ternary).
        int lowestOpTok = -1;
        int lowestPrec = 999;
        int questionTok = -1;
        int parenDepth = 0;
        int bracketDepth = 0;
        int braceDepth = 0;
        int ternaryDepth = 0;

        // Scans `[firstTok, lastTok]` at depth zero for ternary or binary ops.
        for (int k = firstTok; k <= lastTok; ++k) {
            const Token t = this->tokenAt(k);
            // Tracks opening parentheses at `k`.
            if (t == LPAREN) {
                ++parenDepth;
                continue;
            }
            // Balances closing parentheses without going negative.
            if (t == RPAREN) {
                // Decrements parenthesis depth when matching an open group.
                if (parenDepth > 0) {
                    --parenDepth;
                }
                continue;
            }
            // Tracks opening square brackets at `k`.
            if (t == LBRACK) {
                ++bracketDepth;
                continue;
            }
            // Balances closing square brackets without going negative.
            if (t == RBRACK) {
                // Decrements bracket depth when matching an open subscript.
                if (bracketDepth > 0) {
                    --bracketDepth;
                }
                continue;
            }
            // Tracks opening braces at `k`.
            if (t == LBRACE) {
                ++braceDepth;
                continue;
            }
            // Balances closing braces without going negative.
            if (t == RBRACE) {
                // Decrements brace depth when matching an open initializer.
                if (braceDepth > 0) {
                    --braceDepth;
                }
                continue;
            }
            // Skips operators nested inside parentheses, brackets, or braces.
            if (parenDepth > 0 || bracketDepth > 0 || braceDepth > 0) {
                continue;
            }
            // Opens a ternary conditional level at top-level `?`.
            if (t == QUESTION) {
                // Captures the outermost `?` token when entering ternary level.
                if (ternaryDepth == 0 && questionTok < 0) {
                    questionTok = k;
                }
                ++ternaryDepth;
                continue;
            }
            // Closes an active ternary conditional at its paired `:`.
            if (t == COLON && ternaryDepth > 0) {
                --ternaryDepth;
                // Builds a `TernaryExpr` when closing level 0
                // and not assignment.
                if (ternaryDepth == 0
                    && questionTok >= 0
                    && lowestPrec > 1
                ) {
                    AstNode *tern = m_arena->createNode(AstNode::TernaryExpr);
                    tern->opToken = questionTok;
                    tern->altToken = k;
                    // Parses the condition subexpression before `?`.
                    if (questionTok > firstTok) {
                        tern->cond = this->parseExpression(
                            firstTok,
                            questionTok - 1
                        );
                        tern->addChild(tern->cond);
                    }
                    // Parses the true-branch subexpression between `?` and `:`.
                    if (k - questionTok > 1) {
                        tern->body = this->parseExpression(
                            questionTok + 1,
                            k - 1
                        );
                        tern->addChild(tern->body);
                    }
                    // Parses the false-branch subexpression after `:`.
                    if (lastTok > k) {
                        tern->elseBranch = this->parseExpression(
                            k + 1,
                            lastTok
                        );
                        tern->addChild(tern->elseBranch);
                    }
                    this->setTokenSpan(tern, firstTok, lastTok);
                    return tern;
                }
                continue;
            }
            // Skips tokens nested inside a ternary true branch.
            if (ternaryDepth > 0) {
                continue;
            }
            const int prec = binaryPrecedence(t);
            // Considers binary operators while skipping unary prefix forms.
            if (prec > 0) {
                // Unary leading `+`, `-`, `*`, `&` at start of expression or
                // right after another operator is NOT a binary split.
                if (k == firstTok) {
                    continue;
                }
                const Token prev = this->tokenAt(k - 1);
                // Ignores operators immediately following another operator.
                if (binaryPrecedence(prev) > 0
                    || prev == QUESTION
                    || prev == COLON
                    || prev == NOT
                    || prev == TILDE
                    || prev == RETURN
                ) {
                    continue;
                }
                // Right-associative assignment picks leftmost `=`; left-assoc
                // picks rightmost lowest-precedence operator.
                const bool take = (prec == 1) ? (prec < lowestPrec)
                                              : (prec <= lowestPrec);
                // Updates the chosen top-level binary split operator.
                if (take) {
                    lowestPrec = prec;
                    lowestOpTok = k;
                }
            }
        }

        // Splits into a `BinaryExpr` around the chosen lowest-precedence op.
        if (lowestOpTok > firstTok && lowestOpTok < lastTok) {
            AstNode *bin = m_arena->createNode(AstNode::BinaryExpr);
            bin->opToken = lowestOpTok;
            bin->opText = m_symbols.at(lowestOpTok).lexem();
            bin->lhs = this->parseExpression(firstTok, lowestOpTok - 1);
            bin->rhs = this->parseExpression(lowestOpTok + 1, lastTok);
            bin->addChild(bin->lhs);
            bin->addChild(bin->rhs);
            this->setTokenSpan(bin, firstTok, lastTok);
            return bin;
        }

        return this->parsePostfixOrPrimary(firstTok, lastTok);
    }

    inline AstNode *parsePostfixOrPrimary(
            int firstTok,
            int lastTok)
    {
        const Token first = this->tokenAt(firstTok);
        // Wraps leading prefix unary operators around their inner operand.
        if (first == NOT
            || first == TILDE
            || first == PLUS
            || first == MINUS
            || first == INCR
            || first == DECR
        ) {
            AstNode *un = m_arena->createNode(AstNode::UnaryExpr);
            un->opToken = firstTok;
            un->isPrefix = true;
            un->inner = this->parsePostfixOrPrimary(firstTok + 1, lastTok);
            un->addChild(un->inner);
            this->setTokenSpan(un, firstTok, lastTok);
            return un;
        }

        const Token last = this->tokenAt(lastTok);
        // Recognizes parenthesized expressions and postfix call expressions.
        if (last == RPAREN) {
            const int lparen = this->findOpeningBefore(
                firstTok,
                lastTok,
                LPAREN,
                RPAREN
            );
            // Builds a `ParenExpr` when `(` opens the whole span `(expr)`.
            if (lparen == firstTok) {
                AstNode *p = m_arena->createNode(AstNode::ParenExpr);
                p->openToken = lparen;
                p->closeToken = lastTok;
                // Parses the inner expression when `()` is non-empty.
                if (lastTok - lparen > 1) {
                    p->inner = this->parseExpression(
                        lparen + 1,
                        lastTok - 1
                    );
                    p->addChild(p->inner);
                }
                this->setTokenSpan(p, firstTok, lastTok);
                return p;
            }
            // Builds a `CallExpr` when callee tokens precede the opening `(`.
            if (lparen > firstTok) {
                AstNode *call = m_arena->createNode(AstNode::CallExpr);
                call->openToken = lparen;
                call->closeToken = lastTok;
                call->lhs = this->parsePostfixOrPrimary(
                    firstTok,
                    lparen - 1
                );
                call->addChild(call->lhs);
                // Flags Qt `connect(...)` calls for signal-slot checks.
                if (call->lhs && call->lhs->name == "connect") {
                    call->isConnectCall = true;
                }
                // Splits and attaches call arguments when non-empty.
                if (lastTok - lparen > 1) {
                    this->parseCommaItems(
                        lparen + 1,
                        lastTok - 1,
                        AstNode::RawSpan,
                        &call->items,
                        call
                    );
                }
                this->setTokenSpan(call, firstTok, lastTok);
                return call;
            }
        }

        // Recognizes trailing array or map subscript `lhs[idx]` expressions.
        if (last == RBRACK) {
            const int lbrack = this->findOpeningBefore(
                firstTok,
                lastTok,
                LBRACK,
                RBRACK
            );
            // Builds `SubscriptExpr` when `[` follows the indexed receiver.
            if (lbrack > firstTok) {
                AstNode *sub = m_arena->createNode(AstNode::SubscriptExpr);
                sub->openToken = lbrack;
                sub->closeToken = lastTok;
                sub->lhs = this->parsePostfixOrPrimary(
                    firstTok,
                    lbrack - 1
                );
                sub->addChild(sub->lhs);
                // Parses the index expression inside `[...]`.
                if (lastTok - lbrack > 1) {
                    sub->inner = this->parseExpression(
                        lbrack + 1,
                        lastTok - 1
                    );
                    sub->addChild(sub->inner);
                }
                this->setTokenSpan(sub, firstTok, lastTok);
                return sub;
            }
        }

        // Recognizes brace-enclosed initializer lists and lambda bodies.
        if (last == RBRACE) {
            const int lbrace = this->findOpeningBefore(
                firstTok,
                lastTok,
                LBRACE,
                RBRACE
            );
            // Builds `InitListExpr` when `{` opens the whole expression span.
            if (lbrace == firstTok) {
                AstNode *init = m_arena->createNode(AstNode::InitListExpr);
                init->openToken = lbrace;
                init->closeToken = lastTok;
                // Splits comma-separated initializer elements when non-empty.
                if (lastTok - lbrace > 1) {
                    this->parseCommaItems(
                        lbrace + 1,
                        lastTok - 1,
                        AstNode::RawSpan,
                        &init->items,
                        init
                    );
                }
                this->setTokenSpan(init, firstTok, lastTok);
                return init;
            }
            // Builds `LambdaExpr` when `[...] ... { ... }` starts with `[`.
            if (lbrace > firstTok && first == LBRACK) {
                AstNode *lam = m_arena->createNode(AstNode::LambdaExpr);
                lam->openToken = lbrace;
                lam->closeToken = lastTok;
                // Parses compound statements inside non-empty lambda bodies.
                if (lastTok - lbrace > 1) {
                    lam->body = this->parseCompound(lbrace, lastTok);
                    lam->addChild(lam->body);
                }
                this->setTokenSpan(lam, firstTok, lastTok);
                return lam;
            }
        }

        // Splits trailing `.member` / `->member` for chain expressions.
        int depth = 0;
        // Scans backward from `lastTok` to split on outermost `.` or `->`.
        for (int k = lastTok; k > firstTok; --k) {
            const Token t = this->tokenAt(k);
            // Balances delimiters or splits on a depth-zero member operator.
            if (t == RPAREN || t == RBRACK || t == RBRACE) {
                ++depth;
            } else if ((t == LPAREN
                    || t == LBRACK
                    || t == LBRACE
                )
                && depth > 0
            ) {
                // Pops one nesting level when scanning backward past opener.
                --depth;
            } else if (depth == 0
                && (t == DOT
                    || t == ARROW
                )
                && k < lastTok
            ) {
                // Builds member-access AST node for top-level `.` or `->`.
                AstNode *mem = m_arena->createNode(AstNode::MemberExpr);
                mem->opToken = k;
                mem->opText = m_symbols.at(k).lexem();
                mem->lhs = this->parsePostfixOrPrimary(firstTok, k - 1);
                mem->rhs = this->makeSpanNode(
                    AstNode::IdentExpr,
                    k + 1,
                    lastTok
                );
                mem->name = m_symbols.at(k + 1).lexem();
                mem->addChild(mem->lhs);
                mem->addChild(mem->rhs);
                this->setTokenSpan(mem, firstTok, lastTok);
                return mem;
            }
        }

        // Recognizes named C++ casts such as `static_cast<T>(x)`.
        if (isCastKeyword(first) && lastTok > firstTok + 3) {
            AstNode *cast = this->makeSpanNode(
                AstNode::CastExpr,
                firstTok,
                lastTok
            );
            cast->name = m_symbols.at(firstTok).lexem();
            return cast;
        }

        return this->makeSpanNode(AstNode::RawSpan, firstTok, lastTok);
    }

    inline int findOpeningBefore(
            int firstTok,
            int closeTok,
            Token openTok,
            Token closeToken
        ) const
    {
        int depth = 0;
        // Scans backward from `closeTok` counting bracket nesting depth.
        for (int k = closeTok; k >= firstTok; --k) {
            const Token t = this->tokenAt(k);
            // Increments on closers; decrements on openers until depth hits 0.
            if (t == closeToken) {
                ++depth;
            } else if (t == openTok) {
                // Step up one nesting level when passing a matching opener.
                --depth;
                // Returns the matching opening token index once balanced.
                if (depth == 0) {
                    return k;
                }
            }
        }
        return -1;
    }

    const QByteArray & m_text;
    const Symbols & m_symbols;
    const QVector<int > & m_lineStarts;
    const QVector<bool > & m_directiveLines;
    const QVector<int > & m_matches;
    FormatLanguage::Id m_language;
    AstArena *m_arena;
    const FormatDocument *m_document;
};

} // namespace

/*!
    @class AstParser
    @internal

    Builds a syntax tree of declarations, statements, and expressions from lexed
    symbols and attaches comments in source order.
*/

/*!
    Parses @a symbols extracted from @a text into an AST anchored in @a arena
    and attaches every comment in @a comments onto its enclosing, preceding, or
    following AST node.

    ```cpp
    // `obj.foo(a, b)` parses as `ExprStmt -> CallExpr(MemberExpr(obj, foo))`.
    ```
*/
AstParseResult AstParser::parse(
        const QByteArray & text,
        const Symbols & symbols,
        const QList<FormatComment > & comments,
        const QVector<int > & lineStarts,
        const QVector<bool > & directiveLines,
        const QVector<int > & matches,
        FormatLanguage::Id language,
        AstArena *arena,
        const FormatDocument *document)
{
    AstParseResult result;
    // Aborts safely when no AST arena allocator was provided.
    if ( ! arena) {
        return result;
    }

    result.comments.reserve(comments.size());
    // Wraps each lexed `FormatComment` into an arena-allocated
    // `AstComment` node.
    const int commentsCount = comments.size();
    for (int i = 0; i < commentsCount; ++i) {
        const FormatComment & src = comments.at(i);
        AstComment *ac = arena->createComment();
        ac->index = i;
        ac->offset = src.offset;
        ac->length = src.length;
        ac->line = lineOfOffset(lineStarts, src.offset);
        ac->endLine = lineOfOffset(
            lineStarts,
            src.offset + qMax(0, src.length - 1)
        );
        ac->kind = src.kind;
        ac->trailingHint = src.trailing;
        ac->text = text.mid(src.offset, src.length);
        result.comments.append(ac);
    }

    // Builds an empty root for non-code files or tokenless inputs; parses AST.
    if ( ! FormatLanguageInfo::supportsCodeFormatting(language)
        || symbols.isEmpty()
    ) {
        result.root = arena->createNode(AstNode::TranslationUnit);
        result.root->setSpan(0, text.size(), -1, -1);
    } else {
        // Parses C++ tokens recursively starting from `TranslationUnit`.
        ParserContext ctx(
            text,
            symbols,
            lineStarts,
            directiveLines,
            matches,
            language,
            arena,
            document
        );
        result.root = ctx.parseTranslationUnit(
            0,
            symbols.size() - 1,
            AstNode::TranslationUnit
        );
    }

    AstCommentAttacher::attach(result.root, &result.comments, text);
    return result;
}
