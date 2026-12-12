// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-scopes.h"

#include "./config-condition.h"
#include "./config-types.h"

#include <QtCore/QMetaMethod>
#include <QtCore/QMetaProperty>
#include <QtCore/QMetaType>
#include <QtCore/QThreadStorage>
#include <QtCore/QVector>
#include <QtCore/QWeakPointer>

/*!
    @namespace Config::Scopes
    @internal

    Keeps the objects whose names expressions may call (see
    Config::Condition and Config::Object) in scopes: global() is the one
    that lives as long as the program, and push() returns a scope of its
    own, which a caller adds the objects of a place to, such as the one
    that answers a setting's own `value`. Once the last shared pointer to a
    pushed scope goes, its objects go with it, and only those: each scope
    holds what it added, hence the names of the scopes below it, which it
    may have hidden, apply again.

    A name is a public slot or a property that a subclass of Config::Object
    declares, or a dynamic property of such an object (see
    Config::Object::dynamicValue()); a property is written as a name, such
    as `size`, or with empty parentheses, such as `size()`. A name whose
    answer is another Config::Object leads on to that object's names with a
    `.` in between, such as `cfg.wrapMax` (see Config::Types and member()).
*/

/*!
    @class Config::Scopes::Scope
    @internal

    Lists the objects that one place adds (see Config::Scopes).
*/

/*!
    @class Config::Scopes::Member
    @internal

    Names one slot or property of an object of a scope: the object, the
    name in the form Config::Condition::canonicalName() gives, and the
    numbers of arguments it takes (none for a property). A null member
    (see isNull()) stands for a name no object offers.
*/

namespace {

/*!
    Names one member of a Config::Object that an expression may call (see
    membersOf()): its kind, its index (into the object's meta-object, or
    into its dynamic property names), and its name in the form
    Config::Condition::canonicalName() gives.
*/
struct ObjectMember
{
    enum Kind { Property, DynamicProperty, Slot };

