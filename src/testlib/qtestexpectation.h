/****************************************************************************
**
** Copyright (C) 2015 The XD Company Ltd.
**
** This file is part of the QtTest module of the XD Toolkit.
**
** $QT_BEGIN_LICENSE:APACHE2$
**
** Licensed under the Apache License, Version 2.0 (the "License");
** you may not use this file except in compliance with the License.
** You may obtain a copy of the License at
**
**     http://www.apache.org/licenses/LICENSE-2.0
**
** Unless required by applicable law or agreed to in writing, software
** distributed under the License is distributed on an "AS IS" BASIS,
** WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
** See the License for the specific language governing permissions and
** limitations under the License.
**
** $QT_END_LICENSE$
**
****************************************************************************/

#if !defined(QTEST_EXPECTATION_H) && !defined(QT_NO_EXCEPTIONS)
#define QTEST_EXPECTATION_H

#include "qtestexpectation_p.h"

#include <new>


QT_BEGIN_NAMESPACE


/// Use QtTest's #qExpect instead.
class Q_TESTLIB_EXPORT QTestFailure : public QExceptionWithMessage
{
public:
    inline explicit QTestFailure(const QString &msg) Q_DECL_NOTHROW
        : QExceptionWithMessage(msg)
        , m_line(0)
        , m_isIgnored(false)
    {
    }
    ~QTestFailure() Q_DECL_NOTHROW;
    void raise() const Q_DECL_OVERRIDE;
    QTestFailure *clone() const Q_DECL_OVERRIDE;

    /// @internal
    /// Auto called by QtTest (after raise()), and fails the test-case.
    virtual void log();

    inline QTestFailure &withContext(const QString &file, int line) {
        m_file = file;
        m_line = line;
        return *this;
    }

    inline const QString &filePath() const { return m_file; }
    inline int fileLineNumber() const { return m_line; }

    /// Useful if @ref log is already called, hence Qt's log should be skipped.
    inline void ignore() { m_isIgnored = true; }
    inline bool isIgnored() const { return m_isIgnored; }

protected:
    QStackTrace trace;
    QString m_file;
    int m_line;

private:
    bool m_isIgnored;
};

class Q_TESTLIB_EXPORT QTestSkip : public QTestFailure
{
    typedef QTestFailure super;
public:
    inline explicit QTestSkip(const QString &msg) Q_DECL_NOTHROW
        : QTestFailure(msg)
    {
    }
    ~QTestSkip() Q_DECL_NOTHROW;
    void raise() const Q_DECL_OVERRIDE;
    QTestSkip *clone() const Q_DECL_OVERRIDE;
    void log() Q_DECL_OVERRIDE;
};


