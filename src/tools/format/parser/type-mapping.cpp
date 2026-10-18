// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./type-mapping.h"

#include "../rules/args-array.h"
#include "../rules/template-object.h"
#include "../format-document.h"
#include "../format-file-config.h"
#include "./condition-context.h"

#include "config-cache.h"
#include "config-condition.h"
#include "config-name.h"
#include "config-scopes.h"
#include "config-types.h"

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QRegExp>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>

namespace FormatTypeMapping {

/*!
    Answers `args` for the call that a call template turns
    (see FormatTemplateObject): its arguments, as written.
*/
class FormatCallTemplateContext : public FormatConditionContext
{
    typedef FormatConditionContext super;
public:

    inline explicit FormatCallTemplateContext(
            FormatArgsArray *arguments,
            const FormatConditionContext *place = Q_NULLPTR)
        : m_arguments(arguments), m_place(place) {}

    inline FormatArgsArray *callArguments() const Q_DECL_OVERRIDE_IL
    {
        return m_arguments;
    }

    inline QStringList onNames() const Q_DECL_OVERRIDE_IL
    {
        return m_place ? m_place->names() : QStringList();
    }

    inline QStringList onEnumKeys() const Q_DECL_OVERRIDE_IL
    {
        return Config::Evaluator::CompileContext::anyEnumKeys();
    }

    inline const FormatFileConfig *fileConfig() const Q_DECL_OVERRIDE_IL
    {
        return m_place ? m_place->fileConfig() : Q_NULLPTR;
    }

    inline bool predicate(
            const QString & name,
            bool *value
        ) const Q_DECL_OVERRIDE_IL
    {
        return m_place && m_place->predicate(name, value);
    }

    inline bool argumentCount(
            int depth,
            int argument,
            qreal *count
        ) const Q_DECL_OVERRIDE_IL
    { return m_place && m_place->argumentCount(depth, argument, count); }

    inline bool spaceRemaining(qreal *percent) const Q_DECL_OVERRIDE_IL
    { return m_place && m_place->spaceRemaining(percent); }

