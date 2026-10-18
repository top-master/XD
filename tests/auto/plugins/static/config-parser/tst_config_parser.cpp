// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "config-any-space.h"
#include "config-array-obj.h"
#include "config-cache.h"
#include "config-choice.h"
#include "config-condition.h"
#include "config-escape.h"
#include "config-name.h"
#include "config-numbers.h"
#include "config-parser.h"
#include "config-regexp.h"
#include "config-replacement.h"
#include "config-scanner.h"
#include "config-scopes.h"
#include "config-types.h"
#include "config-word.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>
#include <QtTest/QtTest>

#include <limits>

/*! Compiles a test expression and exposes the result and diagnostics. */
static bool compileConditionForTest(
        const QString & text, const QStringList & names, QStringList *program,
        QString *error,
        Config::NameMismatch mismatch = Config::NameMismatchWarn,
        bool *mismatched = Q_NULLPTR, const QStringList *words = Q_NULLPTR)
{
    const Config::Evaluator::CompileContext context(names, words, mismatch);
    *program = Config::Condition::compile(text, &context);
    *error = context.lastErrorForCompile();
    if (mismatched) {
        *mismatched = context.mismatched();
    }
    return context.lastCompiled();
}

/// Tests the settings parser: the project root and the folders and files
/// it reads level by level, the schema's keys, values and aliases, and the
/// order in which files and assignments override each other.
class tst_ConfigParser : public QObject
{
    Q_OBJECT
    typedef QObject super;
private slots:

    void init();

    /// Levels.
    void testFindRoot_shouldStopAtClosestGit();
    void testLevelFolders_shouldListRootDownToFolder();
    void testLevelFiles_shouldListExistingFilesRootFirst();

    /// Schema.
    void testKey_shouldBeNullForUnknownName();
    void testKey_shouldIgnoreCase();
    void testSection_shouldListItsKeys();

    /// Reading.
    void testValue_shouldStartAtDefault();
    void testValue_shouldReturnTypedValues();
    void testReadLevels_shouldLetDeeperFilesOverride();
    void testReadFile_shouldIgnoreCaseOfSectionAndKey();
    void testReadFile_shouldRejectUnknownValue();
    void testReadFile_shouldRejectUnknownKey();
    void testReadFile_shouldReadEverySection();
    void testReadFile_shouldRejectUnknownSection();
    void testReadFile_shouldRejectMissingFile();
    void testAssign_shouldIgnoreCaseAndTakeAliases();
    void testAlias_shouldStoreUnderCanonicalKey();
    void testAssign_shouldStripQuotes();
    void testAssign_shouldTakeAnySpaceRun();
    void testAssign_shouldTakeUnquotedValueAsItIs();
    void testEscape_shouldDecodeCppEscapes_data();
    void testEscape_shouldDecodeCppEscapes();
    void testEscape_shouldRejectUnknownEscape_data();
    void testEscape_shouldRejectUnknownEscape();

    /// Regular expressions.
    void testRegExp_shouldSplitHeadAndFallback();
    void testRegExp_shouldParsePatternAndReplacement();
    void testReplacement_shouldFillGroupReferences_data();
    void testReplacement_shouldFillGroupReferences();
    void testAssign_shouldTakeRegExpWithFallback();
    void testAssign_shouldRejectBadRegExp_data();
    void testAssign_shouldRejectBadRegExp();
    void testReadFile_shouldTakeRegExp();
    void testReadFile_shouldKeepCommasOfValue_data();
    void testReadFile_shouldKeepCommasOfValue();
    void testAssign_shouldRejectMissingEquals();
    void testExtend_shouldFollowBaseUntilOverridden();
    void testReadFile_shouldKeepOpenKeys();
    void testAssign_shouldRejectBadOpenValue();
    void testExtendPrefixed_shouldTakeEveryKeyWithPrefix();
    void testAddFollower_shouldFollowItsSectionsKey();

    /// Conditions.
    void testCondition_shouldBindAndCloserThanOr_data();
    void testCondition_shouldBindAndCloserThanOr();
    void testCondition_shouldRejectBadText_data();
    void testCondition_shouldRejectBadText();
    void testCondition_shouldKeepSpellingAndSpaceSigns();
    void testCondition_shouldComparePercents_data();
    void testCondition_shouldComparePercents();
    void testCondition_shouldRejectBadPercent_data();
    void testCondition_shouldRejectBadPercent();
    void testCondition_shouldTakeNoPercentAlone();
    void testCondition_shouldEvaluateExpressions();
    void testCondition_shouldResolveTextAndNull();
    void testCondition_shouldCallObjectMembers();
    void testCondition_shouldChooseNumbers();
    void testScopes_shouldStackAndUnregister();
    void testScopes_shouldOfferOnlyOwnSlotsAndProperties();
    void testArrayObj_shouldOfferItems();
    void testTypes_shouldReachReturnedObjects();
    void testScopes_shouldOfferDynamicPropertiesAndPaths();
    void testParser_shouldKeepQuotedPartsOfValues();
    void testChoice_shouldTakeUndefinedNamesAsText();
    void testCondition_shouldDoMathOnMemberAnswers_data();
    void testCondition_shouldDoMathOnMemberAnswers();
    void testCondition_shouldSkipRightTermOfAndOr();
    void testChoice_shouldKeepScopedNamesWhole();
    void testReadData_shouldHandleCommentsAndBadLines();
    void testLayeredParser_shouldSkipLeadingComments();
    void testReadData_shouldTakeEveryLineEnding();
    void testReadData_shouldExplainBadRegExp();
    void testEscape_shouldNameBadDigits();
    void testReadData_shouldDecodeEscapesPastFfff();
    void testLevelFolders_shouldTakeSlashRootsAndFolders();
    void testReadData_shouldReadKeysAsUtf8();
    void testCondition_shouldCheckMathLikePlainOnes();
    void testCondition_shouldParsePercentsBeforeKeyChecks();
    void testCondition_shouldReadWordsAsNames();
    void testChoice_shouldTakeNamesAlikeEverywhere();
    void testMessages_shouldKeepPercentSignsOfText();
    void testReadData_shouldReadEdgeLines();
    void testReadData_shouldExplainRegExpFallback();
    void testLayeredParser_shouldCutAssignmentComments();
    void testCondition_shouldMatchCaseAloneAsMismatch();
    void testMatchers_shouldNameTheirLimits();
    void testScopes_shouldRunGlobalSetups();
    void testCondition_shouldHandleNameMismatch();
    void testCondition_shouldPassStrings();
    void testCondition_shouldPassBareWords();
    void testChoice_shouldResolveWordsAndNumbers();
    void testOutputs_shouldBeClearedOnFailure();
    void testCondition_shouldTakeNoSignedPercentAlone();
    void testNumbers_shouldTakeQint64();
    void testCache_shouldSkipProgramsThatReadThePlace();
    void testParser_shouldTellReadValues();

private:

    void write(const QString & relative,
               const QByteArray & text = QByteArray()) const;
    QString path(const QString & relative) const;
    static QSharedPointer<Config::Schema > schema();

    /// Gives each test a fresh project folder, with a `.git` folder that
    /// makes it the root.
    QScopedPointer<QTemporaryDir > m_dir;
};

/// Writes `text` into the file `relative` under the test's folder,
/// creating its folders.
void tst_ConfigParser::write(
        const QString & relative,
        const QByteArray & text) const
{
    const QString file = this->path(relative);
    QDir().mkpath(QFileInfo(file).absolutePath());
    QFile output(file);
    if (output.open(QIODevice::WriteOnly)) {
        output.write(text);
    }
}

/// Builds the absolute path of `relative` under the test's folder.
QString tst_ConfigParser::path(const QString & relative) const
{
    return QDir::cleanPath(
        this->m_dir->path() + QLatin1Char('/') + relative
    );
}

/// Builds a schema of two sections: `[Types]` with the spacing key
/// `refSuffix`, that takes any run of spaces and/or tabs (`none` for an
/// empty one), `keep-as-is`, or a `regexp/<pattern>/<replacement>/`, and
/// starts as `" "`; and `[Layout]` with
/// `width`, that takes the words `80` or `100`, and starts as `80`.
QSharedPointer<Config::Schema > tst_ConfigParser::schema()
{
    QHash<QString, QString > aliases;
    aliases.insert(QString(QLL("none")), QString());
    Config::Section types(QString(QLL("Types")));
    types.addKey(
        QString(QLL("refSuffix")),
        Config::Matchers() << Config::AnySpace::create()
            << Config::Word::create(QString(QLL("keep-as-is")))
            << Config::RegExp::create(),
        QString(QLL(" ")),
        aliases
    );
    types.addAlias(QString(QLL("suffix")), QString(QLL("refSuffix")));
    Config::Section layout(QString(QLL("Layout")));
    layout.addKey(QString(QLL("width")), QStringList() << QString(QLL("80"))
                                                       << QString(QLL("100")),
                  QString(QLL("80")));
    QSharedPointer<Config::Schema > schema =
        QSharedPointer<Config::Schema >::create();
    schema->addSection(types);
    schema->addSection(layout);
    return schema;
}

void tst_ConfigParser::init()
{
    this->m_dir.reset(new QTemporaryDir);
    qExpect(this->m_dir->isValid())->toBeTruthy();
    QDir().mkpath(this->path(QString(QLL(".git"))));
}

class TypedListMatcher : public Config::ValueMatcher
{
public:
    Config::Match match(
            const QString &value,
            const Config::Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE
    {
        Q_UNUSED(context);
        Config::Match result;
        if (value == QLL("pair")) {
            result.result = value;
            result.isValid = true;
        }
        return result;
    }
    QString describe() const Q_DECL_OVERRIDE { return QString(QLL("pair")); }
    QVariant settingValue(
            const QString &,
            const Config::Evaluator::Context *
        ) const Q_DECL_OVERRIDE
    {
        return QVariant(QStringList() << QLL("first") << QLL("second"));
    }
};

void tst_ConfigParser::testValue_shouldReturnTypedValues()
{
    QSharedPointer<Config::Schema > schema =
        QSharedPointer<Config::Schema >::create();
    Config::Section section(QString(QLL("Test")));
    section.addKey(
        QString(QLL("enabled")),
        Config::Matchers() << Config::Boolean::create(),
        QString(QLL("false"))
    );
    section.addKey(
        QString(QLL("count")),
        Config::Matchers() << Config::Numbers::create(0, 100, 1),
        QString(QLL("3"))
    );
    section.addKey(
        QString(QLL("items")),
        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(
            new TypedListMatcher
        ),
        QString(QLL("pair"))
    );
    schema->addSection(section);
    Config::Parser parser(schema);
    qExpect(parser.value(QString(QLL("test.count"))).toInt())->toEqual(3);
    const QVariant items = parser.value(QString(QLL("test.items")));
    qExpect(int(items.type()))->toEqual(int(QVariant::StringList));
    qExpect(items.toStringList())->toEqual(
        QStringList() << QLL("first") << QLL("second")
    );
    const QString key(QLL("test.enabled"));
    QVariant value = parser.value(key);
    qExpect(int(value.type()))->toEqual(int(QVariant::Bool));
    qExpect(value.toBool())->toBeFalsy();

    QString error;
    qExpect(parser.assign(QString(QLL("test.enabled=yes")), &error))
        ->toBeTruthy();
    qExpect(parser.value(key).toBool())->toBeTruthy();
    qExpect(parser.code(key))->toEqual(QString(QLL("true")));
    qExpect(parser.assign(QString(QLL("test.enabled=no")), &error))
        ->toBeTruthy();
    qExpect(parser.value(key).toBool())->toBeFalsy();

    qExpect(parser.assign(QString(QLL("test.enabled=true && false")), &error))
        ->toBeTruthy();
    qExpect(parser.rawCode(key))->toContain(QString(QLL("&&")));
    qExpect(parser.code(key))->toEqual(QString(QLL("false")));
    value = parser.value(key);
    qExpect(int(value.type()))->toEqual(int(QVariant::Bool));
    qExpect(value.toBool())->toBeFalsy();
}

void tst_ConfigParser::testFindRoot_shouldStopAtClosestGit()
{
    this->write(
        QString(QLL("inner/.git")),
        "gitdir: ../.git/worktrees/inner\n"
    );
    this->write(QString(QLL("inner/src/a.cpp")));
    qExpect(Config::Scanner::findRoot(this->path(QString(QLL("inner/src/a.cpp")))))
        ->toEqual(this->path(QString(QLL("inner"))));
    qExpect(Config::Scanner::findRoot(this->path(QString(QLL("other")))))
        ->toEqual(this->m_dir->path());
}

void tst_ConfigParser::testLevelFolders_shouldListRootDownToFolder()
{
    const QString root = this->m_dir->path();
    const QString file = this->path(QString(QLL("a/b/c/my.txt")));
    const QStringList folders = Config::Scanner::levelFolders(root, file);
    qExpect(folders)->toEqual(QStringList() << root << this->path(
            QString(QLL("a")))
        << this->path(QString(QLL("a/b")))
                                            << this->path(QString(QLL("a/b/c"))));
    qExpect(Config::Scanner::levelFolders(root, QDir::tempPath()))->toEqual(
        QStringList() << root
    );
}

void tst_ConfigParser::testLevelFiles_shouldListExistingFilesRootFirst()
{
    this->write(QString(QLL(".toolrc")));
    this->write(QString(QLL("a/b/.toolrc")));
    this->write(QString(QLL("a/b/c/my.txt")));
    qExpect(Config::Scanner::levelFiles(
        this->path(QString(QLL("a/b/c/my.txt"))),
        QString(QLL(".toolrc"))
    ))->toEqual(QStringList() << this->path(QString(QLL(".toolrc")))
                                << this->path(QString(QLL("a/b/.toolrc"))));
}

void tst_ConfigParser::testKey_shouldBeNullForUnknownName()
{
    const QSharedPointer<Config::Schema > schema =
        tst_ConfigParser::schema();
    qExpect(schema->key(QString(QLL("types.other"))).isNull())->toBeTruthy();
    qExpect(Config::Key().isNull())->toBeTruthy();
}

void tst_ConfigParser::testKey_shouldIgnoreCase()
{
    const Config::Key key = tst_ConfigParser::schema()
        ->key(QString(QLL("Types.REFSUFFIX")));
    qExpect(key.isNull())->toBeFalsy();
    qExpect(key.name)->toEqual(QString(QLL("types.refsuffix")));
}

void tst_ConfigParser::testSection_shouldListItsKeys()
{
    const QSharedPointer<Config::Schema > schema =
        tst_ConfigParser::schema();
    qExpect(schema->sections().size())->toEqual(2);
    const Config::Section layout = schema->section(QString(QLL("LAYOUT")));
    qExpect(layout.isNull())->toBeFalsy();
    qExpect(layout.keys().size())->toEqual(1);
    qExpect(layout.keys().at(0).name)->toEqual(QString(QLL("layout.width")));
    qExpect(schema->section(QString(QLL("Other"))).isNull())->toBeTruthy();
    qExpect(schema->key(QString(QLL("layout.refSuffix"))).isNull())
        ->toBeTruthy();
}

void tst_ConfigParser::testValue_shouldStartAtDefault()
{
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL(" ")));
}

