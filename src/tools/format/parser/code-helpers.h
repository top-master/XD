// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef PARSER_CODE_HELPERS_H
#define PARSER_CODE_HELPERS_H

#include "../format-document.h"

#include <QtCore/QByteArray>

void reportStatementShapes(
        FormatDocument *document,
        int start);
void reportLongInlineBody(
        FormatDocument *document,
        int brace);
bool isTypeEnd(Token token);
bool isBuiltinType(Token token);
bool isReferenceDeclaration(
        const FormatDocument *document,
        int ampersand);
bool isStaticVariable(
        const FormatDocument *document,
        int index);
bool isSameLineGap(
        const FormatDocument *document,
        int before,
        int after);
int contentEnd(
        const FormatDocument *document,
        int line);
int statementEnd(
        const FormatDocument *document,
        int index);
int lambdaBody(
        const FormatDocument *document,
        int bracket);
bool isLeadingOperator(Token token);
bool isLogicalOperator(Token token);
bool isLogicalOperator(Token token, FormatLanguage::Id language);
bool isClosingBracket(Token token);
bool isControlKeyword(Token token);
bool isAssignmentOperator(Token token);
bool isOperandEnd(Token token);
bool isMemberAccess(Token token);
int operatorPrecedence(Token token);
int textWidth(const QByteArray & text);
int textWidth(
        const char *data,
        int size);

#endif // PARSER_CODE_HELPERS_H
