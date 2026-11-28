// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./scope-conditions.h"

#include "../format-document.h"
#include "./class-helpers.h"
#include "./code-helpers.h"
#include "./condition-context.h"
#include "./layout-helpers.h"

#include "config-cache.h"
#include "config-condition.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QList>

/*!
    @class FormatScopeConditions
    @internal

    Tells which names of a setting's condition (see Config::Condition) hold
    at a token of a document, for any rule that a setting steers: the names
    come from the scope that holds the token, which is the member function
    whose body holds it, else the class body that does, and from the token
    itself (see names()).

    The scope of each body, and the members of each class, are read once and
    cached; hence a rule asks for each token it formats.
*/

/*!
    Builds the conditions of @a document, which must stay alive as long as
    the conditions are in use.
*/
FormatScopeConditions::FormatScopeConditions(const FormatDocument *document)
    : m_document(document), m_reservedLine(-1), m_reservedColumn(0)
{
}

/*!
    Builds the names a condition takes, each one true at a token when:

    * `always`: always, and `never`: never;
    * `already-existing`: the token is a member name that already follows
      `this->`;
    * `is-base-member`: the token is a member name that a base class
      declares, and the scope's own class does not;
    * `is-template`: the scope's function, or its class, is a template;
    * `is-outline`: the scope's function is defined outside its class body;
    * `is-header`: the file is a header (see FormatDocument::isHeader()),
      and `is-non-header`: it is not.
*/
QStringList FormatScopeConditions::names()
{
    return QStringList() << QString(QLL("always"))
        << QString(QLL("never"))
        << QString(QLL("is-new"))
        << QString(QLL("already-existing"))
        << QString(QLL("is-base-member"))
        << QString(QLL("is-template"))
        << QString(QLL("is-outline"))
        << QString(QLL("is-header"))
        << QString(QLL("is-non-header"))
        << QString(QLL("is-signature"));
}

namespace {

/*!
    Answers what a condition asks for (see FormatConditionContext) at the
    argument list that holds a token, or at the `(` of an `if` or a `while`
    for a condition's operands, each answer only when a term asks for it:
    the names (see FormatScopeConditions::nameHolds()), `value`, the
    argument counts, and `spaceRemaining`, which `spaceUsed` also reads.

    The context counts an argument list, and finds `spaceRemaining`, each
    time a term asks. A caller passes @a count only for a count the document
    does not hold, such as the operands of a range of a condition (see
    `[Structure] wrapConditionsPer`), and @a spaceRemaining only for a line
    it is still laying out; else null.
*/
class ArgumentContext : public FormatConditionContext
{
    typedef FormatConditionContext super;
public:

    inline ArgumentContext(
            FormatScopeConditions *scope,
            int token,
            int target,
            bool condition,
            const int *count,
            const qreal *spaceRemaining)
        : m_scope(scope), m_token(token), m_target(target)
        , m_condition(condition), m_count(count)
        , m_spaceRemaining(spaceRemaining)
    {
    }

    inline QStringList onNames() const Q_DECL_OVERRIDE_IL
    { return FormatScopeConditions::names(); }
    bool predicate(const QString &name, bool *value) const Q_DECL_OVERRIDE;
    bool value(qreal *value) const Q_DECL_OVERRIDE;
    bool argumentCount(int depth,
                       int argument,
                       qreal *count) const Q_DECL_OVERRIDE;
    bool conditionCount(const QString & per,
                        qreal *count) const Q_DECL_OVERRIDE;
    bool spaceRemaining(qreal *percent) const Q_DECL_OVERRIDE;
    bool isTarget(const QString & kind, bool *value) const Q_DECL_OVERRIDE;
    const FormatFileConfig *fileConfig() const Q_DECL_OVERRIDE;

private:
    FormatScopeConditions *m_scope;
    int m_token;
    int m_target;
    bool m_condition;
    const int *m_count;
    const qreal *m_spaceRemaining;
};

bool ArgumentContext::predicate(const QString &name, bool *value) const
{
    Config::Cache::skip();
    return this->m_scope->nameHolds(this->m_token, name, value);
}

bool ArgumentContext::value(qreal *value) const
{
    *value = this->m_count ? *this->m_count
                           : this->m_scope->argumentCount(this->m_token, 0);
    return true;
}

bool ArgumentContext::argumentCount(int depth, int argument, qreal *count) const
{
    *count = this->m_condition
        ? this->m_scope->conditionArgumentCount(this->m_token, depth, argument)
        : this->m_scope->argumentCount(this->m_token, depth, argument);
    return true;
}

bool ArgumentContext::conditionCount(const QString & per, qreal *count) const
{
    return this->m_scope->conditionCount(
        this->m_token,
        per,
        this->m_count,
        count
    );
}

bool ArgumentContext::spaceRemaining(qreal *percent) const
{
    *percent = this->m_spaceRemaining
        ? *this->m_spaceRemaining
        : this->m_scope->spaceRemaining(this->m_target);
    return true;
}

bool ArgumentContext::isTarget(const QString & kind, bool *value) const
{
    return this->m_scope->targetIs(this->m_token, kind, value);
}

const FormatFileConfig *ArgumentContext::fileConfig() const
{
    const FormatDocument *document = this->m_scope->document();
    return &document->configAt(document->symbols().at(this->m_token).from);
}

/*!
    Resolves @a program at the place that @a context answers, converted as
    the setting @a key takes it (see FormatFileConfig::resolve()).
    Builds an invalid value when a term misses what it needs;
    the caller's default decides.
*/
static QVariant resolveOf(const QString & key,
                          const QStringList & program,
                          const Config::Evaluator::Context *context)
{
    return FormatFileConfig::resolve(key, program, context);
}

} // namespace