    Kind kind;
    int index;
    QString name;
};

/*!
    Appends each property that Config::Object or a subclass of @a meta
    declares to @a members, and nothing of QObject itself.
*/
static void appendProperties(
        const QMetaObject *meta,
        QList<ObjectMember > *members)
{
    // Collect declared Qt properties introduced by `Config::Object` subclasses.
    const int propertyCount = meta->propertyCount();
    for (int i = Config::Object::staticMetaObject.propertyOffset();
         i < propertyCount;
         ++i
    ) {
        const ObjectMember member = {
            ObjectMember::Property,
            i,
            Config::Condition::canonicalName(
                QString::fromLatin1(meta->property(i).name())
            )
        };
        members->append(member);
    }
}

/*!
    Appends each public slot that a subclass of @a meta declares to
    @a members, and no signal or private helper.
*/
static void appendSlots(
        const QMetaObject *meta,
        QList<ObjectMember > *members)
{
    // Collect public slots declared on `Config::Object` subclasses.
    const int methodCount = meta->methodCount();
    for (int i = Config::Object::staticMetaObject.methodOffset();
         i < methodCount;
         ++i
    ) {
        const QMetaMethod method = meta->method(i);
        // Include only public slots so signals and private helpers stay hidden.
        if (method.methodType() == QMetaMethod::Slot
            && method.access() == QMetaMethod::Public
        ) {
            const ObjectMember member = {
                ObjectMember::Slot,
                i,
                Config::Condition::canonicalName(
                    QString::fromLatin1(method.name())
                )
            };
            members->append(member);
        }
    }
}

/*!
    Lists the members of @a object that an expression may call, in the order
    a name finds them: each property that Config::Object or a subclass
    declares, then each dynamic property (see
    Config::Object::dynamicValue()), then each public slot; nothing of
    QObject itself, and no signal.
*/
static QList<ObjectMember > membersOf(const Config::Object *object)
{
    QList<ObjectMember > members;
    const QMetaObject *meta = object->metaObject();
    appendProperties(meta, &members);
    const QList<QByteArray > dynamicNames = object->dynamicPropertyNames();
    // Collect dynamic property names attached to the object instance.
    const int dynamicNamesCount = dynamicNames.size();
    for (int i = 0; i < dynamicNamesCount; ++i) {
        const ObjectMember member = {
            ObjectMember::DynamicProperty,
            i,
            Config::Condition::canonicalName(
                QString::fromLatin1(dynamicNames.at(i))
            )
        };
        members << member;
    }
    appendSlots(meta, &members);
    return members;
}

/*!
    Lists the declared members of @a meta that an expression may call, in the
    order a name finds them: each property that Config::Object or a subclass
    declares, then each public slot; nothing of QObject itself, and no
    signal.
*/
static QList<ObjectMember > membersOf(const QMetaObject *meta)
{
    QList<ObjectMember > members;
    appendProperties(meta, &members);
    appendSlots(meta, &members);
    return members;
}

/*!
    Builds the member @a name (in the form Config::Condition::canonicalName()
    gives) that @a meta declares, else a null member (see membersOf()); a
    property wins over a slot of the same name, and the slots of one name
    give the range of argument counts they take. A member that answers an
    object keeps the class of that object in resultMetaObject while its
    return type is registered with QMetaType; hence a step after a `.` is
    found on the class the member names, without an instance of it.
*/
static Config::Scopes::Member metaMemberOf(
        const QMetaObject *meta,
        const QList<ObjectMember > &members,
        const QString & name)
{
    Config::Scopes::Member member;
    bool found = false;
    // Match `name` against properties or widen arity bounds across slots.
    const int membersCount = members.size();
    for (int i = 0; i < membersCount; ++i) {
        const ObjectMember & item = members.at(i);
        // Ignore unrelated object members.
        if (item.name != name) {
            continue;
        }
        member.metaObject = meta;
        member.name = name;
        // Let properties win immediately over
        // overloaded slots sharing the name.
        if (item.kind != ObjectMember::Slot) {
            member.isProperty = true;
            member.minimumArguments = 0;
            member.maximumArguments = 0;
            // A dynamic property has no declared type to read here.
            if (item.kind == ObjectMember::Property) {
                member.resultMetaObject = QMetaType::metaObjectForType(
                    meta->property(item.index)
                        .userType()
                );
            }
            return member;
        }
        const QMetaMethod method = meta->method(item.index);
        const int count = method.parameterCount();
        member.minimumArguments = found ? qMin(member.minimumArguments, count)
                                        : count;
        member.maximumArguments = found ? qMax(member.maximumArguments, count)
                                        : count;
        if (count == 0) {
            member.resultMetaObject = QMetaType::metaObjectForType(
                method.returnType()
            );
        }
        found = true;
    }
    return member;
}

/*!
    Builds the member @a name (in the form Config::Condition::canonicalName()
    gives) that @a object offers, else a null member (see membersOf()).
*/
static Config::Scopes::Member memberOf(
        Config::Object *object,
        const QString & name)
{
    const QMetaObject *meta = object->metaObject();
    Config::Scopes::Member member = metaMemberOf(
        meta,
        membersOf(object),
        name
    );
    if ( ! member.isNull()) {
        member.object = object;
        return member;
    }
    // Fall back to virtual dynamic properties
    // provided by subclasses like CfgObject.
    if ( ! object->hasDynamicValue(name.toLatin1())) {
        return member;
    }
    member.metaObject = meta;
    member.object = object;
    member.name = name;
    member.isProperty = true;
    member.minimumArguments = 0;
    member.maximumArguments = 0;
    return member;
}

/*!
    Builds @a value, unless it holds a pointer to a QObject that is no
    Config::Object that lives (see Config::Types::object()); then an invalid
    value, which counts as no result.
*/
static QVariant liveResult(const QVariant & value)
{
    // Validate returned `QObject` pointers against
    // the live `Config::Object` registry.
    if ((QMetaType::typeFlags(value.userType()) & QMetaType::PointerToQObject)
        && ! Config::Types::object(value)
    ) {
        return QVariant();
    }
    return value;
}

/*!
    Calls the slot @a method of @a object with @a arguments, each converted
    to the type of its parameter. Sets @a invoked when the call succeeds.
*/
static QVariant invokeSlot(
        Config::Object *object,
        const QMetaMethod & method,
        const QVariantList & arguments,
        bool *invoked)
{
    // Enforce exact arity and Qt's 10-argument `QMetaMethod::invoke` ceiling.
    if (arguments.size() != method.parameterCount()
        || arguments.size() > 10
    ) {
        return QVariant();
    }
    QVariantList values = arguments;
    QGenericArgument passed[10];
    // Convert each supplied argument variant to the slot parameter meta-type.
    const int argumentsCount = arguments.size();
    for (int i = 0; i < argumentsCount; ++i) {
        const int type = method.parameterType(i);
        // Pass `QVariant` parameters by pointer without narrowing conversion.
        if (type == QMetaType::QVariant) {
            passed[i] = QGenericArgument("QVariant", &values[i]);
            continue;
        }
        // Abort invocation when any argument fails
        // conversion to its target type.
        if ( ! values[i].convert(type)) {
            return QVariant();
        }
        passed[i] = QGenericArgument(
            QMetaType::typeName(type),
            values[i].constData()
        );
    }
    const int returnType = method.returnType();
    QVariant returned;
    void *address = Q_NULLPTR;
    QGenericReturnArgument storage;
    // Bind return storage according to `QVariant`, raw
    // pointer, or typed return.
    if (returnType == QMetaType::QVariant) {
        storage = QGenericReturnArgument("QVariant", &returned);
    } else if (returnType == QMetaType::UnknownType) {
        // Accept unregistered return types only
        // when they are pointer signatures.
        // A pointer of a type Qt does not know counts only once it names a
        // `Config::Object` that lives (see `Config::Types::liveObject()`).
        if ( ! QByteArray(method.typeName()).endsWith('*')) {
            return QVariant();
        }
        storage = QGenericReturnArgument(method.typeName(), &address);
    } else if (returnType != QMetaType::Void) {
        // Pre-allocate typed `QVariant` buffer for
        // concrete non-void return types.
        returned = QVariant(returnType, Q_NULLPTR);
        storage = QGenericReturnArgument(
            method.typeName(),
            returned.data()
        );
    }
    // Calls in this thread, whichever thread made the object.
    if ( ! method.invoke(
        object,
        Qt::DirectConnection,
        storage,
        passed[0],
        passed[1],
        passed[2],
        passed[3],
        passed[4],
        passed[5],
        passed[6],
        passed[7],
        passed[8],
        passed[9]
    )) {
        return QVariant();
    }
    // Notify the caller that a matching slot handled the invocation.
    if (invoked) {
        *invoked = true;
    }
    // Verify opaque pointer returns against live `Config::Object` tracking.
    if (returnType == QMetaType::UnknownType) {
        Config::Object *object = Config::Types::liveObject(address);
        return object ? QVariant::fromValue<QObject * >(object) : QVariant();
    }
    return liveResult(returned);
}

/*!
    Puts back, as it goes, the context that Config::Object::context() gave
    before; hence a call answers for its own place, and the caller's
    context returns once it ends.
*/
class ContextGuard
{
public:

