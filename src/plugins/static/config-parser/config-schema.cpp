// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-schema.h"
#include "./config-cache.h"
#include "./config-condition.h"
#include "./config-numbers.h"
#include "./config-object.h"
#include "./config-regexp.h"

#include <QtCore/QThreadStorage>

/*!
    @class Config::Schema
    @internal

    Lists the sections, and their settings, that a tool supports, which
    Config::Parser accepts; any other section or key, and any value a key does
    not take, is an error.
*/

/*!
    Adds @a section, with its keys, to the schema.
*/
void Config::Schema::addSection(const Config::Section & section)
{
    this->m_sections.append(section);
}

/*!
    Finds the section @a name, in any case; a name the schema does not list
    gets a null section (see Config::Section::isNull()).
*/
Config::Section Config::Schema::section(const QString & name) const
{
    // Search registered schema sections case-insensitively for `name`.
    const int sectionsCount = this->m_sections.size();
    for (int i = 0; i < sectionsCount; ++i) {
        // Return the matching section definition on first hit.
        if (this->m_sections.at(i).name().compare(
                name,
                Qt::CaseInsensitive
            )
                == 0
        ) {
            return this->m_sections.at(i);
        }
    }
    return Config::Section();
}

/*!
    Finds the section that the setting @a name (`<section>.<key>`, in any
    case) belongs to: the one with the longest name that, with a `.` after
    it, starts @a name; hence a section's own name may hold a `.`, as in
    `[Replace.types]`. A name no section starts gets a null section.
*/
Config::Section Config::Schema::sectionOf(const QString & name) const
{
    Config::Section found;
    // Pick the longest section prefix ending in `.` that leads `name`.
    const int sectionsCount = this->m_sections.size();
    for (int i = 0; i < sectionsCount; ++i) {
        const QString prefix = this->m_sections.at(i).name() + QLatin1Char('.');
        // Prefer more specific dotted subsections
        // over shorter enclosing sections.
        if (name.startsWith(prefix, Qt::CaseInsensitive)
            && prefix.size() > found.name().size() + 1
        ) {
            found = this->m_sections.at(i);
        }
    }
    return found;
}

/*!
    Finds the setting @a name (`<section>.<key>`), in any case, or one of
    its aliases (see Config::Section::addAlias()), which answers the key
    it names. A name the schema does not list gets a null key (see
    Config::Key::isNull()), unless its section is open (see
    Config::Section::setOpen()), which takes it
    with the section's open matchers.
*/
Config::Key Config::Schema::key(const QString & name) const
{
    const Config::Section found = this->sectionOf(name);
    const QString lower = name.toLower();
    // Look for an explicitly registered key matching
    // the canonical lowercase name or one of its aliases.
    const int keysCount = found.keys().size();
    for (int i = 0; i < keysCount; ++i) {
        const Config::Key & key = found.keys().at(i);
        // Return the registered schema key descriptor when found.
        if (key.name == lower || key.aliasNames.contains(lower)) {
            return key;
        }
    }
    // Synthesize an open-section key when unlisted names are allowed there.
    if (found.isOpen() && name.size() > found.name().size() + 1) {
        Config::Key key;
        key.name = lower;
        key.matchers = found.openMatchers();
        key.open = true;
        return key;
    }
    return Config::Key();
}