/*!
    Tells whether the condition @a program, which the setting @a key
    compiled, holds at the token @a token (see resolveOf()).
*/
bool FormatScopeConditions::holds(
        const QString & key, const QStringList & program, int token)
{
    const ArgumentContext context(
        this,
        token,
        this->argumentTarget(token),
        false,
        Q_NULLPTR,
        Q_NULLPTR
    );
    return resolveOf(key, program, &context).toBool();
}

/*!
    Tells whether the condition @a program, which the setting @a key
    compiled, holds at the token @a token, as the holds() above does, with
    `spaceRemaining` measured right after that token, such as a list's `(`
    or an `=`; when a term misses what it needs (Config::Condition logs
    that), the default condition @a fallback decides instead, hence the
    formatting goes on.
*/
bool FormatScopeConditions::holds(
        const QString & key,
        const QStringList & program,
        int token,
        const QStringList & fallback)
{
    return this->holdsAt(key, program, token, Q_NULLPTR, fallback);
}

/*!
    Tells whether the condition @a program holds at the token @a token, as
    the holds() above does, for a line the caller is still laying out, where
    @a percentUsed is the percent of `wrapMax` (0 to 100) that line uses up
    to the token (see FormatConditionObject's `spaceUsed`).
*/
bool FormatScopeConditions::holds(
        const QString & key,
        const QStringList & program,
        int token,
        qreal percentUsed,
        const QStringList & fallback)
{
    const qreal spaceRemaining = 100 - percentUsed;
    return this->holdsAt(key, program, token, &spaceRemaining, fallback);
}

/*!
    Tells whether the condition @a program holds at the token @a token, with
    `spaceRemaining` measured right after that token, unless
    @a spaceRemaining gives it (in percent); the default condition
    @a fallback decides when a term misses what it needs.
*/
bool FormatScopeConditions::holdsAt(
        const QString & key,
        const QStringList & program,
        int token,
        const qreal *spaceRemaining,
        const QStringList & fallback)
{
    const ArgumentContext context(
        this,
        token,
        token,
        false,
        Q_NULLPTR,
        spaceRemaining
    );
    const QVariant value = resolveOf(key, program, &context);
    // Uses the primary program result when it resolved at this token.
    if (value.isValid()) {
        return value.toBool();
    }
    return resolveOf(key, fallback, &context).toBool();
}

/*!
    Tells in @a value whether the name @a name of names() holds at the token
    @a token, in the form without case, `_` and `-` that
    Config::Condition::compile() gives it; returns false for a name that is
    not one of names(). It finds only what that one name needs, hence a
    condition costs only the names it reaches.

    ```cpp
    // `isBaseMember` holds when `token` names a base-class member:
    class Derived : public Base {
        void run() { baseHelper(); } // `baseHelper` -> true
    };
    ```
*/
bool FormatScopeConditions::nameHolds(
        int token, const QString & name, bool *value)
{
    // Handles constant `always` and `never` condition predicates directly.
    if (name == QLL("always") || name == QLL("never")) {
        *value = name == QLL("always");
        return true;
    }
    // Checks whether the token line lies inside the formatted selection.
    if (name == QLL("isNew")) {
        *value = this->m_document->isLineSelected(
            this->m_document->symbolLine(token)
        );
        return true;
    }
    // Matches `isHeader` or `isNonHeader` against the document kind.
    if (name == QLL("isHeader") || name == QLL("isNonHeader")) {
        *value = this->m_document->isHeader() == (name == QLL("isHeader"));
        return true;
    }
    // Checks whether the enclosing call-like token opens a declaration.
    if (name == QLL("isSignature")) {
        const int target = this->argumentTarget(token);
        *value = target >= 0 && isDeclarationParen(m_document, target);
        return true;
    }
    // Resolves whether the enclosing member function is outline or template.
    if (name == QLL("isOutline") || name == QLL("isTemplate")) {
        const FormatMemberScope scope = this->scopeOf(token);
        *value = name == QLL("isOutline") ? scope.isOutline : scope.isTemplate;
        return true;
    }
    // Rejects unknown condition names before doing member lookup.
    if (name != QLL("isBaseMember") && name != QLL("alreadyExisting")) {
        return false;
    }

    // Names what holds for a member name.
    *value = false;
    // Member-name conditions apply only when `token` is an identifier.
    if (this->m_document->token(token) != IDENTIFIER) {
        return true;
    }
    const FormatMemberScope scope = this->scopeOf(token);
    const QByteArray member = this->m_document->lexem(token);
    // Tests whether `member` belongs to any discovered base class.
    if (name == QLL("isBaseMember")) {
        *value = scope.baseMembers.contains(member);
        return true;
    }
    *value = (scope.members.names.contains(member)
        || scope.baseMembers.contains(member))
        && token >= 2
        && this->m_document->token(token - 1) == ARROW
        && this->m_document->token(token - 2) == THIS;
    return true;
}