    inline bool isTarget(
            const QString & kind,
            bool *value
        ) const Q_DECL_OVERRIDE_IL
    { return m_place && m_place->isTarget(kind, value); }

private:
    FormatArgsArray *m_arguments;
    const FormatConditionContext *m_place;
};

/*!
    Builds the full name @a name without its leading `::`, if any.
*/
static QString fullName(const QString & name)
{
    return name.startsWith(QLL("::")) ? name.mid(2) : name;
}

/*!
    Builds the pattern of the key @a key: its full name, in which each `*`
    captures any part of a name.
*/
static QRegExp keyPattern(const QString & key)
{
    const QString name = fullName(key).section(QLatin1Char('('), 0, 0);
    const QStringList pieces = name.split(QLatin1Char('*'));
    QStringList escaped;
    // Escapes each literal segment around wildcard `*` tokens.
    const int piecesCount = pieces.size();
    for (int i = 0; i < piecesCount; ++i) {
        escaped << QRegExp::escape(pieces.at(i));
    }
    return QRegExp(escaped.join(QString(QLL("([A-Za-z0-9_]*)"))));
}

/*!
    Tells whether the last part of the key @a key (after its last `::`) may
    match the identifier @a last.
*/
bool lastPartMatches(
        const QString & key,
        const QString & last)
{
    const QString name = fullName(key).section(QLatin1Char('('), 0, 0);
    const int scope = name.lastIndexOf(QLL("::"));
    return keyPattern(name.mid(scope < 0 ? 0 : scope + 2)).exactMatch(last);
}

QString readName(
        const FormatDocument *document,
        int from,
        int *end)
{
    QString name;
    int k = from;
    // Preserves a leading global `::` qualifier when present.
    if (document->token(k) == SCOPE) {
        name = QString(QLL("::"));
        ++k;
    }
    // Reads alternating identifier and `::` segments across the name.
    const int symbolsCount = document->symbols().size();
    while (k < symbolsCount
        && document->token(k) == IDENTIFIER
    ) {
        name += QString::fromLatin1(document->lexem(k));
        *end = k;
        // Advances into the next segment when `::identifier` follows.
        if (k + 2 < document->symbols().size()
            && document->token(k + 1) == SCOPE
            && document->token(k + 2) == IDENTIFIER
        ) {
            name += QLL("::");
            k += 2;
        } else {
            // Stops once no further `::identifier` suffix remains.
            break;
        }
    }
    return name;
}
QStringList visibleScopes(
        const FormatDocument *document,
        int index)
{
    QStringList names;
    QList<QStringList > usings;
    names << QString();
    usings << QStringList();
    QString pending;
    bool hasPending = false;
    // Tracks active namespace and `using namespace` scopes up to `index`.
    for (int k = 0; k < index; ++k) {
        // Skips preprocessor directive tokens so they do not alter brace state.
        if (document->isDirectiveLine(document->symbolLine(k))) {
            continue;
        }
        const Token token = document->token(k);
        // Captures namespace block names ahead of their opening `{`.
        if (token == NAMESPACE
            && k + 1 < index
            && (k == 0
                || document->token(k - 1) != USING
            )
        ) {
            int end = k;
            const QString name = document->token(k + 1) == IDENTIFIER
                ? readName(document, k + 1, &end) : QString();
            // Arms the pending namespace scope when `{` follows the header.
            if (end + 1 < index && document->token(end + 1) == LBRACE) {
                pending = name.isEmpty()
                    ? names.last()
                    : (names.last().isEmpty()
                        ? name : names.last() + QLL("::") + name);
                hasPending = true;
                k = end;
            }
        } else if (token == USING
            && k + 2 < index
            && document->token(k + 1) == NAMESPACE
        ) {
            // Records `using namespace` directives active in the current block.
            int end = k + 1;
            const QString name = readName(document, k + 2, &end);
            // Registers globally qualified `using ::Ns` or local relatives.
            if (name.startsWith(QLL("::"))) {
                usings.last() << name.mid(2);
            } else if ( ! name.isEmpty()) {
                // Adds the written name and its enclosing-namespace resolution.
                usings.last() << name;
                // Prepends the current enclosing namespace when non-empty.
                if ( ! names.last().isEmpty()) {
                    usings.last() << names.last() + QLL("::") + name;
                }
            }
            k = end;
        } else if (token == LBRACE) {
            // Pushes either the pending namespace or the enclosing scope copy.
            names << (hasPending ? pending : names.last());
            usings << QStringList();
            hasPending = false;
        } else if (token == RBRACE && names.size() > 1) {
            // Pops the inner scope stack when leaving a braced block.
            names.removeLast();
            usings.removeLast();
        }
    }
    QStringList scopes;
    QStringList parts = names.last().isEmpty()
        ? QStringList() : names.last().split(QString(QLL("::")));
    // Emits enclosing namespace prefixes from innermost to outermost.
    while ( ! parts.isEmpty()) {
        scopes << parts.join(QString(QLL("::")));
        parts.removeLast();
    }
    scopes << QString();
    // Appends active `using namespace` scopes in outward appearance order.
    const int usingsCount = usings.size();
    for (int i = 0; i < usingsCount; ++i) {
        // Iterates each imported namespace inside stack level `i`.
        const int usingsTotal = usings.at(i).size();
        for (int u = 0; u < usingsTotal; ++u) {
            // Avoids duplicate scope entries across nested blocks.
            if ( ! scopes.contains(usings.at(i).at(u))) {
                scopes << usings.at(i).at(u);
            }
        }
    }
    return scopes;
}

/*!
    Builds the full names that the name @a written (as the source spells it)
    may stand for in a location that sees @a scopes.
*/
QStringList candidates(
        const QString & written,
        const QStringList & scopes)
{
    // Resolves leading `::` names directly at global scope.
    if (written.startsWith(QLL("::"))) {
        return QStringList() << written.mid(2);
    }
    QStringList names;
    // Qualifies `written` with every enclosing or imported scope prefix.
    const int scopesCount = scopes.size();
    for (int i = 0; i < scopesCount; ++i) {
        names << (scopes.at(i).isEmpty() ? written
                                         : scopes.at(i) + QLL("::") + written);
    }
    return names;
}

/*!
    Binds @a arguments to the numbered placeholders in @a key and writes
    them to @a bound. A key without a parameter list takes every call.
*/
static bool bindArguments(
        const QString & key,
        const QStringList & arguments,
        QStringList *bound)
{
    const int open = key.indexOf(QLatin1Char('('));
    // Passes all arguments straight through when `key` has no parameter list.
    if (open < 0) {
        *bound = arguments;
        return true;
    }
    // Rejects malformed parameter keys that omit their closing parenthesis.
    if ( ! key.endsWith(QLatin1Char(')'))) {
        return false;
    }
    const QString inner = key.mid(open + 1, key.size() - open - 2).trimmed();
    const QStringList parameters = inner.isEmpty()
        ? QStringList() : inner.split(QLatin1Char(','));
    // Requires the call argument count to match the key parameter arity.
    if (parameters.size() != arguments.size()) {
        return false;
    }
    const QRegExp parameter(QString(QLL("^\\$([1-9][0-9]*)$")));
    bound->clear();
    // Binds each numbered `$1..$N` slot and checks repeated slot agreement.
    const int parametersCount = parameters.size();
    for (int i = 0; i < parametersCount; ++i) {
        // Requires every parameter slot in `key` to be a `$N` placeholder.
        if ( ! parameter.exactMatch(parameters.at(i).trimmed())) {
            return false;
        }
        bool valid = false;
        const int index = parameter.cap(1).toInt(&valid) - 1;
        // Ensures placeholder numbers form a valid 1..N permutation.
        if ( ! valid || index < 0 || index >= parameters.size()) {
            return false;
        }
        // Grows `bound` when an out-of-order `$N` appears before lower slots.
        while (bound->size() <= index) {
            bound->append(QString());
        }
        // Fails the match when duplicate placeholders see different args.
        if ( ! bound->at(index).isNull()
            && bound->at(index) != arguments.at(i)
        ) {
            return false;
        }
        (*bound)[index] = arguments.at(i);
    }
    return true;
}

/*!
    Finds the first mapping of @a mappings whose key matches one of the full
    names @a names, and gives what its first `*` matched to @a capture; -1
    for none, and for a mapping to `keep-as-is`.
*/
int mappingOf(
        const QList<QPair<QString, QString > > & mappings,
        const QStringList & names,
        const QStringList & arguments,
        QString *capture,
        QStringList *bound)
{
    // Tests mapping rules in configuration order against candidate full names.
    const int mappingsCount = mappings.size();
    for (int m = 0; m < mappingsCount; ++m) {
        QRegExp pattern = keyPattern(mappings.at(m).first);
        // Checks each candidate scope-qualified spelling of the callee.
        const int namesCount = names.size();
        for (int n = 0; n < namesCount; ++n) {
            // Skips names that do not match the mapping key pattern.
            if ( ! pattern.exactMatch(names.at(n))) {
                continue;
            }
            // Requires the call arguments to bind cleanly to the key slots.
            if ( ! bindArguments(mappings.at(m).first, arguments, bound)) {
                continue;
            }
            // Treats explicit `keep-as-is` rules as no replacement needed.
            if (mappings.at(m).second == QLL("keep-as-is")) {
                return -1;
            }
            *capture = pattern.captureCount() > 0 ? pattern.cap(1) : QString();
            return m;
        }
    }
    return -1;
}

/*!
    Builds the shortest spelling of the full name @a name in a location that
    sees @a scopes: the qualifier of a scope it sees is left out.
*/
QString shortestName(
        const QString & name,
        const QStringList & scopes)
{
    const QStringList parts = fullName(name).split(QString(QLL("::")));
    // Tries stripping the longest enclosing prefix visible in `scopes` first.
    const int partsCount = parts.size();
    for (int start = partsCount - 1; start > 0; --start) {
        const QString prefix = QStringList(parts.mid(0, start))
            .join(QString(QLL("::")));
        // Drops `prefix` once it is already visible at the call site.
        if (scopes.contains(prefix)) {
            return QStringList(parts.mid(start)).join(QString(QLL("::")));
        }
    }
    return parts.join(QString(QLL("::")));
}

/*!
    Tells whether the `:` before the token at @a index of @a document ends the
    first branch of a `?:`: a `?` comes before that `:` in the same expression.
*/
static bool isTernaryElse(
        const FormatDocument *document,
        int index)
{
    // Scans backward from `:` over balanced brackets looking for `?`.
    for (int k = index - 2; k >= 0; --k) {
        const Token token = document->token(k);
        // Jumps across matched closing brackets to stay at the same depth.
        if ((token == RPAREN
                || token == RBRACK
                || token == RBRACE
            )
            && document->match(k) >= 0
        ) {
            k = document->match(k);
            continue;
        }
        // Confirms this `:` belongs to a ternary expression when `?` appears.
        if (token == QUESTION) {
            return true;
        }
        // Stops at enclosing delimiters because no matching `?` belongs here.
        if (token == SEMIC
            || token == LBRACE
            || token == LPAREN
            || token == LBRACK
            || token == COMMA
            || token == COLON
        ) {
            return false;
        }
    }
    return false;
}

/*!
    Tells whether the token at @a index of @a document sits in the body of a
    function: the innermost `{` still open before it opens the body of a
    function, or a block within such a body.
*/
static bool inFunctionBody(
        const FormatDocument *document,
        int index)
{
    // Walks backward past balanced groups to locate the innermost open `{`.
    for (int k = index - 1; k >= 0; --k) {
        const Token token = document->token(k);
        // Skips matched closed groups at deeper nesting levels.
        if ((token == RBRACE
                || token == RPAREN
                || token == RBRACK
            )
            && document->match(k) >= 0
        ) {
            k = document->match(k);
            continue;
        }
        // Inspects the scope kind of the enclosing `{` to confirm a body.
        if (token == LBRACE) {
            const FormatDocument::Scope scope = document->braceScope(k);
            return scope == FormatDocument::FunctionScope
                || scope == FormatDocument::BlockScope;
        }
    }
    return false;
}

/*!
    Tells whether the call that starts at the token @a index of @a document
    is one, not a declaration: it stands in an expression (after an
    operator, an opening bracket, a comma, `return`, or the `:` of a `?:`),
    or starts a statement in a function's body. A constructor's declaration
    and a `new` are none.
*/
bool isCall(
        const FormatDocument *document,
        int index)
{
    // Guards against index zero having no preceding token to inspect.
    if (index < 1) {
        return false;
    }
    // Dispatches on the preceding token to distinguish calls from signatures.
    switch (document->token(index - 1)) {
    case EQ:
    case EQEQ:
    case NE:
    case LTLT:
    case PLUS:
    case PLUS_EQ:
    case MINUS:
    case NOT:
    case ANDAND:
    case OROR:
    case RETURN:
    case QUESTION:
    case LPAREN:
    case LBRACK:
    case COMMA:
        return true;
    case COLON:
        return isTernaryElse(document, index);
    case SEMIC:
    case LBRACE:
    case RBRACE:
        return inFunctionBody(document, index);
    default:
        return false;
    }
}

/*!
    Trims @a text while keeping a trailing newline that may end a comment.
*/
static QString sourceArgument(const QString & text)
{
    const QString trimmed = text.trimmed();
    int end = text.size();
    // Strips trailing whitespace while recording whether it held a newline.
    while (end > 0 && text.at(end - 1).isSpace()) {
        --end;
    }
    const QString trailing = text.mid(end);
    return trailing.contains(QLatin1Char('\n')) ? trimmed + trailing : trimmed;
}

/*!
    Builds the arguments of the call whose parentheses are the tokens
    @a open and @a close of @a document, each as the source writes it.
*/
QStringList callArguments(
        const FormatDocument *document,
        int open,
        int close)
{
    QStringList arguments;
    int first = open + 1;
    int from = document->symbolEnd(open);
    // Splits tokens between `open` and `close` on top-level commas.
    for (int k = open + 1; k <= close; ++k) {
        const Token token = document->token(k);
        // Jumps past balanced nested `( )`, `[ ]`, or `{ }` groups.
        if ((token == LPAREN
                || token == LBRACK
                || token == LBRACE
            )
            && document->match(k) > k
            && k < close
        ) {
            k = document->match(k);
            continue;
        }
        // Finalizes an argument slice at each comma or the closing `)`.
        if (token == COMMA || k == close) {
            // Appends non-empty argument slices while ignoring empty `()`.
            if (k > first) {
                const int to = document->symbols().at(k).from;
                arguments << sourceArgument(
                    QString::fromLatin1(
                        document->text().mid(from, to - from)
                    )
                );
            }
            first = k + 1;
            from = document->symbolEnd(k);
        }
    }
    return arguments;
}

/*!
    Splits the argument list @a inner (the text between a call's
    parentheses) at its commas outside brackets, literals and comments.
*/
static QStringList splitArguments(const QString & inner)
{
    QStringList arguments;
    // Returns empty immediately when there are no non-whitespace arguments.
    if (inner.trimmed().isEmpty()) {
        return arguments;
    }
    int depth = 0;
    QChar quote;
    int first = 0;
    // Scans `inner` character by character with a sentinel `,` at `size()`.
    const int innerCount = inner.size();
    for (int k = 0; k <= innerCount; ++k) {
        const QChar c = k < inner.size() ? inner.at(k)
                                         : QChar(QLatin1Char(','));
        // Tracks escape sequences and closing quotes inside literals.
        if ( ! quote.isNull()) {
            // Skips escaped characters inside string or char literals.
            if (c == QLatin1Char('\\')) {
                ++k;
            } else if (c == quote) {
                // Exits the active quoted literal on a matching quote.
                quote = QChar();
            }
            continue;
        }
        // Skips block comments without counting commas or brackets inside.
        if (c == QLatin1Char('/')
            && k + 1 < inner.size()
            && inner.at(k + 1) == QLatin1Char('*')
        ) {
            const int end = inner.indexOf(QLL("*/"), k + 2);
            k = end < 0 ? inner.size() - 1 : end + 1;
        } else if (c == QLatin1Char('/')
            && k + 1 < inner.size()
            && inner.at(k + 1) == QLatin1Char('/')
        ) {
            // Skips line comments through the end of their line.
            const int end = inner.indexOf(QLatin1Char('\n'), k + 2);
            k = end < 0 ? inner.size() - 1 : end;
        } else if (c == QLatin1Char('R')
            && k + 1 < inner.size()
            && inner.at(k + 1) == QLatin1Char('"')
        ) {
            // Skips C++ raw string literals up to their matching delimiter.
            const int open = inner.indexOf(QLatin1Char('('), k + 2);
            // Advances past the raw literal closing sequence if well-formed.
            if (open >= 0) {
                const QString end = QLatin1Char(')')
                    + inner.mid(k + 2, open - k - 2)
                    + QLatin1Char('"');
                const int close = inner.indexOf(end, open + 1);
                // Moves the scan cursor to the closing `"` of the raw literal.
                if (close >= 0) {
                    k = close + end.size() - 1;
                }
            }
        } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            // Enters a regular string or character literal.
            quote = c;
        } else if (c == QLatin1Char('(')
            || c == QLatin1Char('[')
            || c == QLatin1Char('{')
        ) {
            // Increases delimiter nesting depth on an opening bracket.
            ++depth;
        } else if (c == QLatin1Char(')')
            || c == QLatin1Char(']')
            || c == QLatin1Char('}')
        ) {
            // Decreases delimiter nesting depth on a closing bracket.
            --depth;
        } else if (c == QLatin1Char(',') && depth == 0) {
            // Emits the finished top-level argument slice at depth zero.
            arguments << sourceArgument(inner.mid(first, k - first));
            first = k + 1;
        }
    }
    return arguments;
}