    inline explicit ContextGuard(const Config::Evaluator::Context *context)
        : m_previous(Config::Object::setContext(context))
    {
    }

    inline ~ContextGuard() { Config::Object::setContext(m_previous); }

private:
    const Config::Evaluator::Context *m_previous;
};

typedef QList<QWeakPointer<Config::Scopes::Scope > > PushedScopes;

/*!
    Lists the functions that add their objects to the global scope once it
    is first used (see Config::Scopes::addGlobalSetup()).
*/
Q_GLOBAL_STATIC(QVector<Config::Scopes::Setup >, globalSetups)

/*!
    Lists the objects every expression may call, for as long as the program
    runs (see Config::Scopes::global()). It runs the functions of
    globalSetups() as it is built, at the first use of the scope.
*/
class GlobalScope : public Config::Scopes::Scope
{
    typedef Config::Scopes::Scope super;
public:

    GlobalScope();
};

/*!
    Builds the scope of Config::Scopes::global() once (see GlobalScope).
*/
Q_GLOBAL_STATIC(GlobalScope, globalObjects)

/*!
    Builds the global scope with the objects that each function of
    globalSetups() adds.
*/
GlobalScope::GlobalScope()
{
    const QVector<Config::Scopes::Setup > setups = *globalSetups();
    // Run every queued setup callback to register built-in global objects.
    const int setupsCount = setups.size();
    for (int i = 0; i < setupsCount; ++i) {
        setups.at(i)(this);
    }
}

/*!
    Lists, for each thread, the scopes that Config::Scopes::push() returned
    there, oldest first; each counts while a shared pointer to it is left;
    hence a thread that formats a file sees no scope of another.
*/
Q_GLOBAL_STATIC(QThreadStorage<PushedScopes >, pushedObjects)

/*!
    Drops the scopes at the end of @a scopes that no shared pointer holds.
*/
static void dropGoneScopes(PushedScopes *scopes)
{
    // Prune expired weak scope references from the top of the stack downward.
    while ( ! scopes->isEmpty() && scopes->last().isNull()) {
        scopes->removeLast();
    }
}

} // namespace