/*!
    Builds the names of names() that hold at the token @a token, for a
    caller that wants all of them at once.
*/
QSet<QString > FormatScopeConditions::holding(int token)
{
    QSet<QString > holding;
    const QStringList all = FormatScopeConditions::names();
    // Evaluates every registered condition name at `token`.
    for (int i = 0; i < all.size(); ++i) {
        const QString name = Config::Condition::canonicalName(all.at(i));
        bool value = false;
        // Records each condition whose evaluated value is true.
        if (this->nameHolds(token, name, &value) && value) {
            holding << all.at(i);
        }
    }
    return holding;
}

/*!
    Builds the scope of the token @a token: the member function whose body
    holds it (see functionScope()), else the class body that holds it, else
    a scope without a class.
*/
FormatMemberScope FormatScopeConditions::scopeOf(int token)
{
    const int body = this->enclosingFunctionBody(token);
    // Prefers the enclosing function scope when `token` is in a member body.
    if (body >= 0) {
        const FormatMemberScope scope = this->functionScope(body);
        // Returns immediately when the function belongs to a resolved class.
        if ( ! scope.className.isEmpty()) {
            return scope;
        }
    }
    FormatMemberScope scope;
    const int classBody = enclosingClassBody(this->m_document, token);
    // Returns an empty scope when `token` sits outside any class body.
    if (classBody < 0) {
        return scope;
    }
    scope.body = classBody;
    scope.className = classNameOf(this->m_document, classBody);
    // Returns early when the class header has no extractable class name.
    if (scope.className.isEmpty()) {
        return scope;
    }
    scope.members = this->membersOf(scope.className);
    scope.baseMembers = this->baseMembersOf(scope.members);
    scope.isTemplate = scope.members.isTemplate;
    return scope;
}

/*!
    Builds the scope of the member function whose body's `{` is at @a brace:
    its class from `<Class>::<member>(` in the head of an outline
    definition, else the class body it sits in; its parameters; and whether
    it is static, an outline, and a template. The scope has no class for a
    body that is no member function's.
*/
FormatMemberScope FormatScopeConditions::functionScope(int brace)
{
    // Reuses cached scope metadata for this function body brace.
    if (this->m_scopes.contains(brace)) {
        return this->m_scopes.value(brace);
    }
    const FormatDocument *document = this->m_document;
    FormatMemberScope scope;
    scope.body = brace;
    const FormatDocument::Scope outer = document->scopeOf(brace);
    scope.isOutline = outer == FormatDocument::FileScope
        || outer == FormatDocument::NamespaceScope;
    // Extracts class, member name, and parameters from inline or outline heads.
    if (scope.isOutline || outer == FormatDocument::ClassScope) {
        QByteArray className;
        // Scans tokens in the function header before the opening `{`.
        for (int k = document->headStart(brace); k + 1 < brace; ++k) {
            const Token token = document->token(k);
            scope.isTemplate = scope.isTemplate || token == TEMPLATE;
            scope.isStatic = scope.isStatic || token == STATIC;
            // Skips parenthesized return types or attribute lists.
            if (token == LPAREN && document->match(k) > k) {
                k = document->match(k);
                continue;
            }
            // Captures inline class-member signatures directly at `<member>(`.
            if ( ! scope.isOutline) {
                // Records the first non-macro `<member>(`
                // pair as the signature.
                if (scope.params < 0
                    && token == IDENTIFIER
                    && document->token(k + 1) == LPAREN
                    && ! isMacroName(document->lexem(k))
                ) {
                    scope.memberToken = k;
                    scope.params = k + 1;
                }
                continue;
            }

            // Steps over a class template's arguments: `W<T>::run(`.
            int scopeToken = k + 1;
            // Walks balanced `<...>` after the class identifier to reach `::`.
            if (token == IDENTIFIER
                && document->token(scopeToken) == LANGLE
            ) {
                int depth = 0;
                // Balances nested template brackets
                // until depth returns to zero.
                for (; scopeToken < brace; ++scopeToken) {
                    const Token angle = document->token(scopeToken);
                    depth += angle == LANGLE ? 1 : 0;
                    depth -= angle == RANGLE ? 1 : (angle == GTGT ? 2 : 0);
                    // Stops once the closing `>` of the template list is found.
                    if (depth <= 0) {
                        break;
                    }
                }
                ++scopeToken;
                scope.isTemplate = scope.isTemplate || depth == 0;
            }
            // Requires `<Class>::` at `scopeToken`
            // to match outline definitions.
            if (token != IDENTIFIER
                || document->token(scopeToken) != SCOPE
            ) {
                continue;
            }
            int member = scopeToken + 1;
            // Advances past `~` when the outline member is a destructor.
            if (document->token(member) == TILDE) {
                ++member;
            }
            // Records `<Class>::<member>(` while ignoring member pointers `(*`.
            if (scope.params < 0
                && document->token(member) == IDENTIFIER
                && document->token(member + 1) == LPAREN
                && document->token(member + 2) != STAR
            ) {
                className = document->lexem(k);
                scope.memberToken = member;
                scope.params = member + 1;
            }
        }
        // Looks up the enclosing class name when the function is in-class.
        if ( ! scope.isOutline) {
            className = classNameOf(
                document,
                enclosingClassBody(document, brace)
            );
        }
        // Commits `className` only when a matched parameter list was found.
        if (scope.params >= 0 && document->match(scope.params) >= 0) {
            scope.className = className;
        }
    }
    // Populates owned and inherited member sets when a class was resolved.
    if ( ! scope.className.isEmpty()) {
        scope.members = this->membersOf(scope.className);
        scope.baseMembers = this->baseMembersOf(scope.members);
        scope.isTemplate = scope.isTemplate || scope.members.isTemplate;
    }
    this->m_scopes.insert(brace, scope);
    return scope;
}