/*!
    Builds the values of the literal list @a text, the arguments that a call
    template passes to a member of `args`: each a C++ string literal or a
    whole number. Returns false for any other argument.
*/
static bool literalValues(
        const QString & text,
        QVariantList *values)
{
    QStringList pieces;
    QString piece;
    bool quoted = false;
    // Splits `text` on commas outside double-quoted string literals.
    const int textCount = text.size();
    for (int k = 0; k < textCount; ++k) {
        const QChar c = text.at(k);
        // Preserves escaped characters inside double-quoted literal pieces.
        if (quoted && c == QLatin1Char('\\') && k + 1 < text.size()) {
            piece += text.mid(k, 2);
            ++k;
            continue;
        }
        // Toggles string literal state or splits an unquoted comma separator.
        if (c == QLatin1Char('"')) {
            quoted = ! quoted;
        } else if (c == QLatin1Char(',') && ! quoted) {
            // Records the completed unquoted literal piece.
            pieces << piece.trimmed();
            piece.clear();
            continue;
        }
        piece += c;
    }
    // Rejects unterminated string literals inside template arguments.
    if (quoted) {
        return false;
    }
    // Keeps the final trailing piece when any content or prior piece exists.
    if ( ! piece.trimmed().isEmpty() || ! pieces.isEmpty()) {
        pieces << piece.trimmed();
    }
    // Parses each trimmed piece as an unescaped string or base-10 integer.
    const int piecesCount = pieces.size();
    for (int i = 0; i < piecesCount; ++i) {
        const QString & literal = pieces.at(i);
        // Unescapes C++ double-quoted literal pieces directly into `QString`.
        if (literal.size() >= 2
            && literal.startsWith(QLatin1Char('"'))
            && literal.endsWith(QLatin1Char('"'))
        ) {
            QString value = literal.mid(1, literal.size() - 2);
            value.replace(QLL("\\\""), QLL("\"")).replace(
                QLL("\\\\"),
                QLL("\\")
            );
            *values << value;
            continue;
        }
        bool isNumber = false;
        const int number = literal.toInt(&isNumber);
        // Fails when a template argument is neither a string nor an integer.
        if ( ! isNumber) {
            return false;
        }
        *values << number;
    }
    return true;
}

