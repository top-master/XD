// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./format-rules.h"
#include "./ast/ast-transforms.h"

#include "./rules/as-with.h"
#include "./rules/code-backticks.h"
#include "./rules/comment-case.h"
#include "./rules/comment-period.h"
#include "./rules/comment-width.h"
#include "./rules/doc-placement.h"
#include "./rules/doc-tag-sign.h"
#include "./rules/mark-banner.h"
#include "./rules/pattern-report.h"
#include "./rules/stub-line.h"
#include "./rules/text-report.h"
#include "./rules/trailing-comment.h"
#include "./rules/us-spelling.h"


#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMap>

/*!
    Describes the checks available to the formatter and its command line.
*/
class FormatCheckDescription : public FormatNamedRule
{
public:

    FormatCheckDescription(
            const QString &name,
            bool AstRuleOptions::*option,
            const char *summary,
            bool readsOtherFiles = false)
        : FormatNamedRule(name, summary), m_option(option)
        , m_readsOtherFiles(readsOtherFiles) {}
    void run(FormatDocument *) const Q_DECL_OVERRIDE {}
    void applyIfEnabled(AstRuleOptions *options) const Q_DECL_OVERRIDE
    { options->*m_option = true; }
    bool readsOtherFiles() const Q_DECL_OVERRIDE { return m_readsOtherFiles; }
private:
    bool AstRuleOptions::*m_option;
    bool m_readsOtherFiles;
};

#define FORMAT_CODE_CHECK(Class, literal, option) \
class Class : public FormatCheckDescription \
{ \
public: \
    explicit Class(const char *summary, bool readsOtherFiles = false) \
        : FormatCheckDescription(staticName(), &AstRuleOptions::option, \
                                 summary, readsOtherFiles) {} \
    static const QString &staticName() \
    { QStringLiteralStatic(name, literal); return name; } \
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); } \
};

FORMAT_CODE_CHECK(FormatMocRunMacroCheck, "moc-run-macro", fixMocMacro)
FORMAT_CODE_CHECK(FormatReplaceTypesCheck, "replace-types", replaceTypes)
FORMAT_CODE_CHECK(FormatRelativeIncludeCheck, "relative-include", adjustIncludes)
FORMAT_CODE_CHECK(FormatInlineKeywordCheck, "inline-keyword", inlineMethods)
FORMAT_CODE_CHECK(FormatNotSpaceCheck, "not-space", spaceLogicalNot)
FORMAT_CODE_CHECK(FormatLineJoinCheck, "line-join", joinExpressions)
FORMAT_CODE_CHECK(FormatControlBracesCheck, "control-braces", braceControls)
FORMAT_CODE_CHECK(FormatNamespaceBracesCheck, "namespace-braces", formatNamespaces)
FORMAT_CODE_CHECK(FormatOperatorWrapCheck, "operator-wrap", wrapOperators)
FORMAT_CODE_CHECK(FormatConditionWrapCheck, "condition-wrap", wrapConditions)
FORMAT_CODE_CHECK(FormatTernaryWrapCheck, "ternary-wrap", wrapTernaries)
FORMAT_CODE_CHECK(FormatChainMembersFirstCheck, "chain-members-first", joinMembers)
FORMAT_CODE_CHECK(FormatInitListLeadCheck, "init-list-lead", leadInitializers)
FORMAT_CODE_CHECK(FormatParamWrapCheck, "param-wrap", wrapParameters)
FORMAT_CODE_CHECK(FormatArgsWrapCheck, "args-wrap", wrapArguments)
FORMAT_CODE_CHECK(FormatOperatorFirstCheck, "operator-first", moveOperators)
FORMAT_CODE_CHECK(FormatContinuationIndentCheck, "continuation-indent", indentContinuations)
FORMAT_CODE_CHECK(FormatConditionCloseCheck, "condition-close", closeConditions)
FORMAT_CODE_CHECK(FormatTemplateCloseSpaceCheck, "template-close-space", spaceTemplateClosers)
FORMAT_CODE_CHECK(FormatReferenceSpaceCheck, "reference-space", spaceReferences)
FORMAT_CODE_CHECK(FormatOneStatementCheck, "one-statement", splitStatements)
FORMAT_CODE_CHECK(FormatSuperTypedefCheck, "super-typedef", manageSuper)
FORMAT_CODE_CHECK(FormatNoLambdaCheck, "no-lambda", checkLambdas)
FORMAT_CODE_CHECK(FormatMemberInitCheck, "member-init", checkMemberInitializers)
FORMAT_CODE_CHECK(FormatGlobalStaticCheck, "global-static", checkStaticVariables)
FORMAT_CODE_CHECK(FormatQDMacroCheck, "q-d-macro", checkPrivateAccess)
FORMAT_CODE_CHECK(FormatExcludesCheck, "excludes", checkExcludedFlags)
FORMAT_CODE_CHECK(FormatCodeShapeCheck, "code-shape", checkCodeShapes)
FORMAT_CODE_CHECK(FormatReferenceLocalCheck, "reference-local", checkReferenceLocal)
FORMAT_CODE_CHECK(FormatOutlineThisCheck, "outline-this", qualifyMembers)
FORMAT_CODE_CHECK(FormatConnectLayoutCheck, "connect-layout", layoutConnections)
FORMAT_CODE_CHECK(FormatConstOverloadOrderCheck, "const-overload-order", checkConstOverloads)
FORMAT_CODE_CHECK(FormatQpointerGetterCheck, "qpointer-getter", checkGuardedGetters)
FORMAT_CODE_CHECK(FormatBodyBracesCheck, "body-braces", expandBodies)

