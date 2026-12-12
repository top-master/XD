// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./formatter.h"
#include "./ast/ast-parser.h"
#include "./ast/ast-printer.h"
#include "./ast/ast-transforms.h"
#include "./format-document.h"
#include "./format-line-spec.h"
#include "./format-rules.h"
#include "./lexer/format-language.h"

/*!
    @class Formatter
    @internal

    Formats a file's text using the selected checks, parsing code into an AST,
    applying AST and rule transforms, lowering into Doc IR, printing in one
    pass, and then running comment checks in memory.

    Holds no state that a format() call changes; hence several threads may
    format several files with one Formatter at once.
*/

/*!
    Builds the formatter with every rule selected.
*/
Formatter::Formatter()
    : m_rules(formatCreateRules())
{
    // Defaults active selection to every registered formatting and lint rule.
    const int rulesCount = this->m_rules.size();
    for (int i = 0; i < rulesCount; ++i) {
        this->m_selected.append(this->m_rules.at(i));
    }
}

/*!
    Destroys the rules.
*/
Formatter::~Formatter()
{
    qDeleteAll(this->m_rules);
}

/*!
    Lists every available check.
*/
QList<const FormatRule * > Formatter::rules() const
{
    QList<const FormatRule * > rules;
    // Exposes read-only rule descriptors in canonical pipeline execution order.
    const int rulesCount = this->m_rules.size();
    for (int i = 0; i < rulesCount; ++i) {
        rules.append(this->m_rules.at(i));
    }
    return rules;
}

/*!
    Selects only the rules that @a names lists (in the formatter's own
    order), or every rule for an empty list; returns false, with @a error
    naming it, when a name matches no rule.
*/
bool Formatter::selectRules(
        const QStringList & names,
        QString *error)
{
    QList<const FormatRule * > selected;
    // Validates every requested rule name before updating selection.
    const int namesCount = names.size();
    for (int n = 0; n < namesCount; ++n) {
        bool found = false;
        // Scans registered rule names for an exact match.
        const int rulesCount = this->m_rules.size();
        for (int i = 0; i < rulesCount; ++i) {
            found = found
                || QString::fromLatin1(this->m_rules.at(i)->name())
                    == names.at(n);
        }
        // Fails fast with the unknown rule name if any entry is invalid.
        if ( ! found) {
            *error = QString(QLL("unknown rule: %1")).arg(names.at(n));
            return false;
        }
    }
    // Builds filtered rule list preserving canonical pipeline order.
    const int rulesTotal = this->m_rules.size();
    for (int i = 0; i < rulesTotal; ++i) {
        // Keeps all rules if `names` is empty, else only matching ones.
        if (names.isEmpty()
            || names.contains(QString::fromLatin1(this->m_rules.at(i)->name()))
        ) {
            selected.append(this->m_rules.at(i));
        }
    }
    this->m_selected = selected;
    return true;
}