/// A value read counts in `hasValue()`, in any case of its name, and
/// `settings()` hands it out by its name in lower case.
void tst_ConfigParser::testParser_shouldTellReadValues()
{
    Config::Parser parser(tst_ConfigParser::schema());
    QString error;
    QVERIFY2(parser.readData(QByteArray("[Layout]\nwidth = 100\n"),
                             QString(QLL("inline")), &error),
             qPrintable(error));
    qExpect(parser.hasValue(QString(QLL("Layout.Width"))))->toBeTruthy();
    qExpect(parser.hasValue(QString(QLL("layout.depth"))))->toBeFalsy();
    qExpect(parser.settings().values.value(QString(QLL("layout.width"))))
        ->toEqual(QString(QLL("100")));
}

void tst_ConfigParser::testReadLevels_shouldLetDeeperFilesOverride()
{
    this->write(QString(QLL(".toolrc")), "[Types]\nrefSuffix = \"\"\n");
    this->write(QString(QLL("a/.toolrc")), "[Types]\nrefSuffix = keep-as-is\n");
    this->write(QString(QLL("b/my.txt")));
    QString error;
    Config::Parser deep(tst_ConfigParser::schema());
    qExpect(deep.readLevels(this->path(QString(QLL("a/my.txt"))), QString(
        QLL(".toolrc")
    ),
                            &error))->toBeTruthy();
    qExpect(deep.code(QString(QLL("types.refsuffix"))))
        ->toEqual(QString(QLL("keep-as-is")));
    Config::Parser side(tst_ConfigParser::schema());
    qExpect(side.readLevels(this->path(QString(QLL("b/my.txt"))), QString(
        QLL(".toolrc")
    ),
                            &error))->toBeTruthy();
    qExpect(side.code(QString(QLL("types.refsuffix"))))->toEqual(QString());
}

void tst_ConfigParser::testReadFile_shouldIgnoreCaseOfSectionAndKey()
{
    this->write(QString(QLL("rc.ini")), "[TYPES]\nRefSuffix = KEEP-AS-IS\n");
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.readFile(this->path(QString(QLL("rc.ini"))), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL("keep-as-is")));
}

void tst_ConfigParser::testReadFile_shouldRejectUnknownValue()
{
    this->write(QString(QLL("rc.ini")), "[Types]\nrefSuffix = wide\n");
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.readFile(this->path(QString(QLL("rc.ini"))), &error))
        ->toBeFalsy();
    qExpect(error)->toContain(QString(QLL("rc.ini: [Types] refSuffix = wide: use spaces "
                                          "and/or tabs (\"\" for none) or \"keep-as-is\"")));
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL(" ")));
}

/*!
    Builds a schema whose dotted section `[Replace.types]` is open: any key
    takes a C++ name or `keep-as-is`, beside its own `action` key.
*/
static QSharedPointer<Config::Schema > openSchema()
{
    Config::Section replace(QString(QLL("Replace.types")));
    replace.addKey(QString(QLL("action")),
                   QStringList() << QString(QLL("replace")) << QString(QLL("report")),
                   QString(QLL("replace")));
    replace.setOpen(Config::Matchers() << Config::Name::create(true)
                        << Config::Word::create(QString(QLL("keep-as-is"))));
    QSharedPointer<Config::Schema > schema =
        QSharedPointer<Config::Schema >::create();
    schema->addSection(replace);
    return schema;
}

/*!
    Takes any text as written, for a test that reads which text a value
    line leaves.
*/
class TextMatcher : public Config::ValueMatcher
{
    typedef Config::ValueMatcher super;
public:

    inline Config::Match match(
            const QString & value,
            const Config::Evaluator::CompileContext *context) const Q_DECL_OVERRIDE_IL
    {
        Q_ASSERT(context != Q_NULLPTR);
        Q_UNUSED(context);
        Config::Match out;
        out.result = value;
        out.isValid = true;
        return out;
    }
    inline QString describe() const Q_DECL_OVERRIDE_IL
    {
        return QString(QLL("any text"));
    }
};

/// Reads the keys of an open section in their own spelling and in the order
/// of their lines, a key given twice included, beside a key it lists.
void tst_ConfigParser::testReadFile_shouldKeepOpenKeys()
{
    typedef QList<QPair<QString, QString > > Entries;
    this->write(QString(QLL("rc.ini")),
                "[Replace.types]\n::QLatin1String = ::QLL\naction = report\n"
                "QFoo = keep-as-is\n&::make* = \"::QFoo::create(args.join(\\\", \\\"))\"\n"
                "QFoo = ::QBar\n");
    QString error;
    Config::Parser parser(openSchema());
    QVERIFY2(parser.readFile(this->path(QString(QLL("rc.ini"))), &error),
             qPrintable(error));
    const Entries entries = parser.openEntries(QString(QLL("Replace.Types")));
    qExpect(entries.size())->toEqual(4);
    qExpect(entries.at(0).first)->toEqual(QString(QLL("::QLatin1String")));
    qExpect(entries.at(0).second)->toEqual(QString(QLL("::QLL")));
    qExpect(entries.at(1).second)->toEqual(QString(QLL("keep-as-is")));
    qExpect(entries.at(2).first)->toEqual(QString(QLL("&::make*")));
    qExpect(entries.at(2).second)
        ->toEqual(QString(QLL("::QFoo::create(args.join(\", \"))")));
    qExpect(entries.at(3).first)->toEqual(QString(QLL("QFoo")));
    qExpect(entries.at(3).second)->toEqual(QString(QLL("::QBar")));
    qExpect(parser.code(QString(QLL("replace.types.action"))))
        ->toEqual(QString(QLL("report")));

    // An assignment adds a key too.
    qExpect(parser.assign(QString(QLL("replace.types.QBar=::QBaz")), &error))
        ->toBeTruthy();
    qExpect(parser.openEntries(QString(QLL("replace.types"))).last().first)
        ->toEqual(QString(QLL("QBar")));
}

/// Rejects a value of an open section that its matchers do not take.
void tst_ConfigParser::testAssign_shouldRejectBadOpenValue()
{
    QString error;
    Config::Parser parser(openSchema());
    qExpect(parser.assign(QString(QLL("replace.types.QFoo=1x")), &error))
        ->toBeFalsy();
    qExpect(error)->toContain(QString(QLL("a C++ name")));
    qExpect(parser.openEntries(QString(QLL("replace.types"))).isEmpty())
        ->toBeTruthy();
}

void tst_ConfigParser::testReadFile_shouldRejectUnknownKey()
{
    this->write(QString(QLL("rc.ini")), "[Types]\nwidth = 3\n");
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.readFile(this->path(QString(QLL("rc.ini"))), &error))
        ->toBeFalsy();
    qExpect(error)
        ->toContain(QString(QLL("rc.ini: unknown setting [Types] width")));
}

void tst_ConfigParser::testReadFile_shouldReadEverySection()
{
    this->write(
        QString(QLL("rc.ini")),
        "[Types]\nrefSuffix = none\n[Layout]\nwidth = 100\n"
    );
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.readFile(this->path(QString(QLL("rc.ini"))), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))->toEqual(QString());
    qExpect(parser.code(QString(QLL("layout.width"))))
        ->toEqual(QString(QLL("100")));
}

void tst_ConfigParser::testReadFile_shouldRejectUnknownSection()
{
    this->write(QString(QLL("rc.ini")), "[Colors]\nwidth = 100\n");
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.readFile(this->path(QString(QLL("rc.ini"))), &error))
        ->toBeFalsy();
    qExpect(error)
        ->toContain(QString(QLL("rc.ini: unknown section of setting [Colors] width")));
}

void tst_ConfigParser::testReadFile_shouldRejectMissingFile()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.readFile(this->path(QString(QLL("absent.ini"))), &error))
        ->toBeFalsy();
    qExpect(error)
        ->toContain(QString(QLL("absent.ini: no such settings file")));
}

void tst_ConfigParser::testAssign_shouldIgnoreCaseAndTakeAliases()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.assign(QString(QLL("types.refsuffix=none")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))->toEqual(QString());
    qExpect(parser.assign(QString(QLL("TYPES.RefSuffix=Keep-As-Is")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL("keep-as-is")));
}

/// An alias names the key it belongs to: a file or an assignment that uses
/// it stores the value under the canonical name only.
void tst_ConfigParser::testAlias_shouldStoreUnderCanonicalKey()
{
    const QSharedPointer<Config::Schema > schema = tst_ConfigParser::schema();
    qExpect(schema->key(QString(QLL("types.Suffix"))).name)
        ->toEqual(QString(QLL("types.refsuffix")));

    QString error;
    Config::Parser parser(schema);
    qExpect(parser.assign(QString(QLL("types.suffix=keep-as-is")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL("keep-as-is")));
    qExpect(parser.code(QString(QLL("types.suffix"))))
        ->toEqual(QString(QLL("keep-as-is")));
    qExpect(parser.value(QString(QLL("types.refsuffix"))).toString())
        ->toEqual(QString(QLL("keep-as-is")));
    qExpect(parser.hasValue(QString(QLL("types.suffix"))))->toBeTruthy();
    qExpect(parser.settings().values.contains(QString(QLL("types.refsuffix"))))
        ->toBeTruthy();
    qExpect(parser.settings().values.contains(QString(QLL("types.suffix"))))
        ->toBeFalsy();
    qExpect(parser.settings().origins.contains(QString(QLL("types.suffix"))))
        ->toBeFalsy();

    this->write(QString(QLL("rc.ini")), "[Types]\nsuffix = \"  \"\n");
    qExpect(parser.readFile(this->path(QString(QLL("rc.ini"))), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL("  ")));
    qExpect(parser.settings().values.contains(QString(QLL("types.suffix"))))
        ->toBeFalsy();
    qExpect(parser.settings().origins.value(QString(QLL("types.refsuffix"))))
        ->toContain(QString(QLL("rc.ini")));

    qExpect(parser.assign(QString(QLL("types.suffix=wide")), &error))
        ->toBeFalsy();
    qExpect(error)->toContain(QString(QLL("types.suffix = wide: use")));

    Config::Section extended(QString(QLL("Other")));
    extended.extend(schema->section(QString(QLL("Types"))),
                    QStringList() << QLL("refSuffix"));
    QSharedPointer<Config::Schema > extendedSchema =
        QSharedPointer<Config::Schema >::create();
    extendedSchema->addSection(extended);
    qExpect(extendedSchema->key(QString(QLL("other.suffix"))).name)
        ->toEqual(QString(QLL("other.refsuffix")));
    extended.addFollower(QString(QLL("follower")), QString(QLL("refSuffix")));
    const QList<Config::Key > keys = extended.keys();
    qExpect(keys.last().aliasNames.isEmpty())->toBeTruthy();
}

void tst_ConfigParser::testAssign_shouldStripQuotes()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.assign(QString(QLL("types.refSuffix=\"\"")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))->toEqual(QString());
    qExpect(parser.assign(QString(QLL("types.refSuffix=\" \"")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL(" ")));
}

void tst_ConfigParser::testAssign_shouldTakeAnySpaceRun()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.assign(QString(QLL("types.refSuffix=\"  \"")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL("  ")));
    qExpect(parser.assign(QString(QLL("types.refSuffix=\"\\t\"")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL("\t")));
    qExpect(parser.assign(QString(QLL("types.refSuffix=\" x\"")), &error))
        ->toBeFalsy();
}

/// Leaves a value without double quotes as it is, backslashes included, for
/// a regular expression's sake.
void tst_ConfigParser::testAssign_shouldTakeUnquotedValueAsItIs()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.assign(QString(QLL("types.refSuffix=\\t")), &error))
        ->toBeFalsy();
    qExpect(parser.assign(
        QString(QLL("types.refSuffix=regexp/\\s+&/&/")),
        &error
    ))->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL("regexp/\\s+&/&/")));
}

void tst_ConfigParser::testEscape_shouldDecodeCppEscapes_data()
{
    QTest::addColumn<QString >("text");
    QTest::addColumn<QString >("decoded");
    QTest::newRow("simple") << QString(QLL("\\t\\n\\r\\a\\b\\f\\v"))
        << QString(QLL("\t\n\r\a\b\f\v"));
    QTest::newRow("quotes") << QString(QLL("\\'\\\"\\?\\\\"))
        << QString(QLL("'\"?\\"));
    QTest::newRow("octal")
        << QString(QLL("\\101\\0x"))
        << QString(QLL("A")) + QChar(0) + QLatin1Char('x');
    QTest::newRow("hex") << QString(QLL("\\x41\\x7e")) << QString(QLL("A~"));
    QTest::newRow("code point") << QString(QLL("\\u00e9"))
        << QString(QChar(ushort(0xe9)));
    QTest::newRow("wide code point") << QString(QLL("\\U0001F600"))
        << QString(QChar(QChar::highSurrogate(0x1F600)))
            + QChar(QChar::lowSurrogate(0x1F600));
    QTest::newRow("plain") << QString(QLL("a b")) << QString(QLL("a b"));
}

void tst_ConfigParser::testEscape_shouldDecodeCppEscapes()
{
    QFETCH(QString, text);
    QFETCH(QString, decoded);
    QString result;
    QString error;
    qExpect(Config::Escape::decode(text, &result, &error))->toBeTruthy();
    qExpect(result)->toEqual(decoded);
}

void tst_ConfigParser::testEscape_shouldRejectUnknownEscape_data()
{
    QTest::addColumn<QString >("text");
    QTest::newRow("unknown letter") << QString(QLL("\\q"));
    QTest::newRow("lone backslash") << QString(QLL("a\\"));
    QTest::newRow("short code point") << QString(QLL("\\u12"));
    QTest::newRow("hex without digits") << QString(QLL("\\xg"));
}

void tst_ConfigParser::testEscape_shouldRejectUnknownEscape()
{
    QFETCH(QString, text);
    QString result;
    QString error;
    qExpect(Config::Escape::decode(text, &result, &error))->toBeFalsy();
    qExpect(error)->Not->toBeEmpty();
}

void tst_ConfigParser::testRegExp_shouldSplitHeadAndFallback()
{
    QString head;
    QString fallback;
    bool hasFallback = false;
    qExpect(Config::RegExp::split(
        QString(QLL("regexp/a\\/b/c/ | keep-as-is")),
        &head,
        &fallback,
        &hasFallback
    ))->toBeTruthy();
    qExpect(head)->toEqual(QString(QLL("regexp/a\\/b/c/")));
    qExpect(fallback)->toEqual(QString(QLL("keep-as-is")));
    qExpect(hasFallback)->toBeTruthy();
    qExpect(Config::RegExp::split(
        QString(QLL("regexp/a/b/ |")),
        &head,
        &fallback,
        &hasFallback
    ))->toBeTruthy();
    qExpect(hasFallback)->toBeTruthy();
    qExpect(fallback)->toBeEmpty();
    qExpect(Config::RegExp::split(
        QString(QLL("regexp/a/b/")),
        &head,
        &fallback,
        &hasFallback
    ))->toBeTruthy();
    qExpect(hasFallback)->toBeFalsy();
    qExpect(Config::RegExp::split(
        QString(QLL("regexp/a/b/c")),
        &head,
        &fallback,
        &hasFallback
    ))->toBeFalsy();
    qExpect(Config::RegExp::split(
        QString(QLL("regexp/a/b")),
        &head,
        &fallback,
        &hasFallback
    ))->toBeFalsy();
    qExpect(Config::RegExp::split(
        QString(QLL("keep-as-is")),
        &head,
        &fallback,
        &hasFallback
    ))->toBeFalsy();
}