/*!
    Tells whether @a text for @a name is a quoted value, an expression, or
    a context-dependent value, using the names at @a context.
*/
bool Config::Schema::isExpression(
        const QString & name,
        const QString & text,
        const Evaluator::CompileContext *context
    ) const
{
    const Config::Key field = this->key(name);
    // Keys whose matchers forbid expressions are always treated as literals.
    if ( ! field.allowsCode()) {
        return false;
    }
    // Check whether a pipe-joined list already matches literally.
    if (text.contains(QLatin1Char('|'))
        || Config::Numbers::parse(text).size() > 1
    ) {
        // Return false if any key matcher claims
        // the pipe-joined literal.
        const int matchersCount = field.matchers.size();
        for (int i = 0; i < matchersCount; ++i) {
            // Let literal matchers intercept settings like `75 | 51`
            // and flag lists.
            if (field.matchers.at(i)->matchLiteral(text, context).isValid) {
                return false;
            }
        }
    }
    const QStringList program = this->compile(name, text, context);
    // Uncompilable values fall back to literal matching diagnostics.
    if ( ! context->lastCompiled()) {
        return false;
    }
    // Double-quoted values need expression decoding of C++ escapes.
    if (text.trimmed().startsWith(QLatin1Char('"'))) {
        return true;
    }
    // Inspect compiled bytecode ops to see if evaluation uses dynamic symbols.
    const int programCount = program.size();
    for (int i = 1; i < programCount; ++i) {
        const QString item = program.at(i);
        // Any predicate read, call, operator, ternary branch, or non-bool
        // literal needs eval.
        if (item.startsWith(QLL("r:"))
            || item.startsWith(QLL("f:"))
            || item.startsWith(QLL("op:"))
            || item.startsWith(QLL("jelse:"))
            || (item.startsWith(QLL("v:"))
                && item != QLL("v:true")
                && item != QLL("v:false")
            )
        ) {
            return true;
        }
    }
    return false;
}

/*!
    Compiles @a text for @a found, using its matchers' choice words and the
    names at @a context.
*/
QStringList Config::Schema::compile(
        const Config::Key & found,
        const QString & text,
        const Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context);
    const QString section = this->sectionOf(found.name).name();
    const CfgSectionScope sectionScope(section);
    // Fail compilation immediately for settings marked literal-only.
    if ( ! found.allowsCode()) {
        context->m_lastCompile = CompileRes();
        context->m_lastCE = QString(QLL("code is forbidden for %1"))
            .arg(found.name);
        return QStringList();
    }
    QSharedPointer<Scopes::Scope > scope;
    // Register setting-specific helper objects before compiling expressions.
    if (found.setup) {
        scope = Scopes::push();
        found.setup(scope.data());
    }
    QStringList words = found.aliases.keys();
    // Collect enum words accepted by every matcher on this key.
    const int matchersCount = found.matchers.size();
    for (int i = 0; i < matchersCount; ++i) {
        words += found.matchers.at(i)->enumKeys();
    }
    const Evaluator::CompileContext compiler(
        context == &m_context ? m_context.names()
                              : context->names() + m_context.names(),
        words.isEmpty() ? Q_NULLPTR : &words,
        context->mismatchMode()
    );
    const QStringList program = Condition::compile(text, &compiler);
    context->m_lastCompile = compiler.m_lastCompile;
    context->m_lastCE = compiler.m_lastCE;
    return program;
}

/*!
    Compiles and resolves the setting @a name's expression @a text at
    @a context, converting the result as the setting's matchers require.
*/
QVariant Config::Schema::eval(
        const QString & name,
        const QString & text,
        const Evaluator::Context *context
    ) const
{
    Q_ASSERT(context);
    context->setSetting(name);
    const QString section = this->sectionOf(name).name();
    const CfgSectionScope sectionScope(section);
    const QStringList program = this->compile(name, text, context);
    // Record compile failure on the context and abort evaluation.
    if ( ! context->lastCompiled()) {
        context->m_lastResolvePassed = false;
        context->m_lastError = context->lastErrorForCompile();
        return QVariant();
    }
    return this->resolve(name, program, context);
}

