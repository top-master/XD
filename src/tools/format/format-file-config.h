// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef FORMAT_FILE_CONFIG_H
#define FORMAT_FILE_CONFIG_H

#include "./format-config.h"
#include "./format-spacing.h"

#include "config-cache.h"
#include "config-condition.h"
#include "config-parser.h"

#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPair>
#include <QtCore/QSharedPointer>
#include <QtCore/QString>
#include <QtCore/QVariant>

class FormatFileConfig
{
    Q_GADGET
public:

    enum MarkNamespaceStyle {
        MarkNamespaceStyleCode = 0x1,
        MarkNamespaceStyleText = 0x2,
        MarkNamespaceStyleKeepAsIs = 0x4
    };
    Q_FLAG(MarkNamespaceStyle)
    Q_DECLARE_FLAGS(MarkNamespaceStyles, MarkNamespaceStyle)
    enum WrapComma { WrapCommaSoft, WrapCommaHard };
    enum WrapDot { WrapDotSoft, WrapDotHard, WrapDotAlways, WrapDotKeep };
    enum CommentTarget {
        CommentTargetLong,
        CommentTargetAny,
        CommentTargetNone
    };
    enum CodeTarget { CodeTargetLong, CodeTargetAny };
    enum Compact { CompactNever, CompactAlways };
    enum LintLevel { LintIgnore, LintWarn, LintError };
    enum MacroExpansion { MacroOff, MacroPartial, MacroOn };

