// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./condition-context.h"

#include "../format-file-config.h"
#include "../format-document.h"
#include "./condition-object.h"
#include "./settings-object.h"
#include "./scope-conditions.h"
#include "./count-object.h"
#include "../rules/template-object.h"
#include "config-cache.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMetaType>

FormatOffsetContext::FormatOffsetContext(
        const FormatDocument *document,
        int offset,
        int token,
        qreal columns)
    : m_document(document), m_offset(offset)
    , m_token(token >= 0 ? token : document->symbolAfter(offset))
    , m_columns(columns) {}

QStringList FormatOffsetContext::onNames() const
{
    return FormatScopeConditions::names();
}

const FormatFileConfig *FormatOffsetContext::fileConfig() const
{
    return &m_document->configAt(m_offset);
}

bool FormatOffsetContext::predicate(
        const QString & name,
        bool *value
    ) const
{
    Config::Cache::skip();
    if (name == QLL("isNew")) {
        *value = m_document->isLineSelected(m_document->lineOf(m_offset));
        return true;
    }
    if (name == QLL("isHeader") || name == QLL("isNonHeader")) {
        *value = m_document->isHeader() == (name == QLL("isHeader"));
        return true;
    }
    if (name == QLL("always") || name == QLL("never")) {
        *value = name == QLL("always");
        return true;
    }
    if (m_token >= m_document->symbols().size()) {
        return false;
    }
    FormatScopeConditions conditions(m_document);
    return conditions.nameHolds(m_token, name, value);
}

static bool validToken(
        const FormatDocument *document,
        int token)
{
    return token >= 0 && token < document->symbols().size();
}

bool FormatOffsetContext::argumentCount(
        int depth,
        int argument,
        qreal *count
    ) const
{
    if ( ! validToken(m_document, m_token)) {
        return false;
    }
    FormatScopeConditions conditions(m_document);
    *count = conditions.argumentCount(m_token, depth, argument);
    return true;
}

bool FormatOffsetContext::conditionCount(
        const QString & per,
        qreal *count
    ) const
{
    if ( ! validToken(m_document, m_token)) {
        return false;
    }
    return FormatScopeConditions(m_document).conditionCount(
        m_token,
        per,
        Q_NULLPTR,
        count
    );
}

bool FormatOffsetContext::value(qreal *count) const
{
    return this->argumentCount(0, 0, count);
}

bool FormatOffsetContext::spaceRemaining(qreal *percent) const
{
    if (m_columns >= 0) {
        *percent = 100.0 * (1.0 - m_columns);
        return true;
    }
    if ( ! validToken(m_document, m_token)) {
        return false;
    }
    *percent = FormatScopeConditions(m_document).spaceRemaining(m_token);
    return true;
}

bool FormatOffsetContext::isTarget(
        const QString & kind,
        bool *value
    ) const
{
    if ( ! validToken(m_document, m_token)) {
        return false;
    }
    return FormatScopeConditions(m_document).targetIs(
        m_token,
        kind,
        value
    );
}

bool FormatOffsetContext::isOperator(
        const QString & operatorText,
        bool *value
    ) const
{
    if ( ! validToken(m_document, m_token)) {
        return false;
    }
    return FormatScopeConditions(m_document).operatorIs(
        m_token,
        operatorText,
        value
    );
}

/*!
    Lists the predicates available to replacement conditions.
*/
QStringList FormatReplaceTypesContext::onNames() const
{
    return FormatScopeConditions::names();
}

/*!
    Answers the conditions at the replacement's token.
*/
bool FormatReplaceTypesContext::predicate(
        const QString & name,
        bool *value
    ) const
{
    // Guards document pointer and token index before looking up predicates.
    if ( ! m_document
        || m_token < 0
        || m_token >= m_document->symbols().size()
    ) {
        return false;
    }
    Config::Cache::skip();
    FormatScopeConditions conditions(m_document);
    return conditions.nameHolds(m_token, name, value);
}

bool FormatReplaceTypesContext::argumentCount(
        int depth,
        int argument,
        qreal *count
    ) const
{
    // Guards document pointer and token index before counting call args.
    if ( ! m_document
        || m_token < 0
        || m_token >= m_document->symbols().size()
    ) {
        return false;
    }
    FormatScopeConditions conditions(m_document);
    *count = conditions.argumentCount(m_token, depth, argument);
    return true;
}

bool FormatReplaceTypesContext::spaceRemaining(qreal *percent) const
{
    // Guards document pointer and token index before measuring line width.
    if ( ! m_document
        || m_token < 0
        || m_token >= m_document->symbols().size()
    ) {
        return false;
    }
    FormatScopeConditions conditions(m_document);
    *percent = conditions.spaceRemaining(m_token);
    return true;
}