#undef FORMAT_CODE_CHECK

static QList<FormatRule * > formatCreateCodeRules()
{
    QList<FormatRule * > rules;
    rules << new FormatMocRunMacroCheck(
        "Spells moc macro Q_MOC_RUN."
    ) << new FormatReplaceTypesCheck(
        "Writes mapped type names."
    ) << new FormatRelativeIncludeCheck(
        "Writes a relative path for a nearby quoted header."
    ) << new FormatInlineKeywordCheck(
        "Spells out inline on in-class definitions."
    ) << new FormatNotSpaceCheck(
        "Puts a space on each side of a logical not (!)."
    ) << new FormatLineJoinCheck(
        "Joins the lines of each expression when [Structure] target is any, for the layout rules to lay it out anew."
    ) << new FormatControlBracesCheck(
        "Wraps control statement bodies in braces."
    ) << new FormatNamespaceBracesCheck(
        "Formats namespace braces and labels."
    ) << new FormatOperatorWrapCheck(
        "Breaks long expressions before their operators."
    ) << new FormatConditionWrapCheck(
        "Breaks long conditions by nesting level."
    ) << new FormatTernaryWrapCheck(
        "Breaks long conditional expressions."
    ) << new FormatChainMembersFirstCheck(
        "Joins member access after closing brackets when it fits."
    ) << new FormatInitListLeadCheck(
        "Leads member-initializer lines with separators."
    ) << new FormatParamWrapCheck(
        "Wraps the parameters of a declaration."
    ) << new FormatArgsWrapCheck(
        "Breaks wrapped calls and brace lists."
    ) << new FormatOperatorFirstCheck(
        "Breaks a long expression before an operator."
    ) << new FormatContinuationIndentCheck(
        "Indents operator-led continuation lines."
    ) << new FormatConditionCloseCheck(
        "Closes multiline conditions beside the opening brace."
    ) << new FormatTemplateCloseSpaceCheck(
        "Spaces closing template brackets."
    ) << new FormatReferenceSpaceCheck(
        "Writes a named reference declaration as Type & name."
    ) << new FormatOneStatementCheck(
        "Puts one statement on each line."
    );
    rules << new FormatSuperTypedefCheck(
        "Adds and uses a configured super typedef.",
        true
    );
    rules << new FormatNoLambdaCheck(
        "Reports lambdas in XD source and nested lambdas."
    ) << new FormatMemberInitCheck(
        "Reports data members initialized in the class body."
    ) << new FormatGlobalStaticCheck(
        "Reports static objects and local static variables."
    ) << new FormatQDMacroCheck(
        "Reports d_func() and q_func() calls where Q_D or Q_Q fit."
    ) << new FormatExcludesCheck(
        "Reports negated includes checks."
    ) << new FormatCodeShapeCheck(
        "Reports code shapes that need a manual rewrite."
    ) << new FormatReferenceLocalCheck(
        "Reports non-const local references."
    );
    return rules;
}

