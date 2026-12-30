// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef PARSER_QMAKE_CONDITIONS_H
#define PARSER_QMAKE_CONDITIONS_H

#include <QtCore/QByteArray>

class FormatDocument;

QByteArray formatQmakeConditions(const FormatDocument &document,
                                 bool operators, bool negation,
                                 bool indentation);

#endif // PARSER_QMAKE_CONDITIONS_H