void tst_ConfigParser::testRegExp_shouldParsePatternAndReplacement()
{
    QRegularExpression pattern;
    Config::Replacement replacement;
    qExpect(Config::RegExp::parse(
        QString(QLL("regexp/a\\/(b)/\\1\\/x/ | none")),
        &pattern,
        &replacement
    ))->toBeTruthy();
    qExpect(pattern.pattern())->toEqual(QString(QLL("a/(b)")));
    qExpect(replacement.apply(pattern, QString(QLL("-a/b-"))))
        ->toEqual(QString(QLL("-b/x-")));
    qExpect(Config::RegExp::parse(
        QString(QLL("regexp/(/x/")),
        &pattern,
        &replacement
    ))->toBeFalsy();
    qExpect(Config::RegExp::parse(
        QString(QLL("regexp//x/")),
        &pattern,
        &replacement
    ))->toBeFalsy();
    qExpect(Config::RegExp::parse(
        QString(QLL("regexp/(a)/\\2/")),
        &pattern,
        &replacement
    ))->toBeFalsy();
    qExpect(Config::RegExp::parse(
        QString(QLL("regexp/a/x\\\\/")),
        &pattern,
        &replacement
    ))->toBeTruthy();
    qExpect(replacement.apply(pattern, QString(QLL("a"))))
        ->toEqual(QString(QLL("x\\")));
}

void tst_ConfigParser::testReplacement_shouldFillGroupReferences_data()
{
    QTest::addColumn<QString >("pattern");
    QTest::addColumn<QString >("replacement");
    QTest::addColumn<QString >("subject");
    QTest::addColumn<QString >("result");
    QTest::newRow("whole match") << QString(QLL("b+")) << QString(QLL("[\\0]"))
        << QString(QLL("abbc")) << QString(QLL("a[bb]c"));
    QTest::newRow("swapped groups") << QString(QLL("(abc.*)(xyz.*)"))
        << QString(QLL("\\2\\1")) << QString(QLL("abc1xyz2"))
        << QString(QLL("xyz2abc1"));
    QTest::newRow("every match")
        << QString(QLL("(\\d)")) << QString(QLL("<\\1>"))
        << QString(QLL("a1b2")) << QString(QLL("a<1>b<2>"));
    QTest::newRow("literal backslash")
        << QString(QLL("b")) << QString(QLL("\\\\1"))
        << QString(QLL("abc")) << QString(QLL("a\\1c"));
    QTest::newRow("tenth group")
        << QString(QLL("(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)"))
        << QString(QLL("\\10")) << QString(QLL("abcdefghij"))
        << QString(QLL("j"));
    QTest::newRow("first group then 0")
        << QString(QLL("(a)")) << QString(QLL("\\10"))
        << QString(QLL("a")) << QString(QLL("a0"));
    QTest::newRow("other backslash") << QString(QLL("a")) << QString(QLL("\\n"))
        << QString(QLL("a")) << QString(QLL("\\n"));
}

void tst_ConfigParser::testReplacement_shouldFillGroupReferences()
{
    QFETCH(QString, pattern);
    QFETCH(QString, replacement);
    QFETCH(QString, subject);
    QFETCH(QString, result);
    const QRegularExpression expression(pattern);
    Config::Replacement parsed;
    qExpect(Config::Replacement::parse(
        replacement,
        expression.captureCount(),
        &parsed
    ))->toBeTruthy();
    qExpect(parsed.apply(expression, subject))->toEqual(result);
}

void tst_ConfigParser::testAssign_shouldTakeRegExpWithFallback()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.assign(QString(QLL("types.refSuffix=regexp/[^&]&\\s*/&/|KEEP-AS-IS")),
                          &error))->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL("regexp/[^&]&\\s*/&/ | keep-as-is")));
    qExpect(parser.assign(
        QString(QLL("types.refSuffix=regexp/x/y/ | none")),
        &error
    ))->toBeTruthy();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL("regexp/x/y/ |")));
}

void tst_ConfigParser::testAssign_shouldRejectBadRegExp_data()
{
    QTest::addColumn<QString >("value");
    QTest::newRow("bad pattern") << QString(QLL("regexp/(/x/"));
    QTest::newRow("no closing slash") << QString(QLL("regexp/a/b"));
    QTest::newRow("text after it") << QString(QLL("regexp/a/b/ c"));
    QTest::newRow("unknown fallback") << QString(QLL("regexp/a/b/ | wide"));
    QTest::newRow("regexp fallback")
        << QString(QLL("regexp/a/b/ | regexp/c/d/"));
}

void tst_ConfigParser::testAssign_shouldRejectBadRegExp()
{
    QFETCH(QString, value);
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.assign(QLL("types.refSuffix=") + value, &error))
        ->toBeFalsy();
    qExpect(error)->toContain(QString(QLL("regexp/<pattern>/<replacement>/")));
}

/// Writes a regular expression into an `.ini` file with its backslash
/// doubled, as the `.ini` form asks, and reads it back with one.
void tst_ConfigParser::testReadFile_shouldTakeRegExp()
{
    this->write(QString(QLL("rc.ini")),
                "[Types]\nrefSuffix = regexp/\\\\s+&/&/ | keep-as-is\n");
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.readFile(this->path(QString(QLL("rc.ini"))), &error))
        ->toBeTruthy();
    qExpect(error)->toBeEmpty();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))
        ->toEqual(QString(QLL("regexp/\\s+&/&/ | keep-as-is")));
}

void tst_ConfigParser::testReadFile_shouldKeepCommasOfValue_data()
{
    QTest::addColumn<QByteArray >("value");
    QTest::addColumn<QString >("read");
    QTest::newRow("unquoted") << QByteArray("regexp/(a),(b)/x/")
        << QString(QLL("regexp/(a),(b)/x/"));
    QTest::newRow("quoted") << QByteArray("\"regexp/(a),(b)/x/\"")
        << QString(QLL("regexp/(a),(b)/x/"));
    QTest::newRow("space after comma") << QByteArray("regexp/(a), (b)/x/")
        << QString(QLL("regexp/(a), (b)/x/"));
    QTest::newRow("space before comma") << QByteArray("regexp/(a) ,(b)/x/")
        << QString(QLL("regexp/(a) ,(b)/x/"));
    QTest::newRow("hex digit after comma") << QByteArray("regexp/[a,b,1]/x/")
        << QString(QLL("regexp/[a,b,1]/x/"));
    QTest::newRow("with fallback")
        << QByteArray("regexp/(a),(b)/x/ | keep-as-is")
        << QString(QLL("regexp/(a),(b)/x/ | keep-as-is"));
}

/// Reads a value with commas, which the `.ini` form would split into a
/// list, as the one string it is.
void tst_ConfigParser::testReadFile_shouldKeepCommasOfValue()
{
    QFETCH(QByteArray, value);
    QFETCH(QString, read);
    this->write(
        QString(QLL("rc.ini")),
        "[Layout]\nwidth = 100\n[Types]\nrefSuffix = "
        + value + "\n"
    );
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.readFile(this->path(QString(QLL("rc.ini"))), &error))
        ->toBeTruthy();
    qExpect(error)->toBeEmpty();
    qExpect(parser.code(QString(QLL("types.refSuffix"))))->toEqual(read);
    qExpect(parser.code(QString(QLL("layout.width"))))
        ->toEqual(QString(QLL("100")));
}

void tst_ConfigParser::testAssign_shouldRejectMissingEquals()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    qExpect(parser.assign(QString(QLL("types.refSuffix")), &error))
        ->toBeFalsy();
    qExpect(error)
        ->toContain(QString(QLL("not a <section>.<key>=<value> setting")));
    qExpect(parser.assign(QString(QLL("types.width=1")), &error))->toBeFalsy();
    qExpect(error)->toContain(QString(QLL("unknown setting types.width")));
}

/// Extends the `[Layout]` width into a `[Print]` section: the extending key
/// starts at the base's default, follows each value the base gets, and keeps
/// its own once a file overrides it, even when the base changes later.
void tst_ConfigParser::testExtend_shouldFollowBaseUntilOverridden()
{
    const QSharedPointer<Config::Schema > base = tst_ConfigParser::schema();
    Config::Section print(QString(QLL("Print")));
    print.extend(base->section(QString(QLL("Layout"))), QStringList()
        << QString(QLL("Width"))
    );
    QSharedPointer<Config::Schema > schema =
        QSharedPointer<Config::Schema >::create();
    const QList<Config::Section > sections = base->sections();
    // Copies the base's sections, since a schema hands out no copy of itself.
    for (int i = 0; i < sections.size(); ++i) {
        schema->addSection(sections.at(i));
    }
    schema->addSection(print);
    qExpect(schema->key(QString(QLL("print.width"))).extends)
        ->toEqual(QString(QLL("layout.width")));

    QString error;
    Config::Parser parser(schema);
    qExpect(parser.code(QString(QLL("print.width"))))
        ->toEqual(QString(QLL("80")));
    qExpect(parser.assign(QString(QLL("layout.width=100")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("print.width"))))
        ->toEqual(QString(QLL("100")));
    this->write(QString(QLL("rc.ini")), "[Print]\nwidth = 80\n");
    qExpect(parser.readFile(this->path(QString(QLL("rc.ini"))), &error))
        ->toBeTruthy();
    qExpect(parser.assign(QString(QLL("layout.width=100")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("print.width"))))
        ->toEqual(QString(QLL("80")));
    qExpect(parser.code(QString(QLL("layout.width"))))
        ->toEqual(QString(QLL("100")));
    qExpect(parser.assign(QString(QLL("print.width=90")), &error))->toBeFalsy();
    qExpect(error)->toContain(QString(QLL("print.width = 90: use")));
}

/// Extends the keys of a `[Page]` section that start with `wrap` (in any
/// case) into a `[Print]` section: `wrapBegin` and `WrapMax` follow the
/// base, and `height` stays out of `[Print]`.
void tst_ConfigParser::testExtendPrefixed_shouldTakeEveryKeyWithPrefix()
{
    const QStringList widths = QStringList() << QString(QLL("80"))
        << QString(QLL("100"));
    Config::Section page(QString(QLL("Page")));
    page.addKey(QString(QLL("wrapBegin")), widths, QString(QLL("80")));
    page.addKey(QString(QLL("WrapMax")), widths, QString(QLL("100")));
    page.addKey(QString(QLL("height")), widths, QString(QLL("80")));
    Config::Section print(QString(QLL("Print")));
    print.extendPrefixed(page, QString(QLL("WRAP")));
    QSharedPointer<Config::Schema > schema =
        QSharedPointer<Config::Schema >::create();
    schema->addSection(page);
    schema->addSection(print);
    qExpect(print.keys().size())->toEqual(2);
    qExpect(schema->key(QString(QLL("print.wrapbegin"))).extends)
        ->toEqual(QString(QLL("page.wrapbegin")));
    qExpect(schema->key(QString(QLL("print.wrapmax"))).extends)
        ->toEqual(QString(QLL("page.wrapmax")));

    QString error;
    Config::Parser parser(schema);
    qExpect(parser.code(QString(QLL("print.wrapMax"))))
        ->toEqual(QString(QLL("100")));
    qExpect(parser.assign(QString(QLL("page.wrapBegin=100")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("print.wrapBegin"))))
        ->toEqual(QString(QLL("100")));
    qExpect(parser.assign(QString(QLL("print.height=80")), &error))
        ->toBeFalsy();
    qExpect(error)->toContain(QString(QLL("unknown setting print.height")));
}

/// Adds a `margin` that follows the `width` of its own `[Page]` section: it
/// gives the width's value until it is set itself, and takes the same values.
void tst_ConfigParser::testAddFollower_shouldFollowItsSectionsKey()
{
    const QStringList widths = QStringList()
        << QString(QLL("80"))
        << QString(QLL("100"));
    Config::Section page(QString(QLL("Page")));
    page.addKey(QString(QLL("width")), widths, QString(QLL("80")));
    page.addFollower(QString(QLL("margin")), QString(QLL("Width")));
    page.addFollower(QString(QLL("gap")), QString(QLL("missing")));
    QSharedPointer<Config::Schema > schema =
        QSharedPointer<Config::Schema >::create();
    schema->addSection(page);
    qExpect(page.keys().size())->toEqual(2);
    qExpect(schema->key(QString(QLL("page.margin"))).extends)
        ->toEqual(QString(QLL("page.width")));

    QString error;
    Config::Parser parser(schema);
    qExpect(parser.code(QString(QLL("page.margin"))))
        ->toEqual(QString(QLL("80")));
    qExpect(parser.assign(QString(QLL("page.width=100")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("page.margin"))))
        ->toEqual(QString(QLL("100")));
    qExpect(parser.assign(QString(QLL("page.margin=80")), &error))
        ->toBeTruthy();
    qExpect(parser.code(QString(QLL("page.margin"))))
        ->toEqual(QString(QLL("80")));
    qExpect(parser.assign(QString(QLL("page.margin=90")), &error))->toBeFalsy();
}

/// Builds the names the condition tests take: `a`, `b`, and `c`.
static QStringList conditionNames()
{
    return QStringList() << QString(QLL("a")) << QString(QLL("b"))
        << QString(QLL("c"));
}

void tst_ConfigParser::testCondition_shouldBindAndCloserThanOr_data()
{
    QTest::addColumn<QString >("text");
    QTest::addColumn<QStringList >("holding");
    QTest::addColumn<bool >("expected");
    const QString a = QString(QLL("a"));
    const QString b = QString(QLL("b"));
    const QString c = QString(QLL("c"));
    QTest::newRow("one name that holds") << a << (QStringList() << a) << true;
    QTest::newRow("one name that does not hold") << a << (QStringList() << b)
        << false;
    QTest::newRow("or of a name that holds")
        << QString(QLL("a | b")) << (QStringList() << b) << true;
    QTest::newRow("and of a name that does not hold")
        << QString(QLL("a & b")) << (QStringList() << a) << false;
    QTest::newRow("and before or") << QString(QLL("a | b & c"))
        << (QStringList() << a) << true;
    QTest::newRow("and before or, the and failing")
        << QString(QLL("a | b & c")) << (QStringList() << b) << false;
    QTest::newRow("parentheses before and")
        << QString(QLL("(a | b) & c")) << (QStringList() << a) << false;
    QTest::newRow("parentheses before and, holding")
        << QString(QLL("(a | b) & c")) << (QStringList() << b << c) << true;
    QTest::newRow("nested parentheses and no spaces")
        << QString(QLL("((a|b))&c")) << (QStringList() << a << c) << true;
    QTest::newRow("upper-case names") << QString(QLL("A | B"))
        << (QStringList() << b) << true;
}

void tst_ConfigParser::testCondition_shouldBindAndCloserThanOr()
{
    const Config::Evaluator::Context testContext(false);
    QFETCH(QString, text);
    QFETCH(QStringList, holding);
    QFETCH(bool, expected);
    QStringList program;
    QString error;

    // Expects the warning about each name of another case, such as `A`.
    for (int i = 0; i < text.size(); ++i) {
        if (text.at(i).isUpper()) {
            QTest::ignoreMessage(
                QtWarningMsg,
                qPrintable(QString(
                        QLL("failed to find the name %1 (maybe %2 was meant).")
                    ).arg(text.at(i))
                        .arg(text.at(i).toLower())
                )
            );
        }
    }
    qExpect(compileConditionForTest(
        text,
        conditionNames(),
        &program,
        &error
    ))->toBeTruthy();
    qExpect(error)->toBeEmpty();
    qExpect(
        Config::Condition::resolve(program, holding.toSet(), &testContext)
            .toBool()
    )->toEqual(expected);
}