/*!
    Builds the index of the `{` of the outermost function body that holds
    the token @a token, or -1 when none does: a lambda's body, and a block or
    a braced initializer inside the body, count as part of its function's,
    while a class or a namespace body ends the search.
*/
int FormatScopeConditions::enclosingFunctionBody(int token) const
{
    const FormatDocument *document = this->m_document;
    int found = -1;
    int depth = 0;
    // Walks backward tracking open braces to find the outermost function body.
    for (int k = token - 1; k >= 0; --k) {
        const Token kind = document->token(k);
        // Increases closed-brace depth when stepping backward past a `}`.
        if (kind == RBRACE) {
            ++depth;
            continue;
        }
        // Ignores tokens other than opening `{` while scanning scopes.
        if (kind != LBRACE) {
            continue;
        }
        // Balances nested `{ ... }` blocks before inspecting outer braces.
        if (depth > 0) {
            --depth;
            continue;
        }
        const FormatDocument::Scope scope = document->braceScope(k);
        // Stops searching once a class or namespace boundary is crossed.
        if (scope == FormatDocument::ClassScope
            || scope == FormatDocument::NamespaceScope
        ) {
            break;
        }
        // Remembers each enclosing `FunctionScope` so the outermost wins.
        if (scope == FormatDocument::FunctionScope) {
            found = k;
        }
    }
    return found;
}

/*!
    Builds the members of the class named @a className: from its body in the
    document, else in a header named after the document's file (with a `.h`,
    `_p.h`, or `.hpp` suffix), else in one the file quotes in an `#include`;
    each header is looked for next to the file, then in the include folders
    (see FormatDocument::findInclude()).
*/
FormatClassMembers FormatScopeConditions::membersOf(
        const QByteArray & className)
{
    // Returns cached class members when `className` was already indexed.
    if (this->m_classes.contains(className)) {
        return this->m_classes.value(className);
    }
    const FormatDocument *document = this->m_document;
    FormatClassMembers members;
    const int brace = findClassBody(document, className);
    // Collects members directly when the class body appears in this file.
    if (brace >= 0) {
        members = collectMembers(document, brace, className);
    } else if ( ! document->path().isEmpty()) {
        // Searches sibling and `#include` headers when not defined inline.
        const QFileInfo info(document->path());
        QStringList headers;
        const char *const suffixes[] = { ".h", "_p.h", ".hpp" };
        // Adds companion `.h`, `_p.h`, and `.hpp` candidate header names.
        for (size_t s = 0; s < sizeof(suffixes) / sizeof(suffixes[0]); ++s) {
            const QString suffix = QString::fromLatin1(suffixes[s]);
            headers << info.completeBaseName() + suffix;
        }
        headers << document->quotedIncludes();
        // Parses each readable header until the target class body is found.
        for (int h = 0; h < headers.size(); ++h) {
            QFile header(document->findInclude(headers.at(h)));
            // Skips missing or unreadable header candidates.
            if (header.fileName().isEmpty()
                || ! header.open(QIODevice::ReadOnly)
            ) {
                continue;
            }
            const FormatDocument other(header.readAll(), header.fileName());
            const int found = findClassBody(&other, className);
            // Extracts members from the first matching class definition found.
            if (found >= 0) {
                members = collectMembers(&other, found, className);
                break;
            }
        }
    }
    this->m_classes.insert(className, members);
    return members;
}

/*!
    Builds the names of the members that the bases of the class whose
    members are @a members declare, and the bases of those in turn, up to 8
    levels deep; a base the conditions find no body of adds none, and the
    class's own members are left out.
*/
QSet<QByteArray > FormatScopeConditions::baseMembersOf(
        const FormatClassMembers & members)
{
    QSet<QByteArray > names;
    QSet<QByteArray > seen;
    QList<QByteArray > queue = members.bases;
    // Breadth-first traverses base classes up to 8 inheritance levels deep.
    for (int depth = 0; depth < 8 && ! queue.isEmpty(); ++depth) {
        QList<QByteArray > next;
        // Collects members and transitive bases for each class at this depth.
        for (int b = 0; b < queue.size(); ++b) {
            // Skips base classes already visited to break cycles or diamonds.
            if (seen.contains(queue.at(b))) {
                continue;
            }
            seen.insert(queue.at(b));
            const FormatClassMembers base = this->membersOf(queue.at(b));
            names.unite(base.names);
            next << base.bases;
        }
        queue = next;
    }
    names.subtract(members.names);
    return names;
}