/*!
    Adds @a object, which the scope then owns, to the scope; its names hide
    the same names of the objects added before it, and of the scopes below.
*/
void Config::Scopes::Scope::add(Config::Object *object)
{
    this->m_objects.prepend(QSharedPointer<Config::Object >(object));
}

/*!
    Builds the member @a name (in the form Condition::canonicalName() gives)
    that the newest object of the scope offering it offers, else a null
    member (see Member::isNull()).
*/
Config::Scopes::Member Config::Scopes::Scope::find(const QString & name) const
{
    // Probe objects from most recently added
    // to oldest until one defines `name`.
    const int objectsCount = this->m_objects.size();
    for (int i = 0; i < objectsCount; ++i) {
        const Member member = memberOf(this->m_objects.at(i).data(), name);
        // Return the first shadowed member found in this scope.
        if ( ! member.isNull()) {
            return member;
        }
    }
    return Member();
}

/*!
    Builds the names the objects of the scope offer, in the form
    Condition::canonicalName() gives.
*/
QStringList Config::Scopes::Scope::names() const
{
    QStringList names;
    // Gather member names exported by every object registered in this scope.
    const int objectsCount = this->m_objects.size();
    for (int o = 0; o < objectsCount; ++o) {
        const QList<ObjectMember > members = membersOf(this->m_objects
            .at(o)
            .data());
        // Append each normalized member name to the returned list.
        const int membersCount = members.size();
        for (int i = 0; i < membersCount; ++i) {
            names << members.at(i).name;
        }
    }
    return names;
}

/*!
    Builds the scope of the objects that every expression may call, for as
    long as the program runs, below every scope that push() returns; a tool
    adds its objects there once, as it starts.
*/
Config::Scopes::Scope *Config::Scopes::global()
{
    return globalObjects().data();
}

/*!
    Lets @a setup add its objects to the global scope (see global()), at
    the first use of that scope, else at once. A tool calls it as it starts,
    such as from a `Q_CONSTRUCTOR_FUNCTION`, before a thread uses any scope.

    The objects come to life only once the program runs, never while its
    statics are still being built; hence they go at its exit before the
    statics that every QObject relies on.
*/
void Config::Scopes::addGlobalSetup(Setup setup)
{
    // Run `setup` now if `globalObjects` already
    // exists, else queue for lazy init.
    if (globalObjects.exists()) {
        setup(globalObjects().data());
        return;
    }
    globalSetups()->append(setup);
}

/*!
    Builds a scope of objects on top of the ones this thread pushed, at the
    index count() gave right before; a caller adds the objects of a place to
    it, such as the one of a setting's own `value`, for the expressions it
    compiles and evaluates while the scope lives. Its objects go once the
    last shared pointer to it does; hence popUntil() only checks that.
*/
QSharedPointer<Config::Scopes::Scope > Config::Scopes::push()
{
    PushedScopes *scopes = &(pushedObjects()->localData());
    dropGoneScopes(scopes);
    const QSharedPointer<Scope > scope(new Scope);
    scopes->append(scope.toWeakRef());
    return scope;
}

