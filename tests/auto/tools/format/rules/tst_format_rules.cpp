// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "../../../shared/find-qmake.h"
#include "config-condition.h"
#include "config-object.h"
#include "config-scanner.h"
#include "config-scopes.h"
#include "config-choice.h"
#include "format-agent-guides.h"
#include "format-document.h"
#include "format-line-spec.h"
#include "format-process-runner.h"
#include "format-runner.h"
#include "format-project-files.h"
#include "format-project-paths.h"
#include "format-file-config.h"
#include "formatter.h"
#include "parser/condition-context.h"
#include "parser/condition-layout.h"
#include "parser/preprocessor.h"
#include "parser/scope-conditions.h"
#include "parser/comment-helpers.h"
#include "parser/comment-layout.h"
#include "parser/layout-helpers.h"
#include "ast/ast-parser.h"
#include "ast/ast-printer.h"
#include "ast/ast-transforms.h"
#include "doc/doc-printer.h"
#include "lexer/format-lexer.h"

#include <QtCore/QDir>
#include <QtCore/QLockFile>
#include <QtCore/QScopedPointer>
#include <QtCore/QTemporaryDir>
#include <QtCore/QProcess>
#include <QtCore/QThread>
#include <QtTest/QtTest>

#include <limits>

/*! Compiles a test expression and exposes the result and diagnostics. */
static bool compileConditionForTest(
        const QString & text, const QStringList & names, QStringList *program,
        QString *error,
        Config::NameMismatch mismatch = Config::NameMismatchWarn,
        bool *mismatched = Q_NULLPTR, const QStringList *words = Q_NULLPTR,
        const QString & section = QString())
{
    const Config::CfgSectionScope sectionScope(section);
    const Config::Evaluator::CompileContext context(
        names,
        words,
        mismatch
    );
    *program = Config::Condition::compile(text, &context);
    *error = context.lastErrorForCompile();
    if (mismatched) {
        *mismatched = context.mismatched();
    }
    return context.lastCompiled();
}

/// Converts the settings of `parser` into `config`, the way the tool loads
/// a file's settings, and tells whether that succeeded.
static bool readSettings(Config::Parser & parser,
                         FormatFileConfig *config)
{
    QString error;
    return FormatFileConfig::fromParser(parser, config, &error);
}

typedef QVector<QPair<int, int > > LineRanges;
Q_DECLARE_METATYPE(LineRanges)
typedef QList<int > IssueLines;
Q_DECLARE_METATYPE(IssueLines)

class CountingConditionContext : public FormatConditionContext
{
    typedef FormatConditionContext super;
public:

    inline CountingConditionContext() : isNew(false), calls(0) {}
    inline QStringList onNames() const Q_DECL_OVERRIDE_IL
    { return QStringList() << QString(QLL("isNewClass")) << QString(QLL("isNeeded")); }
    inline QStringList onEnumKeys() const Q_DECL_OVERRIDE_IL
    { return FormatFileConfig::superChoices(); }
    inline bool predicate(
            const QString &name,
            bool *value
        ) const Q_DECL_OVERRIDE_IL
    {
        if (name == QLL("isNewClass")) {
            *value = isNew;
            return true;
        }
        if (name == QLL("isNeeded")) {
            ++calls;
            *value = true;
            return true;
        }
        return false;
    }
    bool isNew;
    mutable int calls;
};

/// Tests the formatter's logic, linked in directly: the multi-language
/// lexer, layout IR printer, the document under formatting, the git-blame
/// style line ranges, the worker results, and each formatting rule.
class PreprocessorThread : public QThread
{
public:
    PreprocessorThread(const QString &path, const QByteArray &text)
        : block(false), value(false), m_path(path), m_text(text)
    {
    }

    bool block;
    bool value;

protected:
    void run() Q_DECL_OVERRIDE
    {
        FormatPreprocessor preprocessor(m_path, QStringList());
        preprocessor.reset(m_text, QStringList());
        block = preprocessor.isBlock("LOOP");
        value = preprocessor.isBlock("VALUE");
    }

private:
    QString m_path;
    QByteArray m_text;
};

class ProjectPathThread : public QThread
{
public:
    ProjectPathThread(const QString &project, const QString &qmake)
        : m_project(project), m_qmake(qmake) {}
    QStringList paths;
protected:
    void run() Q_DECL_OVERRIDE
    {
        paths = FormatProjectPaths::includePaths(
            m_project, m_project, QStringList() << QLL("test-spec"), m_qmake);
    }
private:
    QString m_project;
    QString m_qmake;
};

class tst_FormatRules : public QObject
{
    Q_OBJECT
    typedef QObject super;
private slots:
    /// Lexer.
    void testTokenize_shouldDropCommentsByDefault();
    void testTokenize_shouldEmitCommentsWhenKept();
    void testTokenize_shouldKeepRawStringWhole();

    /// Layout printer.
    void testDocPrinter_shouldWrapAndAlignGroups();
    void testDocPrinter_shouldFlushLineSuffixBeforeNewline();
    void testDocPrinter_shouldPackFillAndConditionalGroups();
    void testDocPrinter_shouldPreserveVerbatimSpan();

    /// Syntax tree and comment attachment.
    void testAstParser_shouldBuildSyntaxTreeAndAttachComments();
    void testAstPrinter_shouldFormatAstAndPreserveCommentsAndRanges();
    void testAst_shouldScanMultiLanguageComments();
    void testLanguage_shouldIdentifyPhpAndQmake();
    void testConditionLayout_shouldUseLanguageOperators();

    /// Document.
    void testTemplateClosers_shouldFollowSetting();
    void testMacroBlocks_shouldRecognizeConfiguredNames();
    void testMacroBlocks_shouldRefreshInlineScopes();
    void testProjectPaths_shouldFindHeadersWithExpansionOff();
    void testPreprocessor_shouldScanIncludesAndClassifyBlocks();
    void testLineText_shouldNotChangeDocumentWhenTrimmed();
    void testDeclarationParen_shouldDistinguishCalls();
    void testComments_shouldAttachAndPreserveOnReplace();
    void testComments_shouldTellEachKind_data();
    void testComments_shouldTellEachKind();
    void testComments_shouldTellTrailingFromOwnLine();
    void testSymbols_shouldLeaveOutCommentsAndWhitespace();
    void testReplace_shouldDropEditOutsideRanges();
    void testReplace_shouldDropOverlappingEdit();
    void testReplace_shouldQueueBothEditsOrNeither();
    void testRuleCache_shouldIsolateDocumentsAndRules();
    void testConfigDirectives_shouldReadCommentForms();
    void testInlineSettings_shouldFollowNestedRegions();
    void testInlineSettings_shouldApplyAtRuleLocation();
    void testInlineSettings_shouldWarnAboutUnmatchedMarkers();
    void testInlineSettings_shouldWrapOnlyInConfiguredRegion();
    void testInlineSettings_shouldIsolateConcurrentFiles();
    void testInlineWarnings_shouldRoundTripThroughWorker();
    void testInlineSettings_shouldPreserveAdjacentCommentFormatting();
    void testInlineSettings_shouldRespectSelectedLines();
    void testFormatterAliases_shouldApplyScopesAndWhitespace();
    void testFormatterAliases_shouldProtectDisabledText();
    void testFormatterAliases_shouldDisableThroughEndOfFile();
    void testFormatterAliases_shouldSuppressReportsWhileOff();
    void testFormatterAliases_shouldWarnForInvalidCommand();
    void testFormatterAliases_shouldReportAfterInlineEnable();
    void testFormatterAliases_shouldFormatAfterInlineEnable();
    void testApplyEdits_shouldMoveRangesAndIssues();

    /// Line ranges.
    void testResolve_shouldFollowGitBlame_data();
    void testResolve_shouldFollowGitBlame();

    /// Formatter and runners.
    void testFormat_shouldKeepTextWithoutRules();
    void testFormat_shouldRejectBadRange();
    void testEncode_shouldRoundTripThroughDecode();

    /// Rules.
    void testFix_shouldRewrite_data();
    void testFix_shouldRewrite();
    void testRequestedLayout_shouldFollowPreferences();
    void testWrapParameters_shouldKeepAsIsPadding();
    void testReplaceTypes_shouldReadConditionalMapping();
    void testNameMismatch_shouldFollowCodeSetting();
    void testByRefVariable_shouldFollowLintSetting();
    void testReport_shouldFlagLines_data();
    void testReport_shouldFlagLines();
    void testRelativeInclude_shouldPinSiblingHeader();
    void testDocPlacement_shouldMoveHeaderDocsToSource();
    void testNoLambda_shouldFlagEveryLambdaInXdTree();
    void testAllRules_shouldKeepCleanCode();
    void testSettings_shouldReadFromRootDown();
    void testSettings_shouldReadWrapColumns();
    void testCommentsTarget_shouldDisableEveryCommentRule();
    void testSuperTypedef_shouldFollowPairedFiles();
    void testWrapMistakes_shouldTakeItsValues();
    void testSuperTypedef_shouldHandleQualifiedBases();
    void testSuperTypedef_shouldUseStableRunnerInputs();
    void testSuperTypedef_shouldFindRelatedExtensions();
    void testSettings_shouldReadInlineIni();
    void testLayeredParser_shouldReadIndentedIni();
    void testListAppend();
    void testProjectFiles_shouldHandEachFileOnce();
    void testCommentWidth_shouldWrap_data();
    void testAgentMode_shouldAskForOperatorGroups();
    void testAgentMode_shouldAskForLongSplitCondition();
    void testAgentMode_shouldAskForDocAccessChains();
    void testAgentMode_shouldAskNothingWhenOff();
    void testAgentMode_shouldAskForArgumentGroups();
    void testAgentGuides_shouldFillTemplate();
    void testReferenceLocal_shouldAskAgentWithAsset();
    void testGlobalStatic_shouldAskAgentWithAsset();
    void testAgentGuides_shouldWriteUsage();
    void testAgentGuides_shouldRemoveLeftoversOfEndedRuns();
    void testSettings_shouldInheritStructureInComments();
    void testCommentWidth_shouldWrap();
    void testCommentWidth_shouldNotReportLineCommands();
    void testSettings_shouldRejectUnknownValue();
    void testReferenceSpace_shouldFollowSettings_data();
    void testReferenceSpace_shouldFollowSettings();
    void testAllRules_shouldSurviveEmptyComments();
    void testProjectPaths_shouldRetryFailedQmake();
    void testProjectPaths_shouldShareConcurrentQmake();
    void testPreprocessor_shouldRespectLiteralBranches();
    void testPreprocessor_shouldRespectMacroExpandSetting();
    void testPreprocessor_shouldReadSnapshot();
    void testAstParser_shouldNotTreatInitializerAsMacroBlock();
    void testScopeConditions_shouldReadSnapshot();
    void testLineJoin_shouldPreserveCaseComments();
    void testLineJoin_shouldLeaveControlSpacingToItsOwnSelection();
    void testRules_shouldRewriteFile_data();
    void testRules_shouldRewriteFile();
    void testThisMode_shouldFollowSettings_data();
    void testThisMode_shouldFollowSettings();
    void testThisMode_shouldDefaultToBaseExistingAndHeaderOutline();
    void testThisMode_shouldRejectUnknownName();
    void testThisMode_shouldReachMembersInBlocks();
    void testScopeConditions_shouldNameScopeOfToken();
    void testScopeConditions_shouldTreatALambdaBodyAsAScope();
    void testScopeConditions_shouldKeepLambdaBodiesOnTheirLines();
    void testScopeConditions_shouldKeepALambdaBodyInAList();
    void testScopeConditions_shouldFallBackWithoutValue();
    void testScopeConditions_shouldTellTargetKinds();
    void testScopeConditions_shouldCountOverWithGivenSpace();
    void testScopeConditions_shouldEvaluateArgumentExpressions();
    void testScopeConditions_shouldOfferValueToCountSettingsOnly();
    void testScopeConditions_shouldCountConditionOperands();
    void testScopeConditions_shouldLimitConditionRanges();
    void testScopeConditions_shouldReadSettingsThroughCfg();
    void testScopeConditions_shouldReadCfgFromCallSiteSection();
    void testScopeConditions_shouldPlaceSignaturesByWrapArgsAt();
    void testLayoutConfig_shouldResolveConditionAndSubchainOptions();
    void testCountSettings_shouldTakeAnyQint64();
    void testLayoutHelpers_shouldRecognizeClosingBracketCombinations();
    void testArgsWrap_shouldFollowSettings_data();
    void testArgsWrap_shouldFollowSettings();
    void testArgsWrap_shouldJoinArgs_data();
    void testArgsWrap_shouldJoinArgs();
    void testLayout_shouldKeepTheWrapItWrote_data();
    void testLayout_shouldKeepTheWrapItWrote();
    void testDocTagSign_shouldPickSign_data();
    void testWrapChainAt_shouldKeepLeadingOperators_data();
    void testWrapChainAt_shouldKeepLeadingOperators();
    void testDocTagSign_shouldPickSign();

    /// Fixtures.
    void testFixtures_shouldMatchAfter_data();
    void testFixtures_shouldMatchAfter();

private:

    Symbols tokenize(
            const QByteArray & text,
            bool keepComments
        ) const;
    FormatResult formatWith(
            const QString & rule, const QByteArray & text,
            const QString & path = QString()
        ) const;
    IssueLines issueLines(
            const FormatResult & result,
            const QString & rule
        ) const;
};

void tst_FormatRules::testRuleCache_shouldIsolateDocumentsAndRules()
{
    FormatDocument first(QByteArray("int one;\n"));
    FormatDocument second(QByteArray("int two;\n"));
    Formatter formatter;
    const QList<const FormatRule * > rules = formatter.rules();
    qExpect(rules.size() >= 2)->toBeTruthy();
    first.setRuleCache(rules.at(0), QByteArray("choice"), QVariant(7));
    qExpect(first.ruleCache(rules.at(0), QByteArray("choice")).toInt())
        ->toEqual(7);
    qExpect(first.ruleCache(rules.at(1), QByteArray("choice")).isValid())
        ->toBeFalsy();
    qExpect(second.ruleCache(rules.at(0), QByteArray("choice")).isValid())
        ->toBeFalsy();
    first.setConfig(FormatFileConfig());
    qExpect(first.ruleCache(rules.at(0), QByteArray("choice")).isValid())
        ->toBeFalsy();
}

void tst_FormatRules::testConfigDirectives_shouldReadCommentForms()
{
    Formatter formatter;
    const QByteArray text(
        "// Format rule: `structure.wrapMax=70`.\n"
            "// Ordinary comment.\n"
            "// Format rule begin:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapMax = 50\n"
            "// ```\n"
            "int value;\n"
            "/* Format rule: structure.target=any */\n"
            "/*\n"
            " * Format rule: structure.wrapBegin=45\n"
            " */\n"
            "/*\n"
            " * Format rule:\n"
            " * ```\n"
            " * [Structure]\n"
            " * wrapMax = 55\n"
            " * ```\n"
            " */\n"
            "// Format rule end.\n"
    );
    FormatDocument document(text);
    const QList<FormatConfigDirective > directives =
        configDirectives(&document);
    qExpect(directives.size())->toEqual(6);
    qExpect(int(directives.at(0).kind))
        ->toEqual(int(FormatConfigDirective::Add));
    qExpect(directives.at(0).lines.text())
        ->toEqual(QByteArray("structure.wrapMax=70"));
    qExpect(int(directives.at(1).kind))
        ->toEqual(int(FormatConfigDirective::Begin));
    qExpect(
        directives.at(1).lines.text()
    )->toEqual(
        QByteArray("[Structure]\n"
            "wrapMax = 50")
    );
    qExpect(directives.at(2).lines.text())
        ->toEqual(QByteArray("structure.target=any"));
    qExpect(
        directives.at(3).lines.text()
    )->toEqual(
        QByteArray("structure.wrapBegin=45")
    );
    qExpect(
        directives.at(4).lines.text()
    )->toEqual(
        QByteArray("[Structure]\n"
            "wrapMax = 55")
    );
    qExpect(int(directives.at(5).kind))
        ->toEqual(int(FormatConfigDirective::End));
}

void tst_FormatRules::testTemplateClosers_shouldFollowSetting()
{
    const QByteArray input("QList<QPair<int, int>> value;\n");
    Formatter formatter;
    FormatConfig config;
    config.checks << QString(QLL("template-close-space"));
    FormatResult result = qMove(formatter.format(
        input, QString(), QStringList(), config
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(input);

    config.assignments << QString(QLL("structure.typeArgSpace=true"));
    result = qMove(formatter.format(input, QString(), QStringList(), config));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(
        QByteArray("QList<QPair<int, int > > value;\n")
    );

    config.assignments << QString(QLL("structure.typeArgSpace=no"));
    result = qMove(formatter.format(input, QString(), QStringList(), config));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(input);

    config.assignments << QString(QLL("structure.templateCloseSpace=true"));
    result = qMove(formatter.format(input, QString(), QStringList(), config));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(
        QByteArray("QList<QPair<int, int > > value;\n")
    );

    const QByteArray unrelated(
        "// Format rule: structure.wrapMax=70\n"
        "QList<int> value;\n"
    );
    FormatDocument unrelatedDocument(unrelated);
    QString error;
    qExpect(unrelatedDocument.setInlineConfiguration(FormatConfig(), &error))
        ->toBeTruthy();
    qExpect(unrelatedDocument.isConfigInlined(
        QString(QLL("structure.typeArgSpace"))
    ))->toBeFalsy();

    const QByteArray scoped(
        "QList<int> before;\n"
        "// Format rule begin: structure.typeArgSpace=true\n"
        "QList<int> inside;\n"
        "// Format rule end.\n"
        "QList<int> after;\n"
    );
    FormatDocument scopedDocument(scoped);
    qExpect(scopedDocument.setInlineConfiguration(FormatConfig(), &error))
        ->toBeTruthy();
    qExpect(scopedDocument.isConfigInlined(
        QString(QLL("structure.typeArgSpace"))
    ))->toBeTruthy();
    FormatConfig scopedConfig;
    scopedConfig.checks << QString(QLL("template-close-space"));
    result = qMove(formatter.format(
        scoped, QString(), QStringList(), scopedConfig
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toContain(QByteArray("QList<int> before;"));
    qExpect(result.text)->toContain(QByteArray("QList<int > inside;"));
    qExpect(result.text)->toContain(QByteArray("QList<int> after;"));

    const QByteArray aliasScoped(
        "// Format rule: structure.templateCloseSpace=true\n"
        "QList<int> value;\n"
    );
    result = qMove(formatter.format(
        aliasScoped, QString(), QStringList(), scopedConfig
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toContain(QByteArray("QList<int > value;"));

    FormatConfig dependentConfig;
    dependentConfig.checks << QString(QLL("template-close-space"));
    dependentConfig.assignments << QString(
        QLL("structure.typeArgSpace=cfg.wrapTernaryCondition")
    );
    const QByteArray dependent(
        "// Format rule: structure.wrapTernaryCondition=true\n"
        "QList<int> value;\n"
    );
    result = qMove(formatter.format(
        dependent, QString(), QStringList(), dependentConfig
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toContain(QByteArray("QList<int > value;"));
}

void tst_FormatRules::testMacroBlocks_shouldRecognizeConfiguredNames()
{
    const QByteArray text("foreach(item, items) { work(); }\nCUSTOM { work(); }\n");
    FormatDocument document(text);
    FormatFileConfig config;
    config.macroBlocks << QString(QLL("CUSTOM"));
    document.setConfig(config);
    int found = 0;
    for (int i = 0; i < document.symbols().size(); ++i) {
        const QByteArray name = document.lexem(i);
        if (name == "foreach" || name == "CUSTOM") {
            qExpect(document.isMacroKnown(i + 1, IDENTIFIER))->toBeTruthy();
            qExpect(document.isMacroBlock(i + 1, IDENTIFIER))->toBeTruthy();
            ++found;
        }
    }
    qExpect(found)->toEqual(2);
}

void tst_FormatRules::testMacroBlocks_shouldRefreshInlineScopes()
{
    FormatDocument document(
        "CUSTOM() {}\n"
        "// Format rule begin: code.macroBlocks += [CUSTOM]\n"
        "CUSTOM() {}\n"
        "// Format rule end.\n"
        "CUSTOM() {}\n"
    );
    QString error;
    qExpect(document.setInlineConfiguration(FormatConfig(), &error))
        ->toBeTruthy();
    QList<int > braces;
    for (int i = 0; i < document.symbols().size(); ++i) {
        if (document.token(i) == LBRACE) {
            braces.append(i);
        }
    }
    qExpect(braces.size())->toEqual(3);
    for (int i = 0; i < braces.size(); ++i) {
        const FormatDocument::Scope expected = i == 1
            ? FormatDocument::BlockScope : FormatDocument::FunctionScope;
        qExpect(int(document.braceScope(braces.at(i))))->toEqual(int(expected));
    }
    document.setConfig(FormatFileConfig());
    qExpect(int(document.braceScope(braces.at(1))))
        ->toEqual(int(FormatDocument::FunctionScope));
}

void tst_FormatRules::testProjectPaths_shouldFindHeadersWithExpansionOff()
{
    QTemporaryDir directory;
    qExpect(directory.isValid())->toBeTruthy();
    QFile project(directory.path() + QLL("/project.pro"));
    qExpect(project.open(QIODevice::WriteOnly))->toBeTruthy();
    project.write("TEMPLATE = aux\nINCLUDEPATH += $$PWD\n");
    project.close();
    QFile header(directory.path() + QLL("/project-header.h"));
    qExpect(header.open(QIODevice::WriteOnly))->toBeTruthy();
    header.close();
    const QString qmake = QExternalBuild::findQMake();
    QProcess query;
    query.start(qmake, QStringList() << QLL("-query") << QLL("QMAKE_XSPEC"));
    const bool started = query.waitForStarted();
    qExpect(started)->toBeTruthy()
        ->withContext([&] {
            return qmake + QLL(": ") + query.errorString();
        });
    qExpect(query.waitForFinished())->toBeTruthy();
    qExpect(query.exitCode())->toEqual(0);
    const QString spec = QString::fromLocal8Bit(
        query.readAllStandardOutput()
    ).trimmed();
    qExpect(spec.isEmpty())->toBeFalsy();
    FormatConfig config;
    config.qmake = qmake;
    FormatFileConfig settings;
    settings.root = project.fileName();
    settings.compilers << spec;
    FormatDocument document(QByteArray(), directory.path() + QLL("/src/a.cpp"));
    document.setFormatConfig(config);
    document.setConfig(settings);
    qExpect(document.findInclude(QLL("project-header.h")))
        ->toEqual(header.fileName());
}

void tst_FormatRules::testPreprocessor_shouldScanIncludesAndClassifyBlocks()
{
    QTemporaryDir directory;
    qExpect(directory.isValid())->toBeTruthy();
    for (int i = 0; i < 40; ++i) {
        QFile file(directory.path() + QString(QLL("/%1.h")).arg(i));
        qExpect(file.open(QIODevice::WriteOnly))->toBeTruthy();
        QByteArray contents;
        if (i < 39) {
            contents = "#include \"" + QByteArray::number(i + 1) + ".h\"\n";
        } else {
            contents = "#include \"0.h\"\n"
                "#define LOOP(x) for (int i = 0; i < (x); ++i)\n"
                "#define VALUE(x) ((x) + 1)\n"
                "#define ALIAS LOOP\n";
        }
        file.write(contents);
    }
    const QString path = directory.path() + QLL("/main.cpp");
    const QByteArray text("#include \"0.h\"\n");
    PreprocessorThread firstThread(path, text);
    PreprocessorThread secondThread(path, text);
    firstThread.start();
    secondThread.start();
    firstThread.wait();
    secondThread.wait();
    qExpect(firstThread.block)->toBeTruthy();
    qExpect(secondThread.block)->toBeTruthy();
    qExpect(firstThread.value)->toBeFalsy();
    qExpect(secondThread.value)->toBeFalsy();

    FormatPreprocessor first(path, QStringList());
    first.reset(text, QStringList());
    qExpect(first.contains("LOOP"))->toBeTruthy();
    qExpect(first.isBlock("LOOP"))->toBeTruthy();
    qExpect(first.isBlock("ALIAS"))->toBeTruthy();
    qExpect(first.contains("VALUE"))->toBeTruthy();
    qExpect(first.isBlock("VALUE"))->toBeFalsy();

    QFile changed(directory.path() + QLL("/39.h"));
    qExpect(changed.open(QIODevice::WriteOnly | QIODevice::Truncate))
        ->toBeTruthy();
    changed.write("#define LOOP(x) ((x) + 1)\n");
    changed.close();
    FormatPreprocessor second(path, QStringList());
    second.reset(text, QStringList());
    qExpect(second.contains("LOOP"))->toBeTruthy();
    qExpect(second.isBlock("LOOP"))->toBeFalsy();
    qExpect(second.contains("VALUE"))->toBeFalsy();
}

void tst_FormatRules::testLineText_shouldNotChangeDocumentWhenTrimmed()
{
    const QByteArray text("    item();\n");
    FormatDocument document(text);
    qExpect(document.lineText(1).trimmed())->toEqual(QByteArray("item();"));
    qExpect(document.text())->toEqual(text);
}

void tst_FormatRules::testDeclarationParen_shouldDistinguishCalls()
{
    const QByteArray text(
        "void f() {\n"
        "    emit disconnected(value);\n"
        "    Q_EMIT changed(value);\n"
        "    DataStream stream(&buffer, Mode::Write);\n"
        "    Result calculate(const Value &value);\n"
        "}\n"
    );
    FormatDocument document(text);
    int checked = 0;
    for (int i = 1; i < document.symbols().size(); ++i) {
        if (document.token(i) != LPAREN) {
            continue;
        }
        const QByteArray name = document.lexem(i - 1);
        if (name == "disconnected" || name == "changed" || name == "stream") {
            qExpect(isDeclarationParen(&document, i))->toBeFalsy();
            ++checked;
        } else if (name == "calculate") {
            qExpect(isDeclarationParen(&document, i))->toBeTruthy();
            ++checked;
        }
    }
    qExpect(checked)->toEqual(4);
}

void tst_FormatRules::testInlineSettings_shouldFollowNestedRegions()
{
    Formatter formatter;
    const QByteArray text(
        "int before;\n"
            "// Format rule: structure.wrapMax=70\n"
            "int outside;\n"
            "// Format rule begin: structure.wrapMax=50\n"
            "int inside;\n"
            "// Format rule: structure.wrapBegin=40\n"
            "// Format rule end.\n"
            "int after;\n"
            "// Format rule begin: structure.wrapMax=30\n"
            "int unclosed;\n"
    );
    FormatDocument document(text);
    QString error;
    qExpect(
        document.setInlineConfiguration(FormatConfig(), &error)
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(document.configAt(text.indexOf("int before")).wrapMax)->toEqual(80);
    qExpect(document.configAt(text.indexOf("int outside")).wrapMax)
        ->toEqual(70);
    qExpect(document.configAt(text.indexOf("int inside")).wrapMax)->toEqual(50);
    qExpect(document.configAt(text.indexOf("int after")).wrapMax)->toEqual(70);
    qExpect(
        document.configAt(text.indexOf("int after")).wrapBegin.first()
    )->toEqual(
        40
    );
    qExpect(document.configAt(text.indexOf("int unclosed")).wrapMax)
        ->toEqual(70);
    document.resetTextAndAnalyze("int inserted;\n" + text, true);
    qExpect(document.inlineConfigurationError().isEmpty())->toBeTruthy();
    qExpect(
        document.configAt(document.text().indexOf("int inside")).wrapMax
    )->toEqual(
        50
    );
    qExpect(
        document.configAt(document.text().indexOf("int after")).wrapMax
    )->toEqual(
        70
    );
}

void tst_FormatRules::testInlineSettings_shouldApplyAtRuleLocation()
{
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("line-join");
    const QByteArray text(
        "int first = (one\n"
            "    + two);\n"
            "// Format rule: structure.target=any\n"
            "int second = (three\n"
            "    + four);\n"
    );
    const FormatResult result = formatter.format(
        text,
        QString(),
        QStringList(),
        config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(
        result.text
    )->toEqual(
        QByteArray(
               "int first = (one\n"
                   "    + two);\n"
                   "// Format rule: structure.target=any\n"
                   "int second = (three + four);\n"
           )
    );
}

void tst_FormatRules::testInlineSettings_shouldWarnAboutUnmatchedMarkers()
{
    Formatter formatter;
    const QByteArray text(
        "// Format rule end.\n"
            "// Format rule begin: structure.wrapMax=40\n"
            "int example;\n"
    );
    FormatConfig config;
    config.checks << QLL("line-join");
    const FormatResult ordinary =
        formatter.format(text, QString(), QStringList(), config);
    qExpect(ordinary.error.isEmpty())->toBeTruthy();
    qExpect(ordinary.warnings.size())->toEqual(1);
    qExpect(
        ordinary.warnings.first()
                .message
                .contains(QLL("Format rule end."))
    )->toBeTruthy();
    config.verbose = true;
    const FormatResult verbose = formatter.format(
        text,
        QString(),
        QStringList(),
        config
    );
    qExpect(verbose.error.isEmpty())->toBeTruthy();
    qExpect(verbose.warnings.size())->toEqual(2);
    qExpect(
        verbose.warnings.last().message
    )->toEqual(
        QString(QLL("#: format warning: consider replacing \"Format rule begin:\" with "
            "\"Format rule:\" at line 2 (since it has no \"Format rule end.\" comment)."))
    );
}

void tst_FormatRules::testInlineSettings_shouldWrapOnlyInConfiguredRegion()
{
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("args-wrap");
    const QByteArray call(
            "    sendValues(firstName, secondName, thirdName, fourthName);\n");
    const QByteArray text = "void run()\n"
        "{\n" + call
        + "// Format rule: structure.wrapMax=40\n"
        + call + "}\n";
    const FormatResult result = formatter.format(
        text,
        QString(),
        QStringList(), config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.text.count(call))->toEqual(1);
    qExpect(result.text.contains("    sendValues(\n"))->toBeTruthy();
    const FormatResult again = formatter.format(
        result.text,
        QString(),
        QStringList(), config
    );
    qExpect(again.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(again.error));
    qExpect(again.text)->toEqual(result.text);
}

void tst_FormatRules::testInlineSettings_shouldIsolateConcurrentFiles()
{
#ifdef QT_NO_THREAD
    QSKIP("This build has no thread runner.");
#else
    QTemporaryDir dir;
    qExpect(dir.isValid())->toBeTruthy();
    qExpect(QDir(dir.path()).mkpath(QLL("first")))->toBeTruthy();
    qExpect(QDir(dir.path()).mkpath(QLL("second")))->toBeTruthy();
    const QString firstPath = dir.path() + QLL("/first/source.cpp");
    const QString secondPath = dir.path() + QLL("/second/source.cpp");
    QFile firstConfig(dir.path() + QLL("/first/.formatrc"));
    qExpect(firstConfig.open(QIODevice::WriteOnly))->toBeTruthy();
    qExpect(firstConfig.write("[Structure]\n"
        "target = long\n") > 0)
        ->toBeTruthy();
    firstConfig.close();
    QFile secondConfig(dir.path() + QLL("/second/.formatrc"));
    qExpect(secondConfig.open(QIODevice::WriteOnly))->toBeTruthy();
    qExpect(secondConfig.write("[Structure]\n"
        "target = any\n") > 0)
        ->toBeTruthy();
    secondConfig.close();
    const QByteArray code("int result = (first\n"
        "    + second);\n");
    QFile first(firstPath);
    qExpect(first.open(QIODevice::WriteOnly))->toBeTruthy();
    qExpect(
        first.write("// Format rule: structure.target=any\n" + code) > 0
    )->toBeTruthy();
    first.close();
    QFile second(secondPath);
    qExpect(second.open(QIODevice::WriteOnly))->toBeTruthy();
    qExpect(
        second.write("// Format rule: structure.target=long\n" + code) > 0
    )->toBeTruthy();
    second.close();
    Formatter formatter;
    FormatOptions options;
    options.config.checks << QLL("line-join");
    options.check = true;
    options.jobs = 2;
    QScopedPointer<FormatRunner > runner(
            FormatRunner::create(QLL("thread"), &formatter, options));
    qExpect(runner.isNull())->toBeFalsy();
    const QList<FormatFileResult > results =
        runner->run(QStringList() << firstPath << secondPath);
    qExpect(results.size())->toEqual(2);
    qExpect(results.at(0).error.isEmpty())->toBeTruthy();
    qExpect(results.at(1).error.isEmpty())->toBeTruthy();
    qExpect(results.at(0).changed)->toBeTruthy();
    qExpect(results.at(1).changed)->toBeFalsy();
#endif
}

void tst_FormatRules::testInlineWarnings_shouldRoundTripThroughWorker()
{
#ifdef QT_NO_PROCESS
    QSKIP("This build has no process runner.");
#else
    FormatFileResult source;
    source.path = QString(QLL("sample.cpp"));
    source.warnings << FormatIssue(
        3,
        "format-warning",
        QString(QLL("warning text"))
    );
    const QList<QByteArray > lines = FormatProcessRunner::encode(source)
        .split('\n');
    QList<FormatFileResult > decoded;
    for (int i = 0; i < lines.size(); ++i) {
        FormatProcessRunner::decode(lines.at(i), &decoded);
    }
    qExpect(decoded.size())->toEqual(1);
    qExpect(decoded.first().warnings.size())->toEqual(1);
    qExpect(decoded.first().warnings.first().line)->toEqual(3);
    qExpect(
        decoded.first().warnings.first().message
    )->toEqual(
        source.warnings.first().message
    );
#endif
}

void tst_FormatRules::testInlineSettings_shouldPreserveAdjacentCommentFormatting()
{
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("comment-case");
    const QByteArray text(
        "// ordinary sentence.\n"
            "// Format rule: structure.wrapMax=70\n"
            "// another sentence.\n"
            "int value;\n"
    );
    const FormatResult result = formatter.format(
        text,
        QString(),
        QStringList(), config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.text.contains("// Ordinary sentence.\n"))->toBeTruthy();
    qExpect(result.text.contains("// Format rule: structure.wrapMax=70\n"))
        ->toBeTruthy();
    qExpect(result.text.contains("// Another sentence.\n"))->toBeTruthy();
}

void tst_FormatRules::testInlineSettings_shouldRespectSelectedLines()
{
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("args-wrap");
    const QByteArray call(
            "    sendValues(firstName, secondName, thirdName, fourthName);\n");
    const QByteArray text = "void run()\n"
        "{\n"
        "// Format rule: structure.wrapMax=40\n"
        + call + call + "}\n";
    const FormatResult result = formatter.format(
        text, QString(), QStringList() << QLL("5,5"), config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.text.count(call))->toEqual(1);
    qExpect(result.text.contains("    sendValues(\n"))->toBeTruthy();
    qExpect(result.text.contains("// Format rule: structure.wrapMax=40\n"))
        ->toBeTruthy();
}

void tst_FormatRules::testFormatterAliases_shouldApplyScopesAndWhitespace()
{
    Formatter formatter;
    const QByteArray text(
        "int before;\n"
            "// @ \xc2\xa0" "formatter : structure.wrapMax \t =  66\n"
            "int permanent;\n"
            "// @formatter.push: `structure.wrapMax = 50`\n"
            "int pushed;\n"
            "// @formatter.pop.\n"
            "int popped;\n"
            "// @formatter.begin: structure.wrapMax = 40\n"
            "int begun;\n"
            "// @formatter.end\n"
            "int ended;\n"
            "// @formatter: types.refSuffix = \"  \"\n"
            "int quoted;\n"
            "// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapBegin = \t 41\n"
            "// ```\n"
            "int fenced;\n"
    );
    FormatDocument document(text);
    QString error;
    qExpect(
        document.setInlineConfiguration(FormatConfig(), &error)
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(document.configAt(text.indexOf("int before")).wrapMax)->toEqual(80);
    qExpect(document.configAt(text.indexOf("int permanent")).wrapMax)
        ->toEqual(66);
    qExpect(document.configAt(text.indexOf("int pushed")).wrapMax)->toEqual(50);
    qExpect(document.configAt(text.indexOf("int popped")).wrapMax)->toEqual(66);
    qExpect(document.configAt(text.indexOf("int begun")).wrapMax)->toEqual(40);
    qExpect(document.configAt(text.indexOf("int ended")).wrapMax)->toEqual(66);
    qExpect(
        document.configAt(text.indexOf("int quoted")).refSuffix.text
    )->toEqual(
        QByteArray("  ")
    );
    qExpect(
        document.configAt(text.indexOf("int fenced")).wrapBegin.first()
    )->toEqual(
        41
    );
    Config::Lines quoted;
    quoted.appendCompact("sample.name = \"left  \\\"  right\"");
    qExpect(quoted.text())
        ->toEqual(QByteArray("sample.name=\"left  \\\"  right\""));
}

void tst_FormatRules::testFormatterAliases_shouldProtectDisabledText()
{
    Formatter formatter;
    QString error;
    FormatConfig config;
    config.checks << QLL("line-join") << QLL("comment-case");
    const QByteArray text(
        "void run()\n"
            "{\n"
            "// @formater: off\n"
            "// stays lowercase.\n"
            "int first = (one\n"
            "    + two);\n"
            "// @formatter: off\n"
            "// @formatter: structure.target=any\n"
            "// @formatter.push: structure.wrapMax=50\n"
            "// Format rule: structure.wrapBegin=35\n"
            "// @formatter: on\n"
            "// changes lowercase.\n"
            "int second = (three\n"
            "    + four);\n"
            "// @formatter.end\n"
            "int after;\n"
            "}\n"
    );
    const FormatResult result = formatter.format(
        text,
        QString(),
        QStringList(),
        config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.warnings.isEmpty())->toBeTruthy();
    FormatConfig verboseConfig = config;
    verboseConfig.verbose = true;
    const FormatResult verbose = formatter.format(
        text,
        QString(),
        QStringList(),
        verboseConfig
    );
    qExpect(verbose.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(verbose.error));
    qExpect(verbose.text)->toEqual(result.text);
    qExpect(verbose.warnings.size())->toEqual(3);
    qExpect(verbose.warnings.at(0).line)->toEqual(8);
    qExpect(verbose.warnings.at(1).line)->toEqual(9);
    qExpect(verbose.warnings.at(2).line)->toEqual(10);
    qExpect(verbose.warnings.at(0).message.contains(QLL("applied")))
        ->toBeTruthy();
    qExpect(verbose.warnings.at(1).message.contains(QLL("applied")))
        ->toBeTruthy();
    qExpect(verbose.warnings.at(2).message.contains(QLL("applied")))
        ->toBeTruthy();
    qExpect(result.text.contains("// stays lowercase.\n"))->toBeTruthy();
    qExpect(result.text.contains("int first = (one\n"
        "    + two);"))
        ->toBeTruthy();
    qExpect(result.text.contains("// @formatter: structure.target=any\n"))
        ->toBeTruthy();
    qExpect(result.text.contains("// Changes lowercase.\n"))->toBeTruthy();
    qExpect(result.text.contains("int second = (three + four);"))->toBeTruthy();
    FormatDocument document(text);
    qExpect(
        document.setInlineConfiguration(FormatConfig(), &error)
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(document.configAt(text.indexOf("int second")).wrapMax)->toEqual(50);
    qExpect(document.configAt(text.indexOf("int after")).wrapMax)->toEqual(80);
    qExpect(
        document.configAt(text.indexOf("int after")).wrapBegin.first()
    )->toEqual(
        35
    );
    const FormatResult again = formatter.format(
        result.text,
        QString(),
        QStringList(),
        config
    );
    qExpect(again.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(again.error));
    qExpect(again.text)->toEqual(result.text);
}

void tst_FormatRules::testFormatterAliases_shouldDisableThroughEndOfFile()
{
    Formatter formatter;
    FormatConfig config;
    config.checks = QStringList() << QLL("comment-case");
    const QByteArray text("// @formatter: off\n"
        "// keep lowercase.\n");
    const FormatResult result = formatter.format(
        text,
        QString(),
        QStringList(),
        config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.text)->toEqual(text);
}

void tst_FormatRules::testFormatterAliases_shouldSuppressReportsWhileOff()
{
    Formatter formatter;
    FormatConfig config;
    config.checks = QStringList() << QLL("em-dash");
    const QByteArray text(
        "// @formatter: off\n"
            "// ignored \xe2\x80\x94 text.\n"
            "// @formatter: on\n"
            "// reported \xe2\x80\x94 text.\n"
    );
    const FormatResult result = formatter.format(
        text,
        QString(),
        QStringList(),
        config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.issues.size())->toEqual(1);
    qExpect(result.issues.first().line)->toEqual(4);
}

void tst_FormatRules::testFormatterAliases_shouldWarnForInvalidCommand()
{
    Formatter formatter;
    FormatConfig config;
    config.checks = QStringList() << QLL("line-join");
    const QByteArray text("// @formatter: disable\n"
        "int value;\n");
    const FormatResult result = formatter.format(
        text,
        QString(),
        QStringList(),
        config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.text)->toEqual(text);
    qExpect(result.warnings.size())->toEqual(1);
    qExpect(result.warnings.first().line)->toEqual(1);
    qExpect(result.warnings.first().message.contains(QLL("invalid config")))
        ->toBeTruthy();
    qExpect(result.warnings.first().message.contains(QLL("@formatter: off")))
        ->toBeTruthy();
}

void tst_FormatRules::testFormatterAliases_shouldReportAfterInlineEnable()
{
    Formatter formatter;
    FormatConfig config;
    config.checks = QStringList() << QLL("em-dash");
    const QByteArray text(
        "// @formatter: off\n"
            "const char *first = \"\xe2\x80\x94\"; /* @formatter: on */ "
            "const char *second = \"\xe2\x80\x94\";\n"
    );
    const FormatResult result = formatter.format(
        text,
        QString(),
        QStringList(),
        config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.issues.size())->toEqual(1);
    qExpect(result.issues.first().line)->toEqual(2);
}

void tst_FormatRules::testFormatterAliases_shouldFormatAfterInlineEnable()
{
    Formatter formatter;
    FormatConfig config;
    config.checks = QStringList() << QLL("line-join");
    const QByteArray text(
        "// @formatter: off\n"
            "// @formatter: structure.target=any\n"
            "/* @formatter: on */ int value = (first\n"
            "    + second);\n"
    );
    const FormatResult result = formatter.format(
        text,
        QString(),
        QStringList(),
        config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(
        result.text.contains("/* @formatter: on */ int value = (first + second);")
    )->toBeTruthy();
}

void tst_FormatRules::testSettings_shouldReadInlineIni()
{
    Config::Parser parser(FormatFileConfig::schema());
    QString error;
    qExpect(
        parser.readData(
            "[Structure]\n"
                "target = any\n",
            QLL("inline"),
            &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(parser.code(QLL("structure.target")))
        ->toEqual(QString(QLL("any")));
    qExpect(
        parser.readData(
               "[Structure]\n"
                   "target = invalid\n",
               QLL("inline"),
               &error
           )
    )->toBeFalsy();
    qExpect(error.startsWith(QLL("inline:")))->toBeTruthy();
    Config::Parser defaults(FormatFileConfig::schema());
    Config::LayeredParser inlineParser(defaults);
    qExpect(
        inlineParser.addLines(
            Config::Lines() << "[Structure]" << "target = any"
                << "wrapMax = 90",
                QLL("inline"),
                &error
        )
    )->toBeTruthy();
    qExpect(
        inlineParser.addLines(
            Config::Lines() << "structure.wrapMax=60",
            QLL("inline"),
            &error
        )
    )->toBeTruthy();
    FormatFileConfig settings;
    qExpect(readSettings(inlineParser, &settings))->toBeTruthy();
    qExpect(settings.codeTarget)->toEqual(FormatFileConfig::CodeTargetAny);
    qExpect(settings.wrapMax)->toEqual(60);

    Config::Parser base(FormatFileConfig::schema());
    Config::LayeredParser layers(base);
    const QString origin(QLL("inline"));
    qExpect(
        layers.addLines(
            Config::Lines() << "structure.wrapMax=90",
            origin,
            &error
        )
    )->toBeTruthy();
    qExpect(
        layers.pushLines(
            Config::Lines() << "[Structure]" << "wrapMax = 50",
            origin,
            &error
        )
    )->toBeTruthy();
    qExpect(
        layers.addLines(
            Config::Lines() << "structure.wrapMax=70",
            origin,
            &error
        )
    )->toBeTruthy();

    // A permanent line comes after the open scope; hence it changes that
    // scope's layer too.
    qExpect(layers.code(QLL("structure.wrapMax")))
        ->toEqual(QString(QLL("70")));
    qExpect(
        layers.pushLines(
            Config::Lines() << "structure.wrapMax=40",
            origin,
            &error
        )
    )->toBeTruthy();
    qExpect(layers.code(QLL("structure.wrapMax")))
        ->toEqual(QString(QLL("40")));
    qExpect(
        layers.pushLines(
            Config::Lines() << "structure.wrapMax=bad",
            origin,
            &error
        )
    )->toBeFalsy();
    qExpect(layers.code(QLL("structure.wrapMax")))
        ->toEqual(QString(QLL("40")));
    qExpect(layers.popLines(&error))->toBeTruthy();
    qExpect(layers.code(QLL("structure.wrapMax")))
        ->toEqual(QString(QLL("70")));
    qExpect(layers.popLines(&error))->toBeTruthy();
    qExpect(layers.code(QLL("structure.wrapMax")))
        ->toEqual(QString(QLL("70")));
    qExpect(layers.popLines(&error))->toBeFalsy();
}

void tst_FormatRules::testListAppend()
{
    const QRef<const Config::Schema > schema = FormatFileConfig::schema();
    QString error;
    Config::Parser parser(schema);
    qExpect(parser.readData("[Code]\nmacroBlocks += [CUSTOM]\n",
                            QLL("inline"), &error))->toBeTruthy();
    QStringList names = FormatFileConfig::listItems(parser.code(QLL("code.macroBlocks")));
    qExpect(names.contains(QLL("foreach")))->toBeTruthy();
    qExpect(names.contains(QLL("CUSTOM")))->toBeTruthy();
    qExpect(parser.assign(QLL("code.macroExpand+=on"), &error))->toBeFalsy();

    QTemporaryDir directory;
    QFile file(directory.path() + QLL("/append.ini"));
    qExpect(file.open(QIODevice::WriteOnly))->toBeTruthy();
    file.write("[Code]\nmacroBlocks += [EXTRA]\n");
    file.close();
    Config::Parser first(schema);
    Config::Parser second(schema);
    qExpect(first.assign(QLL("code.macroBlocks=[FIRST]"), &error))->toBeTruthy();
    qExpect(second.assign(QLL("code.macroBlocks=[SECOND]"), &error))->toBeTruthy();
    qExpect(first.readFile(file.fileName(), &error))->toBeTruthy();
    qExpect(second.readFile(file.fileName(), &error))->toBeTruthy();
    qExpect(first.code(QLL("code.macroBlocks")))->toEqual(QString(QLL("FIRST, EXTRA")));
    qExpect(second.code(QLL("code.macroBlocks")))->toEqual(QString(QLL("SECOND, EXTRA")));

    Config::Parser base(schema);
    qExpect(base.assign(QLL("code.macroBlocks=[BASE]"), &error))->toBeTruthy();
    Config::LayeredParser layers(base);
    qExpect(layers.pushLines(Config::Lines() << "code.macroBlocks += [SCOPED]",
                             QLL("inline"), &error))->toBeTruthy();
    qExpect(layers.addLines(Config::Lines() << "code.macroBlocks += [PERMANENT]",
                            QLL("inline"), &error))->toBeTruthy();
    qExpect(layers.code(QLL("code.macroBlocks")))
        ->toEqual(QString(QLL("BASE, SCOPED, PERMANENT")));
    qExpect(layers.popLines(&error))->toBeTruthy();
    qExpect(layers.code(QLL("code.macroBlocks")))
        ->toEqual(QString(QLL("BASE, PERMANENT")));
}

void tst_FormatRules::testLayeredParser_shouldReadIndentedIni()
{
    Config::Parser base(FormatFileConfig::schema());
    Config::LayeredParser layers(base);
    QString error;
    const Config::Lines lines = Config::Lines()
        << " " << "  [Structure]" << "wrapMax = 66";
    qExpect(
        layers.addLines(lines, QLL("inline"), &error)
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(layers.code(QLL("structure.wrapMax")))
        ->toEqual(QString(QLL("66")));
}

/// Tokenizes `text` the way the formatter does, with comment tokens only
/// when `keepComments` is set.
Symbols tst_FormatRules::tokenize(
        const QByteArray & text,
        bool keepComments
    ) const
{
    return qMove(FormatLexer::tokenize(
        text, FormatLexer::Options(keepComments)
    ));
}

/// Formats `text`, the file at `path`, with the rules that `rule` names,
/// joined by commas (every rule for an empty name).
FormatResult tst_FormatRules::formatWith(
        const QString & rule, const QByteArray & text,
        const QString & path
    ) const
{
    Formatter formatter;
    FormatConfig config;
    config.checks = rule.split(QLatin1Char(','), QString::SkipEmptyParts);
    if (rule == QLL("template-close-space")) {
        config.assignments << QString(QLL("structure.typeArgSpace=true"));
    }
    if (rule == QLL("super-typedef")) {
        config.assignments << QString(QLL("structure.typedefSuper=always"));
    }
    if (rule == QLL("replace-types")) {
        config.assignments << QString(QLL("lint.standards=C++11"));
        config.assignments << QString(
            QLL("replace.types.QLatin1String="
                "isLiteral($1) ? \"QLL(%1)\" : null")
        ) << QString(QLL("replace.types.::QLatin1Literal=::QLL"))
            << QString(
                QLL("replace.types.::Dynamic($1)="
                    "isLiteral($1) ? \"::Changed(\" + $1 + \")\" : null")
            ) << QString(QLL("replace.types.::Swap($2,$1)="
                "isLiteral($1) ? \"::Changed(%2, %1)\" : null"))
            << QString(
                QLL("replace.types.::Fallback($1)="
                    "isLiteral($1) ? \"::Changed(\" + $1 + \")\""
                    " : \"::Other(\" + $1 + \")\"")
            ) << QString(QLL("replace.types.::Any*($1)="
                "isLiteral($1) ? \"::New*(\" + $1 + \")\" : null"))
            << QString(QLL("replace.types.::Chain($1)=::Dynamic($1)"))
            << QString(
                QLL("replace.types.::Lazy($1)="
                    "isLiteral($1) ? \"::Changed(\" + $1 + \")\" : $2")
            ) << QString(QLL("replace.types.::Selected($1)="
                "isNew ? \"::Changed(\" + $1 + \")\" : null"))
            << QString(
                QLL("replace.types.::Standard($1)="
                    "hasStd(\"C++11\") ? \"::Changed(\" + $1 + \")\" : null")
            ) << QString(
                QLL("replace.types.::Unconditional($1)=\"::Changed(\" + $1 + \")\"")
            ) << QString(QLL("replace.types.::Pass=$1"))
            << QString(QLL("replace.types.::Leave=null"))
            << QString(
                QLL("replace.types.::std::x::y::z::Old=::std::x::y::z::New")
            ) << QString(QLL("replace.types.::OldClass=::MyClass::create($1)"))
            << QString(QLL("replace.types.::Legacy=::OldClass($2, $1)"))
            << QString(
                QLL("replace.types.::Wide=::Narrow::make(args.join(\", \"))")
            ) << QString(QLL("replace.types.::Tall=::Short::from(args[1], $1)"))
            << QString(
                QLL("replace.types.::Echo=::Out::print(\"$* $@ $1\", $@)")
            ) << QString(QLL("replace.types.::Long=::Many::of($*)"))
            << QString(
                QLL("replace.types.::Sized=::Count::of(args.size, args.at(0))")
            ) << QString(
                QLL("replace.types.::std::x::y::Gadget=::NewClass::create(args.join(\", \"))")
            ) << QString(QLL("replace.types.&::destroy*=::NewClass::dispose*"));
    }
    return formatter.format(text, path, QStringList(), config);
}

/// Handles a condition's name of another case as `[Code] nameMismatch`
/// says: `warn` logs a warning and formats, `error` logs an error and
/// formats with the key's default, and `critical` fails the file, which then
/// keeps its text as it was.
void tst_FormatRules::testNameMismatch_shouldFollowCodeSetting()
{
    const QByteArray message(
        "failed to find the name is-basE-member (maybe is-base-member was meant).");
    const QByteArray text("int a;\n");
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("moc-run-macro");
    config.assignments << QString(QLL("relations.thisMode=is-basE-member"));

    QTest::ignoreMessage(QtWarningMsg, message.constData());
    FormatResult result = qMove(formatter.format(
        text,
        QString(),
        QStringList(),
        config
    ));
    qExpect(result.error)->toBeEmpty();

    config.assignments << QString(QLL("code.nameMismatch=error"));
    QTest::ignoreMessage(QtCriticalMsg,
        QByteArray("Invalid format condition: " + message).constData());
    result = qMove(formatter.format(
        text,
        QString(),
        QStringList(),
        config
    ));
    qExpect(result.error)->toBeEmpty();

    config.assignments << QString(QLL("code.nameMismatch=critical"));
    result = qMove(formatter.format(
        text,
        QString(),
        QStringList(),
        config
    ));
    qExpect(result.error)->toEqual(
        QString(QLL(": [Code] nameMismatch = critical: "))
            + QString::fromLatin1(message)
    );
}

/// Reports a local that a non-const reference names as `[Lint]
/// byRefVariable` says: `warn` as a plain issue, `error` as one for the
/// error output, and `ignore` not at all; its default warns while `[Lint]
/// standards` holds C++11, and a condition may ask `hasStd()` itself.
void tst_FormatRules::testByRefVariable_shouldFollowLintSetting()
{
    const QByteArray text("void f()\n"
        "{\n"
        "    int & first = list[0];\n"
        "}\n");
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("reference-local");
    FormatResult result = qMove(formatter.format(
        text,
        QString(),
        QStringList(),
        config
    ));
    qExpect(result.issues.size())->toEqual(1);
    qExpect(result.issues.at(0).isError)->toBeFalsy();

    FormatConfig errors = config;
    errors.assignments << QString(QLL("lint.byRefVariable=error"));
    result = qMove(formatter.format(
        text,
        QString(),
        QStringList(),
        errors
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.issues.size())->toEqual(1);
    qExpect(result.issues.at(0).isError)->toBeTruthy();

    FormatConfig ignored = config;
    ignored.assignments << QString(QLL("lint.byRefVariable=ignore"));
    result = qMove(formatter.format(
        text,
        QString(),
        QStringList(),
        ignored
    ));
    qExpect(result.issues.size())->toEqual(0);

    // Without C++11, the default reports nothing.
    FormatConfig later = config;
    later.assignments << QString(QLL("lint.standards=c++17"));
    result = qMove(formatter.format(
        text,
        QString(),
        QStringList(),
        later
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.issues.size())->toEqual(0);

    // A condition picks the level by the standards, in any case.
    FormatConfig chosen = config;
    chosen.assignments << QString(QLL("lint.standards=[c++11, C++17]"))
        << QString(
            QLL("lint.byRefVariable=hasStd(\"c++17\") ? error : ignore")
        );
    result = qMove(formatter.format(
        text,
        QString(),
        QStringList(),
        chosen
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.issues.size())->toEqual(1);
    qExpect(result.issues.at(0).isError)->toBeTruthy();
}

/// Lists the lines of the issues of `result` that the rule `rule` reported.
IssueLines tst_FormatRules::issueLines(
        const FormatResult & result,
        const QString & rule
    ) const
{
    IssueLines lines;
    for (int i = 0; i < result.issues.size(); ++i) {
        if (QString::fromLatin1(result.issues.at(i).rule) == rule) {
            lines << result.issues.at(i).line;
        }
    }
    return lines;
}

void tst_FormatRules::testTokenize_shouldDropCommentsByDefault()
{
    const Symbols symbols = qMove(this->tokenize(
        "int a; // one\n"
            "/* two */ int b;\n"
            "#define X 1 // three\n",
        false
    ));
    for (int i = 0; i < symbols.size(); ++i) {
        qExpect(
            symbols.at(i).token != CPP_COMMENT
                && symbols.at(i).token != C_COMMENT
        )->toBeTruthy();
    }
}

void tst_FormatRules::testTokenize_shouldEmitCommentsWhenKept()
{
    const QByteArray text = "int a; // one\n"
        "/* two\n"
        " */ int b;\n"
        "#include \"x.h\" // three\n";
    const Symbols symbols = qMove(this->tokenize(text, true));
    QList<QByteArray > comments;
    for (int i = 0; i < symbols.size(); ++i) {
        const Symbol & symbol = symbols.at(i);
        if (symbol.token == CPP_COMMENT || symbol.token == C_COMMENT) {
            comments << text.mid(symbol.from, symbol.len);
        }
    }
    const QList<QByteArray > expected = QList<QByteArray >()
        << "// one" << "/* two\n"
            " */"
        << "// three";
    qExpect(comments)->toEqual(expected);
}

void tst_FormatRules::testTokenize_shouldKeepRawStringWhole()
{
    const QByteArray text("auto s = R\"tag(a\"b,\n"
        "())tag\";\n"
        "int next;\n");
    const Symbols symbols = this->tokenize(text, true);
    int literals = 0;
    int nextLine = 0;
    for (int i = 0; i < symbols.size(); ++i) {
        const Symbol & symbol = symbols.at(i);
        if (symbol.token == STRING_LITERAL) {
            ++literals;
            qExpect(
                text.mid(symbol.from, symbol.len)
            )->toEqual(
                QByteArray("R\"tag(a\"b,\n"
                    "())tag\"")
            );
        }
        if (symbol.lexem() == "next") {
            nextLine = symbol.lineNum;
        }
    }
    qExpect(literals)->toEqual(1);
    qExpect(nextLine)->toEqual(3);
}

void tst_FormatRules::testDocPrinter_shouldWrapAndAlignGroups()
{
    DocArena doc;
    QVector<const DocNode * > args;
    args.append(doc.text("firstArg"));
    args.append(doc.text("secondArg"));
    const DocNode *argSep = doc.concat(doc.text(","), doc.line());
    const DocNode *call = doc.group(doc.concat(
        doc.text("call("),
        doc.indent(doc.concat(doc.softline(), doc.join(argSep, args))),
        doc.softline(),
        doc.text(");")
    ));

    DocPrinter::Options wide;
    wide.printWidth = 40;
    qExpect(
        DocPrinter::print(call, wide)
    )->toEqual(
        QByteArray("call(firstArg, secondArg);")
    );

    DocPrinter::Options narrow;
    narrow.printWidth = 20;
    qExpect(
        DocPrinter::print(call, narrow)
    )->toEqual(
        QByteArray("call(\n"
            "    firstArg,\n"
            "    secondArg\n"
            ");")
    );
}

void tst_FormatRules::testDocPrinter_shouldFlushLineSuffixBeforeNewline()
{
    DocArena doc;
    const DocNode *tree = doc.concat(
        doc.text("int x = 1"),
        doc.lineSuffix(doc.text(" // note")),
        doc.text(";"),
        doc.hardline()
    );
    qExpect(DocPrinter::print(tree))
        ->toEqual(QByteArray("int x = 1; // note\n"));
}

void tst_FormatRules::testDocPrinter_shouldPackFillAndConditionalGroups()
{
    DocArena doc;
    QVector<const DocNode * > words;
    words.append(doc.text("alpha"));
    words.append(doc.line());
    words.append(doc.text("beta"));
    words.append(doc.line());
    words.append(doc.text("gamma"));
    const DocNode *filled = doc.fill(words);

    DocPrinter::Options opts;
    opts.printWidth = 11;
    qExpect(DocPrinter::print(filled, opts))
        ->toEqual(QByteArray("alpha beta\n"
            "gamma"));

    QVector<const DocNode * > states;
    states.append(doc.text("oneLineVeryLongCall()"));
    states.append(
        doc.concat(doc.text("splitLine("), doc.hardline(), doc.text(")"))
    );
    const DocNode *cond = doc.conditionalGroup(states);
    opts.printWidth = 15;
    qExpect(DocPrinter::print(cond, opts))
        ->toEqual(QByteArray("splitLine(\n"
            ")"));
}

void tst_FormatRules::testDocPrinter_shouldPreserveVerbatimSpan()
{
    DocArena doc;
    const DocNode *tree = doc.concat(
        doc.verbatim("  // kept as-is\n"
            "  int   x=1;"),
        doc.indent(doc.concat(doc.hardline(), doc.text("int y = 2;")))
    );
    qExpect(
        DocPrinter::print(tree)
    )->toEqual(
        QByteArray("  // kept as-is\n"
            "  int   x=1;\n"
            "    int y = 2;")
    );
}

void tst_FormatRules::testAstParser_shouldNotTreatInitializerAsMacroBlock()
{
    FormatDocument document("void run() { Type value{1}; }\n",
                            QString(QLL("source.cpp")));
    AstArena arena;
    const AstParseResult ast = document.buildAst(&arena);
    qExpect(ast.root != Q_NULLPTR)->toBeTruthy();
    QList<const AstNode * > pending;
    pending.append(ast.root);
    while ( ! pending.isEmpty()) {
        const AstNode *node = pending.takeLast();
        qExpect(node->kind == AstNode::MacroBlock)->toBeFalsy();
        for (int i = 0; i < node->children.size(); ++i) {
            pending.append(node->children.at(i));
        }
    }
}

void tst_FormatRules::testAstParser_shouldBuildSyntaxTreeAndAttachComments()
{
    const QByteArray code =
        "// Leading namespace comment.\n"
            "namespace Demo {\n"
            "// Class doc.\n"
            "class Widget {\n"
            "public:\n"
            "    // Control comment.\n"
            "    void paint(int w) {\n"
            "        if (w > 0)\n"
            "            draw(w); // Trailing draw note.\n"
            "    }\n"
            "};\n"
            "}\n";
    FormatDocument doc(
        code,
        QString(QLL("widget.cpp"))
    );
    AstArena arena;
    const AstParseResult ast = doc.buildAst(&arena);
    qExpect(ast.root != Q_NULLPTR)->toBeTruthy();
    qExpect(ast.root->children.size())->toEqual(1);

    const AstNode *ns = ast.root->children.at(0);
    qExpect(ns->kind)->toEqual(AstNode::NamespaceDecl);
    qExpect(ns->name)->toEqual(QByteArray("Demo"));
    qExpect(ast.comments.size())->toEqual(4);
    qExpect(ast.comments.at(0)->placement)->toEqual(AstComment::Leading);
    qExpect(ast.comments.at(0)->followingNode)->toEqual(ns);
    qExpect(ast.comments.at(3)->placement)->toEqual(AstComment::Trailing);
    qExpect(ast.comments.at(3)->trailingHint)->toBeTruthy();
}

void tst_FormatRules::testAstPrinter_shouldFormatAstAndPreserveCommentsAndRanges()
{
    const QByteArray code =
        "// Preserved banner.\n"
            "namespace App\n"
            "{\n"
            "void run()\n"
            "{\n"
            "    if (ready)\n"
            "        step(1, 2);\n"
            "}\n"
            "}\n";
    FormatDocument doc(
        code,
        QString(QLL("app.cpp"))
    );
    AstArena arena;
    AstParseResult ast = doc.buildAst(&arena);
    AstTransforms::Options xformOpts;
    xformOpts.braceControls = true;
    xformOpts.labelNamespaces = true;
    AstTransforms::apply(
        ast.root, &ast.comments, doc.text(), doc.symbols(),
        doc.disabledRanges(), doc.lineRanges(), doc.lineStarts(), xformOpts
    );

    const QByteArray printed = AstPrinter::print(
        ast.root, doc.text(), doc.symbols(), doc.lineStarts(), doc.config()
    );
    qExpect(printed.contains("// Preserved banner."))->toBeTruthy();
    qExpect(printed.contains("// Namespace `App`."))->toBeTruthy();
    qExpect(printed.contains("if (ready) {"))->toBeTruthy();
}

void tst_FormatRules::testAst_shouldScanMultiLanguageComments()
{
    const QByteArray py =
        "def greet():\n"
            "    \"\"\"Says hello cleanly.\"\"\"\n"
            "    # Inline helper note.\n"
            "    return 1\n";
    const QList<FormatComment > pyComments = FormatLexer::scanComments(
        py, FormatLanguage::Python
    );
    qExpect(pyComments.size())->toEqual(2);
    qExpect(pyComments.at(0).kind)->toEqual(FormatComment::BlockDoc);
    qExpect(pyComments.at(1).kind)->toEqual(FormatComment::Line);

    const QByteArray sh =
        "#!/bin/sh\n"
            "# Starts build.\n"
            "echo ok\n";
    const QList<FormatComment > shComments = FormatLexer::scanComments(
        sh, FormatLanguage::Shell
    );
    qExpect(shComments.size())->toEqual(2);
    qExpect(shComments.at(1).kind)->toEqual(FormatComment::Line);

    const QByteArray shell = "printf '%s' \"${value#prefix}\"\n"
        "echo word#suffix\n"
        "echo \"$(printf '#')\"\n"
        "cat <<A <<-'B'\n# First body.\nA\n\t# Second body.\n\tB\n"
        "# Real comment.\n";
    const QList<FormatComment > shellComments = FormatLexer::scanComments(
        shell, FormatLanguage::Shell
    );
    qExpect(shellComments.size())->toEqual(1);
    qExpect(shell.mid(shellComments.at(0).offset, shellComments.at(0).length))
        ->toEqual(QByteArray("# Real comment."));

    const QByteArray qmake = "VALUE = item # explanation\n"
        "# Another comment.\n";
    const QList<FormatComment > qmakeComments = FormatLexer::scanComments(
        qmake, FormatLanguage::Qmake
    );
    qExpect(qmakeComments.size())->toEqual(2);
    qExpect(qmakeComments.at(0).trailing)->toBeTruthy();
    qExpect(qmakeComments.at(1).trailing)->toBeFalsy();

    const QByteArray php = "<p># markup</p>\n<?php\n"
        "#[Route('/')] // Actual comment.\n"
        "$s = \"{$row[\"#\"]}\";\n"
        "$v = <<<'END'\n// Heredoc text.\nEND;\n"
        "# Another comment. ?> # markup\n";
    const QList<FormatComment > phpComments = FormatLexer::scanComments(
        php, FormatLanguage::Php
    );
    qExpect(phpComments.size())->toEqual(2);
    qExpect(php.mid(phpComments.at(0).offset, phpComments.at(0).length))
        ->toEqual(QByteArray("// Actual comment."));
    qExpect(php.mid(phpComments.at(1).offset, phpComments.at(1).length))
        ->toEqual(QByteArray("# Another comment. "));

    const QByteArray rust = "fn find<'a>(s: &'a str) {\n"
        "let raw = r##\"// literal /* text */\"##;\n"
        "/* outer /* nested */ remaining */\n"
        "// Real comment.\n}\n";
    const QList<FormatComment > rustComments = FormatLexer::scanComments(
        rust, FormatLanguage::Rust
    );
    qExpect(rustComments.size())->toEqual(2);
    qExpect(rust.mid(rustComments.at(0).offset, rustComments.at(0).length))
        ->toEqual(QByteArray("/* outer /* nested */ remaining */"));
    qExpect(rust.mid(rustComments.at(1).offset, rustComments.at(1).length))
        ->toEqual(QByteArray("// Real comment."));
}

void tst_FormatRules::testLanguage_shouldIdentifyPhpAndQmake()
{
    qExpect(FormatLanguageInfo::detect(QString(QLL("index.php"))))
        ->toEqual(FormatLanguage::Php);
    qExpect(FormatLanguageInfo::detect(QString(QLL("project.pro"))))
        ->toEqual(FormatLanguage::Qmake);
    qExpect(FormatLanguageInfo::detect(QString(QLL("project.pri"))))
        ->toEqual(FormatLanguage::Qmake);
    qExpect(FormatLanguageInfo::detect(QString(QLL("script.sh"))))
        ->toEqual(FormatLanguage::Shell);
    qExpect(FormatLanguageInfo::detect(QString(QLL("source.rs"))))
        ->toEqual(FormatLanguage::Rust);
    qExpect(FormatLanguageInfo::detect(QString(QLL("script.py"))))
        ->toEqual(FormatLanguage::Python);
    const FormatFileConfig fileConfig;
    qExpect(fileConfig.acceptsFile(QString(QLL("index.php"))))->toBeTruthy();
    qExpect(fileConfig.acceptsFile(QString(QLL("source.rs"))))->toBeTruthy();
    qExpect(fileConfig.acceptsFile(QString(QLL("script.py"))))->toBeTruthy();
    qExpect(fileConfig.acceptsFile(QString(QLL("script.sh"))))->toBeTruthy();
    qExpect(fileConfig.acceptsFile(QString(QLL("project.pri"))))->toBeTruthy();
    qExpect(fileConfig.acceptsFile(QString(QLL("project.pro"))))->toBeTruthy();

    Formatter formatter;
    const QByteArray php = "<?php\n$url='https://example.com';\n?>\n";
    const FormatResult phpResult = formatter.format(
        php, QString(QLL("index.php")), QStringList());
    qExpect(phpResult.error.isEmpty())->toBeTruthy();
    qExpect(phpResult.text)->toEqual(php);
    const QByteArray qmake = "SOURCES += $$PWD/main.cpp\n";
    const FormatResult qmakeResult = formatter.format(
        qmake, QString(QLL("project.pro")), QStringList());
    qExpect(qmakeResult.error.isEmpty())->toBeTruthy();
    qExpect(qmakeResult.text)->toEqual(qmake);
}

void tst_FormatRules::testConditionLayout_shouldUseLanguageOperators()
{
    const FormatDocument qmake("(unix:debug|release)",
                               QString(QLL("project.pri")));
    FormatScopeConditions qmakeConditions(&qmake);
    const FormatConditionLayout qmakeLayout(&qmake, &qmakeConditions);
    const QList<int > qmakeOperators = qmakeLayout.operators(
        0, qmake.symbols().size() - 1);
    qExpect(qmakeOperators.size())->toEqual(2);
    qExpect(qmake.lexem(qmakeOperators.at(0)))->toEqual(QByteArray(":"));
    qExpect(qmake.lexem(qmakeOperators.at(1)))->toEqual(QByteArray("|"));

    const FormatDocument cpp("(unix && debug || release)",
                             QString(QLL("main.cpp")));
    FormatScopeConditions cppConditions(&cpp);
    const FormatConditionLayout cppLayout(&cpp, &cppConditions);
    const QList<int > cppOperators = cppLayout.operators(
        0, cpp.symbols().size() - 1);
    qExpect(cppOperators.size())->toEqual(2);
    qExpect(cpp.lexem(cppOperators.at(0)))->toEqual(QByteArray("&&"));
    qExpect(cpp.lexem(cppOperators.at(1)))->toEqual(QByteArray("||"));
}

void tst_FormatRules::testComments_shouldTellEachKind_data()
{
    QTest::addColumn<QByteArray >("text");
    QTest::addColumn<int >("kind");
    QTest::newRow("line") << QByteArray("// a\n") << int(FormatComment::Line);
    QTest::newRow("triple slash") << QByteArray("/// a\n")
        << int(FormatComment::LineDoc);
    QTest::newRow("slash bang") << QByteArray("//! a\n")
        << int(FormatComment::LineDoc);
    QTest::newRow("four slashes") << QByteArray("//// a\n")
        << int(FormatComment::Line);
    QTest::newRow("block") << QByteArray("/* a */\n")
        << int(FormatComment::Block);
    QTest::newRow("star star") << QByteArray("/** a */\n")
        << int(FormatComment::BlockDoc);
    QTest::newRow("star bang") << QByteArray("/*! a */\n")
        << int(FormatComment::BlockDoc);
    QTest::newRow("empty block") << QByteArray("/**/\n")
        << int(FormatComment::Block);
}

void tst_FormatRules::testComments_shouldTellEachKind()
{
    QFETCH(QByteArray, text);
    QFETCH(int, kind);
    Formatter formatter;
    const FormatDocument document(text);
    qExpect(document.comments().size())->toEqual(1);
    qExpect(int(document.comments().at(0).kind))->toEqual(kind);
    qExpect(document.comments().at(0).offset)->toEqual(0);
    qExpect(document.comments().at(0).length)->toEqual(text.size() - 1);
}

void tst_FormatRules::testComments_shouldTellTrailingFromOwnLine()
{
    Formatter formatter;
    const FormatDocument document(
            "// own\n"
                "int a; // trailing\n"
                "    /* own */ int b;\n");
    qExpect(document.comments().size())->toEqual(3);
    qExpect(document.comments().at(0).trailing)->toBeFalsy();
    qExpect(document.comments().at(1).trailing)->toBeTruthy();
    qExpect(document.comments().at(2).trailing)->toBeFalsy();
}

void tst_FormatRules::testSymbols_shouldLeaveOutCommentsAndWhitespace()
{
    Formatter formatter;
    const QByteArray text = "int /* x */ a; // y\n";
    const FormatDocument document(text);
    QList<QByteArray > lexems;
    for (int i = 0; i < document.symbols().size(); ++i) {
        const Symbol & symbol = document.symbols().at(i);
        lexems << text.mid(symbol.from, symbol.len);
    }
    qExpect(lexems)->toEqual(QList<QByteArray >() << "int" << "a" << ";");
}

void tst_FormatRules::testReplace_shouldDropEditOutsideRanges()
{
    FormatDocument document(
            "int a=1;\n"
                "void f()\n"
                "{\n"
                "    if(!x)\n"
                "        return;\n"
                "}\n");
    document.setLineRanges(LineRanges() << qMakePair(4, 4));
    qExpect(document.isSpanEditable(0, 8))->toBeFalsy();
    qExpect(document.isSpanEditable(document.text().indexOf('!'), 1))
        ->toBeTruthy();

    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("not-space") << QLL("control-braces");
    const FormatResult result = formatter.format(
        document.text(),
        QString(QLL("sample.cpp")),
        QStringList() << QString(QLL("4,4")),
        config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.text.contains("if( ! x)\n"
        "        return;"))->toBeTruthy();
    qExpect(result.text.contains("int a=1;"))->toBeTruthy();
}

void tst_FormatRules::testReplace_shouldDropOverlappingEdit()
{
    FormatDocument document("abcdef\n");
    AstTransformState state;
    state.spanRewrites.append(AstTransformState::SpanRewrite(1, 4, "X"));
    state.spanRewrites.append(AstTransformState::SpanRewrite(4, 4, "Z"));
    AstArena arena;
    const AstParseResult ast = document.buildAst(&arena);
    const QByteArray out = AstPrinter::print(ast.root, state, document);
    qExpect(out)->toEqual(QByteArray("aXZef\n"));

    // Multi-language Python comment formatting works via
    // single-pass comment buffer.
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("comment-case") << QLL("comment-period");
    const FormatResult pyResult = formatter.format(
        "#!/usr/bin/env python3\n"
            "def run():\n"
            "    # normalize this note\n"
            "    return 0\n",
        QString(QLL("tool.py")),
        QStringList(),
        config
    );
    qExpect(pyResult.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(pyResult.error));
    qExpect(pyResult.text.startsWith("#!/usr/bin/env python3\n"))->toBeTruthy();
    qExpect(pyResult.text.contains("# Normalize this note."))->toBeTruthy();
}

void tst_FormatRules::testReplace_shouldQueueBothEditsOrNeither()
{
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("control-braces");
    const QByteArray src(
        "void f(bool ok)\n"
            "{\n"
            "    if (ok)\n"
            "        run();\n"
            "}\n"
    );
    // Selecting only the `if` head line leaves both head and body unbraced.
    const FormatResult headOnly = formatter.format(
        src, QString(QLL("sample.cpp")),
        QStringList() << QString(QLL("3,3")), config
    );
    qExpect(headOnly.text)->toEqual(src);

    // Selecting both head and body lines braces the control
    // statement atomically.
    const FormatResult whole = formatter.format(
        src, QString(QLL("sample.cpp")),
        QStringList() << QString(QLL("3,4")), config
    );
    qExpect(whole.text.contains("if (ok) {\n"
        "        run();\n"
        "    }"))
        ->toBeTruthy();
}

void tst_FormatRules::testApplyEdits_shouldMoveRangesAndIssues()
{
    FormatDocument document(
        "// header note.\n"
            "// next comment\n"
            "void f()\n"
            "{\n"
            "    return;\n"
            "}\n"
    );
    document.setLineRanges(
        LineRanges() << qMakePair(1, 1) << qMakePair(5, 5)
    );
    document.report(
        document.lineStart(5),
        "test-rule",
        QString(QLL("on return"))
    );
    const int offset = document.comments().at(0).offset;
    qExpect(
        document.promoteTrailingComment(
            offset, document.comments().at(0).length,
            document.lineStart(1), "// Promoted.\n"
        )
    )->toBeTruthy();
    qExpect(document.issues().at(0).line)->toEqual(6);
    qExpect(document.isLineSelected(6))->toBeTruthy();
    qExpect(document.isLineSelected(5))->toBeFalsy();
}

void tst_FormatRules::testResolve_shouldFollowGitBlame_data()
{
    QTest::addColumn<QStringList >("specs");
    QTest::addColumn<LineRanges >("ranges");
    QTest::newRow("start,end") << (QStringList() << QString(QLL("2,3")))
        << (LineRanges() << qMakePair(2, 3));
    QTest::newRow("start,") << (QStringList() << QString(QLL("7,")))
        << (LineRanges() << qMakePair(7, 9));
    QTest::newRow(",end") << (QStringList() << QString(QLL(",3")))
        << (LineRanges() << qMakePair(1, 3));
    QTest::newRow("start") << (QStringList() << QString(QLL("8")))
        << (LineRanges() << qMakePair(8, 9));
    QTest::newRow("start,+count") << (QStringList() << QString(QLL("2,+2")))
        << (LineRanges() << qMakePair(2, 3));
    QTest::newRow("start,-count") << (QStringList() << QString(QLL("4,-2")))
        << (LineRanges() << qMakePair(3, 4));
    QTest::newRow("end before start") << (QStringList() << QString(QLL("4,2")))
        << (LineRanges() << qMakePair(2, 4));
    QTest::newRow("regex,+count")
        << (QStringList() << QString(QLL("/return/,+1")))
        << (LineRanges() << qMakePair(3, 3));
    QTest::newRow("regex from previous range")
        << (QStringList() << QString(QLL("1,4")) << QString(QLL("/return/")))
        << (LineRanges() << qMakePair(1, 4) << qMakePair(8, 9));
    QTest::newRow("anchored regex")
        << (QStringList()
            << QString(QLL("6,7"))
            << QString(QLL("^/return/,+1"))
        ) << (LineRanges() << qMakePair(6, 7) << qMakePair(3, 3));
    QTest::newRow("comma in regex")
        << (QStringList() << QString(QLL("/a,b/,+1")))
        << (LineRanges() << qMakePair(5, 5));
    QTest::newRow("funcname") << (QStringList() << QString(QLL(":other")))
        << (LineRanges() << qMakePair(6, 9));
    QTest::newRow("funcname to next")
        << (QStringList() << QString(QLL(":main")))
        << (LineRanges() << qMakePair(1, 5));
}

void tst_FormatRules::testResolve_shouldFollowGitBlame()
{
    QFETCH(QStringList, specs);
    QFETCH(LineRanges, ranges);
    const QList<QByteArray > lines = QByteArray("int main()\n"
        "{\n"
        "    return foo;\n"
        "}\n"
        "// a,b\n"
        "int other()\n"
        "{\n"
        "    return 0;\n"
        "}").split('\n');
    LineRanges resolved;
    QString error;
    qExpect(FormatLineSpec::resolveAll(specs, lines, &resolved, &error))
        ->toBeTruthy();
    qExpect(error)->toBeEmpty();
    qExpect(resolved)->toEqual(ranges);
}

void tst_FormatRules::testFormat_shouldKeepTextWithoutRules()
{
    Formatter formatter;
    const QByteArray text = "int  a ;\n";
    const FormatResult result = qMove(formatter.format(
        text,
        QString(),
        QStringList()
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.changed)->toBeFalsy();
    qExpect(result.text)->toEqual(text);
}

void tst_FormatRules::testFormat_shouldRejectBadRange()
{
    Formatter formatter;
    const FormatResult result = qMove(
        formatter.format(
            "a\n"
                "b\n",
            QString(),
            QStringList() << QString(QLL("3"))
        )
    );
    qExpect(result.error)->toEqualString(QLL("-L 3: file has only 2 lines"));
}

void tst_FormatRules::testEncode_shouldRoundTripThroughDecode()
{
#ifdef QT_NO_PROCESS
    QSKIP("This build has no process runner.");
#else
    FormatFileResult result;
    result.path = QString(QLL("dir with\ttab/a%b.cpp"));
    result.changed = true;
    result.issues
        << FormatIssue(
            3,
            "some-rule",
            QString(QLL("two\n"
                "lines\tand tab"))
        );
    result.issues << FormatIssue(9, "other-rule", QString(QLL("plain")));
    result.issues.last().isError = true;
    result.requests
        << FormatIssue(4, "ask-rule", QString(QLL("regroup")), 6, 70);
    const QList<QByteArray > lines = FormatProcessRunner::encode(result)
        .split('\n');
    QList<FormatFileResult > decoded;
    for (int i = 0; i < lines.size(); ++i) {
        FormatProcessRunner::decode(lines.at(i), &decoded);
    }
    qExpect(decoded.size())->toEqual(1);
    qExpect(decoded.at(0).path)->toEqual(result.path);
    qExpect(decoded.at(0).changed)->toBeTruthy();
    qExpect(decoded.at(0).issues.size())->toEqual(2);
    qExpect(decoded.at(0).issues.at(0).line)->toEqual(3);
    qExpect(decoded.at(0).issues.at(0).rule)->toEqual(QByteArray("some-rule"));
    qExpect(decoded.at(0).issues.at(0).message)
        ->toEqual(result.issues.at(0).message);
    qExpect(decoded.at(0).issues.at(0).isError)->toBeFalsy();
    qExpect(decoded.at(0).issues.at(1).isError)->toBeTruthy();
    qExpect(decoded.at(0).requests.size())->toEqual(1);
    qExpect(decoded.at(0).requests.at(0).line)->toEqual(4);
    qExpect(decoded.at(0).requests.at(0).endLine)->toEqual(6);
    qExpect(decoded.at(0).requests.at(0).columnLimit)->toEqual(70);
    qExpect(decoded.at(0).requests.at(0).rule)->toEqual(QByteArray("ask-rule"));

    // The last line ends the result, which a parent reads as it arrives.
    const QString endPath = FormatProcessRunner::decodeEnd(
        lines.at(lines.size() - 2)
    );
    qExpect(endPath)->toEqual(result.path);
    qExpect(FormatProcessRunner::decodeEnd(lines.at(0)))->toBeEmpty();
#endif
}

void tst_FormatRules::testFix_shouldRewrite_data()
{
    QTest::addColumn<QString >("rule");
    QTest::addColumn<QByteArray >("input");
    QTest::addColumn<QByteArray >("output");

    // Types that `[Replace.types]` maps.
    QTest::newRow("replace-types")
        << QString(QLL("replace-types"))
        << QByteArray(
            "QString s = QLatin1String(\"a\") + QLatin1Literal(\"b\") + QLatin1String(p);\n"
                "bool k = key == QLatin1String(\"c\") || key.startsWith(QLatin1String(\"d\"));\n"
                "QString t = c ? QLatin1String(\"x\") : QLatin1String(\"y\");\n"
        ) << QByteArray(
            "QString s = QLL(\"a\") + QLL(\"b\") + QLatin1String(p);\n"
                "bool k = key == QLL(\"c\") || key.startsWith(QLL(\"d\"));\n"
                "QString t = c ? QLL(\"x\") : QLL(\"y\");\n"
        );
    QTest::newRow("replace-types conditional expressions")
        << QString(QLL("replace-types"))
        << QByteArray(
            "auto a = Dynamic(\"a\") + Dynamic(variable);\n"
                "auto b = Swap(value, \"x\") + Swap(\"x\", value);\n"
                "auto c = QLatin1String(\"one\" \"two\") + QLatin1String(words[i]);\n"
                "auto d = Fallback(x) + AnyThing(\"x\") + Chain(value);\n"
                "auto e = Unconditional(variable) + Selected(variable) + Standard(variable);\n"
                "auto f = Lazy(\"x\") + Lazy(variable);\n"
                "auto g = Chain(/*,*/ \"x\") + Chain(R\"tag(a\",b)tag\");\n"
                "auto h = Pass(Other(value)) + Leave(value);\n"
                "auto i = Pass(Other(\"%1\"));\n"
        ) << QByteArray("auto a = Changed(\"a\") + Dynamic(variable);\n"
            "auto b = Changed(value, \"x\") + Swap(\"x\", value);\n"
            "auto c = QLL(\"one\" \"two\") + QLatin1String(words[i]);\n"
            "auto d = Other(x) + NewThing(\"x\") + Dynamic(value);\n"
            "auto e = Changed(variable) + Changed(variable) + Changed(variable);\n"
            "auto f = Changed(\"x\") + Lazy(variable);\n"
            "auto g = Dynamic(/*,*/ \"x\") + Dynamic(R\"tag(a\",b)tag\");\n"
            "auto h = Other(value) + Leave(value);\n"
            "auto i = Other(\"%1\");\n");
    QTest::newRow("replace-types trailing line comment")
        << QString(QLL("replace-types"))
        << QByteArray(
            "auto a = QLatin1String(\"x\" // comment\n"
                ");\n"
                "auto b = Chain(\"x\" // comment\n"
                ");\n")
        << QByteArray("auto a = QLL(\"x\" // comment\n"
            ");\n"
            "auto b = Changed(\"x\" // comment\n"
            ");\n");
    QTest::newRow("replace-types templates")
        << QString(QLL("replace-types"))
        << QByteArray(
            "Foo *f = OldClass(x + 1);\n"
                "Foo *g = Legacy(p, q);\n"
                "auto w = Wide(1, f(2, 3));\n"
                "auto t = Tall(a, b);\n"
                "auto e = Echo(a, b) + Long(c, d);\n"
                "auto n = Sized(a, b);\n"
                "class OldClass { OldClass(int a); };\n"
        ) << QByteArray("Foo *f = MyClass::create(x + 1);\n"
            "Foo *g = MyClass::create(q);\n"
            "auto w = Narrow::make(1, f(2, 3));\n"
            "auto t = Short::from(b, a);\n"
            "auto e = Out::print(\"$* $@ a\", a, b) + Many::of(c, d);\n"
            "auto n = Count::of(2, a);\n"
            "class OldClass { OldClass(int a); };\n");
    QTest::newRow("replace-types chained lines")
        << QString(QLL("replace-types"))
        << QByteArray(
            "using namespace std::x::y;\n"
                "void f()\n"
                "{\n"
                "    Foo *o = Gadget(1, 2);\n"
                "    Gadget::destroyAll(o);\n"
                "    other::Gadget::destroyAll(o);\n"
                "}\n")
        << QByteArray("using namespace std::x::y;\n"
            "void f()\n"
            "{\n"
            "    Foo *o = NewClass::create(1, 2);\n"
            "    NewClass::disposeAll(o);\n"
            "    other::Gadget::destroyAll(o);\n"
            "}\n");
    QTest::newRow("replace-types scopes")
        << QString(QLL("replace-types"))
        << QByteArray(
            "using namespace std::x::y;\n"
                "QString a = z::Old(\"a\") + ::std::x::y::z::Old(\"b\");\n"
                "namespace std { namespace x { namespace y { namespace z {\n"
                "QString b = Old(\"c\");\n"
                "} } } }\n"
                "QString c = other::Old(\"d\");\n"
        ) << QByteArray("using namespace std::x::y;\n"
            "QString a = z::New(\"a\") + z::New(\"b\");\n"
            "namespace std { namespace x { namespace y { namespace z {\n"
            "QString b = New(\"c\");\n"
            "} } } }\n"
            "QString c = other::Old(\"d\");\n");

    // Macro spelling.
    QTest::newRow("moc-run-macro")
        << QString(QLL("moc-run-macro"))
        << QByteArray("#ifndef QT_MOC_RUN\n"
            "int a;\n"
            "#endif\n")
        << QByteArray("#ifndef Q_MOC_RUN\n"
            "int a;\n"
            "#endif\n");
    // Control statements.
    QTest::newRow("control-braces one line")
        << QString(QLL("control-braces"))
        << QByteArray("void f()\n"
            "{\n"
            "    if (x) return;\n"
            "}\n")
        << QByteArray("void f()\n"
            "{\n"
            "    if (x) { return; }\n"
            "}\n");
    QTest::newRow("control-braces body below")
        << QString(QLL("control-braces"))
        << QByteArray("void f()\n"
            "{\n"
            "    if (x)\n"
            "        a();\n"
            "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (x) {\n"
                "        a();\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("control-braces else")
        << QString(QLL("control-braces"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (x)\n"
                "        a();\n"
                "    else\n"
                "        b();\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    if (x) {\n"
                "        a();\n"
                "    } else {\n"
                "        b();\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("control-braces else if")
        << QString(QLL("control-braces"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (x)\n"
                "        a();\n"
                "    else if (y)\n"
                "        b();\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    if (x) {\n"
                "        a();\n"
                "    } else if (y) {\n"
                "        b();\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("control-braces for")
        << QString(QLL("control-braces"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    for (int i = 0; i < n; ++i)\n"
                "        a(i);\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    for (int i = 0; i < n; ++i) {\n"
                "        a(i);\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("control-braces do")
        << QString(QLL("control-braces"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    do\n"
                "        a();\n"
                "    while (x);\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    do {\n"
                "        a();\n"
                "    } while (x);\n"
                "}\n"
        );
    QTest::newRow("control-braces trailing comment")
        << QString(QLL("control-braces"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    while (x)\n"
                "        a(); // Why.\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    while (x) {\n"
                "        a(); // Why.\n"
                "    }\n"
                "}\n"
        );
    // Logical not.
    QTest::newRow("not-space")
        << QString(QLL("not-space"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (!x) {\n"
                "        a();\n"
                "    }\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if ( ! x) {\n"
                "        a();\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("not-space after an operator")
        << QString(QLL("not-space"))
        << QByteArray("bool b = a &&!c;\n")
        << QByteArray("bool b = a && ! c;\n");
    QTest::newRow("not-space with block comments")
        << QString(QLL("not-space"))
        << QByteArray("bool ready=/* Before. */!/* After. */value;\n")
        << QByteArray("bool ready= /* Before. */ ! /* After. */ value;\n");
    QTest::newRow("not-space keeps a run of signs together")
        << QString(QLL("not-space"))
        << QByteArray("bool b = !!x;\n")
        << QByteArray("bool b = !! x;\n");
    QTest::newRow("not-space leaves the not-equal operator")
        << QString(QLL("not-space"))
        << QByteArray("bool b = a!=c || a != d;\n")
        << QByteArray("bool b = a!=c || a != d;\n");
    QTest::newRow("not-space leaves preprocessor lines")
        << QString(QLL("not-space"))
        << QByteArray("#if !defined(X) && !Y\n"
            "int a;\n"
            "#endif\n")
        << QByteArray("#if !defined(X) && !Y\n"
            "int a;\n"
            "#endif\n");
    QTest::newRow("not-space leaves signs that have their spaces")
        << QString(QLL("not-space"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if ( ! x) {\n"
                "        a();\n"
                "    }\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if ( ! x) {\n"
                "        a();\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("not-space takes the indent as the space in front")
        << QString(QLL("not-space"))
        << QByteArray("bool b =\n"
            "    !y;\n")
        << QByteArray("bool b =\n"
            "    ! y;\n");
    QTest::newRow("not-space leaves the operator name")
        << QString(QLL("not-space"))
        << QByteArray("bool operator!() const;\n")
        << QByteArray("bool operator!() const;\n");
    QTest::newRow("condition-close same line")
        << QString(QLL("condition-close"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (a\n"
                "        && b) {\n"
                "        c();\n"
                "    }\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    if (a\n"
                "        && b\n"
                "    ) {\n"
                "        c();\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("condition-close brace below")
        << QString(QLL("condition-close"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    while (a\n"
                "        || b)\n"
                "    {\n"
                "        c();\n"
                "    }\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    while (a\n"
                "        || b\n"
                "    ) {\n"
                "        c();\n"
                "    }\n"
                "}\n"
        );

    // Operators.
    QTest::newRow("operator-first and")
        << QString(QLL("operator-first"))
        << QByteArray("void f()\n"
            "{\n"
            "    x = a &&\n"
            "        b;\n"
            "}\n")
        << QByteArray("void f()\n"
            "{\n"
            "    x = a\n"
            "        && b;\n"
            "}\n");
    QTest::newRow("operator-first stream")
        << QString(QLL("operator-first"))
        << QByteArray("void f()\n"
            "{\n"
            "    out << a <<\n"
            "        b;\n"
            "}\n")
        << QByteArray("void f()\n"
            "{\n"
            "    out << a\n"
            "        << b;\n"
            "}\n");
    QTest::newRow("operator-first leaves member access")
        << QString(QLL("operator-first"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    value = call(\n"
                "        x\n"
                "    )\n"
                "        .member;\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    value = call(\n"
                "        x\n"
                "    )\n"
                "        .member;\n"
                "}\n"
        );
    QTest::newRow("chain-members-first joins member access")
        << QString(QLL("chain-members-first"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    value = call(\n"
                "        x\n"
                "    )\n"
                "        .member;\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    value = call(\n"
                "        x\n"
                "    ).member;\n"
                "}\n"
        );
    QTest::newRow("init-list-lead")
        << QString(QLL("init-list-lead"))
        << QByteArray("Foo::Foo() :\n"
            "    a(0),\n"
            "    b(0)\n"
            "{\n"
            "}\n")
        << QByteArray("Foo::Foo()\n"
            "    : a(0)\n"
            "    , b(0)\n"
            "{\n"
            "}\n");

    // Spacing.
    QTest::newRow("template-close-space")
        << QString(QLL("template-close-space"))
        << QByteArray(
            "QList<QPair<int, int>> a;\n"
                "QMap<QString, int> m;\n"
                "void f()\n"
                "{\n"
                "    int x = static_cast<int>(y);\n"
                "    if (a < b) {\n"
                "    }\n"
                "}\n"
        ) << QByteArray(
            "QList<QPair<int, int > > a;\n"
                "QMap<QString, int > m;\n"
                "void f()\n"
                "{\n"
                "    int x = static_cast<int >(y);\n"
                "    if (a < b) {\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("reference-space")
        << QString(QLL("reference-space"))
        << QByteArray(
            "void f(const QString &name, QString& out, int &count);\n"
                "void g()\n"
                "{\n"
                "    int x = a &b;\n"
                "    foo(&c);\n"
                "}\n")
        << QByteArray(
            "void f(const QString & name, QString & out, int & count);\n"
                "void g()\n"
                "{\n"
                "    int x = a &b;\n"
                "    foo(&c);\n"
                "}\n"
        );
    QTest::newRow("reference-space with block comments")
        << QString(QLL("reference-space"))
        << QByteArray("void f(const int/* Type. */&/* Name. */value);\n")
        << QByteArray(
            "void f(const int /* Type. */ & /* Name. */ value);\n"
        );
    QTest::newRow("param-wrap")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "void Widget::reload(const QString & name, int id, const QObject *receiver, int x);\n"
                "QSharedPointer<DocumentRepositoryEntry > DocumentRepository::findEntryByName(const QString & name, int id);\n"
        ) << QByteArray("void Widget::reload(\n"
            "        const QString & name,\n"
            "        int id,\n"
            "        const QObject *receiver,\n"
            "        int x);\n"
            "QSharedPointer<DocumentRepositoryEntry > DocumentRepository::findEntryByName(\n"
            "        const QString & name, int id);\n");
    QTest::newRow("param-wrap keep-as-is aligns an argument-free head")
        << QString(QLL("line-join,param-wrap"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapSignatureStyle = keep-as-is\n"
                "// ```\n"
                "void dispatchTransaction(\n"
                "        Handler *handler,\n"
                "        const QString &message,\n"
                "        int retryCount);\n"
        ) << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapSignatureStyle = keep-as-is\n"
                "// ```\n"
                "void dispatchTransaction(Handler *handler,\n"
                "                         const QString &message,\n"
                "                         int retryCount);\n");
    QTest::newRow("param-wrap breaks at the ( before splitting a line group")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "bool Config::Condition::compile(const QString & text, const QStringList & names,\n"
                "                                QStringList *program, QString *error, bool takesPercents)\n"
                "{\n"
                "}\n"
        ) << QByteArray("bool Config::Condition::compile(\n"
            "        const QString & text, const QStringList & names,\n"
            "        QStringList *program, QString *error, bool takesPercents)\n"
            "{\n"
            "}\n");
    QTest::newRow("param-wrap applies joinArgs after a group does not fit")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "void f(const QString & text, const QStringList & names,\n"
                "       QStringList *program, QString *errorMessage, bool takesPercents, int extra);\n"
        ) << QByteArray(
            "void f(\n"
                "        const QString & text, const QStringList & names,\n"
                "        QStringList *program,\n"
                "        QString *errorMessage,\n"
                "        bool takesPercents,\n"
                "        int extra);\n"
        );
    QTest::newRow("param-wrap splits every argument of an ungrouped list")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const Config::Evaluator::CompileContext context(\n"
                "        FormatReplaceTypesContext().names(), &words, Config::NameMismatchError\n"
                "    );\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const Config::Evaluator::CompileContext context(\n"
            "            FormatReplaceTypesContext().names(),\n"
            "            &words,\n"
            "            Config::NameMismatchError);\n"
            "}\n");
    QTest::newRow("param-wrap honors joinArgs when a group splits")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// joinArgs = 2\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const Config::Evaluator::CompileContext context(\n"
                "        FormatReplaceTypesContext().names(), &words, Config::NameMismatchError\n"
                "    );\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// joinArgs = 2\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const Config::Evaluator::CompileContext context(\n"
            "            FormatReplaceTypesContext().names(), &words,\n"
            "            Config::NameMismatchError);\n"
            "}\n");
    QTest::newRow("param-wrap retains custom groups before an overflowing group")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapMax = 72\n"
                "// joinArgs = 2\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const Config::Evaluator::CompileContext context(\n"
                "        FirstArg(), SecondArg(),\n"
                "        FormatReplaceTypesContext().names(), &words, Config::NameMismatchError\n"
                "    );\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapMax = 72\n"
            "// joinArgs = 2\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const Config::Evaluator::CompileContext context(\n"
            "            FirstArg(), SecondArg(),\n"
            "            FormatReplaceTypesContext().names(), &words,\n"
            "            Config::NameMismatchError);\n"
            "}\n");
    QTest::newRow("param-wrap gives each parameter of a one-line list of more than 3 a line")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "bool Config::Condition::compile(const QString & text, const QStringList & names, QStringList *program, QString *error, bool takesPercents);\n"
        ) << QByteArray("bool Config::Condition::compile(\n"
            "        const QString & text,\n"
            "        const QStringList & names,\n"
            "        QStringList *program,\n"
            "        QString *error,\n"
            "        bool takesPercents);\n");
    QTest::newRow("param-wrap one parameter")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "QSharedPointer<DocumentRepositoryEntry > DocumentRepository::findEntryByName(const QString & name);\n"
        ) << QByteArray(
            "QSharedPointer<DocumentRepositoryEntry > DocumentRepository::findEntryByName(\n"
                "        const QString & name);\n"
        );
    QTest::newRow("param-wrap past wrapArgsAt")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "void Widget::reloadEverythingNow(const QString & name, int id, const QObject *receiver);\n"
        ) << QByteArray(
            "void Widget::reloadEverythingNow(const QString & name,\n"
                "                                 int id,\n"
                "                                 const QObject *receiver);\n"
        );
    QTest::newRow("param-wrap operator")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "bool DocumentRepositoryEntryHandle::operator==(const DocumentRepositoryEntryHandle & other) const;\n"
        ) << QByteArray("bool DocumentRepositoryEntryHandle::operator==(\n"
            "        const DocumentRepositoryEntryHandle & other) const;\n");
    QTest::newRow("param-wrap call operator in a class")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "class A\n"
                "{\n"
                "public:\n"
                "    QSharedPointer<DocumentRepositoryEntry > operator()(const QString & name, int id) const;\n"
                "};\n"
        ) << QByteArray("class A\n"
            "{\n"
            "public:\n"
            "    QSharedPointer<DocumentRepositoryEntry > operator()(const QString & name,\n"
            "                                                        int id) const;\n"
            "};\n");
    QTest::newRow("param-wrap conversion operator")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "DocumentRepositoryEntryHandle::operator QSharedPointer<DocumentRepositoryEntry >(int id, int count) const;\n"
        ) << QByteArray(
            "DocumentRepositoryEntryHandle::operator QSharedPointer<DocumentRepositoryEntry >(\n"
                "        int id, int count) const;\n"
        );
    QTest::newRow("param-wrap init list")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "class A : public B\n"
                "{\n"
                "    inline A()\n"
                "        : super(\"name-of-the-rule\", \"A long summary text that runs past eighty columns.\")\n"
                "    {\n"
                "    }\n"
                "    inline A(const char *name, const char *summary, int count) : super(name, summary) {}\n"
                "};\n"
        ) << QByteArray("class A : public B\n"
            "{\n"
            "    inline A()\n"
            "        : super(\"name-of-the-rule\", \"A long summary text that runs past eighty columns.\")\n"
            "    {\n"
            "    }\n"
            "    inline A(const char *name, const char *summary, int count) : super(name, summary) {}\n"
            "};\n");
    QTest::newRow("param-wrap close style with Q_THROWS and ctor list")
        << QString(QLL("param-wrap,init-list-lead"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapSignatureStyle = close\n"
                "// wrapArgsOver = 99\n"
                "// ```\n"
                "class ErrorPacket\n"
                "{\n"
                "public:\n"
                "    inline ErrorPacketPrivate(int subclassId, Packet::PktType type = Packet::Error) Q_THROWS(?) : PacketPrivate(subclassId, type), errorType(ErrorPacket::NoError) {}\n"
                "    inline void myVeryLongNameFunc(int subclassId, Packet::PktType type) Q_THROWS(?) {}\n"
                "    inline void myVeryLongNameFunc2(int subclassId, Packet::PktType type = MyVeryLongDefaultValue) Q_THROWS(?) {}\n"
                "    inline void myVeryLongNameFunc3(int subclassId, Packet::PktType type = MyVeryLongDefaultValueThatEvenAfterWrapHasNoSpace) Q_THROWS(?) {}\n"
                "};\n"
        ) << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapSignatureStyle = close\n"
                "// wrapArgsOver = 99\n"
                "// ```\n"
                "class ErrorPacket\n"
                "{\n"
                "public:\n"
                "    inline ErrorPacketPrivate(int subclassId,\n"
                "                              Packet::PktType type = Packet::Error) Q_THROWS(?)\n"
                "            : PacketPrivate(subclassId, type)\n"
                "            , errorType(ErrorPacket::NoError)\n"
                "    {\n"
                "    }\n"
                "    inline void myVeryLongNameFunc(int subclassId,\n"
                "                                   Packet::PktType type) Q_THROWS(?)\n"
                "    {\n"
                "    }\n"
                "    inline void myVeryLongNameFunc2(\n"
                "            int subclassId,\n"
                "            Packet::PktType type = MyVeryLongDefaultValue\n"
                "        ) Q_THROWS(?)\n"
                "    {\n"
                "    }\n"
                "    inline void myVeryLongNameFunc3(\n"
                "            int subclassId,\n"
                "            Packet::PktType type = MyVeryLongDefaultValueThatEvenAfterWrapHasNoSpace\n"
                "        ) Q_THROWS(?)\n"
                "    {\n"
                "    }\n"
                "};\n");
    QTest::newRow("param-wrap open style with Q_THROWS and ctor list")
        << QString(QLL("param-wrap,init-list-lead"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapSignatureStyle = open\n"
                "// wrapArgsOver = 99\n"
                "// ```\n"
                "class ErrorPacket\n"
                "{\n"
                "public:\n"
                "    inline ErrorPacketPrivate(int subclassId, Packet::PktType type = Packet::Error) Q_THROWS(?) : PacketPrivate(subclassId, type), errorType(ErrorPacket::NoError) {}\n"
                "    inline void myVeryLongNameFunc(int subclassId, Packet::PktType type) Q_THROWS(?) {}\n"
                "};\n"
        ) << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapSignatureStyle = open\n"
                "// wrapArgsOver = 99\n"
                "// ```\n"
                "class ErrorPacket\n"
                "{\n"
                "public:\n"
                "    inline ErrorPacketPrivate(\n"
                "            int subclassId,\n"
                "            Packet::PktType type = Packet::Error\n"
                "        ) Q_THROWS(?)\n"
                "            : PacketPrivate(subclassId, type)\n"
                "            , errorType(ErrorPacket::NoError)\n"
                "    {\n"
                "    }\n"
                "    inline void myVeryLongNameFunc(\n"
                "            int subclassId,\n"
                "            Packet::PktType type\n"
                "        ) Q_THROWS(?)\n"
                "    {\n"
                "    }\n"
                "};\n");
    QTest::newRow("param-wrap counts ctor initializers under wrapArgsOver")
        << QString(QLL("param-wrap,init-list-lead"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapSignatureStyle = close\n"
                "// wrapArgsOver = 3\n"
                "// ```\n"
                "class A\n"
                "{\n"
                "public:\n"
                "    inline A(int x, int y) : m_x(x), m_y(y) {}\n"
                "};\n"
        ) << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapSignatureStyle = close\n"
                "// wrapArgsOver = 3\n"
                "// ```\n"
                "class A\n"
                "{\n"
                "public:\n"
                "    inline A(\n"
                "            int x,\n"
                "            int y\n"
                "        )\n"
                "            : m_x(x)\n"
                "            , m_y(y)\n"
                "    {\n"
                "    }\n"
                "};\n");
    QTest::newRow("param-wrap one-line body")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "class A\n"
                "{\n"
                "    static QByteArray absName(const char *name) { return encodeName(QByteArray(name).split('.')); }\n"
                "};\n"
        ) << QByteArray("class A\n"
            "{\n"
            "    static QByteArray absName(const char *name) { return encodeName(QByteArray(name).split('.')); }\n"
            "};\n");
    QTest::newRow("args-wrap moves a one-line body that then fits")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "class Sheet\n"
                "{\n"
                "public:\n"
                "    inline bool canAppend(int offset) const { return this->canPlace(offset, 0); }\n"
                "    inline bool canPrepend(int offset) const { return this->canPlaceWithin(offset, 0, this->columnCount(), this->rowCount()); }\n"
                "};\n"
        ) << QByteArray("class Sheet\n"
            "{\n"
            "public:\n"
            "    inline bool canAppend(int offset) const\n"
            "    { return this->canPlace(offset, 0); }\n"
            "    inline bool canPrepend(int offset) const { return this->canPlaceWithin(\n"
            "        offset,\n"
            "        0,\n"
            "        this->columnCount(),\n"
            "        this->rowCount()\n"
            "    ); }\n"
            "};\n");
    QTest::newRow("args-wrap call in a control head")
        << QString(QLL("args-wrap,condition-close"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if ( ! this->matchesLast(rootFolder, currentFolder, isLast ? isDirectory : true, &decider)) {\n"
                "        g();\n"
                "    }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if ( ! this->matchesLast(\n"
            "            rootFolder,\n"
            "            currentFolder,\n"
            "            isLast ? isDirectory : true,\n"
            "            &decider\n"
            "        )\n"
            "    ) {\n"
            "        g();\n"
            "    }\n"
            "}\n");
    QTest::newRow("operator-wrap chain before arguments")
        << QString(QLL("operator-wrap,args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    document.setLineRanges(LineRanges() << qMakePair(firstLine, firstLine) << qMakePair(lastLine, lastLine));\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    document.setLineRanges(\n"
            "        LineRanges() << qMakePair(firstLine, firstLine)\n"
            "            << qMakePair(lastLine, lastLine)\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap chain then arguments")
        << QString(QLL("operator-wrap,args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    document.setLineRanges(LineRanges() << qMakePair(1, 1) << qMakePairWhichIsForSomeReasonVeryVeryLong(firstArgumentName, secondArgumentName));\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    document.setLineRanges(\n"
            "        LineRanges() << qMakePair(1, 1)\n"
            "            << qMakePairWhichIsForSomeReasonVeryVeryLong(\n"
            "                firstArgumentName,\n"
            "                secondArgumentName\n"
            "            )\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap inner level only, compact mode")
        << QString(QLL("operator-wrap,args-wrap"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// compact = is-root ? always : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    QTest::newRow(\"process runner\") << (QStringList() << QString(QLL(\"--runner=process\")) << QString(QLL(\"--config\")) << QString(QLL(\"types.refsuffix=none\")));\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// compact = is-root ? always : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    QTest::newRow(\"process runner\") << (QStringList()\n"
            "        << QString(QLL(\"--runner=process\"))\n"
            "        << QString(QLL(\"--config\"))\n"
            "        << QString(QLL(\"types.refsuffix=none\"))\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap inner level only, non-compact mode")
        << QString(QLL("operator-wrap,args-wrap"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// compact = never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    QTest::newRow(\"process runner\") << (QStringList() << QString(QLL(\"--runner=process\")) << QString(QLL(\"--config\")) << QString(QLL(\"types.refsuffix=none\")));\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// compact = never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    QTest::newRow(\"process runner\") << (QStringList()\n"
            "            << QString(QLL(\"--runner=process\"))\n"
            "            << QString(QLL(\"--config\"))\n"
            "            << QString(QLL(\"types.refsuffix=none\"))\n"
            "        );\n"
            "}\n");
    QTest::newRow("operator-wrap outer level too")
        << QString(QLL("operator-wrap,args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    QTest::newRow(\"process runner\") << (SomeOperatorContentThatIsVeryVeryLongAndHenceGetsANewLine() << QString(QLL(\"--runner=process\")) << QString(QLL(\"--config\")));\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    QTest::newRow(\"process runner\")\n"
            "        << (SomeOperatorContentThatIsVeryVeryLongAndHenceGetsANewLine()\n"
            "            << QString(QLL(\"--runner=process\"))\n"
            "            << QString(QLL(\"--config\"))\n"
            "        );\n"
            "}\n");
    QTest::newRow("operator-wrap two outer groups")
        << QString(QLL("operator-wrap,args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    QTest::newRow(\"process runner\") << (QStringList() << QString(QLL(\"--runner=process\")) << QString(QLL(\"--config\"))) << (QStringList() << QString(QLL(\"--runner=thread\")) << QString(QLL(\"--config\")));\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    QTest::newRow(\"process runner\")\n"
            "        << (QStringList()\n"
            "            << QString(QLL(\"--runner=process\"))\n"
            "            << QString(QLL(\"--config\"))\n"
            "        ) << (QStringList()\n"
            "            << QString(QLL(\"--runner=thread\"))\n"
            "            << QString(QLL(\"--config\"))\n"
            "        );\n"
            "}\n");
    QTest::newRow("operator-wrap flat chain")
        << QString(QLL("operator-wrap,args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    QTest::newRow(\"process runner\") << SomeOperatorContentThatIsVeryVeryLongAndHenceGetsANewLine() << QString(QLL(\"--runner=process\")) << QString(QLL(\"--config\"));\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    QTest::newRow(\"process runner\")\n"
            "        << SomeOperatorContentThatIsVeryVeryLongAndHenceGetsANewLine()\n"
            "        << QString(QLL(\"--runner=process\"))\n"
            "        << QString(QLL(\"--config\"));\n"
            "}\n");
    QTest::newRow("args-wrap chain keeps its line groups")
        << QString(QLL("operator-wrap,args-wrap,continuation-indent"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    process.start(QString(QLL(\"git\")), QStringList()\n"
                "                  << QString(QLL(\"-c\")) << QString(QLL(\"user.name=format-test\"))\n"
                "                  << QString(QLL(\"-c\")) << QString(QLL(\"commit.gpgsign=false\"))\n"
                "                  << arguments);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    process.start(QString(QLL(\"git\")), QStringList()\n"
            "                  << QString(QLL(\"-c\")) << QString(QLL(\"user.name=format-test\"))\n"
            "                  << QString(QLL(\"-c\")) << QString(QLL(\"commit.gpgsign=false\"))\n"
            "                  << arguments);\n"
            "}\n");
    QTest::newRow("args-wrap call after an operator steps one level past its line")
        << QString(QLL("operator-wrap,args-wrap,continuation-indent"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const bool ok = first(parser)\n"
                "                    && read(\n"
                "                        parser,\n"
                "                        first,\n"
                "                        second\n"
                "                    );\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const bool ok = first(parser)\n"
            "        && read(\n"
            "            parser,\n"
            "            first,\n"
            "            second\n"
            "        );\n"
            "}\n");
    QTest::newRow("args-wrap brace list gets an item per line")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const char *options[] = { \"-L, --range <range>\", \"--dir <path>\", \"--check\",\n"
                "                              \"--config <setting>\", \"--config-file <file>\",\n"
                "                              \"--qmake <path>\", \"--any-comment\" };\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const char *options[] = {\n"
            "        \"-L, --range <range>\",\n"
            "        \"--dir <path>\",\n"
            "        \"--check\",\n"
            "        \"--config <setting>\",\n"
            "        \"--config-file <file>\",\n"
            "        \"--qmake <path>\",\n"
            "        \"--any-comment\"\n"
            "    };\n"
            "}\n");
    QTest::newRow("args-wrap wrapMistakes never keeps a brace list's stray pair")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapMistakes = never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const char *options[] = { \"-L, --range <range>\",\n"
                "                              \"--dir <path>\", \"--check\",\n"
                "                              \"--qmake <path>\" };\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapMistakes = never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const char *options[] = { \"-L, --range <range>\",\n"
            "                              \"--dir <path>\", \"--check\",\n"
            "                              \"--qmake <path>\" };\n"
            "}\n");
    QTest::newRow("args-wrap keeps a call's stray count")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    report(firstArgumentValue, secondArgumentValue,\n"
                "           thirdArgumentValue, fourthArgumentValue,\n"
                "           aVeryLongFifthArgumentValueName,\n"
                "           sixth, seventh);\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    report(firstArgumentValue, secondArgumentValue,\n"
                "           thirdArgumentValue, fourthArgumentValue,\n"
                "           aVeryLongFifthArgumentValueName,\n"
                "           sixth, seventh);\n"
                "}\n"
        );
    QTest::newRow("args-wrap wrapMistakes cfg.joinArgs wraps a call's stray count")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapMistakes = cfg.joinArgs\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    report(firstArgumentValue, secondArgumentValue,\n"
                "           thirdArgumentValue, fourthArgumentValue,\n"
                "           aVeryLongFifthArgumentValueName,\n"
                "           sixth, seventh);\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapMistakes = cfg.joinArgs\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    report(\n"
            "        firstArgumentValue,\n"
            "        secondArgumentValue,\n"
            "        thirdArgumentValue,\n"
            "        fourthArgumentValue,\n"
            "        aVeryLongFifthArgumentValueName,\n"
            "        sixth,\n"
            "        seventh\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap wrapMistakes average lays a call's stray count out evenly")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapMistakes = is(call) ? average : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    report(firstArgumentValue, secondArgumentValue,\n"
                "           thirdArgumentValue, fourthArgumentValue,\n"
                "           aVeryLongFifthArgumentValueName,\n"
                "           sixth, seventh);\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapMistakes = is(call) ? average : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    report(\n"
            "        firstArgumentValue, secondArgumentValue,\n"
            "        thirdArgumentValue, fourthArgumentValue,\n"
            "        aVeryLongFifthArgumentValueName, sixth,\n"
            "        seventh\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap brace list with a stray pair gets an item per line")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const char *options[] = { \"-L, --range <range>\",\n"
                "                              \"--dir <path>\", \"--check\",\n"
                "                              \"--config <setting>\",\n"
                "                  \"--config-file <file>\",\n"
                "                              \"--qmake <path>\",\n"
                "                              \"--any-comment\" };\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const char *options[] = {\n"
            "        \"-L, --range <range>\",\n"
            "        \"--dir <path>\",\n"
            "        \"--check\",\n"
            "        \"--config <setting>\",\n"
            "        \"--config-file <file>\",\n"
            "        \"--qmake <path>\",\n"
            "        \"--any-comment\"\n"
            "    };\n"
            "}\n");
    QTest::newRow("args-wrap keeps the breaks between string literals")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    QCommandLineOption option(\n"
                "        QStringList() << QString(QLL(\"git\")),\n"
                "        QString(QLL(\"Formats only the lines that the git range changed, in each \"\n"
                "            \"source file it changed.\")),\n"
                "        QString(QLL(\"range\"))\n"
                "    );\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    QCommandLineOption option(\n"
            "        QStringList() << QString(QLL(\"git\")),\n"
            "        QString(QLL(\"Formats only the lines that the git range changed, in each \"\n"
            "            \"source file it changed.\")),\n"
            "        QString(QLL(\"range\"))\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap one-line call of four")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    run(firstArgumentName, secondArgumentName, thirdArgumentName, fourthArgumentNameLong);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    run(\n"
            "        firstArgumentName,\n"
            "        secondArgumentName,\n"
            "        thirdArgumentName,\n"
            "        fourthArgumentNameLong\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap keeps a macro block stable")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    QT_TRY {\n"
                "        if (x)\n"
                "            foo(aaaaaaaaaaaaaaaaaaaa, bbbbbbbbbbbbbbbbbbbb, cccccccccccccccccccc, dddddddddddddddddddd, eeeeeeeeeeeeeeeeeeee);\n"
                "    } QT_CATCH(...) {}\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    QT_TRY {\n"
            "        if (x)\n"
            "            foo(\n"
            "                aaaaaaaaaaaaaaaaaaaa,\n"
            "                bbbbbbbbbbbbbbbbbbbb,\n"
            "                cccccccccccccccccccc,\n"
            "                dddddddddddddddddddd,\n"
            "                eeeeeeeeeeeeeeeeeeee\n"
            "            );\n"
            "    } QT_CATCH(...) {}\n"
            "}\n");
    QTest::newRow("args-wrap gives each argument a line of its own")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    total = combine(firstArgumentName, secondArgumentName, thirdArgumentName, fourthArgumentName,\n"
                "                    fifth, sixth);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    total = combine(\n"
            "        firstArgumentName,\n"
            "        secondArgumentName,\n"
            "        thirdArgumentName,\n"
            "        fourthArgumentName,\n"
            "        fifth,\n"
            "        sixth\n"
            "    );\n"
            "}\n");
    QTest::newRow("param-wrap keeps line groups past wrapArgsAt")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "void Widget::reloadEverythingNow(const QString & name, int id,\n"
                "                                 const QObject *receiver, const char *member);\n"
        ) << QByteArray(
            "void Widget::reloadEverythingNow(const QString & name, int id,\n"
                "                                 const QObject *receiver, const char *member);\n"
        );
    QTest::newRow("param-wrap aligns a misplaced line group list")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "void Widget::reload(const QString & name, int id,\n"
                "        const QObject *receiver, const char *member);\n"
        ) << QByteArray("void Widget::reload(const QString & name, int id,\n"
            "                    const QObject *receiver, const char *member);\n");
    QTest::newRow("param-wrap keeps aligned line groups that fit")
        << QString(QLL("param-wrap"))
        << QByteArray(
            "void Widget::reload(const QString & name, int id,\n"
                "                    const QObject *receiver, const char *member);\n"
        ) << QByteArray("void Widget::reload(const QString & name, int id,\n"
            "                    const QObject *receiver, const char *member);\n");
    QTest::newRow("continuation-indent nested operand")
        << QString(QLL("continuation-indent"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (shellFolder.isEmpty() || ! QFileInfo(shellFolder).isAbsolute()\n"
                "        || shellFolder == workingFolder\n"
                "        || QFileInfo(shellFolder).canonicalFilePath()\n"
                "        != QFileInfo(workingFolder).canonicalFilePath()\n"
                "    ) {\n"
                "        g();\n"
                "    }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if (shellFolder.isEmpty() || ! QFileInfo(shellFolder).isAbsolute()\n"
            "        || shellFolder == workingFolder\n"
            "        || QFileInfo(shellFolder).canonicalFilePath()\n"
            "            != QFileInfo(workingFolder).canonicalFilePath()\n"
            "    ) {\n"
            "        g();\n"
            "    }\n"
            "}\n");
    QTest::newRow("continuation-indent keeps comparison in grouped condition operand")
        << QString(QLL("continuation-indent"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (column <= limit\n"
                "        && (m_document->symbolLine(op + 1)\n"
                "                == m_document->symbolEndLine(operandLast)\n"
                "            || codeTargetAnyAt(\n"
                "                m_document,\n"
                "                m_document->symbols().at(op + 1).from\n"
                "            )\n"
                "        )\n"
                "    ) {\n"
                "    }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if (column <= limit\n"
            "        && (m_document->symbolLine(op + 1)\n"
            "                == m_document->symbolEndLine(operandLast)\n"
            "            || codeTargetAnyAt(\n"
            "                m_document,\n"
            "                m_document->symbols().at(op + 1).from\n"
            "            )\n"
            "        )\n"
            "    ) {\n"
            "    }\n"
            "}\n");
    QTest::newRow("layout repairs comparison in grouped condition operand")
        << QString()
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = long\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (column <= limit\n"
                "        && (m_document->symbolLine(op + 1)\n"
                "            == m_document->symbolEndLine(operandLast)\n"
                "            || codeTargetAnyAt(\n"
                "            m_document,\n"
                "            m_document->symbols().at(op + 1).from\n"
                "            )\n"
                "        )\n"
                "    ) {\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = long\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (column <= limit\n"
            "        && (m_document->symbolLine(op + 1)\n"
            "                == m_document->symbolEndLine(operandLast)\n"
            "            || codeTargetAnyAt(\n"
            "                m_document,\n"
            "                m_document->symbols().at(op + 1).from)\n"
            "        )\n"
            "    ) {\n"
            "    }\n"
            "}\n");
    QTest::newRow("args-wrap keeps a nested call broken under target any")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const FormatResult formatted = this->m_formatter->format(\n"
                "        text,\n"
                "        path,\n"
                "        this->m_options.fileLineSpecs.value(key, this->m_options.lineSpecs),\n"
                "        this->m_options.config,\n"
                "        this->m_options.agent\n"
                "    );\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const FormatResult formatted = this->m_formatter->format(\n"
            "        text,\n"
            "        path,\n"
            "        this->m_options.fileLineSpecs.value(\n"
            "            key,\n"
            "            this->m_options.lineSpecs\n"
            "        ),\n"
            "        this->m_options.config,\n"
            "        this->m_options.agent\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap keeps a nested call broken under target long")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = long\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const FormatResult formatted = this->m_formatter->format(\n"
                "        text,\n"
                "        path,\n"
                "        this->m_options.fileLineSpecs.value(key, this->m_options.lineSpecs),\n"
                "        this->m_options.config,\n"
                "        this->m_options.agent\n"
                "    );\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = long\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const FormatResult formatted = this->m_formatter->format(\n"
            "        text,\n"
            "        path,\n"
            "        this->m_options.fileLineSpecs.value(\n"
            "            key,\n"
            "            this->m_options.lineSpecs\n"
            "        ),\n"
            "        this->m_options.config,\n"
            "        this->m_options.agent\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap indents adjacent string fragments")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    send(\n"
                "        one,\n"
                "        two,\n"
                "        \"alpha\"\n"
                "        \"beta\",\n"
                "        four\n"
                "    );\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    send(\n"
                "        one,\n"
                "        two,\n"
                "        \"alpha\"\n"
                "            \"beta\",\n"
                "        four\n"
                "    );\n"
                "}\n"
        );
    QTest::newRow("args-wrap indents prefixed string fragments")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    send(\n"
                "        one,\n"
                "        two,\n"
                "        u8\"alpha\"\n"
                "        u8\"beta\",\n"
                "        four\n"
                "    );\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    send(\n"
                "        one,\n"
                "        two,\n"
                "        u8\"alpha\"\n"
                "            u8\"beta\",\n"
                "        four\n"
                "    );\n"
                "}\n"
        );
    QTest::newRow("operator-wrap keeps a member call head")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    service.dispatchMessage(firstVeryLongArgumentName, secondVeryLongArgumentName, thirdVeryLongArgumentName, fourthVeryLongArgumentName);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    service.dispatchMessage(\n"
            "        firstVeryLongArgumentName,\n"
            "        secondVeryLongArgumentName,\n"
            "        thirdVeryLongArgumentName,\n"
            "        fourthVeryLongArgumentName\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap keeps a pointer member call head")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    this->broker->publish(firstVeryLongArgumentName, secondVeryLongArgumentName, thirdVeryLongArgumentName, fourthVeryLongArgumentName);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    this->broker->publish(\n"
            "        firstVeryLongArgumentName,\n"
            "        secondVeryLongArgumentName,\n"
            "        thirdVeryLongArgumentName,\n"
            "        fourthVeryLongArgumentName\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap keeps a pointer call head with one argument")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    this->courier->deliver(widget->readLongIdentifierForQueuedNotificationAndStatus());\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    this->courier->deliver(\n"
            "        widget->readLongIdentifierForQueuedNotificationAndStatus()\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap breaks an oversized member call head")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    registryForSynchronizationAcrossIndependentClientsAndServices.publishMessageForEachObserver(item);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    registryForSynchronizationAcrossIndependentClientsAndServices\n"
            "        .publishMessageForEachObserver(item);\n"
            "}\n");
    const QByteArray chainWidths =
        "// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapBegin = 60\n"
            "// wrapMax = 110\n"
            "// operatorPlacement = start\n"
            "// operatorPadding = 0\n"
            "// ```\n";
    QTest::newRow("operator-first wraps a middle call at wrapBegin")
        << QString(QLL("operator-first"))
        << (chainWidths + "void f()\n"
            "{\n"
            "    result = prefix + read(\n"
            "        document, entries.first().first,\n"
            "        entries.first().second\n"
            "    ) + suffix;\n"
            "}\n")
        << (chainWidths + "void f()\n"
            "{\n"
            "    result = prefix + read(\n"
            "        document, entries.first().first,\n"
            "        entries.first().second)\n"
            "    + suffix;\n"
            "}\n");
    const QByteArray paddedChainWidths =
        "// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapBegin = 60\n"
            "// wrapMax = 110\n"
            "// operatorPlacement = start\n"
            "// operatorPadding = 1\n"
            "// ```\n";
    QTest::newRow("operator-first wraps a middle call with extra operator padding")
        << QString(QLL("operator-first"))
        << (paddedChainWidths + "void f()\n"
            "{\n"
            "    result = prefix + read(\n"
            "        document, entries.first().first,\n"
            "        entries.first().second\n"
            "    ) + suffix;\n"
            "}\n")
        << (paddedChainWidths + "void f()\n"
            "{\n"
            "    result = prefix + read(\n"
            "            document, entries.first().first,\n"
            "            entries.first().second)\n"
            "        + suffix;\n"
            "}\n");
    QTest::newRow("operator-first keeps a fitting middle call together")
        << QString(QLL("operator-first"))
        << (chainWidths + "void f()\n"
            "{\n"
            "    result = prefix + read(\n"
            "        document, index\n"
            "    ) + suffix;\n"
            "}\n")
        << (chainWidths
            + "void f()\n"
                "{\n"
                "    result = prefix + read(document, index)\n"
                "    + suffix;\n"
                "}\n"
        );
    QTest::newRow("operator-first keeps a fitting middle call with extra operator padding")
        << QString(QLL("operator-first"))
        << (paddedChainWidths + "void f()\n"
            "{\n"
            "    result = prefix + read(\n"
            "        document, index\n"
            "    ) + suffix;\n"
            "}\n")
        << (paddedChainWidths + "void f()\n"
            "{\n"
            "    result = prefix + read(document, index)\n"
            "        + suffix;\n"
            "}\n");
    QTest::newRow("operator-first aligns a stream chain after a multiline call")
        << QString(QLL("operator-first"))
        << (chainWidths + "void f()\n"
            "{\n"
            "    stream << Record(\n"
            "        firstLongArgumentName,\n"
            "        secondLongArgumentName)\n"
            "        << end;\n"
            "}\n")
        << (chainWidths + "void f()\n"
            "{\n"
            "    stream << Record(\n"
            "        firstLongArgumentName,\n"
            "        secondLongArgumentName)\n"
            "    << end;\n"
            "}\n");
    QTest::newRow("operator-first pads a stream chain after a multiline call")
        << QString(QLL("operator-first"))
        << (paddedChainWidths + "void f()\n"
            "{\n"
            "    stream << Record(\n"
            "        firstLongArgumentName,\n"
            "        secondLongArgumentName)\n"
            "    << end;\n"
            "}\n")
        << (paddedChainWidths + "void f()\n"
            "{\n"
            "    stream << Record(\n"
            "            firstLongArgumentName,\n"
            "            secondLongArgumentName)\n"
            "        << end;\n"
            "}\n");
    QTest::newRow("operator-first keeps ternary branches aligned with middle placement")
        << QString(QLL("operator-first"))
        << QByteArray(
            "// Format rule: structure.operatorPlacement=middle\n"
                "void f()\n"
                "{\n"
                "    result = condition ? read(\n"
                "        value\n"
                "    ) : other;\n"
                "}\n"
        ) << QByteArray("// Format rule: structure.operatorPlacement=middle\n"
            "void f()\n"
            "{\n"
            "    result = condition\n"
            "        ? read(value)\n"
            "        : other;\n"
            "}\n");
    QTest::newRow("operator-first keeps arguments without extra padding when operator starts line")
        << QString(QLL("operator-first"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const bool counted = firstCall(\n"
                "        first, second\n"
                "    )\n"
                "        && readCountOrCondition(\n"
                "                parser, QString(QLL(\"structure.wrapConditionsOver\")),\n"
                "                &fileConfig->wrapConditionsOver,\n"
                "                &fileConfig->wrapConditionsOverCondition, mismatch, error)\n"
                "        && otherCall();\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const bool counted = firstCall(\n"
            "        first, second\n"
            "    )\n"
            "        && readCountOrCondition(\n"
            "            parser, QString(QLL(\"structure.wrapConditionsOver\")),\n"
            "            &fileConfig->wrapConditionsOver,\n"
            "            &fileConfig->wrapConditionsOverCondition, mismatch, error)\n"
            "        && otherCall();\n"
            "}\n");
    QTest::newRow("operator-first keeps nested conditional and additive chains aligned")
        << QString(QLL("operator-first"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    result += prefix\n"
                "        + (first\n"
                "            ? read(\n"
                "                firstLengthyParameterName,\n"
                "                secondLengthyParameterName,\n"
                "                thirdLengthyParameterName\n"
                "            ) : write(\n"
                "                input,\n"
                "                options\n"
                "            )) + (second\n"
                "            ? read(\n"
                "                firstLengthyParameterName,\n"
                "                secondLengthyParameterName,\n"
                "                thirdLengthyParameterName\n"
                "            ) : write(\n"
                "                input,\n"
                "                options\n"
                "            ));\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    result += prefix\n"
            "        + (first\n"
            "            ? read(\n"
            "                firstLengthyParameterName,\n"
            "                secondLengthyParameterName,\n"
            "                thirdLengthyParameterName)\n"
            "            : write(\n"
            "                input,\n"
            "                options\n"
            "            ))\n"
            "        + (second\n"
            "            ? read(\n"
            "                firstLengthyParameterName,\n"
            "                secondLengthyParameterName,\n"
            "                thirdLengthyParameterName)\n"
            "            : write(\n"
            "                input,\n"
            "                options\n"
            "            ));\n"
            "}\n");
    QTest::newRow("operator-first keeps logical operators below closing brackets")
        << QString(QLL("operator-first"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if ((check(\n"
                "        item\n"
                "    ))\n"
                "        || ready\n"
                "    ) {}\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if ((check(\n"
            "        item\n"
            "    ))\n"
            "        || ready\n"
            "    ) {}\n"
            "}\n");
    QTest::newRow("operator-first keeps logical operators below other closing brackets")
        << QString(QLL("operator-first"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (items[\n"
                "        index\n"
                "    ]\n"
                "        || ready) {}\n"
                "    if (Check{\n"
                "        item\n"
                "    }\n"
                "        && ready) {}\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if (items[\n"
            "        index\n"
            "    ]\n"
            "        || ready) {}\n"
            "    if (Check{\n"
            "        item\n"
            "    }\n"
            "        && ready) {}\n"
            "}\n");
    QTest::newRow("args-wrap keeps a short call head with one chain argument")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    view.show(message\n"
                "        + veryLongSuffixForAnExtendedMessageThatKeepsItsOwnLine\n"
                "    );\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    view.show(message\n"
            "        + veryLongSuffixForAnExtendedMessageThatKeepsItsOwnLine\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap keeps a short call head with two arguments")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    view.show(title, message\n"
                "        + veryLongSuffixForAnExtendedMessageThatKeepsItsOwnLine\n"
                "    );\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    view.show(title, message\n"
            "        + veryLongSuffixForAnExtendedMessageThatKeepsItsOwnLine\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap keeps an assigned member call head")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const int value = store->measure(firstExtremelyLongArgumentNameForMeasurement, secondExtremelyLongArgumentNameForMeasurement);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const int value = store->measure(\n"
            "        firstExtremelyLongArgumentNameForMeasurement,\n"
            "        secondExtremelyLongArgumentNameForMeasurement\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap keeps an assigned pointer call head with one argument")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const int value = store->measure(widget->readLongIdentifierForQueuedNotificationAndStatus());\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const int value = store->measure(\n"
            "        widget->readLongIdentifierForQueuedNotificationAndStatus()\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap breaks an assigned call head past wrapBegin")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const int value = registryForSynchronizationAcrossIndependentClients->evaluate(item);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const int value = registryForSynchronizationAcrossIndependentClients\n"
            "        ->evaluate(item);\n"
            "}\n");
    QTest::newRow("operator-wrap keeps chained calls as a chain")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const auto value = store->measure(firstMeasurementRecord, secondMeasurementRecord)->finish();\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const auto value = store\n"
            "        ->measure(firstMeasurementRecord, secondMeasurementRecord)\n"
            "        ->finish();\n"
            "}\n");
    QTest::newRow("condition-wrap aligns comment lines with their operator")
        << QString(QLL("condition-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (a && b\n"
                "  // First line.\n"
                "  // Second line.\n"
                " || c && d) {\n"
                "    }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if (a\n"
            "        && b\n"
            "        // First line.\n"
            "        // Second line.\n"
            "        || c\n"
            "        && d\n"
            "    ) {\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap prefers arithmetic after an early comparison")
        << QString(QLL("condition-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (packet.size() > limits.maximumMessageLength + limits.allowedHeaderLength) {\n"
                "    }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if (packet.size() > limits.maximumMessageLength\n"
            "            + limits.allowedHeaderLength\n"
            "    ) {\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap breaks a comparison past wrapBegin")
        << QString(QLL("condition-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (veryLongCounterNameForTheCurrentNetworkConnectionAndIncomingMessages > limit + extra) {\n"
                "    }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if (veryLongCounterNameForTheCurrentNetworkConnectionAndIncomingMessages\n"
            "            > limit + extra\n"
            "    ) {\n"
            "    }\n"
            "}\n");
    QTest::newRow("continuation-indent condition across directive")
        << QString(QLL("continuation-indent"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (\n"
                "#ifdef FEATURE\n"
                "        ! (a && (first()\n"
                "            || second()))\n"
                "            &&\n"
                "#endif\n"
                "        ready\n"
                "    ) {}\n"
                "}\n")
        << QByteArray("void f()\n"
            "{\n"
            "    if (\n"
            "#ifdef FEATURE\n"
            "        ! (a && (first()\n"
            "            || second()))\n"
            "        &&\n"
            "#endif\n"
            "        ready\n"
            "    ) {}\n"
            "}\n");
    QTest::newRow("continuation-indent reuses parent padding when sub-group ends it")
        << QString(QLL("continuation-indent"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// compact = is-root ? always : never\n"
                "// reusePadding = always\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (\n"
                "#ifdef FEATURE\n"
                "        ! (a && (first()\n"
                "                || second()))\n"
                "            &&\n"
                "#endif\n"
                "        ready\n"
                "    ) {}\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// compact = is-root ? always : never\n"
            "// reusePadding = always\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (\n"
            "#ifdef FEATURE\n"
            "        ! (a && (first()\n"
            "            || second()))\n"
            "        &&\n"
            "#endif\n"
            "        ready\n"
            "    ) {}\n"
            "}\n");
    QTest::newRow("continuation-indent keeps nested step when parent goes on after sub-group")
        << QString(QLL("continuation-indent"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// compact = is-root ? always : never\n"
                "// reusePadding = always\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (\n"
                "#ifdef FEATURE\n"
                "        ! (a && (first()\n"
                "            || second())\n"
                "            && theParentIsGoingOn)\n"
                "            &&\n"
                "#endif\n"
                "        ready\n"
                "    ) {}\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// compact = is-root ? always : never\n"
            "// reusePadding = always\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (\n"
            "#ifdef FEATURE\n"
            "        ! (a && (first()\n"
            "                || second())\n"
            "            && theParentIsGoingOn)\n"
            "        &&\n"
            "#endif\n"
            "        ready\n"
            "    ) {}\n"
            "}\n");
    QTest::newRow("continuation-indent for condition across directive")
        << QString(QLL("continuation-indent"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    for (int i = 0;\n"
                "#ifdef FEATURE\n"
                "        (first() || second())\n"
                "            &&\n"
                "#endif\n"
                "        ready; ++i) {}\n"
                "}\n")
        << QByteArray("void f()\n"
            "{\n"
            "    for (int i = 0;\n"
            "#ifdef FEATURE\n"
            "        (first() || second())\n"
            "        &&\n"
            "#endif\n"
            "        ready; ++i) {}\n"
            "}\n");
    QTest::newRow("continuation-indent expression in call across directive")
        << QString(QLL("continuation-indent"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    use(\n"
                "#ifdef FEATURE\n"
                "        (first() || second())\n"
                "        &&\n"
                "#endif\n"
                "        ready ? one : two);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    use(\n"
            "#ifdef FEATURE\n"
            "        (first() || second())\n"
            "        &&\n"
            "#endif\n"
            "        ready ? one : two);\n"
            "}\n");
    QTest::newRow("operator-wrap plus chain in a call")
        << QString(QLL("operator-wrap,args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    log(QString(QLL(\"first part of the message\")) + someVariableName + QString(QLL(\" and more text\")));\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    log(\n"
            "        QString(QLL(\"first part of the message\"))\n"
            "            + someVariableName\n"
            "            + QString(QLL(\" and more text\"))\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap moves a whole chain argument of a nested call to its own line")
        << QString(QLL("operator-wrap,args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    QVERIFY(this->runGit(root, QStringList() << QString(QLL(\"add\")) << QString(QLL(\".\"))));\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    QVERIFY(\n"
            "        this->runGit(\n"
            "            root,\n"
            "            QStringList() << QString(QLL(\"add\")) << QString(QLL(\".\"))\n"
            "        )\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap keeps the line groups of a chain argument")
        << QString(QLL("args-wrap,continuation-indent"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const QFileInfoList entries = dir.entryInfoList(\n"
                "        QDir::AllEntries | QDir::Hidden\n"
                "            | QDir::System | QDir::NoDotAndDotDot,\n"
                "        QDir::Name\n"
                "    );\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const QFileInfoList entries = dir.entryInfoList(\n"
                "        QDir::AllEntries | QDir::Hidden\n"
                "            | QDir::System | QDir::NoDotAndDotDot,\n"
                "        QDir::Name\n"
                "    );\n"
                "}\n"
        );
    QTest::newRow("args-wrap far column")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const QByteArray input = makeFile(\"firstArgumentText\",\n"
                "                                      \"secondArgumentText\" \"more\");\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const QByteArray input = makeFile(\n"
            "        \"firstArgumentText\",\n"
            "        \"secondArgumentText\" \"more\"\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap four arguments")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapBegin = 45\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    run(firstArgumentName, secondArgumentName,\n"
                "        thirdArgumentName, fourthArgumentName);\n"
                "}\n")
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapBegin = 45\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    run(\n"
                "        firstArgumentName,\n"
                "        secondArgumentName,\n"
                "        thirdArgumentName,\n"
                "        fourthArgumentName\n"
                "    );\n"
                "}\n"
        );
    QTest::newRow("args-wrap argument lines")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const QByteArray input = makeFile(\"firstArgumentText\"\n"
                "                                      \"more\", i < n, count);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const QByteArray input = makeFile(\n"
            "        \"firstArgumentText\"\n"
            "            \"more\",\n"
            "        i < n,\n"
            "        count\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap fits one line")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const QByteArray input = makeFile(\"first\",\n"
                "                                      \"second\", third, fourth);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const QByteArray input = makeFile(\n"
            "        \"first\",\n"
            "        \"second\",\n"
            "        third,\n"
            "        fourth\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap regrouped")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    run(\n"
                "        firstArgumentName, secondArgumentName,\n"
                "        thirdArgumentName, fourthArgumentName\n"
                "    );\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    run(\n"
                "        firstArgumentName, secondArgumentName,\n"
                "        thirdArgumentName, fourthArgumentName\n"
                "    );\n"
                "}\n"
        );
    QTest::newRow("args-wrap near column")
        << QString(QLL("args-wrap"))
        << QByteArray("void f()\n"
            "{\n"
            "    run(first,\n"
            "        second);\n"
            "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    run(first,\n"
                "        second);\n"
                "}\n"
        );
    QTest::newRow("args-wrap one line")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    run(first, second, third, fourth);\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    run(first, second, third, fourth);\n"
                "}\n"
        );
    QTest::newRow("args-wrap one argument")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const QString text = QString(QLL(\"one\"\n"
                "                                     \"two\"));\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const QString text = QString(QLL(\"one\"\n"
                "                                     \"two\"));\n"
                "}\n"
        );
    QTest::newRow("args-wrap long line, short call")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const int total = sum(first, second) + aVeryLongNameThatRunsOn"
                " + another;\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const int total = sum(first, second) + aVeryLongNameThatRunsOn"
            " + another;\n"
            "}\n");
    QTest::newRow("args-wrap long one-line call")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const QByteArray input = makeFile(firstArgumentName,"
                " secondArgumentName);\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const QByteArray input = makeFile(\n"
                "        firstArgumentName,\n"
                "        secondArgumentName\n"
                "    );\n"
                "}\n"
        );
    QTest::newRow("args-wrap four arguments keeps the user's lines")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    run(firstArgumentName, secondArgumentName,\n"
                "        thirdArgumentName, fourthArgumentName);\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    run(firstArgumentName, secondArgumentName,\n"
                "        thirdArgumentName, fourthArgumentName);\n"
                "}\n"
        );
    QTest::newRow("args-wrap control head")
        << QString(QLL("args-wrap,condition-close"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (check(first, second,\n"
                "              third, fourth)) {\n"
                "    }\n"
                "}\n")
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (check(\n"
                "            first,\n"
                "            second,\n"
                "            third,\n"
                "            fourth\n"
                "        )\n"
                "    ) {\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("args-wrap control head, compact")
        << QString(QLL("args-wrap,condition-close"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = always\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (check(first, second,\n"
                "              third, fourth)) {\n"
                "    }\n"
                "}\n")
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = always\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (check(\n"
                "        first,\n"
                "        second,\n"
                "        third,\n"
                "        fourth\n"
                "    )) {\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("args-wrap call in a control head, compact")
        << QString(QLL("args-wrap,condition-close"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// compact = always\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if ( ! this->matchesLast(rootFolder, currentFolder, isLast ? isDirectory : true, &decider)) {\n"
                "        g();\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// compact = always\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if ( ! this->matchesLast(\n"
            "        rootFolder,\n"
            "        currentFolder,\n"
            "        isLast ? isDirectory : true,\n"
            "        &decider\n"
            "    )) {\n"
            "        g();\n"
            "    }\n"
            "}\n");
    QTest::newRow("args-wrap call in a control head, compact unless complex")
        << QString(QLL("args-wrap,condition-close"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// compact = ! is-complex ? always : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if ( ! FormatTypeMapping::replacement(\n"
                "        config.replaceTypes,\n"
                "        mapping,\n"
                "        capture,\n"
                "        arguments,\n"
                "        bound,\n"
                "        &context,\n"
                "        &head,\n"
                "        &call,\n"
                "        &error\n"
                "    )) {\n"
                "        g();\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// compact = ! is-complex ? always : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if ( ! FormatTypeMapping::replacement(\n"
            "        config.replaceTypes,\n"
            "        mapping,\n"
            "        capture,\n"
            "        arguments,\n"
            "        bound,\n"
            "        &context,\n"
            "        &head,\n"
            "        &call,\n"
            "        &error\n"
            "    )) {\n"
            "        g();\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap overflowing comparison is complex under ! is-complex")
        << QString(QLL("condition-wrap,condition-close"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = ! is-complex ? always : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (ok && (ready && veryLongLeftOperandExpression(firstArg, secondArg) == veryLongRightOperandExpression())) {\n"
                "        g();\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = ! is-complex ? always : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (ok\n"
            "        && (ready\n"
            "            && veryLongLeftOperandExpression(firstArg, secondArg)\n"
            "                == veryLongRightOperandExpression()\n"
            "        )\n"
            "    ) {\n"
            "        g();\n"
            "    }\n"
            "}\n");
    QTest::newRow("args-wrap declaration")
        << QString(QLL("args-wrap"))
        << QByteArray(
            "void run(int first, int second,\n"
                "         int third, int fourth);\n"
        ) << QByteArray(
            "void run(int first, int second,\n"
                "         int third, int fourth);\n"
        );
    QTest::newRow("comment-period bare rule")
        << QString(QLL("comment-period"))
        << QByteArray(
            "// ---------------------------------------------------------------------------\n"
                "int a;\n"
        ) << QByteArray(
            "// ---------------------------------------------------------------------------\n"
                "int a;\n"
        );
    QTest::newRow("comment-period inline label")
        << QString(QLL("comment-period"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    write(data, /*endStream*/ true);\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    write(data, /*endStream*/ true);\n"
                "}\n"
        );
    QTest::newRow("continuation-indent")
        << QString(QLL("continuation-indent"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    out << a\n"
                "      << b;\n"
                "    if (x\n"
                "            || (y\n"
                "        && z)\n"
                "    ) {\n"
                "    }\n"
                "    call(a,\n"
                "         b\n"
                "         + c);\n"
                "    int t[] = { 1,\n"
                "                -2 };\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    out << a\n"
                "        << b;\n"
                "    if (x\n"
                "        || (y\n"
                "            && z)\n"
                "    ) {\n"
                "    }\n"
                "    call(a,\n"
                "         b\n"
                "         + c);\n"
                "    int t[] = { 1,\n"
                "                -2 };\n"
                "}\n"
        );
    QTest::newRow("comment-case one word")
        << QString(QLL("comment-case"))
        << QByteArray(
            "static const char t[] = {\n"
                "    // ....opti\n"
                "    0x01,\n"
                "    // ons....h\n"
                "    0x02\n"
                "};\n"
        ) << QByteArray(
            "static const char t[] = {\n"
                "    // ....opti\n"
                "    0x01,\n"
                "    // ons....h\n"
                "    0x02\n"
                "};\n"
        );
    QTest::newRow("comment-period one word")
        << QString(QLL("comment-period"))
        << QByteArray(
            "static const char t[] = {\n"
                "    // ....opti\n"
                "    0x01,\n"
                "    // ons....h\n"
                "    0x02\n"
                "};\n"
        ) << QByteArray(
            "static const char t[] = {\n"
                "    // ....opti\n"
                "    0x01,\n"
                "    // ons....h\n"
                "    0x02\n"
                "};\n"
        );
    QTest::newRow("trailing-comment table marker")
        << QString(QLL("trailing-comment"))
        << QByteArray(
            "// The rows of the table; format: table.\n"
                "static const char *t[] = {\n"
                "    \"a\", // first entry here\n"
                "    \"b\" // second one\n"
                "};\n"
        ) << QByteArray(
            "// The rows of the table; format: table.\n"
                "static const char *t[] = {\n"
                "    \"a\", // first entry here\n"
                "    \"b\" // second one\n"
                "};\n"
        );
    QTest::newRow("comment-period table marker")
        << QString(QLL("comment-period"))
        << QByteArray(
            "// The rows of the table; format: table.\n"
                "static const char *t[] = {\n"
                "    \"a\", // first entry here\n"
                "    \"b\" // second one\n"
                "};\n"
        ) << QByteArray(
            "// The rows of the table; format: table.\n"
                "static const char *t[] = {\n"
                "    \"a\", // first entry here\n"
                "    \"b\" // second one\n"
                "};\n"
        );
    QTest::newRow("outline-this realigns arguments")
        << QString(QLL("outline-this"))
        << QByteArray(
            "class W\n"
                "{\n"
                "    void report(int a, int b);\n"
                "};\n"
                "void W::f()\n"
                "{\n"
                "    report(1,\n"
                "           2);\n"
                "}\n"
        ) << QByteArray(
            "class W\n"
                "{\n"
                "    void report(int a, int b);\n"
                "};\n"
                "void W::f()\n"
                "{\n"
                "    this->report(1,\n"
                "                 2);\n"
                "}\n"
        );
    QTest::newRow("init-list-lead aligns commas")
        << QString(QLL("init-list-lead"))
        << QByteArray("Foo::Foo()\n"
            "    : a(0),\n"
            "      b(0)\n"
            "{\n"
            "}\n")
        << QByteArray("Foo::Foo()\n"
            "    : a(0)\n"
            "    , b(0)\n"
            "{\n"
            "}\n");
    QTest::newRow("operator-first keeps directives")
        << QString(QLL("operator-first"))
        << QByteArray(
            "template <class T> struct is_pod\n"
                " : integral_constant<bool, (is_integral<T>::value ||\n"
                "                            is_floating_point<T>::value ||\n"
                "#if !defined(_MSC_VER)\n"
                "                            is_enum<T>::value ||\n"
                "#endif\n"
                "                            is_pointer<T>::value)> { };\n"
        ) << QByteArray("template <class T> struct is_pod\n"
            " : integral_constant<bool, (is_integral<T>::value\n"
            "                            || is_floating_point<T>::value ||\n"
            "#if !defined(_MSC_VER)\n"
            "                            is_enum<T>::value ||\n"
            "#endif\n"
            "                            is_pointer<T>::value)> { };\n");
    QTest::newRow("code-backticks leaves templates")
        << QString(QLL("code-backticks"))
        << QByteArray("// Note that std::pair<T,U> is no POD.\n"
            "int a;\n")
        << QByteArray("// Note that std::pair<T,U> is no POD.\n"
            "int a;\n");
    QTest::newRow("inline-keyword after macros")
        << QString(QLL("inline-keyword"))
        << QByteArray(
            "class A\n"
                "{\n"
                "    inline int a() const { return 1; }\n"
                "    Q_SKIP_UNUSED\n"
                "    Q_ALWAYS_INLINE_T void b() { }\n"
                "    Q_SKIP_UNUSED\n"
                "    void c() { }\n"
                "};\n"
        ) << QByteArray(
            "class A\n"
                "{\n"
                "    inline int a() const { return 1; }\n"
                "    Q_SKIP_UNUSED\n"
                "    Q_ALWAYS_INLINE_T void b() { }\n"
                "    Q_SKIP_UNUSED\n"
                "    inline void c() { }\n"
                "};\n"
        );
    QTest::newRow("outline-this keeps locals and macro arguments")
        << QString(QLL("outline-this"))
        << QByteArray(
            "class W\n"
                "{\n"
                "    int y;\n"
                "    int m;\n"
                "    int end() const;\n"
                "    void f();\n"
                "};\n"
                "void W::f()\n"
                "{\n"
                "    int a, y, m;\n"
                "    y = m;\n"
                "    for (int i = 0, end = 2; i < end; ++i) {\n"
                "    }\n"
                "    g(QT_PREPEND_NAMESPACE(end)(1));\n"
                "    connect(a, SIGNAL(end()), b, SLOT(end()));\n"
                "}\n"
        ) << QByteArray(
            "class W\n"
                "{\n"
                "    int y;\n"
                "    int m;\n"
                "    int end() const;\n"
                "    void f();\n"
                "};\n"
                "void W::f()\n"
                "{\n"
                "    int a, y, m;\n"
                "    y = m;\n"
                "    for (int i = 0, end = 2; i < end; ++i) {\n"
                "    }\n"
                "    g(QT_PREPEND_NAMESPACE(end)(1));\n"
                "    connect(a, SIGNAL(end()), b, SLOT(end()));\n"
                "}\n"
        );
    QTest::newRow("outline-this leaves a lambda without captures")
        << QString(QLL("outline-this"))
        << QByteArray(
            "class W\n"
                "{\n"
                "public:\n"
                "    void run();\n"
                "    int size(int a) const;\n"
                "private:\n"
                "    int m_x;\n"
                "};\n"
                "void W::run()\n"
                "{\n"
                "    m_x = 0;\n"
                "    auto f = [](int a) { return size(a); };\n"
                "}\n"
        ) << QByteArray(
            "class W\n"
                "{\n"
                "public:\n"
                "    void run();\n"
                "    int size(int a) const;\n"
                "private:\n"
                "    int m_x;\n"
                "};\n"
                "void W::run()\n"
                "{\n"
                "    this->m_x = 0;\n"
                "    auto f = [](int a) { return size(a); };\n"
                "}\n"
        );
    QTest::newRow("outline-this reaches through a lambda that captures this")
        << QString(QLL("outline-this"))
        << QByteArray(
            "class W\n"
                "{\n"
                "public:\n"
                "    void run();\n"
                "    int size(int a) const;\n"
                "private:\n"
                "    int m_x;\n"
                "};\n"
                "void W::run()\n"
                "{\n"
                "    m_x = 0;\n"
                "    auto f = [this](int a) { return size(a); };\n"
                "}\n"
        ) << QByteArray("class W\n"
            "{\n"
            "public:\n"
            "    void run();\n"
            "    int size(int a) const;\n"
            "private:\n"
            "    int m_x;\n"
            "};\n"
            "void W::run()\n"
            "{\n"
            "    this->m_x = 0;\n"
            "    auto f = [this](int a) { return this->size(a); };\n"
            "}\n");
    QTest::newRow("outline-this reaches through a lambda that captures by copy")
        << QString(QLL("outline-this"))
        << QByteArray(
            "class W\n"
                "{\n"
                "public:\n"
                "    void run();\n"
                "    int size(int a) const;\n"
                "private:\n"
                "    int m_x;\n"
                "};\n"
                "void W::run()\n"
                "{\n"
                "    m_x = 0;\n"
                "    auto f = [=](int a) { return size(a); };\n"
                "}\n"
        ) << QByteArray("class W\n"
            "{\n"
            "public:\n"
            "    void run();\n"
            "    int size(int a) const;\n"
            "private:\n"
            "    int m_x;\n"
            "};\n"
            "void W::run()\n"
            "{\n"
            "    this->m_x = 0;\n"
            "    auto f = [=](int a) { return this->size(a); };\n"
            "}\n");
    QTest::newRow("outline-this reaches through a lambda that captures by reference")
        << QString(QLL("outline-this"))
        << QByteArray(
            "class W\n"
                "{\n"
                "public:\n"
                "    void run();\n"
                "    int size(int a) const;\n"
                "private:\n"
                "    int m_x;\n"
                "};\n"
                "void W::run()\n"
                "{\n"
                "    m_x = 0;\n"
                "    auto f = [&](int a) { return size(a); };\n"
                "}\n"
        ) << QByteArray("class W\n"
            "{\n"
            "public:\n"
            "    void run();\n"
            "    int size(int a) const;\n"
            "private:\n"
            "    int m_x;\n"
            "};\n"
            "void W::run()\n"
            "{\n"
            "    this->m_x = 0;\n"
            "    auto f = [&](int a) { return this->size(a); };\n"
            "}\n");
    QTest::newRow("outline-this leaves a lambda that captures a variable by reference")
        << QString(QLL("outline-this"))
        << QByteArray(
            "class W\n"
                "{\n"
                "public:\n"
                "    void run();\n"
                "    int size(int a) const;\n"
                "private:\n"
                "    int m_x;\n"
                "};\n"
                "void W::run()\n"
                "{\n"
                "    m_x = 0;\n"
                "    auto f = [&n](int a) { return size(a); };\n"
                "}\n"
        ) << QByteArray("class W\n"
            "{\n"
            "public:\n"
            "    void run();\n"
            "    int size(int a) const;\n"
            "private:\n"
            "    int m_x;\n"
            "};\n"
            "void W::run()\n"
            "{\n"
            "    this->m_x = 0;\n"
            "    auto f = [&n](int a) { return size(a); };\n"
            "}\n");
    QTest::newRow("inline-keyword after a flags macro")
        << QString(QLL("inline-keyword"))
        << QByteArray(
            "class A\n"
                "{\n"
                "    enum F { X = 1 };\n"
                "    Q_DECLARE_FLAGS(Fs, F)\n"
                "    inline int a() const { return 1; }\n"
                "    int b() const { return 2; }\n"
                "};\n"
        ) << QByteArray(
            "class A\n"
                "{\n"
                "    enum F { X = 1 };\n"
                "    Q_DECLARE_FLAGS(Fs, F)\n"
                "    inline int a() const { return 1; }\n"
                "    inline int b() const { return 2; }\n"
                "};\n"
        );
    QTest::newRow("inline-keyword head cut by a directive")
        << QString(QLL("inline-keyword"))
        << QByteArray(
            "class A\n"
                "{\n"
                "    inline A()\n"
                "        : a(0),\n"
                "#ifdef X\n"
                "        b(1),\n"
                "#endif\n"
                "        c(2) {}\n"
                "    int a, b, c;\n"
                "};\n"
        ) << QByteArray(
            "class A\n"
                "{\n"
                "    inline A()\n"
                "        : a(0),\n"
                "#ifdef X\n"
                "        b(1),\n"
                "#endif\n"
                "        c(2) {}\n"
                "    int a, b, c;\n"
                "};\n"
        );
    QTest::newRow("inline-keyword after a macro and an access specifier")
        << QString(QLL("inline-keyword"))
        << QByteArray(
            "class P : public QObjectPrivate\n"
                "{\n"
                "    Q_DECLARE_PUBLIC(Model)\n\n"
                "public:\n"
                "    P() : x(0) {}\n"
                "    inline int y() const { return 1; }\n"
                "    int x;\n"
                "};\n"
        ) << QByteArray(
            "class P : public QObjectPrivate\n"
                "{\n"
                "    Q_DECLARE_PUBLIC(Model)\n\n"
                "public:\n"
                "    inline P() : x(0) {}\n"
                "    inline int y() const { return 1; }\n"
                "    int x;\n"
                "};\n"
        );
    QTest::newRow("inline-keyword treats an override like any function by default")
        << QString(QLL("inline-keyword"))
        << QByteArray(
            "class A\n"
                "{\n"
                "    inline int a() const { return 1; }\n"
                "    inline bool b() const Q_DECL_OVERRIDE { return true; }\n"
                "    void c() override { }\n"
                "};\n"
        ) << QByteArray("class A\n"
            "{\n"
            "    inline int a() const { return 1; }\n"
            "    inline bool b() const Q_DECL_OVERRIDE { return true; }\n"
            "    inline void c() override { }\n"
            "};\n");
    QTest::newRow("inline-keyword keeps the parameters lined up as it adds inline")
        << QString(QLL("inline-keyword"))
        << QByteArray(
            "class D\n"
                "{\n"
                "    inline int a() const { return 1; }\n"
                "    bool check(const QString &name,\n"
                "               bool *value) const\n"
                "    {\n"
                "        return true;\n"
                "    }\n"
                "};\n"
        ) << QByteArray("class D\n"
            "{\n"
            "    inline int a() const { return 1; }\n"
            "    inline bool check(const QString &name,\n"
            "                      bool *value) const\n"
            "    {\n"
            "        return true;\n"
            "    }\n"
            "};\n");
    QTest::newRow("one-statement")
        << QString(QLL("one-statement"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    a(); b();\n"
                "    for (i = 0; i < n; ++i) {\n"
                "    }\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    a();\n"
                "    b();\n"
                "    for (i = 0; i < n; ++i) {\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("one-statement with a block comment")
        << QString(QLL("one-statement"))
        << QByteArray("void f()\n"
            "{\n"
            "    a(); /* Note. */ b();\n"
            "}\n")
        << QByteArray("void f()\n"
            "{\n"
            "    a(); /* Note. */\n"
            "    b();\n"
            "}\n");
    QTest::newRow("super-typedef access first")
        << QString(QLL("super-typedef"))
        << QByteArray(
            "class Foo : public Bar\n"
                "{\n"
                "public:\n"
                "    void f();\n"
                "};\n")
        << QByteArray(
            "class Foo : public Bar\n"
                "{\n"
                "    typedef Bar super;\n"
                "public:\n"
                "    void f();\n"
                "};\n"
        );
    QTest::newRow("super-typedef no base")
        << QString(QLL("super-typedef"))
        << QByteArray(
            "class A\n"
                "{\n"
                "private:\n"
                "    class B\n"
                "    {\n"
                "        int b;\n"
                "    };\n"
                "};\n"
        ) << QByteArray(
            "class A\n"
                "{\n"
                "private:\n"
                "    class B\n"
                "    {\n"
                "        int b;\n"
                "    };\n"
                "};\n"
        );
    QTest::newRow("super-typedef empty class")
        << QString(QLL("super-typedef"))
        << QByteArray("class Petal : public Seed\n"
            "{\n"
            "};\n")
        << QByteArray(
            "class Petal : public Seed\n"
                "{\n"
                "    typedef Seed super;\n"
                "};\n"
        );
    QTest::newRow("super-typedef inline class")
        << QString(QLL("super-typedef"))
        << QByteArray("class Petal : public Seed {};\n")
        << QByteArray(
            "class Petal : public Seed { typedef Seed super; };\n"
        );
    QTest::newRow("super-typedef multiline base")
        << QString(QLL("super-typedef"))
        << QByteArray(
            "class Petal : public Box<\n"
                "    Seed\n"
                ">\n"
                "{\n"
                "public:\n"
                "};\n")
        << QByteArray(
            "class Petal : public Box<\n"
                "    Seed\n"
                ">\n"
                "{\n"
                "    typedef Box< Seed > super;\n"
                "public:\n"
                "};\n"
        );
    QTest::newRow("super-typedef base comment")
        << QString(QLL("super-typedef"))
        << QByteArray(
            "class Petal : public Box< // A seed.\n"
                "    Seed>\n"
                "{\n"
                "public:\n"
                "};\n"
        ) << QByteArray(
            "class Petal : public Box< // A seed.\n"
                "    Seed>\n"
                "{\n"
                "    typedef Box< Seed> super;\n"
                "public:\n"
                "};\n"
        );
    QTest::newRow("super-typedef after Q_OBJECT")
        << QString(QLL("super-typedef"))
        << QByteArray(
            "class Foo : public QObject\n"
                "{\n"
                "    Q_OBJECT\n"
                "public:\n"
                "};\n")
        << QByteArray(
            "class Foo : public QObject\n"
                "{\n"
                "    Q_OBJECT\n"
                "    typedef QObject super;\n"
                "public:\n"
                "};\n"
        );

    // Classes.
    QTest::newRow("outline-this")
        << QString(QLL("outline-this"))
        << QByteArray(
            "class W\n"
                "{\n"
                "public:\n"
                "    void run();\n"
                "    int size() const;\n"
                "    static int count();\n"
                "private:\n"
                "    int m_x;\n"
                "};\n"
                "void W::run()\n"
                "{\n"
                "    m_x = size() + count();\n"
                "    int y = 0;\n"
                "    other.m_x = y;\n"
                "}\n"
                "int W::count()\n"
                "{\n"
                "    return size();\n"
                "}\n"
        ) << QByteArray(
            "class W\n"
                "{\n"
                "public:\n"
                "    void run();\n"
                "    int size() const;\n"
                "    static int count();\n"
                "private:\n"
                "    int m_x;\n"
                "};\n"
                "void W::run()\n"
                "{\n"
                "    this->m_x = this->size() + count();\n"
                "    int y = 0;\n"
                "    other.m_x = y;\n"
                "}\n"
                "int W::count()\n"
                "{\n"
                "    return size();\n"
                "}\n"
        );
    QTest::newRow("inline-keyword")
        << QString(QLL("inline-keyword"))
        << QByteArray(
            "class A\n"
                "{\n"
                "public:\n"
                "    inline int a() const { return 1; }\n"
                "    int b() const { return 2; }\n"
                "    friend bool f() { return true; }\n"
                "};\n"
                "class B\n"
                "{\n"
                "    int c() { return 3; }\n"
                "};\n")
        << QByteArray(
            "class A\n"
                "{\n"
                "public:\n"
                "    inline int a() const { return 1; }\n"
                "    inline int b() const { return 2; }\n"
                "    friend bool f() { return true; }\n"
                "};\n"
                "class B\n"
                "{\n"
                "    int c() { return 3; }\n"
                "};\n"
        );
    QTest::newRow("connect-layout")
        << QString(QLL("connect-layout"))
        << QByteArray(
            "void W::run()\n"
                "{\n"
                "    QObject::connect(sender, SIGNAL(ready()), receiver, "
                "SLOT(onReady()), Qt::QueuedConnection);\n"
                "    connect(a,\n"
                "            SIGNAL(x()), "
                "b, SLOT(y()));\n"
                "}\n")
        << QByteArray(
            "void W::run()\n"
                "{\n"
                "    QObject::connect(sender, SIGNAL(ready()),\n"
                "                     receiver, SLOT(onReady()),\n"
                "                     Qt::QueuedConnection);\n"
                "    connect(a, SIGNAL(x()), b, SLOT(y()));\n"
                "}\n"
        );
    QTest::newRow("connect-layout CRLF")
        << QString(QLL("connect-layout"))
        << QByteArray(
            "void W::run()\r\n"
                "{\r\n"
                "    QObject::connect(sender, SIGNAL(ready()), receiver, "
                "SLOT(onReady()), Qt::QueuedConnection);\r\n"
                "    connect(a,\r\n"
                "            "
                "SIGNAL(x()), b, SLOT(y()));\r\n"
                "}\r\n")
        << QByteArray(
            "void W::run()\r\n"
                "{\r\n"
                "    QObject::connect(sender, SIGNAL(ready()),\r\n"
                "                     receiver, SLOT(onReady()),\r\n"
                "                     Qt::QueuedConnection);\r\n"
                "    connect(a, SIGNAL(x()), b, SLOT(y()));\r\n"
                "}\r\n"
        );

    // Comments.
    QTest::newRow("mark-banner line")
        << QString(QLL("mark-banner"))
        << QByteArray("// ---- Helpers ----\n"
            "int a;\n")
        << QByteArray("// MARK: Helpers.\n"
            "int a;\n");
    QTest::newRow("mark-banner block")
        << QString(QLL("mark-banner"))
        << QByteArray("/* ===== Setup ===== */\n"
            "int a;\n")
        << QByteArray("// MARK: Setup.\n"
            "int a;\n");
    QTest::newRow("trailing-comment")
        << QString(QLL("trailing-comment"))
        << QByteArray(
            "class A\n"
                "{\n"
                "    int a; // The count.\n"
                "    int b; ///< The size.\n"
                "};"
                "  // Ends A.\n"
                "#endif // X\n")
        << QByteArray(
            "class A\n"
                "{\n"
                "    // The count.\n"
                "    int a;\n"
                "    /// The size.\n"
                "    int b;\n"
                "};"
                "  // Ends A.\n"
                "#endif // X\n"
        );
    QTest::newRow("as-with")
        << QString(QLL("as-with"))
        << QByteArray(
            "// As with the cache, it loads `as with`.\n"
                "int a;\n")
        << QByteArray(
            "// Just like the cache, it loads `as with`.\n"
                "int a;\n"
        );
    QTest::newRow("us-spelling")
        << QString(QLL("us-spelling"))
        << QByteArray(
            "// The colour and behaviour are Cancelled.\n"
                "int a;\n")
        << QByteArray("// The color and behavior are Canceled.\n"
            "int a;\n");
    QTest::newRow("code-backticks")
        << QString(QLL("code-backticks"))
        << QByteArray(
            "int retryCount;\n"
                "// Calls run() and Cache::clear() as retryCount grows; see src/run().\n"
                "/// Calls run().\n"
                "void f();\n"
        ) << QByteArray("int retryCount;\n"
            "// Calls `run()` and `Cache::clear()` as `retryCount` grows; see src/run().\n"
            "/// Calls run().\n"
            "void f();\n");
    QTest::newRow("code-backticks access chains")
        << QString(QLL("code-backticks"))
        << QByteArray(
            "// Calls watcher()->load() first.\n"
                "/// Reads it through watcher()->load(), as run() does.\n"
                "void f();\n"
        ) << QByteArray("// Calls `watcher()->load()` first.\n"
            "/// Reads it through `watcher()->load()`, as run() does.\n"
            "void f();\n");
    QTest::newRow("operator-wrap")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    out << \"label\" << firstValue << secondValue << thirdValue << fourthValue"
                " << fifthValue << sixthValue;\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    out << \"label\" << firstValue\n"
            "        << secondValue\n"
            "        << thirdValue\n"
            "        << fourthValue\n"
            "        << fifthValue\n"
            "        << sixthValue;\n"
            "}\n");
    QTest::newRow("operator-wrap leaves an unbreakable line")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    call(aVeryLongArgumentName, anotherVeryLongArgumentName, aThirdVeryLongOne);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    call(aVeryLongArgumentName, anotherVeryLongArgumentName, aThirdVeryLongOne);\n"
            "}\n");
    QTest::newRow("operator-wrap leaves a compact braced line")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (any || qtype == firstValue) { addA(firstValue); addA(secondValue); addA(thirdValue); }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if (any || qtype == firstValue) { addA(firstValue); addA(secondValue); addA(thirdValue); }\n"
            "}\n");
    QTest::newRow("operator-wrap leaves a wrapped statement")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    logWarning(QLL(\"blackhole: cannot listen on \") + m_host.toString() + QLL(\":\") + port\n"
                "               + QString::number(m_wantPort));\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    logWarning(QLL(\"blackhole: cannot listen on \") + m_host.toString() + QLL(\":\") + port\n"
            "               + QString::number(m_wantPort));\n"
            "}\n");
    QTest::newRow("operator-wrap leaves argument operators")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY, more);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY, more);\n"
            "}\n");
    const QByteArray nestedBreaks =
        "void f()\n"
            "{\n"
            "                const QString end = QLatin1Char(')') + inner.mid(\n"
            "                    k + 2,\n"
            "                    open - k - 2\n"
            "                ) + QLatin1Char('\"');\n"
            "}\n";
    const QByteArray anyCode =
        "// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n";
    QTest::newRow("operator-wrap keeps nested argument breaks within the limit")
        << QString(QLL("operator-wrap")) << nestedBreaks << nestedBreaks;
    QTest::newRow("operator-wrap moves nested argument breaks to the outer operators")
        << QString(QLL("operator-wrap"))
        << (anyCode + nestedBreaks)
        << (anyCode + "void f()\n"
            "{\n"
            "                const QString end = QLatin1Char(')')\n"
            "                    + inner.mid(k + 2, open - k - 2)\n"
            "                    + QLatin1Char('\"');\n"
            "}\n");
    QTest::newRow("operator-wrap leaves a conditional expression")
        << QString(QLL("operator-wrap"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    QString ftp = p.startsWith(QLatin1Char(\x27/\x27)) ? p : cwd + QLatin1Char(\x27/\x27) + p + more;\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    QString ftp = p.startsWith(QLatin1Char(\x27/\x27)) ? p : cwd + QLatin1Char(\x27/\x27) + p + more;\n"
            "}\n");
    QTest::newRow("code-backticks prose semicolon")
        << QString(QLL("code-backticks"))
        << QByteArray(
            "// Wraps run() first (it already wires both directions;\n"
                "// the other path was missing this).\n"
                "int a;\n")
        << QByteArray(
            "// Wraps `run()` first (it already wires both directions;\n"
                "// the other path was missing this).\n"
                "int a;\n"
        );
    QTest::newRow("code-backticks leaves code put out of use")
        << QString(QLL("code-backticks"))
        << QByteArray("// x = run();\n"
            "// y = stop();\n"
            "int a;\n")
        << QByteArray("// x = run();\n"
            "// y = stop();\n"
            "int a;\n");
    QTest::newRow("comment-period leaves an SPDX header")
        << QString(QLL("comment-period"))
        << QByteArray(
            "// Copyright (C) 2015 The XD Company Ltd.\n"
                "// SPDX-License-Identifier: Apache-2.0\n\n"
                "int a;\n"
        ) << QByteArray(
            "// Copyright (C) 2015 The XD Company Ltd.\n"
                "// SPDX-License-Identifier: Apache-2.0\n\n"
                "int a;\n"
        );
    QTest::newRow("comment-case")
        << QString(QLL("comment-case"))
        << QByteArray("void f()\n"
            "{\n"
            "    // loads the file.\n"
            "    a();\n"
            "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    // Loads the file.\n"
                "    a();\n"
                "}\n"
        );
    QTest::newRow("comment-period")
        << QString(QLL("comment-period"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    // Loads the\n"
                "    // file\n"
                "    a();\n"
                "    /* Saves it */\n"
                "    // x = y;\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    // Loads the\n"
                "    // file.\n"
                "    a();\n"
                "    /* Saves it. */\n"
                "    // x = y;\n"
                "}\n"
        );
}

void tst_FormatRules::testFix_shouldRewrite()
{
    QFETCH(QString, rule);
    QFETCH(QByteArray, input);
    QFETCH(QByteArray, output);
    const FormatResult result = qMove(this->formatWith(rule, input));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(output);

    // Formats the result again, which changes nothing.
    const FormatResult again = qMove(this->formatWith(rule, result.text));
    qExpect(again.text)->toEqual(output);
}

void tst_FormatRules::testReplaceTypes_shouldReadConditionalMapping()
{
    QTemporaryDir dir;
    qExpect(dir.isValid())->toBeTruthy();
    QFile configFile(dir.path() + QLL("/.formatrc"));
    qExpect(configFile.open(QIODevice::WriteOnly))->toBeTruthy();
    const QByteArray config(
        "[Replace.types]\n"
            "::Wrap = isLiteral($1) ? \"::Result(%1)\" : null\n"
            "::Concat = isLiteral($1) ? \"::Result(\" + $1 + \")\" : null\n"
            "::Arity($1) = isLiteral($1) ? \"::Result(\" + $1 + \")\" : null\n"
    );
    Config::Parser parser(FormatFileConfig::schema());
    QString parseError;
    qExpect(
        parser.readData(config, QLL("inline"), &parseError)
    )->toBeTruthy()
        ->withContext(qPrintable(parseError));
    qExpect(
        parser.readData(
               "[Replace.types]\n"
                   "::Broken($1) = isLiteral($1) ? \"ok\" :\n",
               QLL("inline"), &parseError
           )
    )->toBeFalsy();
    qExpect(configFile.write(config))->toEqual(qint64(config.size()));
    configFile.close();

    Formatter formatter;
    FormatConfig settings;
    settings.checks << QLL("replace-types");
    const QByteArray input(
        "auto a = Wrap(\"text\") + Wrap(variable);\n"
            "auto b = Wrap(R\"tag(raw)tag\") + Wrap(\"a\" \"b\");\n"
            "auto c = Wrap(/*before*/ \"x\" /*after*/);\n"
            "auto d = Wrap(\"a\\\"b\");\n"
            "auto e = Arity() + Arity(\"a\", n);\n"
            "auto f = Wrap(R\"tag(a\"b,())tag\");\n"
            "auto g = Wrap(\"a\", n);\n"
            "auto h = Wrap(\"a\" + \"b\") + Wrap(\"a\" \"b\");\n"
            "auto i = Wrap(\"%1\");\n"
            "auto j = Wrap(\"same\") + Concat(\"same\");\n"
    );
    const FormatResult result = formatter.format(
        input, dir.path() + QLL("/source.cpp"), QStringList(), settings
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(
        result.text
    )->toEqual(
        QByteArray(
               "auto a = Result(\"text\") + Wrap(variable);\n"
                   "auto b = Wrap(R\"tag(raw)tag\") + Result(\"a\" \"b\");\n"
                   "auto c = Wrap(/*before*/ \"x\" /*after*/);\n"
                   "auto d = Result(\"a\\\"b\");\n"
                   "auto e = Arity() + Arity(\"a\", n);\n"
                   "auto f = Wrap(R\"tag(a\"b,())tag\");\n"
                   "auto g = Result(\"a\");\n"
                   "auto h = Result(\"a\" + \"b\") + Result(\"a\" \"b\");\n"
                   "auto i = Result(\"%1\");\n"
                   "auto j = Result(\"same\") + Result(\"same\");\n"
           )
    );
}

void tst_FormatRules::testReport_shouldFlagLines_data()
{
    QTest::addColumn<QString >("rule");
    QTest::addColumn<QByteArray >("input");
    QTest::addColumn<IssueLines >("lines");

    QTest::newRow("control-braces nested")
        << QString(QLL("control-braces"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (x)\n"
                "        if (y)\n"
                "            a();\n"
                "}\n"
        ) << (IssueLines() << 3);
    QTest::newRow("super-typedef struct")
        << QString(QLL("super-typedef"))
        << QByteArray(
            "struct Foo : Bar\n"
                "{\n"
                "    int a;\n"
                "};\n"
                "class Baz : public Bar\n"
                "{\n"
                "    typedef Bar super;\n"
                "};\n")
        << (IssueLines() << 2);
    QTest::newRow("no-lambda nested")
        << QString(QLL("no-lambda"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    auto a = [=]() {\n"
                "        auto b = [=]() {\n"
                "        };\n"
                "    };\n"
                "}\n")
        << (IssueLines() << 4);
    QTest::newRow("member-init")
        << QString(QLL("member-init"))
        << QByteArray(
            "class A\n"
                "{\n"
                "    int a = 0;\n"
                "    static const int b = 1;\n"
                "    void f() = delete;\n"
                "    virtual void g() = 0;\n"
                "};\n")
        << (IssueLines() << 3);
    QTest::newRow("global-static")
        << QString(QLL("global-static"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    static QString s;\n"
                "    static int n;\n"
                "}\n"
                "static QHash<int, int > cache;\n"
                "static QString helper(int x);\n"
                "static const char table[][2] = { { 'a', 'b' } };\n"
                "void g()\n"
                "{\n"
                "    static const char codes[][2] = { { 'a', 'b' } };\n"
                "    int x = static_cast<int >(n);\n"
                "}\n")
        << (IssueLines() << 3 << 4 << 6 << 11);
    QTest::newRow("q-d-macro")
        << QString(QLL("q-d-macro"))
        << QByteArray("void A::f()\n"
            "{\n"
            "    d_func()->x = 1;\n"
            "}\n")
        << (IssueLines() << 3);
    QTest::newRow("excludes")
        << QString(QLL("excludes"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (!flags.includes(A)) {\n"
                "    }\n"
                "}\n")
        << (IssueLines() << 3);
    QTest::newRow("code-shape")
        << QString(QLL("code-shape"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    *buf.reserve(1) = c;\n"
                "    QUrl url(server->url(x));\n"
                "    QMutexLocker locker(&mutex);\n"
                "}\n"
                "class A\n"
                "{\n"
                "    inline void g()\n"
                "    {\n"
                "        a();\n"
                "        b();\n"
                "        c();\n"
                "        d();\n"
                "        e();\n"
                "        f();\n"
                "    }\n"
                "};\n")
        << (IssueLines() << 3 << 4 << 10);
    QTest::newRow("const-overload-order")
        << QString(QLL("const-overload-order"))
        << QByteArray(
            "class A\n"
                "{\n"
                "    T &value(int i);\n"
                "    const T &value(int i) const;\n"
                "    const T &at(int i) const;\n"
                "    T &at(int i);\n"
                "};\n")
        << (IssueLines() << 3);
    QTest::newRow("reference-local")
        << QString(QLL("reference-local"))
        << QByteArray(
            "void f(QList<int > & list, int & out = g())\n"
                "{\n"
                "    int & first = list[0];\n"
                "    const QString & name = text();\n"
                "    QPair<int, int > &range = ranges[1];\n"
                "    for (int & item : list) {\n"
                "        item = 0;\n"
                "    }\n"
                "    int both = a & b;\n"
                "}\n")
        << (IssueLines() << 3 << 5);
    QTest::newRow("qpointer-getter")
        << QString(QLL("qpointer-getter"))
        << QByteArray(
            "class A\n"
                "{\n"
                "    QPointer<QObject > m_o;\n"
                "public:\n"
                "    QObject *o() const { return m_o.data(); }\n"
                "};\n")
        << (IssueLines() << 5);
    QTest::newRow("mark-banner empty comments")
        << QString(QLL("mark-banner"))
        << QByteArray(
            "/**/\n"
                "int a; /**/\n"
                "int t[] = {\n"
                "    /**/ 0, 1,\n"
                "};\n"
                "/* */\n")
        << IssueLines();
    QTest::newRow("replace-types missing argument")
        << QString(QLL("replace-types"))
        << QByteArray("Foo *h = OldClass();\n")
        << (IssueLines() << 1);
    QTest::newRow("mark-banner bare rule")
        << QString(QLL("mark-banner"))
        << QByteArray("// ----------\n"
            "int a;\n")
        << (IssueLines() << 1);
    QTest::newRow("comment-case code name")
        << QString(QLL("comment-case"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    // retryCount grows.\n"
                "    a();\n"
                "}\n")
        << (IssueLines() << 3);
    QTest::newRow("comment-case file pattern")
        << QString(QLL("comment-case"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    // expires*.cgi answers fresh.\n"
                "    a();\n"
                "}\n"
        ) << (IssueLines() << 3);
    QTest::newRow("comment-period comma")
        << QString(QLL("comment-period"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    // Ends with a comma,\n"
                "    a();\n"
                "}\n")
        << (IssueLines() << 3);
    QTest::newRow("comment-width")
        << QString(QLL("comment-width"))
        << QByteArray(
            "// `ThisCodeSpanIsLongEnoughToRunWellPastTheEightiethColumnOfThisFileWithNoSpaceAndPastItsExtensionToo`.\n"
                "// Short.\n"
        ) << (IssueLines() << 1);
    QTest::newRow("stub-line")
        << QString(QLL("stub-line"))
        << QByteArray(
            "// This comment wraps at a place that\n"
                "// is too soon.\n")
        << (IssueLines() << 2);
    QTest::newRow("doc-placement plain block")
        << QString(QLL("doc-placement"))
        << QByteArray("// Runs it.\n"
            "void run();\n")
        << (IssueLines() << 1);
    QTest::newRow("doc-placement orphan blank line")
        << QString(QLL("doc-placement"))
        << QByteArray("/// Runs it.\n\n"
            "void run();\n")
        << (IssueLines() << 1);
    QTest::newRow("doc-placement orphan pair")
        << QString(QLL("doc-placement"))
        << QByteArray("/*! Runs it. */\n"
            "/*! Stops it. */\n"
            "void run();\n")
        << (IssueLines() << 1);
    QTest::newRow("doc-placement stores field")
        << QString(QLL("doc-placement"))
        << QByteArray(
            "class A\n"
                "{\n"
                "    /// Stores the count.\n"
                "    int count;\n"
                "    /// Returns the size.\n"
                "    int size() const;\n"
                "};\n")
        << (IssueLines() << 3 << 5);
    QTest::newRow("so-hence")
        << QString(QLL("so-hence"))
        << QByteArray(
            "// It fails, so it retries.\n"
                "// So many tries.\n"
                "// It leaves the port unbound so that the test skips.\n"
                "// It waits, so that the reply lands.\n"
                "int a;\n")
        << (IssueLines() << 1);
    QTest::newRow("slash-and-or")
        << QString(QLL("slash-and-or"))
        << QByteArray(
            "// Reads stdout/stderr.\n"
                "// Reads and/or writes `a/b`.\n"
                "int a;\n"
        ) << (IssueLines() << 1);
    QTest::newRow("will-may")
        << QString(QLL("will-may"))
        << QByteArray("// It will fail.\n"
            "// It may fail.\n"
            "int a;\n")
        << (IssueLines() << 1);
    QTest::newRow("mapping")
        << QString(QLL("mapping"))
        << QByteArray(
            "// The key, i.e. the id.\n"
                "// However small it is.\n"
                "int a;\n")
        << (IssueLines() << 1 << 2);
    QTest::newRow("plain-words")
        << QString(QLL("plain-words"))
        << QByteArray("// The aforementioned key.\n"
            "int a;\n")
        << (IssueLines() << 1);
    QTest::newRow("module-name")
        << QString(QLL("module-name"))
        << QByteArray(
            "// Compiled into Qt5Core.\n"
                "// Links Qt5Core.dll and QtCore.\n"
                "int a;\n"
        ) << (IssueLines() << 1);
    QTest::newRow("em-dash")
        << QString(QLL("em-dash"))
        << QByteArray(
            "// A \xe2\x80\x94 B.\n"
                "const char *s = \"x \xe2\x80\x93 y\";\n"
                "int a;\n"
        ) << (IssueLines() << 1 << 2);
    QTest::newRow("host-mention")
        << QString(QLL("host-mention"))
        << QByteArray("// Slow on a single-" "core box.\n"
            "int a;\n")
        << (IssueLines() << 1);
    QTest::newRow("agents-md")
        << QString(QLL("agents-md"))
        << QByteArray("// See AGENTS" ".md for this.\n"
            "int a;\n")
        << (IssueLines() << 1);
}

void tst_FormatRules::testReport_shouldFlagLines()
{
    QFETCH(QString, rule);
    QFETCH(QByteArray, input);
    QFETCH(IssueLines, lines);
    const FormatResult result = qMove(this->formatWith(rule, input));
    qExpect(result.error)->toBeEmpty();
    qExpect(this->issueLines(result, rule))->toEqual(lines);
}

void tst_FormatRules::testRelativeInclude_shouldPinSiblingHeader()
{
    QTemporaryDir dir;
    qExpect(dir.isValid())->toBeTruthy();
    QFile header(dir.path() + QLL("/sibling.h"));
    qExpect(header.open(QIODevice::WriteOnly))->toBeTruthy();
    header.close();
    const QByteArray input = "#include \"sibling.h\"\n"
        "#include \"./sibling.h\"\n"
        "#include \"missing.h\"\n"
        "#include <QtCore/QList>\n";
    const FormatResult result = qMove(
        this->formatWith(
            QString(QLL("relative-include")),
            input,
            dir.path() + QLL("/a.cpp")
        )
    );
    qExpect(
        result.text
    )->toEqual(
        QByteArray("#include \"./sibling.h\"\n"
            "#include \"./sibling.h\"\n"
            "#include \"missing.h\"\n"
            "#include <QtCore/QList>\n")
    );
}

void tst_FormatRules::testDocPlacement_shouldMoveHeaderDocsToSource()
{
    QTemporaryDir dir;
    qExpect(dir.isValid())->toBeTruthy();
    QFile source(dir.path() + QLL("/widget.cpp"));
    qExpect(source.open(QIODevice::WriteOnly))->toBeTruthy();
    source.close();
    const QByteArray input = "class Widget\n"
        "{\n"
        "public:\n"
        "    /// Runs it.\n"
        "    void run();\n"
        "    /// Stops it.\n"
        "    inline void stop() {}\n"
        "};\n";
    const FormatResult result = qMove(
        this->formatWith(
            QString(QLL("doc-placement")),
            input,
            dir.path() + QLL("/widget_p.h")
        )
    );
    qExpect(
        this->issueLines(result, QString(QLL("doc-placement")))
    )->toEqual(
        IssueLines() << 4
    );
    qExpect(result.issues.at(0).message)->toContain(QString(QLL("widget.cpp")));
}

void tst_FormatRules::testNoLambda_shouldFlagEveryLambdaInXdTree()
{
    QTemporaryDir dir;
    qExpect(dir.isValid())->toBeTruthy();
    QFile marker(dir.path() + QLL("/XD-mini.pro"));
    qExpect(marker.open(QIODevice::WriteOnly))->toBeTruthy();
    marker.close();
    const QByteArray input = "void f()\n"
        "{\n"
        "    connect(a, &A::b, [this]() {\n"
        "    });\n"
        "    x = a[1];\n"
        "}\n";
    const FormatResult inXd = qMove(
        this->formatWith(
            QString(QLL("no-lambda")),
            input,
            dir.path() + QLL("/src/a.cpp")
        )
    );
    qExpect(
        this->issueLines(inXd, QString(QLL("no-lambda")))
    )->toEqual(
        IssueLines()
            << 3
    );
    const FormatResult outside = qMove(this->formatWith(
        QString(QLL("no-lambda")),
        input
    ));
    qExpect(
        this->issueLines(outside, QString(QLL("no-lambda")))
    )->toEqual(
        IssueLines()
    );
}

void tst_FormatRules::testAllRules_shouldKeepCleanCode()
{
    const QByteArray input =
            "#include \"./widget.h\"\n\n"
                "#include <QtCore/QList>\n\n"
                "/*!\n"
                "    \\class Widget\n"
                "    \\internal\n\n"
                "    Shows a list of names, and counts how often each one changed.\n"
                "*/\n\n"
                "/*!\n"
                "    Builds the widget that shows \\a names.\n"
                "*/\n"
                "Widget::Widget(const QList<QString > & names)\n"
                "    : m_names(names), m_changes(0)\n"
                "{\n"
                "}\n\n"
                "/*!\n"
                "    Tells whether \\a name is shown and changed at least once.\n"
                "*/\n"
                "bool Widget::hasChanged(const QString & name) const\n"
                "{\n"
                "    // Checks the shown names first; hence a hidden name never counts.\n"
                "    if ( ! this->m_names.contains(name)\n"
                "        || this->m_changes == 0\n"
                "    ) {\n"
                "        return false;\n"
                "    }\n"
                "    for (int i = 0; i < this->m_names.size(); ++i) {\n"
                "        if (this->m_names.at(i) == name) { return true; }\n"
                "    }\n"
                "    return false;\n"
                "}\n";
    const FormatResult result = qMove(this->formatWith(QString(), input));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(input);
    QStringList issues;
    for (int i = 0; i < result.issues.size(); ++i) {
        issues << QString(QLL("%1: %2: %3")).arg(result.issues.at(i).line).arg(
            QString::fromLatin1(result.issues.at(i).rule),
            result.issues.at(i).message
        );
    }
    qExpect(issues)->toEqual(QStringList());
}

/// Runs every rule over comments with no content, in each place a comment
/// may sit; a rule that reads a comment's first line must not fail on them.
void tst_FormatRules::testAllRules_shouldSurviveEmptyComments()
{
    const QByteArray input = "/**/\n"
        "//\n"
        "///\n"
        "/*!*/\n"
        "/* */\n"
        "class A : public B\n"
        "{\n"
        "    /**/\n"
        "    int a; /**/\n"
        "    int b; //\n"
        "};\n"
        "int t[] = {\n"
        "    /**/ 0, 1,\n"
        "    /**/ 2,\n"
        "};\n"
        "void f()\n"
        "{\n"
        "    g(/**/ 1);\n"
        "    //\n"
        "}\n";
    const FormatResult result = qMove(this->formatWith(QString(), input));
    qExpect(result.error)->toBeEmpty();
    const FormatResult again = qMove(this->formatWith(
        QString(),
        result.text
    ));
    qExpect(again.text)->toEqual(result.text);
}

/// Builds a project folder for the settings tests: a `.git` folder that
/// makes `dir` the root, and the `.formatrc` texts of `files` (a path relative
/// to `dir`, then its text).
static void writeProject(
        const QTemporaryDir & dir,
        const QStringList & files)
{
    QDir().mkpath(dir.path() + QLL("/.git"));
    for (int i = 0; i + 1 < files.size(); i += 2) {
        const QString path = dir.path() + QLatin1Char('/') + files.at(i);
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(files.at(i + 1).toUtf8());
        }
    }
}

void tst_FormatRules::testSettings_shouldReadFromRootDown()
{
    QTemporaryDir dir;
    writeProject(dir, QStringList() << QString(QLL(".formatrc"))
        << QString(QLL("[Types]\n"
            "refSuffix = \"\"\n"
            "moveSuffix = \" \"\n"))
        << QString(QLL("sub/.formatrc"))
        << QString(QLL("[Types]\n"
            "refSuffix = keep-as-is\n"))
    );
    const QString file = dir.path() + QLL("/sub/a.cpp");
    FormatFileConfig settings;
    QString error;
    qExpect(FormatFileConfig::load(
        file,
        FormatConfig(),
        &settings,
        &error
    ))->toBeTruthy();
    qExpect(settings.refSuffix.keepAsIs)->toBeTruthy();
    qExpect(settings.moveSuffix.keepAsIs)->toBeFalsy();
    qExpect(settings.moveSuffix.text)->toEqual(QByteArray(" "));
    FormatFileConfig top;
    qExpect(FormatFileConfig::load(
        dir.path() + QLL("/a.cpp"),
        FormatConfig(),
        &top,
        &error
    ))->toBeTruthy();
    qExpect(top.refSuffix.keepAsIs)->toBeFalsy();
    qExpect(top.refSuffix.text)->toBeEmpty();
}

void tst_FormatRules::testSettings_shouldRejectUnknownValue()
{
    QTemporaryDir dir;
    writeProject(dir, QStringList() << QString(QLL(".formatrc"))
        << QString(QLL("[Types]\n"
            "refSuffix = tab\n"))
    );
    const FormatResult result = qMove(
        this->formatWith(
            QString(QLL("reference-space")),
            "int a;\n",
            dir.path() + QLL("/a.cpp")
        )
    );
    qExpect(result.error)
        ->toContain(QString(QLL(".formatrc: [Types] refSuffix = tab: use")));
}

void tst_FormatRules::testReferenceSpace_shouldFollowSettings_data()
{
    QTest::addColumn<QString >("formatrc");
    QTest::addColumn<QByteArray >("output");
    QTest::newRow("defaults") << QString()
        << QByteArray(
            "void f(const QString & a, QString & b, QString & c, T &&d, T && e);\n"
        );
    QTest::newRow("none and space")
        << QString(
            QLL("[Types]\n"
                "refSuffix = \"\"\n"
                "moveSuffix = \" \"\n")
        ) << QByteArray(
            "void f(const QString &a, QString &b, QString &c, T && d, T && e);\n"
        );
    QTest::newRow("keep and none")
        << QString(
            QLL("[Types]\n"
                "refSuffix = keep-as-is\n"
                "moveSuffix = \"\"\n")
        ) << QByteArray(
            "void f(const QString &a, QString & b, QString & c, T &&d, T &&e);\n"
        );
    QTest::newRow("tab and two spaces")
        << QString(
            QLL("[Types]\n"
                "refSuffix = \"\\t\"\n"
                "moveSuffix = \"  \"\n"))
        << QByteArray(
            "void f(const QString &\ta, QString &\tb, QString &\tc, "
                "T &&  d, T &&  e);\n"
        );
    QTest::newRow("none alias") << QString(
        QLL("[Types]\n"
            "refSuffix = none\n")
    ) << QByteArray(
        "void f(const QString &a, QString &b, QString &c, T &&d, T && e);\n"
    );
    QTest::newRow("regexp that matches")
        << QString(
            QLL("[Types]\n"
                "refSuffix = regexp/QString& b/QString &b/ | keep-as-is\n")
        ) << QByteArray(
            "void f(const QString &a, QString &b, QString & c, T &&d, T && e);\n"
        );
    QTest::newRow("regexp with commas and spaces after them")
        << QString(
            QLL("[Types]\n"
                "refSuffix = regexp/QString& b, /QString &b, / | keep-as-is\n")
        ) << QByteArray(
            "void f(const QString &a, QString &b, QString & c, T &&d, T && e);\n"
        );
    QTest::newRow("regexp that matches nothing, keeping")
        << QString(
            QLL("[Types]\n"
                "refSuffix = regexp/nothing/x/ | keep-as-is\n")
        ) << QByteArray(
            "void f(const QString &a, QString & b, QString & c, T &&d, T && e);\n"
        );
    QTest::newRow("regexp whose result it no longer matches")
        << QString(
            QLL("[Types]\n"
                "refSuffix = regexp/ & /&/\n")
        ) << QByteArray(
            "void f(const QString &a, QString& b, QString&c, T &&d, T && e);\n"
        );
    QTest::newRow("regexp that matches nothing, default")
        << QString(
            QLL("[Types]\n"
                "refSuffix = regexp/nothing/x/\n")
        ) << QByteArray(
            "void f(const QString & a, QString & b, QString & c, T &&d, T && e);\n"
        );
}

void tst_FormatRules::testReferenceSpace_shouldFollowSettings()
{
    QFETCH(QString, formatrc);
    QFETCH(QByteArray, output);
    QTemporaryDir dir;
    QStringList files;
    if ( ! formatrc.isEmpty()) {
        files << QString(QLL(".formatrc")) << formatrc;
    }
    writeProject(dir, files);
    const QByteArray input = "void f(const QString &a, QString& b, QString & c, T&&d, T && e);\n";
    const FormatResult result = qMove(
        this->formatWith(
            QString(QLL("reference-space")),
            input,
            dir.path() + QLL("/a.cpp")
        )
    );
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(output);
}

void tst_FormatRules::testCommentWidth_shouldWrap_data()
{
    QTest::addColumn<QString >("formatrc");
    QTest::addColumn<QByteArray >("input");
    QTest::addColumn<QByteArray >("output");
    QTest::newRow("punctuation nearest the column") << QString(QLL(""))
        << QByteArray(
            "    // acknowledges the change (see `writeLastPull`), so a short interval keeps that wait brief.\n"
        ) << QByteArray(
            "    // acknowledges the change (see `writeLastPull`),\n"
                "    // so a short interval keeps that wait brief.\n"
        );
    QTest::newRow("plain space") << QString(QLL(""))
        << QByteArray(
            "// The tool waits for the server to answer each request in turn before it sends the next one.\n"
        ) << QByteArray(
            "// The tool waits for the server to answer each request in turn before it\n"
                "// sends the next one.\n"
        );
    QTest::newRow("second run") << QString(
        QLL("[Comments]\n"
            "wrapBegin = 75 | 51\n")
    ) << QByteArray(
        "// The tool waits for the server to answer each request in turn before it sends the next one.\n"
    ) << QByteArray("// The tool waits for the server to answer each\n"
        "// request in turn before it sends the next one.\n");
    QTest::newRow("whole paragraph") << QString(QLL(""))
        << QByteArray(
            "// Short first line,\n"
                "// The tool waits for the server to answer each request in turn before it sends the next one.\n"
        ) << QByteArray(
            "// Short first line, The tool waits for the server to answer each request\n"
                "// in turn before it sends the next one.\n"
        );
    QTest::newRow("fitting paragraph kept") << QString(QLL(""))
        << QByteArray(
            "// Fits.\n"
                "//\n"
                "// The tool waits for the server to answer each request in turn before it sends the next one.\n"
        ) << QByteArray("// Fits.\n"
            "//\n"
            "// The tool waits for the server to answer each request in turn before it\n"
            "// sends the next one.\n");
    QTest::newRow("list item") << QString(QLL(""))
        << QByteArray(
            "// * The tool waits for the server to answer each request in turn before it sends the next one.\n"
        ) << QByteArray(
            "// * The tool waits for the server to answer each request in turn before it\n"
                "//   sends the next one.\n"
        );
    QTest::newRow("no break in code") << QString(QLL(""))
        << QByteArray(
            "// Starts the `QNetworkAccessManager::createRequest(op, request, data)` call with a really long code span inside it.\n"
        ) << QByteArray(
            "// Starts the `QNetworkAccessManager::createRequest(op, request, data)`\n"
                "// call with a really long code span inside it.\n"
        );
    QTest::newRow("doc block") << QString(QLL(""))
        << QByteArray(
            "/*!\n"
                "    The tool waits for the server to answer each request in turn before it sends the next one.\n"
                "*/\n"
                "void f();\n"
        ) << QByteArray("/*!\n"
            "    The tool waits for the server to answer each request in turn before it\n"
            "    sends the next one.\n"
            "*/\n"
            "void f();\n");
    QTest::newRow("no stub last line") << QString()
        << QByteArray(
            "    /// Reads the sections of `device` into `c`, and its `[Routes/<name>]` sections "
                "into `routes`; `dir` resolves the relative paths of [Unreachable].\n"
        ) << QByteArray(
            "    /// Reads the sections of `device` into `c`, and its `[Routes/<name>]`\n"
                "    /// sections into `routes`; `dir` resolves the relative\n"
                "    /// paths of [Unreachable].\n"
        );
    QTest::newRow("separator lines kept") << QString()
        << QByteArray(
            "// ---------------------------------------------------------------------------\n"
                "// ImapService: an IMAP-ish greeter. Enough for the socket-engine tests, which only\n"
                "// drive the greeting + NOOP + LOGOUT and echo the client's command tag.\n"
                "// ---------------------------------------------------------------------------\n"
        ) << QByteArray(
            "// ---------------------------------------------------------------------------\n"
                "// ImapService: an IMAP-ish greeter. Enough for the socket-engine tests,\n"
                "// which only drive the greeting + NOOP + LOGOUT and echo the\n"
                "// client's command tag.\n"
                "// ---------------------------------------------------------------------------\n"
        );
    QTest::newRow("keyword past the limit, hyphenated word") << QString()
        << QByteArray(
            "    /// [TLS] fixedSessionTicketKey: when true, the TLS listener installs a FIXED RFC-5077 session-\n"
                "    /// ticket key (via QSslConfiguration::setSessionTicketKey) so the tickets it issues resume across separate client sockets. This deliberately defeats ticket-key rotation/forward-secrecy, so it is OFF by default (each connection keeps OpenSSL's random per-context key) and a test that needs observable session resumption turns it on for its own duration via the TestServerEditor.\n"
        ) << QByteArray(
            "    /// [TLS] fixedSessionTicketKey: when true, the TLS listener installs a\n"
                "    /// FIXED RFC-5077 session-ticket key (via QSslConfiguration::setSessionTicketKey)\n"
                "    /// so the tickets it issues resume across separate client sockets.\n"
                "    /// This deliberately defeats ticket-key rotation/forward-secrecy,\n"
                "    /// so it is OFF by default (each connection keeps OpenSSL's random\n"
                "    /// per-context key) and a test that needs observable session\n"
                "    /// resumption turns it on for its own duration via the TestServerEditor.\n"
        );
    QTest::newRow("custom limit") << QString(
        QLL("[Comments]\n"
            "wrapMax = 60\n")
    ) << QByteArray(
        "// The tool waits for the server to answer each request in turn before it sends the next one.\n"
    ) << QByteArray(
        "// The tool waits for the server to answer each request in\n"
            "// turn before it sends the next one.\n"
    );
    QTest::newRow("keyword past 110 columns") << QString()
        << QByteArray(
            "// Calls `ThisKeywordIsSoLongThatItPassesTheLimitAndItsExtensionThisKeywordIsSoLongThatItPassesTheLimitAndItsExtension()` once.\n"
        ) << QByteArray("// Calls\n"
            "// `ThisKeywordIsSoLongThatItPassesTheLimitAndItsExtensionThisKeywordIsSoLongThatItPassesTheLimitAndItsExtension()`\n"
            "// once.\n");
    QTest::newRow("comma after a word, plain break up to the column")
        << QString(
            QLL("[Comments]\n"
                "target = any\n")
        ) << QByteArray(
            "        // The one multi-SAN cert (TestServer::serverCert(), runtime-generated)\n"
                "        // covers both. A name with three addresses,\n"
                "        // of which only the last answers; the first two are loopback addresses\n"
                "        // where server-dummy drops each connection attempt.\n"
        ) << QByteArray(
            "        // The one multi-SAN cert (TestServer::serverCert(), runtime-generated)\n"
                "        // covers both. A name with three addresses, of which only the\n"
                "        // last answers; the first two are loopback addresses where\n"
                "        // server-dummy drops each connection attempt.\n"
        );
    QTest::newRow("comma after a word, hard")
        << QString(
            QLL("[Comments]\n"
                "wrapComma = hard\n"
                "target = any\n")
        ) << QByteArray(
            "        // The one multi-SAN cert (TestServer::serverCert(), runtime-generated)\n"
                "        // covers both. A name with three addresses,\n"
                "        // of which only the last answers; the first two are loopback addresses\n"
                "        // where server-dummy drops each connection attempt.\n"
        ) << QByteArray(
            "        // The one multi-SAN cert (TestServer::serverCert(), runtime-generated)\n"
                "        // covers both. A name with three addresses,\n"
                "        // of which only the last answers; the first two are loopback\n"
                "        // addresses where server-dummy drops each connection attempt.\n"
        );
    QTest::newRow("dot after a sentence, hard, the default")
        << QString(
            QLL("[Comments]\n"
                "wrapMax = 60\n"
                "target = any\n")
        ) << QByteArray(
            "// First clause of a fairly long note ends. And more words follow here.\n"
        ) << QByteArray("// First clause of a fairly long note ends.\n"
            "// And more words follow here.\n");
    QTest::newRow("dot after a sentence, soft")
        << QString(
            QLL("[Comments]\n"
                "wrapMax = 60\n"
                "wrapDot = soft\n"
                "target = any\n")
        ) << QByteArray(
            "// First clause of a fairly long note ends. And more words follow here.\n"
        ) << QByteArray("// First clause of a fairly long note ends. And more\n"
            "// words follow here.\n");
    QTest::newRow("dot after a sentence, soft, short of the wrap column")
        << QString(
            QLL("[Comments]\n"
                "wrapMax = 60\n"
                "wrapDot = soft\n"
                "target = any\n")
        ) << QByteArray(
            "// The first sentence of this note ends. And more words follow to fill the line.\n"
        ) << QByteArray(
            "// The first sentence of this note ends. And more words\n"
                "// follow to fill the line.\n"
        );
    QTest::newRow("dot after a sentence, always, past the other punctuation window")
        << QString(
            QLL("[Comments]\n"
                "wrapMax = 80\n"
                "wrapDot = always\n"
                "target = any\n")
        ) << QByteArray(
            "// A short note ends here. And then a long second sentence follows to fill the line up.\n"
        ) << QByteArray("// A short note ends here.\n"
            "// And then a long second sentence follows to fill the line up.\n");
    QTest::newRow("short line takes a long next word")
        << QString(
            QLL("[Comments]\n"
                "target = any\n")
        ) << QByteArray(
            "    // which fall through to a permissive 200) flow on to the routes below.\n"
                "    // Drives\n"
                "    // tst_QNetworkReply::sendCustomRequestToHttp(\"connect\"/\"nonsense\").\n"
        ) << QByteArray(
            "    // which fall through to a permissive 200) flow on to the routes below.\n"
                "    // Drives tst_QNetworkReply::sendCustomRequestToHttp(\"connect\"/\"nonsense\").\n"
        );
    QTest::newRow("no break that leaves a stub, up to the limit")
        << QString(
            QLL("[Comments]\n"
                "target = any\n")
        ) << QByteArray("/*!\n"
            "    A paragraph also wraps again when one of its lines ends\n"
            "    `wrapEmptyLimit` columns or more short of the wrap column while the\n"
            "    first word of the next line would still fit on it (a code keyword within\n"
            "    the extension), since such a break wastes the room.\n"
            "*/\n")
        << QByteArray(
            "/*!\n"
                "    A paragraph also wraps again when one of its lines ends `wrapEmptyLimit`\n"
                "    columns or more short of the wrap column while the first word of the\n"
                "    next line would still fit on it (a code keyword within the extension),\n"
                "    since such a break wastes the room.\n"
                "*/\n"
        );
    QTest::newRow("short lines kept, target long") << QString()
        << QByteArray(
            "// The tool waits for the server to answer\n"
                "// each request in turn.\n"
        ) << QByteArray(
            "// The tool waits for the server to answer\n"
                "// each request in turn.\n"
        );
    QTest::newRow("short lines joined, target any") << QString(
        QLL("[Comments]\n"
            "target = any\n")
    ) << QByteArray("// The tool waits for the server to answer\n"
        "// each request in turn.\n")
        << QByteArray(
            "// The tool waits for the server to answer each request in turn.\n"
        );
    QTest::newRow("SPDX header kept whole") << QString()
        << QByteArray(
            "// Copyright (C) 2015 The XD Company Ltd.\n"
                "// SPDX-License-Identifier: "
                "LicenseRef-Qt-Commercial OR LGPL-2.1-only WITH Qt-LGPL-exception-1.1 OR LGPL-3.0-only\n"
        ) << QByteArray("// Copyright (C) 2015 The XD Company Ltd.\n"
            "// SPDX-License-Identifier: "
            "LicenseRef-Qt-Commercial OR LGPL-2.1-only WITH Qt-LGPL-exception-1.1 OR LGPL-3.0-only\n");
    QTest::newRow("trailing comment kept") << QString(QLL(""))
        << QByteArray(
            "int a; // The tool waits for the server to answer each request in turn before it sends the next one.\n"
        ) << QByteArray(
            "int a; // The tool waits for the server to answer each request in turn before it sends the next one.\n"
        );
    QTest::newRow("word command kept with its word") << QString()
        << QByteArray(
            "/*!\n"
                "    Builds the value that the setting of the place in question gives to @a name and the rest.\n"
                "*/\n"
                "void f();\n"
        ) << QByteArray("/*!\n"
            "    Builds the value that the setting of the place in question gives to\n"
            "    @a name and the rest.\n"
            "*/\n"
            "void f();\n");
    QTest::newRow("line command kept whole") << QString()
        << QByteArray(
            "/*!\n"
                "    @fn bool Widget::render(const QString & name, const QSize & size, bool *rendered) const\n\n"
                "    Renders it.\n"
                "*/\n"
        ) << QByteArray("/*!\n"
            "    @fn bool Widget::render(const QString & name, const QSize & size, bool *rendered) const\n\n"
            "    Renders it.\n"
            "*/\n");
    QTest::newRow("multiline inline code unwraps within wrapBegin")
        << QString(QLL("[Comments]\n"
            "target = any\n"))
        << QByteArray("// See `alpha\n"
            "// beta` here.\n")
        << QByteArray("// See `alpha beta` here.\n");
    QTest::newRow("multiline inline code fences over wrapBegin") << QString(
        QLL("[Comments]\n"
            "target = any\n")
    ) << QByteArray(
        "    // Start `! is-header || cfg.wrapSignatureStyle == \"wrap\"\n"
            "    // ? (spaceUsed > cfg.wrapArgsAt * 0.875) : (spaceUsed > cfg.wrapMax)`\n"
            "    // without a `.formatrc`: past 87.5% of the share `wrapArgsAt` gives at\n"
            "    // the place in a file that uses the `wrap` signature style, and never in a\n"
            "    // header, which uses `compact`;\n"
    ) << QByteArray("    // Start\n"
        "    // ```\n"
        "    // ! is-header || cfg.wrapSignatureStyle == \"wrap\"\n"
        "    // ? (spaceUsed > cfg.wrapArgsAt * 0.875) : (spaceUsed > cfg.wrapMax)\n"
        "    // ```\n"
        "    // without a `.formatrc`: past 87.5% of the share `wrapArgsAt` gives at\n"
        "    // the place in a file that uses the `wrap` signature style, and\n"
        "    // never in a header, which uses `compact`;\n");
    QTest::newRow("unwrapCode off fences") << QString(
            QLL("[Comments]\n"
                "target = any\n"
                "unwrapCode = off\n"))
        << QByteArray("// See `alpha\n"
            "// beta` here.\n")
        << QByteArray(
            "// See\n"
                "// ```\n"
                "// alpha\n"
                "// beta\n"
                "// ```\n"
                "// here.\n"
        );
    QTest::newRow("unwrapCode false fences") << QString(
            QLL("[Comments]\n"
                "target = any\n"
                "unwrapCode = false\n"))
        << QByteArray("// See `alpha\n"
            "// beta` here.\n")
        << QByteArray(
            "// See\n"
                "// ```\n"
                "// alpha\n"
                "// beta\n"
                "// ```\n"
                "// here.\n"
        );
    QTest::newRow("unwrapCode true unwraps") << QString(
            QLL("[Comments]\n"
                "target = any\n"
                "unwrapCode = true\n"))
        << QByteArray("// See `alpha\n"
            "// beta` here.\n")
        << QByteArray(
            "// See `alpha beta` here.\n"
        );
    QTest::newRow("wrapDot always breaks at line endings sentence dot")
        << QString(
            QLL("[Comments]\n"
                "wrapMax = 60\n"
                "wrapDot = always\n")
        ) << QByteArray(
            "    // Line endings. Handles `\\r`, `\\n`, and `\\r\\n` and resets per-line lexer flags.\n"
        ) << QByteArray("    // Line endings.\n"
            "    // Handles `\\r`, `\\n`, and `\\r\\n` and resets\n"
            "    // per-line lexer flags.\n");
    QTest::newRow("wrapDot always breaks at directives sentence dot")
        << QString(
            QLL("[Comments]\n"
                "wrapMax = 60\n"
                "wrapDot = always\n")
        ) << QByteArray(
            "        // Backslash-newline line continuation inside C-family code and directives. Skips line continuations in C-family sources while counting lines.\n"
        ) << QByteArray(
            "        // Backslash-newline line continuation inside\n"
                "        // C-family code and directives.\n"
                "        // Skips line continuations in C-family sources\n"
                "        // while counting lines.\n"
        );
    QTest::newRow("wrapDot keep-as-is keeps sentence break") << QString(
            QLL("[Comments]\n"
                "target = any\n"
                "wrapMax = 80\n"
                "wrapDot = keep-as-is\n")
    ) << QByteArray("// First sentence.\n"
        "// Second sentence follows.\n")
        << QByteArray("// First sentence.\n"
            "// Second sentence follows.\n");
    QTest::newRow("wrapDot keep alias keeps sentence break") << QString(
            QLL("[Comments]\n"
                "target = any\n"
                "wrapMax = 80\n"
                "wrapDot = keep\n")
    ) << QByteArray("// First sentence.\n"
        "// Second sentence follows.\n")
        << QByteArray(
            "// First sentence.\n"
                "// Second sentence follows.\n"
        );
    QTest::newRow("wrapDot keep-as-is allows wrapping without dot break")
        << QString(
            QLL("[Comments]\n"
                "target = any\n"
                "wrapMax = 80\n"
                "wrapDot = keep-as-is\n")
        ) << QByteArray(
            "// The first sentence ends here. The second sentence is quite long and should wrap only at width not after the dot.\n"
        ) << QByteArray(
            "// The first sentence ends here. The second sentence is quite long and\n"
                "// should wrap only at width not after the dot.\n"
        );
}

/// Wraps with the `.formatrc` of the row, and wraps the result again,
/// which changes nothing.
void tst_FormatRules::testCommentWidth_shouldWrap()
{
    QFETCH(QString, formatrc);
    QFETCH(QByteArray, input);
    QFETCH(QByteArray, output);
    QTemporaryDir dir;
    QStringList files;
    if ( ! formatrc.isEmpty()) {
        files << QString(QLL(".formatrc")) << formatrc;
    }
    writeProject(dir, files);
    const QString path = dir.path() + QLL("/a.cpp");
    const FormatResult result = qMove(this->formatWith(
        QString(QLL("comment-width")),
        input,
        path
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(output);
    const FormatResult again = qMove(this->formatWith(
        QString(QLL("comment-width")),
        result.text,
        path
    ));
    qExpect(again.text)->toEqual(output);
}

/// A command whose arguments run to the end of its line, such as `@fn` or
/// `\class`, takes no break; hence its long line counts as fitting, while
/// a long line of plain text next to it is still reported.
void tst_FormatRules::testRequestedLayout_shouldFollowPreferences()
{
    // Overrides the project root so no `.formatrc` above the
    // test folder applies.
    QTemporaryDir configDir;
    qExpect(configDir.isValid())->toBeTruthy();
    const Config::RootOverride root(
        QString(QLL("a.cpp")),
        configDir.path()
    );
    auto check = [this](
            const QString & rules,
            const QByteArray & input,
            const QString & path,
            const QByteArray & output
        ) {
        const FormatResult result = qMove(this->formatWith(
            rules,
            input,
            path
        ));
        qExpect(result.error)->toBeEmpty();
        qExpect(result.text)->toEqual(output);
        const FormatResult again = qMove(
            this->formatWith(rules, result.text, path)
        );
        qExpect(again.text)->toEqual(output);
    };

    // Logical breaks come before comparison breaks without `wrapConditionsOver`.
    const QByteArray depthInput(
        "// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapArgsAt = spaceUsed > 40%\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    x = (source->symbolLine(outerQuestion) > headLine || source->symbolLine(outerColon) > headLine) ? 1 : 0;\n"
            "}\n"
    );
    check(
        QString(QLL("line-join,ternary-wrap,operator-wrap,continuation-indent")),
        depthInput,
        QString(QLL("a.cpp")),
        QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapArgsAt = spaceUsed > 40%\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    x = (source->symbolLine(outerQuestion) > headLine\n"
            "        || source->symbolLine(outerColon) > headLine)\n"
            "        ? 1 : 0;\n"
            "}\n")
    );

    // Logical splits keep both function-scope comparisons whole.
    const QByteArray inFunctionInput(
        "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        const bool inFunction = "
            "source->scopeOf(i) == FormatDocument::FunctionScope || "
            "source->scopeOf(i) == FormatDocument::BlockScope;\n"
            "    }\n"
            "}\n"
    );
    const QByteArray inFunctionOutput(
        "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        const bool inFunction = source->scopeOf(i)\n"
            "                == FormatDocument::FunctionScope\n"
            "            || source->scopeOf(i) == FormatDocument::BlockScope;\n"
            "    }\n"
            "}\n"
    );
    check(
        QString(QLL("line-join,operator-wrap,continuation-indent")),
        inFunctionInput,
        QString(QLL("a.cpp")),
        inFunctionOutput
    );
    QByteArray inFunctionSetInput(
        "// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapConditionsOver = 1\n"
            "// ```\n"
    );
    inFunctionSetInput += inFunctionInput;
    QByteArray inFunctionSetOutput(
        "// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapConditionsOver = 1\n"
            "// ```\n"
    );
    inFunctionSetOutput += inFunctionOutput;
    check(
        QString(QLL("line-join,operator-wrap,continuation-indent")),
        inFunctionSetInput,
        QString(QLL("a.cpp")),
        inFunctionSetOutput
    );

    // An open group adds one step to a logical break after an assignment.
    check(
        QString(QLL("line-join,operator-wrap,continuation-indent")),
        QByteArray("void f()\n"
            "{\n"
            "    // @formatter:\n"
            "    // ```\n"
            "    // [Structure]\n"
            "    // wrapConditionsOver = 1\n"
            "    // target = any\n"
            "    // ```\n"
            "    hugsGroup = (t == RPAREN || t == RBRACK) && openMatch >= 0 && source->symbolLine(openMatch) == headLine;\n"
            "}\n"),
        QString(QLL("a.cpp")),
        QByteArray("void f()\n"
            "{\n"
            "    // @formatter:\n"
            "    // ```\n"
            "    // [Structure]\n"
            "    // wrapConditionsOver = 1\n"
            "    // target = any\n"
            "    // ```\n"
            "    hugsGroup = (t == RPAREN\n"
            "            || t == RBRACK)\n"
            "        && openMatch >= 0\n"
            "        && source->symbolLine(openMatch) == headLine;\n"
            "}\n")
    );

    // Closing bracket chains indent by the outermost bracket they close.
    check(
        QString(QLL("continuation-indent")),
        QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (x) {\n"
            "        const bool a = (callFunction(\n"
            "            alphaLongName\n"
            "        ))\n"
            "            || other;\n"
            "        const bool b = (array[(alpha\n"
            "            && beta)\n"
            "        ])\n"
            "            || other;\n"
            "    }\n"
            "}\n"),
        QString(QLL("a.cpp")),
        QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (x) {\n"
            "        const bool a = (callFunction(\n"
            "            alphaLongName\n"
            "        ))\n"
            "            || other;\n"
            "        const bool b = (array[(alpha\n"
            "            && beta)\n"
            "        ])\n"
            "            || other;\n"
            "    }\n"
            "}\n")
    );

    // The default signature style keeps a header as-is and wraps a source.
    const QByteArray signature(
        "void someFunctionWithLongName(int firstLongParameterName, int secondLongParameterName);\n"
    );
    QTemporaryDir signatureDir;
    qExpect(signatureDir.isValid())->toBeTruthy();
    writeProject(signatureDir, QStringList());
    check(
        QString(QLL("param-wrap")),
        signature,
        signatureDir.path() + QLL("/a.h"),
        QByteArray("void someFunctionWithLongName(int firstLongParameterName,\n"
            "                              int secondLongParameterName);\n")
    );
    check(
        QString(QLL("param-wrap")),
        signature,
        signatureDir.path() + QLL("/a.cpp"),
        QByteArray("void someFunctionWithLongName(\n"
            "        int firstLongParameterName,\n"
            "        int secondLongParameterName\n"
            "    );\n")
    );
}

void tst_FormatRules::testWrapParameters_shouldKeepAsIsPadding()
{
    QTemporaryDir dir;
    qExpect(dir.isValid())->toBeTruthy();
    writeProject(
        dir,
        QStringList() << QString(QLL(".formatrc"))
            << QString(
                QLL("[Structure]\n"
                    "wrapSignatureStyle = keep-as-is\n")
            )
    );
    const QString path = dir.path() + QLL("/a.cpp");
    const QByteArray aligned("Packet *PacketStore::reloadAll(const QByteArray &payload,\n"
            "                               const QString &description,\n"
            "                               int version)\n"
            "{\n"
            "}\n");
    const FormatResult result = qMove(this->formatWith(
        QString(QLL("param-wrap")),
        aligned,
        path
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(aligned);
    const QByteArray overflowing("Packet *PacketStore::reloadAll(const QByteArray &payload,\n"
            "                               const QSharedPointer<Packet> &packet = QSharedPointer<Packet>(),\n"
            "                               int version)\n"
            "{\n"
            "}\n");
    const QByteArray broken("Packet *PacketStore::reloadAll(\n"
            "        const QByteArray &payload,\n"
            "        const QSharedPointer<Packet> &packet = QSharedPointer<Packet>(),\n"
            "        int version)\n"
            "{\n"
            "}\n");
    const FormatResult wrapped = qMove(this->formatWith(
        QString(QLL("param-wrap")),
        overflowing,
        path
    ));
    qExpect(wrapped.error)->toBeEmpty();
    qExpect(wrapped.text)->toEqual(broken);
    const FormatResult again = qMove(this->formatWith(
        QString(QLL("param-wrap")),
        wrapped.text,
        path
    ));
    qExpect(again.text)->toEqual(broken);
    const QByteArray singleLine("    bool setObjectVisible(const QObject *local, bool visible = true, const QString &user = QString());\n");
    const QByteArray alignedUnder("    bool setObjectVisible(const QObject *local,\n"
            "                          bool visible = true,\n"
            "                          const QString &user = QString());\n");
    const FormatResult alignedResult = qMove(this->formatWith(
        QString(QLL("param-wrap")),
        singleLine,
        path
    ));
    qExpect(alignedResult.error)->toBeEmpty();
    qExpect(alignedResult.text)->toEqual(alignedUnder);
}

void tst_FormatRules::testCommentWidth_shouldNotReportLineCommands()
{
    QTemporaryDir dir;
    writeProject(dir, QStringList());
    const QByteArray input(
        "/*!\n"
            "    @fn bool Widget::render(const QString & name, const QSize & size, bool *rendered) const\n"
            "    \\class WidgetRendererWithAVeryLongName widgets/widget-renderer-with-a-very-long-name.h\n"
            "*/\n"
            "// https://www.example.com/manual/commands.html#somelonganchorthatrunspasteightycolumns\n"
    );
    const FormatResult result = qMove(
        this->formatWith(
            QString(QLL("comment-width")),
            input,
            dir.path() + QLL("/a.cpp")
        )
    );
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(input);
    qExpect(result.issues.size())->toEqual(1);
    qExpect(result.issues.first().line)->toEqual(5);
}

/// Reads `[Comments] target = none` and makes every comment rule leave
/// every comment as it is.
void tst_FormatRules::testCommentsTarget_shouldDisableEveryCommentRule()
{
    QTemporaryDir dir;
    writeProject(
        dir,
        QStringList() << QString(QLL(".formatrc"))
            << QString(
                QLL("[Comments]\n"
                    "target = none\n")
            )
    );
    FormatFileConfig settings;
    QString error;
    qExpect(
        FormatFileConfig::load(
            dir.path() + QLL("/a.cpp"),
            FormatConfig(),
            &settings,
            &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(int(settings.commentTarget))
        ->toEqual(int(FormatFileConfig::CommentTargetNone));
    const QByteArray input(
        "// lower case comment without a period and long enough to wrap past the limit "
            "when it is all on one line.\n"
            "int a;\n"
    );
    const FormatResult result = qMove(
        this->formatWith(QString(), input, dir.path() + QLL("/a.cpp"))
    );
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(input);
    qExpect(result.issues.size())->toEqual(0);
}

/// Hands each file to one batch alone, in the order the readings added it,
/// keeps each include folder once, and stops waiting once the reading ended.
void tst_FormatRules::testProjectFiles_shouldHandEachFileOnce()
{
    FormatProjectFiles files;
    files.add(
        QStringList() << QString(QLL("/a.cpp")) << QString(QLL("/b.cpp")),
        QStringList() << QString(QLL("/inc"))
    );
    qExpect(files.takeUnparsed(false))
        ->toEqual(
            QStringList() << QString(QLL("/a.cpp")) << QString(QLL("/b.cpp"))
        );
    files.add(
        QStringList() << QString(QLL("/b.cpp")) << QString(QLL("/c.cpp")),
        QStringList() << QString(QLL("/inc")) << QString(QLL("/other"))
    );
    qExpect(files.takeUnparsed(false))->toEqual(
        QStringList()
            << QString(QLL("/c.cpp"))
    );
    qExpect(files.takeUnparsed(false))->toBeEmpty();
    qExpect(files.includePaths())
        ->toEqual(
            QStringList() << QString(QLL("/inc")) << QString(QLL("/other"))
        );
    qExpect(files.isFinished())->toBeFalsy();
    files.finish();
    qExpect(files.isFinished())->toBeTruthy();
    qExpect(files.takeUnparsed(true))->toBeEmpty();
}

void tst_FormatRules::testSettings_shouldReadWrapColumns()
{
    QTemporaryDir dir;
    writeProject(
        dir,
        QStringList() << QString(QLL(".formatrc"))
            << QString(
                QLL("[Comments]\n"
                    "wrapBegin = 75|51\n"
                    "wrapMax = 90\n"
                    "wrapExtendsForKeywords = 10\n"
                    "wrapEmptyLimit = 4\n"
                    "wrapComma = HARD\n"
                    "target = ANY\n")
            )
    );
    FormatFileConfig settings;
    QString error;
    CountingConditionContext conditionContext;
    QString choice;
    choice = Config::Choice::resolve(
        FormatFileConfig().typedefSuper, &conditionContext
    ).toString();
    qExpect(conditionContext.lastResolvePassed())->toBeTruthy();
    qExpect(choice)->toEqual(QString(QLL("never")));
    qExpect(conditionContext.calls)->toEqual(0);
    conditionContext.isNew = true;
    choice = Config::Choice::resolve(
        FormatFileConfig().typedefSuper, &conditionContext
    ).toString();
    qExpect(conditionContext.lastResolvePassed())->toBeTruthy();
    qExpect(choice)->toEqual(QString(QLL("always")));
    qExpect(conditionContext.calls)->toEqual(1);
    conditionContext.calls = 0;
    choice = Config::Choice::resolve(
        QString(QLL("is_new_class( ) && is_needed() ? if-needed : never")),
        &conditionContext
    ).toString();
    qExpect(conditionContext.lastResolvePassed())->toBeTruthy();
    qExpect(choice)->toEqual(QString(QLL("if-needed")));
    qExpect(conditionContext.calls)->toEqual(1);
    Config::Parser choiceParser(FormatFileConfig::schema());
    qExpect(
        choiceParser.assign(
                QString(QLL("structure.typedefSuper=(isNewClass() ? "
                    "(isNeeded() ? always : if-needed) : never)")),
                &error
            )
    )->toBeTruthy();
    qExpect(
        choiceParser.assign(
               QString(QLL("structure.typedefSuper=isNewClass() "
                   "? unrecognized : never")),
               &error
           )
    )->toBeFalsy();
    qExpect(FormatFileConfig::load(
        dir.path() + QLL("/a.cpp"),
        FormatConfig(),
        &settings,
        &error
    ))->toBeTruthy();
    qExpect(settings.commentWrapBegin)->toEqual(QList<int >() << 75 << 51);
    qExpect(settings.commentWrapMax)->toEqual(90);
    qExpect(settings.wrapBegin)->toEqual(QList<int >() << 75);
    qExpect(settings.wrapMax)->toEqual(80);
    qExpect(settings.wrapExtendsForKeywords)->toEqual(10);
    qExpect(settings.wrapEmptyLimit)->toEqual(4);
    qExpect(int(settings.wrapComma))
        ->toEqual(int(FormatFileConfig::WrapCommaHard));
    qExpect(int(settings.commentTarget))
        ->toEqual(int(FormatFileConfig::CommentTargetAny));
    const FormatFileConfig defaults;
    qExpect(defaults.acceptsFile(QString(QLL("widget.h++"))))->toBeTruthy();
    qExpect(defaults.acceptsFile(QString(QLL("widget.c++"))))->toBeTruthy();
    qExpect(defaults.acceptsFile(QString(QLL("widget.txt"))))->toBeFalsy();
    Config::Parser extensionParser(FormatFileConfig::schema());
    qExpect(
        extensionParser.assign(
                QString(QLL("general.extensions=[h++, objc]")),
                &error
            )
    )->toBeTruthy();
    FormatFileConfig customExtensions;
    qExpect(readSettings(extensionParser, &customExtensions))->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.h++"))))
        ->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.objc"))))
        ->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.cpp"))))
        ->toBeFalsy();
    const QString extensionPath = dir.path() + QLL("/extension-settings.ini");
    QFile extensionFile(extensionPath);
    qExpect(extensionFile.open(QIODevice::WriteOnly))->toBeTruthy();
    const QByteArray extensionConfig("[General]\n"
        "extensions = [h++, objc]\n");
    qExpect(
        extensionFile.write(extensionConfig)
    )->toEqual(
        qint64(extensionConfig.size())
    );
    extensionFile.close();
    Config::Parser extensionFileParser(FormatFileConfig::schema());
    qExpect(
        extensionFileParser.readFile(extensionPath, &error)
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(extensionFileParser, &customExtensions))->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.objc"))))
        ->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.cpp"))))
        ->toBeFalsy();
    qExpect(extensionFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
        ->toBeTruthy();
    const QByteArray regexConfig("[General]\n"
        "extensions = /[.](hpp|cc)$/\n");
    qExpect(extensionFile.write(regexConfig))
        ->toEqual(qint64(regexConfig.size()));
    extensionFile.close();
    Config::Parser regexFileParser(FormatFileConfig::schema());
    qExpect(
        regexFileParser.readFile(extensionPath, &error)
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(regexFileParser, &customExtensions))->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.hpp"))))
        ->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widgetXhpp"))))
        ->toBeFalsy();
    qExpect(
        extensionParser.assign(
                QString(QLL("general.extensions=/\\.(hpp|cc)$/")),
                &error
            )
    )->toBeTruthy();
    qExpect(readSettings(extensionParser, &customExtensions))->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.hpp"))))
        ->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.cc"))))
        ->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.cpp"))))
        ->toBeFalsy();
    qExpect(
        extensionParser.assign(
                QString(QLL("general.extensions=frag, hh")),
                &error
            )
    )->toBeTruthy();
    qExpect(readSettings(extensionParser, &customExtensions))->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.frag"))))
        ->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.hh"))))
        ->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.cpp"))))
        ->toBeFalsy();
    qExpect(
        extensionParser.assign(
                QString(QLL("general.extensions=^(hh|frag)$")),
                &error
            )
    )->toBeTruthy();
    qExpect(readSettings(extensionParser, &customExtensions))->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.frag"))))
        ->toBeTruthy();
    qExpect(customExtensions.acceptsFile(QString(QLL("widget.cpp"))))
        ->toBeFalsy();
    qExpect(defaults.wrapBegin)->toEqual(QList<int >() << 75);
    qExpect(defaults.wrapMax)->toEqual(80);
    qExpect(defaults.commentWrapBegin)->toEqual(QList<int >() << 75);
    qExpect(defaults.commentWrapMax)->toEqual(80);
    qExpect(defaults.wrapExtendsForKeywords)->toEqual(20);
    qExpect(defaults.wrapEmptyLimit)->toEqual(8);
    qExpect(int(defaults.wrapComma))
        ->toEqual(int(FormatFileConfig::WrapCommaSoft));
    qExpect(int(defaults.commentTarget))
        ->toEqual(int(FormatFileConfig::CommentTargetLong));
    writeProject(dir, QStringList() << QString(QLL(".formatrc"))
        << QString(QLL("[Comments]\n"
            "wrapMax = 70 | 80\n"))
    );
    qExpect(FormatFileConfig::load(
        dir.path() + QLL("/a.cpp"),
        FormatConfig(),
        &settings,
        &error
    ))->toBeFalsy();
    qExpect(error)
        ->toContain(QString(QLL("[Comments] wrapMax = 70 | 80: use a number from 20 to 200")));
}

/// Reads `[Structure] wrapMistakes`, compiled: `is(array) ? average : never`
/// without a `.formatrc`, the choice a `.formatrc` gives, and an error that
/// lists the words for one it does not take.
void tst_FormatRules::testWrapMistakes_shouldTakeItsValues()
{
    QTemporaryDir dir;
    FormatFileConfig settings;
    QString error;
    const QStringList words = FormatFileConfig::wrapMistakesWords();
    QStringList program;
    qExpect(
        compileConditionForTest(
            QString(QLL("is(array) ? average : never")),
            FormatScopeConditions::names(), &program, &error,
            Config::NameMismatchWarn, Q_NULLPTR, &words
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(FormatFileConfig().wrapMistakes)->toEqual(program);
    writeProject(
        dir,
        QStringList() << QString(QLL(".formatrc"))
            << QString(
                QLL("[Structure]\n"
                    "wrapMistakes = is(call) ? cfg.joinArgs : never\n")
            )
    );
    qExpect(FormatFileConfig::load(
        dir.path() + QLL("/a.cpp"),
        FormatConfig(),
        &settings,
        &error
    ))->toBeTruthy();
    qExpect(
        compileConditionForTest(
            QString(QLL("is(call) ? cfg.joinArgs : never")),
            FormatScopeConditions::names(), &program, &error,
            Config::NameMismatchWarn, Q_NULLPTR, &words,
            QString(QLL("Structure"))
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(settings.wrapMistakes)->toEqual(program);
    writeProject(dir, QStringList() << QString(QLL(".formatrc"))
        << QString(QLL("[Structure]\n"
            "wrapMistakes = sometimes\n"))
    );
    qExpect(FormatFileConfig::load(
        dir.path() + QLL("/a.cpp"),
        FormatConfig(),
        &settings,
        &error
    ))->toBeFalsy();
    qExpect(error)->toContain(QString(QLL(
        "[Structure] wrapMistakes = sometimes: use a choice of average, never, "
            "optionally selected by a condition"
    )));
}

void tst_FormatRules::testSuperTypedef_shouldFollowPairedFiles()
{
    QTemporaryDir dir;
    qExpect(dir.isValid())->toBeTruthy();
    const QString headerPath = dir.path() + QLL("/sapling.h");
    const QString sourcePath = dir.path() + QLL("/sapling.c++");
    const QByteArray header("class Sapling : public Rootstock\n"
        "{\n"
        "public:\n"
        "    void grow();\n"
        "};\n");
    const QByteArray source(
            "void Sapling::grow()\n"
                "{\n"
                "    Rootstock::grow();\n"
                "}\n");
    QFile headerFile(headerPath);
    qExpect(headerFile.open(QIODevice::WriteOnly))->toBeTruthy();
    qExpect(headerFile.write(header))->toEqual(qint64(header.size()));
    headerFile.close();
    QFile sourceFile(sourcePath);
    qExpect(sourceFile.open(QIODevice::WriteOnly))->toBeTruthy();
    qExpect(sourceFile.write(source))->toEqual(qint64(source.size()));
    sourceFile.close();

    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("super-typedef");
    const FormatResult existing = formatter.format(
        header,
        headerPath,
        QStringList(),
        config
    );
    qExpect(existing.text)->toEqual(header);
    config.scheduledFiles << headerPath << sourcePath;
    config.fileLineSpecs.insert(headerPath, QStringList() << QLL("1,5"));
    config.fileLineSpecs.insert(sourcePath, QStringList() << QLL("1,4"));
    const FormatResult formattedHeader = formatter.format(
        header, headerPath, config.fileLineSpecs.value(headerPath), config
    );
    qExpect(
        formattedHeader.error.isEmpty()
    )->toBeTruthy()
        ->withContext(qPrintable(formattedHeader.error));
    qExpect(formattedHeader.text.contains("typedef Rootstock super;"))
        ->toBeTruthy();
    const FormatResult formattedSource = formatter.format(
        source, sourcePath, config.fileLineSpecs.value(sourcePath), config
    );
    qExpect(
        formattedSource.error.isEmpty()
    )->toBeTruthy()
        ->withContext(qPrintable(formattedSource.error));
    qExpect(formattedSource.text.contains("super::grow();"))->toBeTruthy();
    const FormatResult entireSource = formatter.format(
        source,
        sourcePath,
        QStringList(),
        config
    );
    qExpect(entireSource.text.contains("super::grow();"))->toBeTruthy();

    config.scheduledFiles.removeAll(headerPath);
    const FormatResult withoutHeader = formatter.format(
        source, sourcePath, config.fileLineSpecs.value(sourcePath), config
    );
    qExpect(withoutHeader.text)->toEqual(source);
    config.scheduledFiles << headerPath;
    config.assignments << QString(QLL("structure.typedefSuper=never"));
    const FormatResult disabledHeader = formatter.format(
        header, headerPath, config.fileLineSpecs.value(headerPath), config
    );
    qExpect(disabledHeader.text)->toEqual(header);
    const FormatResult disabledSource = formatter.format(
        source, sourcePath, config.fileLineSpecs.value(sourcePath), config
    );
    qExpect(disabledSource.text)->toEqual(source);
    config.assignments.clear();
    config.assignments << QString(QLL("structure.typedefSuper=if-needed"));
    const QStringList sourceRanges = config.fileLineSpecs.take(sourcePath);
    config.lineSpecs << QString(QLL("100,"));
    const FormatResult neededHeader = formatter.format(
        header,
        headerPath,
        QStringList(),
        config
    );
    qExpect(neededHeader.text.contains("typedef Rootstock super;"))
        ->toBeTruthy();
    config.lineSpecs.clear();
    config.fileLineSpecs.insert(sourcePath, sourceRanges);
    config.assignments << QString(QLL("structure.replaceSuperSites=false"));
    const FormatResult preservedSource = formatter.format(
        source, sourcePath, config.fileLineSpecs.value(sourcePath), config
    );
    qExpect(preservedSource.text)->toEqual(source);
    config.assignments.clear();
    config.assignments << QString(QLL("structure.typedefSuper=never"));
    const QByteArray existingHeader("class Sapling : public Rootstock\n"
        "{\n"
        "    typedef Rootstock super;\n"
        "public:\n"
        "    void grow();\n"
        "};\n");
    const FormatResult retainedHeader = formatter.format(
        existingHeader,
        headerPath,
        QStringList(),
        config
    );
    qExpect(retainedHeader.text)->toEqual(existingHeader);
    qExpect(headerFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
        ->toBeTruthy();
    qExpect(headerFile.write(existingHeader))
        ->toEqual(qint64(existingHeader.size()));
    headerFile.close();
    config.fileLineSpecs[headerPath] = QStringList() << QLL("100,");
    config.assignments.clear();
    config.assignments << QString(QLL("structure.replaceSuperSites=true"));
    const FormatResult existingAlias = formatter.format(
        source,
        sourcePath,
        QStringList(),
        config
    );
    qExpect(existingAlias.text.contains("super::grow();"))->toBeTruthy();
    qExpect(headerFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
        ->toBeTruthy();
    const QByteArray otherBase("class Sapling : public Rootstock\n"
        "{\n"
        "    typedef Flowerpot super;\n"
        "public:\n"
        "    void grow();\n"
        "};\n");
    qExpect(headerFile.write(otherBase))->toEqual(qint64(otherBase.size()));
    headerFile.close();
    const FormatResult differentAlias = formatter.format(
        source,
        sourcePath,
        QStringList(),
        config
    );
    qExpect(differentAlias.text)->toEqual(source);
    qExpect(headerFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
        ->toBeTruthy();
    const QByteArray disabledInline(
        "// @formatter: structure.typedefSuper=never\n" + header
    );
    qExpect(headerFile.write(disabledInline))
        ->toEqual(qint64(disabledInline.size()));
    headerFile.close();
    config.fileLineSpecs[headerPath] = QStringList() << QLL("1,6");
    config.assignments << QString(QLL("structure.typedefSuper=always"));
    const FormatResult inlineDisabled = formatter.format(
        source,
        sourcePath,
        QStringList(),
        config
    );
    qExpect(inlineDisabled.text)->toEqual(source);
    qExpect(sourceFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
        ->toBeTruthy();
    const QByteArray noBaseUse("void Sapling::grow()\n"
        "{\n"
        "    tend();\n"
        "}\n");
    qExpect(sourceFile.write(noBaseUse))->toEqual(qint64(noBaseUse.size()));
    sourceFile.close();
    config.assignments.clear();
    config.assignments << QString(QLL("structure.typedefSuper=if-needed"));
    const FormatResult unneededHeader = formatter.format(
        header,
        headerPath,
        QStringList(),
        config
    );
    qExpect(unneededHeader.text)->toEqual(header);
}

void tst_FormatRules::testSuperTypedef_shouldHandleQualifiedBases()
{
    const QByteArray input(
        "class Orchid : public flora::Plant\n"
            "{\n"
            "    typedef flora::Plant super;\n"
            "public:\n"
            "    using flora::Plant::Plant;\n"
            "    void bloom() { flora::Plant::bloom(); Plant::smell(); }\n"
            "};\n"
    );
    const QByteArray expected(
        "class Orchid : public flora::Plant\n"
            "{\n"
            "    typedef flora::Plant super;\n"
            "public:\n"
            "    using super::super;\n"
            "    void bloom() { super::bloom(); super::smell(); }\n"
            "};\n"
    );
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("super-typedef");
    config.assignments << QString(QLL("structure.replaceSuperSites=true"));
    const FormatResult result = formatter.format(
        input,
        QString(),
        QStringList(),
        config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.text)->toEqual(expected);
    const FormatResult again = formatter.format(
        result.text,
        QString(),
        QStringList(),
        config
    );
    qExpect(again.text)->toEqual(expected);
    const QByteArray shadowed(
        "class Elm : public Tree\n"
            "{\n"
            "    typedef Tree super;\n"
            "public:\n"
            "    using Tree::water;\n"
            "    using Tree::prune;\n"
            "    void inspect() { using Tree = Other; Tree::inspect(); }\n"
            "    template<class Tree> void measure() { Tree::measure(); }\n"
            "    void prune() { Tree::prune(); ::Tree::water(); }\n"
            "};\n"
    );
    const QByteArray shadowedExpected(
        "class Elm : public Tree\n"
            "{\n"
            "    typedef Tree super;\n"
            "public:\n"
            "    using super::water;\n"
            "    using super::prune;\n"
            "    void inspect() { using Tree = Other; Tree::inspect(); }\n"
            "    template<class Tree> void measure() { Tree::measure(); }\n"
            "    void prune() { super::prune(); super::water(); }\n"
            "};\n"
    );
    const FormatResult guarded = formatter.format(
        shadowed,
        QString(),
        QStringList(),
        config
    );
    qExpect(guarded.text)->toEqual(shadowedExpected);
    const QByteArray templated(
        "template<class Item>\n"
            "class Parcel : public Shelf<Item>\n"
            "{\n"
            "    typedef Shelf<Item> super;\n"
            "public:\n"
            "    void open() { Shelf<Item>::open(); }\n"
            "};\n"
    );
    const QByteArray templatedExpected(
        "template<class Item>\n"
            "class Parcel : public Shelf<Item>\n"
            "{\n"
            "    typedef Shelf<Item> super;\n"
            "public:\n"
            "    void open() { super::open(); }\n"
            "};\n"
    );
    const FormatResult templateResult = formatter.format(
        templated,
        QString(),
        QStringList(),
        config
    );
    qExpect(templateResult.text)->toEqual(templatedExpected);
    const QByteArray namespaced(
        "namespace east {\n"
            "class Leaf : public TreeA\n"
            "{\n"
            "    typedef TreeA super;\n"
            "    void grow() { TreeA::grow(); }\n"
            "};\n"
            "}\n"
            "namespace west {\n"
            "class Leaf : public TreeB\n"
            "{\n"
            "    typedef TreeB super;\n"
            "    void grow() { TreeB::grow(); }\n"
            "};\n"
            "}\n"
    );
    const QByteArray namespacedExpected(
        "namespace east {\n"
            "class Leaf : public TreeA\n"
            "{\n"
            "    typedef TreeA super;\n"
            "    void grow() { super::grow(); }\n"
            "};\n"
            "}\n"
            "namespace west {\n"
            "class Leaf : public TreeB\n"
            "{\n"
            "    typedef TreeB super;\n"
            "    void grow() { super::grow(); }\n"
            "};\n"
            "}\n"
    );
    const FormatResult namespaceResult = formatter.format(
        namespaced,
        QString(),
        QStringList(),
        config
    );
    qExpect(namespaceResult.text)->toEqual(namespacedExpected);
    QTemporaryDir dir;
    qExpect(dir.isValid())->toBeTruthy();
    const QString headerPath = dir.path() + QLL("/foliage.h");
    const QString sourcePath = dir.path() + QLL("/foliage.cpp");
    QFile headerFile(headerPath);
    qExpect(headerFile.open(QIODevice::WriteOnly))->toBeTruthy();
    qExpect(headerFile.write(namespaced))->toEqual(qint64(namespaced.size()));
    headerFile.close();
    const QByteArray outline(
            "void west::Leaf::grow()\n"
                "{\n"
                "    TreeB::grow();\n"
                "}\n");
    const QByteArray outlineExpected(
            "void west::Leaf::grow()\n"
                "{\n"
                "    super::grow();\n"
                "}\n");
    const FormatResult outlineResult = formatter.format(
        outline,
        sourcePath,
        QStringList(),
        config
    );
    qExpect(outlineResult.text)->toEqual(outlineExpected);
    const QString reedHeader = dir.path() + QLL("/reed.h");
    QFile reedFile(reedHeader);
    qExpect(reedFile.open(QIODevice::WriteOnly))->toBeTruthy();
    const QByteArray reedDeclaration(
        "class Reed : public Grass\n"
            "{\n"
            "    typedef Grass super;\n"
            "public:\n"
            "    Grass::Value count(Grass::Value);\n"
            "};\n"
    );
    qExpect(reedFile.write(reedDeclaration))
        ->toEqual(qint64(reedDeclaration.size()));
    reedFile.close();
    const QByteArray signature(
        "Grass::Value Reed::count(Grass::Value value)\n"
            "{\n"
            "    return Grass::convert(value);\n"
            "}\n"
    );
    const QByteArray signatureExpected(
        "Grass::Value Reed::count(super::Value value)\n"
            "{\n"
            "    return super::convert(value);\n"
            "}\n"
    );
    const FormatResult signatureResult = formatter.format(
        signature, dir.path() + QLL("/reed.cpp"), QStringList(), config
    );
    qExpect(signatureResult.text)->toEqual(signatureExpected);
    qExpect(reedFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
        ->toBeTruthy();
    const QByteArray constructorDeclaration(
        "class Reed : public Grass\n"
            "{\n"
            "    typedef Grass super;\n"
            "public:\n"
            "    Reed();\n"
            "    int size;\n"
            "};\n"
    );
    qExpect(
        reedFile.write(constructorDeclaration)
    )->toEqual(
        qint64(constructorDeclaration.size())
    );
    reedFile.close();
    const QByteArray constructor(
        "Reed::Reed() : size(Grass::initial())\n"
            "{\n"
            "    Grass::grow();\n"
            "}\n"
    );
    const QByteArray constructorExpected(
        "Reed::Reed() : size(super::initial())\n"
            "{\n"
            "    super::grow();\n"
            "}\n"
    );
    const FormatResult constructorResult = formatter.format(
        constructor, dir.path() + QLL("/reed.cpp"), QStringList(), config
    );
    qExpect(constructorResult.text)->toEqual(constructorExpected);
    const QByteArray bracedConstructor(
        "Reed::Reed() : size{Grass::initial()}\n"
            "{\n"
            "    Grass::grow();\n"
            "}\n"
    );
    const QByteArray bracedExpected(
        "Reed::Reed() : size{super::initial()}\n"
            "{\n"
            "    super::grow();\n"
            "}\n"
    );
    const FormatResult bracedResult = formatter.format(
        bracedConstructor,
        dir.path() + QLL("/reed.cpp"),
        QStringList(),
        config
    );
    qExpect(bracedResult.text)->toEqual(bracedExpected);
}

void tst_FormatRules::testSuperTypedef_shouldUseStableRunnerInputs()
{
    const QStringList kinds = QStringList() << QString(QLL("serial"))
#ifndef QT_NO_THREAD
        << QString(QLL("thread"))
#endif
        ;
    for (int kind = 0; kind < kinds.size(); ++kind) {
        for (int reverse = 0; reverse < 2; ++reverse) {
            QTemporaryDir dir;
            qExpect(dir.isValid())->toBeTruthy();
            const QString headerPath = dir.path() + QLL("/birch.h");
            const QString sourcePath = dir.path() + QLL("/birch.mm");
            const QByteArray header("class Birch : public Tree\n"
                "{\n"
                "public:\n"
                "    void grow();\n"
                "};\n");
            const QByteArray source(
                    "void Birch::grow()\n"
                        "{\n"
                        "    Tree::grow();\n"
                        "}\n");
            QFile headerFile(headerPath);
            qExpect(headerFile.open(QIODevice::WriteOnly))->toBeTruthy();
            qExpect(headerFile.write(header))->toEqual(qint64(header.size()));
            headerFile.close();
            QFile sourceFile(sourcePath);
            qExpect(sourceFile.open(QIODevice::WriteOnly))->toBeTruthy();
            qExpect(sourceFile.write(source))->toEqual(qint64(source.size()));
            sourceFile.close();
            Formatter formatter;
            FormatOptions options;
            options.config.checks << QLL("super-typedef");
            options.lineSpecs << QString(QLL("1,"));
            options.jobs = 2;
            QScopedPointer<FormatRunner > runner(FormatRunner::create(
                kinds.at(kind),
                &formatter,
                options
            ));
            qExpect(runner)->toBeTruthy();
            const QString earlierPath = dir.path() + QLL("/earlier.cpp");
            QFile earlierFile(earlierPath);
            qExpect(earlierFile.open(QIODevice::WriteOnly))->toBeTruthy();
            qExpect(earlierFile.write("int sentinel;\n") > 0)->toBeTruthy();
            earlierFile.close();
            const QList<FormatFileResult > earlier = runner->run(
                QStringList() << earlierPath
            );
            qExpect(earlier.size())->toEqual(1);
            qExpect(
                earlier.first().error.isEmpty()
            )->toBeTruthy()
                ->withContext(qPrintable(earlier.first().error));
            QStringList files;
            if (reverse) {
                files << sourcePath << headerPath;
            } else {
                files << headerPath << sourcePath;
            }
            const QList<FormatFileResult > results = runner->run(files);
            qExpect(results.size())->toEqual(2);
            qExpect(
                results.at(0).error.isEmpty()
            )->toBeTruthy()
                ->withContext(qPrintable(results.at(0).error));
            qExpect(
                results.at(1).error.isEmpty()
            )->toBeTruthy()
                ->withContext(qPrintable(results.at(1).error));
            qExpect(headerFile.open(QIODevice::ReadOnly))->toBeTruthy();
            qExpect(headerFile.readAll().contains("typedef Tree super;"))
                ->toBeTruthy();
            qExpect(sourceFile.open(QIODevice::ReadOnly))->toBeTruthy();
            qExpect(sourceFile.readAll().contains("super::grow();"))
                ->toBeTruthy();
        }
    }
}

void tst_FormatRules::testSuperTypedef_shouldFindRelatedExtensions()
{
    const QStringList extensions = QStringList() << QLL("cpp") << QLL("mm")
        << QLL("m")
        << QLL("c")
        << QLL("cc")
        << QLL("cxx")
        << QLL("c++")
        << QLL("hpp")
        << QLL("hxx") << QLL("h++") << QLL("h");
    const QByteArray header("class Fern : public Frond\n"
        "{\n"
        "public:\n"
        "    void unfold();\n"
        "};\n");
    const QByteArray source(
            "void Fern::unfold()\n"
                "{\n"
                "    Frond::unfold();\n"
                "}\n");
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("super-typedef");
    config.assignments << QString(QLL("structure.typedefSuper=if-needed"));
    for (int i = 0; i < extensions.size(); ++i) {
        QTemporaryDir dir;
        qExpect(dir.isValid())->toBeTruthy();
        const QString headerPath = dir.path() + QLL("/fern.hh");
        const QString sourcePath = dir.path()
            + QLL("/fern.")
            + extensions.at(i);
        QFile sourceFile(sourcePath);
        qExpect(sourceFile.open(QIODevice::WriteOnly))->toBeTruthy();
        qExpect(sourceFile.write(source))->toEqual(qint64(source.size()));
        sourceFile.close();
        const FormatResult result = formatter.format(
            header,
            headerPath,
            QStringList(),
            config
        );
        qExpect(result.error.isEmpty())->toBeTruthy()
            ->withContext(qPrintable(result.error));
        qExpect(
            result.text.contains("typedef Frond super;")
        )->toBeTruthy()
            ->withContext(qPrintable(extensions.at(i)));
    }
}

/// Breaks a long `<<` chain in agent mode, and asks the agent to regroup the
/// two lines it made, which the request names as one range.
void tst_FormatRules::testAgentMode_shouldAskForOperatorGroups()
{
    Formatter formatter;
    FormatConfig config;
    config.checks = QStringList() << QString(QLL("operator-wrap"));
    const QByteArray input = "void f()\n"
        "{\n"
        "    out << \"label\" << firstValue << secondValue << thirdValue"
                             " << fourthValue << fifthValue << sixthValue;\n"
        "}\n";
    const FormatResult result = qMove(formatter.format(
        input,
        QString(),
        QStringList(),
        config,
        true
    ));
    qExpect(result.changed)->toBeTruthy();
    qExpect(result.requests.size())->toEqual(1);
    qExpect(result.requests.at(0).rule)->toEqual(QByteArray("operator-wrap"));
    qExpect(result.requests.at(0).line)->toEqual(3);
    qExpect(result.requests.at(0).endLine)->toEqual(8);
    qExpect(result.requests.at(0).message)
        ->toContain(QString(QLL("regroup its lines")));
    qExpect(result.requests.at(0).columnLimit)->toEqual(80);
}

/// Asks the agent to regroup a condition that already spans lines, one of
/// them past `wrapMax`, in agent mode, and leaves its lines as they are.
void tst_FormatRules::testAgentMode_shouldAskForLongSplitCondition()
{
    Formatter formatter;
    FormatConfig config;
    config.checks = QStringList() << QString(QLL("condition-wrap"));
    const QByteArray input = "void f()\n"
        "{\n"
        "    if (hasData && isBuffered && socketType == UdpSocketType"
                             " && engine->isConnected()\n"
        "        && engine->lastError() == RefusedError) {\n"
        "        reset();\n"
        "    }\n"
        "}\n";
    const FormatResult result = qMove(formatter.format(
        input,
        QString(),
        QStringList(),
        config,
        true
    ));
    qExpect(result.changed)->toBeFalsy();
    qExpect(result.requests.size())->toEqual(1);
    qExpect(result.requests.at(0).rule)->toEqual(QByteArray("condition-wrap"));
    qExpect(result.requests.at(0).line)->toEqual(3);
    qExpect(result.requests.at(0).endLine)->toEqual(4);
    qExpect(result.requests.at(0).columnLimit)->toEqual(80);
}

/// Asks the agent about an access chain of a doc-comment in agent mode,
/// instead of wrapping it in backticks, and leaves the comment as it is.
void tst_FormatRules::testAgentMode_shouldAskForDocAccessChains()
{
    Formatter formatter;
    FormatConfig config;
    config.checks = QStringList() << QString(QLL("code-backticks"));
    const QByteArray input = "/// Reads it through watcher()->load(), as run() does.\n"
        "void f();\n";
    const FormatResult result = qMove(formatter.format(
        input,
        QString(),
        QStringList(),
        config,
        true
    ));
    qExpect(result.text)->toEqual(input);
    qExpect(result.requests.size())->toEqual(1);
    qExpect(result.requests.at(0).line)->toEqual(1);
    qExpect(result.requests.at(0).message)
        ->toContain(QString(QLL("`watcher()->load()`")));
}

void tst_FormatRules::testAgentMode_shouldAskNothingWhenOff()
{
    Formatter formatter;
    FormatConfig config;
    config.checks = QStringList() << QString(QLL("operator-wrap"))
        << QString(QLL("code-backticks"));
    const QByteArray input = "/// Reads it through watcher()->load().\n"
        "void f()\n"
        "{\n"
        "    out << \"label\" << firstValue << secondValue << thirdValue"
                             " << fourthValue << fifthValue << sixthValue;\n"
        "}\n";
    const FormatResult result = qMove(formatter.format(
        input,
        QString(),
        QStringList(),
        config
    ));
    qExpect(result.changed)->toBeTruthy();
    qExpect(result.requests.size())->toEqual(0);
}

/// Breaks a long call after its `(` in agent mode, and asks the agent to put
/// the arguments that belong together on one line, within `wrapMax`.
void tst_FormatRules::testAgentMode_shouldAskForArgumentGroups()
{
    Formatter formatter;
    FormatConfig config;
    config.checks = QStringList() << QString(QLL("args-wrap"));
    const QByteArray input = "void f()\n"
        "{\n"
        "    run(firstArgumentName, secondArgumentName,"
                             " thirdArgumentName, fourthArgumentName);\n"
        "}\n";
    const FormatResult result = qMove(formatter.format(
        input,
        QString(),
        QStringList(),
        config,
        true
    ));
    qExpect(result.changed)->toBeTruthy();
    qExpect(result.requests.size())->toEqual(1);
    qExpect(result.requests.at(0).rule)->toEqual(QByteArray("args-wrap"));
    qExpect(result.requests.at(0).line)->toEqual(3);
    qExpect(result.requests.at(0).endLine)->toEqual(8);
    qExpect(result.requests.at(0).columnLimit)->toEqual(80);
}

/// Writes the prompt file of an `args-wrap` request from its template, with
/// the file, the lines, and the column limit in place of the placeholders,
/// into the folder named after the process id, which remove() deletes; the
/// `operator-wrap` request fills the same template with its own blocks, and
/// a rule without a template gets no file.
void tst_FormatRules::testAgentGuides_shouldFillTemplate()
{
    FormatAgentGuides guides;
    const QString pid = QString::number(QCoreApplication::applicationPid());
    qExpect(guides.folder())->toEndWith(
        QLatin1Char('/')
            + FormatAgentGuides::folderPrefix()
            + pid
    );
    const FormatIssue request(
        3,
        "args-wrap",
        QString(QLL("regroup")),
        8,
        80
    );
    const QString prompt = guides.write(
        QString(QLL("/src/a.cpp")),
        request
    );
    qExpect(prompt)->Not->toBeEmpty();
    QFile file(prompt);
    qExpect(file.open(QIODevice::ReadOnly))->toBeTruthy();
    const QString text = QString::fromUtf8(file.readAll());
    file.close();
    qExpect(text)->toContain(QString(QLL("`/src/a.cpp`")));
    qExpect(text)->toContain(QString(QLL("lines\n"
        "3-8")));
    qExpect(text)->toContain(QString(QLL("within 80 columns")));
    qExpect(text)->Not->toContain(QString(QLL("{{")));
    qExpect(FormatAgentGuides::templateName("args-wrap"))
        ->toEqual(QString(QLL("wrap.md")));
    qExpect(FormatAgentGuides::templateName("operator-wrap"))
        ->toEqual(QString(QLL("wrap.md")));
    qExpect(text)->Not->toContain(QString(QLL("operator chain")));
    qExpect(FormatAgentGuides::templateName("code-backticks"))
        ->toEqual(QString(QLL("code-backticks.md")));
    const FormatIssue chain(
        5,
        "operator-wrap",
        QString(QLL("regroup")),
        6,
        72
    );
    QFile operators(guides.write(QString(QLL("/src/a.cpp")), chain));
    qExpect(operators.open(QIODevice::ReadOnly))->toBeTruthy();
    const QString chainText = QString::fromUtf8(operators.readAll());
    operators.close();
    qExpect(chainText)->toContain(QString(QLL("lines 5-6")));
    qExpect(chainText)->toContain(QString(QLL("within 72 columns")));
    qExpect(chainText)->Not->toContain(QString(QLL("{{")));
    qExpect(chainText)->toContain(QString(QLL("operator chain")));
    qExpect(chainText)->Not->toContain(QString(QLL("break after the `(`")));
    const FormatIssue other(1,
                            "code-backticks",
                            QString(QLL("name the member")));
    qExpect(guides.write(QString(QLL("/src/a.cpp")), other))->toBeEmpty();
    guides.remove();
    qExpect(QFile::exists(prompt))->toBeFalsy();
    qExpect(QDir(guides.folder()).exists())->toBeFalsy();
}

/// Asks the agent, in agent mode alone, to name a local through a pointer,
/// with the `reference-local.md` asset as the prompt, which names the file
/// and the line; outside agent mode the rule reports an issue instead.
void tst_FormatRules::testReferenceLocal_shouldAskAgentWithAsset()
{
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("reference-local");
    const QByteArray text("void f()\n"
        "{\n"
        "    int & first = list[0];\n"
        "}\n");
    const FormatResult agent = qMove(formatter.format(
        text, QString(QLL("/src/a.cpp")), QStringList(), config, true
    ));
    qExpect(agent.requests.size())->toEqual(1);
    qExpect(this->issueLines(agent, QString(QLL("reference-local"))))
        ->toBeEmpty();
    FormatAgentGuides guides;
    QFile prompt(
            guides.write(
                QString(QLL("/src/a.cpp")),
                agent.requests.at(0)
            ));
    qExpect(prompt.open(QIODevice::ReadOnly))->toBeTruthy();
    const QString promptText = QString::fromUtf8(prompt.readAll());
    prompt.close();
    qExpect(promptText)->toContain(QString(QLL("`/src/a.cpp`, at line 3")));
    qExpect(promptText)
        ->toContain(QString(QLL("int *offset = &(regions[i].first);")));
    qExpect(promptText)->Not->toContain(QString(QLL("{{")));
    guides.remove();

    const FormatResult plain = qMove(formatter.format(
        text, QString(QLL("/src/a.cpp")), QStringList(), config
    ));
    qExpect(plain.requests.size())->toEqual(0);
    qExpect(this->issueLines(plain, QString(QLL("reference-local"))))
        ->toEqual(IssueLines() << 3);
}

/// Asks the agent, in agent mode alone, to move a function's static mapping
/// to file scope, with the `global-static.md` asset as the prompt, which
/// lets a short list a loop goes over stay; outside agent mode the rule
/// reports an issue instead.
void tst_FormatRules::testGlobalStatic_shouldAskAgentWithAsset()
{
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("global-static");
    const QByteArray text(
            "void f()\n"
                "{\n"
                "    static const char codes[][2] = { { 'a', 'b' } };\n"
                "}\n");
    const FormatResult agent = qMove(formatter.format(
        text, QString(QLL("/src/a.cpp")), QStringList(), config, true
    ));
    qExpect(agent.requests.size())->toEqual(1);
    qExpect(this->issueLines(agent, QString(QLL("global-static"))))
        ->toBeEmpty();
    FormatAgentGuides guides;
    QFile prompt(
            guides.write(
                QString(QLL("/src/a.cpp")),
                agent.requests.at(0)
            ));
    qExpect(prompt.open(QIODevice::ReadOnly))->toBeTruthy();
    const QString promptText = QString::fromUtf8(prompt.readAll());
    prompt.close();
    qExpect(promptText)->toContain(QString(QLL("`/src/a.cpp`, at line 3")));
    qExpect(promptText)->toContain(QString(QLL("short list of folders")));
    qExpect(promptText)->Not->toContain(QString(QLL("{{")));
    guides.remove();

    const FormatResult plain = qMove(formatter.format(
        text, QString(QLL("/src/a.cpp")), QStringList(), config
    ));
    qExpect(plain.requests.size())->toEqual(0);
    qExpect(this->issueLines(plain, QString(QLL("global-static"))))
        ->toEqual(IssueLines() << 3);
}

/// Writes the usage instructions into the guides' folder, with the folder in
/// place of its placeholder; removing the prompt files keeps them, and
/// remove() deletes them.
void tst_FormatRules::testAgentGuides_shouldWriteUsage()
{
    FormatAgentGuides guides;
    const QString usage = guides.writeUsage();
    qExpect(usage)->toStartWith(guides.folder());
    QFile file(usage);
    qExpect(file.open(QIODevice::ReadOnly))->toBeTruthy();
    const QString text = QString::fromUtf8(file.readAll());
    file.close();
    qExpect(text)
        ->toStartWith(QString(QLL("# Using the format tool in agent mode")));
    qExpect(text)->Not->toContain(QString(QLL("{{")));
    qExpect(text)->toContain(guides.folder());
    qExpect(text)->toContain(QString(QLL("Run prompt at:")));
    const FormatIssue request(
        3,
        "args-wrap",
        QString(QLL("regroup")),
        8,
        80
    );
    const QString prompt = guides.write(
        QString(QLL("/src/a.cpp")),
        request
    );
    guides.removePrompts();
    qExpect(QFile::exists(prompt))->toBeFalsy();
    qExpect(QFile::exists(usage))->toBeTruthy();
    guides.remove();
    qExpect(QFile::exists(usage))->toBeFalsy();
}

/// Builds a folder in the system's temporary folder for the leftover test,
/// named after the guides' prefix and `name`, holding the usage
/// instructions when `withUsage` is set.
static QString leftoverFolder(
        const QString & name,
        bool withUsage)
{
    const QString path = QDir::tempPath()
        + QLatin1Char('/') + FormatAgentGuides::folderPrefix()
        + name;
    QDir().mkpath(path);
    if (withUsage) {
        QFile usage(
            path + QLatin1Char('/') + FormatAgentGuides::usageName()
        );
        usage.open(QIODevice::WriteOnly);
    }
    return path;
}

/// Leaves folders as other runs would, then writes a file: the guides
/// remove the folder of an ended run (usage instructions and a prompt file,
/// no lock), and keep the one whose lock a running process holds, one with
/// another name, one without usage instructions, and one that also holds a
/// file the guides never write.
void tst_FormatRules::testAgentGuides_shouldRemoveLeftoversOfEndedRuns()
{
    const QString ended = leftoverFolder(QString(QLL("999999901")), true);
    QFile prompt(ended + QLL("/args-wrap-1.md"));
    qExpect(prompt.open(QIODevice::WriteOnly))->toBeTruthy();
    prompt.close();
    const QString running = leftoverFolder(
        QString(QLL("999999902")),
        true
    );
    const QString other = leftoverFolder(QString(QLL("other")), true);
    const QString bare = leftoverFolder(QString(QLL("999999903")), false);
    const QString foreign = leftoverFolder(
        QString(QLL("999999904")),
        true
    );
    QFile notes(foreign + QLL("/notes.txt"));
    qExpect(notes.open(QIODevice::WriteOnly))->toBeTruthy();
    notes.close();
    QLockFile lock(running + QLL("/.lock"));
    qExpect(lock.tryLock(0))->toBeTruthy();

    FormatAgentGuides guides;
    qExpect(guides.writeUsage())->Not->toBeEmpty();
    qExpect(QFile::exists(guides.folder() + QLL("/.lock")))->toBeTruthy();
    qExpect(QDir(ended).exists())->toBeFalsy();
    qExpect(QDir(running).exists())->toBeTruthy();
    qExpect(QDir(other).exists())->toBeTruthy();
    qExpect(QDir(bare).exists())->toBeTruthy();
    qExpect(QDir(foreign).exists())->toBeTruthy();

    // Removes what the test made.
    guides.remove();
    lock.unlock();
    QDir(running).removeRecursively();
    QDir(other).removeRecursively();
    QDir(bare).removeRecursively();
    QDir(foreign).removeRecursively();
}

/// Sets only `[Structure]`: `[Comments]` follows it, until a `.formatrc`
/// overrides a key in `[Comments]`, which then keeps its own value.
void tst_FormatRules::testSettings_shouldInheritStructureInComments()
{
    QTemporaryDir dir;
    writeProject(dir, QStringList() << QString(QLL(".formatrc"))
        << QString(QLL("[Structure]\n"
            "wrapBegin = 70\n"
            "wrapMax = 100\n"))
    );
    FormatFileConfig settings;
    QString error;
    const QString path = dir.path() + QLL("/sub/a.cpp");
    qExpect(FormatFileConfig::load(
        path,
        FormatConfig(),
        &settings,
        &error
    ))->toBeTruthy();
    qExpect(settings.wrapBegin)->toEqual(QList<int >() << 70);
    qExpect(settings.wrapMax)->toEqual(100);
    qExpect(settings.commentWrapBegin)->toEqual(QList<int >() << 70);
    qExpect(settings.commentWrapMax)->toEqual(100);
    writeProject(dir, QStringList() << QString(QLL("sub/.formatrc"))
        << QString(QLL("[Comments]\n"
            "wrapMax = 90\n"))
    );
    qExpect(FormatFileConfig::load(
        path,
        FormatConfig(),
        &settings,
        &error
    ))->toBeTruthy();
    qExpect(settings.wrapMax)->toEqual(100);
    qExpect(settings.commentWrapMax)->toEqual(90);
    qExpect(settings.commentWrapBegin)->toEqual(QList<int >() << 70);
}

/// Builds the condition sample of the wrap tests around the conditional
/// expression `ternary`: `if (` and the other operands, then a body.
static QByteArray conditionSample(const QByteArray & ternary)
{
    return "if (!myFirstCondition && (mySecond || (myThird && ("
        + ternary + ")))){\n"
            "    x();\n"
            "}\n";
}

void tst_FormatRules::testProjectPaths_shouldShareConcurrentQmake()
{
#if defined(Q_OS_UNIX) && !defined(QT_NO_THREAD)
    QTemporaryDir directory;
    qExpect(directory.isValid())->toBeTruthy();
    const QString projectPath = directory.path() + QLL("/project.pro");
    QFile project(projectPath);
    qExpect(project.open(QIODevice::WriteOnly))->toBeTruthy();
    project.close();
    const QString qmakePath = directory.path() + QLL("/qmake");
    const QString callsPath = directory.path() + QLL("/calls");
    QFile qmake(qmakePath);
    qExpect(qmake.open(QIODevice::WriteOnly))->toBeTruthy();
    qmake.write("#!/bin/sh\nprintf 'x\\n' >> \"" + callsPath.toUtf8()
                + "\"\nsleep 1\nprintf 'INCLUDEPATH = .\\n'\n");
    qmake.close();
    qExpect(qmake.setPermissions(QFile::ReadOwner | QFile::WriteOwner
                                 | QFile::ExeOwner))->toBeTruthy();
    ProjectPathThread first(projectPath, qmakePath);
    ProjectPathThread second(projectPath, qmakePath);
    first.start();
    second.start();
    first.wait();
    second.wait();
    qExpect(first.paths.contains(directory.path()))->toBeTruthy();
    qExpect(second.paths)->toEqual(first.paths);
    QFile calls(callsPath);
    qExpect(calls.open(QIODevice::ReadOnly))->toBeTruthy();
    qExpect(calls.readAll())->toEqual(QByteArray("x\n"));
#else
    QSKIP("This fixture requires Unix and threads.");
#endif
}

void tst_FormatRules::testProjectPaths_shouldRetryFailedQmake()
{
#ifdef Q_OS_UNIX
    QTemporaryDir directory;
    qExpect(directory.isValid())->toBeTruthy();
    const QString projectPath = directory.path() + QLL("/project.pro");
    QFile project(projectPath);
    qExpect(project.open(QIODevice::WriteOnly))->toBeTruthy();
    project.close();
    const QString qmakePath = directory.path() + QLL("/qmake");
    const QStringList specs = QStringList() << QString(QLL("test-spec"));
    const QStringList first = FormatProjectPaths::includePaths(
        projectPath, projectPath, specs, qmakePath);
    qExpect(first.isEmpty())->toBeTruthy();
    QFile qmake(qmakePath);
    qExpect(qmake.open(QIODevice::WriteOnly))->toBeTruthy();
    qmake.write("#!/bin/sh\nprintf 'INCLUDEPATH = .\\n'\n");
    qmake.close();
    qExpect(qmake.setPermissions(QFile::ReadOwner | QFile::WriteOwner
                                 | QFile::ExeOwner))->toBeTruthy();
    const QStringList second = FormatProjectPaths::includePaths(
        projectPath, projectPath, specs, qmakePath);
    qExpect(second.contains(directory.path()))->toBeTruthy();
#else
    QSKIP("This fixture uses a shell executable.");
#endif
}

void tst_FormatRules::testLineJoin_shouldLeaveControlSpacingToItsOwnSelection()
{
    const QByteArray input = "void f() { if(x) work(); }\n";
    const FormatResult result = this->formatWith(QString(QLL("not-space")), input);
    qExpect(result.error)->toBeEmpty();
    qExpect(QString::fromUtf8(result.text))->toContain(QString(QLL("if(x)")));
}

void tst_FormatRules::testLineJoin_shouldPreserveCaseComments()
{
    const QByteArray input =
        "void f(int n)\n"
        "{\n"
        "    switch (n) {\n"
        "    case 0: /* important */ work(); break;\n"
        "    case 1:\n"
        "        work(); break;\n"
        "    case 2:\n"
        "        work(); break;\n"
        "    }\n"
        "}\n";
    const FormatResult result = this->formatWith(QString(QLL("line-join")), input);
    qExpect(result.error)->toBeEmpty();
    qExpect(QString::fromUtf8(result.text))->toContain(QString(QLL("/* important */")));
}

void tst_FormatRules::testPreprocessor_shouldReadSnapshot()
{
    QTemporaryDir directory;
    qExpect(directory.isValid())->toBeTruthy();
    const QString headerPath = directory.path() + QLL("/source.h");
    const QString snapshotPath = directory.path() + QLL("/snapshot.h");
    QFile header(headerPath);
    qExpect(header.open(QIODevice::WriteOnly))->toBeTruthy();
    header.write("#define LOOP(x) ((x) + 1)\n");
    header.close();
    QFile snapshot(snapshotPath);
    qExpect(snapshot.open(QIODevice::WriteOnly))->toBeTruthy();
    snapshot.write("#define LOOP(x) for (;;)\n");
    snapshot.close();
    QHash<QString, QString > snapshots;
    snapshots.insert(headerPath, snapshotPath);
    FormatPreprocessor preprocessor(directory.path() + QLL("/main.cpp"),
                                    QStringList(), snapshots);
    preprocessor.reset(
        "#if EXTERNAL_FLAG\n"
        "#include \"source.h\"\n"
        "#endif\n"
        "#include \"source.h\"\n"
        "#ifdef LOOP\n"
        "#define CHECK for (;;)\n"
        "#else\n"
        "#define CHECK value\n"
        "#endif\n", QStringList(), true);
    qExpect(preprocessor.isBlock("LOOP"))->toBeTruthy();
    qExpect(preprocessor.isBlock("CHECK"))->toBeTruthy();
}

void tst_FormatRules::testPreprocessor_shouldRespectMacroExpandSetting()
{
    const QByteArray text =
        "#if 0\n"
        "#define CONTROL for (;;)\n"
        "#else\n"
        "#define CONTROL value\n"
        "#endif\n"
        "#undef CONTROL\n"
        "void run() { CONTROL { work(); } }\n";
    FormatPreprocessor preprocessor(QString(QLL("source.cpp")), QStringList());
    preprocessor.reset(text, QStringList());
    qExpect(preprocessor.isBlock("CONTROL"))->toBeTruthy();
    preprocessor.reset(text, QStringList(), true);
    qExpect(preprocessor.isBlock("CONTROL"))->toBeFalsy();

    Config::Parser parser(FormatFileConfig::schema());
    QString error;
    qExpect(parser.readData("[Code]\nmacroExpand = true\n",
                            QLL("inline"), &error))->toBeTruthy();
    FormatFileConfig config;
    qExpect(FormatFileConfig::fromParser(parser, &config, &error))->toBeTruthy();
    qExpect(int(config.macroExpand))->toEqual(int(FormatFileConfig::MacroOn));
    FormatDocument document(text, QString(QLL("source.cpp")));
    int nameIndex = -1;
    for (int i = 0; i < document.symbols().size(); ++i) {
        if (document.lexem(i) == "CONTROL") {
            nameIndex = i;
        }
    }
    qExpect(nameIndex >= 0)->toBeTruthy();
    qExpect(document.isMacroBlock(nameIndex + 1, IDENTIFIER))->toBeFalsy();
    qExpect(parser.assign(QString(QLL("code.macroExpand=partial")), &error))
        ->toBeTruthy();
    qExpect(FormatFileConfig::fromParser(parser, &config, &error))->toBeTruthy();
    document.setConfig(config);
    qExpect(document.isMacroBlock(nameIndex + 1, IDENTIFIER))->toBeTruthy();
    qExpect(parser.assign(QString(QLL("code.macroExpand=on")), &error))
        ->toBeTruthy();
    qExpect(FormatFileConfig::fromParser(parser, &config, &error))->toBeTruthy();
    document.setConfig(config);
    qExpect(document.isMacroBlock(nameIndex + 1, IDENTIFIER))->toBeFalsy();
    qExpect(parser.assign(QString(QLL("code.macroExpand=false")), &error))
        ->toBeTruthy();
    qExpect(FormatFileConfig::fromParser(parser, &config, &error))->toBeTruthy();
    qExpect(int(config.macroExpand))->toEqual(int(FormatFileConfig::MacroOff));
}

void tst_FormatRules::testPreprocessor_shouldRespectLiteralBranches()
{
    const QString path;
    FormatPreprocessor preprocessor(path, QStringList());
    preprocessor.reset(
        "#define REMOVED if (x)\n"
        "#undef REMOVED\n"
        "#if defined(REMOVED)\n"
        "#define UNDEFINED_WRONG for (;;)\n"
        "#else\n"
        "#define UNDEFINED_RIGHT for (;;)\n"
        "#endif\n"
        "#ifndef REMOVED\n"
        "#define IFNDEF_RIGHT for (;;)\n"
        "#endif\n"
        "#if 0\n"
        "#define INACTIVE if (x)\n"
        "#if 1\n"
        "#define NESTED if (x)\n"
        "#endif\n"
        "#elif 0\n"
        "#define ALTERNATIVE if (x)\n"
        "#else\n"
        "#define ACTIVE if (x)\n"
        "#endif\n"
        "#if 1\n"
        "#define FIRST while (x)\n"
        "#else\n"
        "#define SKIPPED while (x)\n"
        "#endif\n"
        "#ifdef FIRST\n"
        "#define KNOWN for (;;)\n"
        "#else\n"
        "#define WRONG for (;;)\n"
        "#endif\n"
        "#if defined(FIRST)\n"
        "#define DEFINED_BLOCK for (;;)\n"
        "#else\n"
        "#define DEFINED_WRONG for (;;)\n"
        "#endif\n"
        "#if !defined(FIRST)\n"
        "#define NOT_DEFINED_WRONG for (;;)\n"
        "#endif\n"
        "#if defined(FIRST) && !defined(REMOVED)\n"
        "#define COMPOUND for (;;)\n"
        "#endif\n"
        "#if 0 && EXTERNAL_FLAG\n"
        "#define SHORT_CIRCUIT_WRONG for (;;)\n"
        "#endif\n"
        "#if 1 || EXTERNAL_FLAG\n"
        "#define SHORT_CIRCUIT_RIGHT for (;;)\n"
        "#endif\n"
        "#if EXTERNAL_FLAG\n"
        "#define CONFLICT for (;;)\n"
        "#else\n"
        "#define CONFLICT value\n"
        "#endif\n"
        "#define MAYBE for (;;)\n"
        "#if EXTERNAL_FLAG\n"
        "#undef MAYBE\n"
        "#endif\n",
        QStringList(), true);
    qExpect(preprocessor.isBlock("REMOVED"))->toEqual(false);
    qExpect(preprocessor.isBlock("UNDEFINED_WRONG"))->toEqual(false);
    qExpect(preprocessor.isBlock("UNDEFINED_RIGHT"))->toEqual(true);
    qExpect(preprocessor.isBlock("IFNDEF_RIGHT"))->toEqual(true);
    qExpect(preprocessor.isBlock("INACTIVE"))->toEqual(false);
    qExpect(preprocessor.isBlock("NESTED"))->toEqual(false);
    qExpect(preprocessor.isBlock("ALTERNATIVE"))->toEqual(false);
    qExpect(preprocessor.isBlock("ACTIVE"))->toEqual(true);
    qExpect(preprocessor.isBlock("FIRST"))->toEqual(true);
    qExpect(preprocessor.isBlock("SKIPPED"))->toEqual(false);
    qExpect(preprocessor.isBlock("KNOWN"))->toEqual(true);
    qExpect(preprocessor.isBlock("WRONG"))->toEqual(false);
    qExpect(preprocessor.isBlock("DEFINED_BLOCK"))->toEqual(true);
    qExpect(preprocessor.isBlock("DEFINED_WRONG"))->toEqual(false);
    qExpect(preprocessor.isBlock("NOT_DEFINED_WRONG"))->toEqual(false);
    qExpect(preprocessor.isBlock("COMPOUND"))->toEqual(true);
    qExpect(preprocessor.isBlock("SHORT_CIRCUIT_WRONG"))->toEqual(false);
    qExpect(preprocessor.isBlock("SHORT_CIRCUIT_RIGHT"))->toEqual(true);
    qExpect(preprocessor.isBlock("CONFLICT"))->toEqual(false);
    qExpect(preprocessor.isBlock("MAYBE"))->toEqual(false);
}

void tst_FormatRules::testRules_shouldRewriteFile_data()
{
    QTest::addColumn<QString >("rules");
    QTest::addColumn<QString >("file");
    QTest::addColumn<QByteArray >("input");
    QTest::addColumn<QByteArray >("output");

    // Control statements of a source file.
    QTest::newRow("control-braces moves a body below in a source")
        << QString(QLL("control-braces")) << QString(QLL("a.cpp"))
        << QByteArray("void f()\n"
            "{\n"
            "    if (x) return;\n"
            "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (x) {\n"
                "        return;\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("control-braces moves a braced body below in a source")
        << QString(QLL("not-space,control-braces")) << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (!myVariable) { myMethod(); }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if ( ! myVariable) {\n"
            "        myMethod();\n"
            "    }\n"
            "}\n");
    QTest::newRow("control-braces moves both bodies of an else line")
        << QString(QLL("control-braces")) << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (x) { a(); } else { b(); }\n"
                "}\n")
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (x) {\n"
                "        a();\n"
                "    } else {\n"
                "        b();\n"
                "    }\n"
                "}\n"
        );
    QTest::newRow("control-braces leaves an empty body")
        << QString(QLL("control-braces")) << QString(QLL("a.cpp"))
        << QByteArray("void f()\n"
            "{\n"
            "    while (next()) {}\n"
            "}\n")
        << QByteArray("void f()\n"
            "{\n"
            "    while (next()) {}\n"
            "}\n");
    QTest::newRow("control-braces keeps a body on its line in a header")
        << QString(QLL("control-braces")) << QString(QLL("a.h"))
        << QByteArray(
            "inline void f()\n"
                "{\n"
                "    if (x) { a(); }\n"
                "    if (y) return;\n"
                "}\n"
        ) << QByteArray(
            "inline void f()\n"
                "{\n"
                "    if (x) { a(); }\n"
                "    if (y) { return; }\n"
                "}\n"
        );

    // Long conditions.
    QTest::newRow("condition-wrap breaks a long conditional expression")
        << QString(QLL("not-space,condition-wrap")) << QString(QLL("a.cpp"))
        << conditionSample(
            "ov = manager ? manager->override() : QSharedPointer<QHostInfoOverride >()"
        ) << QByteArray("if ( ! myFirstCondition\n"
            "    && (mySecond\n"
            "        || (myThird\n"
            "            && (ov = manager ? manager->override()\n"
            "                             : QSharedPointer<QHostInfoOverride >()\n"
            "            )\n"
            "        )\n"
            "    )\n"
            ") {\n"
            "    x();\n"
            "}\n");
    QTest::newRow("condition-wrap keeps a short conditional expression")
        << QString(QLL("not-space,condition-wrap")) << QString(QLL("a.cpp"))
        << conditionSample("ov = m ? m->override() : MyTypeDef()")
        << QByteArray(
            "if ( ! myFirstCondition\n"
                "    && (mySecond\n"
                "        || (myThird\n"
                "            && (ov = m ? m->override() : MyTypeDef())\n"
                "        )\n"
                "    )\n"
                ") {\n"
                "    x();\n"
                "}\n"
        );
    QTest::newRow("condition-wrap leaves a condition that fits")
        << QString(QLL("condition-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (a && (b || c)) {\n"
                "        x();\n"
                "    }\n"
                "}\n"
        ) << QByteArray(
            "void f()\n"
                "{\n"
                "    if (a && (b || c)) {\n"
                "        x();\n"
                "    }\n"
                "}\n"
        );

    // Long conditional expressions.
    QTest::newRow("ternary-wrap breaks before the question mark")
        << QString(QLL("ternary-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    QSharedPointer<QHostInfoOverride > ov = manager ? "
                "manager->override() : QSharedPointer<QHostInfoOverride >();\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    QSharedPointer<QHostInfoOverride > ov = manager\n"
            "        ? manager->override() : QSharedPointer<QHostInfoOverride >();\n"
            "}\n");
    QTest::newRow("ternary-wrap breaks before the colon when only it passes wrapMax")
        << QString(QLL("ternary-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    x = aLongConditionNameComparingSomethingLongerr == \"x\" ? a : bSomeB(1234567);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    x = aLongConditionNameComparingSomethingLongerr == \"x\" ? a\n"
            "                                                           : bSomeB(1234567);\n"
            "}\n");
    QTest::newRow("ternary-wrap keeps both branches within wrapMax")
        << QString(QLL("ternary-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    QSharedPointer<QHostInfoOverride > ov = theManager ? "
                "theManager->currentOverride() : QSharedPointer<QHostInfoOverride >();\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    QSharedPointer<QHostInfoOverride > ov = theManager\n"
            "        ? theManager->currentOverride() : QSharedPointer<QHostInfoOverride >();\n"
            "}\n");
    QTest::newRow("ternary-wrap leaves a statement that fits")
        << QString(QLL("ternary-wrap")) << QString(QLL("a.cpp"))
        << QByteArray("void f()\n"
            "{\n"
            "    int a = b ? c : d;\n"
            "}\n")
        << QByteArray("void f()\n"
            "{\n"
            "    int a = b ? c : d;\n"
            "}\n");
    QTest::newRow("ternary-wrap wraps nested condition group when exceeding wrapConditionsOver")
        << QString(QLL("ternary-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "        start = (before == RPAREN || before == RBRACK) && opener >= 0 ? opener : start - 1;\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "        start = (before == RPAREN\n"
            "                || before == RBRACK)\n"
            "            && opener >= 0\n"
            "            ? opener : start - 1;\n"
            "}\n");
    QTest::newRow("condition-wrap breaks before args-wrap splits inner call")
        << QString(
            QLL("line-join,condition-wrap,args-wrap,condition-close")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (source->token(candidate) != IDENTIFIER\n"
                "        || source->lexem(candidate) != \"QPointer\"\n"
                "        || source->token(candidate + 1) != LANGLE) {\n"
                "        g();\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (source->token(candidate) != IDENTIFIER\n"
            "        || source->lexem(candidate) != \"QPointer\"\n"
            "        || source->token(candidate + 1) != LANGLE\n"
            "    ) {\n"
            "        g();\n"
            "    }\n"
            "}\n");
    QTest::newRow("param-wrap ignores right-hand call of > inside condition")
        << QString(
            QLL("line-join,param-wrap,condition-wrap,args-wrap,condition-close")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if ((after == DOT || after == ARROW)\n"
                "        && textWidth(source->lineText(source->symbolEndLine(cursor)))"
                " > wrapMaxAt(source, source->symbols().at(cursor).from)) {\n"
                "        g();\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if ((after == DOT\n"
            "            || after == ARROW)\n"
            "        && textWidth(source->lineText(source->symbolEndLine(cursor)))\n"
            "            > wrapMaxAt(source, source->symbols().at(cursor).from)\n"
            "    ) {\n"
            "        g();\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap re-wraps split condition when && shares over-80 line")
        << QString(QLL("condition-wrap,args-wrap,condition-close"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (nextComment < comments.size() && comments.at(nextComment).isDoc() && isOnlyWhitespace(\n"
                "            end,\n"
                "            comments.at(nextComment).offset\n"
                "        )\n"
                "        && comments.at(nextComment).offset < limit\n"
                "    ) {\n"
                "        g();\n"
                "    }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if (nextComment < comments.size()\n"
            "        && comments.at(nextComment).isDoc()\n"
            "        && isOnlyWhitespace(\n"
            "            end,\n"
            "            comments.at(nextComment).offset)\n"
            "        && comments.at(nextComment).offset < limit\n"
            "    ) {\n"
            "        g();\n"
            "    }\n"
            "}\n");
    QTest::newRow("param-wrap wraps constructor signature with next-line initializer colon and member function typedef")
        << QString(QLL("param-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "class Reader {\n"
                "    typedef bool (FormatConditionContext::*Question)(const QString & name, bool *value) const;\n"
                "    inline Reader(FormatProjectFiles *files, const QStringList & projects, const QString & qmake, const QStringList & specs)\n"
                "        : m_files(files)\n"
                "    {\n"
                "    }\n"
                "};\n"
        ) << QByteArray("class Reader {\n"
            "    typedef bool (FormatConditionContext::*Question)(\n"
            "            const QString & name,\n"
            "            bool *value\n"
            "        ) const;\n"
            "    inline Reader(\n"
            "            FormatProjectFiles *files,\n"
            "            const QStringList & projects,\n"
            "            const QString & qmake,\n"
            "            const QStringList & specs\n"
            "        )\n"
            "        : m_files(files)\n"
            "    {\n"
            "    }\n"
            "};\n");
    QTest::newRow("args-wrap wraps operator chain inside constructor member initializer")
        << QString(QLL("args-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "FormatAgentGuides::FormatAgentGuides()\n"
                "    : m_folder(QDir::tempPath() + QLatin1Char('/') + FormatAgentGuides::folderPrefix() + QString::number(QCoreApplication::applicationPid()))\n"
                "    , m_count(0)\n"
                "{\n"
                "}\n"
        ) << QByteArray("FormatAgentGuides::FormatAgentGuides()\n"
            "    : m_folder(\n"
            "        QDir::tempPath() + QLatin1Char('/')\n"
            "            + FormatAgentGuides::folderPrefix()\n"
            "            + QString::number(QCoreApplication::applicationPid())\n"
            "    )\n"
            "    , m_count(0)\n"
            "{\n"
            "}\n");
    QTest::newRow("line-join keeps multiline for-loop header and macro tuple exceeding wrapMax")
        << QString(QLL("line-join")) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "Q_GLOBAL_STATIC_WITH_ARGS(QRegularExpression, pattern, (\n"
                "    QString(QLL(\"^[a-zA-Z0-9_]+(?:\\\\s+[a-zA-Z0-9_]+)*$\")),\n"
                "    QRegularExpression::CaseInsensitiveOption\n"
                "))\n"
                "void f()\n"
                "{\n"
                "    for (int candidate = 0;\n"
                "         candidate + 1 < source->symbols().size() && ! guarded;\n"
                "         ++candidate) {\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "Q_GLOBAL_STATIC_WITH_ARGS(QRegularExpression, pattern, (\n"
            "    QString(QLL(\"^[a-zA-Z0-9_]+(?:\\\\s+[a-zA-Z0-9_]+)*$\")),\n"
            "    QRegularExpression::CaseInsensitiveOption\n"
            "))\n"
            "void f()\n"
            "{\n"
            "    for (int candidate = 0;\n"
            "         candidate + 1 < source->symbols().size() && ! guarded;\n"
            "         ++candidate) {\n"
            "    }\n"
            "}\n");
    QTest::newRow("args-wrap wraps overflowing ternary condition inside call argument")
        << QString(QLL("args-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    AstNode *leaf = m_arena->createNode("
                "(t == INTEGER_LITERAL || t == FLOATING_LITERAL || t == STRING_LITERAL || t == CHARACTER_LITERAL || t == BOOLEAN_LITERAL)"
                " ? AstNode::LiteralExpr : AstNode::IdentExpr);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    AstNode *leaf = m_arena->createNode(\n"
            "        (t == INTEGER_LITERAL\n"
            "                || t == FLOATING_LITERAL\n"
            "                || t == STRING_LITERAL\n"
            "                || t == CHARACTER_LITERAL\n"
            "                || t == BOOLEAN_LITERAL)\n"
            "            ? AstNode::LiteralExpr : AstNode::IdentExpr\n"
            "    );\n"
            "}\n");
    QTest::newRow("ternary-wrap wraps nested ternary when keeping branches inline exceeds wrapMax")
        << QString(QLL("ternary-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const QString fallback = config.byRefVariable == FormatFileConfig::LintIgnore ? QLL(\"ignore\") : config.byRefVariable == FormatFileConfig::LintError ? QLL(\"error\") : QLL(\"warn\");\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const QString fallback = config.byRefVariable\n"
            "            == FormatFileConfig::LintIgnore\n"
            "        ? QLL(\"ignore\")\n"
            "        : config.byRefVariable == FormatFileConfig::LintError\n"
            "            ? QLL(\"error\") : QLL(\"warn\");\n"
            "}\n");
    QTest::newRow("condition-wrap keeps inner indent on negated double parens when compact=never")
        << QString(
            QLL("line-join,condition-wrap,condition-close,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// compact = is-root ? never : always\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if ( ! ((c >= QLatin1Char('A') && c <= QLatin1Char('Z')) || (c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('_'))) {\n"
                "                g();\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// compact = is-root ? never : always\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if ( ! ((c >= QLatin1Char('A')\n"
            "                        && c <= QLatin1Char('Z'))\n"
            "                    || (c >= QLatin1Char('a')\n"
            "                        && c <= QLatin1Char('z'))\n"
            "                    || (c >= QLatin1Char('0')\n"
            "                        && c <= QLatin1Char('9'))\n"
            "                    || c == QLatin1Char('_'))\n"
            "            ) {\n"
            "                g();\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap compacts outer paren and lowers padding when compact=always")
        << QString(
            QLL("line-join,condition-wrap,condition-close,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// compact = always\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if ( ! ((c >= QLatin1Char('A') && c <= QLatin1Char('Z')) || (c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('_'))) {\n"
                "                g();\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// compact = always\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if ( ! ((c >= QLatin1Char('A')\n"
            "                    && c <= QLatin1Char('Z'))\n"
            "                || (c >= QLatin1Char('a')\n"
            "                    && c <= QLatin1Char('z'))\n"
            "                || (c >= QLatin1Char('0')\n"
            "                    && c <= QLatin1Char('9'))\n"
            "                || c == QLatin1Char('_')\n"
            "            )) {\n"
            "                g();\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap compacts arbitrary outer parens when compact=always")
        << QString(
            QLL("line-join,condition-wrap,condition-close,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// compact = always\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if ( ! (((((c >= QLatin1Char('A') && c <= QLatin1Char('Z')) || (c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('_')))))) {\n"
                "                g();\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// compact = always\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if ( ! (((((c >= QLatin1Char('A')\n"
            "                    && c <= QLatin1Char('Z'))\n"
            "                || (c >= QLatin1Char('a')\n"
            "                    && c <= QLatin1Char('z'))\n"
            "                || (c >= QLatin1Char('0')\n"
            "                    && c <= QLatin1Char('9'))\n"
            "                || c == QLatin1Char('_')\n"
            "            ))))) {\n"
            "                g();\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap compacts all sub closers when compact=always")
        << QString(
            QLL("line-join,condition-wrap,condition-close,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = always\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        if ( ! ((source->token(index) == IDENTIFIER && (source->token(\n"
                "                index + 1) == SCOPE || source->token(\n"
                "                    index + 1) == LANGLE)) || (source->token(index) == SCOPE && source->token(\n"
                "                        index + 1) == IDENTIFIER))\n"
                "        ) {\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = always\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        if ( ! ((source->token(index) == IDENTIFIER\n"
            "                && (source->token(index + 1) == SCOPE\n"
            "                    || source->token(index + 1) == LANGLE))\n"
            "            || (source->token(index) == SCOPE\n"
            "                && source->token(index + 1) == IDENTIFIER)\n"
            "        )) {\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap closes every broken sub-group on own line when compact=never")
        << QString(
            QLL("line-join,condition-wrap,condition-close,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        if ( ! ((source->token(index) == IDENTIFIER && (source->token(\n"
                "                index + 1) == SCOPE || source->token(\n"
                "                    index + 1) == LANGLE)) || (source->token(index) == SCOPE && source->token(\n"
                "                        index + 1) == IDENTIFIER))\n"
                "        ) {\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        if ( ! ((source->token(index) == IDENTIFIER\n"
            "                    && (source->token(index + 1) == SCOPE\n"
            "                        || source->token(index + 1) == LANGLE\n"
            "                    )\n"
            "                )\n"
            "                || (source->token(index) == SCOPE\n"
            "                    && source->token(index + 1) == IDENTIFIER\n"
            "                )\n"
            "            )\n"
            "        ) {\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap compacts root only when compact=is-root ? always : never")
        << QString(
            QLL("line-join,condition-wrap,condition-close,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = is-root ? always : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        if ( ! ((source->token(index) == IDENTIFIER && (source->token(\n"
                "                index + 1) == SCOPE || source->token(\n"
                "                    index + 1) == LANGLE)) || (source->token(index) == SCOPE && source->token(\n"
                "                        index + 1) == IDENTIFIER))\n"
                "        ) {\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = is-root ? always : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        if ( ! ((source->token(index) == IDENTIFIER\n"
            "                && (source->token(index + 1) == SCOPE\n"
            "                    || source->token(index + 1) == LANGLE\n"
            "                )\n"
            "            )\n"
            "            || (source->token(index) == SCOPE\n"
            "                && source->token(index + 1) == IDENTIFIER\n"
            "            )\n"
            "        )) {\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap keeps inner step on double paren in later operand when compact=is-root ? always : never")
        << QString(
            QLL("line-join,condition-wrap,condition-close,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// compact = is-root ? always : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        if (token == SEMIC\n"
                "            || token == LBRACE\n"
                "            || token == RBRACE\n"
                "            || token == COLON\n"
                "            || ((token == LPAREN\n"
                "                || token == RPAREN)\n"
                "                && k < paren - 2\n"
                "            )\n"
                "        ) {\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// compact = is-root ? always : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        if (token == SEMIC\n"
            "            || token == LBRACE\n"
            "            || token == RBRACE\n"
            "            || token == COLON\n"
            "            || ((token == LPAREN\n"
            "                    || token == RPAREN\n"
            "                )\n"
            "                && k < paren - 2\n"
            "            )\n"
            "        ) {\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("continuation-indent keeps nested step when reusePadding=never even if compact=always")
        << QString(QLL("continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// compact = always\n"
                "// reusePadding = never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (\n"
                "#ifdef FEATURE\n"
                "        ! (a && (first()\n"
                "            || second()))\n"
                "        &&\n"
                "#endif\n"
                "        ready\n"
                "    ) {}\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// compact = always\n"
            "// reusePadding = never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (\n"
            "#ifdef FEATURE\n"
            "        ! (a && (first()\n"
            "                || second()))\n"
            "        &&\n"
            "#endif\n"
            "        ready\n"
            "    ) {}\n"
            "}\n");
    QTest::newRow("line-join and args-wrap keep wrapped multi-arg call past wrapMax instead of collapsing")
        << QString(QLL("line-join,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapArgsAt = spaceUsed > 40%\n"
                "// wrapArgsOver = 3\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    qWarning(\"The default %s does not compile: %s\",\n"
                "        qPrintable(*this),\n"
                "        qPrintable(context->lastErrorForCompile()));\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapArgsAt = spaceUsed > 40%\n"
            "// wrapArgsOver = 3\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    qWarning(\"The default %s does not compile: %s\",\n"
            "        qPrintable(*this),\n"
            "        qPrintable(context->lastErrorForCompile()));\n"
            "}\n");
    QTest::newRow("args-wrap breaks unsplit multi-arg call exceeding wrapMax")
        << QString(QLL("args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapArgsAt = spaceUsed > 40%\n"
                "// wrapArgsOver = 3\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    qWarning(\"The default %s does not compile: %s\", qPrintable(*this), qPrintable(context->lastErrorForCompile()));\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapArgsAt = spaceUsed > 40%\n"
            "// wrapArgsOver = 3\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    qWarning(\n"
            "        \"The default %s does not compile: %s\",\n"
            "        qPrintable(*this),\n"
            "        qPrintable(context->lastErrorForCompile())\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap keeps opening brace on = line for braced initializer past wrapArgsAt")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapArgsAt = spaceUsed > 40%\n"
                "// ```\n"
                "static const char *const fileVariables[] = {\n"
                "    \"SOURCES\", \"HEADERS\", \"OBJECTIVE_SOURCES\", \"PLUGIN_SOURCES\", \"PLUGIN_HEADERS\"\n"
                "};\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapArgsAt = spaceUsed > 40%\n"
            "// ```\n"
            "static const char *const fileVariables[] = {\n"
            "    \"SOURCES\",\n"
            "    \"HEADERS\",\n"
            "    \"OBJECTIVE_SOURCES\",\n"
            "    \"PLUGIN_SOURCES\",\n"
            "    \"PLUGIN_HEADERS\"\n"
            "};\n");
    QTest::newRow("ternary-wrap formats short chained ternary step by step")
        << QString(QLL("ternary-wrap,operator-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        const int count = name == 'x' ? 0 : name == 'u' ? 4 : name == 'U' ? 8 : -1;\n"
                "    }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        const int count = name == 'x' ? 0 : name == 'u'\n"
            "            ? 4 : name == 'U'\n"
            "                ? 8 : -1;\n"
            "    }\n"
            "}\n");
    QTest::newRow("ternary-wrap breaks before ? when next chained condition misses first line")
        << QString(QLL("ternary-wrap,operator-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        const int count = name == 'x' ? 0 : somethingVeryLongHereThatDoesNotFit == 'u' ? 4 : name == 'U' ? 8 : -1;\n"
                "    }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        const int count = name == 'x'\n"
            "            ? 0 : somethingVeryLongHereThatDoesNotFit == 'u'\n"
            "                ? 4 : name == 'U'\n"
            "                    ? 8 : -1;\n"
            "    }\n"
            "}\n");
    QTest::newRow("ternary-wrap splits : onto its own line when both branches miss line")
        << QString(QLL("ternary-wrap,operator-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        const int count = name == 'x' ? somethingVeryLongHereThatDoesNotFit == 0 : somethingVeryLongHereThatDoesNotFit == 'u' ? 4 : name == 'U' ? 8 : -1;\n"
                "    }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        const int count = name == 'x'\n"
            "            ? somethingVeryLongHereThatDoesNotFit == 0\n"
            "            : somethingVeryLongHereThatDoesNotFit == 'u'\n"
            "                ? 4 : name == 'U'\n"
            "                    ? 8 : -1;\n"
            "    }\n"
            "}\n");
    QTest::newRow("operator-wrap keeps << with parenthesized ternary head on first line")
        << QString(QLL("line-join,operator-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                m_program << (token == QLL(\"-\")\n"
                "                    ? QString(QLL(\"op:neg\")) : QString(QLL(\"op:!\")));\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                m_program << (token == QLL(\"-\") ? QString(QLL(\"op:neg\"))\n"
            "                                                : QString(QLL(\"op:!\")));\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("continuation-indent keeps wrapped call argument indent inside ternary : branch")
        << QString(
            QLL("line-join,operator-wrap,args-wrap,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        const QString wanted = function.minimumArguments\n"
                "            == function.maximumArguments\n"
                "            ? QString::number(function.minimumArguments)\n"
                "            : QString(QLL(\"%1 to %2\")).arg(function.minimumArguments).arg(\n"
                "            function.maximumArguments\n"
                "            );\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        const QString wanted = function.minimumArguments\n"
            "                == function.maximumArguments\n"
            "            ? QString::number(function.minimumArguments)\n"
            "            : QString(QLL(\"%1 to %2\")).arg(function.minimumArguments).arg(\n"
            "                function.maximumArguments\n"
            "            );\n"
            "    }\n"
            "}\n");
    QTest::newRow("operator-wrap prefers breaking at > over splitting additive LHS within wrapMax")
        << QString(QLL("line-join,operator-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        const bool exceedsMax = ! isSplit\n"
                "            && arguments.size() >= 2\n"
                "            && ! endsInChain\n"
                "            && column + textWidth(oneLine) + (afterClose == SEMIC ? 1 : 0)\n"
                "                    > wrapMaxAt(source, from);\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        const bool exceedsMax = ! isSplit\n"
            "            && arguments.size() >= 2\n"
            "            && ! endsInChain\n"
            "            && column + textWidth(oneLine) + (afterClose == SEMIC ? 1 : 0)\n"
            "                    > wrapMaxAt(source, from);\n"
            "    }\n"
            "}\n");
    QTest::newRow("operator-wrap keeps a fitting comparison on the = line before breaking at >")
        << QString(QLL("line-join,operator-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapArgsAt = spaceUsed > 40%\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        const bool argumentsBelow = source->symbolLine(arguments.first().first) > line;\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapArgsAt = spaceUsed > 40%\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        const bool argumentsBelow = source->symbolLine(arguments.first().first)\n"
            "                > line;\n"
            "    }\n"
            "}\n");
    QTest::newRow("operator-wrap moves a long comparison below = on one line")
        << QString(QLL("line-join,operator-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        const bool chainHeadFits = column + textWidth(this->oneLine(first, open)) <= wrap;\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        const bool chainHeadFits =\n"
            "            column + textWidth(this->oneLine(first, open)) <= wrap;\n"
            "    }\n"
            "}\n");
    QTest::newRow("operator-wrap unwraps a comparison that fits the previous line")
        << QString(QLL("line-join,operator-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "        const bool chainHeadFits =\n"
                "            column + textWidth(this->oneLine(first, open))\n"
                "                <= wrap;\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        const bool chainHeadFits =\n"
            "            column + textWidth(this->oneLine(first, open)) <= wrap;\n"
            "    }\n"
            "}\n");
    QTest::newRow("args-wrap breaks late single-arg wrapper call when inner call exceeds wrapBegin")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapArgsAt = spaceUsed > 40%\n"
                "// wrapArgsOver = 3\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    structure.addKey(\n"
                "        QString(QLL(\"typedefSuper\")),\n"
                "        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(\n"
                "            new Config::Choice(\n"
                "                FormatFileConfig::superConditionNames(),\n"
                "                FormatFileConfig::superChoices()\n"
                "            )\n"
                "        ),\n"
                "        FormatFileConfig::defaultTypedefSuper()\n"
                "    );\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapArgsAt = spaceUsed > 40%\n"
            "// wrapArgsOver = 3\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    structure.addKey(\n"
            "        QString(QLL(\"typedefSuper\")),\n"
            "        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(\n"
            "            new Config::Choice(\n"
            "                FormatFileConfig::superConditionNames(),\n"
            "                FormatFileConfig::superChoices()\n"
            "            )\n"
            "        ),\n"
            "        FormatFileConfig::defaultTypedefSuper()\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap breaks collapsed single-arg wrapper call when inner call exceeds wrapBegin")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapArgsAt = spaceUsed > 40%\n"
                "// wrapArgsOver = 3\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    structure.addKey(\n"
                "        QString(QLL(\"typedefSuper\")),\n"
                "        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(new Config::Choice(\n"
                "            FormatFileConfig::superConditionNames(),\n"
                "            FormatFileConfig::superChoices()\n"
                "        )),\n"
                "        FormatFileConfig::defaultTypedefSuper()\n"
                "    );\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapArgsAt = spaceUsed > 40%\n"
            "// wrapArgsOver = 3\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    structure.addKey(\n"
            "        QString(QLL(\"typedefSuper\")),\n"
            "        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(\n"
            "            new Config::Choice(\n"
            "                FormatFileConfig::superConditionNames(),\n"
            "                FormatFileConfig::superChoices()\n"
            "            )\n"
            "        ),\n"
            "        FormatFileConfig::defaultTypedefSuper()\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap wraps parenthesized comparison group at > and || without breaking =")
        << QString(QLL("line-join,operator-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapArgsAt = spaceUsed > 40%\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                if (d) {\n"
                "                    if (e) {\n"
                "                        int depth = (source->symbolLine(outerQuestion) > headLine\n"
                "                                || source->symbolLine(outerColon) > headLine)\n"
                "                            ? 1 : 0;\n"
                "                    }\n"
                "                }\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapArgsAt = spaceUsed > 40%\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                if (d) {\n"
            "                    if (e) {\n"
            "                        int depth = (source->symbolLine(outerQuestion) > headLine\n"
            "                            || source->symbolLine(outerColon) > headLine)\n"
            "                            ? 1 : 0;\n"
            "                    }\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("one-statement separates access labels from declarations with blank line for non-variables")
        << QString(QLL("one-statement")) << QString(QLL("a.h"))
        << QByteArray(
            "class Demo\n"
                "{\n"
                "public: static const DocNode * buildDoc(int value);\n"
                "private: void helper();\n"
                "protected: int m_count;\n"
                "private: Q_DISABLE_COPY(Demo)\n"
                "};\n"
                "class AST\n"
                "{\n"
                "public:\n"
                "    AST(int x);\n"
                "};\n"
        ) << QByteArray("class Demo\n"
            "{\n"
            "public:\n\n"
            "    static const DocNode * buildDoc(int value);\n"
            "private:\n\n"
            "    void helper();\n"
            "protected:\n"
            "    int m_count;\n"
            "private:\n"
            "    Q_DISABLE_COPY(Demo)\n"
            "};\n"
            "class AST\n"
            "{\n"
            "public:\n\n"
            "    AST(int x);\n"
            "};\n");
    QTest::newRow("one-statement keeps at most one empty line after access label for variables and macros in change mode")
        << QString(QLL("one-statement")) << QString(QLL("a.h"))
        << QByteArray(
            "class AstArena\n"
                "{\n"
                "public:\n\n\n"
                "    void *allocate();\n"
                "private:\n"
                "    Q_DISABLE_COPY(AstArena)\n"
                "    int m_direct;\n"
                "protected:\n\n"
                "    int m_single;\n"
                "private:\n\n\n"
                "    Q_DISABLE_COPY_MOVE(AstArena)\n"
                "};\n"
        ) << QByteArray("class AstArena\n"
            "{\n"
            "public:\n\n"
            "    void *allocate();\n"
            "private:\n"
            "    Q_DISABLE_COPY(AstArena)\n"
            "    int m_direct;\n"
            "protected:\n\n"
            "    int m_single;\n"
            "private:\n\n"
            "    Q_DISABLE_COPY_MOVE(AstArena)\n"
            "};\n");
    QTest::newRow("one-statement removes empty lines after access label for variables and macros when target is any")
        << QString(QLL("one-statement")) << QString(QLL("a.h"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "class AstArena\n"
                "{\n"
                "public:\n\n\n"
                "    void *allocate();\n"
                "protected:\n\n"
                "    int m_single;\n"
                "private:\n\n\n"
                "    Q_DISABLE_COPY(AstArena)\n"
                "};\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "class AstArena\n"
            "{\n"
            "public:\n\n"
            "    void *allocate();\n"
            "protected:\n"
            "    int m_single;\n"
            "private:\n"
            "    Q_DISABLE_COPY(AstArena)\n"
            "};\n");
    QTest::newRow("operator-wrap preserves access label separate from return pointer declaration")
        << QString(QLL("operator-wrap")) << QString(QLL("a.h"))
        << QByteArray(
            "class AstPrinter\n"
                "{\n"
                "public:\n\n"
                "    static const DocNode * buildDoc(\n"
                "        const AstNode *root,\n"
                "        const QByteArray & source);\n"
                "private:\n\n"
                "    static void resetState();\n"
                "};\n"
        ) << QByteArray("class AstPrinter\n"
            "{\n"
            "public:\n\n"
            "    static const DocNode * buildDoc(\n"
            "        const AstNode *root,\n"
            "        const QByteArray & source);\n"
            "private:\n\n"
            "    static void resetState();\n"
            "};\n");
    QTest::newRow("condition-wrap, line-join, and args-wrap keep call closer inline in condition chains and unwrapped calls")
        << QString(QLL("condition-wrap,line-join,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    foo(a, b\n"
                "    );\n"
                "    foo(veryLongArgumentOne, veryLongArgumentTwo, veryLongArgumentThree, veryLongArgumentFour\n"
                "    );\n"
                "    if (end > last\n"
                "        && findTernary(source, first, end - 1, &question, &colon\n"
                "        )\n"
                "        && end < limit) {\n"
                "        g();\n"
                "    }\n"
                "    if (end > last\n"
                "        && findTernary(veryLongSourceObjectNameHere, firstArgumentIndexName, endIndexName - 1, &questionMarkOffset, &colonMarkOffset\n"
                "        )\n"
                "        && end < limit) {\n"
                "        g();\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    foo(a, b);\n"
            "    foo(\n"
            "        veryLongArgumentOne,\n"
            "        veryLongArgumentTwo,\n"
            "        veryLongArgumentThree,\n"
            "        veryLongArgumentFour\n"
            "    );\n"
            "    if (end > last\n"
            "        && findTernary(source, first, end - 1, &question, &colon)\n"
            "        && end < limit\n"
            "    ) {\n"
            "        g();\n"
            "    }\n"
            "    if (end > last\n"
            "        && findTernary(\n"
            "            veryLongSourceObjectNameHere,\n"
            "            firstArgumentIndexName,\n"
            "            endIndexName - 1,\n"
            "            &questionMarkOffset,\n"
            "            &colonMarkOffset)\n"
            "        && end < limit\n"
            "    ) {\n"
            "        g();\n"
            "    }\n"
            "}\n");
    QTest::newRow("operator-wrap breaks logical return chains past two bundle conditions onto one condition per line")
        << QString(QLL("operator-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "bool isTypeKeyword(Token token)\n"
                "{\n"
                "    return token == CHAR || token == WCHAR || token == BOOL || token == SHORT || token == INT || token == LONG || token == SIGNED || token == UNSIGNED || token == FLOAT || token == DOUBLE || token == VOID;\n"
                "}\n"
        ) << QByteArray("bool isTypeKeyword(Token token)\n"
            "{\n"
            "    return token == CHAR\n"
            "        || token == WCHAR\n"
            "        || token == BOOL\n"
            "        || token == SHORT\n"
            "        || token == INT\n"
            "        || token == LONG\n"
            "        || token == SIGNED\n"
            "        || token == UNSIGNED\n"
            "        || token == FLOAT\n"
            "        || token == DOUBLE\n"
            "        || token == VOID;\n"
            "}\n");
    QTest::newRow("operator-wrap and args-wrap keep non-builder member calls with their owner")
        << QString(QLL("operator-wrap,args-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    {\n"
                "        if (node->needsBraces && node->body && ! node->body->isBlock) {\n"
                "            if (true) {\n"
                "                bodyDoc = m_arena->concat(\n"
                "                    m_arena->text(\"{\"),\n"
                "                    m_arena->indent(m_arena->concat(m_arena->hardline(), bodyDoc)),\n"
                "                    m_arena->hardline(),\n"
                "                    m_arena->text(\"}\")\n"
                "                );\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "    bodyDoc = m_arena->m_sub->indent(m_arena->concat(m_arena->hardline(), bodyDoc));\n"
                "    bodyDoc = createLongArenaBuilder(ctx)->indent(firstVeryLongArgumentNameHere);\n"
                "    bodyDoc = createLongArenaBuilder(ctx)->m_sub->indent(firstLongArgName, secondArg);\n"
                "    bodyDoc = createVeryLongArenaBuilderFactory(ctx, config, flags)->m_sub->indent(firstLongArgName, secondArg);\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    {\n"
            "        if (node->needsBraces && node->body && ! node->body->isBlock) {\n"
            "            if (true) {\n"
            "                bodyDoc = m_arena->concat(\n"
            "                    m_arena->text(\"{\"),\n"
            "                    m_arena->indent(\n"
            "                        m_arena->concat(m_arena->hardline(), bodyDoc)\n"
            "                    ),\n"
            "                    m_arena->hardline(),\n"
            "                    m_arena->text(\"}\")\n"
            "                );\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "    bodyDoc = m_arena->m_sub->indent(\n"
            "        m_arena->concat(m_arena->hardline(), bodyDoc)\n"
            "    );\n"
            "    bodyDoc = createLongArenaBuilder(ctx)\n"
            "        ->indent(firstVeryLongArgumentNameHere);\n"
            "    bodyDoc = createLongArenaBuilder(ctx)->m_sub->indent(\n"
            "        firstLongArgName,\n"
            "        secondArg\n"
            "    );\n"
            "    bodyDoc = createVeryLongArenaBuilderFactory(ctx, config, flags)->m_sub\n"
            "        ->indent(firstLongArgName, secondArg);\n"
            "}\n");
    QTest::newRow("args-wrap keeps chain head within wrapBegin for chained calls")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const QStringList compiled = parser.schema().compile(\n"
                "        key,\n"
                "        parser.rawCode(key),\n"
                "        &context\n"
                "    );\n"
                "    if (true) {\n"
                "        const QString candidate = info.dir().filePath(\n"
                "            stem + QLatin1Char('.') + QString::fromLatin1(sources[i])\n"
                "        );\n"
                "        const QStringList names = specLists.at(i).split(\n"
                "            QLatin1Char(','),\n"
                "            QString::SkipEmptyParts\n"
                "        );\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const QStringList compiled = parser.schema().compile(\n"
            "        key,\n"
            "        parser.rawCode(key),\n"
            "        &context\n"
            "    );\n"
            "    if (true) {\n"
            "        const QString candidate = info.dir().filePath(\n"
            "            stem + QLatin1Char('.') + QString::fromLatin1(sources[i])\n"
            "        );\n"
            "        const QStringList names = specLists.at(i).split(\n"
            "            QLatin1Char(','),\n"
            "            QString::SkipEmptyParts\n"
            "        );\n"
            "    }\n"
            "}\n");
    QTest::newRow("operator-wrap breaks nested logical bundle in expression chain under target=any")
        << QString(QLL("line-join,operator-wrap")) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    {\n"
                "        const bool mayBreak = hasMultipleOrChain\n"
                "            && (fileConfig.wrapArgsOverCondition.isEmpty()\n"
                "                ? isBrace\n"
                "                    || (endsInChain && ( ! isSplit || argumentsBelow))\n"
                "                    || over\n"
                "                    || reachesWrapArgsAt(source, &conditions, i)\n"
                "                : over);\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    {\n"
            "        const bool mayBreak = hasMultipleOrChain\n"
            "            && (fileConfig.wrapArgsOverCondition.isEmpty()\n"
            "                ? isBrace\n"
            "                    || (endsInChain\n"
            "                        && ( ! isSplit || argumentsBelow)\n"
            "                    )\n"
            "                    || over\n"
            "                    || reachesWrapArgsAt(source, &conditions, i)\n"
            "                : over);\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap keeps 1 condition per line across inner pair under target=any")
        << QString(QLL("line-join,condition-wrap,condition-close"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if ((name == \"d_func\"\n"
                "            || name == \"q_func\")\n"
                "        && ! isTypeEnd(previous)\n"
                "        && previous != AND\n"
                "    ) {\n"
                "        if (true) {\n"
                "        } else if ((t == RANGLE || t == GTGT)\n"
                "            && angleDepth > 0 && parenDepth == 0 && braceDepth == 0) {\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if ((name == \"d_func\"\n"
            "            || name == \"q_func\")\n"
            "        && ! isTypeEnd(previous)\n"
            "        && previous != AND\n"
            "    ) {\n"
            "        if (true) {\n"
            "        } else if ((t == RANGLE\n"
            "                || t == GTGT)\n"
            "            && angleDepth > 0\n"
            "            && parenDepth == 0\n"
            "            && braceDepth == 0\n"
            "        ) {\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap keeps an assignment head when wrapConditionsOver is 1")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapConditionsOver = 1\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                const bool labelColon = before == COLON && (source->isAccessLabel(index - 1) || isCaseLabelColon(source, index - 1));\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapConditionsOver = 1\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                const bool labelColon = before == COLON\n"
            "                    && (source->isAccessLabel(index - 1)\n"
            "                        || isCaseLabelColon(source, index - 1));\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("ternary-wrap and continuation-indent keep inner pair at 2 steps under target=any")
        << QString(
            QLL("line-join,ternary-wrap,operator-wrap,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "        start = (before == RPAREN\n"
                "            || before == RBRACK)\n"
                "            && opener >= 0\n"
                "            ? opener : start - 1;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    start = (before == RPAREN\n"
            "            || before == RBRACK)\n"
            "        && opener >= 0\n"
            "        ? opener : start - 1;\n"
            "}\n");
    QTest::newRow("args-wrap keeps fitting logical argument inline under target=any")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const QByteArray body = this->listLines(\n"
                "        open,\n"
                "        close,\n"
                "        items,\n"
                "        isWhole && (isBroken || (keepsLines && spansLines)),\n"
                "        0,\n"
                "        joinCount\n"
                "    );\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const QByteArray body = this->listLines(\n"
            "        open,\n"
            "        close,\n"
            "        items,\n"
            "        isWhole && (isBroken || (keepsLines && spansLines)),\n"
            "        0,\n"
            "        joinCount\n"
            "    );\n"
            "}\n");
    QTest::newRow("wrapConditionsOver=1 breaks logical chain before wrapping its call operand")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapConditionsOver = 1\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const bool nextInMiddle = operators.size() > 1 && isBinaryOperator(nextToken) && ! isLogicalOperator(nextToken) && comparisonRank(nextToken) < 0 && operatorsInMiddleAt(m_document, m_document->symbols().at(nextOperator).from);\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapConditionsOver = 1\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const bool nextInMiddle = operators.size() > 1\n"
            "        && isBinaryOperator(nextToken)\n"
            "        && ! isLogicalOperator(nextToken)\n"
            "        && comparisonRank(nextToken) < 0\n"
            "        && operatorsInMiddleAt(\n"
            "            m_document,\n"
            "            m_document->symbols().at(nextOperator).from\n"
            "        );\n"
            "}\n");
    QTest::newRow("wrapConditionsOver=1 breaks call argument chain and its negated group")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapConditionsOver = 1\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const int extraPad = operatorPaddingFor(m_document, m_conditions, firstOperator, operators.size() > 1 && ! (controlHead && logical), false);\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapConditionsOver = 1\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const int extraPad = operatorPaddingFor(\n"
            "        m_document,\n"
            "        m_conditions,\n"
            "        firstOperator,\n"
            "        operators.size() > 1\n"
            "            && ! (controlHead\n"
            "                && logical),\n"
            "        false\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap wraps stream argument chain instead of nested call")
        << QString(QLL("operator-wrap,args-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    qExpect(folders)->toEqual(QStringList() << root << this->path(QString(QLL(\"a\")))\n"
                "                                            << this->path(QString(QLL(\"a/b\"))));\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    qExpect(folders)->toEqual(\n"
            "        QStringList() << root << this->path(QString(QLL(\"a\")))\n"
            "            << this->path(QString(QLL(\"a/b\")))\n"
            "    );\n"
            "}\n");
    QTest::newRow("args-wrap wraps overflowing split multi-arg call instead of inner call")
        << QString(QLL("operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    qExpect(deep.readLevels(this->path(QString(QLL(\"a/my.txt\"))), QString(QLL(\".toolrc\")),\n"
                "                            &error))->toBeTruthy();\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    qExpect(deep.readLevels(\n"
            "        this->path(QString(QLL(\"a/my.txt\"))),\n"
            "        QString(QLL(\".toolrc\")),\n"
            "        &error\n"
            "    ))->toBeTruthy();\n"
            "}\n");
    QTest::newRow("continuation-indent steps past wrapped call argument operator")
        << QString(QLL("continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    this->write(\n"
                "        QString(QLL(\"rc.ini\")),\n"
                "        \"[Layout]\\n\"\n"
                "        + value + \"\\n\"\n"
                "    );\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    this->write(\n"
            "        QString(QLL(\"rc.ini\")),\n"
            "        \"[Layout]\\n\"\n"
            "            + value + \"\\n\"\n"
            "    );\n"
            "}\n");
    QTest::newRow("line-join and operator-wrap converge on broken builder chain")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "bool f()\n"
                "{\n"
                "    const QString choice = fileConfig\n"
                "        .resolveCached(\n"
                "            QString(QLL(\"structure.typedefSuper\")),\n"
                "            fileConfig.typedefSuperProgram,\n"
                "            &context\n"
                "        )\n"
                "        .toString();\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "bool f()\n"
            "{\n"
            "    const QString choice = fileConfig.resolveCached(\n"
            "        QString(QLL(\"structure.typedefSuper\")),\n"
            "        fileConfig.typedefSuperProgram,\n"
            "        &context\n"
            "    ).toString();\n"
            "}\n");
    QTest::newRow("line-join joins a member that follows a line of closing brackets")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const QByteArray header = m_source.mid(\n"
                "        node->startOffset,\n"
                "        bodyFrom - node->startOffset\n"
                "    )\n"
                "        .trimmed();\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const QByteArray header = m_source.mid(\n"
            "        node->startOffset,\n"
            "        bodyFrom - node->startOffset\n"
            "    ).trimmed();\n"
            "}\n");
    QTest::newRow("line-join keeps a member that already follows closing brackets")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const QByteArray header = m_source.mid(\n"
                "        node->startOffset,\n"
                "        bodyFrom - node->startOffset\n"
                "    ).trimmed();\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const QByteArray header = m_source.mid(\n"
            "        node->startOffset,\n"
            "        bodyFrom - node->startOffset\n"
            "    ).trimmed();\n"
            "}\n");
    QTest::newRow("joinChain=always overrides wrapSubChain and wrapChainAt")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapChainAt = spaceUsed > 40%\n"
                "// wrapSubChain = always\n"
                "// joinChain = always\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    const int answer = service->lookup(record->descriptorFor(currentObject).position).width.detail;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapChainAt = spaceUsed > 40%\n"
            "// wrapSubChain = always\n"
            "// joinChain = always\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    const int answer = service->lookup(\n"
            "        record->descriptorFor(currentObject).position\n"
            "    ).width.detail;\n"
            "}\n");
    QTest::newRow("joinChain uses chainContents and isChainComplex")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapChainAt = spaceUsed > 20%\n"
                "// wrapSubChain = never\n"
                "// joinChain = chainContents(0) < 10 && ! isChainComplex ? always : never\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    const int shortRec = helperMethodName(shortArg).firstMemberName.detailPropertyName;\n"
                "    const int longRec = call(twelveChars1).firstMemberName.extraordinaryDetailName;\n"
                "    const int complexRec = call(shortArg).firstStepWithLongName().secondStepWithName();\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapChainAt = spaceUsed > 20%\n"
            "// wrapSubChain = never\n"
            "// joinChain = chainContents(0) < 10 && ! isChainComplex ? always : never\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    const int shortRec = helperMethodName(shortArg).firstMemberName\n"
            "        .detailPropertyName;\n"
            "    const int longRec = call(twelveChars1).firstMemberName\n"
            "        .extraordinaryDetailName;\n"
            "    const int complexRec = call(shortArg).firstStepWithLongName()\n"
            "        .secondStepWithName();\n"
            "}\n");
    QTest::newRow("long first member steps break the chain and keep its calls' arguments together")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            const QString choice = fileConfig.veryLongFirstMemberName().resolveCached(QString(QLL(\"structure.typedefSuper\")), fileConfig.typedefSuperProgram, QString(QLL(\"structure.typedefSuper\")), fileConfig.typedefSuperProgram, &context).toString();\n"
                "            const QString alt = fileConfig.anVeryLongFirstMemberName().resolveCached(QString(QLL(\"structure.typedefSuper\")), fileConfig.typedefSuperProgram, &context);\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            const QString choice = fileConfig.veryLongFirstMemberName()\n"
            "                .resolveCached(\n"
            "                    QString(QLL(\"structure.typedefSuper\")),\n"
            "                    fileConfig.typedefSuperProgram,\n"
            "                    QString(QLL(\"structure.typedefSuper\")),\n"
            "                    fileConfig.typedefSuperProgram,\n"
            "                    &context\n"
            "                ).toString();\n"
            "            const QString alt = fileConfig.anVeryLongFirstMemberName()\n"
            "                .resolveCached(\n"
            "                    QString(QLL(\"structure.typedefSuper\")),\n"
            "                    fileConfig.typedefSuperProgram,\n"
            "                    &context\n"
            "                );\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("wrapped call head keeps a following member chain on its closing line")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                const QVariant other = Config::Scopes::resolve(function, Q_NULLPTR, QVariantList())->MyOtherMethodWithoutWrappedArgs().MyOtherMethodWithWrappedArgs(saidOtherMethodArgs, andSoOn);\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                const QVariant other = Config::Scopes::resolve(\n"
            "                    function,\n"
            "                    Q_NULLPTR,\n"
            "                    QVariantList()\n"
            "                )->MyOtherMethodWithoutWrappedArgs()\n"
            "                    .MyOtherMethodWithWrappedArgs(\n"
            "                        saidOtherMethodArgs,\n"
            "                        andSoOn\n"
            "                    );\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("wrapped call head keeps a following binary chain on operator lines")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                const QVariant resolved = Config::Scopes::resolve(function, Q_NULLPTR, QVariantList()) + MyOtherMethodWithoutWrappedArgs() + MyOtherMethodWithWrappedArgs(saidOtherMethodArgs, andSoOn);\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                const QVariant resolved =\n"
            "                    Config::Scopes::resolve(\n"
            "                        function,\n"
            "                        Q_NULLPTR,\n"
            "                        QVariantList()\n"
            "                    )\n"
            "                    + MyOtherMethodWithoutWrappedArgs()\n"
            "                    + MyOtherMethodWithWrappedArgs(\n"
            "                        saidOtherMethodArgs,\n"
            "                        andSoOn\n"
            "                    );\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap pads a comparison operator that starts its own line")
        << QString(QLL("line-join,condition-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                if (source->stopsAt(punctuation, window) && end >= column - window && (punctuation < 0 || qAbs(end - column) < qAbs(width + punctuation - column))) {\n"
                "                    continue;\n"
                "                }\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                if (source->stopsAt(punctuation, window)\n"
            "                    && end >= column - window\n"
            "                    && (punctuation < 0\n"
            "                        || qAbs(end - column)\n"
            "                            < qAbs(width + punctuation - column)\n"
            "                    )\n"
            "                ) {\n"
            "                    continue;\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap keeps a comparison operator with its call head when the argument does not fit")
        << QString(QLL("line-join,condition-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (source->stopsAt(punctuation, window) && end >= column - window && (punctuation < 0 || qAbs(end - column) < qAbs(aVeryVeryLongArgumentThatDoesNotFitOnTheFirstLineNorOnTheSecondLine))) {\n"
                "                continue;\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (source->stopsAt(punctuation, window)\n"
            "                && end >= column - window\n"
            "                && (punctuation < 0\n"
            "                    || qAbs(end - column) < qAbs(\n"
            "                        aVeryVeryLongArgumentThatDoesNotFitOnTheFirstLineNorOnTheSecondLine)\n"
            "                )\n"
            "            ) {\n"
            "                continue;\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("line-join keeps a condition over wrapConditionsOver broken")
        << QString(QLL("line-join"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (operators.size() < 2\n"
                "        || close > operators.at(1)\n"
                "    ) {\n"
                "        continue;\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (operators.size() < 2\n"
            "        || close > operators.at(1)\n"
            "    ) {\n"
            "        continue;\n"
            "    }\n"
            "}\n");
    QTest::newRow("line-join keeps a comparison on its padded line in a broken ternary")
        << QString(QLL("line-join"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    const int segmentLast = source->token(next + 2)\n"
                "            == LPAREN ? next + 2 : chainOperators.at(1) - 1;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    const int segmentLast = source->token(next + 2)\n"
            "            == LPAREN ? next + 2 : chainOperators.at(1) - 1;\n"
            "}\n");
    QTest::newRow("args-wrap gives a wrapped argument the same lines twice")
        << QString(
            QLL("args-wrap,line-join,param-wrap,condition-wrap,condition-close")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    for (int i = 0; i < config.scheduledFiles.size(); ++i) {\n"
                "        const QString original = QDir::cleanPath(QFileInfo(\n"
                "            config.scheduledFiles.at(i)\n"
                "        ).absoluteFilePath());\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    for (int i = 0; i < config.scheduledFiles.size(); ++i) {\n"
            "        const QString original = QDir::cleanPath(QFileInfo(\n"
            "            config.scheduledFiles.at(i)\n"
            "        ).absoluteFilePath());\n"
            "    }\n"
            "}\n");
    QTest::newRow("ternary-wrap keeps a comparison head without a blank line")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const int leadPad = holdsTernary ? 0 : (! leadOperators.isEmpty() && comparisonRank(m_document->token(leadOperators.first())) >= 1 ? 0 : 1);\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const int leadPad = holdsTernary\n"
            "        ? 0\n"
            "        : ( ! leadOperators.isEmpty()\n"
            "            && comparisonRank(m_document->token(leadOperators.first())) >= 1\n"
            "            ? 0 : 1);\n"
            "}\n");
    QTest::newRow("args-wrap closes a compact single argument inline")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = is-root ? always : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    for (int i = 0; i < config.scheduledFiles.size(); ++i) {\n"
                "        const QString original = QDir::cleanPath(QFileInfo(\n"
                "                config.scheduledFiles.at(i)\n"
                "            ).absoluteFilePath()\n"
                "        );\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = is-root ? always : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    for (int i = 0; i < config.scheduledFiles.size(); ++i) {\n"
            "        const QString original = QDir::cleanPath(QFileInfo(\n"
            "            config.scheduledFiles.at(i)\n"
            "        ).absoluteFilePath());\n"
            "    }\n"
            "}\n");
    QTest::newRow("args-wrap keeps the close of a non-compact single argument")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    for (int i = 0; i < config.scheduledFiles.size(); ++i) {\n"
                "        const QString original = QDir::cleanPath(QFileInfo(\n"
                "            config.scheduledFiles.at(i)\n"
                "        ).absoluteFilePath());\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    for (int i = 0; i < config.scheduledFiles.size(); ++i) {\n"
            "        const QString original = QDir::cleanPath(QFileInfo(\n"
            "                config.scheduledFiles.at(i)\n"
            "            ).absoluteFilePath()\n"
            "        );\n"
            "    }\n"
            "}\n");
    QTest::newRow("continuation-indent returns a statement after `}` to the brace's padding")
        << QString(QLL("continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "        }\n"
                "                const int value = 1;\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "        }\n"
            "        const int value = 1;\n"
            "    }\n"
            "}\n");
    QTest::newRow("continuation-indent pads comments in a switch case")
        << QString(QLL("continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void dispatch(int mode)\n"
                "{\n"
                "    switch (mode) {\n"
                "        case 1:\n"
                "            // Handles the first mode.\n"
                "            sendPacket(1);\n"
                "            break;\n"
                "            // Handles the second mode.\n"
                "        case 2:\n"
                "            sendPacket(2);\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void dispatch(int mode)\n"
            "{\n"
            "    switch (mode) {\n"
            "    case 1:\n"
            "        // Handles the first mode.\n"
            "        sendPacket(1);\n"
            "        break;\n"
            "    // Handles the second mode.\n"
            "    case 2:\n"
            "        sendPacket(2);\n"
            "    }\n"
            "}\n");
    QTest::newRow("ternary-wrap keeps a `?` beside a two-comparison condition")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = long\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const int spanEnd = (endTok <= limitTok\n"
                "        && this->tokenAt(endTok) == SEMIC) ? endTok : (endTok - 1);\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = long\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const int spanEnd = (endTok <= limitTok\n"
            "        && this->tokenAt(endTok) == SEMIC) ? endTok : (endTok - 1);\n"
            "}\n");
    QTest::newRow("condition-wrap keeps the sum of an `if` head below `<=`")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "                if (textWidth(result.mid(lastLine))\n"
                "                        + 1\n"
                "                        + textWidth(rest)\n"
                "                        + trailing\n"
                "                        <= wrapMax\n"
                "                ) {\n"
                "                    return;\n"
                "                }\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "                if (textWidth(result.mid(lastLine))\n"
            "                        + 1\n"
            "                        + textWidth(rest)\n"
            "                        + trailing\n"
            "                        <= wrapMax\n"
            "                ) {\n"
            "                    return;\n"
            "                }\n"
            "}\n");
    QTest::newRow("ternary option keeps a fitting ternary inline by default")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const int value = isReady ? first : second;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const int value = isReady ? first : second;\n"
            "}\n");

    QTest::newRow("ternary option wrapTernaryCondition = on wraps away from the condition")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapTernaryCondition = on\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const int value = isReady ? first : second;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapTernaryCondition = on\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const int value = isReady\n"
            "        ? first : second;\n"
            "}\n");

    QTest::newRow("ternary option wrapTernaryCondition = off keeps the fitting form")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapTernaryCondition = off\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const int value = isReady ? first : second;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapTernaryCondition = off\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const int value = isReady ? first : second;\n"
            "}\n");

    QTest::newRow("ternary option joinTernary = on keeps the branches together")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// joinTernary = on\n"
                "// wrapTernaryAt = 30\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const int value = isReady ? first : second;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// joinTernary = on\n"
            "// wrapTernaryAt = 30\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const int value = isReady\n"
            "        ? first : second;\n"
            "}\n");

    QTest::newRow("ternary option joinTernary = off gives each branch a line")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// joinTernary = off\n"
                "// wrapTernaryAt = 30\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const int value = isReady\n"
                "        ? first : second;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// joinTernary = off\n"
            "// wrapTernaryAt = 30\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const int value = isReady\n"
            "        ? first\n"
            "        : second;\n"
            "}\n");

    QTest::newRow("ternary option wrapTernaryAt = 40 with wrapTernaryCondition = on and joinTernary = off splits every part")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapTernaryAt = 40\n"
                "// wrapTernaryCondition = on\n"
                "// joinTernary = off\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const int value = isReady ? first : second;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapTernaryAt = 40\n"
            "// wrapTernaryCondition = on\n"
            "// joinTernary = off\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const int value = isReady\n"
            "        ? first\n"
            "        : second;\n"
            "}\n");

    QTest::newRow("ternary option wrapTernaryAt = 30 wraps where wrapMax would not")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapTernaryAt = 30\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const int value = isReady ? first : second;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapTernaryAt = 30\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const int value = isReady\n"
            "        ? first : second;\n"
            "}\n");

    QTest::newRow("ternary option wrapTernaryAt = cfg.wrapBegin wraps at wrapBegin")
        << QString()
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapBegin = 30\n"
                "// wrapTernaryAt = cfg.wrapBegin\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const int value = isReady ? first : second;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapBegin = 30\n"
            "// wrapTernaryAt = cfg.wrapBegin\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const int value = isReady\n"
            "        ? first : second;\n"
            "}\n");
    QTest::newRow("ternary-wrap pads a ternary below its wrapped comparison")
        << QString(QLL("ternary-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "const QString myVariable = somethingLongThatForcesCompareOperatorToFall == somethingLongThatForcesTernaryOperatorToFallToTheNextLine ? \"a value here\" : \"another value here\";\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "const QString myVariable = somethingLongThatForcesCompareOperatorToFall\n"
            "        == somethingLongThatForcesTernaryOperatorToFallToTheNextLine\n"
            "        ? \"a value here\" : \"another value here\";\n");
    QTest::newRow("ternary-wrap keeps a joined ternary beside a logical chain")
        << QString(QLL("ternary-wrap,operator-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "const QString myVariable = somethingLongThatForcesCompareOperatorToFall == somethingLongThatForcesTernaryOperatorToFallToTheNextLine ? \"a value here\" : \"another value here\" && (somethingLongThatForcesCompareOperatorToFall == somethingLongThatForcesTernaryOperatorToFallToTheNextLine ? \"a value here\" : \"another value here\");\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "const QString myVariable = somethingLongThatForcesCompareOperatorToFall\n"
            "        == somethingLongThatForcesTernaryOperatorToFallToTheNextLine\n"
            "        ? \"a value here\" : \"another value here\"\n"
            "    && (somethingLongThatForcesCompareOperatorToFall\n"
            "        == somethingLongThatForcesTernaryOperatorToFallToTheNextLine\n"
            "        ? \"a value here\" : \"another value here\");\n");
    QTest::newRow("ternary-wrap pads a ternary below a fitting comparison")
        << QString(QLL("ternary-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "const QString myVariable = somethingThatFitsA == somethingLongThatFitsB ? \"a value here\" : \"another value here\";\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "const QString myVariable = somethingThatFitsA == somethingLongThatFitsB\n"
            "        ? \"a value here\" : \"another value here\";\n");
    QTest::newRow("ternary-wrap keeps a joined ternary beside its condition after a fitting comparison")
        << QString(QLL("ternary-wrap,operator-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "const QString myVariable = somethingThatFitsA == somethingLongThatFitsB ? \"a value here\" : \"another value here\" && (somethingThatFitsAgainOnItsOwnLine == somethingLongThatFitsB ? \"a value here\" : \"another value here\");\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "const QString myVariable = somethingThatFitsA == somethingLongThatFitsB\n"
            "        ? \"a value here\" : \"another value here\"\n"
            "    && (somethingThatFitsAgainOnItsOwnLine == somethingLongThatFitsB\n"
            "        ? \"a value here\" : \"another value here\");\n");
    QTest::newRow("condition-wrap wraps a comparison operator below a wrapped call head")
        << QString(
            QLL("line-join,condition-wrap,args-wrap,condition-close")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                if (brackets.isEmpty() && comparisonRank(after) >= 0 && hasTernary(source, index, limit) && textWidth(source->codeSlice(source->lineStart(source->symbolLine(index)), source->symbolEnd(limit), true)) > wrapMaxAt(source, source->symbols().at(index).from)) {\n"
                "                    continue;\n"
                "                }\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                if (brackets.isEmpty()\n"
            "                    && comparisonRank(after) >= 0\n"
            "                    && hasTernary(source, index, limit)\n"
            "                    && textWidth(source->codeSlice(\n"
            "                        source->lineStart(source->symbolLine(index)),\n"
            "                        source->symbolEnd(limit),\n"
            "                        true\n"
            "                    ))\n"
            "                        > wrapMaxAt(\n"
            "                            source,\n"
            "                            source->symbols().at(index).from)\n"
            "                ) {\n"
            "                    continue;\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("args-wrap breaks a macro invocation at file scope like a call")
        << QString(QLL("line-join,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "Q_GLOBAL_STATIC_WITH_ARGS(QRegExp, plainName, (QString(QLL(\"(::)?[A-Za-z_*][A-Za-z0-9_*]*(::[A-Za-z_*][A-Za-z0-9_*]*)*\"))));\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "Q_GLOBAL_STATIC_WITH_ARGS(\n"
            "    QRegExp,\n"
            "    plainName,\n"
            "    (QString(QLL(\"(::)?[A-Za-z_*][A-Za-z0-9_*]*(::[A-Za-z_*][A-Za-z0-9_*]*)*\")))\n"
            ");\n");
    QTest::newRow("single-arg wrapper keeps a name-rooted member chain whole below its opening")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                member.resultMetaObject = QMetaType::metaObjectForType(meta->property(item.index).userType());\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                member.resultMetaObject = QMetaType::metaObjectForType(\n"
            "                    meta->property(item.index).userType()\n"
            "                );\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("kept chain argument keeps the call's opening line break")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                logger.logDiagnostic(\n"
                "                    QString(QLL(\"Read this tool's usage instructions at: \\\"%1\\\"\"))\n"
                "                        .arg(usage)\n"
                "                );\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                logger.logDiagnostic(\n"
            "                    QString(QLL(\"Read this tool's usage instructions at: \\\"%1\\\"\"))\n"
            "                        .arg(usage)\n"
            "                );\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("args-wrap wraps overflowing single-arg wrapper call when closing braces push past wrapMax")
        << QString(QLL("line-join,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = is-root ? always : never\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                if (d) {\n"
                "                    if (e) {\n"
                "                        if (g) {\n"
                "                            if (source->isDirectiveLine(\n"
                "                                source->symbolLine(k))\n"
                "                            ) {\n"
                "                                continue;\n"
                "                            }\n"
                "                        }\n"
                "                    }\n"
                "                }\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = is-root ? always : never\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                if (d) {\n"
            "                    if (e) {\n"
            "                        if (g) {\n"
            "                            if (source->isDirectiveLine(\n"
            "                                source->symbolLine(k)\n"
            "                            )) {\n"
            "                                continue;\n"
            "                            }\n"
            "                        }\n"
            "                    }\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("ternary-wrap preserves nested parenthesized ternary inside overflowing branch")
        << QString(QLL("line-join,ternary-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                if (d) {\n"
                "                    const QByteArray stepBase = argumentLine > base\n"
                "                        ? (indentOverrides.contains(argumentLine)\n"
                "                            ? indentOverrides.value(argumentLine)\n"
                "                            : source->indentOf(argumentLine))\n"
                "                        : baseIndent;\n"
                "                }\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                if (d) {\n"
            "                    const QByteArray stepBase = argumentLine > base\n"
            "                        ? (indentOverrides.contains(argumentLine)\n"
            "                            ? indentOverrides.value(argumentLine)\n"
            "                            : source->indentOf(argumentLine))\n"
            "                        : baseIndent;\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("line-join and operator-wrap converge on single-arg member wrapper calls")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = is-root ? always : never\n"
                "// joinChain = chainContents(0) < 15 && ! isChainComplex ? always : never\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            cmds.append(PrintCommand(\n"
                "                makeIndented(cmd.indent, options),\n"
                "                mode,\n"
                "                doc->contents\n"
                "            ));\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = is-root ? always : never\n"
            "// joinChain = chainContents(0) < 15 && ! isChainComplex ? always : never\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            cmds.append(PrintCommand(\n"
            "                makeIndented(cmd.indent, options),\n"
            "                mode,\n"
            "                doc->contents\n"
            "            ));\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("continuation-indent ignores outer condition steps inside wrapped call arguments")
        << QString(
            QLL("line-join,operator-wrap,args-wrap,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = is-root ? always : never\n"
                "// ```\n"
                "bool inspect()\n"
                "{\n"
                "    if ( ! runGit(\n"
                "        QStringList() << QString(QLL(\"rev-parse\"))\n"
                "            << QString(QLL(\"--show-toplevel\")),\n"
                "        &topLevel,\n"
                "        error\n"
                "    )) {\n"
                "        return false;\n"
                "    }\n"
                "    return true;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = is-root ? always : never\n"
            "// ```\n"
            "bool inspect()\n"
            "{\n"
            "    if ( ! runGit(\n"
            "        QStringList() << QString(QLL(\"rev-parse\"))\n"
            "            << QString(QLL(\"--show-toplevel\")),\n"
            "        &topLevel,\n"
            "        error\n"
            "    )) {\n"
            "        return false;\n"
            "    }\n"
            "    return true;\n"
            "}\n");
    QTest::newRow("args-wrap keeps fitting joined chain argument on one line and indents over-threshold member")
        << QString(
            QLL("line-join,operator-wrap,args-wrap,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// joinChain = chainContents(0) < 15 && ! isChainComplex ? always : never\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    const QString root = QDir::fromNativeSeparators(QString::fromLocal8Bit(\n"
                "            topLevel\n"
                "        ).trimmed()\n"
                "    );\n"
                "    const QString root2 = QDir::fromNativeSeparators(\n"
                "        QString::fromLocal8Bit(\"some content that is over 15 chars\")\n"
                "            .trimmed()\n"
                "    );\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// joinChain = chainContents(0) < 15 && ! isChainComplex ? always : never\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    const QString root = QDir::fromNativeSeparators(\n"
            "        QString::fromLocal8Bit(topLevel).trimmed()\n"
            "    );\n"
            "    const QString root2 = QDir::fromNativeSeparators(\n"
            "        QString::fromLocal8Bit(\"some content that is over 15 chars\")\n"
            "            .trimmed()\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap keeps single << inline when trailing joined call wraps")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// joinChain = chainContents(0) < 15 && ! isChainComplex ? always : never\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    this->m_program << QString(QLL(\"r:%1:%2\")).arg(path, QString::number(count));\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// joinChain = chainContents(0) < 15 && ! isChainComplex ? always : never\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    this->m_program << QString(QLL(\"r:%1:%2\")).arg(\n"
            "        path,\n"
            "        QString::number(count)\n"
            "    );\n"
            "}\n");
    QTest::newRow("operator-wrap breaks non-joined .arg after single << when joinChain threshold is 14")
        << QString(QLL("line-join,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// joinChain = chainContents(0) < 14 && ! isChainComplex ? always : never\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    this->m_program << QString(QLL(\"r:%1:%2\")).arg(path, QString::number(count));\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// joinChain = chainContents(0) < 14 && ! isChainComplex ? always : never\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    this->m_program << QString(QLL(\"r:%1:%2\"))\n"
            "        .arg(path, QString::number(count));\n"
            "}\n");
    QTest::newRow("operator-wrap breaks trailing member after parenthesized chain over 15 chars")
        << QString(QLL("line-join,operator-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// joinChain = chainContents(0) < 15 && ! isChainComplex ? always : never\n"
                "// ```\n"
                "void inspect()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            key.name = (this->m_name + QLatin1Char('.') + names.at(n)).toLower();\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// joinChain = chainContents(0) < 15 && ! isChainComplex ? always : never\n"
            "// ```\n"
            "void inspect()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            key.name = (this->m_name + QLatin1Char('.') + names.at(n))\n"
            "                .toLower();\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("wrapArgsOver conditional count is-signature ? 1 : 3 keeps 3-arg chain and inline ternary call")
        << QString(QLL("line-join,param-wrap,operator-wrap,args-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapArgsOver = is-signature ? 1 : 3\n"
                "// joinChain = chainContents(0) < 15 && ! isChainComplex ? always : never\n"
                "// ```\n"
                "void keepSingleParam(int firstLongParameterWithinLimit);\n"
                "void breakTwoParams(const QString & firstLongParam, const QString & secondLongParam);\n"
                "QString formatMsg()\n"
                "{\n"
                "    if (a) {\n"
                "        return QString(QLL(\"can't %1 `%2` since `%3` is undefined.\"))\n"
                "            .arg(QLatin1String(verbs[v][1]), right, token);\n"
                "    }\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                stack << Operand(op == QLL(\"&\") || op == QLL(\"&&\") ? l && r\n"
                "                                                                   : l || r);\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapArgsOver = is-signature ? 1 : 3\n"
            "// joinChain = chainContents(0) < 15 && ! isChainComplex ? always : never\n"
            "// ```\n"
            "void keepSingleParam(int firstLongParameterWithinLimit);\n"
            "void breakTwoParams(\n"
            "        const QString & firstLongParam,\n"
            "        const QString & secondLongParam\n"
            "    );\n"
            "QString formatMsg()\n"
            "{\n"
            "    if (a) {\n"
            "        return QString(QLL(\"can't %1 `%2` since `%3` is undefined.\"))\n"
            "            .arg(QLatin1String(verbs[v][1]), right, token);\n"
            "    }\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                stack << Operand(op == QLL(\"&\") || op == QLL(\"&&\") ? l && r\n"
            "                                                                   : l || r);\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("ternary-wrap keeps a wrapped condition's ternary on its own line")
        << QString(
            QLL("line-join,ternary-wrap,operator-wrap,args-wrap,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const QByteArray lead = isLogicalOperator(m_document->token(\n"
                "        operators.first()\n"
                "    ))\n"
                "        && textWidth(leadOneLine)\n"
                "            <= wrapMaxAt(m_document, m_document->symbols().at(open).from)\n"
                "        ? leadOneLine : this->layout(open + 1, leadLast, column + 1, 0);\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const QByteArray lead = isLogicalOperator(m_document->token(\n"
            "        operators.first()\n"
            "    ))\n"
            "        && textWidth(leadOneLine)\n"
            "            <= wrapMaxAt(m_document, m_document->symbols().at(open).from)\n"
            "        ? leadOneLine : this->layout(open + 1, leadLast, column + 1, 0);\n"
            "}\n");
    QTest::newRow("compact keeps a condition group's close inline under is-condition")
        << QString(QLL("line-join,operator-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = is-root || is-condition ? always : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                const bool isOperand = (isCondition && ! isLogicalOperator(leading)) || isComparison;\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = is-root || is-condition ? always : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                const bool isOperand = (isCondition\n"
            "                        && ! isLogicalOperator(leading))\n"
            "                    || isComparison;\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("compact=never closes a condition group on its own line")
        << QString(QLL("line-join,operator-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            if (c) {\n"
                "                const bool isOperand = (isCondition && ! isLogicalOperator(leading)) || isComparison;\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            if (c) {\n"
            "                const bool isOperand = (isCondition\n"
            "                        && ! isLogicalOperator(leading)\n"
            "                    )\n"
            "                    || isComparison;\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("compact closes an inner condition group under is-condition")
        << QString(
            QLL("line-join,condition-wrap,condition-close,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = is-root || is-condition ? always : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (first < 1\n"
                "        || ( ! isLeadingOperator(source->token(first))\n"
                "            && ! closingLine\n"
                "        )\n"
                "        || source->isDirectiveLine(line)\n"
                "        || source->symbolEndLine(first - 1) >= line\n"
                "    ) {\n"
                "        break;\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = is-root || is-condition ? always : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (first < 1\n"
            "        || ( ! isLeadingOperator(source->token(first))\n"
            "            && ! closingLine)\n"
            "        || source->isDirectiveLine(line)\n"
            "        || source->symbolEndLine(first - 1) >= line\n"
            "    ) {\n"
            "        break;\n"
            "    }\n"
            "}\n");
    // IMPORTANT: the over-indented base line in the input below is the target
    // of this test; the base padding must be corrected before its content.
    QTest::newRow("continuation-indent fixes an over-indented assignment base before padding its content")
        << QString(QLL("line-join,operator-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (ok) {\n"
                "                    const bool eachOperandOnLine = ! firstOperandOverflows\n"
                "                        && ! valueOperators.isEmpty()\n"
                "                        && isLogicalOperator(\n"
                "                            m_document->token(valueOperators.first()))\n"
                "                        && valueOperators.size() + 1\n"
                "                                > m_conditions->conditionsLimit(\n"
                "                                    assignment + 1,\n"
                "                                    valueOperators.size() + 1\n"
                "                                );\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (ok) {\n"
            "        const bool eachOperandOnLine = ! firstOperandOverflows\n"
            "            && ! valueOperators.isEmpty()\n"
            "            && isLogicalOperator(m_document->token(valueOperators.first()))\n"
            "            && valueOperators.size() + 1\n"
            "                    > m_conditions->conditionsLimit(\n"
            "                        assignment + 1,\n"
            "                        valueOperators.size() + 1\n"
            "                    );\n"
            "    }\n"
            "}\n");
    QTest::newRow("wrapConditionsOver=1 breaks a nested group when compact=always")
        << QString(
            QLL("line-join,operator-wrap,args-wrap,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapConditionsOver = 1\n"
                "// compact = always\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            const bool wordComma = before == QLatin1Char(',') && (isTrue || isFalse) != QLL('false') && fileConfig.wrapComma == FormatFileConfig::WrapCommaSoft;\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapConditionsOver = 1\n"
            "// compact = always\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            const bool wordComma = before == QLatin1Char(',')\n"
            "                && (isTrue\n"
            "                    || isFalse)\n"
            "                    != QLL('false')\n"
            "                && fileConfig.wrapComma == FormatFileConfig::WrapCommaSoft;\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("wrapConditionsOver=1 breaks a nested group when compact=never")
        << QString(
            QLL("line-join,operator-wrap,args-wrap,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapConditionsOver = 1\n"
                "// compact = never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        if (b) {\n"
                "            const bool wordComma = before == QLatin1Char(',') && (isTrue || isFalse) != QLL('false') && fileConfig.wrapComma == FormatFileConfig::WrapCommaSoft;\n"
                "        }\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapConditionsOver = 1\n"
            "// compact = never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        if (b) {\n"
            "            const bool wordComma = before == QLatin1Char(',')\n"
            "                && (isTrue\n"
            "                    || isFalse\n"
            "                )\n"
            "                    != QLL('false')\n"
            "                && fileConfig.wrapComma == FormatFileConfig::WrapCommaSoft;\n"
            "        }\n"
            "    }\n"
            "}\n");
    QTest::newRow("wrapConditionsOver=1 keeps an assignment condition group close inline when compact=always")
        << QString(
            QLL("line-join,operator-wrap,args-wrap,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapConditionsOver = 1\n"
                "// compact = always\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        const bool orphanedClose = keepInlineCloser && closeLine > lastArgLine && (lastArgLine == line || isCallInConditionChain(source, i)) && compactAlwaysAt(source, from);\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapConditionsOver = 1\n"
            "// compact = always\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        const bool orphanedClose = keepInlineCloser\n"
            "            && closeLine > lastArgLine\n"
            "            && (lastArgLine == line\n"
            "                || isCallInConditionChain(source, i))\n"
            "            && compactAlwaysAt(source, from);\n"
            "    }\n"
            "}\n");
    QTest::newRow("wrapConditionsOver=1 closes an assignment condition group on its own line when compact=never")
        << QString(
            QLL("line-join,operator-wrap,args-wrap,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapConditionsOver = 1\n"
                "// compact = never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        const bool orphanedClose = keepInlineCloser && closeLine > lastArgLine && (lastArgLine == line || isCallInConditionChain(source, i)) && compactAlwaysAt(source, from);\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapConditionsOver = 1\n"
            "// compact = never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        const bool orphanedClose = keepInlineCloser\n"
            "            && closeLine > lastArgLine\n"
            "            && (lastArgLine == line\n"
            "                || isCallInConditionChain(source, i)\n"
            "            )\n"
            "            && compactAlwaysAt(source, from);\n"
            "    }\n"
            "}\n");
    QTest::newRow("compact=is-root does not compact an assignment condition group")
        << QString(
            QLL("line-join,operator-wrap,args-wrap,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapConditionsOver = 1\n"
                "// compact = is-root ? always : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (a) {\n"
                "        const bool orphanedClose = keepInlineCloser && closeLine > lastArgLine && (lastArgLine == line || isCallInConditionChain(source, i)) && compactAlwaysAt(source, from);\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapConditionsOver = 1\n"
            "// compact = is-root ? always : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (a) {\n"
            "        const bool orphanedClose = keepInlineCloser\n"
            "            && closeLine > lastArgLine\n"
            "            && (lastArgLine == line\n"
            "                || isCallInConditionChain(source, i)\n"
            "            )\n"
            "            && compactAlwaysAt(source, from);\n"
            "    }\n"
            "}\n");
    QTest::newRow("operator-wrap wraps a comparison on the assignment head before moving it below =")
        << QString(QLL("line-join,operator-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (true) {\n"
                "        const bool leadsWithCall = m_document->token(operators.first() - 1) == RPAREN && m_document->match(operators.first() - 1) > first && ! this->fits(column, text, trailing, first);\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (true) {\n"
            "        const bool leadsWithCall = m_document->token(operators.first() - 1)\n"
            "                == RPAREN\n"
            "            && m_document->match(operators.first() - 1) > first\n"
            "            && ! this->fits(column, text, trailing, first);\n"
            "    }\n"
            "}\n");
    QTest::newRow("condition-wrap keeps nested call closers on own lines when compact=is-root")
        << QString(
            QLL("line-join,condition-wrap,args-wrap,condition-close")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// compact = is-root ? always : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    if (alignedUnder && ! conditions.holds(\n"
                "            QString(QLL(\"structure.wrapSignatureAt\")),\n"
                "            fileConfig.wrapSignatureAt,\n"
                "            index,\n"
                "            FormatFileConfig::schema()\n"
                "                ->programFor(QString(QLL(\"structure.wrapSignatureAt\")))\n"
                "        )\n"
                "    ) {\n"
                "        lines = under;\n"
                "    }\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// compact = is-root ? always : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    if (alignedUnder\n"
            "        && ! conditions.holds(\n"
            "            QString(QLL(\"structure.wrapSignatureAt\")),\n"
            "            fileConfig.wrapSignatureAt,\n"
            "            index,\n"
            "            FormatFileConfig::schema()\n"
            "                ->programFor(QString(QLL(\"structure.wrapSignatureAt\")))\n"
            "        )\n"
            "    ) {\n"
            "        lines = under;\n"
            "    }\n"
            "}\n");
    QTest::newRow("wrapConditionsOver=1 breaks before || of a parenthesized logical group")
        << QString(
            QLL("line-join,operator-wrap,args-wrap,continuation-indent")
        ) << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapConditionsOver = 1\n"
                "// compact = is-root ? always : never\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    const bool mayBreak = wrapsOverflowingSingleArg || (hasMultipleOrChain && conditions.argsOver(i, arguments.size()));\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapConditionsOver = 1\n"
            "// compact = is-root ? always : never\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    const bool mayBreak = wrapsOverflowingSingleArg\n"
            "        || (hasMultipleOrChain\n"
            "            && conditions.argsOver(i, arguments.size())\n"
            "        );\n"
            "}\n");
    QTest::newRow("operator-wrap keeps stream continuation padding at zero for new calls")
        << QString(QLL("operator-wrap"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    rules << new FormatCheckDescription(\n"
                "        \"one\",\n"
                "        \"Short one.\"\n"
                "    ) << new FormatCheckDescription(\n"
                "        \"two\",\n"
                "        \"Short two.\"\n"
                "    );\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    rules << new FormatCheckDescription(\n"
            "        \"one\",\n"
            "        \"Short one.\"\n"
            "    ) << new FormatCheckDescription(\n"
            "        \"two\",\n"
            "        \"Short two.\"\n"
            "    );\n"
            "}\n");
    QTest::newRow("comparison after a wrapped call takes one step past its closing line")
        << QString(QLL("line-join,operator-wrap,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// target = any\n"
                "// wrapConditionsOver = 1\n"
                "// ```\n"
                "void f()\n"
                "{\n"
                "    bool fits = ! leftOperators.isEmpty() && textWidth(m_document->codeSlice(start, m_document->symbols().at(leftOperators.first()).from)) <= maximum;\n"
                "}\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// target = any\n"
            "// wrapConditionsOver = 1\n"
            "// ```\n"
            "void f()\n"
            "{\n"
            "    bool fits = ! leftOperators.isEmpty()\n"
            "        && textWidth(m_document->codeSlice(\n"
            "            start,\n"
            "            m_document->symbols().at(leftOperators.first()).from\n"
            "        ))\n"
            "            <= maximum;\n"
            "}\n");
    const QByteArray paddingSettings =
        "// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapBegin = 27\n"
            "// wrapMax = 27\n"
            "// ```\n";
    QTest::newRow("padding keeps function call arguments one step past the assignment line")
        << QString()
        << QString(QLL("a.cpp"))
        << (paddingSettings + "int myVar = myFunc(myArgToMyFunc) + 1;\n")
        << (paddingSettings + "int myVar = myFunc(\n"
            "    myArgToMyFunc\n"
            ")\n"
            "    + 1;\n");
    QTest::newRow("padding keeps a parenthesized operand inside the assignment padding")
        << QString()
        << QString(QLL("a.cpp"))
        << (paddingSettings + "int myVar = (myArgToMyParenthesis) + 1;\n")
        << (paddingSettings + "int myVar = (\n"
            "        myArgToMyParenthesis\n"
            "    )\n"
            "    + 1;\n");
    QTest::newRow("padding indents an operator continuing a wrapped argument")
        << QString()
        << QString(QLL("a.cpp"))
        << (paddingSettings
            + "int myVar = myFunc(myArgToMyParenthesis + 1) + 1;\n"
        ) << (paddingSettings + "int myVar = myFunc(\n"
            "    myArgToMyParenthesis\n"
            "        + 1\n"
            ")\n"
            "    + 1;\n");
    const QByteArray streamPaddingSettings =
        "// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapBegin = 30\n"
            "// wrapMax = 30\n"
            "// ```\n";
    QTest::newRow("padding keeps a stream operand inside the operator padding")
        << QString()
        << QString(QLL("a.cpp"))
        << (streamPaddingSettings + "myVar << (myArgToMyParenthesis);\n")
        << (streamPaddingSettings + "myVar << (\n"
            "        myArgToMyParenthesis\n"
            "    );\n");
    const QByteArray narrowPaddingSettings =
        "// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapBegin = 23\n"
            "// wrapMax = 23\n"
            "// ```\n";
    QTest::newRow("padding keeps a compound assignment value below its operator")
        << QString()
        << QString(QLL("a.cpp"))
        << (narrowPaddingSettings + "myFunc2(arg1) += \"value\";\n")
        << (narrowPaddingSettings + "myFunc2(arg1) +=\n"
            "    \"value\";\n");
    QTest::newRow("wrapStringLines splits a literal at its newline escapes")
        << QString(QLL("line-join,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "void f()\n"
                "{\n"
                "    const char *text = \"my string\\nline 2\\nand so on\";\n"
                "}\n"
        ) << QByteArray("void f()\n"
            "{\n"
            "    const char *text = \"my string\\n\"\n"
            "        \"line 2\\n\"\n"
            "        \"and so on\";\n"
            "}\n");
    QTest::newRow("wrapStringLines keeps a short string line with the one before it")
        << QString(QLL("line-join,continuation-indent"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapStringLines = 5\n"
                "// ```\n"
                "const char *text = \"my string\\nline 2\\ntiny\\nand so on\";\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapStringLines = 5\n"
            "// ```\n"
            "const char *text = \"my string\\n\"\n"
            "    \"line 2\\ntiny\\n\"\n"
            "    \"and so on\";\n");
    QTest::newRow("wrapStringLines zero leaves string literals as they are")
        << QString(QLL("line-join"))
        << QString(QLL("a.cpp"))
        << QByteArray(
            "// @formatter:\n"
                "// ```\n"
                "// [Structure]\n"
                "// wrapStringLines = 0\n"
                "// ```\n"
                "const char *text = \"my string\\nline 2\\nand so on\";\n"
        ) << QByteArray("// @formatter:\n"
            "// ```\n"
            "// [Structure]\n"
            "// wrapStringLines = 0\n"
            "// ```\n"
            "const char *text = \"my string\\nline 2\\nand so on\";\n");
}

/// Formats each row's input as the file named in the row, of a project with
/// the default settings, with the row's rules, joined by commas.
void tst_FormatRules::testRules_shouldRewriteFile()
{
    QFETCH(QString, rules);
    QFETCH(QString, file);
    QFETCH(QByteArray, input);
    QFETCH(QByteArray, output);
    QTemporaryDir dir;
    writeProject(dir, QStringList());
    const QString path = dir.path() + QLatin1Char('/') + file;
    const FormatResult result = qMove(this->formatWith(
        rules,
        input,
        path
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(output);

    // Formats the result again, which changes nothing.
    const FormatResult again = qMove(this->formatWith(
        rules,
        result.text,
        path
    ));
    qExpect(again.text)->toEqual(output);
}

/// Builds the file of the `thisMode` tests: a base class `B`, then a class
/// `W` with the inline method body `get` and the outline method body `run`,
/// then a class template `V` with the outline method body `templateRun`.
static QByteArray thisModeFile(
        const QByteArray & get, const QByteArray & run,
        const QByteArray & templateRun)
{
    return "class B\n"
        "{\n"
        "public:\n"
        "    void base();\n"
        "    int m_b;\n"
        "};\n"
        "class W : public B\n"
        "{\n"
        "public:\n"
        "    void run();\n"
        "    inline int get() const { "
        + get
        + " }\n"
            "    int m_x;\n"
            "};\n"
            "template <typename T>\n"
            "class V : public B\n"
            "{\n"
            "public:\n"
            "    void run();\n"
            "    T m_v;\n"
            "};\n"
            "void W::run()\n"
            "{\n"
        + run + "}\n"
            "template <typename T>\n"
            "void V<T>::run()\n"
            "{\n"
        + templateRun + "}\n";
}

void tst_FormatRules::testThisMode_shouldFollowSettings_data()
{
    QTest::addColumn<QString >("thisMode");
    QTest::addColumn<QString >("file");
    QTest::addColumn<QByteArray >("output");
    QTest::newRow("default in a source") << QString() << QString(QLL("a.cpp"))
        << thisModeFile(
            "return m_x + this->m_b;",
            "    m_x = 1;\n"
                "    this->m_b = 2;\n"
                "    this->base();\n",
            "    m_v = T();\n"
                "    this->base();\n"
        );
    QTest::newRow("default in a header") << QString() << QString(QLL("a.h"))
        << thisModeFile(
            "return m_x + this->m_b;",
            "    this->m_x = 1;\n"
                "    this->m_b = 2;\n"
                "    this->base();\n",
            "    this->m_v = T();\n"
                "    this->base();\n"
        );
    QTest::newRow("always") << QString(QLL("always")) << QString(QLL("a.cpp"))
        << thisModeFile(
            "return this->m_x + this->m_b;",
            "    this->m_x = 1;\n"
                "    this->m_b = 2;\n"
                "    this->base();\n",
            "    this->m_v = T();\n"
                "    this->base();\n"
        );
    QTest::newRow("never, keeping what exists")
        << QString(QLL("never | already-existing")) << QString(QLL("a.cpp"))
        << thisModeFile(
            "return m_x + m_b;",
            "    m_x = 1;\n"
                "    m_b = 2;\n"
                "    this->base();\n",
            "    m_v = T();\n"
                "    base();\n"
        );
    QTest::newRow("never, dropping what exists")
        << QString(QLL("never")) << QString(QLL("a.cpp"))
        << thisModeFile(
            "return m_x + m_b;",
            "    m_x = 1;\n"
                "    m_b = 2;\n"
                "    base();\n",
            "    m_v = T();\n"
                "    base();\n"
        );
    QTest::newRow("base members of templates, keeping what exists")
        << QString(
            QLL("(is-base-member & is-template) | already-existing"))
        << QString(QLL("a.cpp"))
        << thisModeFile(
            "return m_x + m_b;",
            "    m_x = 1;\n"
                "    m_b = 2;\n"
                "    this->base();\n",
            "    m_v = T();\n"
                "    this->base();\n"
        );
    QTest::newRow("outline bodies of a source") << QString(
            QLL("is-outline & is-non-header"))
        << QString(QLL("a.cpp"))
        << thisModeFile(
            "return m_x + m_b;",
            "    this->m_x = 1;\n"
                "    this->m_b = 2;\n"
                "    this->base();\n",
            "    this->m_v = T();\n"
                "    this->base();\n"
        );
    QTest::newRow("outline bodies of a source, in a header")
        << QString(QLL("is-outline & is-non-header")) << QString(QLL("a.h"))
        << thisModeFile(
            "return m_x + m_b;",
            "    m_x = 1;\n"
                "    m_b = 2;\n"
                "    base();\n",
            "    m_v = T();\n"
                "    base();\n"
        );
}

/// Formats one file with the `outline-this` rule under each row's
/// `[Relations] thisMode` (the default for an empty one); the input says
/// `this->` only in front of `base()` in `W::run()`.
void tst_FormatRules::testThisMode_shouldFollowSettings()
{
    QFETCH(QString, thisMode);
    QFETCH(QString, file);
    QFETCH(QByteArray, output);
    QTemporaryDir dir;
    QStringList files;
    if ( ! thisMode.isEmpty()) {
        files << QString(QLL(".formatrc"))
            << QString(QLL("[Relations]\n"
                "thisMode = %1\n")).arg(thisMode);
    }
    writeProject(dir, files);
    const QString path = dir.path() + QLatin1Char('/') + file;
    const QByteArray input = thisModeFile(
        "return m_x + m_b;",
        "    m_x = 1;\n"
            "    m_b = 2;\n"
            "    this->base();\n",
        "    m_v = T();\n"
            "    base();\n"
    );
    const FormatResult result = qMove(this->formatWith(
        QString(QLL("outline-this")),
        input,
        path
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(output);
    const FormatResult again = qMove(this->formatWith(
        QString(QLL("outline-this")),
        result.text,
        path
    ));
    qExpect(again.text)->toEqual(output);
}

void tst_FormatRules::testThisMode_shouldDefaultToBaseExistingAndHeaderOutline()
{
    const Config::Evaluator::Context testContext(false);
    const QStringList program = FormatFileConfig().thisMode;
    qExpect(program)->toEqual(FormatFileConfig::schema()->programFor(
        QString(QLL("relations.thisMode"))));
    const QString outline = QString(QLL("is-outline"));
    QSet<QString > holding;
    holding << QString(QLL("is-base-member"));
    qExpect(Config::Condition::resolve(program, holding, &testContext).toBool())
        ->toBeTruthy();
    holding.clear();
    holding << outline << QString(QLL("is-non-header"));
    qExpect(Config::Condition::resolve(program, holding, &testContext).toBool())
        ->toBeFalsy();
    holding.clear();
    holding << outline << QString(QLL("is-header"));
    qExpect(Config::Condition::resolve(program, holding, &testContext).toBool())
        ->toBeTruthy();
    holding.clear();
    holding << QString(QLL("already-existing"));
    qExpect(Config::Condition::resolve(program, holding, &testContext).toBool())
        ->toBeTruthy();
}

void tst_FormatRules::testThisMode_shouldRejectUnknownName()
{
    QTemporaryDir dir;
    writeProject(dir, QStringList() << QString(QLL(".formatrc"))
        << QString(QLL("[Relations]\n"
            "thisMode = is-base | always\n"))
    );
    const FormatResult result = qMove(
        this->formatWith(
            QString(QLL("outline-this")),
            "int a;\n",
            dir.path() + QLL("/a.cpp")
        )
    );
    qExpect(result.error)
        ->toContain(QString(QLL(".formatrc: [Relations] thisMode = is-base | always: use")));
}

/// Formats blocks inside outline bodies under the default
/// `[Relations] thisMode`: the `this->` in a block stays, a base member
/// gets one, and the own member of a class template stays bare.
void tst_FormatRules::testThisMode_shouldReachMembersInBlocks()
{
    const QByteArray input = thisModeFile(
        "return m_x;",
        "    if (m_x) {\n"
            "        this->m_x = m_b;\n"
            "    }\n",
        "    for (;;) {\n"
            "        m_v = T();\n"
            "    }\n"
    );
    const QByteArray output = thisModeFile(
        "return m_x;",
        "    if (m_x) {\n"
            "        this->m_x = this->m_b;\n"
            "    }\n",
        "    for (;;) {\n"
            "        m_v = T();\n"
            "    }\n"
    );
    QTemporaryDir dir;
    writeProject(dir, QStringList());
    const FormatResult result = qMove(
        this->formatWith(
            QString(QLL("outline-this")),
            input,
            dir.path() + QLL("/a.cpp")
        )
    );
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(output);
}

/// Builds the index of the `occurrence`-th symbol (counting from 0) of
/// `document` spelled `lexem`, or -1 when there is none.
static int symbolIndex(
        const FormatDocument & document, const QByteArray & lexem,
        int occurrence = 0)
{
    for (int i = 0; i < document.symbols().size(); ++i) {
        if (document.lexem(i) == lexem && occurrence-- == 0) {
            return i;
        }
    }
    return -1;
}

void tst_FormatRules::testScopeConditions_shouldReadSnapshot()
{
    QTemporaryDir directory;
    qExpect(directory.isValid())->toBeTruthy();
    const QString headerPath = directory.path() + QLL("/base.h");
    const QString snapshotPath = directory.path() + QLL("/snapshot.h");
    QFile header(headerPath);
    qExpect(header.open(QIODevice::WriteOnly))->toBeTruthy();
    header.write("class B { public: int oldMember; };\n");
    header.close();
    QFile snapshot(snapshotPath);
    qExpect(snapshot.open(QIODevice::WriteOnly))->toBeTruthy();
    snapshot.write("class B { public: int wanted; };\n");
    snapshot.close();
    FormatConfig config;
    config.snapshots.insert(headerPath, snapshotPath);
    FormatDocument document(
        "#include \"base.h\"\nclass W : public B { void run() { wanted = 1; } };\n",
        directory.path() + QLL("/main.cpp"), QStringList(), config.snapshots);
    document.setFormatConfig(config);
    FormatScopeConditions conditions(&document);
    qExpect(conditions.holding(symbolIndex(document, "wanted"))
                .contains(QString(QLL("is-base-member"))))->toBeTruthy();
}

/// Asks the conditions for tokens of every kind of scope, the way any rule
/// may: file scope, a template's class body, an inline body, and the
/// outline bodies of a class and of a class template.
void tst_FormatRules::testScopeConditions_shouldNameScopeOfToken()
{
    const QByteArray text = thisModeFile(
        "return m_x + this->m_b;",
        "    m_x = 1;\n"
            "    this->m_b = 2;\n"
            "    if (m_x) {\n"
            "        this->m_x = m_b;\n"
            "    }\n",
        "    m_v = T();\n"
    );
    const FormatDocument document(
        text,
        QString(QLL("a.h"))
    );
    FormatScopeConditions conditions(&document);
    const QString always = QString(QLL("always"));
    const QString header = QString(QLL("is-header"));
    const QString outline = QString(QLL("is-outline"));
    const QString templated = QString(QLL("is-template"));
    const QString base = QString(QLL("is-base-member"));
    const QString existing = QString(QLL("already-existing"));
    const QString isNew = QString(QLL("is-new"));

    // A file-scope token is in no class.
    qExpect(conditions.holding(symbolIndex(document, "class")))
        ->toEqual(QSet<QString >() << always << header << isNew);
    // The class template's own field, in its class body.
    qExpect(conditions.holding(symbolIndex(document, "m_v")))
        ->toEqual(
            QSet<QString >() << always << header << templated << isNew
        );
    // The inline body of `W::get()`: an own member, then a base member.
    qExpect(conditions.holding(symbolIndex(document, "m_x", 0)))
        ->toEqual(QSet<QString >() << always << header << isNew);
    qExpect(conditions.holding(symbolIndex(document, "m_b", 1)))
        ->toEqual(
            QSet<QString >() << always << header << base << existing << isNew
        );
    // The outline body of `W::run()`.
    qExpect(conditions.holding(symbolIndex(document, "m_x", 2)))
        ->toEqual(
            QSet<QString >() << always << header << outline << isNew
        );
    qExpect(conditions.holding(symbolIndex(document, "m_b", 2)))
        ->toEqual(
            QSet<QString >() << always
                << header
                << outline
                << base
                << existing
                << isNew
        );
    // A block inside the outline body of `W::run()`.
    qExpect(conditions.holding(symbolIndex(document, "m_x", 4)))
        ->toEqual(
            QSet<QString >() << always << header << outline << existing << isNew
        );
    qExpect(conditions.holding(symbolIndex(document, "m_b", 3)))
        ->toEqual(
            QSet<QString >() << always << header << outline << base << isNew
        );
    // The outline body of `V<T>::run()`.
    qExpect(conditions.holding(symbolIndex(document, "m_v", 1)))
        ->toEqual(
            QSet<QString >() << always
                << header
                << outline
                << templated
                << isNew
        );

    // The same code in a source file.
    const FormatDocument source(
        text,
        QString(QLL("a.cpp"))
    );
    FormatScopeConditions sourceConditions(&source);
    qExpect(sourceConditions.holding(symbolIndex(source, "m_x", 2)))
        ->toEqual(
            QSet<QString >() << always
                << QString(QLL("is-non-header"))
                << outline
                << isNew
        );
}

/// Asks the document for the scope of a lambda's body, in a function and at
/// the file's own scope: a body of its own, as a function's is, holding the
/// tokens that the outermost function body holds.
void tst_FormatRules::testScopeConditions_shouldTreatALambdaBodyAsAScope()
{
    const QByteArray text(
        "void run()\n"
            "{\n"
            "    const auto total = [&](int seat) {\n"
            "        used = seat;\n"
            "    };\n"
            "}\n"
            "static const auto maker = [&]() {\n"
            "    created = 1;\n"
            "};\n"
    );
    const FormatDocument document(
        text,
        QString()
    );
    const int body = symbolIndex(document, "{", 0);
    const int used = symbolIndex(document, "used");
    const int created = symbolIndex(document, "created");
    // A lambda body in a function is a scope of its own, holding its lines.
    qExpect(
        document.braceScope(used - 1)
    )->toEqual(
        FormatDocument::FunctionScope
    );
    qExpect(document.scopeOf(used))->toEqual(FormatDocument::FunctionScope);
    qExpect(document.enclosingFunctionBody(used))->toEqual(body);
    // A lambda body at the file's own scope is the function body there.
    qExpect(
        document.braceScope(created - 1)
    )->toEqual(
        FormatDocument::FunctionScope
    );
    qExpect(document.enclosingFunctionBody(created))->toEqual(created - 1);
}

/// Asks for a layout that joins expressions, `[Structure] target = any`, to
/// keep the lines of a lambda's body, which is a function scope, not a list.
void tst_FormatRules::testScopeConditions_shouldKeepLambdaBodiesOnTheirLines()
{
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("line-join");
    config.assignments << QString(QLL("structure.target=any"));
    const QByteArray text(
        "void run()\n"
            "{\n"
            "    const auto total = [&]() -> int {\n"
            "        one = g(i);\n"
            "        return h(one);\n"
            "    };\n"
            "}\n"
    );
    const FormatResult result = formatter.format(
        text,
        QString(),
        QStringList(),
        config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.text)->toEqual(text);
}

/// Asks for the same layout to keep the lines of a lambda's body that sits in
/// a braced list, while the list's own lines join.
void tst_FormatRules::testScopeConditions_shouldKeepALambdaBodyInAList()
{
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("line-join");
    config.assignments << QString(QLL("structure.target=any"));
    const QByteArray text(
        "void run()\n"
            "{\n"
            "    const QVector<int > values{\n"
            "        [](int value) {\n"
            "            return value + 1;\n"
            "        }(1),\n"
            "    };\n"
            "}\n"
    );
    const QByteArray joined(
        "void run()\n"
            "{\n"
            "    const QVector<int > values{ [](int value) {\n"
            "            return value + 1;\n"
            "        }(1), };\n"
            "}\n"
    );
    const FormatResult result = formatter.format(
        text,
        QString(),
        QStringList(),
        config
    );
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(result.text)->toEqual(joined);
}

/// Asks for a condition whose term misses a value, such as `is()` of an
/// unknown kind: the default condition decides instead.
void tst_FormatRules::testScopeConditions_shouldFallBackWithoutValue()
{
    const FormatDocument document(
        "void f()\n"
            "{\n"
            "    run(first);\n"
            "}\n",
        QString(QLL("a.h"))
    );
    FormatScopeConditions conditions(&document);
    const QStringList names = FormatScopeConditions::names();
    QStringList program;
    QStringList fallback;
    QString error;
    QStringList missing;
    qExpect(compileConditionForTest(
        QString(QLL("spaceUsed > 40% | never")),
        names,
        &program,
        &error
    ))->toBeTruthy();
    qExpect(compileConditionForTest(
        QString(QLL("is(other) | never")),
        names,
        &missing,
        &error
    ))->toBeTruthy();
    qExpect(compileConditionForTest(
        QString(QLL("is-header")),
        names,
        &fallback,
        &error
    ))->toBeTruthy();
    const int token = symbolIndex(document, "run");
    const QString key = QString(QLL("structure.wrapArgsAt"));
    qExpect(conditions.holds(key, missing, token, fallback))->toBeTruthy();
    qExpect(conditions.holds(key, program, token, 50, fallback))->toBeTruthy();
    qExpect(conditions.holds(key, program, token, 30, fallback))->toBeFalsy();
}

/// Tells `is(<kind>)` of the list at a token, read from the document each
/// time: the `(` of an `if` is a condition, a call's `(` is a call, and the
/// `{` of a brace initializer list is an array.
void tst_FormatRules::testScopeConditions_shouldTellTargetKinds()
{
    const FormatDocument document(
        "void check()\n"
            "{\n"
            "    if (ready(first, second)) {\n"
            "        int values[] = {1, 2};\n"
            "    }\n"
            "}\n"
    );
    FormatScopeConditions conditions(&document);
    const int condition = symbolIndex(document, "if") + 1;
    const int call = symbolIndex(document, "ready") + 1;
    const int array = symbolIndex(document, "1") - 1;
    bool value = false;
    qExpect(conditions.targetIs(
        condition,
        QString(QLL("condition")),
        &value
    ))->toBeTruthy();
    qExpect(value)->toBeTruthy();
    qExpect(conditions.targetIs(condition, QString(QLL("call")), &value))
        ->toBeTruthy();
    qExpect(value)->toBeFalsy();
    qExpect(conditions.targetIs(call, QString(QLL("Call")), &value))
        ->toBeTruthy();
    qExpect(value)->toBeTruthy();
    qExpect(conditions.targetIs(call, QString(QLL("condition")), &value))
        ->toBeTruthy();
    qExpect(value)->toBeFalsy();
    qExpect(conditions.targetIs(array, QString(QLL("array")), &value))
        ->toBeTruthy();
    qExpect(value)->toBeTruthy();
    qExpect(conditions.targetIs(array, QString(QLL("condition")), &value))
        ->toBeTruthy();
    qExpect(value)->toBeFalsy();
    qExpect(conditions.targetIs(call, QString(QLL("other")), &value))
        ->toBeFalsy();

    QStringList program;
    QString error;
    qExpect(
        compileConditionForTest(
            QString(QLL("is(condition)")), FormatScopeConditions::names(),
            &program, &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    const QString key = QString(QLL("structure.wrapArgsAt"));
    qExpect(conditions.holds(key, program, condition))->toBeTruthy();
    qExpect(conditions.holds(key, program, call))->toBeFalsy();
}

/// A plain count decides by the count alone, whatever space the caller
/// gives; a condition reads that space as its `spaceRemaining`.
void tst_FormatRules::testScopeConditions_shouldCountOverWithGivenSpace()
{
    FormatDocument document(
        "void check() { if (ready() && valid() && safe()) { run(a, b, c); } }\n"
    );
    const int condition = symbolIndex(document, "if") + 1;
    const int call = symbolIndex(document, "run") + 1;
    FormatScopeConditions conditions(&document);
    FormatFileConfig config;
    config.wrapArgsOver = 2;
    config.wrapArgsOverCondition.clear();
    config.wrapConditionsOver = 2;
    config.wrapConditionsOverCondition.clear();
    document.setConfig(config);
    qExpect(conditions.argsOver(call, 3, 0))->toBeTruthy();
    qExpect(conditions.argsOver(call, 3, 100))->toBeTruthy();
    qExpect(conditions.argsOver(call, 2, 0))->toBeFalsy();
    qExpect(conditions.conditionsOver(condition, 3, 100))->toBeTruthy();
    qExpect(conditions.conditionsOver(condition, 2, 0))->toBeFalsy();

    QString error;
    qExpect(
        compileConditionForTest(
            QString(QLL("spaceRemaining < 30%")),
            FormatScopeConditions::names(),
            &config.wrapArgsOverCondition,
            &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(
        compileConditionForTest(
            QString(QLL("spaceRemaining < 30%")),
            FormatScopeConditions::names(),
            &config.wrapConditionsOverCondition,
            &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    document.setConfig(config);
    qExpect(conditions.argsOver(call, 1, 20))->toBeTruthy();
    qExpect(conditions.argsOver(call, 9, 40))->toBeFalsy();
    qExpect(conditions.conditionsOver(condition, 1, 20))->toBeTruthy();
    qExpect(conditions.conditionsOver(condition, 9, 40))->toBeFalsy();
}

void tst_FormatRules::testLayoutHelpers_shouldRecognizeClosingBracketCombinations()
{
    qExpect(isClosingLine(QByteArray("    )] }\t")))->toBeTruthy();
    qExpect(isClosingLine(QByteArray("  ])}")))->toBeTruthy();
    qExpect(isClosingLine(QByteArray("  ]).field")))->toBeFalsy();
    qExpect(isClosingLine(QByteArray("   ")))->toBeFalsy();
}

/// A count past the int range stands for the largest int, more than any
/// list holds.
void tst_FormatRules::testCountSettings_shouldTakeAnyQint64()
{
    Config::Parser parser(FormatFileConfig::schema());
    FormatFileConfig config;
    QString error;
    qExpect(
        parser.readData(
            "[Structure]\n"
                "joinArgs=200\n"
                "wrapConditionsOver=1 < 2 ? 300 : 1\n",
            QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.joinArgs)->toEqual(200);
    qExpect(config.wrapConditionsOver)->toEqual(300);
    qExpect(config.wrapConditionsOverCondition.isEmpty())->toBeTruthy();
    qExpect(
        parser.readData(
                "[Structure]\n"
                    "joinArgs=5000000000\n", QLL("inline"), &error
            )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.joinArgs)->toEqual(std::numeric_limits<int >::max());
}

void tst_FormatRules::testLayoutConfig_shouldResolveConditionAndSubchainOptions()
{
    Config::Parser parser(FormatFileConfig::schema());
    FormatFileConfig config;
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.wrapConditionsOver)->toEqual(1);
    qExpect(config.wrapConditionsOverCondition.isEmpty())->toBeFalsy();
    qExpect(config.wrapConditionsPer)->toEqual(QString(QLL("pair-bundle")));
    qExpect(config.wrapSignatureAt.isEmpty())->toBeFalsy();
    qExpect(config.compilers.isEmpty())->toBeTruthy();
    qExpect(config.inlineOverride)->toEqual(QString(QLL("override")));
    qExpect(config.wrapSubChain)->toEqual(QString(QLL("always")));
    QString error;
    qExpect(
        parser.readData(
                "[Structure]\n"
                    "wrapArgsOver=5\n"
                    "wrapSubChain=wrap-end\n",
                QLL("inline"), &error
            )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.wrapArgsOver)->toEqual(5);
    qExpect(config.wrapConditionsOverCondition.isEmpty())->toBeFalsy();
    qExpect(config.wrapSubChain)->toEqual(QString(QLL("wrap-end")));
    qExpect(
        parser.readData(
                "[Structure]\n"
                    "wrapConditionsOver=4\n", QLL("inline"), &error
            )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.wrapConditionsOver)->toEqual(4);
    qExpect(config.wrapConditionsOverCondition.isEmpty())->toBeTruthy();
    qExpect(
        parser.readData(
            "[Structure]\n"
                "wrapConditionsOver=argCount(0) > 2 && spaceRemaining <= 20%\n",
            QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.wrapConditionsOverCondition.isEmpty())->toBeFalsy();
    qExpect(
        parser.readData(
            "[Structure]\n"
                "wrapConditionsPer=pair-root\n", QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.wrapConditionsPer)->toEqual(QString(QLL("pair-root")));
    qExpect(
        parser.readData(
               "[Structure]\n"
                   "wrapConditionsPer=pairs\n", QLL("inline"), &error
           )
    )->toBeFalsy();
    qExpect(
        parser.readData(
            "[Code]\n"
                "compilers = [win32-msvc2010, linux-g++]\n"
                "[Lint]\n"
                "byRefVariable = hasCompiler(\"WIN32-MSVC2010\") ? \"error\" : ignore\n",
            QLL("inline"),
            &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(
        config.compilers
    )->toEqual(
        QStringList() << QString(QLL("win32-msvc2010"))
            << QString(QLL("linux-g++"))
    );
    qExpect(config.byRefVariable)->toEqual(FormatFileConfig::LintError);
    qExpect(
        parser.readData(
                "[Lint]\n"
                    "inlineOverride = hasCompiler(\"win32-msvc2010\")"
                    " ? \"Q_DECL_OVERRIDE_IL\" : \"override\"\n",
                QLL("inline"), &error
            )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.inlineOverride)->toEqual(QString(QLL("Q_DECL_OVERRIDE_IL")));
    qExpect(
        parser.readData(
                "[Lint]\n"
                    "inlineOverride =\n", QLL("inline"), &error
            )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.inlineOverride.isEmpty())->toBeTruthy();
    qExpect(
        parser.readData(
               "[Structure]\n"
                   "wrapSubChain=unknown\n", QLL("inline"), &error
           )
    )->toBeFalsy();
    qExpect(
        parser.readData(
                "[Structure]\n"
                    "joinChain=always\n", QLL("inline"), &error
            )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.joinChain)->toEqual(FormatFileConfig::CompactAlways);
    qExpect(
        parser.readData(
                "[Structure]\n"
                    "joinChain=never\n", QLL("inline"), &error
            )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.joinChain)->toEqual(FormatFileConfig::CompactNever);
    qExpect(
        parser.readData(
            "[Structure]\n"
                "joinChain = chainContents(1) < 10 && ! isChainComplex ? always : never\n",
            QLL("inline"),
            &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.joinChainCondition.isEmpty())->toBeFalsy();
    qExpect(
        parser.readData(
               "[Structure]\n"
                   "joinChain=unknown\n", QLL("inline"), &error
           )
    )->toBeFalsy();
    Config::Schema schema;
    const QStringList schemaNames = QStringList()
        << QString(QLL("ready"))
        << QString(QLL("safe"));
    schema.setNames(schemaNames);
    qExpect(schema.context()->names())->toEqual(schemaNames);
}

void tst_FormatRules::testScopeConditions_shouldCountConditionOperands()
{
    FormatDocument document(
        "void check() { if (ready() && matches(one, two) || (valid && safe)) {} }\n"
    );
    const int open = symbolIndex(document, "if") + 1;
    const int call = symbolIndex(document, "matches") + 1;
    const int nested = symbolIndex(document, "valid") - 1;
    FormatScopeConditions conditions(&document);
    qExpect(conditions.argumentCount(open, 0))->toEqual(3);
    qExpect(conditions.argumentCount(open, 1, 2))->toEqual(2);
    qExpect(conditions.argumentCount(call, -1))->toEqual(3);
    qExpect(conditions.conditionArgumentCount(nested, 0))->toEqual(2);
    qExpect(conditions.conditionArgumentCount(nested, -1))->toEqual(3);
    const FormatDocument ternary(
        "void check() { if (available && ready ? inspect() : retry && safe) {} }\n"
    );
    FormatScopeConditions ternaryConditions(&ternary);
    qExpect(
        ternaryConditions.conditionArgumentCount(
            symbolIndex(ternary, "if") + 1,
            0
        )
    )->toEqual(
        1
    );
    const FormatDocument loop(
        "void work() { while (available() || retriesRemain()) { advance(); } }\n"
    );
    FormatScopeConditions loopConditions(&loop);
    qExpect(
        loopConditions.conditionArgumentCount(
            symbolIndex(loop, "while") + 1,
            0
        )
    )->toEqual(
        2
    );
    FormatFileConfig config;
    QString error;
    qExpect(
        compileConditionForTest(
            QString(QLL("argCount(0) > 2 && spaceRemaining <= 20%")),
            FormatScopeConditions::names(),
            &config.wrapConditionsOverCondition,
            &error
        )
    )->toBeTruthy();
    document.setConfig(config);
    qExpect(conditions.conditionsOver(open, 3, 20))->toBeTruthy();
    qExpect(conditions.conditionsOver(open, 3, 21))->toBeFalsy();
    qExpect(conditions.conditionsOver(nested, 2, 20))->toBeFalsy();
}

/// Asks `wrapConditionsOver` for the limit of a range: the default gives two
/// operands while a fifth of `wrapMax` is left and the targeted range holds
/// at most two operands, else one; a condition that holds gives 1, and one
/// that does not gives 0.
void tst_FormatRules::testScopeConditions_shouldLimitConditionRanges()
{
    FormatDocument document(
        "void check() {\n"
            "    if (ready() && valid() && safe()) {}\n"
            "    if (ready() && valid()) {}\n"
            "    if (ready() && (a || b)) {}\n"
            "}\n"
    );
    const int openThree = symbolIndex(document, "if") + 1;
    const int openTwo = symbolIndex(document, "if", 1) + 1;
    const int openBundle = symbolIndex(document, "if", 2) + 1;
    FormatScopeConditions conditions(&document);

    // New default: > 2 conditions in pair-bundle limits to 1 even at 20% left.
    qExpect(conditions.conditionsLimit(openThree, 3, 20))->toEqual(1);
    qExpect(conditions.conditionsLimit(openThree, 3, 19))->toEqual(1);
    qExpect(conditions.conditionsLimit(openTwo, 2, 20))->toEqual(2);
    qExpect(conditions.conditionsLimit(openTwo, 2, 19))->toEqual(1);
    qExpect(conditions.conditionsLimit(openBundle, 3, 50))->toEqual(1);

    // Explicit legacy condition: `spaceRemaining < 20% ? 1 : 2`.
    Config::Parser legacyParser(FormatFileConfig::schema());
    FormatFileConfig legacyConfig;
    QString error;
    qExpect(
        legacyParser.readData(
            "[Structure]\n"
                "wrapConditionsOver=spaceRemaining < 20% ? 1 : 2\n",
            QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(legacyParser, &legacyConfig))->toBeTruthy();
    document.setConfig(legacyConfig);
    qExpect(conditions.conditionsLimit(openThree, 3, 20))->toEqual(2);
    qExpect(conditions.conditionsLimit(openThree, 3, 19))->toEqual(1);

    FormatFileConfig config;
    const QSharedPointer<Config::Scopes::Scope > scope =
        FormatConditionContext::pushCountScope();
    qExpect(
        compileConditionForTest(
            QString(QLL("value > 2")), FormatScopeConditions::names(),
            &config.wrapConditionsOverCondition, &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    document.setConfig(config);
    qExpect(conditions.conditionsLimit(openThree, 3, 50))->toEqual(1);
    qExpect(conditions.conditionsLimit(openThree, 2, 50))->toEqual(0);
    config.wrapConditionsOverCondition.clear();
    config.wrapConditionsOver = 3;
    document.setConfig(config);
    qExpect(conditions.conditionsLimit(openThree, 3, 50))->toEqual(3);
}

/// Breaks a signature past 87.5% of the share `wrapArgsAt` gives at its `(`
/// by default (35% for the default `spaceUsed > 40%`) in a file that uses
/// the `wrap` signature style, and follows `wrapArgsAt` when a `.formatrc`
/// changes it; a header uses `compact`, where it never holds until a
/// `.formatrc` picks `wrap` through a style or one of its aliases.
void tst_FormatRules::testScopeConditions_shouldPlaceSignaturesByWrapArgsAt()
{
    FormatDocument document(
        "static bool isReady(const Item *item, int first, int last);\n",
        QString(QLL("a.cpp"))
    );
    const int open = symbolIndex(document, "isReady") + 1;
    FormatScopeConditions conditions(&document);
    const QStringList fallback = FormatFileConfig::schema()->programFor(
        QString(QLL("structure.wrapSignatureAt")));
    Config::Parser parser(FormatFileConfig::schema());
    FormatFileConfig config;
    qExpect(readSettings(parser, &config))->toBeTruthy();
    document.setConfig(config);
    const QString key = QString(QLL("structure.wrapSignatureAt"));
    qExpect(
        conditions.holds(
            key,
            config.wrapSignatureAt,
            open,
            36,
            fallback
        )
    )->toBeTruthy();
    qExpect(
        conditions.holds(
            key,
            config.wrapSignatureAt,
            open,
            34,
            fallback
        )
    )->toBeFalsy();
    QString error;
    qExpect(
        parser.readData(
            "[Structure]\n"
                "wrapArgsAt=spaceUsed > 80%\n", QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    document.setConfig(config);
    qExpect(
        conditions.holds(
            key,
            config.wrapSignatureAt,
            open,
            71,
            fallback
        )
    )->toBeTruthy();
    qExpect(
        conditions.holds(
            key,
            config.wrapSignatureAt,
            open,
            69,
            fallback
        )
    )->toBeFalsy();

    // A header uses `compact` by default, where it never holds.
    FormatDocument header(
        "static bool isReady(const Item *item, int first, int last);\n",
        QString(QLL("a.h"))
    );
    FormatScopeConditions headerConditions(&header);
    Config::Parser headerParser(FormatFileConfig::schema());
    FormatFileConfig headerConfig;
    qExpect(readSettings(headerParser, &headerConfig))->toBeTruthy();
    header.setConfig(headerConfig);
    qExpect(
        headerConditions.holds(
            key,
            headerConfig.wrapSignatureAt,
            open,
            50,
            fallback
        )
    )->toBeFalsy();
    // The `open` alias names `wrap`, hence a header that picks it breaks
    // past the share `wrapArgsAt` gives, as a source file does.
    qExpect(
        headerParser.readData(
            "[Structure]\n"
                "wrapSignatureStyle=open\n", QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(headerParser, &headerConfig))->toBeTruthy();
    header.setConfig(headerConfig);
    qExpect(
        headerConditions.holds(
            key,
            headerConfig.wrapSignatureAt,
            open,
            36,
            fallback
        )
    )->toBeTruthy();
    qExpect(
        headerConditions.holds(
            key,
            headerConfig.wrapSignatureAt,
            open,
            34,
            fallback
        )
    )->toBeFalsy();
    // The `collapse` alias names `compact`, hence the header goes back to
    // never breaking after its `(`.
    qExpect(
        headerParser.readData(
            "[Structure]\n"
                "wrapSignatureStyle=collapse\n", QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(headerParser, &headerConfig))->toBeTruthy();
    header.setConfig(headerConfig);
    qExpect(
        headerConditions.holds(
            key,
            headerConfig.wrapSignatureAt,
            open,
            50,
            fallback
        )
    )->toBeFalsy();
    qExpect(
        headerConditions.holds(
            key,
            headerConfig.wrapSignatureAt,
            open,
            36,
            fallback
        )
    )->toBeFalsy();
}

/// Reads another `[Structure]` setting through `cfg`: a setting follows
/// the number that one gives at the place, and one that reaches itself,
/// directly or through another, misses the value; a key `cfg` lacks fails.
void tst_FormatRules::testScopeConditions_shouldReadSettingsThroughCfg()
{
    FormatDocument document(
        "void check() { if (ready() && valid() && safe()) {} }\n"
    );
    const int open = symbolIndex(document, "if") + 1;
    FormatScopeConditions conditions(&document);
    Config::Parser parser(FormatFileConfig::schema());
    FormatFileConfig config;
    QString error;

    // Follows `wrapArgsOver`, then a share of `wrapMax`.
    qExpect(
        parser.readData(
            "[Structure]\n"
                "wrapArgsOver=4\n"
                "wrapConditionsOver=cfg.wrapArgsOver\n",
            QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    document.setConfig(config);
    qExpect(conditions.conditionsLimit(open, 3, 50))->toEqual(4);
    qExpect(
        parser.readData(
            "[Structure]\n"
                "wrapMax=100\n"
                "wrapConditionsOver=cfg.wrapMax / 50\n",
            QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    document.setConfig(config);
    qExpect(conditions.conditionsLimit(open, 3, 50))->toEqual(2);

    // A setting that reaches itself gets the setting's number, 1.
    qExpect(
        parser.readData(
                "[Structure]\n"
                    "wrapConditionsOver=cfg.wrapConditionsOver + 1\n",
                QLL("inline"), &error
            )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    document.setConfig(config);
    qExpect(conditions.conditionsLimit(open, 3, 50))->toEqual(1);
    qExpect(
        parser.readData(
                "[Structure]\n"
                    "wrapArgsOver=cfg.wrapConditionsOver\n"
                    "wrapConditionsOver=cfg.wrapArgsOver\n",
                QLL("inline"), &error
            )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    document.setConfig(config);
    qExpect(conditions.conditionsLimit(open, 3, 50))->toEqual(1);

    // A padding condition reads the operator placement at the current place.
    qExpect(
        parser.readData(
            "[Structure]\n"
                "operatorPlacement=middle\n"
                "operatorPadding=cfg.operatorPlacement == \"middle\" ? 0 : 1\n",
            QLL("inline"),
            &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    document.setConfig(config);
    qExpect(conditions.operatorPadding(open))->toEqual(0);
    qExpect(
        parser.readData(
            "[Structure]\n"
                "operatorPlacement=start\n"
                "operatorPadding=cfg.operatorPlacement == \"middle\" ? 0 : 1\n",
            QLL("inline"),
            &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    document.setConfig(config);
    qExpect(conditions.operatorPadding(open))->toEqual(1);

    // A schema key is available to cfg without a tool-maintained key list.
    qExpect(
        parser.readData(
            "[Structure]\n"
                "wrapBegin=60\n"
                "wrapConditionsOver=cfg.wrapBegin / 20\n",
            QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    document.setConfig(config);
    qExpect(conditions.conditionsLimit(open, 3, 50))->toEqual(3);

    // An alias of a choice word compares equal to the word it names, and to
    // an alias of that word, and differs from the other word.
    QStringList wrapProgram;
    QStringList compactProgram;
    QStringList openProgram;
    QStringList keepProgram;
    qExpect(
        compileConditionForTest(
            QString(QLL("cfg.wrapSignatureStyle == \"wrap\"")),
            FormatScopeConditions::names(), &wrapProgram, &error,
            Config::NameMismatchWarn, Q_NULLPTR, Q_NULLPTR,
            QString(QLL("Structure"))
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(
        compileConditionForTest(
            QString(QLL("cfg.wrapSignatureStyle == \"compact\"")),
            FormatScopeConditions::names(), &compactProgram, &error,
            Config::NameMismatchWarn, Q_NULLPTR, Q_NULLPTR,
            QString(QLL("Structure"))
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(
        compileConditionForTest(
            QString(QLL("cfg.wrapSignatureStyle == \"open\"")),
            FormatScopeConditions::names(), &openProgram, &error,
            Config::NameMismatchWarn, Q_NULLPTR, Q_NULLPTR,
            QString(QLL("Structure"))
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(
        compileConditionForTest(
            QString(QLL("cfg.wrapSignatureStyle == \"keep-as-is\"")),
            FormatScopeConditions::names(), &keepProgram, &error,
            Config::NameMismatchWarn, Q_NULLPTR, Q_NULLPTR,
            QString(QLL("Structure"))
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    const QString boolKey = QString(QLL("structure.bodyBraces"));
    qExpect(conditions.holds(boolKey, wrapProgram, open))->toBeFalsy();
    qExpect(conditions.holds(boolKey, compactProgram, open))->toBeFalsy();
    qExpect(conditions.holds(boolKey, keepProgram, open))->toBeTruthy();
    const QStringList wrapAliases = QStringList()
        << QString(QLL("wrap")) << QString(QLL("open"))
        << QString(QLL("expand"));
    const int wrapAliasesCount = wrapAliases.size();
    for (int i = 0; i < wrapAliasesCount; ++i) {
        const QString alias = wrapAliases.at(i);
        qExpect(
            parser.readData(
                QByteArray("[Structure]\n"
                    "wrapSignatureStyle=")
                    + alias.toLatin1() + "\n",
                QLL("inline"),
                &error
            )
        )->toBeTruthy()
            ->withContext(qPrintable(error));
        qExpect(readSettings(parser, &config))->toBeTruthy();
        document.setConfig(config);
        qExpect(conditions.holds(boolKey, wrapProgram, open))
            ->toBeTruthy()
            ->withContext(qPrintable(alias));
        qExpect(conditions.holds(boolKey, compactProgram, open))
            ->toBeFalsy()
            ->withContext(qPrintable(alias));
        qExpect(conditions.holds(boolKey, openProgram, open))
            ->toBeTruthy()
            ->withContext(qPrintable(alias));
    }
    const QStringList compactAliases = QStringList()
        << QString(QLL("compact")) << QString(QLL("pad"))
        << QString(QLL("close")) << QString(QLL("closed"))
        << QString(QLL("collapse"));
    const int compactAliasesCount = compactAliases.size();
    for (int i = 0; i < compactAliasesCount; ++i) {
        const QString alias = compactAliases.at(i);
        qExpect(
            parser.readData(
                QByteArray("[Structure]\n"
                    "wrapSignatureStyle=")
                    + alias.toLatin1() + "\n",
                QLL("inline"),
                &error
            )
        )->toBeTruthy()
            ->withContext(qPrintable(error));
        qExpect(readSettings(parser, &config))->toBeTruthy();
        document.setConfig(config);
        qExpect(conditions.holds(boolKey, compactProgram, open))
            ->toBeTruthy()
            ->withContext(qPrintable(alias));
        qExpect(conditions.holds(boolKey, wrapProgram, open))
            ->toBeFalsy()
            ->withContext(qPrintable(alias));
    }
    const QStringList keepAliases = QStringList()
        << QString(QLL("keep-as-is")) << QString(QLL("keep"));
    const int keepAliasesCount = keepAliases.size();
    for (int i = 0; i < keepAliasesCount; ++i) {
        const QString alias = keepAliases.at(i);
        qExpect(
            parser.readData(
                QByteArray("[Structure]\n"
                    "wrapSignatureStyle=")
                    + alias.toLatin1() + "\n",
                QLL("inline"),
                &error
            )
        )->toBeTruthy()
            ->withContext(qPrintable(error));
        qExpect(readSettings(parser, &config))->toBeTruthy();
        document.setConfig(config);
        qExpect(conditions.holds(boolKey, keepProgram, open))
            ->toBeTruthy()
            ->withContext(qPrintable(alias));
        qExpect(conditions.holds(boolKey, wrapProgram, open))
            ->toBeFalsy()
            ->withContext(qPrintable(alias));
        qExpect(conditions.holds(boolKey, compactProgram, open))
            ->toBeFalsy()
            ->withContext(qPrintable(alias));
    }

    // A key that `cfg` lacks is no condition.
    qExpect(
        parser.readData(
               "[Structure]\n"
                   "wrapConditionsOver=cfg.missing\n", QLL("inline"),
               &error
           )
    )->toBeFalsy();
}

/// Reads `cfg.<key>` from the section of the setting that calls it, and
/// `cfg.<section>.<key>` from the section it names.
void tst_FormatRules::testScopeConditions_shouldReadCfgFromCallSiteSection()
{
    Config::Parser parser(FormatFileConfig::schema());
    FormatFileConfig config;
    QString error;

    // `[Comments] wrapMax` reads `[Comments] wrapBegin`, not `[Structure]`'s.
    qExpect(
        parser.readData(
            "[Structure]\n"
                "wrapBegin=60\n"
                "[Comments]\n"
                "wrapBegin=50\n"
                "wrapMax=cfg.wrapBegin + 10\n",
            QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.commentWrapMax)->toEqual(60);

    // `cfg.structure.<key>` reads the named section from `[Comments]`.
    qExpect(
        parser.readData(
            "[Structure]\n"
                "wrapBegin=60\n"
                "[Comments]\n"
                "wrapBegin=50\n"
                "wrapMax=cfg.structure.wrapBegin + 20\n",
            QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.commentWrapMax)->toEqual(80);

    // `cfg.comments.<key>` reads `[Comments]` from `[Structure]`.
    qExpect(
        parser.readData(
            "[Structure]\n"
                "wrapTernaryAt=cfg.comments.wrapMax\n"
                "[Comments]\n"
                "wrapMax=73\n",
            QLL("inline"), &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.wrapTernaryAt)->toEqual(73);

    // A section name with a `.` in it, such as `[Replace.types]`, works too.
    qExpect(
        parser.readData(
            "[Structure]\n"
                "wrapTernaryAt=cfg.replace.types.action == \"report\" ? 55 : 66\n"
                "[Replace.types]\n"
                "action=report\n",
            QLL("inline"),
            &error
        )
    )->toBeTruthy()
        ->withContext(qPrintable(error));
    qExpect(readSettings(parser, &config))->toBeTruthy();
    qExpect(config.wrapTernaryAt)->toEqual(55);

    // A section that the schema does not list is no condition.
    qExpect(
        parser.readData(
            "[Structure]\n"
                "wrapTernaryAt=cfg.missing.wrapBegin\n",
            QLL("inline"), &error
        )
    )->toBeFalsy();
}

/// Lets only a count setting's condition say `value`: a condition compiles
/// with it while a count scope lives, and fails to once that scope is gone.
void tst_FormatRules::testScopeConditions_shouldOfferValueToCountSettingsOnly()
{
    QStringList program;
    QString error;
    qExpect(
        compileConditionForTest(
            QString(QLL("value > 1")), FormatScopeConditions::names(),
            &program, &error
        )
    )->toBeFalsy();
    {
        const QSharedPointer<Config::Scopes::Scope > scope =
            FormatConditionContext::pushCountScope();
        qExpect(
            compileConditionForTest(
                QString(QLL("value > 1")), FormatScopeConditions::names(),
                &program, &error
            )
        )->toBeTruthy()
            ->withContext(qPrintable(error));
    }
    qExpect(
        compileConditionForTest(
            QString(QLL("value > 1")), FormatScopeConditions::names(),
            &program, &error
        )
    )->toBeFalsy();
}

void tst_FormatRules::testScopeConditions_shouldEvaluateArgumentExpressions()
{
    const Config::Evaluator::Context testContext(false);
    QVariant testResolvedValue;
    // Gives the conditions below the `value` of a count setting.
    const QSharedPointer<Config::Scopes::Scope > countScope =
        FormatConditionContext::pushCountScope();
    QStringList lazyProgram;
    QString lazyError;
    bool lazyOk = false;
    qExpect(
        compileConditionForTest(
            QString(QLL("false && value > 0")), QStringList(),
            &lazyProgram, &lazyError
        )
    )->toBeTruthy();
    testResolvedValue = Config::Condition::resolve(
        lazyProgram,
        QSet<QString >(),
        &testContext
    );
    lazyOk = testContext.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect((lazyOk && testResolvedValue.toBool()))->toBeFalsy();
    qExpect(lazyOk)->toBeTruthy();
    const QStringList predicates = QStringList() << QString(QLL("isAvailable"));
    qExpect(
        compileConditionForTest(
            QString(QLL("false && isAvailable()")), predicates,
            &lazyProgram, &lazyError
        )
    )->toBeTruthy();
    testResolvedValue = Config::Condition::resolve(
        lazyProgram,
        QSet<QString >(),
        &testContext
    );
    lazyOk = testContext.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect((lazyOk && testResolvedValue.toBool()))->toBeFalsy();
    qExpect(lazyOk)->toBeTruthy();
    qExpect(
        compileConditionForTest(
            QString(QLL("true || value > 0")), QStringList(),
            &lazyProgram, &lazyError
        )
    )->toBeTruthy();
    testResolvedValue = Config::Condition::resolve(
        lazyProgram,
        QSet<QString >(),
        &testContext
    );
    lazyOk = testContext.lastResolvePassed()
        && testResolvedValue.type() == QVariant::Double;
    qExpect(lazyOk && testResolvedValue.toBool())->toBeTruthy();
    qExpect(lazyOk)->toBeTruthy();
    FormatDocument document(
        "void declareThing(int first, int second, int third, int fourth);\n"
            "void work() { outer(inner(one, nested(x, y)), second(empty(), last(1, 2, 3)), plain, fourth); }\n",
        QString(QLL("sample.cpp"))
    );
    const int outer = symbolIndex(document, "outer") + 1;
    const int inner = symbolIndex(document, "inner") + 1;
    const int declaration = symbolIndex(document, "declareThing") + 1;
    FormatScopeConditions conditions(&document);
    qExpect(conditions.argumentCount(outer, 0))->toEqual(4);
    qExpect(conditions.argumentCount(inner, -1))->toEqual(4);
    qExpect(conditions.argumentCount(inner, -2))->toEqual(-1);
    qExpect(conditions.argumentCount(outer, 1, 1))->toEqual(2);
    qExpect(conditions.argumentCount(outer, 1, 2))->toEqual(2);
    qExpect(conditions.argumentCount(outer, 1, 0))->toEqual(4);
    qExpect(conditions.argumentCount(outer, 2, 0))->toEqual(5);
    qExpect(conditions.argumentCount(outer, 3, 0))->toEqual(-1);
    const FormatDocument deepDocument(
        "void sample() { root(one, two, third(child(grand(last(1, 2))))); }\n",
        QString(QLL("deep.cpp"))
    );
    FormatScopeConditions deep(&deepDocument);
    const int root = symbolIndex(deepDocument, "root") + 1;
    const int last = symbolIndex(deepDocument, "last") + 1;
    qExpect(deep.argumentCount(root, 1, 3))->toEqual(1);
    qExpect(deep.argumentCount(root, 4, 3))->toEqual(2);
    qExpect(deep.argumentCount(root, 5, 3))->toEqual(-1);
    qExpect(deep.argumentCount(last, -4))->toEqual(3);
    qExpect(deep.argumentCount(last, -5))->toEqual(-1);
    qExpect(
        conditions.holding(declaration)
                .contains(QString(QLL("is-signature")))
    )->toBeTruthy();
    qExpect(conditions.holding(outer).contains(QString(QLL("is-signature"))))
        ->toBeFalsy();

    FormatFileConfig settings;
    QString error;
    qExpect(
        compileConditionForTest(
            QString(QLL("argCount(0) > 3 && (space_remaining <= 18.75% || is_signature)")),
            FormatScopeConditions::names(),
            &settings.wrapArgsOverCondition,
            &error
        )
    )->toBeTruthy();
    document.setConfig(settings);
    qExpect(conditions.argsOver(outer, 4, 18.75))->toBeTruthy();
    qExpect(conditions.argsOver(outer, 4, -2))->toBeTruthy();
    qExpect(conditions.argsOver(outer, 4, 18.76))->toBeFalsy();
    qExpect(conditions.argsOver(inner, 2, 10))->toBeFalsy();
    qExpect(conditions.argsOver(declaration, 4, 90))->toBeTruthy();
    qExpect(
        compileConditionForTest(
            QString(QLL("argCount(-1) == 4 && argCount(1, 2) - 1 == 1")),
            FormatScopeConditions::names(),
            &settings.wrapArgsOverCondition,
            &error
        )
    )->toBeTruthy();
    document.setConfig(settings);
    qExpect(conditions.argsOver(inner, 2, 0))->toBeTruthy();
    qExpect(
        conditions.holds(
                QString(QLL("structure.wrapArgsOver")),
                settings.wrapArgsOverCondition,
                inner
            )
    )->toBeTruthy();
    qExpect(
        conditions.argumentCount(symbolIndex(document, "empty") + 1, 0)
    )->toEqual(
        0
    );
    qExpect(conditions.argumentCount(outer, 1, 3))->toEqual(-1);
    const int definition = symbolIndex(document, "work") + 1;
    qExpect(
        conditions.holding(definition)
                .contains(QString(QLL("is-signature")))
    )->toBeTruthy();
    qExpect(
        compileConditionForTest(
            QString(QLL("value - 1 == 3 && isSignature")),
            FormatScopeConditions::names(),
            &settings.wrapArgsOverCondition,
            &error
        )
    )->toBeTruthy();
    document.setConfig(settings);
    qExpect(conditions.argsOver(declaration, 4, 70))->toBeTruthy();
    qExpect(
        compileConditionForTest(
            QString(QLL("argCount(0) > 3 && spaceUsed > 40%")),
            FormatScopeConditions::names(),
            &settings.wrapArgsOverCondition,
            &error
        )
    )->toBeTruthy();
    const QStringList fallback = QStringList() << QString(QLL("never"));
    qExpect(
        conditions.holds(
            QString(QLL("structure.wrapArgsOver")),
            settings.wrapArgsOverCondition,
            outer,
            40,
            fallback
        )
    )->toBeFalsy();
    qExpect(
        conditions.holds(
            QString(QLL("structure.wrapArgsOver")),
            settings.wrapArgsOverCondition,
            outer,
            41,
            fallback
        )
    )->toBeTruthy();
    qExpect(
        compileConditionForTest(
            QString(QLL("space-remaining < 20%")),
            FormatScopeConditions::names(),
            &settings.wrapArgsOverCondition,
            &error
        )
    )->toBeFalsy();
}

/// Builds a function body that calls `run` with two arguments over two
/// lines, the `(` at the column after `prefix`; on one line, the call would
/// pass the wrap column.
static QByteArray argsWrapFile(const QByteArray & prefix)
{
    return "void f()\n"
        "{\n"
        "    "
        + prefix + "(theFirstArgumentWithAVeryLongName,\n"
        + QByteArray(prefix.size() + 5, ' ')
        + "theSecondArgumentWithAVeryLongName);\n"
            "}\n";
}

/// Builds the same body with the call broken after its `(`.
static QByteArray argsWrapBroken(const QByteArray & prefix)
{
    return "void f()\n"
        "{\n"
        "    "
        + prefix
        + "(\n"
            "        theFirstArgumentWithAVeryLongName,\n"
            "        theSecondArgumentWithAVeryLongName\n"
            "    );\n"
            "}\n";
}

void tst_FormatRules::testArgsWrap_shouldFollowSettings_data()
{
    // The `(` of `total` sits at column 26 of 80 (32.5%), that of `near` at
    // column 9 (11.25%).
    const QByteArray total = "const int total = sum";
    const QByteArray near = "near";
    QTest::addColumn<QString >("wrapArgsAt");
    QTest::addColumn<QString >("file");
    QTest::addColumn<QByteArray >("input");
    QTest::addColumn<QByteArray >("output");
    QTest::newRow("default, below it") << QString() << QString(QLL("a.cpp"))
        << argsWrapFile(total) << argsWrapFile(total);
    QTest::newRow("a name alone, in a source")
        << QString(QLL("is-non-header")) << QString(QLL("a.cpp"))
        << argsWrapFile(near) << argsWrapBroken(near);
    QTest::newRow("a name alone, in a header")
        << QString(QLL("is-non-header")) << QString(QLL("a.h"))
        << argsWrapFile(near) << argsWrapFile(near);
    QTest::newRow("percents by file, in a header")
        << QString(
            QLL("(spaceUsed > 40% & is-non-header) | (spaceUsed > 30% & is-header)")
        ) << QString(QLL("a.h"))
        << argsWrapFile(total) << argsWrapBroken(total);
    QTest::newRow("percents by file, in a source")
        << QString(
            QLL("(spaceUsed > 40% & is-non-header) | (spaceUsed > 30% & is-header)")
        ) << QString(QLL("a.cpp"))
        << argsWrapFile(total) << argsWrapFile(total);
    QTest::newRow("a percent no column passes")
        << QString(QLL("spaceUsed > 100%")) << QString(QLL("a.h"))
        << argsWrapFile(total) << argsWrapFile(total);
    QTest::newRow("every column")
        << QString(QLL("spaceUsed > 0%")) << QString(QLL("a.h"))
        << argsWrapFile(near) << argsWrapBroken(near);
    QTest::newRow("argument query with a passed percent")
        << QString(QLL("argCount(0) == 2 && spaceUsed > 10%"))
        << QString(QLL("a.cpp"))
        << argsWrapFile(near) << argsWrapBroken(near);
    QTest::newRow("argument query with an unpassed percent")
        << QString(QLL("argCount(0) == 2 && spaceUsed > 20%"))
        << QString(QLL("a.cpp"))
        << argsWrapFile(near) << argsWrapFile(near);
}

/// Formats one call with the `args-wrap` rule under each row's
/// `[Structure] wrapArgsAt` (the default for an empty one).
void tst_FormatRules::testArgsWrap_shouldFollowSettings()
{
    QFETCH(QString, wrapArgsAt);
    QFETCH(QString, file);
    QFETCH(QByteArray, input);
    QFETCH(QByteArray, output);
    QTemporaryDir dir;
    QStringList files;
    if ( ! wrapArgsAt.isEmpty()) {
        files << QString(QLL(".formatrc"))
            << QString(QLL("[Structure]\n"
                "wrapArgsAt = %1\n")).arg(
                wrapArgsAt
            );
    }
    writeProject(dir, files);
    const QString path = dir.path() + QLatin1Char('/') + file;
    const QString rule = QString(QLL("args-wrap"));
    const FormatResult result = qMove(this->formatWith(rule, input, path));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(output);
    const FormatResult again = qMove(this->formatWith(
        rule,
        result.text,
        path
    ));
    qExpect(again.text)->toEqual(output);
}

/// Builds a function body that calls `computeTheTotalOfAllValues` with five
/// arguments, each on the lines that @p arguments give; on one line, the
/// call would pass the wrap column.
static QByteArray joinArgsFile(const QByteArray & arguments)
{
    return "void f()\n"
        "{\n"
        "    const int total = computeTheTotalOfAllValues("
        + arguments + ");\n"
            "}\n";
}

void tst_FormatRules::testArgsWrap_shouldJoinArgs_data()
{
    const QByteArray oneLine = "alpha(1), beta, gamma, delta, epsilonValue";
    QTest::addColumn<QString >("joinArgs");
    QTest::addColumn<QByteArray >("input");
    QTest::addColumn<QByteArray >("output");
    QTest::newRow("default, an argument per line") << QString()
        << joinArgsFile(oneLine)
        << joinArgsFile(
            "\n"
                "        alpha(1),\n"
                "        beta,\n"
                "        gamma,"
                "\n"
                "        delta,\n"
                "        epsilonValue\n"
                "    "
        );
    QTest::newRow("math, as a number") << QString(QLL("1 + 7 - 3"))
        << joinArgsFile(oneLine)
        << joinArgsFile(
            "\n"
                "        alpha(1), beta, gamma, delta, epsilonValue\n"
                "    "
        );
    QTest::newRow("a number, pairs") << QString(QLL("2"))
        << joinArgsFile(oneLine)
        << joinArgsFile("\n"
            "        alpha(1), beta,\n"
            "        gamma, delta,"
                        "\n"
            "        epsilonValue\n"
            "    ");
    QTest::newRow("arguments without calls, in pairs")
        << QString(
            QLL("hasMoreArgs() && isWrapping() && argCount(1) == 0"
                " && spaceRemaining >= 40% ? 2 : 1"))
        << joinArgsFile(oneLine)
        << joinArgsFile("\n"
            "        alpha(1),\n"
            "        beta, gamma,"
                        "\n"
            "        delta, epsilonValue\n"
            "    ");
    // The space after `alpha(1),` is 78.75% of 80 columns, after `beta,` on
    // that line 71.25%, and after `gamma,` 62.5%.
    QTest::newRow("the space after each comma")
        << QString(QLL("spaceRemaining >= 70% ? 3 : 1"))
        << joinArgsFile(oneLine)
        << joinArgsFile("\n"
            "        alpha(1), beta, gamma,"
                        "\n"
            "        delta, epsilonValue\n"
            "    ");
    const QByteArray userLines = "\n"
        "        alpha(1), beta,\n"
        "        gamma,"
        "\n"
        "        delta,\n"
        "        epsilonValue\n"
        "    ";
    QTest::newRow("a number keeps the user's lines") << QString(QLL("2"))
        << joinArgsFile(userLines) << joinArgsFile(userLines);
    QTest::newRow("a condition joins the user's lines")
        << QString(QLL("isWrapping() ? 1 : 2"))
        << joinArgsFile(userLines)
        << joinArgsFile("\n"
            "        alpha(1), beta,\n"
            "        gamma, delta,"
                        "\n"
            "        epsilonValue\n"
            "    ");
}

/// Formats one call with the `args-wrap` rule under each row's
/// `[Structure] joinArgs` (the default for an empty one), twice, to check
/// that the second run keeps what the first one wrote.
void tst_FormatRules::testArgsWrap_shouldJoinArgs()
{
    QFETCH(QString, joinArgs);
    QFETCH(QByteArray, input);
    QFETCH(QByteArray, output);
    QTemporaryDir dir;
    QStringList files;
    if ( ! joinArgs.isEmpty()) {
        files << QString(QLL(".formatrc"))
            << QString(QLL("[Structure]\n"
                "joinArgs = %1\n")).arg(joinArgs);
    }
    writeProject(dir, files);
    const QString path = dir.path() + QLL("/a.cpp");
    const QString rule = QString(QLL("args-wrap"));
    const FormatResult result = qMove(this->formatWith(rule, input, path));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(output);
    const FormatResult again = qMove(this->formatWith(
        rule,
        result.text,
        path
    ));
    qExpect(again.text)->toEqual(output);
}

/// Builds a file whose `f()` holds @p body as its lines.
static QByteArray wrappedBodyFile(const QByteArray & body)
{
    return "void f()\n"
        "{\n" + body + "}\n";
}

static QByteArray wrappedBodyFile(
        const QByteArray & settings,
        const QByteArray & body)
{
    return "// @formatter:\n"
        "// ```\n"
        "// [Structure]\n" + settings
        + "// ```\n"
            "void f()\n"
            "{\n" + body + "}\n";
}

void tst_FormatRules::testLayout_shouldKeepTheWrapItWrote_data()
{
    QTest::addColumn<QByteArray >("text");
    QTest::newRow("an assignment wrapped at its `&&`")
        << wrappedBodyFile(
            "    if (eligible) {\n"
                "        eligible = eligible\n"
                "            && (over || textWidth(source->codeLineText(line)) > limit);\n"
                "    }\n"
        );
    QTest::newRow("a group broken before its `&&`")
        << wrappedBodyFile(
            "    if ((token == LPAREN || token == LBRACK)\n"
                "        && document->match(k) > k\n"
                "    ) {\n"
                "        k = document->match(k);\n"
                "    }\n"
        );
    QTest::newRow("a ternary that keeps both branches")
        << wrappedBodyFile(
            "    const QByteArray closePad = pad.size() >= 4\n"
                "        ? pad.left(pad.size() - 4) : pad;\n"
        );
    QTest::newRow("a lambda with a statement per line")
        << wrappedBodyFile(
            "    const auto total = [&]() -> int {\n"
                "        one = g(i);\n"
                "        two = h(one);\n"
                "        return two;\n"
                "    };\n"
        );
    QTest::newRow("a loop header over three lines")
        << wrappedBodyFile(
            "    for (size_t u = 0;\n"
                "        u < sizeof(types) / sizeof(types[0]);\n"
                "        ++u\n"
                "    ) {\n"
                "        any = true;\n"
                "    }\n"
        );
    QTest::newRow("a comparison that breaks below a line of closers")
        << wrappedBodyFile(
            "    if (brackets.isEmpty()\n"
                "        && comparisonRank(after) >= 0\n"
                "        && textWidth(source->codeSlice(\n"
                "            source->lineStart(source->symbolLine(index)),\n"
                "            source->symbolEnd(limit),\n"
                "            true\n"
                "        ))\n"
                "            > wrapMaxAt(\n"
                "                source,\n"
                "                source->symbols().at(index).from)\n"
                "    ) {\n"
                "        any = true;\n"
                "    }\n"
        );
    QTest::newRow("a ternary whose condition group keeps its comparison")
        << wrappedBodyFile(
            "    // Avoids extra `leadPad` on nested relational\n"
                "    // compare (`compareStep` adds 1).\n"
                "    const int leadPad = holdsTernary\n"
                "        ? 0\n"
                "        : ( ! leadOperators.isEmpty()\n"
                "            && comparisonRank(m_document->token(leadOperators.first())) >= 1\n"
                "            ? 0 : 1);\n"
        );
    QTest::newRow("a call argument that starts an assignment")
        << wrappedBodyFile(
            "// target = any\n",
            "    for (int i = 0; i < config.scheduledFiles.size(); ++i) {\n"
                "        const QString original = QDir::cleanPath(QFileInfo(\n"
                "                config.scheduledFiles.at(i)\n"
                "            ).absoluteFilePath()\n"
                "        );\n"
                "    }\n"
        );
    QTest::newRow("a call argument that starts an assignment, closed inline")
        << wrappedBodyFile(
            "// target = any\n"
                "// compact = is-root ? always : never\n",
            "    for (int i = 0; i < config.scheduledFiles.size(); ++i) {\n"
                "        const QString original = QDir::cleanPath(QFileInfo(\n"
                "            config.scheduledFiles.at(i)\n"
                "        ).absoluteFilePath());\n"
                "    }\n"
        );
    QTest::newRow("a ternary keeps its `?` and `:` breaks when target is any")
        << wrappedBodyFile(
            "// target = any\n",
            "    if (a) {\n"
                "        if (b) {\n"
                "            *error = count == 0\n"
                "                ? QString(QLL(\"%1: \\\\x needs hexadecimal digits\")).arg(text)\n"
                "                : QString(QLL(\"%1: \\\\%2 needs %3 hexadecimal digits\"))\n"
                "                    .arg(text, QString(next), QString::number(count));\n"
                "        }\n"
                "    }\n"
        );
    QTest::newRow("a ternary branch keeps its wrapped comparison when target is any")
        << wrappedBodyFile(
            "// target = any\n",
            "    return resolved.isValid()\n"
                "        ? FormatFileConfig::compactOf(resolved)\n"
                "            == FormatFileConfig::CompactAlways\n"
                "        : fallback;\n"
        );
    QTest::newRow("a condition that breaks at each `||`")
        << wrappedBodyFile(
            "    if (name == QLL(\"one\")\n"
                "        || name == QLL(\"two\")\n"
                "        || name == QLL(\"three\")\n"
                "    ) {\n"
                "        found = true;\n"
                "    }\n"
        );
}

/// Formats each row's code, which the tool's own layout already wrote, with
/// every rule, and expects it to stay as it is, run after run.
void tst_FormatRules::testLayout_shouldKeepTheWrapItWrote()
{
    QFETCH(QByteArray, text);
    const FormatResult result = qMove(this->formatWith(QString(), text));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(text);
    const FormatResult again = qMove(this->formatWith(
        QString(),
        result.text
    ));
    qExpect(again.text)->toEqual(text);
}

void tst_FormatRules::testDocTagSign_shouldPickSign_data()
{
    // Two doc-comments: the first writes its commands with backslashes, the
    // second with a `@`.
    const QByteArray twoDocs = "/*!\n"
        "    Reads \\a name, see \\l Widget.\n"
        "*/\n"
        "void f(int name);\n"
        "/*!\n"
        "    Writes @p name.\n"
        "*/\n"
        "void g(int name);\n";
    const QByteArray allBackslashes = "/*!\n"
        "    Reads \\a name, see \\l Widget.\n"
        "*/\n"
        "void f(int name);\n"
        "/*!\n"
        "    Writes \\p name.\n"
        "*/\n"
        "void g(int name);\n";
    const QByteArray oneDoc = "/*!\n"
        "    Reads @p name.\n"
        "*/\n"
        "void f(int name);\n"
        "int x;\n";
    QTest::addColumn<QString >("setting");
    QTest::addColumn<QStringList >("specs");
    QTest::addColumn<QByteArray >("input");
    QTest::addColumn<QByteArray >("output");
    QTest::newRow("the whole file follows its most used sign")
        << QString() << QStringList() << twoDocs << allBackslashes;
    QTest::newRow("a new doc-comment takes the setting")
        << QString() << (QStringList() << QString(QLL("5,7")))
        << QByteArray(allBackslashes) << twoDocs;
    QTest::newRow("an edited doc-comment follows the file")
        << QString()
        << (QStringList() << QString(QLL("6,6")))
        << twoDocs
        << allBackslashes;
    QTest::newRow("a new doc-comment takes a backslash setting")
        << QString(QLL("\\"))
        << (QStringList() << QString(QLL("1,3")))
        << oneDoc
        << QByteArray(
            "/*!\n"
                "    Reads \\p name.\n"
                "*/\n"
                "void f(int name);\n"
                "int x;\n"
        );
    QTest::newRow("the setting's word for a backslash")
        << QString(QLL("backslash"))
        << (QStringList() << QString(QLL("1,3")))
        << oneDoc
        << QByteArray(
            "/*!\n"
                "    Reads \\p name.\n"
                "*/\n"
                "void f(int name);\n"
                "int x;\n"
        );
    QTest::newRow("a sign in backticks stays")
        << QString() << QStringList()
        << QByteArray(
            "/*!\n"
                "    Reads \\a name; `@p` stays.\n"
                "*/\n"
                "void f(int name);\n"
        ) << QByteArray(
            "/*!\n"
                "    Reads \\a name; `@p` stays.\n"
                "*/\n"
                "void f(int name);\n"
        );
}

/// Formats each row's text with the rule alone, on the row's lines (the
/// whole text without any), and with `[Comments] docTagSign` set to the
/// row's value when it has one.
void tst_FormatRules::testDocTagSign_shouldPickSign()
{
    QFETCH(QString, setting);
    QFETCH(QStringList, specs);
    QFETCH(QByteArray, input);
    QFETCH(QByteArray, output);
    Formatter formatter;
    FormatConfig config;
    config.checks << QLL("doc-tag-sign");
    if ( ! setting.isEmpty()) {
        config.assignments << QString(QLL("comments.docTagSign=")) + setting;
    }
    const FormatResult result = qMove(formatter.format(
        input,
        QString(),
        specs,
        config
    ));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(output);
}

void tst_FormatRules::testWrapChainAt_shouldKeepLeadingOperators_data()
{
    // The operators of `chain` start at columns 8, 19, and 33 (10%, 24%, and
    // 41% of 80), and the line would reach column 75 up to `fourthValue`.
    const QByteArray chain = "void f()\n"
        "{\n"
        "    out << \"label\" << firstValue << secondValue"
                             " << thirdValue << fourthValue << fifthValue << sixthValue;\n"
        "}\n";
    const QByteArray near = "near";
    QTest::addColumn<QString >("formatrc");
    QTest::addColumn<QString >("rule");
    QTest::addColumn<QByteArray >("input");
    QTest::addColumn<QByteArray >("output");
    QTest::newRow("by default, the operators before 40% stay") << QString()
        << QString(QLL("operator-wrap")) << chain
        << QByteArray(
            "void f()\n"
                "{\n"
                "    out << \"label\" << firstValue\n"
                "        << secondValue\n"
                "        << thirdValue\n"
                "        << fourthValue\n"
                "        << fifthValue\n"
                "        << sixthValue;\n"
                "}\n"
        );
    QTest::newRow("at 0%, every operator breaks")
        << QString(QLL("[Structure]\n"
            "wrapChainAt = spaceUsed > 0%\n"))
        << QString(QLL("operator-wrap"))
        << chain
        << QByteArray(
            "void f()\n"
                "{\n"
                "    out\n"
                "        << \"label\"\n"
                "        << firstValue\n"
                "        << secondValue\n"
                "        << thirdValue\n"
                "        << fourthValue\n"
                "        << fifthValue\n"
                "        << sixthValue;\n"
                "}\n"
        );
    QTest::newRow("at 100%, the operators stay while the line fits")
        << QString(QLL("[Structure]\n"
            "wrapChainAt = spaceUsed > 100%\n"))
        << QString(QLL("operator-wrap"))
        << chain
        << QByteArray(
            "void f()\n"
                "{\n"
                "    out << \"label\" << firstValue << secondValue"
                " << thirdValue << fourthValue\n"
                "        << fifthValue\n"
                "        << sixthValue;\n"
                "}\n"
        );
    QTest::newRow("wrapArgsAt follows it")
        << QString(QLL("[Structure]\n"
            "wrapChainAt = spaceUsed > 0%\n"))
        << QString(QLL("args-wrap"))
        << argsWrapFile(near) << argsWrapBroken(near);
    QTest::newRow("wrapArgsAt set on its own wins")
        << QString(
            QLL("[Structure]\n"
                "wrapChainAt = spaceUsed > 0%\n"
                "wrapArgsAt = spaceUsed > 100%\n")
        ) << QString(QLL("args-wrap"))
        << argsWrapFile(near)
        << argsWrapFile(near);
}

/// Formats each row's text, in a project whose `.formatrc` holds the row's
/// settings (none for an empty one), with the row's rule.
void tst_FormatRules::testWrapChainAt_shouldKeepLeadingOperators()
{
    QFETCH(QString, formatrc);
    QFETCH(QString, rule);
    QFETCH(QByteArray, input);
    QFETCH(QByteArray, output);
    QTemporaryDir dir;
    QStringList files;
    if ( ! formatrc.isEmpty()) {
        files << QString(QLL(".formatrc")) << formatrc;
    }
    writeProject(dir, files);
    const QString path = dir.path() + QLL("/a.cpp");
    const FormatResult result = qMove(this->formatWith(rule, input, path));
    qExpect(result.error)->toBeEmpty();
    qExpect(result.text)->toEqual(output);
}

/// Reads a fenced configuration up to `marker`, without its final newline.
static bool readFixtureBlock(
        QFile *file, const QByteArray &marker,
        QByteArray *part)
{
    part->clear();
    while ( ! file->atEnd()) {
        const QByteArray line = file->readLine();
        if (line == marker) {
            if (part->endsWith('\n')) {
                part->chop(1);
                return true;
            }
            return false;
        }
        part->append(line);
    }
    return false;
}

/// Reads a case up to the next case or end of file.
static bool readFixturePart(
        QFile *file,
        const QByteArray &marker,
        QByteArray *part)
{
    part->clear();
    while ( ! file->atEnd()) {
        const qint64 position = file->pos();
        const QByteArray line = file->readLine();
        if (line.startsWith(marker + " CASE\t")) {
            if ( ! file->seek(position)) {
                return false;
            }
            break;
        }
        part->append(line);
    }
    if ( ! part->endsWith('\n')) {
        return false;
    }
    part->chop(1);
    return true;
}

/// Adds the cases from one pair of input and expected-output fixture files.
static void addFixtureRows(const QString &directory, const QString &suffix,
                           const QByteArray &marker)
{
    const QString path = directory + QLL("/before.") + suffix;
    const QString afterPath = directory + QLL("/after.") + suffix;
    qExpect( ! path.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(path));
    qExpect( ! afterPath.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(afterPath));
    QFile file(path);
    QFile afterFile(afterPath);
    qExpect(file.open(QIODevice::ReadOnly))->toBeTruthy()
        ->withContext(qPrintable(path));
    qExpect(afterFile.open(QIODevice::ReadOnly))
        ->toBeTruthy()
        ->withContext(qPrintable(afterPath));
    const QByteArray header = marker
        + " Copyright (C) 2015 The XD Company Ltd.\n"
        + marker + " SPDX-License-Identifier: Apache-2.0\n\n";
    qExpect(file.read(header.size()))->toEqual(header);
    qExpect(afterFile.read(header.size()))->toEqual(header);
    QByteArray configuration;
    while ( ! file.atEnd()) {
        const QList<QByteArray > fields = file.readLine().trimmed().split('\t');
        qExpect(fields.size())->toEqual(5);
        qExpect(fields.at(0))->toEqual(marker + " CASE");
        // Keeps a case's settings from reaching the case that follows it.
        configuration.clear();
        const qint64 position = file.pos();
        if (file.readLine() == marker + " @formatter:\n") {
            qExpect(file.readLine())->toEqual(marker + " ```\n");
            QByteArray block;
            qExpect(readFixtureBlock(&file, marker + " ```\n", &block))
                ->toBeTruthy();
            configuration = marker + " @formatter:\n"
                + marker + " ```\n" + block + "\n" + marker + " ```";
        } else {
            qExpect(file.seek(position))->toBeTruthy();
        }
        qExpect(
            afterFile.readLine()
        )->toEqual(
            marker + " CASE\t" + fields.at(1) + '\n'
        );
        QByteArray input;
        QByteArray output;
        qExpect(readFixturePart(&file, marker, &input))->toBeTruthy();
        qExpect(readFixturePart(&afterFile, marker, &output))->toBeTruthy();
        if ( ! configuration.isEmpty()) {
            input.prepend(configuration + '\n');
            output.prepend(configuration + '\n');
        }
        if (fields.at(4) == "1") {
            input.prepend(header);
            output.prepend(header);
        }
        const QString name = QString::fromUtf8(fields.at(1));
        const QString rules = QString::fromUtf8(fields.at(2));
        const QStringList lineSpecs = QString::fromUtf8(fields.at(3)).split(
            QLatin1Char(';'), QString::SkipEmptyParts
        );
        QTest::newRow(qPrintable(name))
            << name
            << input
            << output
            << rules
            << lineSpecs;
    }
    qExpect(afterFile.atEnd())->toBeTruthy();
}

/// Pairs the cases in the input and expected-output fixture files.
void tst_FormatRules::testFixtures_shouldMatchAfter_data()
{
    QTest::addColumn<QString >("name");
    QTest::addColumn<QByteArray >("text");
    QTest::addColumn<QByteArray >("expected");
    QTest::addColumn<QString >("rules");
    QTest::addColumn<QStringList >("lineSpecs");
    const QString fixture = QFINDTESTDATA("testFixtures/before.cpp");
    qExpect( ! fixture.isEmpty())->toBeTruthy()
        ->withContext("before.cpp is missing");
    const QString directory = QFileInfo(fixture).absolutePath();
    addFixtureRows(directory, QString(QLL("cpp")), "//");
    addFixtureRows(directory, QString(QLL("php")), "#");
    addFixtureRows(directory, QString(QLL("sh")), "#");
    addFixtureRows(directory, QString(QLL("pri")), "#");
    addFixtureRows(directory, QString(QLL("pro")), "#");
    addFixtureRows(directory, QString(QLL("rs")), "//");
    addFixtureRows(directory, QString(QLL("py")), "#");
}

/// Formats each consolidated case with its selected rules and lines.
void tst_FormatRules::testFixtures_shouldMatchAfter()
{
    QFETCH(QString, name);
    QFETCH(QByteArray, text);
    QFETCH(QByteArray, expected);
    QFETCH(QString, rules);
    QFETCH(QStringList, lineSpecs);
    const QString fixture = QFINDTESTDATA("testFixtures/before.cpp");
    const QString path = QFileInfo(fixture).absolutePath()
        + QLatin1Char('/')
        + name;
    // Keeps the settings files of the project they live in out of the cases.
    const Config::RootOverride root(
        path,
        QFileInfo(fixture).absolutePath()
    );
    FormatConfig config;

    // Formats it with those rules and settings, on those lines.
    Formatter formatter;
    config.checks = rules.split(QLatin1Char(','), QString::SkipEmptyParts);
    const FormatResult result = qMove(formatter.format(
        text,
        path,
        lineSpecs,
        config
    ));
    qExpect(result.error.isEmpty())->toBeTruthy()
        ->withContext(qPrintable(result.error));
    qExpect(QString::fromUtf8(result.text))
        ->toEqual(QString::fromUtf8(expected));
    if (name.endsWith(QLL(".php"))
        || name.endsWith(QLL(".sh"))
        || name.endsWith(QLL(".pri"))
        || name.endsWith(QLL(".pro"))
        || name.endsWith(QLL(".rs"))
        || name.endsWith(QLL(".py"))
        || name == QLL("member-chain-long-literal.cpp")
        || name.startsWith(QLL("nested-ternary-condition"))
        || name == QLL("ternary-call-closing.cpp")
        || name.startsWith(QLL("call-"))
        || name.startsWith(QLL("declaration-"))
        || name == QLL("member-chain-arguments.cpp")
        || name == QLL("member-chain-literals.cpp")
        || name == QLL("member-chain-ternary.cpp")
        || name == QLL("short-call-adjacent-literals.cpp")
        || name == QLL("ternary-priority.cpp")
        || name == QLL("operator-wrap-first-call.cpp")
        || name == QLL("operator-wrap-first-call-condition.cpp")
        || name == QLL("control-braces-joined-else.cpp")
        || name == QLL("control-braces-nested-inline.cpp")
        || name == QLL("control-braces-ten-inner.cpp")
        || name == QLL("operator-wrap-priority.cpp")
        || name == QLL("operator-wrap-priority-assignment.cpp")
        || name == QLL("operator-wrap-priority-long-suffix.cpp")
        || name == QLL("operator-wrap-logical-call.cpp")
        || name == QLL("operator-wrap-chain-after-broken-call.cpp")
        || name == QLL("operator-wrap-operand-comparison.cpp")
        || name == QLL("args-wrap-logical-priority.cpp")
        || name.startsWith(QLL("subchain-"))
        || name.startsWith(QLL("numeric-operator-"))
        || name.startsWith(QLL("condition-count-"))
        || name.startsWith(QLL("condition-preserve-"))
        || name == QLL("member-single-property.cpp")
        || name == QLL("member-inside-check.cpp")
        || name == QLL("comparison-operand-call.cpp")
        || name == QLL("comparison-single-member.cpp")
        || name == QLL("comparison-continuation-indent.cpp")
    ) {
        const FormatResult again = qMove(formatter.format(
            result.text, path, lineSpecs, config
        ));
        qExpect(again.error.isEmpty())->toBeTruthy()
            ->withContext(qPrintable(again.error));
        qExpect(again.text)->toEqual(result.text);
    }
}

QTEST_APPLESS_MAIN(tst_FormatRules)

#include "tst_format_rules.moc"


/// Attaches comments by placement and preserves them across range replacements.
void tst_FormatRules::testComments_shouldAttachAndPreserveOnReplace()
{
    const QByteArray original(
            "before();\n"
                "call(first, // Keep.\n"
                "  second);\n"
                "after();\n");
    FormatDocument document(original);
    const int start = original.indexOf("call");
    const int end = original.indexOf("after");
    const int firstToken = document.symbolAfter(start);
    int lastToken = document.symbolAfter(end);
    while (lastToken > firstToken
        && document.symbolEnd(lastToken - 1) > end
    ) {
        --lastToken;
    }
    const QList<AttachedComment > attached = attachComments(
        &document, start, end - start, firstToken, lastToken - firstToken
    );
    qExpect(attached.size())->toEqual(1);
    qExpect(attached.at(0).placement)->toEqual(AttachedComment::EndOfLine);
    qExpect(attached.at(0).role)->toEqual(AttachedComment::Trailing);

    qExpect(document.hasProtectedCommentBetween(start, end))->toBeFalsy();
    qExpect(
        document.codeSlice(start, end)
    )->toEqual(
        QByteArray("call(first, \n"
            "  second);\n")
    );
    qExpect(
        sourceText(&document, firstToken, lastToken - 1)
    )->toEqual(
        QByteArray("call(first, \n"
            "  second);")
    );
    qExpect(
        restoreCommentsInReplacement(
            &document,
            start,
            end - start,
            "call(\n"
                "    first,\n"
                "    second\n"
                ");\n"
        )
    )->toEqual(
        QByteArray("call(\n"
            "    first, // Keep.\n"
            "    second\n"
            ");\n")
    );

    const QByteArray repeated("call(x /* Keep. */ + x);\n");
    FormatDocument changed(repeated);
    qExpect(
        restoreCommentsInReplacement(
            &changed,
            0,
            repeated.size(),
            "call(y + x);\n"
        )
    )->toEqual(
        QByteArray("call(y /* Keep. */ + x);\n")
    );

    const QByteArray leading("call(first, /* Next. */ second);\n");
    FormatDocument arguments(leading);
    const QList<AttachedComment > leadingAttached = attachComments(
        &arguments, 0, leading.size(), 0, arguments.symbols().size()
    );
    qExpect(leadingAttached.size())->toEqual(1);
    qExpect(leadingAttached.at(0).placement)->toEqual(AttachedComment::Inline);
    qExpect(leadingAttached.at(0).role)->toEqual(AttachedComment::Leading);
    qExpect(
        restoreCommentsInReplacement(
            &arguments,
            0,
            leading.size(),
            "call(\n"
                "    first,\n"
                "    second\n"
                ");\n"
        )
    )->toEqual(
        QByteArray("call(\n"
            "    first,\n"
            "    /* Next. */ second\n"
            ");\n")
    );

    const QByteArray mixed("before();\r\n"
        "call(first, // Keep.\n"
        " second);\n");
    FormatDocument endings(mixed);
    const int call = mixed.indexOf("call");
    qExpect(
        restoreCommentsInReplacement(
            &endings,
            call,
            mixed.size() - call,
            "call(\n"
                "    first,\n"
                "    second\n"
                ");\n"
        )
    )->toEqual(
        QByteArray("call(\n"
            "    first, // Keep.\n"
            "    second\n"
            ");\n")
    );

    const QByteArray windows("call(first, // Keep.\r\n"
        " second);\r\n");
    FormatDocument carriageReturns(windows);
    qExpect(
        restoreCommentsInReplacement(
            &carriageReturns,
            0,
            windows.size(),
            "call(\r\n"
                "    first,\r\n"
                "    second\r\n"
                ");\r\n"
        )
    )->toEqual(
        QByteArray("call(\r\n"
            "    first, // Keep.\r\n"
            "    second\r\n"
            ");\r\n")
    );

    FormatDocument tokens("int/* Type. */value;\n");
    qExpect(
        tokens.codeSlice(0, tokens.text().size())
    )->toEqual(
        QByteArray("int value;\n")
    );

    const QList<QByteArray > commentLines = QList<QByteArray >()
        << "    // Note." << "    // Note.\n" << "    // Note.\r\n"
        << "    /* Note. */\n";
    for (int line = 0; line < commentLines.size(); ++line) {
        const QByteArray onlyComment = commentLines.at(line);
        for (int begin = 0; begin <= 4; begin += 4) {
            FormatDocument standalone(onlyComment);
            qExpect(
                restoreCommentsInReplacement(
                    &standalone,
                    begin,
                    onlyComment.size() - begin,
                    QByteArray()
                )
            )->toEqual(
                onlyComment.mid(begin)
            );
        }
    }
    const QByteArray boundary("    // Note.\r\n"
        "int value;\r\n");
    FormatDocument trailingNewline(boundary);
    {
        const int newline = boundary.indexOf('\n');
        qExpect(
            restoreCommentsInReplacement(
                &trailingNewline, 4, newline - 4, QByteArray()
            )
        )->toEqual(
            QByteArray("// Note.\r")
        );
    }

    const QByteArray blockBoundary("    /* Note. */  \r\n"
        "int value;\r\n");
    FormatDocument trailingBlockNewline(blockBoundary);
    {
        const int newline = blockBoundary.indexOf('\n');
        qExpect(
            restoreCommentsInReplacement(
                &trailingBlockNewline, 4, newline - 4, QByteArray()
            )
        )->toEqual(
            QByteArray("/* Note. */\r")
        );
    }

    const QList<QByteArray > trailingBlocks = QList<QByteArray >()
        << "call(); /* Note. */\n"
        << "call(); /* Note. */\r\n"
        << "call(); /* Note. */";
    for (int index = 0; index < trailingBlocks.size(); ++index) {
        const QByteArray sample = trailingBlocks.at(index);
        const int endPos = sample.endsWith('\n')
            ? sample.size() - (sample.endsWith("\r\n") ? 2 : 1)
            : sample.size();
        FormatDocument trailingInlineBlock(sample);
        qExpect(
            restoreCommentsInReplacement(
                &trailingInlineBlock, 0, endPos, "next();"
            )
        )->toEqual(
            QByteArray("next(); /* Note. */")
        );
    }

    const QByteArray gapText("call(first, // Keep.\n"
        "    second);\n");
    FormatDocument gap(gapText);
    {
        const int from = gapText.indexOf(',') + 1;
        const int to = gapText.indexOf("second");
        qExpect(
            restoreCommentsInReplacement(&gap, from, to - from, " ")
        )->toEqual(
            gapText.mid(from, to - from)
        );
    }

    const QByteArray ownLineText("call();\n"
        "    // Own line.\n"
        "next();\n");
    FormatDocument ownLine(ownLineText);
    const QList<AttachedComment > ownAttached = attachComments(
        &ownLine, 0, ownLineText.size(), 0, ownLine.symbols().size()
    );
    qExpect(ownAttached.size())->toEqual(1);
    qExpect(ownAttached.at(0).placement)->toEqual(AttachedComment::OwnLine);
    qExpect(ownAttached.at(0).role)->toEqual(AttachedComment::Leading);
}