void tst_ConfigParser::testCondition_shouldRejectBadText_data()
{
    QTest::addColumn<QString >("text");
    QTest::addColumn<QString >("error");
    QTest::newRow("empty") << QString()
        << QString(QLL("a name is missing at the end"));
    QTest::newRow("trailing sign")
        << QString(QLL("a |")) << QString(QLL("a name is missing at the end"));
    QTest::newRow("leading sign") << QString(QLL("& a"))
        << QString(QLL("a name is missing before &"));
    QTest::newRow("two names") << QString(QLL("a b"))
        << QString(QLL("a sign is missing before b"));
    QTest::newRow("unclosed parenthesis") << QString(QLL("(a"))
        << QString(QLL("a ) is missing"));
    QTest::newRow("unopened parenthesis") << QString(QLL("a)"))
        << QString(QLL("a ( is missing"));
    QTest::newRow("empty parentheses")
        << QString(QLL("()")) << QString(QLL("a name is missing before )"));
    QTest::newRow("unknown name") << QString(QLL("a | d"))
        << QString(QLL("unknown name d"));
    QTest::newRow("unknown sign") << QString(QLL("a ^ b"))
        << QString(QLL("unknown sign ^"));
}

void tst_ConfigParser::testCondition_shouldRejectBadText()
{
    QFETCH(QString, text);
    QFETCH(QString, error);
    QStringList program;
    QString message;
    qExpect(compileConditionForTest(
        text,
        conditionNames(),
        &program,
        &message
    ))->toBeFalsy();
    qExpect(message)->toEqual(error);
    const Config::Evaluator::CompileContext empty;
    qExpect(Config::Condition(conditionNames()).match(text, &empty).isValid)
        ->toBeFalsy();
}

/// Takes a name of another case, which the tool that reads the setting
/// reports as its mode says, and keeps its spelling for that report.
void tst_ConfigParser::testCondition_shouldKeepSpellingAndSpaceSigns()
{
    const Config::Condition condition(conditionNames());
    const Config::Evaluator::CompileContext empty;
    const Config::Match matched = condition.match(
        QString(QLL("A|( b  &C )")),
        &empty
    );
    qExpect(matched.isValid)->toBeTruthy();
    qExpect(matched.result)->toEqual(QString(QLL("A | (b & C)")));
    qExpect(condition.describe())
        ->toEqual(QString(QLL("a condition of a, b, c, joined by | and &")));
}

void tst_ConfigParser::testCondition_shouldRejectBadPercent_data()
{
    QTest::addColumn<QString >("text");
    QTest::addColumn<QString >("error");
    QTest::newRow("past 100%") << QString(QLL("1 > 101%"))
        << QString(QLL("101% is not from 0% to 100%"));
    QTest::newRow("a number without %") << QString(QLL("40"))
        << QString(QLL("unknown name 40"));
    QTest::newRow("two percents") << QString(QLL("1 > 40% 30%"))
        << QString(QLL("a sign is missing before 30%"));
}

void tst_ConfigParser::testCondition_shouldRejectBadPercent()
{
    QFETCH(QString, text);
    QFETCH(QString, error);
    // A key that takes percents checks them when it reads the value.
    const Config::Condition condition(conditionNames(), true);
    const Config::Evaluator::CompileContext empty;
    const Config::Match matched = condition.match(text, &empty);
    qExpect(matched.isValid)->toBeFalsy();
    qExpect(matched.error)->toEqual(error);
}

/// Takes a percent only beside a comparison or math, since alone it is a
/// share of 1 that always holds: it fails to compile there, while math
/// reads it as that share, as in `100 * 40%`, which gives 40, also as an
/// operand of `|` beside a name that does not hold.
void tst_ConfigParser::testCondition_shouldTakeNoPercentAlone()
{
    const Config::Evaluator::Context testContext(false);
    QVariant testResolvedValue;
    QStringList program;
    QString error;
    qExpect(compileConditionForTest(
        QString(QLL("a | 40%")),
        conditionNames(),
        &program,
        &error))->toBeFalsy();
    qExpect(error)->toEqual(QString(QLL(
        "40% alone is no condition; compare it with a value, as in x > 40%"
    )));
    qExpect(compileConditionForTest(
        QString(QLL("a | 100 * 40% == 40")),
        conditionNames(),
        &program,
        &error))->toBeTruthy();
    const QSet<QString > holding = QSet<QString >() << QString(QLL("b"));
    bool resolved = false;
    testResolvedValue = Config::Condition::resolve(
        program,
        holding,
        &testContext
    );
    resolved = testContext.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(resolved && testResolvedValue.toBool())
        ->toBeTruthy();
    qExpect(resolved)->toBeTruthy();

    const Config::Condition condition(conditionNames(), true);
    const Config::Evaluator::CompileContext empty;
    const Config::Match matched = condition.match(
        QString(QLL("(1>40%&A) | b")),
        &empty
    );
    qExpect(matched.isValid)->toBeTruthy();
    qExpect(matched.result)->toEqual(QString(QLL("(1>40% & A) | b")));
}

class TestChoiceContext : public Config::Evaluator::Context
{
    typedef Config::Evaluator::Context super;
public:

    inline TestChoiceContext(
            const QStringList & names, const QStringList & values)
        : super(false), m_names(names), m_values(values) {}
    inline QStringList onNames() const Q_DECL_OVERRIDE_IL { return m_names; }
    inline QStringList onEnumKeys() const Q_DECL_OVERRIDE_IL
    { return m_values.isEmpty() ? super::anyEnumKeys() : m_values; }
private:
    QStringList m_names;
    QStringList m_values;
};

/// Answers the names that pushTestObjects() adds, the way a tool's
/// own context answers them at the place where it evaluates a condition:
/// `argCount()` gives 7 for the third argument two calls up, `spaceRemaining`
/// gives `space` (in percents) once it is set, as a share of 1, the way a
/// percent reads, and each call of it counts in `spaceCalls`.
class TestArgumentContext : public Config::Evaluator::Context
{
    typedef Config::Evaluator::Context super;
public:

    inline TestArgumentContext()
        : count(-1), space(-1), spaceCalls(0)
    {
    }

    inline qreal argumentCount(int depth, int argument) const
    { return depth == -2 && argument == 3 ? 7 : -1; }
    inline QStringList onEnumKeys() const Q_DECL_OVERRIDE_IL { return choiceValues; }
    inline void setChoiceValues(const QStringList & values)
    { choiceValues = values; m_isOnEnumKeysCalled = false; }

    QStringList choiceValues;
    qreal count;
    qreal space;
    mutable int spaceCalls;
};

/// Offers the names of TestArgumentContext to the conditions of a test:
/// `value` gives `TestArgumentContext::count` (none while it is unset),
/// `argCount()` and `spaceRemaining` answer as TestArgumentContext says.
class TestArgumentObject : public Config::Object
{
    Q_OBJECT
    typedef Config::Object super;
    Q_PROPERTY(QVariant value READ value)
    Q_PROPERTY(QVariant spaceRemaining READ spaceRemaining)
public:

    inline const TestArgumentContext *test() const
    { return static_cast<const TestArgumentContext * >(this->context()); }

    inline QVariant value() const
    { return test()->count >= 0 ? QVariant(test()->count) : QVariant(); }

    inline QVariant spaceRemaining() const
    {
        ++test()->spaceCalls;
        return test()->space >= 0 ? QVariant(test()->space / 100) : QVariant();
    }

    /// Stands for a method that is invokable, yet no public slot; hence no
    /// expression may call it.
    Q_INVOKABLE inline void invokableOnly() {}

public slots:

    inline qreal argCount(int depth, int argument = 0)
    { return test()->argumentCount(depth, argument); }

    inline bool named(const QString & text) const
    { return text == QLL("a b"); }

signals:
    /// Stands for a signal, which no expression may call.
    void changed();
};

/// Hands out a Config::ArrayObj of two items in each way a member may: from
/// a slot whose return type Qt does not know (`items()`), from a property,
/// whose type moc registers (`list`), and as an address that names no
/// object (`stray()`).
class TestHolderObject : public Config::Object
{
    Q_OBJECT
    typedef Config::Object super;
    Q_PROPERTY(Config::ArrayObj *list READ list)
public:

    inline TestHolderObject()
        : m_items(QStringList() << QString(QLL("first"))
                  << QString(QLL("second")), this)
        , m_stray(0)
    {
    }

    inline Config::ArrayObj *list() const
    { return const_cast<Config::ArrayObj * >(&m_items); }

public slots:

    inline Config::ArrayObj *items() const { return this->list(); }

    inline Config::ArrayObj *stray() const
    {
        return reinterpret_cast<Config::ArrayObj * >(
            const_cast<int * >(&m_stray)
        );
    }

private:
    Config::ArrayObj m_items;
    int m_stray;
};

/// Offers three dynamic properties: `stored`, which answers the value
/// `QObject::setProperty()` stored (4), `placed`, which `dynamicValue()`
/// answers in place of its stored value (9), and `share`, a percent (40%).
class TestDynamicObject : public Config::Object
{
    Q_OBJECT
    typedef Config::Object super;
public:

    inline explicit TestDynamicObject(QObject *parent = Q_NULLPTR)
        : super(parent)
    {
        this->setProperty("stored", 4);
        this->setProperty("placed", 0);
        this->setProperty("share", QString(QLL("40%")));
    }

    inline QVariant dynamicValue(
            const QByteArray & name) const Q_DECL_OVERRIDE_IL
    {
        return name == "placed" ? QVariant(9) : super::dynamicValue(name);
    }
};

/// Hands out a TestDynamicObject through the property `settings`.
class TestSettingsHolderObject : public Config::Object
{
    Q_OBJECT
    typedef Config::Object super;
    Q_PROPERTY(QObject *settings READ settings)
public:

    inline TestSettingsHolderObject()
        : m_settings(new TestDynamicObject(this))
    {
    }

    inline QObject *settings() const { return m_settings; }

private:
    TestDynamicObject *m_settings;
};

/// Gives 7 for `globalMark`, a name no other object of the tests offers.
class TestGlobalObject : public Config::Object
{
    Q_OBJECT
    typedef Config::Object super;
    Q_PROPERTY(int globalMark READ globalMark)
public:

    inline int globalMark() const { return 7; }
};

/// Adds a TestGlobalObject to the global scope @a scope.
static void addTestGlobalObject(Config::Scopes::Scope *scope)
{
    scope->add(new TestGlobalObject);
}

/// Gives 1 for `value`, for a scope that hides the test's own `value`.
class TestOneObject : public Config::Object
{
    Q_OBJECT
    typedef Config::Object super;
    Q_PROPERTY(int value READ value)
public:

    inline int value() const { return 1; }
};

/// Pushes a scope of Config::Scopes with a TestArgumentObject, whose names
/// hold for as long as the test keeps the scope.
static QSharedPointer<Config::Scopes::Scope > pushTestObjects()
{
    const QSharedPointer<Config::Scopes::Scope > scope = Config::Scopes::push();
    scope->add(new TestArgumentObject);
    return scope;
}

/// Compares the share a place uses (1 less `spaceRemaining`) with a
/// percent, which is that share of 1, alone or beside names: past the
/// percent only, as in C.
void tst_ConfigParser::testCondition_shouldComparePercents_data()
{
    QTest::addColumn<QString >("text");
    QTest::addColumn<QStringList >("holding");
    QTest::addColumn<qreal >("used");
    QTest::addColumn<bool >("expected");
    const QString a = QString(QLL("a"));
    const QString used = QString(QLL("1 - spaceRemaining > %1"));
    QTest::newRow("past the percent") << used.arg(QLL("40%")) << QStringList()
        << qreal(52.5) << true;
    QTest::newRow("at the percent") << used.arg(QLL("40%")) << QStringList()
        << qreal(40) << false;
    QTest::newRow("below the percent") << used.arg(QLL("40%")) << QStringList()
        << qreal(10) << false;
    const QString both = QString(QLL("(%1 & a) | (%2 & b)")).arg(
        used.arg(QLL("40%")),
        used.arg(QLL("30%"))
    );
    QTest::newRow("a percent with a name") << both << (QStringList() << a)
        << qreal(45) << true;
    QTest::newRow("a percent with a name, the other one") << both
        << (QStringList() << a) << qreal(35) << false;
    QTest::newRow("a name alone") << a << (QStringList() << a) << qreal(0)
        << true;
    QTest::newRow("no percent") << used.arg(QLL("0%")) << QStringList()
        << qreal(0) << false;
    QTest::newRow("every percent") << used.arg(QLL("100%")) << QStringList()
        << qreal(100) << false;
}

void tst_ConfigParser::testCondition_shouldComparePercents()
{
    QVariant testResolvedValue;
    QFETCH(QString, text);
    QFETCH(QStringList, holding);
    QFETCH(qreal, used);
    QFETCH(bool, expected);
    const QSharedPointer<Config::Scopes::Scope > scope = pushTestObjects();
    QStringList program;
    QString error;
    QVERIFY2(compileConditionForTest(
        text,
        conditionNames(),
        &program,
        &error), qPrintable(error));
    TestArgumentContext context;
    context.space = 100 - used;
    bool ok = false;
    testResolvedValue = Config::Condition::resolve(
        program,
        holding.toSet(),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(ok && testResolvedValue.toBool())->toEqual(expected);
    qExpect(ok)->toBeTruthy();
}

void tst_ConfigParser::testCondition_shouldEvaluateExpressions()
{
    QVariant testResolvedValue;
    const QSharedPointer<Config::Scopes::Scope > scope = pushTestObjects();
    const QStringList names = QStringList() << QString(QLL("is-signature"));
    QStringList program;
    QString error;
    const QString expression = QString(QLL(
        "argCount(-2, 3) - 1 == value && (space_remaining <= 18.75% || is_signature)"
    ));
    QVERIFY2(compileConditionForTest(
        expression,
        names,
        &program,
        &error), qPrintable(error));
    TestArgumentContext context;
    context.count = 6;
    context.space = 18.75;
    bool ok = false;
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    QVERIFY(ok && testResolvedValue.toBool());
    QVERIFY(ok);
    context.space = 19;
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    QVERIFY( ! (ok && testResolvedValue.toBool()));
    QVERIFY(ok);
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >() << QString(QLL("is-signature")),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    QVERIFY(ok && testResolvedValue.toBool());
    QVERIFY( ! compileConditionForTest(
        QString(QLL("space-remaining < 20%")), names, &program, &error));
    QVERIFY(compileConditionForTest(
        QString(QLL("is-signature-1 == 0")), names, &program, &error));
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >() << QString(QLL("is-signature")),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    QVERIFY(ok && testResolvedValue.toBool());
    QVERIFY( ! compileConditionForTest(
        QString(QLL("odd-name")),
        names + (QStringList() << QString(QLL("odd-name"))),
        &program, &error));
}

/// Calls an object's member only when its term runs, with the context that
/// the caller of the condition passes.
void tst_ConfigParser::testCondition_shouldCallObjectMembers()
{
    const Config::Evaluator::Context testContext(false);
    QVariant testResolvedValue;
    const QSharedPointer<Config::Scopes::Scope > scope = pushTestObjects();
    const QStringList names = QStringList() << QString(QLL("is-signature"));
    QStringList program;
    QString error;
    QVERIFY2(compileConditionForTest(
        QString(QLL("is-signature && space_remaining() >= 40%")),
        names,
        &program,
        &error), qPrintable(error));
    TestArgumentContext context;
    context.space = 50;
    bool ok = false;
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(ok && testResolvedValue.toBool())->toBeFalsy();
    qExpect(ok)->toBeTruthy();
    qExpect(context.spaceCalls)->toEqual(0);
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >() << QString(QLL("is-signature")),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(ok && testResolvedValue.toBool())->toBeTruthy();
    qExpect(context.spaceCalls)->toEqual(1);

    QVERIFY2(compileConditionForTest(
        QString(QLL("is-signature && space_remaining() >= 40%")),
        names,
        &program,
        &error), qPrintable(error));

    // A call the place cannot answer misses a value.
    context.space = -1;
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >() << QString(QLL("is-signature")),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(ok && testResolvedValue.toBool())->toBeFalsy();
    qExpect(ok)->toBeFalsy();

    // A call without a context misses a value as well.
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >() << QString(QLL("is-signature")),
        &testContext
    );
    ok = testContext.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(ok && testResolvedValue.toBool())->toBeFalsy();
    qExpect(ok)->toBeFalsy();

    // A call takes as many arguments as its registration allows.
    qExpect(compileConditionForTest(
        QString(QLL("argCount() > 1")), names, &program, &error))->toBeFalsy();
    qExpect(compileConditionForTest(
        QString(QLL("argCount(1, 2, 3) > 1")), names, &program, &error))->toBeFalsy();
    qExpect(compileConditionForTest(
        QString(QLL("spaceRemaining(1) > 1")), names, &program, &error))->toBeFalsy();
}