/*!
    Tells whether @a program reads only `spaceUsed`/`spaceRemaining` from the
    place; hence its threshold is the same at every place.
*/
static bool referenceThresholdIndependent(const QStringList &program)
{
    const int count = program.size();
    for (int i = 0; i < count; ++i) {
        const QString & item = program.at(i);
        if (item.startsWith(QLL("r:"))) {
            if ( ! item.startsWith(QLL("r:spaceUsed:"))
                && ! item.startsWith(QLL("r:spaceRemaining:"))
            ) {
                return false;
            }
        } else if (item.startsWith(QLL("f:"))) {
            return false;
        } else if (item.startsWith(QLL("v:"))) {
            const QString predicate = item.mid(2);
            if (predicate != QLL("true")
                && predicate != QLL("false")
                && predicate != QLL("yes")
                && predicate != QLL("no")
            ) {
                return false;
            }
        }
    }
    return true;
}

/*!
    Resolves @a text when another setting references @a name at @a context.
*/
QVariant Config::Schema::reference(
        const QString & name,
        const QString & text,
        const Evaluator::Context *context
    ) const
{
    context->setSetting(name);
    const QString section = this->sectionOf(name).name();
    const CfgSectionScope sectionScope(section);
    // Evaluate non-threshold keys directly instead
    // of probing percentage cutoffs.
    if ( ! this->key(name).referenceThreshold) {
        return this->eval(name, text, context);
    }
    const QStringList program = this->compile(name, text, context);
    // Propagate compile failure when probing a reference threshold expression.
    if ( ! context->lastCompiled()) {
        context->markResolveFailed(context->lastErrorForCompile());
        return QVariant();
    }
    const CacheScope scope(name);
    Q_UNUSED(scope);
    const bool cacheable = referenceThresholdIndependent(program);
    QString cacheKey;
    if (cacheable) {
        cacheKey = name + QLatin1Char('\n') + program.join(QChar(0x1f));
        QReadLocker lock(&m_filesLock);
        const QHash<QString, QVariant >::const_iterator known =
            m_references.constFind(cacheKey);
        if (known != m_references.constEnd()) {
            context->markResolved();
            return *known;
        }
    }
    // Probe percentages 0..100 to locate the threshold transition boundary.
    for (int percent = 0; percent <= 100; ++percent) {
        const QVariant holds = context->resolveAtPercent(program, percent);
        // Abort if the context cannot evaluate threshold probes at this place.
        if ( ! holds.isValid()) {
            context->markResolveFailed(
                QString(QLL("cannot resolve setting %1")).arg(name)
            );
            return QVariant();
        }
        // Return `percent - 1` percent once the
        // threshold condition starts holding.
        if (holds.toBool()) {
            context->markResolved();
            const QVariant threshold(
                QString(QString::number(percent - 1) + QLatin1Char('%'))
            );
            if (cacheable) {
                QWriteLocker lock(&m_filesLock);
                m_references.insert(cacheKey, threshold);
            }
            return threshold;
        }
    }
    context->markResolved();
    const QVariant threshold(QString(QLL("100%")));
    if (cacheable) {
        QWriteLocker lock(&m_filesLock);
        m_references.insert(cacheKey, threshold);
    }
    return threshold;
}

/*!
    Resolves the setting @a name's compiled @a program at @a context and
    converts its result. The context records whether resolution and
    conversion passed.
*/
QVariant Config::Schema::resolve(
        const QString & name,
        const QStringList & program,
        const Evaluator::Context *context
    ) const
{
    Q_ASSERT(context);
    context->setSetting(name);
    const QString section = this->sectionOf(name).name();
    const CfgSectionScope sectionScope(section);
    const Config::Key found = this->key(name);
    // Reject resolution requests for keys missing from the registered schema.
    if (found.isNull()) {
        context->m_lastResolvePassed = false;
        context->m_lastError = QString(QLL("unknown setting %1")).arg(name);
        return QVariant();
    }
    QSharedPointer<Scopes::Scope > scope;
    // Push any setting-specific scope objects
    // required while evaluating `program`.
    if (found.setup) {
        scope = Scopes::push();
        found.setup(scope.data());
    }
    const CacheScope cacheScope(found.name);
    Q_UNUSED(cacheScope);
    const QVariant resolved = Condition::resolve(
        program,
        QSet<QString >(),
        context
    );
    // Exit early with the recorded context error
    // if condition evaluation failed.
    if ( ! context->lastResolvePassed()) {
        return QVariant();
    }
    const QVariant candidate = resolved.type() == QVariant::Double
        && context->m_lastResolvedBoolean
        ? QVariant(resolved.toDouble() != 0) : resolved;
    QVariant value = this->convert(name, candidate);
    // Falls back to the raw double if a numeric-only key ran a boolean check.
    if ( ! value.isValid() && candidate.type() == QVariant::Bool) {
        value = this->convert(name, resolved);
    }
    // Record a conversion error when no key matcher accepts the resolved value.
    if ( ! value.isValid()) {
        context->m_lastResolvePassed = false;
        context->m_lastError = QString(QLL("cannot convert setting %1"))
            .arg(name);
    }
    return value;
}