/*!
    Resolves what the member @a name of @a object gives with @a values,
    at the place @a context stands for. Builds an invalid value if it
    has no result there.
*/
static QVariant resolveMember(
        Config::Object *object,
        const QString & name,
        const QVariantList & values,
        const FormatConditionContext *context)
{
    Config::Scopes::Member member;
    member.object = object;
    member.name = Config::Condition::canonicalName(name);
    return Config::Scopes::resolve(member, context, values);
}

/*!
    Builds the object that the name @a name of the scopes resolves to, at
    the place @a context stands for, else null: a name whose result is no
    Config::Object, such as a plain number, counts as no such name.
*/
static Config::Object *scopeObject(
        const QString & name,
        const FormatConditionContext *context)
{
    const Config::Scopes::Member member = Config::Scopes::find(
        Config::Condition::canonicalName(name)
    );
    // Requires a registered nullary scope entry returning an object.
    if (member.isNull() || member.minimumArguments > 0) {
        return Q_NULLPTR;
    }
    return Config::Types::object(Config::Scopes::resolve(
        member,
        context,
        QVariantList()
    ));
}

/*!
    Builds the text that @a object gives at the steps of @a pattern from
    @a *position on, to @a result, and moves @a *position past them: each
    step is `[<index>]`, which calls `at(<index>)`, or `.<name>` and
    `.<name>(<literals>)`, which read or call that member. A step whose
    result is another object goes on with that object's names. Returns
    false, clearing @a result, when a member gives no result, or the last
    result is an object.
*/
static bool stepsText(
        const QString & pattern,
        int *position,
        Config::Object *object,
        const FormatConditionContext *context,
        QString *result)
{
    result->clear();
    const QRegExp index(QString(QLL("^\\[(\\d+)\\]")));
    const QRegExp member(QString(QLL("^\\.([A-Za-z_][A-Za-z0-9_]*)"
        "(\\(((?:[^\"()\\\\]|\\\\.|\"(?:[^\"\\\\]|\\\\.)*\")*)\\))?")));
    QVariant resolved;
    // Evaluates chained `[index]` and `.member(...)` steps across objects.
    while (object) {
        const QString rest = pattern.mid(*position);
        QRegExp indexAt = index;
        QRegExp memberAt = member;
        QString name;
        QVariantList values;
        // Parses either an indexed element access `[n]` or a member call.
        if (indexAt.indexIn(rest) == 0) {
            name = QString(QLL("at"));
            values << indexAt.cap(1).toInt();
            *position += indexAt.matchedLength();
        } else if (memberAt.indexIn(rest) == 0) {
            // Parses member name and optional literal argument list.
            name = memberAt.cap(1);
            // Fails when any literal argument in `.name(...)` cannot parse.
            if ( ! literalValues(memberAt.cap(3), &values)) {
                return false;
            }
            *position += memberAt.matchedLength();
        } else {
            // Stops stepping once `pattern` has no `[index]` or `.member`.
            break;
        }
        resolved = resolveMember(object, name, values, context);
        // Fails when the current object has no member or rejects arguments.
        if ( ! resolved.isValid()) {
            return false;
        }
        object = Config::Types::object(resolved);
    }
    // Fails if no final scalar value was reached at the end of the chain.
    if (object || ! resolved.isValid()) {
        return false;
    }
    *result = resolved.toString();
    return true;
}