/// Picks a number by a C-style choice `<condition> ? <then> : <else>`, which
/// nests to the right and needs no `;`, and runs only the value it picks.
void tst_ConfigParser::testCondition_shouldChooseNumbers()
{
    const QSharedPointer<Config::Scopes::Scope > scope = pushTestObjects();
    const QStringList names = QStringList() << QString(QLL("is-header"))
        << QString(QLL("is-signature"));
    QStringList program;
    QString error;
    QVERIFY2(compileConditionForTest(
        QString(QLL("is-header ? 2 : is-signature ? 3 : spaceRemaining * 100 + 1")),
        names,
        &program,
        &error), qPrintable(error));
    TestArgumentContext context;
    context.space = 40;
    qreal result = 0;
    qExpect(Config::Condition::value(
        program,
        QSet<QString >() << QString(QLL("is-header")),
        &context,
        &result
    ))->toBeTruthy();
    qExpect(result)->toEqual(qreal(2));
    qExpect(Config::Condition::value(
        program,
        QSet<QString >() << QString(QLL("is-signature")),
        &context,
        &result
    ))->toBeTruthy();
    qExpect(result)->toEqual(qreal(3));
    qExpect(context.spaceCalls)->toEqual(0);
    qExpect(Config::Condition::value(
        program,
        QSet<QString >(),
        &context,
        &result
    ))->toBeTruthy();
    qExpect(result)->toEqual(qreal(41));
    qExpect(context.spaceCalls)->toEqual(1);

    // A choice inside parentheses, and around a condition with `&&`.
    QVERIFY2(compileConditionForTest(
        QString(QLL("(is-header && argCount(-2, 3) == 7 ? 4 : 1) * 2")),
        names,
        &program,
        &error), qPrintable(error));
    qExpect(Config::Condition::value(
        program,
        QSet<QString >() << QString(QLL("is-header")),
        &context,
        &result
    ))->toBeTruthy();
    qExpect(result)->toEqual(qreal(8));

    // A condition that holds gives 1, and one that does not gives 0.
    QVERIFY(compileConditionForTest(
        QString(QLL("is-header")), names, &program, &error));
    qExpect(Config::Condition::value(
        program,
        QSet<QString >(),
        &context,
        &result
    ))->toBeTruthy();
    qExpect(result)->toEqual(qreal(0));

    // A choice misses neither of its values, nor its `:`.
    qExpect(compileConditionForTest(
        QString(QLL("is-header ? 2")), names, &program, &error))->toBeFalsy();
    qExpect(compileConditionForTest(
        QString(QLL("is-header ? : 1")), names, &program, &error))->toBeFalsy();
}

/// Finds a name in the newest scope whose objects offer it, forgets a
/// scope's objects once its last pointer goes, and warns through popUntil()
/// about a scope that something still holds.
void tst_ConfigParser::testScopes_shouldStackAndUnregister()
{
    const QStringList names;
    QStringList program;
    QString error;
    const int depth = Config::Scopes::count();
    qExpect(compileConditionForTest(
        QString(QLL("value > 0")), names, &program, &error))->toBeFalsy();

    TestArgumentContext context;
    context.count = 5;
    QSharedPointer<Config::Scopes::Scope > outer = pushTestObjects();
    qExpect(Config::Scopes::count())->toEqual(depth + 1);
    QVERIFY2(compileConditionForTest(
        QString(QLL("value")), names, &program, &error), qPrintable(error));
    qreal result = 0;
    qExpect(Config::Condition::value(
        program, QSet<QString >(), &context, &result
    ))->toBeTruthy();
    qExpect(result)->toEqual(qreal(5));

    // A newer scope hides the older one's `value` while it lives.
    {
        const QSharedPointer<Config::Scopes::Scope > inner =
            Config::Scopes::push();
        inner->add(new TestOneObject);
        qExpect(Config::Condition::value(
            program, QSet<QString >(), &context, &result
        ))->toBeTruthy();
        qExpect(result)->toEqual(qreal(1));
    }
    qExpect(Config::Condition::value(
        program, QSet<QString >(), &context, &result
    ))->toBeTruthy();
    qExpect(result)->toEqual(qreal(5));

    // The scope still referenced is only warned about, and keeps working.
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
        QString(QLL("^Config::Scopes: scope %1 is still referenced$")).arg(
            depth + 1
        )
    ));
    Config::Scopes::popUntil(depth);
    qExpect(Config::Condition::value(
        program, QSet<QString >(), &context, &result
    ))->toBeTruthy();

    // Once its last pointer goes, its objects go too.
    outer.clear();
    Config::Scopes::popUntil(depth);
    qExpect(Config::Scopes::count())->toEqual(depth);
    qExpect(Config::Condition::value(
        program, QSet<QString >(), &context, &result
    ))->toBeFalsy();
}

/// Offers to expressions only the public slots and the properties that a
/// subclass of Config::Object declares: no member of QObject itself (such
/// as `objectName` or `deleteLater()`), no signal, and no other method that
/// is merely invokable.
void tst_ConfigParser::testScopes_shouldOfferOnlyOwnSlotsAndProperties()
{
    const QSharedPointer<Config::Scopes::Scope > scope = pushTestObjects();
    const Config::Scopes::Member argCount =
        Config::Scopes::find(QString(QLL("argCount")));
    qExpect(argCount.isNull())->toBeFalsy();
    qExpect(argCount.isProperty)->toBeFalsy();
    qExpect(argCount.minimumArguments)->toEqual(1);
    qExpect(argCount.maximumArguments)->toEqual(2);
    qExpect(Config::Scopes::find(QString(QLL("value"))).isProperty)
        ->toBeTruthy();

    const QStringList hidden = QStringList() << QString(QLL("objectName"))
        << QString(QLL("deleteLater")) << QString(QLL("destroyed"))
        << QString(QLL("changed")) << QString(QLL("invokableOnly"));
    const QStringList names = Config::Scopes::names();
    for (int i = 0; i < hidden.size(); ++i) {
        qExpect(Config::Scopes::find(hidden.at(i)).isNull())->toBeTruthy();
        qExpect(names.contains(hidden.at(i)))->toBeFalsy();
    }

    // Reading or calling them directly fails as well.
    TestArgumentObject object;
    bool invoked = false;
    Config::Scopes::invoke(
        &object,
        QString(QLL("objectName")),
        QVariantList(),
        &invoked
    );
    qExpect(invoked)->toBeFalsy();
    Config::Scopes::invoke(
        &object,
        QString(QLL("deleteLater")),
        QVariantList(),
        &invoked
    );
    qExpect(invoked)->toBeFalsy();
    Config::Scopes::invoke(
        &object,
        QString(QLL("changed")),
        QVariantList(),
        &invoked
    );
    qExpect(invoked)->toBeFalsy();
}

/// Gives expressions the items of a list through `size`, `at()` and
/// `join()`, with no value for an index past the items.
void tst_ConfigParser::testArrayObj_shouldOfferItems()
{
    Config::ArrayObj array(QStringList() << QString(QLL("first"))
                           << QString(QLL("second")));
    QVariant result;
    bool invoked = false;
    result = Config::Scopes::invoke(
        &array,
        QString(QLL("size")),
        QVariantList(),
        &invoked
    );
    qExpect(invoked)->toBeTruthy();
    qExpect(result.toInt())->toEqual(2);
    result = Config::Scopes::invoke(
        &array, QString(QLL("join")),
        QVariantList() << QString(QLL(", ")), &invoked
    );
    qExpect(invoked)->toBeTruthy();
    qExpect(result.toString())->toEqual(QString(QLL("first, second")));
    result = Config::Scopes::invoke(
        &array,
        QString(QLL("at")),
        QVariantList() << 1,
        &invoked
    );
    qExpect(invoked)->toBeTruthy();
    qExpect(result.toString())->toEqual(QString(QLL("second")));
    result = Config::Scopes::invoke(
        &array,
        QString(QLL("at")),
        QVariantList() << 2,
        &invoked
    );
    qExpect(invoked)->toBeTruthy();
    qExpect(result.isValid())->toBeFalsy();
}

/// Leads an expression on to the Config::Object that a member answers,
/// whether Qt knows the member's type or not, and never to an address that
/// names no object; a condition takes no object as a number.
void tst_ConfigParser::testTypes_shouldReachReturnedObjects()
{
    const QSharedPointer<Config::Scopes::Scope > scope =
        Config::Scopes::push();
    scope->add(new TestHolderObject);
    const QStringList names = QStringList()
        << QString(QLL("items")) << QString(QLL("list"));
    for (int i = 0; i < names.size(); ++i) {
        const QVariant answer = Config::Scopes::resolve(
            Config::Scopes::find(names.at(i)), Q_NULLPTR, QVariantList()
        );
        qExpect(answer.isValid())->toBeTruthy();
        Config::Object *array = Config::Types::object(answer);
        qExpect(array)->Not->toBeNull();
        bool invoked = false;
        const QVariant joined = Config::Scopes::invoke(
            array, QString(QLL("join")),
            QVariantList() << QString(QLL("+")), &invoked
        );
        qExpect(invoked)->toBeTruthy();
        qExpect(joined.toString())->toEqual(QString(QLL("first+second")));
    }

    // An address that names no `Config::Object` gives no answer.
    const QVariant stray = Config::Scopes::resolve(
        Config::Scopes::find(QString(QLL("stray"))), Q_NULLPTR,
        QVariantList()
    );
    qExpect(stray.isValid())->toBeFalsy();

    // A condition takes no object as a number.
    QStringList program;
    QString error;
    QVERIFY2(compileConditionForTest(
        QString(QLL("items > 0")), QStringList(), &program, &error), qPrintable(error));
    TestArgumentContext context;
    qreal result = 0;
    qExpect(Config::Condition::value(
        program, QSet<QString >(), &context, &result
    ))->toBeFalsy();
}

/// Offers the dynamic properties of an object as names, through
/// Config::Object::dynamicValue(), and leads a condition on with `.` to a
/// member of the object a name answers; a text such as `40%` answers a
/// percent, and a member it lacks fails to compile.
void tst_ConfigParser::testScopes_shouldOfferDynamicPropertiesAndPaths()
{
    const QSharedPointer<Config::Scopes::Scope > scope =
        Config::Scopes::push();
    scope->add(new TestDynamicObject);
    scope->add(new TestSettingsHolderObject);
    qExpect(Config::Scopes::find(QString(QLL("stored"))).isNull())->toBeFalsy();
    qExpect(Config::Scopes::names().contains(QString(QLL("placed"))))
        ->toBeTruthy();

    // Reads both properties, directly and through `settings`.
    TestArgumentContext context;
    const QStringList texts = QStringList()
        << QString(QLL("stored + placed"))
        << QString(QLL("settings.stored + settings.placed"));
    for (int i = 0; i < texts.size(); ++i) {
        QStringList program;
        QString error;
        QVERIFY2(compileConditionForTest(
            texts.at(i), QStringList(), &program, &error), qPrintable(error));
        qreal result = 0;
        qExpect(Config::Condition::value(
            program, QSet<QString >(), &context, &result
        ))->toBeTruthy();
        QCOMPARE(result, qreal(13));
    }

    // Keeps a percent a percent through math: the share used past
    // `share * 0.875`, 35%, holds.
    scope->add(new TestArgumentObject);
    QStringList program;
    QString error;
    QVERIFY2(compileConditionForTest(
        QString(QLL("1 - space_remaining > share * 0.875")), QStringList(),
        &program, &error), qPrintable(error));
    context.space = 64;
    qExpect(
        Config::Condition::resolve(program, QSet<QString >(), &context).toBool()
    )->toBeTruthy();
    context.space = 66;
    qExpect(
        Config::Condition::resolve(program, QSet<QString >(), &context).toBool()
    )->toBeFalsy();

    // A member the object lacks fails to compile.
    qExpect(compileConditionForTest(
        QString(QLL("settings.missing > 1")), QStringList(), &program,
        &error))->toBeFalsy();
}

/// Keeps a part in double quotes inside a value as written, quotes included,
/// as the reader of the value decodes it, while a value all in quotes loses
/// them, and the `;` after a value still starts a comment.
void tst_ConfigParser::testParser_shouldKeepQuotedPartsOfValues()
{
    QSharedPointer<Config::Schema > schema =
        QSharedPointer<Config::Schema >::create();
    schema->setNames(QStringList() << QString(QLL("ready")));
    Config::Section section(QString(QLL("Test")));
    section.addKey(
        QString(QLL("pick")),
        Config::Matchers() << Config::Choice::create(),
        QString()
    );
    section.addKey(QString(QLL("word")), QStringList() << QString(QLL("x y")),
                   QString());
    schema->addSection(section);
    Config::Parser parser(schema);
    QString error;
    QVERIFY2(parser.readData(
        "[Test]\npick = ready ? \"yes\" : \"no\" ; a note\nword = \"x y\"\n",
        QLL("inline"), &error
    ), qPrintable(error));
    QCOMPARE(parser.code(QString(QLL("test.pick"))), QString(QLL("no")));
    QCOMPARE(parser.code(QString(QLL("test.word"))), QString(QLL("x y")));
}

/// Lists math on the answers of members: a sum and a difference of two
/// properties, a difference with a number, and a quotient.
void tst_ConfigParser::testCondition_shouldDoMathOnMemberAnswers_data()
{
    QTest::addColumn<QString >("text");
    QTest::addColumn<qreal >("expected");
    QTest::newRow("subtracts from a property")
        << QString(QLL("stored - 1"))
        << qreal(3);
    QTest::newRow("subtracts a property")
        << QString(QLL("placed - stored"))
        << qreal(5);
    QTest::newRow("divides a property")
        << QString(QLL("stored / 2"))
        << qreal(2);
    QTest::newRow("divides by a property")
        << QString(QLL("placed / stored"))
        << qreal(2.25);
}