/*!
    Answers the program of the default of @a name, when it is code (see
    Config::Code), which it compiles over the context the schema took; an
    empty list for a default that stands for a value as it reads.
*/
/*!
    Answers this thread's slot for the programs of @a schema, which the
    calls below read (see programs() and setNames()).
*/
QSharedPointer<Config::Schema::Programs > &
Config::Schema::threadPrograms(const Schema *schema)
{
    // Keeps a slot per schema for each thread, which the calls below fill.
    static QThreadStorage<QHash<const Schema *, QSharedPointer<Programs > > >
        stores;
    return stores.localData()[schema];
}

/*!
    Answers the programs that this thread reads, which are the schema's own
    until the thread sets names of its own (see setNames()).
*/
QSharedPointer<Config::Schema::Programs > Config::Schema::programs() const
{
    QSharedPointer<Programs > &found = threadPrograms(this);
    // Shares the schema's programs until this thread sets names of its own.
    if (found.isNull()) {
        found = this->m_programs;
    }
    // Builds the schema's programs at the first ask, which its threads share.
    if (found.isNull()) {
        found = QSharedPointer<Programs >(new Programs);
        this->m_programs = found;
    }
    return found;
}

/*!
    Answers the program of the default of @a name, when it is code (see
    Config::Code), which it compiles over the context the schema took; an
    empty list for a default that stands for a value as it reads.
*/
QStringList Config::Schema::programFor(const QString & name) const
{
    const QSharedPointer<Programs > programs = this->programs();
    {
        QReadLocker lock(&programs->lock);
        const QHash<QString, QStringList >::const_iterator found
            = programs->values.constFind(name);
        // Answers the program the default compiled once already.
        if (found != programs->values.constEnd()) {
            return *found;
        }
    }
    const Config::Key key = this->key(name);
    QStringList program;
    // Skips compilation for a missing key or a plain literal default.
    if ( ! key.code.isEmpty()) {
        program = this->compile(key, key.code, &this->m_context);
        // Logs a warning if a schema default expression fails compilation.
        if (program.isEmpty()) {
            qWarning(
                "The default %s does not compile: %s",
                qPrintable(key.code),
                qPrintable(this->m_context.lastErrorForCompile())
            );
        }
    }
    QWriteLocker lock(&programs->lock);
    const QHash<QString, QStringList >::const_iterator found
        = programs->values.constFind(name);
    // Keeps the program another thread compiled while this one worked.
    if (found != programs->values.constEnd()) {
        return *found;
    }
    programs->values.insert(name, program);
    return program;
}

/*!
    Sets the names that the defaults compile over: the first call, which
    builds the schema, keeps this thread on the schema's own programs, and
    every later one gives this thread programs of its own, which the names
    of its own scope compile over; another thread keeps its own.
*/
void Config::Schema::setNames(const QStringList & names)
{
    this->context()->setNames(names);
    // Keeps the programs that the schema was built with at its first names.
    if (this->m_initialNames) {
        this->m_initialNames = false;
        if (this->m_programs.isNull()) {
            this->m_programs = QSharedPointer<Programs >(new Programs);
        }
        return;
    }
    threadPrograms(this) = QSharedPointer<Programs >(new Programs);
}