namespace {
static bool isArgumentTarget(const FormatDocument *document, int open)
{
    // Requires `open` to be a matched `(` with a preceding callee or keyword.
    if (open < 1
        || document->token(open) != LPAREN
        || document->match(open) <= open
    ) {
        return false;
    }
    const Token before = document->token(open - 1);
    return before == IDENTIFIER
        || before == RPAREN
        || before == RBRACK
        || before == RANGLE
        || before == GTGT
        || before == IF
        || before == WHILE;
}

static QList<QPair<int, int > > targetItems(
        const FormatDocument *document, int open)
{
    const int close = document->match(open);
    const Token before = document->token(open - 1);
    // Splits call arguments directly when not inside `if (` or `while (`.
    if (before != IF
        && before != WHILE
        && isArgumentTarget(document, open)
    ) {
        return splitArguments(document, open, close);
    }
    QList<QPair<int, int > > items;
    int first = open + 1;
    // Splits condition items at top-level `&&` and `||` operators.
    for (int i = first; i < close; ++i) {
        const Token token = document->token(i);
        // Jumps over matched nested `( )`, `[ ]`, or `{ }` groups.
        if ((token == LPAREN
                || token == LBRACK
                || token == LBRACE)
            && document->match(i) > i
        ) {
            i = document->match(i);
        } else if (token == QUESTION) {
            // Treats ternary expressions inside parens as a single condition.
            return QList<QPair<int, int > >() << qMakePair(
                open + 1,
                close - 1
            );
        } else if (token == ANDAND || token == OROR) {
            // Ends the previous boolean operand before `&&` or `||`.
            items << qMakePair(first, i - 1);
            first = i + 1;
        }
    }
    // Appends the trailing item after the final operator when non-empty.
    if (first < close) {
        items << qMakePair(first, close - 1);
    }
    return items;
}

static int enclosingArgumentTarget(const FormatDocument *document, int token)
{
    // Scans backward for the innermost matched argument target holding `token`.
    for (int i = token - 1; i >= 1; --i) {
        // Returns the first argument-target `(` whose close covers `token`.
        if (isArgumentTarget(document, i) && document->match(i) >= token) {
            return i;
        }
    }
    return -1;
}

static int enclosingConditionTarget(const FormatDocument *document, int token)
{
    // Scans backward for a call or multi-operand condition enclosing `token`.
    for (int i = token - 1; i >= 1; --i) {
        // Ignores tokens that are not an enclosing `(` covering `token`.
        if (document->token(i) != LPAREN || document->match(i) < token) {
            continue;
        }
        // Returns `(` if it hosts arguments or multiple `&&`/`||` operands.
        if (isArgumentTarget(document, i)
            || targetItems(document, i).size() > 1
        ) {
            return i;
        }
    }
    return -1;
}

static int rootConditionTarget(const FormatDocument *document, int token)
{
    int root = enclosingConditionTarget(document, token + 1);
    // Walks outward through enclosing targets until an `if`/`while` or top.
    while (root >= 0) {
        const Token before = root > 0 ? document->token(root - 1) : NOTOKEN;
        // Stops immediately at the condition `(` of an `if` or `while`.
        if (before == IF || before == WHILE) {
            return root;
        }
        const int parent = enclosingConditionTarget(document, root);
        // Returns the outermost condition `(` when no enclosing parent exists.
        if (parent < 0) {
            return root;
        }
        root = parent;
    }
    return -1;
}

static int scanConditionBundleCount(
        const FormatDocument *document,
        int first,
        int end,
        bool descendCalls,
        bool descendGroups)
{
    int operands = 1;
    int depth = 0;
    // Counts `&&`/`||` operands across `[first, end]` with descent flags.
    for (int k = first; k <= end; ++k) {
        const Token token = document->token(k);
        // Skips braced initializers and block literals without descending.
        if (token == LBRACE && document->match(k) > k) {
            k = document->match(k);
            continue;
        }
        // Either descends into calls or groups or skips past their close.
        if (token == LPAREN || token == LBRACK) {
            const int close = document->match(k);
            // Checks whether the matched group should be traversed or skipped.
            if (close > k) {
                const bool isCall = token == LPAREN
                    && isFunctionCallParen(document, k);
                const bool descend = isCall ? descendCalls : descendGroups;
                // Skips over the group when descent is off or bounds overflow.
                if ( ! descend || k > end || close > end) {
                    k = close;
                    continue;
                }
                ++depth;
                continue;
            }
        }
        // Decrements depth on closing brackets or stops at the outer close.
        if (token == RPAREN || token == RBRACK || token == RBRACE) {
            // Stops counting once the enclosing condition delimiter closes.
            if (depth == 0) {
                break;
            }
            --depth;
            continue;
        }
        // Stops counting at a top-level expression or argument separator.
        if (depth == 0
            && (token == SEMIC
                || token == COMMA
                || token == QUESTION
                || token == COLON)
        ) {
            break;
        }
        // Increments the operand count for each `&&` or `||` seen.
        if (token == ANDAND || token == OROR) {
            ++operands;
        }
    }
    return operands;
}

static void directCalls(
        const FormatDocument *document,
        int first,
        int last,
        QList<int > *calls)
{
    // Collects top-level call `(` indices inside `[first, last]`.
    for (int i = first; i <= last; ++i) {
        // Appends each call target `(` and jumps over its argument list.
        if (isArgumentTarget(document, i)) {
            calls->append(i);
            i = document->match(i);
        }
    }
}
}