/// Computes each row's math on the answers of a TestDynamicObject's
/// properties (`stored` is 4, `placed` is 9).
void tst_ConfigParser::testCondition_shouldDoMathOnMemberAnswers()
{
    QFETCH(QString, text);
    QFETCH(qreal, expected);
    const QSharedPointer<Config::Scopes::Scope > scope =
        Config::Scopes::push();
    scope->add(new TestDynamicObject);
    QStringList program;
    QString error;
    QVERIFY2(compileConditionForTest(
        text, QStringList(), &program, &error), qPrintable(error));
    TestArgumentContext context;
    qreal result = 0;
    QVERIFY(Config::Condition::value(
        program, QSet<QString >(), &context, &result
    ));
    QCOMPARE(result, expected);
}

/// Takes a bare name that nothing defines as the text of a choice without
/// words, and explains a sign after such a name, which needs quotes.
void tst_ConfigParser::testChoice_shouldTakeUndefinedNamesAsText()
{
    const QStringList names = QStringList() << QString(QLL("ready"));
    const Config::Choice choice;
    QString result;
    QString error;
    const TestChoiceContext context(names, QStringList());
    result = Config::Choice::resolve(
        QString(QLL("true ? Q_DECL_OVERRIDE_IL : override")), &context
    ).toString();
    QVERIFY2(context.lastResolvePassed(), qPrintable(context.lastError()));
    QCOMPARE(result, QString(QLL("Q_DECL_OVERRIDE_IL")));
    QVERIFY( ! choice.match(
        QString(QLL("true ? ready : other")),
        &context
    ).isValid);
    QVERIFY(choice.match(
        QString(QLL("true ? \"win32-1\" : other")),
        &context
    ).isValid);
    QVERIFY( ! choice.match(
        QString(QLL("true ? win32-1 : other")),
        &context
    ).isValid);
    QCOMPARE(choice.explain(QString(QLL("true ? win32-1 : other")), &context),
             QString(QLL("can't subtract `1` since `win32` is undefined.")));

    // Rejects condition predicate names in bare choice branches and reports
    // the choice compile explanation in the setting's error.
    QSharedPointer<Config::Schema > schema =
        QSharedPointer<Config::Schema >::create();
    schema->setNames(names);
    Config::Section section(QString(QLL("Test")));
    section.addKey(
        QString(QLL("pick")),
        Config::Matchers() << Config::Choice::create(),
        QString()
    );
    schema->addSection(section);
    Config::Parser parser(schema);
    QVERIFY( ! parser.readData(
        "[Test]\npick = true ? ready : other\n", QLL("inline"), &error
    ));
    QVERIFY( ! parser.readData(
        "[Test]\npick = true ? win32-1 : other\n", QLL("inline"), &error
    ));
    QVERIFY2(error.endsWith(QString(QLL(
        "; can't subtract `1` since `win32` is undefined."
    ))), qPrintable(error));
}

/// Skips the right term once the left one decides, for `&` and `|` as for
/// `&&` and `||`; hence a right term without an answer (`value` has none
/// while TestArgumentContext::count is unset) leaves the result alone.
void tst_ConfigParser::testCondition_shouldSkipRightTermOfAndOr()
{
    const QSharedPointer<Config::Scopes::Scope > scope =
        Config::Scopes::push();
    scope->add(new TestArgumentObject);
    TestArgumentContext context;
    const QStringList texts = QStringList()
        << QString(QLL("false & value == 1"))
        << QString(QLL("false && value == 1"))
        << QString(QLL("true | value == 1"))
        << QString(QLL("true || value == 1"));
    for (int i = 0; i < texts.size(); ++i) {
        QStringList program;
        QString error;
        QVERIFY2(compileConditionForTest(
            texts.at(i), QStringList(), &program, &error), qPrintable(error));
        qreal result = -1;
        QVERIFY2(Config::Condition::value(
            program, QSet<QString >(), &context, &result
        ), qPrintable(texts.at(i)));
        QCOMPARE(result, qreal(i < 2 ? 0 : 1));
    }
}

/// Keeps a `::` name whole in either branch of a choice.
void tst_ConfigParser::testChoice_shouldKeepScopedNamesWhole()
{
    const QStringList noNames;
    const Config::Choice choice;
    const TestChoiceContext context(noNames, noNames);
    QVERIFY(choice.match(
        QString(QLL("true ? Foo::bar : other")),
        &context
    ).isValid);
    QString result;
    result = Config::Choice::resolve(
        QString(QLL("true ? Foo::bar : other")), &context
    ).toString();
    QVERIFY2(context.lastResolvePassed(), qPrintable(context.lastError()));
    QCOMPARE(result, QString(QLL("Foo::bar")));
    result = Config::Choice::resolve(
        QString(QLL("false ? other : ::Foo::bar")), &context
    ).toString();
    QVERIFY2(context.lastResolvePassed(), qPrintable(context.lastError()));
    QCOMPARE(result, QString(QLL("::Foo::bar")));
}

/// Reads comments and the lines around them as `.ini` files take them: a
/// `#` comment that ends in `\` leaves the next line alone, a `;` after the
/// value of an open key starts a comment, and a line without a `=` fails.
void tst_ConfigParser::testReadData_shouldHandleCommentsAndBadLines()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    QVERIFY2(parser.readData(
        "[Types]\n# a path such as C:\\\nrefSuffix = keep-as-is\n",
        QLL("inline"), &error
    ), qPrintable(error));
    QCOMPARE(parser.code(QString(QLL("types.refSuffix"))),
             QString(QLL("keep-as-is")));
    QVERIFY( ! parser.readData("[Layout]\nwidth 100\n", QLL("inline"), &error));
    QCOMPARE(
        error,
        QString(QLL("inline: not a <key> = <value> line: width 100"))
    );
    QVERIFY( ! parser.readData("[Layout]\n= 100\n", QLL("inline"), &error));

    Config::Parser open(openSchema());
    QVERIFY2(open.readData(
        "[Replace.types]\nQFoo = ::QBar ; renamed\n", QLL("inline"), &error
    ), qPrintable(error));
    QCOMPARE(open.openEntries(QString(QLL("replace.types"))).last().second,
             QString(QLL("::QBar")));
}

/// Reads a group of lines that opens with a comment the way its first other
/// line asks: as `.ini` text, or as one assignment per line.
void tst_ConfigParser::testLayeredParser_shouldSkipLeadingComments()
{
    QString error;
    const Config::Parser base(tst_ConfigParser::schema());
    Config::LayeredParser ini(base);
    QVERIFY2(ini.addLines(
        Config::Lines() << "; widens the lines" << "[Layout]" << "width = 100",
        QLL("inline"), &error
    ), qPrintable(error));
    QCOMPARE(ini.code(QString(QLL("layout.width"))), QString(QLL("100")));
    Config::LayeredParser assignments(base);
    QVERIFY2(assignments.addLines(
        Config::Lines() << "# widens the lines" << "layout.width=100",
        QLL("inline"), &error
    ), qPrintable(error));
    QCOMPARE(
        assignments.code(QString(QLL("layout.width"))),
        QString(QLL("100"))
    );
}

/// Reads lines that end in a lone carriage return, or in a carriage return
/// and a line feed, as it reads lines that end in a line feed.
void tst_ConfigParser::testReadData_shouldTakeEveryLineEnding()
{
    QString error;
    Config::Parser lone(tst_ConfigParser::schema());
    QVERIFY2(lone.readData("[Layout]\rwidth = 100\r", QLL("inline"), &error),
             qPrintable(error));
    QCOMPARE(lone.code(QString(QLL("layout.width"))), QString(QLL("100")));
    Config::Parser pair(tst_ConfigParser::schema());
    QVERIFY2(pair.readData("[Layout]\r\nwidth = 100\r\n", QLL("inline"), &error),
             qPrintable(error));
    QCOMPARE(pair.code(QString(QLL("layout.width"))), QString(QLL("100")));
}

/// Says why a replacement by regular expression fails: what is wrong with
/// its pattern, or which group its replacement names.
void tst_ConfigParser::testReadData_shouldExplainBadRegExp()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    QVERIFY( ! parser.readData(
        "[Types]\nrefSuffix = regexp/(/x/\n",
        QLL("inline"),
        &error
    ));
    QVERIFY2(error.contains(QLL("the pattern `(` is no valid regular expression: ")),
             qPrintable(error));
    QVERIFY( ! parser.readData(
        "[Types]\nrefSuffix = regexp/a/\\\\2/\n",
        QLL("inline"),
        &error
    ));
    QVERIFY2(error.endsWith(QLL("the replacement `\\2` names a group that the pattern "
                                "does not have (it has 0).")), qPrintable(error));
}

/// Rejects a hexadecimal escape past U+10FFFF, however many digits it has,
/// and names what an escape with missing digits needs.
void tst_ConfigParser::testEscape_shouldNameBadDigits()
{
    QString decoded;
    QString error;
    QVERIFY( ! Config::Escape::decode(
        QString(QLL("\\x100000041")),
        &decoded,
        &error
    ));
    QCOMPARE(
        error,
        QString(QLL("\\x100000041: \\x100000041 is past U+10FFFF"))
    );
    QVERIFY( ! Config::Escape::decode(
        QString(QLL("\\x")),
        &decoded,
        &error
    ));
    QCOMPARE(error, QString(QLL("\\x: \\x needs hexadecimal digits")));
    QVERIFY( ! Config::Escape::decode(
        QString(QLL("\\u12")),
        &decoded,
        &error
    ));
    QCOMPARE(error, QString(QLL("\\u12: \\u needs 4 hexadecimal digits")));
}

/// Decodes an `.ini` escape past U+FFFF into its surrogate pair.
void tst_ConfigParser::testReadData_shouldDecodeEscapesPastFfff()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    QVERIFY2(parser.readData("[Types]\nrefSuffix = regexp/\\x1F600/x/\n",
                             QLL("inline"), &error), qPrintable(error));
    const uint grin = 0x1F600;
    QCOMPARE(parser.code(QString(QLL("types.refSuffix"))),
             QString(QLL("regexp/")) + QString::fromUcs4(&grin, 1)
                 + QString(QLL("/x/")));
}

/// Lists the levels below a root that ends in `/`, and a folder path's own
/// level.
void tst_ConfigParser::testLevelFolders_shouldTakeSlashRootsAndFolders()
{
    // Names the root of this platform, which a `/` alone does only elsewhere.
    const QString platformRoot = QDir::rootPath();
    QCOMPARE(Config::Scanner::levelFolders(
        platformRoot,
        QDir::cleanPath(platformRoot + QString(QLL("a/b/f.cpp")))
    ),
             QStringList() << platformRoot
                 << QDir::cleanPath(platformRoot + QString(QLL("a")))
                 << QDir::cleanPath(platformRoot + QString(QLL("a/b"))));
    QDir().mkpath(this->path(QString(QLL("a/b"))));
    const QString root = this->m_dir->path();
    QCOMPARE(Config::Scanner::levelFolders(
        root,
        this->path(QString(QLL("a/b")))
    ),
             QStringList() << root << this->path(QString(QLL("a")))
                 << this->path(QString(QLL("a/b"))));
}

/// Reads a key in UTF-8, and a `%` code only when each of its characters is
/// a hexadecimal digit.
void tst_ConfigParser::testReadData_shouldReadKeysAsUtf8()
{
    QString error;
    Config::Parser parser(openSchema());
    QVERIFY2(parser.readData(
        "[Replace.types]\nQ\xc3\xa4 = keep-as-is\nQ%-1 = keep-as-is\nQ%41 = keep-as-is\n",
        QLL("inline"), &error
    ), qPrintable(error));
    const QList<QPair<QString, QString > > entries =
        parser.openEntries(QString(QLL("replace.types")));
    QCOMPARE(entries.size(), 3);
    QCOMPARE(entries.at(0).first, QString::fromUtf8("Q\xc3\xa4"));
    QCOMPARE(entries.at(1).first, QString(QLL("Q%-1")));
    QCOMPARE(entries.at(2).first, QString(QLL("QA")));
}

/// Holds a condition with math to the rules of one without: its percents,
/// and an unknown name, which the error names.
void tst_ConfigParser::testCondition_shouldCheckMathLikePlainOnes()
{
    QStringList program;
    QString error;
    // A key checks the percents of a text it reads, after the text parses.
    const Config::Condition taking(conditionNames(), true);
    const Config::Evaluator::CompileContext empty;
    const Config::Match past = taking.match(
        QString(QLL("1 > 150% | b == 1")),
        &empty
    );
    QVERIFY( ! past.isValid);
    QCOMPARE(past.error, QString(QLL("150% is not from 0% to 100%")));
    const Config::Condition plain(conditionNames());
    const Config::Match refused = plain.match(
        QString(QLL("1 > 40% | b == 1")),
        &empty
    );
    QVERIFY( ! refused.isValid);
    QCOMPARE(refused.error,
             QString(QLL("the key takes no percent, as in 40%")));
    QVERIFY( ! compileConditionForTest(
        QString(QLL("nope < 2")),
        conditionNames(),
        &program,
        &error
    ));
    QCOMPARE(error, QString(QLL("unknown name nope")));

    // Takes a function's name inside another name as no call.
    const QSharedPointer<Config::Scopes::Scope > scope =
        Config::Scopes::push();
    scope->add(new Config::ArrayObj(QStringList() << QString(QLL("x"))));
    const Config::Condition scoped(
        conditionNames() + (QStringList() << QString(QLL("is-static"))),
        true
    );
    const Config::Match deep = scoped.match(
        QString(QLL("is-static & 1 > 140%")),
        &empty
    );
    QVERIFY( ! deep.isValid);
    QCOMPARE(deep.error, QString(QLL("140% is not from 0% to 100%")));
}

/// Parses a percent term in every condition, then lets the key take it or
/// not: a text that is no condition names that error first, whatever its
/// percents, and a key that takes no percent rejects one with or without
/// math, in or out of range.
void tst_ConfigParser::testCondition_shouldParsePercentsBeforeKeyChecks()
{
    QStringList program;
    QString error;
    QVERIFY( ! compileConditionForTest(
        QString(QLL("1 > 40% |")),
        conditionNames(),
        &program,
        &error
    ));
    QCOMPARE(error, QString(QLL("a name is missing at the end")));
    QVERIFY( ! compileConditionForTest(
        QString(QLL("40% + 1 <")),
        conditionNames(),
        &program,
        &error
    ));
    QCOMPARE(error, QString(QLL("a name is missing at the end")));
    // A key that takes no percent rejects one in or out of range, and one
    // beside math, when it reads the value.
    const Config::Condition plain(conditionNames());
    const Config::Evaluator::CompileContext empty;
    const Config::Match past = plain.match(
        QString(QLL("1 > 101% | a")),
        &empty
    );
    QVERIFY( ! past.isValid);
    QCOMPARE(past.error, QString(QLL("the key takes no percent, as in 101%")));
    const Config::Match math = plain.match(
        QString(QLL("a | 2 * 10% < 1")),
        &empty
    );
    QVERIFY( ! math.isValid);
    QCOMPARE(math.error, QString(QLL("the key takes no percent, as in 10%")));
    const Config::Condition taking(conditionNames(), true);
    QVERIFY(taking.match(QString(QLL("a | 2 * 10% < 1")), &empty).isValid);
}