/*!
    Checks that every scope this thread pushed past the index @a scope is
    gone (0 for every pushed scope, as the global one never goes), and warns
    about each one that a shared pointer still holds, which leaks its names
    into the expressions that follow. It pops nothing; it only forgets the
    scopes that are gone.
*/
void Config::Scopes::popUntil(int scope)
{
    PushedScopes *scopes = &(pushedObjects()->localData());
    // Emit a warning for any leaked scope still held alive past index `scope`.
    const int scopesCount = scopes->size();
    for (int i = qMax(0, scope); i < scopesCount; ++i) {
        // Flag still-referenced scopes before trimming expired tail entries.
        if ( ! scopes->at(i).isNull()) {
            qWarning(
                "Config::Scopes: scope %d is still referenced",
                i + 1
            );
        }
    }
    dropGoneScopes(scopes);
}

/*!
    Counts the scopes this thread pushed that may still live, hence the
    index the next push() takes, and the value popUntil() takes to check
    every scope pushed after this call.
*/
int Config::Scopes::count()
{
    PushedScopes *scopes = &(pushedObjects()->localData());
    dropGoneScopes(scopes);
    return scopes->size();
}

/*!
    Builds the member @a name (in the form Config::Condition::canonicalName()
    gives) that an expression may call: the newest scope of this thread that
    offers it decides, else the global one; a null member when none does
    (see Member::isNull()).
*/
Config::Scopes::Member Config::Scopes::find(const QString & name)
{
    const PushedScopes &scopes = pushedObjects()->localData();
    // Search pushed thread scopes from newest
    // to oldest before checking `global()`.
    const int scopesCount = scopes.size();
    for (int i = scopesCount - 1; i >= 0; --i) {
        const QSharedPointer<Scope > scope = scopes.at(i).toStrongRef();
        // Skip expired weak references whose owners already went out of scope.
        if ( ! scope) {
            continue;
        }
        const Member member = scope->find(name);
        // Stop at the innermost live scope defining `name`.
        if ( ! member.isNull()) {
            return member;
        }
    }
    return globalObjects()->find(name);
}

/*!
    Builds the names of every member an expression may call in this thread,
    in the form Config::Condition::canonicalName() gives.
*/
QStringList Config::Scopes::names()
{
    QStringList names = globalObjects()->names();
    const PushedScopes &scopes = pushedObjects()->localData();
    // Append names exported by every still-live pushed scope on this thread.
    const int scopesCount = scopes.size();
    for (int i = 0; i < scopesCount; ++i) {
        const QSharedPointer<Scope > scope = scopes.at(i).toStrongRef();
        // Include scope names only if its shared reference is still active.
        if (scope) {
            names += scope->names();
        }
    }
    return names;
}

/*!
    Builds the member @a name, in any spelling that
    Config::Condition::canonicalName() makes equal, that @a object offers,
    such as the next step of `cfg.wrapMax`, else a null member (see
    Member::isNull()).
*/
Config::Scopes::Member Config::Scopes::member(
        Object *object,
        const QString & name)
{
    // Guard against member lookups on null intermediate
    // `Config::Object` pointers.
    if ( ! object) {
        return Member();
    }
    return memberOf(object, Config::Condition::canonicalName(name));
}

// TRACE/plugins-static/config-parser #dotted steps; static meta-object.
/*!
    Builds the member @a name, in any spelling that
    Config::Condition::canonicalName() makes equal, that @a metaObject
    declares, such as the next step of `args.lineCount`, else a null member
    (see Member::isNull()). Needs no instance of the class.
*/
Config::Scopes::Member Config::Scopes::member(
        const QMetaObject *metaObject,
        const QString & name)
{
    // Guard against member lookups on an unknown class.
    if ( ! metaObject) {
        return Member();
    }
    return metaMemberOf(
        metaObject,
        membersOf(metaObject),
        Config::Condition::canonicalName(name)
    );
}