bool FormatReplaceTypesContext::isTarget(
        const QString & kind,
        bool *value
    ) const
{
    // Guards document pointer and token index before checking list target.
    if ( ! m_document
        || m_token < 0
        || m_token >= m_document->symbols().size()
    ) {
        return false;
    }
    FormatScopeConditions conditions(m_document);
    return conditions.targetIs(m_token, kind, value);
}

/*!
    @class FormatConditionContext
    @internal

    Answers the names that the tool's settings may use in a condition (see
    Config::Condition and FormatConditionObject), at the place where a rule
    evaluates it: each place that evaluates a condition passes a subclass
    that answers what holds there, and an answer it lacks makes the
    condition miss a value; hence its setting's default decides.

    `value`, in a count setting only, comes from FormatCountObject (see
    pushCountScope()).
*/

/*!
    Builds in @a value the count that the setting in question is about;
    returns false when the place has none.
*/
bool FormatConditionContext::value(qreal *) const
{
    return false;
}

/*!
    Builds in @a count the number of arguments that the calls at @a depth
    take, of the argument @a argument (one-based, or zero for every
    argument); returns false when the place has no argument list.
*/
bool FormatConditionContext::argumentCount(
        int,
        int,
        qreal *
    ) const
{
    return false;
}

/*!
    Builds in @a count the number of `&&` and `||` operands in the range
    named by @a per at the place; returns false when @a per is unknown or
    no target exists there.
*/
bool FormatConditionContext::conditionCount(
        const QString &,
        qreal *
    ) const
{
    return false;
}

/*!
    Builds in @a length the content width inside delimiters of chain segment
    @a index; returns false when the place is not a chain.
*/
bool FormatConditionContext::chainContents(
        int,
        qreal *
    ) const
{
    return false;
}

/*!
    Builds in @a percent the share of `[Structure] wrapMax`, from 0 to 100,
    that is left on the line after the place; returns false when the place
    has no line to measure.
*/
bool FormatConditionContext::spaceRemaining(qreal *) const
{
    return false;
}

/*!
    Tells in @a value whether another argument follows the one in question;
    returns false when the place is no argument.
*/
bool FormatConditionContext::hasMoreArgs(bool *) const
{
    return false;
}

/*!
    Tells in @a value whether the argument in question gets a line of
    its own because the tool breaks its list; returns false when the
    place is no argument.
*/
bool FormatConditionContext::isWrapping(bool *) const
{
    return false;
}

/*!
    Tells in @a value whether @a context's setting @a key holds @a name,
    in any case; @a list is its loaded fallback. Returns false without settings.
*/
static bool listsName(
        const FormatConditionContext *context,
        QStringList FormatFileConfig::*list,
        const QString & key,
        const QString & name,
        bool *value)
{
    const FormatFileConfig *config = context->fileConfig();
    // Aborts lookup when the evaluation place exposes no `FormatFileConfig`.
    if ( ! config) {
        return false;
    }
    Config::Cache::skip();
    // Resolves conditional list setting overrides ahead of static defaults.
    if ( ! config->settings.values.isEmpty()) {
        const QVariant resolved = config->resolveSetting(key, context);
        // Uses dynamic condition result when rule evaluation succeeds.
        if (resolved.isValid()) {
            *value = FormatFileConfig::listItems(resolved.toString())
                .contains(name, Qt::CaseInsensitive);
            return true;
        }
    }
    *value = (config->*list).contains(name, Qt::CaseInsensitive);
    return true;
}

/*!
    Tells in @a value whether the project targets the C++ standard
    @a standard, such as `C++11`, in any case (see `[Lint] standards`), from
    the settings of the place (see fileConfig()); returns false when the
    place names no settings.
*/
bool FormatConditionContext::hasStandard(
        const QString & standard,
        bool *value
    ) const
{
    return listsName(
        this,
        &FormatFileConfig::standards,
        QString(QLL("lint.standards")),
        standard,
        value
    );
}

/*!
    Tells in @a value whether the project builds with the compiler
    @a compiler, such as `win32-msvc2010`, in any case (see `[Code]
    compilers`), from the settings of the place (see fileConfig()); returns
    false when the place names no settings.
*/
bool FormatConditionContext::hasCompiler(
        const QString & compiler,
        bool *value
    ) const
{
    return listsName(
        this,
        &FormatFileConfig::compilers,
        QString(QLL("code.compilers")),
        compiler,
        value
    );
}

/*!
    Tells in @a value whether the list at the place is of the kind @a kind (see
    FormatScopeConditions::targetIs()), asked each time a condition calls
    `is()`; returns false when the place is no list, or the kind is unknown.
*/
bool FormatConditionContext::isTarget(
        const QString &,
        bool *
    ) const
{
    return false;
}

