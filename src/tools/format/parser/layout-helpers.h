// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef PARSER_LAYOUT_HELPERS_H
#define PARSER_LAYOUT_HELPERS_H

#include "../ast/ast-transforms.h"
#include "../format-document.h"

#include <QtCore/QByteArray>
#include <QtCore/QList>
#include <QtCore/QPair>
#include <QtCore/QVector>

class FormatScopeConditions;

int operatorPaddingFor(
        const FormatDocument *document,
        FormatScopeConditions *conditions,
        int op = -1);
int wrapColumn(
        const FormatDocument *document,
        int offset);
int wrapMaxAt(
        const FormatDocument *document,
        int offset);
int wrapTernaryAt(
        const FormatDocument *document,
        int offset);
bool joinTernaryAt(
        const FormatDocument *document,
        int offset);
QVariant settingValueAt(
        const FormatDocument *document,
        int offset,
        const QString & key,
        const QVariant & fallback);
bool operatorsInMiddleAt(
        const FormatDocument *document,
        int offset);
bool codeTargetAnyAt(
        const FormatDocument *document,
        int offset);
bool compactAlwaysAt(
        const FormatDocument *document,
        int offset,
        const bool *isComplex = Q_NULLPTR,
        const bool *isRoot = Q_NULLPTR);
bool reusePaddingAt(
        const FormatDocument *document,
        int offset,
        const bool *isComplex = Q_NULLPTR);
int continuationIndent(
        int indent,
        int steps = 1);
QByteArray continuationPad(
        int indent,
        int steps = 1);
bool isBinaryOperator(Token token);
bool isControlHead(
        const FormatDocument *document,
        int index);
int precedingChainOperator(
        const FormatDocument *document,
        int next,
        bool respectPlacement = true);
bool isClosingLine(const QByteArray & text);
int closingBracketIndent(
        const FormatDocument *document,
        int firstClose,
        QByteArray *indent);
int comparisonRank(Token token);
bool closesEarlierLine(
        const FormatDocument *document,
        int bracket);
bool hasMisplacedLines(
        const FormatDocument *document,
        int open,
        int close,
        int indent,
        int extraPad = 0);
bool startsWithStringLiteral(
        const FormatDocument *document,
        int token);
bool stringLiteralEndsWithNewline(
        const FormatDocument *document,
        int token);
int stringLiteralFirstPartLength(
        const FormatDocument *document,
        int token);
bool hasWrappedStringBoundary(
        const FormatDocument *document,
        int first,
        int last,
        int minChars);
QByteArray sourceText(
        const FormatDocument *document,
        int first,
        int last);
bool findTernary(
        const FormatDocument *document,
        int first,
        int last,
        int *question,
        int *colon);
bool insideTernaryBranch(
        const FormatDocument *document,
        int token);
bool isDeclarationParen(
        const FormatDocument *document,
        int paren);
class FormatScopeConditions;

int keepsUserLines(
        const FormatDocument *document,
        int open,
        int close,
        const QList<QPair<int, int > > &arguments,
        FormatScopeConditions *conditions,
        const FormatFileConfig &fileConfig);
bool isAlignedUnderFirst(
        const FormatDocument *document,
        int open,
        int close,
        const QList<QPair<int, int > > &arguments);
int logicalBreakBeforeCall(
        const FormatDocument *document,
        int open,
        QByteArray *indent);
int inlineFunctionBody(
        const FormatDocument *document,
        int paren);
bool isFunctionCallParen(
        const FormatDocument *document,
        int paren);
bool isCallInConditionChain(
        const FormatDocument *document,
        int open);
int controlKeywordFor(
        const FormatDocument *document,
        int paren);
int controlBodyStart(
        const FormatDocument *document,
        int keyword);
bool expandInlineBody(
        const FormatDocument *document,
        int keyword,
        int brace,
        QVector<AstTransformState::SpanRewrite > *edits);
void braceStatementBody(
        FormatDocument *document,
        int keyword,
        int head,
        int body,
        QVector<AstTransformState::SpanRewrite > *edits);
int continuationGroup(
        const FormatDocument *document,
        int index,
        int *base,
        bool *keepsIndent);
bool isForCondition(
        const FormatDocument *document,
        int group,
        int index);
int conditionSteps(
        const FormatDocument *document,
        int group,
        int base,
        int index);
int leadRank(Token token);
bool closesBracketChain(
        const FormatDocument *document,
        int close);
int findWholeStatement(
        const FormatDocument *document,
        int line,
        int *last);
bool layoutChainOperand(
        const FormatDocument *document,
        FormatScopeConditions *conditions,
        int next,
        QVector<AstTransformState::SpanRewrite > *edits);
bool joinsClosingLine(
        const FormatDocument *document,
        int index,
        QVector<AstTransformState::SpanRewrite > *edits);

bool reachesWrapArgsAt(
        const FormatDocument *document,
        FormatScopeConditions *conditions,
        int token);
QList<QByteArray > comparisonLines(
        const FormatDocument *document,
        int first,
        int last,
        int column,
        int indent,
        int step);
QList<int > loosestOperators(
        const FormatDocument *document,
        int first,
        int last,
        int (*rankOf)(Token),
        int fromRank,
        int *rank);
int templateClose(
        const FormatDocument *document,
        int angle,
        int end);
QList<QPair<int, int > > splitArguments(
        const FormatDocument *document,
        int open,
        int close);
QList<QByteArray > ternaryLines(
        const QByteArray & head,
        const QByteArray & middle,
        const QByteArray & tail,
        int indent,
        int column,
        int trailing,
        int wrap,
        bool wrapCondition,
        bool joinBranches);
QByteArray oneLineTokens(
        const FormatDocument *document,
        int first,
        int last);
bool isListOpenToken(
        const FormatDocument *document,
        int open);

#endif // PARSER_LAYOUT_HELPERS_H