/*!
    Fills the call template @a pattern with @a arguments, the call's own,
    which it reaches as `args`, a name of the global scope
    (see FormatTemplateObject and FormatArgsArray): `args[0]`, `args[1]`,
    and so on stand for one argument as written, and `args.<name>` or
    `args.<name>(<literals>)` for what that member of `args` answers,
    such as `args.join("<separator>")` for all of them, joined by the separator
    (each literal a C++ string literal or a whole number).
    Any other name of the scopes whose answer is an object leads on the
    same way, once a step follows it. `$1`, `$2`, and so on are short for
    `args[0]`, `args[1]`, and so on; `$*` and `$@`, outside double quotes,
    for `args.join(", ")`; and `$$` stands for a `$`.
    Returns false for an argument the call lacks, or a member the
    object does not offer.
*/
static bool fillTemplate(
        const QString & pattern,
        const QStringList & arguments,
        QString *result)
{
    const QRegExp identifier(QString(QLL("^[A-Za-z_][A-Za-z0-9_]*")));
    FormatArgsArray args(arguments);
    const FormatCallTemplateContext context(&args);
    result->clear();
    bool quoted = false;
    // Walks `pattern` expanding `$` shorthands and unquoted scope steps.
    const int patternCount = pattern.size();
    for (int k = 0; k < patternCount; ++k) {
        const QString rest = pattern.mid(k);
        QRegExp identifierAt = identifier;
        QString shorthand;

        // Copies a quoted string as it is, but for the `$` shorthands of
        // a single argument.
        if (quoted
            && rest.startsWith(QLatin1Char('\\'))
            && rest.size() > 1
        ) {
            *result += rest.left(2);
            ++k;
            continue;
        }
        // Tracks entry and exit of double-quoted literals in the template.
        if (rest.startsWith(QLatin1Char('"'))) {
            quoted = ! quoted;
            *result += QLatin1Char('"');
            continue;
        }

        // Unescapes literal `$$` into a single `$`.
        if (rest.startsWith(QLL("$$"))) {
            *result += QLatin1Char('$');
            ++k;
            continue;
        }
        // Expands unquoted `$*` and `$@` via `args.join(", ")`.
        if ( ! quoted
            && (rest.startsWith(QLL("$*"))
                || rest.startsWith(QLL("$@"))
            )
        ) {
            shorthand = QString(QLL(".join(\", \")"));
            ++k;
        } else if (rest.startsWith(QLatin1Char('$'))
            && rest.size() > 1
            && rest.at(1).isDigit()
        ) {
            // Converts 1-based `$N` shorthand into a 0-based `args[N-1]` step.
            int end = 1;
            // Consumes all digits belonging to the placeholder index.
            const int restCount = rest.size();
            while (end < restCount && rest.at(end).isDigit()) {
                ++end;
            }
            shorthand = QLatin1Char('[')
                + QString::number(rest.mid(1, end - 1).toInt() - 1)
                + QLatin1Char(']');
            k += end - 1;
        }

        // Writes what `args` answers for a shorthand.
        if ( ! shorthand.isEmpty()) {
            int position = 0;
            QString text;
            // Evaluates the `args` step and fails when an argument is missing.
            if ( ! stepsText(
                shorthand,
                &position,
                scopeObject(QString(QLL("args")), &context),
                &context,
                &text
            )) {
                result->clear();
                return false;
            }
            *result += text;
            continue;
        }

        // Writes what a name of the scopes answers, once a step follows it;
        // any other name stays as written.
        const QChar previous = k > 0 ? pattern.at(k - 1) : QChar();
        // Copies literal chars, quoted identifiers, and attached suffixes raw.
        if (quoted
            || identifierAt.indexIn(rest) != 0
            || previous.isLetterOrNumber()
            || previous == QLatin1Char('_')
            || previous == QLatin1Char(':')
            || previous == QLatin1Char('.')
        ) {
            *result += pattern.at(k);
            continue;
        }
        const QString name = identifierAt.cap(0);
        int position = k + name.size();
        Config::Object *object = Q_NULLPTR;
        // Resolves `name` as a scope object when `[` or `.` steps follow it.
        if (position < pattern.size()
            && (pattern.at(position) == QLatin1Char('[')
                || pattern.at(position) == QLatin1Char('.')
            )
        ) {
            object = scopeObject(name, &context);
        }
        // Leaves non-object identifiers untouched in the expanded text.
        if ( ! object) {
            *result += name;
            k = position - 1;
            continue;
        }
        QString text;
        // Evaluates the remaining step chain against the resolved object.
        if ( ! stepsText(pattern, &position, object, &context, &text)) {
            result->clear();
            return false;
        }
        *result += text;
        k = position - 1;
    }
    return true;
}