/*!
    Tells in @a value whether the token at the place is the operator
    @a operatorText, such as `<<`, asked each time a condition calls
    `isOperator()`; returns false when the place has no token.
*/
bool FormatConditionContext::isOperator(
        const QString &,
        bool *
    ) const
{
    return false;
}

/*!
    Builds in @a path the folder of the `.formatrc` that set the setting in
    question, or that set `[Code] includePaths` when `[Code] includePrefix`
    still has its default; returns false when no file set it.
*/
bool FormatConditionContext::configDir(QString *path) const
{
    const FormatFileConfig *config = this->fileConfig();
    if ( ! config) {
        return false;
    }
    const QString key = this->setting().toLower();
    QString origin = config->settings.origin(key);
    // Uses the file of `includePaths` for the default `includePrefix`.
    if (origin.isEmpty()
        && key == QString(QLL("code.includeprefix"))
    ) {
        origin = config->settings.origin(QString(QLL("code.includepaths")));
    }
    if (origin.isEmpty()) {
        return false;
    }
    const QFileInfo info(origin);
    if ( ! info.isFile()) {
        return false;
    }
    *path = QDir::cleanPath(info.absolutePath());
    return true;
}

/*!
    Builds the settings that hold at the place, which `cfg` answers from
    (see Config::CfgObject), or null when the place names none.
*/
const FormatFileConfig *FormatConditionContext::fileConfig() const
{
    return Q_NULLPTR;
}

/*!
    Builds the effective settings at the place of the condition.
*/
const Config::Settings *FormatConditionContext::settings() const
{
    const FormatFileConfig *config = this->fileConfig();
    return config ? &config->settings : Q_NULLPTR;
}

QVariant FormatConditionContext::resolveAtPercent(
        const QStringList & program,
        int percent
    ) const
{
    return FormatPercentResolver::resolve(program, this, percent);
}

/*!
    Tells in @a lines how many lines the arguments at the place take once the
    tool has wrapped the list, where a line that holds only the `(` or the
    `)`, with no argument on it, gives no count, and false where the place has
    no such list, or where the count is not known yet at all.
*/
bool FormatConditionContext::argumentLines(int *) const
{
    return false;
}

/*!
    Builds the arguments of the call that a call template turns, as written
    (see FormatTemplateObject), or null when the place is no such call.
*/
FormatArgsArray *FormatConditionContext::callArguments() const
{
    return Q_NULLPTR;
}

/*!
    Lets the global scope of Config::Scopes get, at its first use, the
    objects whose names the tool's conditions use at every place (see
    setGlobalObjects()), and registers the type that `args` answers so a
    condition that compiles finds `args.lineCount` on its class without
    building a list (see Config::Scopes::member(const QMetaObject *, ...)).
*/
void FormatConditionContext::registerObjects()
{
    // TRACE/tools/format #dotted steps; static meta-object.
    qRegisterMetaType<FormatArgsArray * >("FormatArgsArray*");
    Config::Scopes::addGlobalSetup(&FormatConditionContext::setGlobalObjects);
}

/*!
    Adds the objects whose names the tool's conditions use at every place to
    @a scope, the global one; every context the tool passes to a condition
    is a FormatConditionContext, hence each name reaches the answer of the
    place in question.
*/
void FormatConditionContext::setGlobalObjects(Config::Scopes::Scope *scope)
{
    scope->add(new Config::GlobalObject(FormatFileConfig::schema()));
    scope->add(new FormatConditionObject);
    scope->add(new FormatTemplateObject);
}

/*!
    Pushes the scope of a count setting (`wrapArgsOver`, `wrapConditionsOver`
    and `joinArgs`), whose conditions alone may say `value` (see value());
    a caller holds it while it compiles or evaluates such a setting,
    and `value` goes with the last pointer to it.
*/
QSharedPointer<Config::Scopes::Scope > FormatConditionContext::pushCountScope()
{
    const QSharedPointer<Config::Scopes::Scope > scope = Config::Scopes::push();
    FormatConditionContext::setCountObjects(scope.data());
    return scope;
}

/*!
    Adds the object of a count setting (see pushCountScope()) to @a scope,
    for the schema's matcher of such a setting.
*/
void FormatConditionContext::setCountObjects(Config::Scopes::Scope *scope)
{
    scope->add(new FormatCountObject);
}

namespace {

/*!
    Registers the objects before any setting is read.
*/
static void registerFormatObjects()
{
    FormatConditionContext::registerObjects();
}

} // namespace

Q_CONSTRUCTOR_FUNCTION(registerFormatObjects)