namespace QTest {

/// The hidden implementation behind #qExpect macro (use said macro instead).
///
/// @warning The `TActual` may be cast to QString using QDebug operator.
///
/// @warning Intentionally does NOT use #Q_INLINE_TEMPLATE, since
/// that may break IDE's auto-complete feature.
///
template <typename TActual>
class Expectation : public ExpectationBase,
    public Mixins::ToBeNull<Expectation<TActual >, TActual, Traits::has_isNull<TActual >::value >
{
    typedef ExpectationBase super;
    typedef Expectation<TActual> *SelfPtr;

    friend class Mixins::ToBeNull<Expectation<TActual >, TActual, Traits::has_isNull<TActual >::value >;

    typedef typename QtPrivate::add_const<TActual>::type TActualConst;
public:
    typedef Expectation<TActual> Self;
    TActual &actual;
    Formatter formatter;
    Messages<TActual> messenger;

    inline Expectation(TActual &actualArg, const char *fileArg, int lineArg)
        : super(fileArg, lineArg)
        , actual(actualArg)
        , formatter(this)
        , messenger(this)
    {
    }

    inline ~Expectation() Q_DECL_NOEXCEPT_EXPR(false)
    {
    }

    // MARK: Condition helpers.

    /// Runs a custom matcher: `qExpect(x)->to<MyMatcher>(arg1, ...)`. MyMatcher is
    /// a class template on the actual's type; it is instantiated here as
    /// MyMatcher<TActual>, a QExpectMatcher<TActual> subclass whose run() performs
    /// the check. Up to 9 arguments are forwarded as QVariant.
    template <template <typename> class TMatcher>
    inline Self *to(const QVariant &arg1 = QVariant(), const QVariant &arg2 = QVariant(),
                    const QVariant &arg3 = QVariant(), const QVariant &arg4 = QVariant(),
                    const QVariant &arg5 = QVariant(), const QVariant &arg6 = QVariant(),
                    const QVariant &arg7 = QVariant(), const QVariant &arg8 = QVariant(),
                    const QVariant &arg9 = QVariant()) {
        QT_QEXPECT_BEGIN

        // Fail early with a clear message when the matcher does not derive it.
        Q_STATIC_ASSERT_X((QtPrivate::is_base_of<QExpectMatcherBase, TMatcher<TActual> >::value),
                          "qExpect(x)->to<M>(): M<actual-type> must be a QExpectMatcher subclass.");

        const QVariant argv[9] = { arg1, arg2, arg3, arg4, arg5, arg6, arg7, arg8, arg9 };

        TMatcher<TActual> matcher;
        // Bind the matcher to this expectation for typed access to `actual`.
        matcher.owner = this;
        // Hand the matcher its arguments; prepare() sets its const args/argCount.
        internalPrepare(&matcher, argv);

        if (isFailed(matcher.run()) && pendingMessage.isEmpty()) {
            messenger.fail(
                QStringLiteral("Expectation not met."),
                QStringLiteral("expected"), QStringLiteral("the matcher to pass"),
                QStringLiteral("but"), QStringLiteral("it did not"));
        }

        inTestee = false;
        return this;
    }

    inline Self *toBeTruthy() {
        QT_QEXPECT_BEGIN

        const bool casted = Traits::boolean_cast<TActual>(actual);
        if (isFailed(casted == true)) {
            messenger.fail(
                QStringLiteral("Value mismatch."),
                QStringLiteral("expected to be"), QStringLiteral("Truthy"),
                QStringLiteral("but was"), formatter.describe(actual));
        }

        inTestee = false;
        return this;
    }

    inline Self *toBeFalsy() {
        QT_QEXPECT_BEGIN

        const bool casted = Traits::boolean_cast<TActual>(actual);
        if (isFailed(casted == false)) {
            messenger.fail(
                QStringLiteral("Value mismatch."),
                QStringLiteral("expected to be"), QStringLiteral("Falsy"),
                QStringLiteral("but was"), formatter.describe(actual));
        }

        inTestee = false;
        return this;
    }

    template <typename T>
    inline Self *toBe(const T &expected) {
        QT_QEXPECT_BEGIN

        QString actualPtr = formatter.ptrText(actual);
        QString expectedPtr = formatter.ptrText(expected);
        if (isFailed(actualPtr == expectedPtr)) {
            messenger.fail(
                QStringLiteral("Reference mismatch."),
                QStringLiteral("expected to be"), expectedPtr,
                QStringLiteral("but was"), actualPtr);
        }

        inTestee = false;
        return this;
    }

    inline Self *toBeEmpty() {
        QT_QEXPECT_BEGIN

        QString value;
        DefaultBool f = [&]() -> bool {
            value = formatter.stringify(actual);
            return value.isEmpty();
        };
        bool match = Traits::isEmpty(actual, f);
        if (isFailed(match)) {
            if (value.isNull()) {
                f();
            }
            messenger.fail(
                QStringLiteral("Invalid value."),
                QStringLiteral("expected to be"), QStringLiteral("\"\" (empty)"),
                QStringLiteral("but was"), QLL("\"") + value + QLL("\""));
        }

        inTestee = false;
        return this;
    }

    template <typename T>
    inline Self *toBeGreaterThan(const T &expected) {
        QT_QEXPECT_BEGIN

        if (isFailed(actual > expected)) {
            messenger.fail(
                QStringLiteral("Invalid Value range."),
                QStringLiteral("expected to be greater than"), formatter.describe(expected),
                QStringLiteral("but was"), formatter.describe(actual));
        }

        inTestee = false;
        return this;
    }

    template <typename T>
    inline Self *toBeGreaterOrEqual(const T &expected) {
        QT_QEXPECT_BEGIN

        if (isFailed(actual >= expected)) {
            messenger.fail(
                QStringLiteral("Invalid Value range."),
                QStringLiteral("expected to be greater or equal"), formatter.describe(expected),
                QStringLiteral("but was"), formatter.describe(actual));
        }

        inTestee = false;
        return this;
    }

    template <typename T>
    inline Self *toBeLessThan(const T &expected) {
        QT_QEXPECT_BEGIN

        if (isFailed(actual < expected)) {
            messenger.fail(
                QStringLiteral("Invalid Value range."),
                QStringLiteral("expected to be less than"), formatter.describe(expected),
                QStringLiteral("but was"), formatter.describe(actual));
        }

        inTestee = false;
        return this;
    }

    template <typename T>
    inline Self *toBeLessOrEqual(const T &expected) {
        QT_QEXPECT_BEGIN

        if (isFailed(actual <= expected)) {
            messenger.fail(
                QStringLiteral("Invalid Value range."),
                QStringLiteral("expected to be less or equal"), formatter.describe(expected),
                QStringLiteral("but was"), formatter.describe(actual));
        }

        inTestee = false;
        return this;
    }

    template <typename T>
    inline Self *toEqual(const T &expected) {
        QT_QEXPECT_BEGIN

        if (isFailed(actual == expected)) {
            messenger.fail(
                QStringLiteral("Value mismatch."),
                QStringLiteral("expected to equal"), formatter.describe(expected),
                QStringLiteral("but was"), formatter.describe(actual));
        }

        inTestee = false;
        return this;
    }

    /// @warning Checks `operator==` first, hence
    /// ensure said operator's tests get executed before using this method, or
    /// instead fix said operator's tests before solving tests related to this.
    template <typename T>
    inline Self *toEqualFuzzy(const T &expected, const T &precession) {
        QT_QEXPECT_BEGIN

        // Empty lines ensure possible compile-error mentions right line.
        bool match = (actual == expected);

        // Hence fuzzy-compare on separate line.
        match = match || (qAbs(actual - expected) < precession);

        if (isFailed(match)) {
            messenger.fail(
                QStringLiteral("Value mismatch."),
                QStringLiteral("expected to nearly equal"), formatter.describe(expected),
                QStringLiteral("but was"), formatter.describe(actual),
                QStringLiteral("with precession: %1")
                        .arg(formatter.stringify(precession)));
        }

        inTestee = false;
        return this;
    }

    /// @warning Intentionally ignores anything after twelfth decimal (exclusive),
    /// hence for anything more or less precise use @ref toEqualFuzzy instead.
    Q_SKIP_UNUSED
    inline Self *toEqualNearly(const double &expected) {
        // If we add even a single zero more,
        // some tests would fail.
        return this->toEqualFuzzy<double>(expected, double(0.000000000001));
    }

    /// @warning Is optimized for MSVC-2015,
    /// which's less than 4 decimals precise,
    /// hence for anything more or less precise use @ref toEqualFuzzy instead.
    Q_SKIP_UNUSED
    inline Self *toEqualNearly(const float &expected) {
        // If we add even a single zero more,
        // some tests would fail.
        return this->toEqualFuzzy<float>(expected, float(0.000099f));
    }

    template <typename T>
    inline Self *toEqualString(const T &expected, Qt::CaseSensitivity casing = Qt::CaseSensitive) {
        QT_QEXPECT_BEGIN

        QString actualString = formatter.stringify(actual);
        QString expectedString = formatter.stringify(expected);
        if (isFailed(actualString.compare(expectedString, casing) == 0)) {
            messenger.fail(
                QStringLiteral("Value mismatch."),
                QStringLiteral("expected to equal"), expectedString,
                QStringLiteral("but was"), actualString);
        }

        inTestee = false;
        return this;
    }

    inline Self *toContain(const QString &expected, Qt::CaseSensitivity casing = Qt::CaseSensitive)
    {
        QT_QEXPECT_BEGIN

        if (m_isNull(actual)) {
            messenger.fail(
                QLL("Was nullptr, while expected String")
                    + (isNegative() ? QLL(" **not**") : QLL(""))
                    + QLL(" containing \"") + expected + QLL("\""));
        } else {
            const QString &value = formatter.stringify(actual);
            if (isFailed(value.indexOf(expected, 0, casing) >= 0)) {
                messenger.fail(
                    QStringLiteral("String content mismatch."),
                    QStringLiteral("expected String to contain"), expected,
                    QStringLiteral("but was"), value);
            }
        }

        inTestee = false;
        return this;
    }

    inline Self *toContain(const QByteArray &expected, Qt::CaseSensitivity casing = Qt::CaseSensitive)
    {
        QT_QEXPECT_BEGIN

        // Converts `expected` to Hex, unless `TActual` is `QString`.
        const QString &expectedString = Traits::isQString(actual)
                ? QString::fromLocal8Bit(expected)
                : formatter.stringify(expected);

        inTestee = false;
        return this->toContain(expectedString, casing);
    }

    template <typename T>
    inline Self *toContainIgnoringCase(const QString &expected)
    {
        return this->toContain(expected, Qt::CaseInsensitive);
    }


    template <int N>
    inline Self *toBeInArray(TActual (&expectedList)[N])
    {
        QT_QEXPECT_BEGIN

        if (N <= 0) {
            messenger.fail(
                QStringLiteral("Empty array is not allowed as expectation."));
        } else  {
            bool found = false;
            for (int i = 0; i < N; ++i) {
                TActualConst &expected = expectedList[i];
                if (actual == expected) {
                    found = true;
                    break;
                }
            }
            if (isFailed(found)) {
                messenger.fail(
                    QStringLiteral("Value did mismatch array."),
                    QStringLiteral("expected to be in array"), formatter.stringify(&expectedList),
                    QStringLiteral("but was"), formatter.describe(actual));
            }
        }

        inTestee = false;
        return this;
    }

    template <typename TList>
    inline Self *toBeInArray(const TList &expectedList) {
        QT_QEXPECT_BEGIN

        int count = 0;
        bool found = false;
        Q_FOREACH (TActualConst &expected, expectedList) {
            ++count;
            if (actual == expected) {
                found = true;
                break;
            }
        }
        if (count <= 0) {
            messenger.fail(
                QStringLiteral("Empty array is not allowed as expectation."));
        }
        if (isFailed(found)) {
            messenger.fail(
                QStringLiteral("Value did mismatch array."),
                QStringLiteral("expected to be in array"), formatter.stringify(&expectedList),
                QStringLiteral("but was"), formatter.describe(actual));
        }

        inTestee = false;
        return this;
    }

    template <typename T>
    inline Self *toStartWith(const T &expected) {
        QT_QEXPECT_BEGIN

        bool success = actual.startsWith(expected);
        if (isFailed(success)) {
            messenger.fail(
                QStringLiteral("Values did mismatch at starts."),
                QStringLiteral("expected to start with"), formatter.describe(expected),
                QStringLiteral("but was"), formatter.describe(actual));
        }

        inTestee = false;
        return this;
    }

    template <typename T>
    inline Self *toEndWith(const T &expected) {
        QT_QEXPECT_BEGIN

        bool success = actual.endsWith(expected);
        if (isFailed(success)) {
            messenger.fail(
                QStringLiteral("Values did mismatch at ends."),
                QStringLiteral("expected to end with"), formatter.describe(expected),
                QStringLiteral("but was"), formatter.describe(actual));
        }

        inTestee = false;
        return this;
    }

    /// Prefixes given @p message to failed-test's message-log (if ever failed).
    ///
    /// Unlike other frameworks, we supports this to be called last, like:
    /// ```
    /// qExpect(myVariable)->toBeTruthy()
    ///         ->withContext("My Custom Message");
    /// ```
    Q_SKIP_UNUSED
    inline Self *withContext(const QString &message) Q_DECL_NOEXCEPT {
        if ( ! message.isNull()) {
            QString msgCopy = message;
            this->customMessage = CustomMessageFunc([msgCopy]() -> QString {
                return msgCopy;
            });
        }
        return this;
    }

    /// Same as @ref withContext(const QString &), but does NOT copy message.
    Q_SKIP_UNUSED
    inline Self *withContext(const char *message) Q_DECL_NOEXCEPT {
        if (message) {
            this->customMessage = CustomMessageFunc([message]() -> QString {
                return QString::fromLocal8Bit(message);
            });
        }
        return this;
    }

    /// Same as @ref withContext(const QString &), but
    /// may be faster, because given @p func is never called if test passes.
    Q_SKIP_UNUSED
    inline Self *withContext(const CustomMessageFunc &func) {
        inTestee = true;

        if (func) {
            this->customMessage = func;
        }

        inTestee = false;
        return this;
    }

    /// Changes the #qExpect macro's trace (file and line-number) based on stack-trace.
    ///
    /// @param symbolRegEx The pattern matching the point in stack-trace which we
    /// want to skip anything after (inclusive).
    ///
    /// @warning Given @p symbolRegEx will not be copied, hence ensure that
    /// it remains valid until `~ExpectationBase` finishes destructing.
    ///
    /// @see QStackTrace::skip
    Q_SKIP_UNUSED
    Q_ALWAYS_INLINE Self *withTraceSkip(const char *symbolRegEx) {
        this->m_traceSkipPattern = symbolRegEx;
        return this;
    }

    // MARK: Condition Inversion helpers.

    struct NotScope {
        inline NotScope() {}

        inline Self *operator->() {
            Self *owner = Q_FIELDER(Self, Not, this);
            owner->m_isPositive = false;
            return owner;
        }

    private:
        Q_DISABLE_COPY(NotScope)
    } Not;

    struct NorScope {
        inline NorScope() {}

        inline Self *operator->() {
            Self *owner = Q_FIELDER(Self, Nor, this);
            owner->m_isPositive = false;
            return owner;
        }

    private:
        Q_DISABLE_COPY(NorScope)
    } Nor;

    struct AndScope {
        inline AndScope() {}

        inline Self *operator->() {
            Self *owner = Q_FIELDER(Self, And, this);
            owner->m_isPositive = true;
            return owner;
        }

    private:
        Q_DISABLE_COPY(AndScope)
    } And;

    struct VerboseScope {
        inline VerboseScope() {}

        inline Self *operator->() {
            Self *owner = Q_FIELDER(Self, Verbose, this);
            owner->skipMatchingPrefix = 0;
            owner->skipMatchingSuffix = 0;
            return owner;
        }

    private:
        Q_DISABLE_COPY(VerboseScope)
    } Verbose;

    // MARK: Copy or move support.

    inline Expectation(const Self &other)
        : super(other)
        , actual(other.actual)
        , formatter(this)
        , messenger(this)
    {
    }

    /// Redirects to copy-constructor.
    inline Self &operator=(const Self &other) {
        new (this) Self(other);
        return *this;
    }

protected:
#if !defined(Q_CC_MSVC) || Q_CC_MSVC >= 1900
    template <typename T>
    static inline bool m_isNull(T *ptr) {
        return ptr == Q_NULLPTR;
    }
    template <typename T>
    static inline bool m_isNull(const T &) { return false; }
#else
    static inline bool m_isNull(const void *ptr) {
        return ptr == Q_NULLPTR;
    }
    static inline bool m_isNull(...) { return false; }
#endif
};

/// Typed base for a custom matcher (see QExpectMatcherBase). Adds access to the
/// owning expectation, hence to the expected value (`owner->actual`) and to
/// failure reporting, so a subclass's run() can check `owner->actual` against
/// whatever it expects. Subclass this as a template on the actual type; see
/// tests/auto/helpers/assertion.h (OpenBefore).
template <typename TActual>
class QExpectMatcher : public QExpectMatcherBase {
public:
    inline QExpectMatcher() : owner(Q_NULLPTR) {}