/*!
    Fills the placeholders of @a pattern with QString::arg() and @a arguments.
*/
static bool fillPositions(
        const QString & pattern,
        const QStringList & arguments,
        QString *result)
{
    QRegExp placeholder(QString(QLL("%L?([0-9]{1,2})")));
    QSet<int > positions;
    int position = 0;
    // Collects every unique `%1`..`%99` placeholder index referenced.
    while ((position = placeholder.indexIn(pattern, position)) >= 0) {
        positions.insert(placeholder.cap(1).toInt());
        position += placeholder.matchedLength();
    }
    // Fails when `pattern` requests more placeholders than args supply.
    if (positions.size() > arguments.size()) {
        return false;
    }
    *result = pattern;
    // Substitutes bound arguments sequentially for each placeholder index.
    const int positionsCount = positions.size();
    for (int i = 0; i < positionsCount; ++i) {
        // Fails when an expected positional argument slot was never bound.
        if (arguments.at(i).isNull()) {
            return false;
        }
        *result = result->arg(arguments.at(i));
    }
    return true;
}

/*!
    Builds what a call matched by mapping @a m of @a mappings, whose key's
    `*` matched @a capture, turns into, with @a arguments: the name to call,
    as a full name, to @a head, and the parenthesized arguments to @a call.
    A result that calls a name another key matches turns again, at most as
    often as there are mappings; hence mappings chain, and a cycle ends.
    Returns false with @a error when an argument is missing or a replacement
    expression does not resolve.

    ```cpp
    // Before: QString::fromAscii(bytes)
    // After:  QString::fromLatin1(bytes)
    ```
*/
bool replacement(
        const QList<QPair<QString, QString > > & mappings,
        int m,
        QString capture,
        QStringList arguments,
        QStringList bound,
        const FormatConditionContext *place,
        QString *head,
        QString *call,
        QString *error)
{
    // Iterates up to `mappings.size()` hops so chained mappings terminate.
    const int mappingsCount = mappings.size();
    for (int step = 0; step <= mappingsCount; ++step) {
        QString value = mappings.at(m).second;
        const QSharedPointer<Config::Scopes::Scope > scope = FormatTemplateObject::argumentScope(
            value
        );
        Q_UNUSED(scope);
        FormatArgsArray args(bound);
        const FormatCallTemplateContext context(
            &args,
            place
        );
        const Config::Name fallback(true);
        const QVariant resolved = Config::Condition::eval(
            value,
            &context,
            &fallback
        );
        const Config::EvalRes result = context.lastEvalResult();
        // Propagates evaluation failures when neither rule nor fallback holds.
        if (result.includes(Config::FailedToResolve)
            || result.includes(Config::FailedToFallback)
        ) {
            *error = context.lastError();
            return false;
        }
        const bool literal = result.includes(Config::Fallback);
        // Clears output at step 0 when a conditional rule intentionally skips.
        if ( ! resolved.isValid()) {
            // Preserves empty output when the initial mapping returns null.
            if (step == 0) {
                head->clear();
                call->clear();
            }
            return true;
        }
        // Rejects non-string or empty replacement expression results.
        if (resolved.type() != QVariant::String
            || resolved.toString().isEmpty()
        ) {
            *error = QString(QLL("the replacement expression must give a call or null"));
            return false;
        }
        value = resolved.toString();
        const QRegExp placeholder(QString(QLL("%L?[0-9]{1,2}")));
        // Expands `%1`-style positional placeholders when the
        // template uses any.
        if (placeholder.indexIn(mappings.at(m).second) >= 0) {
            QString filledPositions;
            // Reports missing arguments when positional expansion fails.
            if ( ! fillPositions(value, bound, &filledPositions)) {
                *error = QString(QLL("a template argument is missing"));
                return false;
            }
            value = filledPositions;
        }
        // Substitutes unescaped `*` with the matched key capture in fallbacks.
        if (literal) {
            QString expanded;
            // Replaces standalone `*` while leaving `$*` intact for later use.
            const int valueCount = value.size();
            for (int k = 0; k < valueCount; ++k) {
                // Substitutes `*` when not preceded by `$`.
                if (value.at(k) == QLatin1Char('*')
                    && (k == 0
                        || value.at(k - 1) != QLatin1Char('$')
                    )
                ) {
                    expanded += capture;
                } else {
                    // Copies all non-wildcard characters unchanged.
                    expanded += value.at(k);
                }
            }
            value = expanded;
        }
        const int paren = value.indexOf(QLatin1Char('('));
        // Reuses original call args when replacement specifies only a head.
        if (paren < 0) {
            *head = value.trimmed();
            *call = QLatin1Char('(')
                + arguments.join(QString(QLL(", ")))
                + QLatin1Char(')');
        } else {
            // Expands full call-template arguments when `(` is present.
            QString filled;
            // Keeps evaluated expression strings intact; fills literal strings.
            if ( ! literal) {
                filled = value;
            } else if ( ! fillTemplate(value, bound, &filled)) {
                // Aborts cleanly when the literal call template lacks an arg.
                head->clear();
                call->clear();
                *error = QString(QLL("a template argument is missing"));
                return false;
            }
            const int filledParen = filled.indexOf(QLatin1Char('('));
            *head = filled.left(filledParen).trimmed();
            *call = filled.mid(filledParen);
        }
        // Substitutes key wildcard capture into expression-evaluated heads.
        if ( ! literal
            && mappings.at(m).first.contains(QLatin1Char('*'))
        ) {
            head->replace(QLatin1Char('*'), capture);
        }
        // Validates that expression-evaluated replacements form a valid call.
        if ( ! literal) {
            const Config::Evaluator::CompileContext empty;
            // Requires a valid qualified callee name and closing parenthesis.
            if ( ! Config::Name().match(*head, &empty).isValid
                || ! call->endsWith(QLatin1Char(')'))
            ) {
                *error = QString(
                    QLL("the replacement expression must give a call or null")
                );
                return false;
            }
        }
        // Stops chaining when the generated text lacks a closed call form.
        if ( ! call->endsWith(QLatin1Char(')'))) {
            return true;
        }
        const QStringList nextArguments = splitArguments(
            call->mid(1, call->size() - 2)
        );
        QStringList nextBound;
        const int next = mappingOf(
            mappings,
            QStringList() << fullName(*head),
            nextArguments,
            &capture,
            &nextBound
        );
        // Stops chaining when no rule matches or a direct self-cycle occurs.
        if (next < 0 || next == m) {
            return true;
        }
        arguments = nextArguments;
        bound = nextBound;
        m = next;
    }
    return true;
}

} // Namespace `FormatTypeMapping`.