    inline FormatFileConfig()
        : refSuffix(" "), moveSuffix(FormatSpacing::keep())
        , padding("    ")
        , wrapMax(80), wrapStringLines(3), wrapTernaryAt(80), wrapTernaryCondition(false), joinTernary(true), typeArgSpace(false), wrapArgsOver(3), wrapConditionsOver(1), joinArgs(1), commentWrapMax(80), wrapExtendsForKeywords(20), wrapEmptyLimit(8)
        , wrapComma(WrapCommaSoft), wrapDot(WrapDotHard), commentTarget(CommentTargetLong), codeTarget(CodeTargetLong)
        , compact(CompactNever), reusePadding(CompactNever)
        , joinChain(CompactNever)
        , docTagSign('@'), markNamespaceEnd(MarkNamespaceStyleText), markNamespaceEndFallback(MarkNamespaceStyleText)
        , nameMismatch(Config::NameMismatchWarn)
        , byRefVariable(LintWarn), macroExpand(MacroOff)
    {
        wrapBegin << 75;
        commentWrapBegin << 75;
        macroBlocks = defaultMacroBlocks();
        thisMode = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("relations.thisMode"));
        wrapChainAt = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("structure.wrapChainAt"));
        wrapArgsAt = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("structure.wrapChainAt"));
        wrapSignatureAt = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("structure.wrapSignatureAt"));
        wrapSpecifiers = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("structure.wrapSpecifiers"));
        wrapConditionsOverCondition = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("structure.wrapConditionsOver"));
        unwrapCode = true;
        unwrapCodeCondition = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("comments.unwrapCode"));
        bodyBraces << QString::fromLatin1("always");
        wrapMistakes = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("structure.wrapMistakes"));
        compactCondition = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("structure.compact"));
        reusePaddingCondition = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("structure.reusePadding"));
        joinChainCondition = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("structure.joinChain"));
        extensions = FormatFileConfig::defaultExtensions();
        typedefSuper = FormatFileConfig::defaultTypedefSuper();
        replaceSuperSites = FormatFileConfig::defaultReplaceSuperSites();
        operatorsInMiddle = false;
        operatorPadding = 1;
        operatorPaddingCondition = FormatFileConfig::schema()
            ->programFor(QString::fromLatin1("structure.operatorPadding"));
        wrapSubChain = QString::fromLatin1("always");
        wrapConditionsPer = QString::fromLatin1("pair-bundle");
        replaceTypesTarget = QString::fromLatin1("isNew");
        replaceTypesAction = QString::fromLatin1("replace");
        standards << QString::fromLatin1("c++11");
        inlineOverride = QString::fromLatin1("override");
    }

    static QString fileName();
    static QString defaultExtensions();
    static QStringList defaultMacroBlocks();
    static QStringList listItems(const QString & text);
    static QStringList superConditionNames();
    static QStringList superChoices();
    static QStringList lintLevels();
    static QStringList wrapMistakesWords();
    static QStringList compactChoices();
    static Compact compactOf(const QVariant & value);
    static LintLevel lintLevel(
            const QString & value,
            const FormatFileConfig & config);
    static WrapDot wrapDotOf(const QString & value);
    static QString inlineMarker(
            const QString & value,
            const FormatFileConfig & config);
    static FormatSpacing toSpacing(
            const QString & value,
            const QString & defaultValue);
    bool acceptsFile(const QString &path) const;
    static QRef<const Config::Schema > schema();
    static QVariant resolve(
            const QString & key,
            const QStringList & program,
            const Config::Evaluator::Context *context);
    static int countOf(const QVariant & count);
    QVariant resolveCached(
            const QString & key,
            const QStringList & program,
            const Config::Evaluator::Context *context
        ) const;
    QVariant resolveSetting(
            const QString & key,
            const Config::Evaluator::Context *context
        ) const;
    bool hasExpression(const QString & key) const;
    QStringList resolvedIncludePaths() const;
    static QString defaultTypedefSuper();
    static QString defaultReplaceSuperSites();
    static bool readConfig(
            Config::Parser *parser,
            const FormatConfig & config,
            const QString & path,
            QString *error);
    static bool load(
            const QString & path,
            const FormatConfig & config,
            FormatFileConfig *fileConfig,
            QString *error);
    static bool readParser(
            const QString &path,
            const FormatConfig &config,
            Config::Parser *parser,
            QString *error);
    static bool fromParser(
            Config::Parser &parser,
            FormatFileConfig *fileConfig,
            QString *error);
    static QList<QPair<QString, QString > > expandPrevious(
            const QList<QPair<QString, QString > > & entries);

    FormatSpacing refSuffix;
    FormatSpacing moveSuffix;
    QByteArray padding;
    QList<int > wrapBegin;
    int wrapMax;
    int wrapStringLines;
    int wrapTernaryAt;
    bool wrapTernaryCondition;
    bool joinTernary;
    bool typeArgSpace;
    int wrapArgsOver;
    QStringList wrapArgsOverCondition;
    int wrapConditionsOver;
    QStringList wrapConditionsOverCondition;
    QString wrapConditionsPer;
    int joinArgs;
    QStringList joinArgsCondition;
    bool operatorsInMiddle;
    Config::Settings settings;
    int operatorPadding;
    QStringList operatorPaddingCondition;
    QString wrapSubChain;
    QList<int > commentWrapBegin;
    int commentWrapMax;
    int wrapExtendsForKeywords;
    int wrapEmptyLimit;
    WrapComma wrapComma;
    WrapDot wrapDot;
    bool unwrapCode;
    QStringList unwrapCodeCondition;
    CommentTarget commentTarget;
    CodeTarget codeTarget;
    QStringList wrapMistakes;
    Compact compact;
    QStringList compactCondition;
    Compact reusePadding;
    QStringList reusePaddingCondition;
    Compact joinChain;
    QStringList joinChainCondition;
    QStringList bodyBraces;
    char docTagSign;
    MarkNamespaceStyles markNamespaceEnd;
    MarkNamespaceStyle markNamespaceEndFallback;
    QStringList thisMode;
    QStringList wrapChainAt;
    QStringList wrapArgsAt;
    QStringList wrapSignatureAt;
    QStringList wrapSpecifiers;
    QString extensions;
    QString typedefSuper;
    QStringList typedefSuperProgram;
    QString replaceSuperSites;
    QStringList replaceSuperSitesProgram;
    QList<QPair<QString, QString > > replaceTypes;
    QString replaceTypesTarget;
    QString replaceTypesAction;
    Config::NameMismatch nameMismatch;
    LintLevel byRefVariable;
    MacroExpansion macroExpand;
    QStringList macroBlocks;
    QStringList standards;
    QStringList compilers;
    QString root;
    QString includePrefix;
    QStringList includePaths;
    QStringList projectIncludePaths;
    QString inlineOverride;

private:

    bool computedHasExpression(const QString & key) const;
    const QStringList *compiledProgram(const QString & key) const;
    void keepProgram(
            const QString & key,
            const QStringList & program
        ) const;

    mutable Config::Cache m_cache;
    /// Remembers the kind of each setting that the settings give it, which
    /// `hasExpression()` makes out anew for each ask otherwise.
    mutable QHash<QString, bool > m_expressionCache;
    /// Remembers the program that each setting's text compiled, which
    /// `resolveSetting()` compiles anew for each ask otherwise.
    mutable QHash<QString, QStringList > m_programCache;
};

Q_DECLARE_OPERATORS_FOR_FLAGS(FormatFileConfig::MarkNamespaceStyles)

#endif // FORMAT_FILE_CONFIG_H