    /// The qExpect(...) instance under test; set by Expectation::to().
    Expectation<TActual> *owner;

protected:
    void reportFail(const QString &message) Q_DECL_OVERRIDE {
        owner->messenger.fail(
            QStringLiteral("Expectation not met."),
            QStringLiteral("expected"), message,
            QStringLiteral("but"), QStringLiteral("it was not"));
    }
};

/// Ensures users don't mix `.` and `->` operators, use #qExpect macro instead.
///
/// @see Expectation<TActual>::Not
template <typename TActual>
class ExpectationHider {
    Expectation<TActual> m_hidden;
public:
    inline ExpectationHider(TActual &actualArg, const char *fileArg, int lineArg)
        : m_hidden(actualArg, fileArg, lineArg)
    {
    }

    inline Expectation<TActual> *operator->() const { return const_cast<Expectation<TActual > *>(&(this->m_hidden)); }
    inline Expectation<TActual> *operator->() { return &(this->m_hidden); }
};

template <typename T>
inline ExpectationHider<const T> expect(const T &actual, const char *file, int line)
{
    return ExpectationHider<const T>(actual, file, line);
}

template <typename T>
inline ExpectationHider<T> expect(T &actual, const char *file, int line)
{
    return ExpectationHider<T>(actual, file, line);
}

} // namespace QTest


