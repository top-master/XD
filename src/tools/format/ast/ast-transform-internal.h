// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef AST_AST_TRANSFORM_INTERNAL_H
#define AST_AST_TRANSFORM_INTERNAL_H

#include "./ast-transforms.h"
#include "../format-document.h"

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QPair>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QVector>

typedef QVector<AstTransformState::SpanRewrite > SpanList;

struct LineShiftRecord
{
    int index;
    int column;
    int delta;
};

void addAtomicGroup(
        const FormatDocument *doc,
        const SpanList & group,
        SpanList *out);
void addSingleSpan(
        const FormatDocument *doc,
        int from,
        int to,
        const QByteArray & bytes,
        SpanList *out,
        bool restoreComments = false);

void collectRelativeIncludesAndMoc(
        const FormatDocument *source,
        bool adjustIncludes,
        bool fixMocMacro,
        SpanList *out);
void collectReplaceTypes(
        FormatDocument *source,
        SpanList *out);
void collectTemplateCloseSpace(
        const FormatDocument *source,
        SpanList *out);
void collectSuperTypedefs(
        FormatDocument *source,
        SpanList *out);
void collectSuperReferences(
        const FormatDocument *source,
        SpanList *out);
void collectNamespaceBraces(
        const FormatDocument *source,
        SpanList *out);
void buildAddInlineKeywordSpans(
        const FormatDocument *document,
        int start,
        SpanList *group);
void buildSetOverrideMarkerSpans(
        const FormatDocument *document,
        int overrideToken,
        const QString & marker,
        SpanList *group);
void collectInlineKeywords(
        const FormatDocument *source,
        SpanList *out);
void collectControlBraces(
        FormatDocument *source,
        bool expandInlineOnly,
        bool joinElseOnly,
        SpanList *out);
void collectSpaceReferences(
        FormatDocument *source,
        bool regexpOnly,
        QSet<int > *regexpLinesDone,
        SpanList *out);
void collectQualifyMembers(
        const FormatDocument *source,
        SpanList *out,
        QHash<int, int > *pendingLineShift);
void collectNotSpace(
        const FormatDocument *source,
        SpanList *out);
void collectNotSpaceAt(
        const FormatDocument *source,
        int index,
        SpanList *out,
        bool leading = true);
void collectControlKeywordSpaces(
        const FormatDocument *source,
        SpanList *out);
void collectNamespaceLabels(
        const FormatDocument *source,
        const AstNode *root,
        AstTransformState *state);
QByteArray namespaceEndLabel(
        const QByteArray &name,
        FormatFileConfig::MarkNamespaceStyle style);
bool isNamespaceStyleComment(
        const QByteArray &comment,
        const QByteArray &name,
        FormatFileConfig::MarkNamespaceStyle style);

void runEarlyDiagnostics(
        FormatDocument *source,
        const AstRuleOptions & options);
void runLateDiagnostics(
        FormatDocument *source,
        const AstRuleOptions & options);

void collectLeadInitializers(
        const FormatDocument *source,
        bool alignOnly,
        SpanList *out);
bool isCaseLabelColon(
        const FormatDocument *source,
        int colon);
bool isAccessLabelLine(
        const FormatDocument *source,
        int colon);
int lineIndentLevel(
        const FormatDocument *source,
        int line);
void recordShiftContinuations(
        const FormatDocument *document,
        const QList<LineShiftRecord > & growths,
        QHash<int, int > *pendingLineShift,
        const QHash<int, QByteArray > *indentOverrides = Q_NULLPTR);
void collectStatementIndents(
        const FormatDocument *source,
        SpanList *out);

int declarationName(
        int paren,
        const FormatDocument *document);
QList<QByteArray > commentedSignatureLines(
        const FormatDocument *document,
        int paren,
        int close,
        const QList<QByteArray > & lines,
        const QByteArray & prefix,
        const QByteArray & suffix,
        const QByteArray & indent,
        int limit);

int closingTrailingWidth(
        const FormatDocument *source,
        int close);
QList<int > memberChainOperators(
        const FormatDocument *source,
        int first,
        int last);
int memberOperandStart(
        const FormatDocument *source,
        int end);
int memberChainEnd(
        const FormatDocument *source,
        int member,
        int statementLast);
void collectLineJoin(
        const FormatDocument *source,
        SpanList *out);

QByteArray wrapStringToken(
        const QByteArray &token,
        const QByteArray &prefix,
        int minChars);
bool adjacentStringContinuationTarget(
        const FormatDocument *source,
        const QHash<int, QByteArray > &indentOverrides,
        int index,
        int line,
        QByteArray *target);
void collectStringContinuationIndents(
        const FormatDocument *source,
        QSet<QByteArray > *changed,
        SpanList *out);
void collectWrapStringLines(
        const FormatDocument *source,
        SpanList *out);

void collectMoveOperators(
        const FormatDocument *source,
        bool moveOperators,
        bool joinMembers,
        SpanList *out);
void collectWrapOperators(
        FormatDocument *source,
        SpanList *out);
void collectWrapTernaries(
        const FormatDocument *source,
        SpanList *out);

void collectConnectLayout(
        const FormatDocument *source,
        SpanList *out);
void collectWrapParameters(
        const FormatDocument *source,
        SpanList *out);
bool collectWrapArgumentsPass(
        FormatDocument *source,
        bool allowPreBreak,
        SpanList *out,
        bool *hadPreBreak);

void collectWrapConditions(
        FormatDocument *source,
        SpanList *out);
void collectCloseConditions(
        const FormatDocument *source,
        SpanList *out);

void collectSplitStatements(
        const FormatDocument *source,
        SpanList *out);

void collectContinuationIndentAndExpandBodies(
        const FormatDocument *source,
        bool indentContinuations,
        bool expandBodies,
        const QHash<int, int > & initialLineShifts,
        const QSet<QByteArray > & stringIndentedLines,
        SpanList *out);

#endif // AST_AST_TRANSFORM_INTERNAL_H