/// Reads only digits as a number, hence a word that `QString::toDouble()`
/// takes too, such as `inf` or `nan`, is a name, which must be known.
void tst_ConfigParser::testCondition_shouldReadWordsAsNames()
{
    QStringList program;
    QString error;
    QVERIFY( ! compileConditionForTest(
        QString(QLL("inf > 1")),
        conditionNames(),
        &program,
        &error
    ));
    QCOMPARE(error, QString(QLL("unknown name inf")));
    QVERIFY( ! compileConditionForTest(
        QString(QLL("a | nan == 1")),
        conditionNames(),
        &program,
        &error
    ));
    QCOMPARE(error, QString(QLL("unknown name nan")));
}

/// Takes a name of another case as that name in a choice's branch, as the
/// condition does, and explains a sign after an undefined name when it
/// resolves a choice, as when it checks one.
void tst_ConfigParser::testChoice_shouldTakeNamesAlikeEverywhere()
{
    const QStringList names = QStringList() << QString(QLL("ready"));
    const Config::Choice choice;
    const TestChoiceContext context(names, QStringList());
    QVERIFY( ! choice.match(
        QString(QLL("true ? READY : other")),
        &context
    ).isValid);
    QVERIFY( ! choice.match(
        QString(QLL("true ? TRUE : other")),
        &context
    ).isValid);
    QSharedPointer<Config::Schema > schema =
        QSharedPointer<Config::Schema >::create();
    schema->setNames(names);
    Config::Section section(QString(QLL("Test")));
    section.addKey(
        QString(QLL("pick")),
        Config::Matchers() << Config::Choice::create(),
        QString()
    );
    schema->addSection(section);
    Config::Parser parser(schema);
    QString parseError;
    QVERIFY( ! parser.readData(
        "[Test]\npick = true ? READY : other\n", QLL("inline"), &parseError
    ));
    Config::Choice::resolve(QString(QLL("win32-1")), &context);
    QVERIFY( ! context.lastResolvePassed());
    QCOMPARE(context.lastError(), QString(QLL("invalid conditional choice: win32-1: "
                                "can't subtract `1` since `win32` is undefined.")));
}

/// Keeps a `%` sign of the text an error quotes as written, rather than
/// filling it with a later part of the message.
void tst_ConfigParser::testMessages_shouldKeepPercentSignsOfText()
{
    QString decoded;
    QString error;
    QVERIFY( ! Config::Escape::decode(
        QString(QLL("%1\\u12")),
        &decoded,
        &error
    ));
    QCOMPARE(error, QString(QLL("%1\\u12: \\u needs 4 hexadecimal digits")));
    Config::Parser parser(tst_ConfigParser::schema());
    QVERIFY( ! parser.readData(
        "[Types]\nrefSuffix = regexp/(%1/x/\n",
        QLL("inline"),
        &error
    ));
    QVERIFY2(error.contains(QLL("the pattern `(%1` is no valid regular expression: ")),
             qPrintable(error));
    QVERIFY2(error.endsWith(QLL(" at offset 3.")), qPrintable(error));
    QVERIFY( ! parser.readData(
        "[Types]\nrefSuffix = regexp/a/\\\\5%1/\n",
        QLL("inline"),
        &error
    ));
    QVERIFY2(error.endsWith(QLL("the replacement `\\5%1` names a group that the pattern "
                                "does not have (it has 0).")), qPrintable(error));
}

/// Reads a file that starts with a byte order mark, keeps two quoted parts
/// of a value as written, drops the whole character after a `\`, and
/// rejects a section line with text after its `]`, or without one.
void tst_ConfigParser::testReadData_shouldReadEdgeLines()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    QVERIFY2(parser.readData(
        "\xEF\xBB\xBF[Types]\nrefSuffix = keep-as-is\n", QLL("inline"), &error
    ), qPrintable(error));
    QCOMPARE(parser.code(QString(QLL("types.refSuffix"))),
             QString(QLL("keep-as-is")));
    QVERIFY( ! parser.readData(
        "[Types] refSuffix = keep-as-is\n",
        QLL("inline"),
        &error
    ));
    QCOMPARE(error, QString(QLL("inline: not a [<section>] line: "
                                "[Types] refSuffix = keep-as-is")));
    QVERIFY( ! parser.readData("[Types\n", QLL("inline"), &error));
    QCOMPARE(error, QString(QLL("inline: not a [<section>] line: [Types")));
    QVERIFY2(parser.readData("[Types] ; spacing\n", QLL("inline"), &error),
             qPrintable(error));

    QSharedPointer<Config::Schema > texts =
        QSharedPointer<Config::Schema >::create();
    Config::Section text(QString(QLL("Test")));
    text.addKey(
        QString(QLL("text")),
        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(
            new TextMatcher),
        QString()
    );
    texts->addSection(text);
    Config::Parser quoted(texts);
    QVERIFY2(quoted.readData(
        "[Test]\ntext = \"a\" \"b\"\n", QLL("inline"), &error
    ), qPrintable(error));
    QCOMPARE(
        quoted.code(QString(QLL("test.text"))),
        QString(QLL("\"a\" \"b\""))
    );

    QSharedPointer<Config::Schema > schema =
        QSharedPointer<Config::Schema >::create();
    Config::Section section(QString(QLL("Test")));
    section.addKey(
        QString(QLL("pick")),
        Config::Matchers() << Config::Choice::create(),
        QString()
    );
    schema->addSection(section);
    Config::Parser choices(schema);
    QVERIFY2(choices.readData(
        "[Test]\npick = ab\\\xc3\xa9" "cd\n", QLL("inline"), &error
    ), qPrintable(error));
    QCOMPARE(choices.code(QString(QLL("test.pick"))), QString(QLL("abcd")));
}

/// Names why a replacement by regular expression has a bad fallback: a
/// fallback may not be one more such replacement.
void tst_ConfigParser::testReadData_shouldExplainRegExpFallback()
{
    QString error;
    Config::Parser parser(tst_ConfigParser::schema());
    QVERIFY( ! parser.readData(
        "[Types]\nrefSuffix = regexp/a/b/ | regexp/c/d/\n", QLL("inline"), &error
    ));
    QVERIFY2(error.endsWith(QLL("the fallback `regexp/c/d/` is a regexp, which no "
                                "fallback may be.")), qPrintable(error));
}

/// Cuts an assignment line at its `;` comment, as an `.ini` line is cut.
void tst_ConfigParser::testLayeredParser_shouldCutAssignmentComments()
{
    QString error;
    const Config::Parser base(tst_ConfigParser::schema());
    Config::LayeredParser assignments(base);
    QVERIFY2(assignments.addLines(
        Config::Lines() << "layout.width=100 ; widens the lines",
        QLL("inline"), &error
    ), qPrintable(error));
    QCOMPARE(
        assignments.code(QString(QLL("layout.width"))),
        QString(QLL("100"))
    );
}

/// Takes a name that differs from a known one in case alone, and refuses one
/// whose `-` or `_` signs stand elsewhere.
void tst_ConfigParser::testCondition_shouldMatchCaseAloneAsMismatch()
{
    const QStringList names = QStringList() << QString(QLL("is-header"));
    QStringList program;
    QString error;
    QVERIFY2(compileConditionForTest(
        QString(QLL("is-heaDer")), names, &program, &error,
        Config::NameMismatchIgnore
    ), qPrintable(error));
    QVERIFY( ! compileConditionForTest(
        QString(QLL("ish_eader")), names, &program, &error,
        Config::NameMismatchIgnore
    ));
    QCOMPARE(error, QString(QLL("unknown name ish_eader")));
}

/// Names the count limit of numbers that take more than one, and keeps the
/// reason a choice's condition fails.
void tst_ConfigParser::testMatchers_shouldNameTheirLimits()
{
    QCOMPARE(Config::Numbers(1, 9, 2).describe(),
             QString(QLL("up to 2 numbers from 1 to 9, joined by |")));
    const TestChoiceContext context(
        conditionNames(),
        QStringList() << QString(QLL("a")) << QString(QLL("b"))
    );
    Config::Choice::resolve(
        QString(QLL("nope < 2 ? a : b")), &context
    );
    QVERIFY( ! context.lastResolvePassed());
    QVERIFY2(context.lastError().endsWith(QLL(": unknown name nope")),
             qPrintable(context.lastError()));
}

/// Adds the objects of a setup function to the global scope, at once when
/// that scope is already in use.
void tst_ConfigParser::testScopes_shouldRunGlobalSetups()
{
    qExpect(Config::Scopes::find(QString(QLL("globalMark"))).isNull())
        ->toBeTruthy();
    Config::Scopes::addGlobalSetup(&addTestGlobalObject);
    const Config::Scopes::Member member =
        Config::Scopes::find(QString(QLL("globalMark")));
    qExpect(member.isNull())->toBeFalsy();
    const QVariant answer = Config::Scopes::resolve(
        member,
        Q_NULLPTR,
        QVariantList()
    );
    qExpect(answer.isValid())->toBeTruthy();
    qExpect(answer.toInt())->toEqual(7);
}

/// Finds the name that a name of another case means, and suggests it in
/// the spelling the condition uses (`-`, `_`, or none): `warn` logs the
/// suggestion and uses it, `ignore` uses it silently, while `error` and
/// `critical` fail with it as the error, and tell it was a name mismatch.
void tst_ConfigParser::testCondition_shouldHandleNameMismatch()
{
    const Config::Evaluator::Context testContext(false);
    const QStringList names = QStringList() << QString(QLL("is-header"));
    QStringList program;
    QString error;
    bool mismatched = false;

    // `warn` logs, then uses the name meant.
    QTest::ignoreMessage(QtWarningMsg,
        "failed to find the name is-heaDer (maybe is-header was meant).");
    qExpect(compileConditionForTest(
        QString(QLL("is-heaDer")), names, &program, &error,
        Config::NameMismatchWarn, &mismatched
    ))->toBeTruthy();
    qExpect(mismatched)->toBeFalsy();
    qExpect(
        Config::Condition::resolve(
            program,
            QSet<QString >() << QString(QLL("is-header")),
            &testContext
        ).toBool()
    )->toBeTruthy();

    // The suggestion follows the spelling: no sign, then `_`.
    QTest::ignoreMessage(QtWarningMsg,
        "failed to find the name isHeAder (maybe isHeader was meant).");
    qExpect(compileConditionForTest(
        QString(QLL("isHeAder")), names, &program, &error
    ))->toBeTruthy();
    QTest::ignoreMessage(QtWarningMsg,
        "failed to find the name is_heaDer (maybe is_header was meant).");
    qExpect(compileConditionForTest(
        QString(QLL("is_heaDer")), names, &program, &error
    ))->toBeTruthy();

    // `ignore` uses the name meant without a word.
    qExpect(compileConditionForTest(
        QString(QLL("Is-Header")), names, &program, &error,
        Config::NameMismatchIgnore
    ))->toBeTruthy();

    // `error` and `critical` fail with the suggestion.
    const Config::NameMismatch failing[] = {
        Config::NameMismatchError,
        Config::NameMismatchCritical
    };
    for (int i = 0; i < 2; ++i) {
        mismatched = false;
        qExpect(compileConditionForTest(
            QString(QLL("is-heaDer")), names, &program, &error,
            failing[i], &mismatched
        ))->toBeFalsy();
        qExpect(mismatched)->toBeTruthy();
        qExpect(error)->toEqual(QString(QLL(
            "failed to find the name is-heaDer (maybe is-header was meant)."
        )));
    }

    // A member of the scopes is a function, and a name of no other case
    // stays unknown, with no suggestion.
    const QSharedPointer<Config::Scopes::Scope > scope = pushTestObjects();
    QTest::ignoreMessage(QtWarningMsg,
        "failed to find the function spaceremaining "
        "(maybe spaceRemaining was meant).");
    qExpect(compileConditionForTest(
        QString(QLL("spaceremaining > 10")), names, &program, &error
    ))->toBeTruthy();
    mismatched = false;
    qExpect(compileConditionForTest(
        QString(QLL("is-footer")), names, &program, &error,
        Config::NameMismatchError, &mismatched
    ))->toBeFalsy();
    qExpect(mismatched)->toBeFalsy();
    qExpect(int(Config::Condition::nameMismatch(QString(QLL("Critical")))))
        ->toEqual(int(Config::NameMismatchCritical));
    qExpect(int(Config::Condition::nameMismatch(QString(QLL("other")))))
        ->toEqual(int(Config::NameMismatchWarn));
}

/// Passes a string, in double quotes with the escapes of a C++ string
/// literal, as a call's argument; a string elsewhere gives no answer, and a
/// choice's `?` or `:` inside a string splits nothing.
void tst_ConfigParser::testCondition_shouldPassStrings()
{
    QVariant testResolvedValue;
    const QSharedPointer<Config::Scopes::Scope > scope = pushTestObjects();
    TestArgumentContext context;
    QStringList program;
    QString error;
    bool ok = false;
    QVERIFY2(compileConditionForTest(
        QString(QLL("named(\"a b\") && 1")), QStringList(), &program, &error
    ), qPrintable(error));
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(ok && testResolvedValue.toBool())
        ->toBeTruthy();
    qExpect(ok)->toBeTruthy();
    QVERIFY2(compileConditionForTest(
        QString(QLL("named(\"a\\040b\")")), QStringList(), &program, &error
    ), qPrintable(error));
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(ok && testResolvedValue.toBool())
        ->toBeTruthy();
    QVERIFY2(compileConditionForTest(
        QString(QLL("named(\"other\")")), QStringList(), &program, &error
    ), qPrintable(error));
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(ok && testResolvedValue.toBool())
        ->toBeFalsy();
    qExpect(ok)->toBeTruthy();

    // A string equals no number, so the comparison holds false.
    QVERIFY2(compileConditionForTest(
        QString(QLL("\"a b\" == 1")), QStringList(), &program, &error
    ), qPrintable(error));
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &context
    );
    QVERIFY(context.lastResolvePassed());
    qExpect(testResolvedValue.toBool())->toBeFalsy();

    // A choice splits outside its strings alone.
    context.setChoiceValues(
        QStringList() << QString(QLL("yes")) << QString(QLL("no"))
    );
    const QString picked = Config::Choice::resolve(
        QString(QLL("named(\"a?b:c\") ? yes : no")), &context
    ).toString();
    QVERIFY2(context.lastResolvePassed(), qPrintable(context.lastError()));
    qExpect(picked)->toEqual(QString(QLL("no")));
}

/// Passes a lone name that nothing defines, as a call's argument, as its
/// text, such as the `array` of `is(array)`; a name with signs after it is
/// still an unknown name.
void tst_ConfigParser::testCondition_shouldPassBareWords()
{
    QVariant testResolvedValue;
    const QSharedPointer<Config::Scopes::Scope > scope = pushTestObjects();
    TestArgumentContext context;
    QStringList program;
    QString error;
    bool ok = false;
    QVERIFY2(compileConditionForTest(
        QString(QLL("named(other) || 1")), QStringList(), &program, &error
    ), qPrintable(error));
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(ok && testResolvedValue.toBool())
        ->toBeTruthy();
    qExpect(ok)->toBeTruthy();
    QVERIFY2(compileConditionForTest(
        QString(QLL("named(other)")), QStringList(), &program, &error
    ), qPrintable(error));
    testResolvedValue = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &context
    );
    ok = context.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(ok && testResolvedValue.toBool())
        ->toBeFalsy();
    qExpect(ok)->toBeTruthy();
    QVERIFY( ! compileConditionForTest(
        QString(QLL("named(other + 1)")), QStringList(), &program, &error
    ));
    QCOMPARE(error, QString(QLL("unknown name other")));
}