#ifndef QTEST_NO_QEXPECT
#  if defined(qExpect)
#    error "Duplicating qExpect-macro is not supported."
#  endif
#  if defined(qThrowTestFailure)
#    error "Duplicating qThrowTestFailure-macro is not supported."
#  endif

/// @def qExpect(actual)
/// Creates an QTest::Expectation<T> for given value's type.
///
/// Usage:
/// ```
/// qExpect(myVariable)->toEqual("Hello world, I am a variable.");
/// ```
/// With support for chaining multiple conditions:
/// ```
/// qExpect(myVariable)->Not->toBeNull()->And->toStartWith("Hello");
/// ```
///
/// @warning Throws in destructor, hence if your code is allowed to `throw`, then
/// repeat calling #qExpect-macro even for same variable. like:
/// ```
/// qExpect(myVar)->Not->toBeNull();
/// qExpect(myVar)->toStartWith("Hello");
/// ```
/// Instead of chaining multiple conditions, like:
/// ```
/// qExpect(myVar)->Not->toBeNull()->And->toStartWith("Hello");
/// ```
///
/// @warning If your test-case crashes while stack-unwinding, then
/// your program is malformed, and you should place a debug-break-point in
/// the @ref QTestFailure::raise method, and/or maybe enable the
/// continuous-mode (by passing `true` to @ref QTest::setContinuous).
///
/// @warning If IDE's auto-complete does NOT work for #qExpect because of
/// the #QT_PREPEND_NAMESPACE macro, update to Qt Creator 5.
///
#  define qExpect(actual) QT_PREPEND_NAMESPACE(QTest)::expect(actual, (const char *)__FILE__, (int)__LINE__)

#  define qThrowTestFailure(x) QT_PREPEND_NAMESPACE(QTestFailure(x)).withContext(QString::fromLocal8Bit((const char *)__FILE__), (int)__LINE__).raise();

#endif // QTEST_NO_QEXPECT

QT_END_NAMESPACE

#endif // QTEST_EXPECTATION_H