/*!
    Counts arguments of calls reached from the target: zero selects the
    target, negative depths select parents, and positive depths select calls
    within its arguments. A positive argument selects that one-based item;
    zero selects all items. Returns -1 when no target exists at that depth.
*/
int FormatScopeConditions::argumentTarget(int token) const
{
    // Accepts `token` directly when it already opens an argument target.
    if (isArgumentTarget(m_document, token)) {
        return token;
    }
    // Accepts `token + 1` when called on a callee identifier before `(`.
    if (isArgumentTarget(m_document, token + 1)) {
        return token + 1;
    }
    return enclosingArgumentTarget(m_document, token);
}

qreal FormatScopeConditions::remainingSpace(int token, bool direct) const
{
    const int open = direct ? token : this->argumentTarget(token);
    // Returns zero remaining space when no target `(` exists around `token`.
    if (open < 0) {
        return 0;
    }
    const int line = m_document->symbolLine(open);
    const QByteArray head = m_document->text().mid(
        m_document->lineStart(line),
        m_document->symbolEnd(open) - m_document->lineStart(line)
    );
    const int maximum = wrapMaxAt(
        m_document,
        m_document->symbols().at(open).from
    );
    return 100.0 * (maximum - textWidth(head)) / maximum;
}

/*!
    Marks the line that holds the token @a token as used up to the column
    @a column, for a rule that lays the line out anew: spaceRemaining() at a
    token of that line then counts from that column. A later reserve() moves
    the mark to its own line.
*/
void FormatScopeConditions::reserve(int token, int column)
{
    m_reservedLine = m_document->symbolLine(token);
    m_reservedColumn = column;
}

/*!
    Builds the share of `[Structure] wrapMax`, in percents, that is left on
    the line of the token @a token: past the column that reserve() marked on
    that line, else past the token's end. A token past `wrapMax` leaves a
    negative share, and a token of no line leaves none.
*/
qreal FormatScopeConditions::spaceRemaining(int token) const
{
    // Guards against invalid or out-of-range token indices.
    if (token < 0) {
        return 0;
    }
    // Uses the line's reserved width when the caller pre-reserved columns.
    if (m_reservedLine >= 0
        && m_document->symbolLine(token) == m_reservedLine
    ) {
        const int maximum = wrapMaxAt(
            m_document,
            m_document->symbols().at(token).from
        );
        return 100.0 * (maximum - m_reservedColumn) / maximum;
    }
    return this->remainingSpace(token, true);
}

/*!
    Tells in @a value whether the list at the token @a token (the list it
    opens, else the argument list that holds it) is of the kind @a kind, in
    any case: `array`, a brace initializer list; `call`, a call's arguments;
    or `condition`, the condition of an `if` or a `while`. It looks at the
    document each time it is asked; returns false for another kind.
*/
bool FormatScopeConditions::targetIs(
        int token, const QString & kind, bool *value) const
{
    const Token own = m_document->token(token);
    const int open = own == LBRACE || own == LPAREN
        ? token : this->argumentTarget(token);
    const Token opening = open >= 0 ? m_document->token(open) : NOTOKEN;
    const Token before = open > 0 ? m_document->token(open - 1) : NOTOKEN;
    const bool isCondition = opening == LPAREN && (before == IF
        || before == WHILE);
    // Matches `array`, `call`, or `condition` target kind case-insensitively.
    if (kind.compare(QLL("array"), Qt::CaseInsensitive) == 0) {
        *value = opening == LBRACE
            && m_document->braceScope(open) == FormatDocument::InitScope;
    } else if (kind.compare(QLL("call"), Qt::CaseInsensitive) == 0) {
        // Matches parenthesized argument lists other than control conditions.
        *value = open >= 0
            && isArgumentTarget(m_document, open)
            && ! isCondition;
    } else if (kind.compare(QLL("condition"), Qt::CaseInsensitive) == 0) {
        // Matches `if (` and `while (` parenthesized control conditions.
        *value = isCondition;
    } else {
        // Rejects unknown target kind names by returning false.
        return false;
    }
    return true;
}

int FormatScopeConditions::argumentCount(
        int token, int depth, int argument) const
{
    return this->countTargets(
        this->argumentTarget(token),
        depth,
        argument,
        false
    );
}