/*!
    Builds one of each class rule.
*/
static QList<FormatRule * > formatCreateClassRules()
{
    QList<FormatRule * > rules;
    rules << new FormatOutlineThisCheck(
        "Qualifies member access where configured."
    ) << new FormatConnectLayoutCheck(
        "Lays out connection arguments in pairs."
    );
    rules << new FormatConstOverloadOrderCheck(
        "Reports mutable overloads before their const counterparts."
    ) << new FormatQpointerGetterCheck(
        "Reports raw pointers returned from QPointer fields."
    );
    return rules;
}

/*!
    Builds one of each comment rule, in the order they run: the layout first
    (a moved trailing comment then gets its wording checked), then the
    wording, then the checks that only report.
*/
class FormatSoHenceReport : public FormatPatternReportRule
{
public:
    FormatSoHenceReport(const char *summary, const char *pattern, const char *message, bool docOnly = false)
        : FormatPatternReportRule(staticName(), summary, pattern, message, docOnly) {}
    static const QString &staticName()
    { QStringLiteralStatic(name, "so-hence"); return name; }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }
};

class FormatSlashAndOrReport : public FormatPatternReportRule
{
public:
    FormatSlashAndOrReport(const char *summary, const char *pattern, const char *message, bool docOnly = false)
        : FormatPatternReportRule(staticName(), summary, pattern, message, docOnly) {}
    static const QString &staticName()
    { QStringLiteralStatic(name, "slash-and-or"); return name; }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }
};

class FormatWillMayReport : public FormatPatternReportRule
{
public:
    FormatWillMayReport(const char *summary, const char *pattern, const char *message, bool docOnly = false)
        : FormatPatternReportRule(staticName(), summary, pattern, message, docOnly) {}
    static const QString &staticName()
    { QStringLiteralStatic(name, "will-may"); return name; }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }
};

class FormatMappingReport : public FormatPatternReportRule
{
public:
    FormatMappingReport(const char *summary, const char *pattern, const char *message, bool docOnly = false)
        : FormatPatternReportRule(staticName(), summary, pattern, message, docOnly) {}
    static const QString &staticName()
    { QStringLiteralStatic(name, "mapping"); return name; }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }
};

class FormatPlainWordsReport : public FormatPatternReportRule
{
public:
    FormatPlainWordsReport(const char *summary, const char *pattern, const char *message, bool docOnly = false)
        : FormatPatternReportRule(staticName(), summary, pattern, message, docOnly) {}
    static const QString &staticName()
    { QStringLiteralStatic(name, "plain-words"); return name; }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }
};

class FormatModuleNameReport : public FormatPatternReportRule
{
public:
    FormatModuleNameReport(const char *summary, const char *pattern, const char *message, bool docOnly = false)
        : FormatPatternReportRule(staticName(), summary, pattern, message, docOnly) {}
    static const QString &staticName()
    { QStringLiteralStatic(name, "module-name"); return name; }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }
};

class FormatEmDashReport : public FormatTextReportRule
{
public:
    FormatEmDashReport(const char *summary, const char *pattern, const char *message)
        : FormatTextReportRule(staticName(), summary, pattern, message) {}
    static const QString &staticName()
    { QStringLiteralStatic(name, "em-dash"); return name; }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }
};

class FormatHostMentionReport : public FormatTextReportRule
{
public:
    FormatHostMentionReport(const char *summary, const char *pattern, const char *message)
        : FormatTextReportRule(staticName(), summary, pattern, message) {}
    static const QString &staticName()
    { QStringLiteralStatic(name, "host-mention"); return name; }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }
};

class FormatAgentsMdReport : public FormatTextReportRule
{
public:
    FormatAgentsMdReport(const char *summary, const char *pattern, const char *message)
        : FormatTextReportRule(staticName(), summary, pattern, message) {}
    static const QString &staticName()
    { QStringLiteralStatic(name, "agents-md"); return name; }
    const QString &name() const Q_DECL_OVERRIDE { return staticName(); }
};