/// Answers a choice with the word its branch picks, as a QString, or with
/// the number of a branch that is a number literal or a whole expression,
/// as a qreal; a lone name of the condition is no number branch.
void tst_ConfigParser::testChoice_shouldResolveWordsAndNumbers()
{
    const QStringList noNames;
    const QStringList words = QStringList() << QString(QLL("average"))
        << QString(QLL("never"));
    QVariant answer;
    const TestChoiceContext context(noNames, words);
    answer = Config::Choice::resolve(
        QString(QLL("true ? 2 : never")), &context
    );
    QVERIFY2(context.lastResolvePassed(), qPrintable(context.lastError()));
    QCOMPARE(int(answer.type()), int(QVariant::Double));
    QCOMPARE(answer.toInt(), 2);
    answer = Config::Choice::resolve(
        QString(QLL("false ? 2 : never")),
        &context
    );
    QVERIFY2(context.lastResolvePassed(), qPrintable(context.lastError()));
    QCOMPARE(int(answer.type()), int(QVariant::String));
    QCOMPARE(answer.toString(), QString(QLL("never")));
    answer = Config::Choice::resolve(
        QString(QLL("true ? 1 + 2 : average")),
        &context
    );
    QVERIFY2(context.lastResolvePassed(), qPrintable(context.lastError()));
    QCOMPARE(answer.toInt(), 3);
    const QString picked = Config::Choice::resolve(
        QString(QLL("true ? 2 : never")), &context
    ).toString();
    QVERIFY2(context.lastResolvePassed(), qPrintable(context.lastError()));
    QCOMPARE(picked, QString(QLL("2")));

    const QStringList names = QStringList() << QString(QLL("ready"))
        << QString(QLL("never"));
    QSharedPointer<Config::Schema > schema =
        QSharedPointer<Config::Schema >::create();
    schema->setNames(names);
    Config::Section section(QString(QLL("Test")));
    section.addKey(
        QString(QLL("pick")),
        words,
        Config::Code("ready ? average : never")
    );
    schema->addSection(section);
    QVERIFY( ! schema->programFor(QString(QLL("test.pick"))).isEmpty());
    Config::Parser parser(schema);
    QString parseError;
    QVERIFY2(parser.readData(
        "[Test]\npick = ready ? 1 + 1 : never\n", QLL("inline"), &parseError
    ), qPrintable(parseError));
    QVERIFY( ! parser.readData(
        "[Test]\npick = true ? ready : never\n", QLL("inline"), &parseError
    ));
}

/// Each call starts from an output a former call filled; hence a caller
/// that only checks the output sees no stale value after a failure.
void tst_ConfigParser::testOutputs_shouldBeClearedOnFailure()
{
    const QStringList noNames;
    const QStringList words = QStringList() << QString(QLL("never"));
    QString error;
    QString text = QString(QLL("stale"));
    const TestChoiceContext context(noNames, words);
    text = Config::Choice::resolve(QString(QLL("true ? (")), &context)
        .toString();
    qExpect(context.lastResolvePassed())->toBeFalsy();
    qExpect(text)->toBeEmpty();
    QVariant value = QVariant(7);
    value = Config::Choice::resolve(QString(QLL("true ? (")), &context);
    qExpect(context.lastResolvePassed())->toBeFalsy();
    qExpect(value.isValid())->toBeFalsy();

    text = QString(QLL("stale"));
    qExpect(Config::Escape::decode(QString(QLL("a\\q")), &text, &error))
        ->toBeFalsy();
    qExpect(text)->toBeEmpty();

    const Config::Numbers numbers(1, 3, 1);
    const Config::Evaluator::CompileContext empty;
    const Config::Match matched = numbers.match(QString(QLL("9")), &empty);
    qExpect(matched.isValid)->toBeFalsy();
    qExpect(matched.result)->toBeEmpty();
    value = QVariant(7);
    value = numbers.convert(QVariant(QString(QLL("9"))));
    qExpect(value.isValid())->toBeFalsy();
    value = numbers.convert(QVariant(10.0));
    qExpect(value.toLongLong())->toEqual(Q_INT64_C(3));

    value = QVariant(7);
    value = Config::Scopes::resolve(
        Config::Scopes::Member(), Q_NULLPTR,
        QVariantList()
    );
    qExpect(value.isValid())->toBeFalsy();

    QString head = QString(QLL("stale"));
    QString fallback = QString(QLL("stale"));
    bool hasFallback = true;
    qExpect(Config::RegExp::split(
        QString(QLL("plain")), &head, &fallback,
        &hasFallback
    ))->toBeFalsy();
    qExpect(head)->toBeEmpty();
    qExpect(fallback)->toBeEmpty();
    qExpect(hasFallback)->toBeFalsy();

    QStringList program = QStringList() << QString(QLL("stale"));
    qExpect(compileConditionForTest(
        QString(QLL("a > 140% |")),
        QStringList() << QString(QLL("a")),
        &program,
        &error))->toBeFalsy();
    qExpect(program)->toBeEmpty();
}

/// A sign of the percent's own, as in `-40%`, makes no math of it; a sign
/// of math or a comparison beside the signed percent still does.
void tst_ConfigParser::testCondition_shouldTakeNoSignedPercentAlone()
{
    const QStringList names = QStringList() << QString(QLL("a"));
    QStringList program;
    QString error;
    qExpect(compileConditionForTest(
        QString(QLL("-40%")), names, &program, &error))->toBeFalsy();
    qExpect(error)->toEqual(QString(QLL(
        "40% alone is no condition; compare it with a value, as in x > 40%"
    )));
    qExpect(compileConditionForTest(
        QString(QLL("a > -40%")), names, &program, &error))->toBeTruthy();
    qExpect(compileConditionForTest(
        QString(QLL("-40% < a")), names, &program, &error))->toBeTruthy();
}

/// Answers `placed`, a name that reads the place in question, hence a
/// program that asks for it skips the cache (see `Config::Cache::skip()`).
class TestPlaceContext : public Config::Evaluator::Context
{
    typedef Config::Evaluator::Context super;
public:

    inline QStringList onNames() const Q_DECL_OVERRIDE_IL
    { return QStringList() << QString(QLL("placed")); }
    inline bool predicate(const QString &name,
                          bool *value) const Q_DECL_OVERRIDE_IL
    {
        if (name != QLL("placed")) {
            return false;
        }
        Config::Cache::skip();
        *value = true;
        return true;
    }
};

class TestMissingPlaceContext : public TestPlaceContext
{
public:

    inline bool predicate(const QString &, bool *) const Q_DECL_OVERRIDE_IL
    { return false; }
};

class TestNestedContext : public Config::Evaluator::Context
{
public:

    inline TestNestedContext() : succeeds(true) {}
    inline QStringList onNames() const Q_DECL_OVERRIDE_IL
    { return QStringList() << QString(QLL("outer")) << QString(QLL("missing")); }
    inline bool predicate(const QString & name,
                          bool *value) const Q_DECL_OVERRIDE_IL
    {
        if (name != QLL("outer")) {
            return false;
        }
        Config::Condition::eval(QString(QLL("missing()")), this);
        *value = true;
        return succeeds;
    }
    bool succeeds;
};

/// Marks only a program that read the place on a run, and only while it
/// ran; a later run of another program is not marked by it.
void tst_ConfigParser::testCache_shouldSkipProgramsThatReadThePlace()
{
    const QStringList names = QStringList() << QString(QLL("placed"))
        << QString(QLL("fixed"));
    QStringList placed;
    QStringList fixed;
    QStringList shortCut;
    QString error;
    QVERIFY2(compileConditionForTest(
        QString(QLL("fixed | placed")),
        names,
        &placed,
        &error
    ), qPrintable(error));
    QVERIFY2(compileConditionForTest(
        QString(QLL("fixed & !fixed")),
        names,
        &fixed,
        &error
    ), qPrintable(error));
    QVERIFY2(compileConditionForTest(
        QString(QLL("true | placed")),
        names,
        &shortCut,
        &error
    ), qPrintable(error));
    const TestPlaceContext context;
    const QSet<QString > holding;
    QVariant result;
    // Each setting evaluates in a scope of its own name, hence the cache
    // tells which setting read the place while it ran.
    qExpect(Config::Cache::skipsFor(QLL("placed")))->toBeFalsy();
    {
        const Config::CacheScope scope(QString(QLL("placed")));
        result = Config::Condition::resolve(placed, holding, &context);
        QVERIFY(context.lastResolvePassed());
        qExpect(Config::Cache::skipsFor(QLL("placed")))->toBeTruthy();
    }
    {
        const Config::CacheScope scope(QString(QLL("fixed")));
        result = Config::Condition::resolve(fixed, holding, &context);
        QVERIFY(context.lastResolvePassed());
        // Reading a name asks the place for its answer, so it marks the
        // setting that names it too.
        qExpect(Config::Cache::skipsFor(QLL("fixed")))->toBeTruthy();
    }
    {
        const Config::CacheScope scope(QString(QLL("shortCut")));
        result = Config::Condition::resolve(shortCut, holding, &context);
        QVERIFY(context.lastResolvePassed());
        qExpect(Config::Cache::skipsFor(QLL("shortCut")))->toBeFalsy();
    }

    // Marks nothing while no program runs.
    Config::Cache::skip();
    qExpect(Config::Cache::skipsFor(QLL("fixed")))->toBeFalsy();
}

/// Only the size of a qint64 limits a matcher made with its largest value,
/// which its description says.
void tst_ConfigParser::testNumbers_shouldTakeQint64()
{
    const Config::Numbers numbers(
        1,
        std::numeric_limits<qint64 >::max(),
        1
    );
    const Config::Evaluator::CompileContext empty;
    const Config::Match matched = numbers.match(
        QString(QLL("5000000000")),
        &empty
    );
    qExpect(matched.isValid)->toBeTruthy();
    qExpect(matched.result)->toEqual(QString(QLL("5000000000")));
    const QVariant value = numbers.convert(QVariant(5000000000.0));
    qExpect(value.isValid())->toBeTruthy();
    qExpect(value.toLongLong())->toEqual(Q_INT64_C(5000000000));
    qExpect(numbers.convert(QVariant(0.0)).toLongLong())
        ->toEqual(Q_INT64_C(1));
    qExpect(numbers.describe())->toEqual(QString(QLL("a number of 1 or more")));
}

void tst_ConfigParser::testCondition_shouldResolveTextAndNull()
{
    const Config::Evaluator::Context testContext(false);
    const QStringList words;
    QStringList program;
    QString error;
    QVariant result;
    QVERIFY2(compileConditionForTest(
        QString(QLL("3 + \"2tail7\" == 5")), QStringList(),
        &program, &error
    ), qPrintable(error));
    result = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &testContext
    );
    QVERIFY(testContext.lastResolvePassed());
    QVERIFY(result.toBool());

    QVERIFY2(compileConditionForTest(
        QString(QLL("2 * \"25%tail\" == 0.5")), QStringList(),
        &program, &error
    ), qPrintable(error));
    result = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &testContext
    );
    QVERIFY(testContext.lastResolvePassed());
    QVERIFY(result.toBool());

    QVERIFY2(compileConditionForTest(
        QString(QLL("true ? \"one\" + \"two\" : null")), QStringList(),
        &program, &error, Config::NameMismatchError,
        Q_NULLPTR, &words
    ), qPrintable(error));
    result = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &testContext
    );
    QVERIFY(testContext.lastResolvePassed());
    QCOMPARE(result.toString(), QString(QLL("onetwo")));

    QVERIFY2(compileConditionForTest(
        QString(QLL("false ? \"one\" : null")), QStringList(),
        &program, &error, Config::NameMismatchError,
        Q_NULLPTR, &words
    ), qPrintable(error));
    result = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &testContext
    );
    QVERIFY(testContext.lastResolvePassed());
    QVERIFY( ! result.isValid());

    QVERIFY2(compileConditionForTest(
        QString(QLL("true ? \"null\" : null")), QStringList(),
        &program, &error, Config::NameMismatchError,
        Q_NULLPTR, &words
    ), qPrintable(error));
    result = Config::Condition::resolve(
        program,
        QSet<QString >(),
        &testContext
    );
    QVERIFY(testContext.lastResolvePassed());
    QVERIFY(result.isValid());
    QCOMPARE(result.toString(), QString(QLL("null")));

    const Config::Name fallback(true);
    const QStringList noNames;
    const TestChoiceContext placeEmpty(noNames, noNames);
    result = Config::Condition::eval(
        QString(QLL("true ? \"yes\" : null")),
        &placeEmpty, &fallback
    );
    QCOMPARE(int(placeEmpty.lastEvalResult()), int(Config::Resolved));
    QCOMPARE(result.toString(), QString(QLL("yes")));
    result = Config::Condition::eval(
        QString(QLL("Result($1)")),
        &placeEmpty,
        &fallback
    );
    QCOMPARE(
        int(placeEmpty.lastEvalResult()),
        int(Config::FailedToCompile | Config::Fallback)
    );
    QCOMPARE(result.toString(), QString(QLL("Result($1)")));
    result = Config::Condition::eval(
        QString(QLL("true ? :")),
        &placeEmpty,
        &fallback
    );
    QCOMPARE(
        int(placeEmpty.lastEvalResult()),
        int(Config::FailedToCompile | Config::FailedToFallback)
    );
    QVERIFY( ! result.isValid());
    QVERIFY( ! placeEmpty.lastError().isEmpty());
    result = Config::Condition::eval(
        QString(QLL("false ? \"x\" : null")),
        &placeEmpty, &fallback
    );
    QVERIFY( ! result.isValid());
    QVERIFY(placeEmpty.lastEvalResult().includes(Config::Resolved));
    QVERIFY(placeEmpty.lastResolvePassed());
    QVERIFY(placeEmpty.lastError().isEmpty());
    const TestPlaceContext place;
    result = Config::Condition::eval(
        QString(QLL("placed()")),
        &place,
        &fallback
    );
    QCOMPARE(int(place.lastEvalResult()), int(Config::Resolved));
    QVERIFY(result.toBool());
    const TestMissingPlaceContext missing;
    result = Config::Condition::eval(
        QString(QLL("placed()")),
        &missing,
        &fallback
    );
    QCOMPARE(int(missing.lastEvalResult()), int(Config::FailedToResolve));

    TestNestedContext nested;
    result = Config::Condition::eval(QString(QLL("outer()")), &nested);
    QVERIFY(result.toBool());
    QVERIFY(nested.lastEvalResult().includes(Config::Resolved));
    QVERIFY(nested.lastResolvePassed());
    QVERIFY(nested.lastError().isEmpty());
    nested.succeeds = false;
    result = Config::Condition::eval(QString(QLL("outer()")), &nested);
    QVERIFY( ! result.isValid());
    QVERIFY(nested.lastEvalResult().includes(Config::FailedToResolve));
    QVERIFY( ! nested.lastResolvePassed());
    QVERIFY( ! nested.lastError().isEmpty());
}

QTEST_APPLESS_MAIN(tst_ConfigParser)
#include "tst_config_parser.moc"