bool FormatScopeConditions::conditionCount(
        int token,
        const QString & per,
        const int *knownCount,
        qreal *count) const
{
    // Guards token index bounds before counting logical condition operands.
    if (token < 0 || token >= m_document->symbols().size()) {
        return false;
    }
    const QString mode = per.trimmed().toLower();
    // Counts operands left on the current source line for `per = line`.
    if (mode == QLL("line")) {
        // Reuses caller-computed count directly when `knownCount` is supplied.
        if (knownCount) {
            *count = *knownCount;
            return true;
        }
        const int line = m_document->symbolLine(token);
        const int first = qMax(token, m_document->firstSymbolOfLine(line));
        const int last = m_document->lastSymbolOfLine(line);
        *count = scanConditionBundleCount(
            m_document,
            first,
            last,
            false,
            false
        );
        return true;
    }
    // Rejects unknown `wrapConditionsPer` values besides pair variants.
    if (mode != QLL("pair")
        && mode != QLL("pair-bundle")
        && mode != QLL("pair-root")
    ) {
        return false;
    }
    const bool isRoot = mode == QLL("pair-root");
    const bool isBundle = mode == QLL("pair-bundle");
    int first = token;
    int end = m_document->symbols().size() - 1;
    // Selects root condition span or current `( ... )` operand range.
    if (isRoot) {
        const int root = rootConditionTarget(m_document, token);
        // Bounds scan to the interior of the enclosing root `(`/` )` pair.
        if (root >= 0 && m_document->match(root) > root) {
            first = root + 1;
            end = m_document->match(root) - 1;
        }
    } else if ((m_document->token(token) == LPAREN
            || m_document->token(token) == LBRACK)
        && m_document->match(token) > token
    ) {
        // Bounds scan strictly inside the parenthesized or indexed sub-group.
        first = token + 1;
        end = m_document->match(token) - 1;
    }
    *count = scanConditionBundleCount(
        m_document,
        first,
        end,
        isRoot,
        isRoot || isBundle
    );
    return true;
}

int FormatScopeConditions::conditionArgumentCount(
        int token, int depth, int argument) const
{
    // Requires a balanced `(` opener before counting condition branches.
    if (token < 0
        || token >= m_document->symbols().size()
        || m_document->token(token) != LPAREN
        || m_document->match(token) <= token
    ) {
        return -1;
    }
    return this->countTargets(token, depth, argument, true);
}

int FormatScopeConditions::countTargets(
        int target,
        int depth,
        int argument,
        bool condition) const
{
    // Aborts when initial target index or argument slot is invalid.
    if (target < 0 || argument < 0) {
        return -1;
    }
    // Walks outward to parent targets when caller specifies negative `depth`.
    while (depth < 0) {
        target = condition ? enclosingConditionTarget(m_document, target)
                           : enclosingArgumentTarget(m_document, target);
        // Returns -1 immediately once climbing runs out of enclosing targets.
        if (target < 0) {
            return -1;
        }
        ++depth;
    }
    QList<int > targets;
    targets << target;
    // Descends `depth` levels into child call targets across selected args.
    for (int level = 0; level < depth; ++level) {
        QList<int > next;
        // Collects nested call openers inside each current level target.
        for (int k = 0; k < targets.size(); ++k) {
            const int open = targets.at(k);
            const QList<QPair<int, int > > items =
                targetItems(m_document, open);
            // Filters top-level `argument` slot and collects nested `call(`.
            for (int i = 0; i < items.size(); ++i) {
                // Skips unselected 1-based slots on the initial descent hop.
                if (level == 0 && argument > 0 && i + 1 != argument) {
                    continue;
                }
                directCalls(
                    m_document,
                    items.at(i).first,
                    items.at(i).second,
                    &next
                );
            }
        }
        // Returns -1 when no nested target lists exist at `level`.
        if (next.isEmpty()) {
            return -1;
        }
        targets = next;
    }
    int count = 0;
    // Sums items across reached target lists, treating `(void)` as zero.
    for (int i = 0; i < targets.size(); ++i) {
        const int open = targets.at(i);
        const QList<QPair<int, int > > items = targetItems(
            m_document,
            open
        );
        // Skips empty C-style `(void)` parameter declarations in item count.
        if (items.size() == 1
            && m_document->token(items.first().first) == VOID
            && items.first().first == items.first().second
            && isDeclarationParen(m_document, open)
        ) {
            continue;
        }
        count += items.size();
    }
    return count;
}

/*!
    Evaluates the argument-count setting at @a token, for a list of
    @a count arguments; `spaceRemaining` is measured from the target's
    column, only when the setting reaches it.
*/
bool FormatScopeConditions::argsOver(int token, int count)
{
    return this->countOver(token, count, Q_NULLPTR, false);
}

/*!
    Evaluates the argument-count setting at @a token, as the argsOver()
    above does, with @a spaceRemaining as `spaceRemaining`.
*/
bool FormatScopeConditions::argsOver(int token, int count, qreal spaceRemaining)
{
    return this->countOver(token, count, &spaceRemaining, false);
}