/*!
    Calls @a member with @a arguments, for the place @a context stands for (see
    Config::Object::context()). An invalid value means it gives no result there.
*/
QVariant Config::Scopes::resolve(
        const Member & member,
        const Evaluator::Context *context,
        const QVariantList & arguments)
{
    // Return invalid immediately for a missing member, or one found without
    // an instance to call.
    if (member.isNull() || ! member.object) {
        return QVariant();
    }
    const ContextGuard guard(context);
    return Config::Scopes::invoke(member.object, member.name, arguments);
}

/*!
    Calls @a member with @a arguments, for the place @a context stands for,
    and resolves what it gives into the number @a result: a `bool` gives 1
    or 0, and a text such as `35%` gives that share of 1, 0.35, as a
    percent of a condition does. Returns false when the member gives no
    result there (an invalid value), or one that is no number.
*/
bool Config::Scopes::call(
        const Member & member,
        const Evaluator::Context *context,
        const QVariantList & arguments,
        qreal *result)
{
    const QVariant resolved = Config::Scopes::resolve(
        member,
        context,
        arguments
    );
    // Reject missing values or object pointers
    // that cannot evaluate numerically.
    if ( ! resolved.isValid() || Config::Types::object(resolved)) {
        *result = 0;
        return false;
    }
    // Convert booleans to `1` or `0` for arithmetic condition expressions.
    if (resolved.type() == QVariant::Bool) {
        *result = resolved.toBool() ? 1 : 0;
        return true;
    }
    QString text = resolved.toString().trimmed();
    const bool endsWithPercent = resolved.type() == QVariant::String
        && text.endsWith(QLatin1Char('%'));
    // Strip the `%` suffix so `text` parses as a percentage to divide by 100.
    if (endsWithPercent) {
        text.chop(1);
    }
    bool isNumber = false;
    *result = endsWithPercent ? text.toDouble(&isNumber) / 100
                              : resolved.toDouble(&isNumber);
    return isNumber;
}

/*!
    Calls the slot or reads the property @a name (in any spelling of its `_`
    and `-` signs that Config::Condition::canonicalName() makes equal) of
    @a object with @a arguments. Sets @a invoked when a member accepts
    the call, including when that member returns an invalid value.
*/
QVariant Config::Scopes::invoke(
        Config::Object *object,
        const QString & name,
        const QVariantList & arguments,
        bool *invoked)
{
    // Reset invocation flag before scanning matching properties and slots.
    if (invoked) {
        *invoked = false;
    }
    const QString canonical = Config::Condition::canonicalName(name);
    const QMetaObject *meta = object->metaObject();
    const QList<ObjectMember > members = membersOf(object);
    // Invoke the first property, dynamic property,
    // or arity-matching slot found.
    const int membersCount = members.size();
    for (int i = 0; i < membersCount; ++i) {
        const ObjectMember & item = members.at(i);
        // Skip members whose canonicalized name does not equal `canonical`.
        if (item.name != canonical) {
            continue;
        }

        // Reads a property for a call without arguments only.
        if (item.kind == ObjectMember::Property && arguments.isEmpty()) {
            // Confirm invocation when the caller supplied a status output flag.
            if (invoked) {
                *invoked = true;
            }
            return liveResult(meta->property(item.index).read(object));
        }
        // Handle zero-argument access to dynamic
        // Qt properties stored on `object`.
        if (item.kind == ObjectMember::DynamicProperty
            && arguments.isEmpty()
        ) {
            // Confirm invocation when the caller supplied a status output flag.
            if (invoked) {
                *invoked = true;
            }
            return liveResult(object->dynamicValue(
                object->dynamicPropertyNames().at(item.index)
            ));
        }
        // Dispatch to public slots whose parameter count matches
        // `arguments.size()`.
        if (item.kind == ObjectMember::Slot
            && meta->method(item.index).parameterCount() == arguments.size()
        ) {
            return invokeSlot(
                object,
                meta->method(item.index),
                arguments,
                invoked
            );
        }
    }
    // Query virtual `hasDynamicValue()` overrides for zero-argument properties.
    if (arguments.isEmpty()
        && object->hasDynamicValue(canonical.toLatin1())
    ) {
        // Record that the subclass dynamic property handled the member read.
        if (invoked) {
            *invoked = true;
        }
        return liveResult(object->dynamicValue(canonical.toLatin1()));
    }
    return QVariant();
}