static QList<FormatRule * > formatCreateCommentRules()
{
    QList<FormatRule * > rules;
    rules << new FormatMarkBannerRule << new FormatTrailingCommentRule;
    rules << new FormatAsWithRule << new FormatUsSpellingRule;
    rules << new FormatCodeBackticksRule
        << new FormatCommentCaseRule
        << new FormatCommentPeriodRule
        << new FormatDocTagSignRule;
    rules << new FormatCommentWidthRule
        << new FormatStubLineRule
        << new FormatDocPlacementRule;
    rules << new FormatSoHenceReport(
        "Reports a bare \"so\" joining two clauses in comments.",
        "(?:[,;]\\s+so\\b(?!\\s+(?:many|much|long|far|few|forth|on|that)\\b)"
            "|(?:^|[.!?]\\s+)so\\b(?![\\s-]+(?:many|much|long|far|called|that)\\b))",
        "join a consequence with hence, or a purpose with so that, not a bare so"
    );
    rules << new FormatSlashAndOrReport(
        "Reports a slash between words in comments.",
        "(?:^|\\s)(?!and/or\\b|try/catch\\b|I/O\\b|TCP/IP\\b|N/A\\b)"
            "[A-Za-z]{2,}/[A-Za-z]{2,}(?=[\\s,.;:)]|$)",
        "write and/or (or a list with commas) instead of the slash"
    );
    rules << new FormatWillMayReport(
        "Reports \"will\" for what the code does at run time.",
        "\\bwill\\b",
        "say may (or the present tense) for what the code does at run time"
    );
    rules << new FormatMappingReport(
        "Reports wordings the comment rules map to another.",
        "\\bi\\.e\\.|,\\s+that is\\b[^,.;]*,|\\bhowever\\s+(?:small|large|big|long|short|many|much"
            "|few|little|slow|fast|hard|bad|good)\\b",
        "name both terms with and/or, or write no matter how, as the mapping says"
    );
    rules << new FormatPlainWordsReport(
        "Reports high-register words in comments.",
        "\\b(?:aforementioned|heretofore|notwithstanding|pursuant|hereinafter|inasmuch"
            "|forthwith)\\b",
        "use a plain everyday word"
    );
    rules << new FormatModuleNameReport(
        "Reports versioned module names in comments.",
        "(?<![/\\w])Qt5[A-Z]\\w*(?!\\w|\\.(?:dll|so|a|lib|prl|dylib|la|pc)\\b)",
        "name the module without its version (QtCore, not Qt5Core)"
    );
    rules << new FormatEmDashReport(
        "Reports em-dashes and en-dashes.",
        "\xe2\x80\x94|\xe2\x80\x93",
        "use ; : , ( ) or a plain hyphen instead of the dash"
    );
    rules << new FormatHostMentionReport(
        "Reports mentions of the machine the work ran on.",
        "(?i)\\b(?:single[- ]core|one[- ]core|\\d+[- ]core\\s+(?:box|machine|host)"
            "|slow\\s+(?:box|machine|host)|low[- ]ram)\\b",
        "state the technical condition, not the machine"
    );
    rules << new FormatAgentsMdReport(
        "Reports mentions of the agent rule file.",
        "AGENTS\\.md",
        "restate the rule itself instead of naming the agent rule file"
    );
    return rules;
}

/*!
    Builds the checks available for selection. Code checks share a traversal;
    comment checks run afterwards on the resulting text.
*/
QList<FormatRule * > formatCreateRules()
{
    QList<FormatRule * > rules;
    rules << formatCreateCodeRules();
    rules << formatCreateClassRules();
    rules << formatCreateCommentRules();
    rules << new FormatBodyBracesCheck(
        "Gives body braces their own lines."
    );
    return rules;
}

/*!
    Tells whether the file at @a path lies in the source tree of XD, the
    tree whose root holds an `XD-mini.pro` file; the rules that only bind
    that tree (such as no lambdas) check it.
*/
bool formatIsInXdTree(const QString & path)
{
    // Treats files without a resolved path as outside the XD source tree.
    if (path.isEmpty()) {
        return false;
    }
    QDir dir = QFileInfo(path).absoluteDir();
    // Walks parent directories upward looking for `XD-mini.pro`.
    for (;;) {
        // Recognizes the XD repository root once `XD-mini.pro` is found.
        if (QFileInfo(dir.filePath(QString(QLL("XD-mini.pro")))).isFile()) {
            return true;
        }
        // Returns false upon reaching filesystem root without a match.
        if ( ! dir.cdUp()) {
            return false;
        }
    }
}