/*!
    Answers the settings that the file at @a path, of @a size bytes, last
    modified at @a modified, holds, or a null pointer with @a found unset
    when no thread read it yet.
*/
QSharedPointer<const Config::Schema::FileSettings >
Config::Schema::settingsOfFile(
        const QString & path,
        qint64 size,
        qint64 modified,
        bool *found
    ) const
{
    QReadLocker lock(&this->m_filesLock);
    const QHash<QString, FileEntry >::const_iterator entry
        = this->m_files.constFind(path);
    // Answers the settings that this exact file gave before.
    if (entry != this->m_files.constEnd()
        && entry->size == size
        && entry->modified == modified
    ) {
        *found = true;
        return entry->settings;
    }
    *found = false;
    return QSharedPointer<const FileSettings >();
}

/*!
    Keeps @a settings, which the file at @a path of @a size bytes, last
    modified at @a modified, holds, for the reads that follow.
*/
void Config::Schema::keepFileSettings(
        const QString & path,
        qint64 size,
        qint64 modified,
        const QSharedPointer<const FileSettings > & settings
    ) const
{
    FileEntry entry;
    entry.size = size;
    entry.modified = modified;
    entry.settings = settings;
    QWriteLocker lock(&this->m_filesLock);
    this->m_files.insert(path, entry);
}

/*!
    Converts @a resolved, what a compiled program of the setting @a name
    resolves to (see Config::Condition::resolve()),
    into the value of the type that setting takes: the first of
    its matchers that takes such a result converts it
    (see Config::ValueMatcher::convert()). Builds an invalid value when none
    does, or the schema does not list the setting.
*/
QVariant Config::Schema::convert(
        const QString & name,
        const QVariant & resolved
    ) const
{
    const Config::Key found = this->key(name);
    QVariant canonical = resolved;
    // Expand string aliases and validate optional
    // `regexp/.../ | fallback` pairs.
    if (canonical.type() == QVariant::String) {
        const QHash<QString, QString >::const_iterator alias =
            found.aliases.constFind(canonical.toString().toLower());
        // Replace recognized alias spellings with
        // their canonical target string.
        if (alias != found.aliases.constEnd()) {
            canonical = *alias;
        }
        QString head;
        QString fallback;
        bool hasFallback = false;
        // Convert head regexp and fallback independently when separated by `|`.
        if (Config::RegExp::split(
                canonical.toString(),
                &head,
                &fallback,
                &hasFallback
            )
            && hasFallback
        ) {
            QString nestedHead;
            QString nestedFallback;
            bool nested = false;
            // Disallow nested `regexp/` values inside the fallback branch.
            if (Config::RegExp::split(
                fallback,
                &nestedHead,
                &nestedFallback,
                &nested
            )) {
                return QVariant();
            }
            const QVariant convertedHead = this->convert(name, head);
            const QVariant convertedFallback = this->convert(
                name,
                fallback
            );
            // Reject the combined string unless both
            // regexp and fallback convert validly.
            if ( ! convertedHead.isValid()
                || ! convertedFallback.isValid()
            ) {
                return QVariant();
            }
            const QString tail = convertedFallback.toString();
            return QString(
                convertedHead.toString()
                    + QLL(" |")
                    + (tail.isEmpty() ? QString() : QLatin1Char(' ') + tail)
            );
        }
    }
    // Try each key matcher in registration order until one accepts `canonical`.
    const int matchersCount = found.matchers.size();
    for (int i = 0; i < matchersCount; ++i) {
        const QVariant value = found.matchers.at(i)->convert(canonical);
        // Return the first converted value claimed by a key matcher.
        if (value.isValid()) {
            return value;
        }
    }
    return QVariant();
}