bool FormatScopeConditions::conditionsOver(int token, int count)
{
    return this->countOver(token, count, Q_NULLPTR, true);
}

bool FormatScopeConditions::conditionsOver(
        int token, int count, qreal spaceRemaining)
{
    return this->countOver(token, count, &spaceRemaining, true);
}

/*!
    Builds how many operands a range of the condition whose `(` is at
    @a token may hold by `[Structure] wrapConditionsOver`, before every
    operator of the range breaks (see `[Structure] wrapConditionsPer`): the
    range holds @a count operands, and `spaceRemaining` is the share of
    `wrapMax` left after its `(`, which the context finds when a term asks.
    Builds 0 for as many as fit. A condition that holds gives 1, one that
    does not gives 0, and one missing a value gives the setting's number.
*/
int FormatScopeConditions::conditionsLimit(int token, int count)
{
    return this->limitOf(token, count, Q_NULLPTR);
}

/*!
    Builds the limit the conditionsLimit() above does, for a line the caller
    is still laying out, where @a spaceRemaining is the share of `wrapMax`
    left after the operand that may end that line.
*/
int FormatScopeConditions::conditionsLimit(
        int token, int count, qreal spaceRemaining)
{
    return this->limitOf(token, count, &spaceRemaining);
}

/*!
    Builds the limit of the conditionsLimit() functions, with
    @a spaceRemaining when given, else the share the context finds.
*/
int FormatScopeConditions::limitOf(
        int token, int count, const qreal *spaceRemaining)
{
    const FormatFileConfig &fileConfig = m_document->configAt(
        m_document->symbols().at(token).from
    );
    const int fallback = qMax(1, fileConfig.wrapConditionsOver);
    // Returns static `wrapConditionsOver` integer when no condition runs.
    if (fileConfig.wrapConditionsOverCondition.isEmpty()) {
        return fallback;
    }
    const ArgumentContext context(
        this,
        token,
        token,
        true,
        &count,
        spaceRemaining
    );
    const QSharedPointer<Config::Scopes::Scope > scope =
        FormatConditionContext::pushCountScope();
    const QVariant limit = resolveOf(
        QString(QLL("structure.wrapConditionsOver")),
        fileConfig.wrapConditionsOverCondition,
        &context
    );
    return limit.isValid() ? qMax(0, FormatFileConfig::countOf(limit))
                           : fallback;
}

/*!
    Resolves @a program, which the setting @a key compiled, at the token
    @a token, converted as that setting takes it (see resolveOf()):
    such as the word or the number a choice picks.
*/
QVariant FormatScopeConditions::resolveAt(
        const QString & key, const QStringList & program, int token)
{
    const ArgumentContext context(
        this,
        token,
        this->argumentTarget(token),
        false,
        Q_NULLPTR,
        Q_NULLPTR
    );
    const QSharedPointer<Config::Scopes::Scope > scope =
        FormatConditionContext::pushCountScope();
    return resolveOf(key, program, &context);
}

QVariant FormatScopeConditions::settingAt(const QString & key, int token)
{
    const ArgumentContext context(
        this,
        token,
        this->argumentTarget(token),
        false,
        Q_NULLPTR,
        Q_NULLPTR
    );
    const FormatFileConfig &config = m_document->configAt(
        m_document->symbols().at(token).from
    );
    return config.resolveSetting(key, &context);
}

int FormatScopeConditions::operatorPadding(int token)
{
    const FormatFileConfig &config = m_document->configAt(
        m_document->symbols().at(token).from
    );
    // Returns static `operatorPadding` when no rule expression overrides it.
    if (config.operatorPaddingCondition.isEmpty()) {
        return config.operatorPadding;
    }
    const QVariant value = this->resolveAt(
        QString(QLL("structure.operatorPadding")),
        config.operatorPaddingCondition,
        token
    );
    return value.isValid() ? qMax(0, FormatFileConfig::countOf(value)) : 0;
}

bool FormatScopeConditions::countOver(
        int token,
        int count,
        const qreal *spaceRemaining,
        bool condition)
{
    const FormatFileConfig &fileConfig = m_document->configAt(
        m_document->symbols().at(token).from
    );
    const QStringList &program = condition
        ? fileConfig.wrapConditionsOverCondition
        : fileConfig.wrapArgsOverCondition;
    const int limit = condition ? fileConfig.wrapConditionsOver
                                : fileConfig.wrapArgsOver;
    // Compares `count` directly against static `limit` when unconditioned.
    if (program.isEmpty()) {
        return count > limit;
    }
    const int target = condition ? token : this->argumentTarget(token);
    const ArgumentContext context(
        this,
        token,
        target,
        condition,
        condition ? &count : Q_NULLPTR,
        spaceRemaining
    );
    const QSharedPointer<Config::Scopes::Scope > scope =
        FormatConditionContext::pushCountScope();
    const QVariant over = resolveOf(
        QString(condition ? QLL("structure.wrapConditionsOver") : QLL("structure.wrapArgsOver")),
        program,
        &context
    );
    return over.isValid() ? over.toDouble() != 0 : count > limit;
}