/*!
    Formats @a text, the content of the file at @a path, with the selected
    rules, on the lines of the git-blame style @a lineSpecs (the whole text
    when it is empty).
*/
FormatResult Formatter::format(
        const QByteArray & text,
        const QString & path,
        const QStringList & lineSpecs,
        const FormatConfig & config,
        bool agentMode
    ) const
{
    FormatResult result;
    FormatDocument document(
        text,
        path
    );
    FormatConfig activeConfig = config;
    // Ensures single-file runs still populate `scheduledFiles` with `path`.
    if (activeConfig.scheduledFiles.isEmpty() && ! path.isEmpty()) {
        activeConfig.scheduledFiles << path;
    }
    document.setFormatConfig(activeConfig);
    document.setAgentMode(agentMode);
    document.setIncludePaths(config.includePaths);

    QList<const FormatRule * > activeChecks = m_selected;
    // Overrides rule selection per file when `[General] checks` is configured.
    if ( ! config.checks.isEmpty()) {
        activeChecks.clear();
        // Verifies every check name listed in `config.checks` exists.
        const int checksCount = config.checks.size();
        for (int index = 0; index < checksCount; ++index) {
            bool found = false;
            // Searches registered rules for `config.checks.at(index)`.
            const int rulesCount = m_rules.size();
            for (int rule = 0; rule < rulesCount; ++rule) {
                // Stops scanning once the matching rule descriptor is found.
                if (QString::fromLatin1(m_rules.at(rule)->name())
                        == config.checks.at(index)
                ) {
                    found = true;
                    break;
                }
            }
            // Returns an error naming the unrecognized per-file check.
            if ( ! found) {
                result.error = QString(QLL("unknown rule: %1"))
                    .arg(config.checks.at(index));
                return result;
            }
        }
        // Collects matching checks in the fixed pipeline execution order.
        const int rulesTotal = m_rules.size();
        for (int index = 0; index < rulesTotal; ++index) {
            // Includes each registered rule named by `config.checks`.
            if (config.checks.contains(QString::fromLatin1(m_rules.at(index)->name())))
            {
                activeChecks.append(m_rules.at(index));
            }
        }
    }

    FormatFileConfig fileConfig;
    // Loads hierarchical `.formatrc` and CLI config settings for `path`.
    if ( ! FormatFileConfig::load(
        path,
        config,
        &fileConfig,
        &result.error
    )) {
        return result;
    }
    document.setConfig(fileConfig);
    // Applies comment-embedded inline configuration directives if present.
    if ((text.contains("Format rule")
            || text.contains('@')
        )
        && ! document.setInlineConfiguration(config, &result.error)
    ) {
        return result;
    }

    // Restricts formatting edits and diagnostics to resolved `-L` ranges.
    if ( ! lineSpecs.isEmpty()) {
        QVector<QPair<int, int > > ranges;
        QList<QByteArray > lines = text.split('\n');
        // Drops the empty trailing element after a final file newline.
        if (text.endsWith('\n')) {
            lines.removeLast();
        }
        // Parses `-L` specs against file lines and aborts on invalid syntax.
        if ( ! FormatLineSpec::resolveAll(
            lineSpecs,
            lines,
            &ranges,
            &result.error
        )) {
            return result;
        }
        document.setLineRanges(ranges);
    }

    AstRuleOptions options;
    // Maps selected AST rule names onto unified `AstRuleOptions` bit flags.
    const int activeChecksCount = activeChecks.size();
    for (int index = 0; index < activeChecksCount; ++index) {
        const QByteArray & name = activeChecks.at(index)->name();
        options.fixMocMacro |= name == "moc-run-macro";
        options.spaceLogicalNot |= name == "not-space";
        options.checkExcludedFlags |= name == "excludes";
        options.checkPrivateAccess |= name == "q-d-macro";
        options.checkReferenceLocal |= name == "reference-local";
        options.checkLambdas |= name == "no-lambda";
        options.splitStatements |= name == "one-statement";
        options.checkMemberInitializers |= name == "member-init";
        options.spaceTemplateClosers |= name == "template-close-space";
        options.spaceReferences |= name == "reference-space";
        options.closeConditions |= name == "condition-close";
        options.checkStaticVariables |= name == "global-static";
        options.moveOperators |= name == "operator-first";
        options.joinMembers |= name == "chain-members-first";
        options.adjustIncludes |= name == "relative-include";
        options.wrapConditions |= name == "condition-wrap";
        options.wrapArguments |= name == "args-wrap";
        options.wrapParameters |= name == "param-wrap";
        options.wrapTernaries |= name == "ternary-wrap";
        options.wrapOperators |= name == "operator-wrap";
        options.braceControls |= name == "control-braces";
        options.leadInitializers |= name == "init-list-lead";
        options.expandBodies |= name == "body-braces";
        options.indentContinuations |= name == "continuation-indent";
        options.inlineMethods |= name == "inline-keyword";
        options.replaceTypes |= name == "replace-types";
        options.checkConstOverloads |= name == "const-overload-order";
        options.checkGuardedGetters |= name == "qpointer-getter";
        options.layoutConnections |= name == "connect-layout";
        options.checkCodeShapes |= name == "code-shape";
        options.qualifyMembers |= name == "outline-this";
        options.manageSuper |= name == "super-typedef";
        options.formatNamespaces |= name == "namespace-braces";
        options.joinExpressions |= name == "line-join";
    }

    const QSet<QByteArray > commentChecks = QSet<QByteArray >()
        << "mark-banner"
        << "trailing-comment"
        << "as-with"
        << "us-spelling"
        << "code-backticks"
        << "comment-case"
        << "comment-period"
        << "doc-tag-sign"
        << "comment-width"
        << "stub-line"
        << "doc-placement"
        << "so-hence"
        << "slash-and-or"
        << "will-may"
        << "mapping"
        << "plain-words"
        << "module-name"
        << "em-dash"
        << "host-mention"
        << "agents-md";

    bool hasCommentChecks = false;
    // Checks whether any comment check needs a refreshed post-AST analysis.
    const int activeChecksTotal = activeChecks.size();
    for (int index = 0; index < activeChecksTotal; ++index) {
        // Stops scanning as soon as one active comment rule is found.
        if (commentChecks.contains(activeChecks.at(index)->name())) {
            hasCommentChecks = true;
            break;
        }
    }

    // Runs AST diagnostics, transforms, and one-pass Doc printing for code.
    if (options.anyCodeRule()
        && FormatLanguageInfo::supportsCodeFormatting(document.language())
    ) {
        AstArena arena;
        const AstParseResult ast = document.buildAst(&arena);
        const AstTransformState state = AstTransforms::runDiagnosticsAndTransforms(
            &document,
            ast.root,
            options
        );
        const FormatDocument & printDoc = state.finalDocument
            ? *state.finalDocument : document;
        const AstNode *printRoot = state.finalRoot ? state.finalRoot : ast.root;
        DocPrinter::Options printerOptions;
        printerOptions.printWidth = printDoc.config().wrapMax;
        printerOptions.endOfLine = printDoc.text().contains("\r\n")
            ? QByteArray("\r\n") : QByteArray("\n");
        const QByteArray printed = AstPrinter::print(
            printRoot,
            state,
            printDoc,
            printerOptions
        );
        document.resetTextAndAnalyze(printed, hasCommentChecks);
    }

    // Executes active comment checks up to fixpoint across up to 8 passes.
    const int activeChecksSize = activeChecks.size();
    for (int index = 0; index < activeChecksSize; ++index) {
        const FormatRule *rule = activeChecks.at(index);
        // Skips AST code rules already handled in the code pipeline above.
        if ( ! commentChecks.contains(rule->name())) {
            continue;
        }
        // Re-runs mutating comment checks until text stabilizes or pass 7.
        for (int pass = 0; pass < 8; ++pass) {
            const int issueCount = document.issues().size();
            document.setPass(pass);
            rule->run(&document);
            // Stops repeating this comment rule once no comment edits happen.
            if ( ! document.takeCommentChanged()) {
                break;
            }
            // Aborts immediately if a comment edit invalidated inline config.
            if ( ! document.inlineConfigurationError().isEmpty()) {
                result.error = document.inlineConfigurationError();
                return result;
            }
            // Drops tentative diagnostics from intermediate pass iterations.
            if (pass < 7) {
                document.truncateIssues(issueCount);
            }
        }
    }

    // Propagates any inline-configuration failure recorded by comment passes.
    if ( ! document.inlineConfigurationError().isEmpty()) {
        result.error = document.inlineConfigurationError();
        return result;
    }

    result.text = document.text();
    result.changed = result.text != text;
    result.issues = document.issues();
    result.requests = document.requests();
    // Attaches unmatched or disabled inline-config warnings when active.
    if (document.hasInlineConfiguration()) {
        result.warnings = document.inlineWarnings(config.verbose);
    }
    return result;
}
