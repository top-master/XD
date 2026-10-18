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
    Runs early structural lint rules before super and bracing transforms.
*/
void runEarlyDiagnostics(
        FormatDocument *source,
        const AstRuleOptions & options)
{
    const int symbolEnd = source->symbols().size();
    QList<int > lambdaBodies;
    int declarationStart = 0;
    int declarationSkipUntil = 0;
    const bool inXd = options.checkLambdas && formatIsInXdTree(source->path());

    // Walks tokens once to check member inits, lambdas, overloads, getters.
    for (int index = 0; index < symbolEnd; ++index) {
        const int start = source->symbols().at(index).from;
        // Flags in-class member `=` initializers in constructor-list codebases.
        if (options.checkMemberInitializers
            && index >= declarationSkipUntil
            && source->scopeOf(index) == FormatDocument::ClassScope
        ) {
            const Token kind = source->token(index);
            const Token previous = index > 0 ? source->token(index - 1)
                                             : NOTOKEN;
            // Tracks member boundaries, skips param lists, and flags `=`.
            if (kind == SEMIC
                || kind == LBRACE
                || kind == RBRACE
                || (kind == COLON
                    && (previous == PUBLIC
                        || previous == PRIVATE
                        || previous == PROTECTED
                        || previous == SLOTS
                        || previous == SIGNALS
                    )
                )
            ) {
                declarationStart = index + 1;
            } else if (kind == LPAREN) {
                // Skips default parameter `=` values inside method prototypes.
                declarationSkipUntil = qMax(index, source->match(index)) + 1;
            } else if (kind == EQ) {
                // Checks declaration prefix for exempt `static`/`enum`/`using`.
                bool skip = previous == RPAREN
                    || previous == CONST
                    || previous == OPERATOR;
                // Scans prefix tokens between `declarationStart` and `=`.
                for (int token = declarationStart; token < index && ! skip; ++token) {
                    const Token head = source->token(token);
                    skip = head == STATIC
                        || head == TYPEDEF
                        || head == USING
                        || head == ENUM
                        || head == FRIEND
                        || head == TEMPLATE
                        || (head == IDENTIFIER
                            && source->lexem(token) == "constexpr"
                        );
                }
                // Reports non-exempt in-class data-member `=` initializers.
                if ( ! skip) {
                    source->report(
                        start,
                        "member-init",
                        QString(QLL("initialize the member in the constructor's "
                            "initializer list instead"))
                    );
                }
                const int statement = statementEnd(source, index);
                // Advances past the initializer expression to
                // its statement end.
                if (statement >= 0) {
                    declarationSkipUntil = statement;
                }
            }
        }
        // Flags nested lambdas and any XD-tree lambda expressions.
        if (options.checkLambdas) {
            // Pops active enclosing lambda body spans already exited.
            while ( ! lambdaBodies.isEmpty()
                && index > source->match(lambdaBodies.last())
            ) {
                lambdaBodies.removeLast();
            }
            const int body = lambdaBody(source, index);
            // Checks nested or tree-disallowed lambda expressions at `body`.
            if (body >= 0) {
                // Reports nested lambdas everywhere and all lambdas inside XD.
                if ( ! lambdaBodies.isEmpty()) {
                    source->report(
                        start,
                        "no-lambda",
                        QString(QLL("move the outer lambda into a named function: "
                            "a lambda never encloses another one"))
                    );
                } else if (inXd) {
                    // Disallows standalone lambdas inside the
                    // XD repository tree.
                    source->report(
                        start,
                        "no-lambda",
                        QString(QLL("replace the lambda with a named member or "
                            "static function"))
                    );
                }
                lambdaBodies.append(body);
            }
        }
        // Ensures `const` method overloads precede matching mutable overloads.
        if (options.checkConstOverloads
            && source->token(index) == LBRACE
            && source->braceScope(index) == FormatDocument::ClassScope
        ) {
            QHash<QByteArray, int > firstMutable;
            QSet<QByteArray > reported;
            const QList<int > tokens = classBodyTokens(source, index);
            // Scans class method signatures grouping by name and arity.
            const int tokensCount = tokens.size();
            for (int t = 0; t < tokensCount; ++t) {
                const int i = tokens.at(t);
                // Filters to method declaration `name(` headers inside class.
                if (source->token(i) != IDENTIFIER
                    || source->token(i + 1) != LPAREN
                    || ! endsType(source->token(i - 1))
                    || source->match(i + 1) < 0
                ) {
                    continue;
                }
                const int close = source->match(i + 1);
                int commas = 0;
                // Counts top-level parameter commas inside `i + 1..close`.
                for (int k = i + 2; k < close; ++k) {
                    // Jumps over nested parens and templates;
                    // counts parameter `,`.
                    if (source->token(k) == LPAREN
                        || source->token(k) == LANGLE
                    ) {
                        k = qMax(k, source->match(k));
                    } else if (source->token(k) == COMMA) {
                        // Increments parameter count for each top-level comma.
                        ++commas;
                    }
                }
                const QByteArray key = source->lexem(i)
                    + '/'
                    + QByteArray::number(commas);
                const bool isConst = source->token(close + 1) == CONST;
                // Records first mutable overload and flags later const ones.
                if ( ! isConst && ! firstMutable.contains(key)) {
                    firstMutable.insert(key, i);
                } else if (isConst
                    && firstMutable.contains(key)
                    && ! reported.contains(key)
                ) {
                    // Reports const overload appearing after its mutable peer.
                    reported.insert(key);
                    source->report(
                        source->symbols().at(firstMutable.value(key)).from,
                        "const-overload-order",
                        QString(QLL("declare the const overload of %1() first"))
                            .arg(QString::fromLatin1(source->lexem(i)))
                    );
                }
            }
        }
        // Flags `return ptr.data();` getters returning raw `QPointer` data.
        if (options.checkGuardedGetters
            && source->token(index) == RETURN
            && index + 5 < symbolEnd
        ) {
            int value = index + 1;
            // Skips an optional `this->` member prefix after `return`.
            if (source->token(value) == THIS
                && source->token(value + 1) == ARROW
            ) {
                value += 2;
            }
            // Matches `member.data()` expressions and checks `QPointer` type.
            if (source->token(value) == IDENTIFIER
                && source->token(value + 1) == DOT
                && source->token(value + 2) == IDENTIFIER
                && source->lexem(value + 2) == "data"
                && source->token(value + 3) == LPAREN
                && source->token(value + 4) == RPAREN
            ) {
                const QByteArray name = source->lexem(value);
                bool guarded = false;
                // Searches declarations for `QPointer<...> name;`.
                for (int candidate = 0; candidate + 1 < symbolEnd && ! guarded; ++candidate)
                {
                    // Filters to `QPointer<` template declarator starts.
                    if (source->token(candidate) != IDENTIFIER
                        || source->lexem(candidate) != "QPointer"
                        || source->token(candidate + 1) != LANGLE
                    ) {
                        continue;
                    }
                    int closing = candidate + 1;
                    int depth = 0;
                    // Finds the matching `>` or `>>` closing `QPointer<...>`.
                    for (; closing < symbolEnd; ++closing) {
                        const Token token = source->token(closing);
                        depth += token == LANGLE
                            ? 1
                            : (token == RANGLE ? -1 : (token == GTGT ? -2 : 0));
                        // Stops once template angle depth returns to zero.
                        if (depth <= 0) {
                            break;
                        }
                    }
                    guarded = source->token(closing + 1) == IDENTIFIER
                        && source->token(closing + 2) == SEMIC
                        && source->lexem(closing + 1) == name;
                }
                // Reports unsafe raw pointer extraction from a guarded member.
                if (guarded) {
                    source->report(
                        start,
                        "qpointer-getter",
                        QString(QLL("return the QPointer itself, not its data()"))
                    );
                }
            }
        }
        // Checks statement shape, long inline bodies, and single-line `:`.
        if (options.checkCodeShapes
            && ! source->isDirectiveLine(source->symbolLine(index))
        ) {
            const Token previous = index > 0 ? source->token(index - 1)
                                             : NOTOKEN;
            // Inspects compound control shapes at every statement boundary.
            if (index == 0
                || previous == SEMIC
                || previous == LBRACE
                || previous == RBRACE
            ) {
                reportStatementShapes(source, index);
            }
            // Checks function bodies for oversized inline definitions.
            if (source->token(index) == LBRACE
                && source->braceScope(index) == FormatDocument::FunctionScope
            ) {
                reportLongInlineBody(source, index);
            }
            const int line = source->symbolLine(index);
            // Flags inline `) : init(...)` constructor lines exceeding 70 cols.
            if (source->firstSymbolOfLine(line) == index
                && QString::fromUtf8(source->lineText(line)).size() > 70
            ) {
                const int last = source->lastSymbolOfLine(line);
                // Scans `line` tokens for `):` outside
                // function or block scopes.
                for (int token = index; token < last; ++token) {
                    // Reports constructor heads that pack
                    // initializers past col 70.
                    if (source->token(token) == RPAREN
                        && source->token(token + 1) == COLON
                        && source->match(token) >= index
                        && source->scopeOf(token)
                            != FormatDocument::FunctionScope
                        && source->scopeOf(token) != FormatDocument::BlockScope
                        && source->symbolLine(token + 1) == line
                        && token + 2 <= last
                    ) {
                        source->report(
                            source->lineStart(line),
                            "code-shape",
                            QString(
                                QLL("break the member-initializer list onto lines of its own")
                            )
                        );
                        break;
                    }
                }
            }
        }
    }
}
/*!
    Runs late diagnostics for static objects, ref locals, and flags.
*/
void runLateDiagnostics(
        FormatDocument *source,
        const AstRuleOptions & options)
{
    const int symbolEnd = source->symbols().size();
    // Scans tokens sequentially for each enabled late diagnostic check.
    for (int i = 0; i < symbolEnd; ++i) {
        const int start = source->symbols().at(i).from;
        // Flags local or non-Q_GLOBAL_STATIC static variables and Qt objects.
        if (options.checkStaticVariables
            && i + 2 < symbolEnd
        ) {
            // Checks static object pattern once with structured `break` exits.
            do {
                // Ignores non-`static`, class static members,
                // and directive lines.
                if (source->token(i) != STATIC
                    || source->scopeOf(i) == FormatDocument::ClassScope
                    || source->isDirectiveLine(source->symbolLine(i))
                ) {
                    break;
                }
                const bool inFunction = source->scopeOf(i)
                        == FormatDocument::FunctionScope
                    || source->scopeOf(i) == FormatDocument::BlockScope;
                int k = i + 1;
                // Skips cv-qualifiers between `static` and the variable's type.
                while (source->token(k) == CONST
                    || source->token(k) == VOLATILE
                ) {
                    ++k;
                }
                // Handles non-Qt static variables separately inside functions.
                if (source->token(k) != IDENTIFIER
                    || ! source->lexem(k).startsWith('Q')
                    || source->lexem(k).size() < 2
                    || ! QChar::isUpper(source->lexem(k).at(1))
                ) {
                    // Requests moving function-scope statics out to file scope.
                    if (inFunction && isStaticVariable(source, i)) {
                        const QString message = QString(QLL("move the static mapping out of the function, to file scope "
                            "(an unnamed namespace); a short list to loop task(s) over "
                            "each entry can stay"));
                        // Emits an agent request or plain warning
                        // depending on mode.
                        if (source->agentMode()) {
                            source->request(
                                start,
                                "global-static",
                                message,
                                1,
                                0
                            );
                        } else {
                            // Emits direct lint report in standard mode.
                            source->report(
                                start,
                                "global-static",
                                message
                            );
                        }
                    }
                    break;
                }
                ++k;
                // Skips balanced `<...>` template arguments on `Q*` types.
                if (source->token(k) == LANGLE) {
                    int depth = 0;
                    // Scans forward to matching `>` or `>>`, bailing at `;`.
                    for (; k < symbolEnd; ++k) {
                        const Token token = source->token(k);
                        depth += token == LANGLE
                            ? 1
                            : (token == RANGLE ? -1 : (token == GTGT ? -2 : 0));
                        // Stops once template nesting returns
                        // to zero or hits `;`.
                        if (depth <= 0 || token == SEMIC) {
                            break;
                        }
                    }
                    ++k;
                }
                // Aborts if no variable identifier follows the `Q*` type.
                if (source->token(k) != IDENTIFIER) {
                    break;
                }
                const Token after = source->token(k + 1);
                // Reports `Q_GLOBAL_STATIC` rule for defined static Qt objects.
                if (after == SEMIC
                    || after == EQ
                    || (inFunction
                        && after == LPAREN
                    )
                ) {
                    source->report(
                        start,
                        "global-static",
                        QString(QLL("hold the static object in a Q_GLOBAL_STATIC"))
                    );
                }
            } while (false);
        }
        // Flags mutable non-const local reference variables (`T & r = x`).
        if (options.checkReferenceLocal
            && i > 0
            && i + 2 < symbolEnd
        ) {
            // Evaluates mutable reference pattern once with structured breaks.
            do {
                // Requires `& name =` pattern outside preprocessor directives.
                if (source->token(i) != AND
                    || source->token(i + 1) != IDENTIFIER
                    || source->token(i + 2) != EQ
                    || source->isDirectiveLine(source->symbolLine(i))
                ) {
                    break;
                }
                const FormatFileConfig & config = source->configAt(start);
                const QString fallback =
                    config.byRefVariable == FormatFileConfig::LintIgnore
                    ? QString(QLL("ignore"))
                    : config.byRefVariable == FormatFileConfig::LintError
                        ? QString(QLL("error")) : QString(QLL("warn"));
                const QString value = settingValueAt(
                    source,
                    start,
                    QString(QLL("lint.byRefVariable")),
                    fallback
                ).toString();
                const FormatFileConfig::LintLevel level = FormatFileConfig::lintLevel(
                    value,
                    config
                );
                // Skips check when active config suppresses `byRefVariable`.
                if (level == FormatFileConfig::LintIgnore) {
                    break;
                }
                const FormatDocument::Scope scope = source->scopeOf(i);
                // Limits local-reference lint to function and block scopes.
                if (scope != FormatDocument::FunctionScope
                    && scope != FormatDocument::BlockScope
                ) {
                    break;
                }
                int varStart = i - 1;
                bool isConst = false;
                // Walks backward over the declaration's type
                // and `const` tokens.
                while (varStart >= 0) {
                    const Token token = source->token(varStart);
                    // Skips balanced template arguments attached to the type.
                    if (token == RANGLE || token == GTGT) {
                        int depth = 0;
                        // Scans left until template bracket
                        // depth drops to zero.
                        for (; varStart >= 0; --varStart) {
                            const Token inner = source->token(varStart);
                            depth += inner == RANGLE
                                ? 1
                                : (inner == GTGT ? 2
                                                 : (inner == LANGLE ? -1 : 0));
                            // Stops at the matching `<` opener.
                            if (depth <= 0) {
                                break;
                            }
                        }
                        --varStart;
                        continue;
                    }
                    // Tracks `const` and stops outside valid
                    // declaration type tokens.
                    if (token == CONST) {
                        isConst = true;
                    } else if (token != IDENTIFIER
                        && token != SCOPE
                        && token != STAR
                        && token != VOLATILE
                        && token != AUTO
                        && token != STATIC
                        && ! isBuiltinType(token)
                    ) {
                        // Stops at the preceding delimiter or statement token.
                        break;
                    }
                    --varStart;
                }
                const Token before = varStart >= 0 ? source->token(varStart)
                                                   : SEMIC;
                // Ignores `const &` or patterns not starting a full statement.
                if (isConst
                    || varStart == i - 1
                    || (before != SEMIC
                        && before != LBRACE
                        && before != RBRACE
                    )
                ) {
                    break;
                }
                const int typeFrom = source->symbols().at(varStart + 1).from;
                const QByteArray type = source->text()
                    .mid(typeFrom, source->symbolEnd(i - 1) - typeFrom)
                    .simplified();
                const QString message = QString(QLL("name the local through a pointer, `%1 *%2 = &(...);`, then use "
                    "`*%2`, in place of a non-const reference")).arg(
                        QString::fromUtf8(type),
                        QString::fromUtf8(source->lexem(i + 1))
                    );
                // Emits agent request or warning or error
                // report per active mode.
                if (source->agentMode()) {
                    source->request(
                        start,
                        "reference-local",
                        message,
                        1,
                        0
                    );
                } else {
                    // Reports diagnostic at the configured warn or error level.
                    source->report(
                        start,
                        "reference-local",
                        message,
                        level == FormatFileConfig::LintError
                    );
                }
            } while (false);
        }
        // Flags direct `d_func()` and `q_func()` calls outside declarations.
        if (options.checkPrivateAccess
            && source->token(i) == IDENTIFIER
            && source->token(i + 1) == LPAREN
            && ! source->isDirectiveLine(source->symbolLine(i))
        ) {
            const QByteArray name = source->lexem(i);
            const Token previous = i > 0 ? source->token(i - 1) : NOTOKEN;
            // Reports non-declaration `d_func()`/`q_func()`
            // private access calls.
            if ((name == "d_func"
                    || name == "q_func"
                )
                && ! isTypeEnd(previous)
                && previous != AND
            ) {
                source->report(
                    start,
                    "q-d-macro",
                    QString(QLL("write Q_%1(<Class>) instead of %2()"))
                        .arg(QLatin1Char(name.at(0) == 'd' ? 'D' : 'Q'))
                        .arg(QString::fromLatin1(name))
                );
            }
        }
        // Flags `!x.includes(...)` and `!x.includesLax(...)`
        // negated flag checks.
        if (options.checkExcludedFlags && source->token(i) == NOT) {
            int member = i + 1;
            // Walks through `obj.sub->` member chain following unary `!`.
            while (source->token(member) == IDENTIFIER
                && (source->token(member + 1) == DOT
                    || source->token(member + 1) == ARROW
                )
            ) {
                member += 2;
            }
            // Checks terminal method call names `includes` and `includesLax`.
            if (member > i + 1
                && source->token(member) == IDENTIFIER
                && source->token(member + 1) == LPAREN
            ) {
                const QByteArray name = source->lexem(member);
                // Suggests positive `excludes()` or `excludesLax()` predicates.
                if (name == "includes" || name == "includesLax") {
                    source->report(
                        start,
                        "excludes",
                        QString(
                            QLL("check a cleared flag with %1(), not !%2()")
                        )
                            .arg(name == "includes" ? QLL("excludes") : QLL("excludesLax"))
                            .arg(QString::fromLatin1(name))
                    );
                }
            }
        }
    }
}

