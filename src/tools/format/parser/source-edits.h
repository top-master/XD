// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef PARSER_SOURCE_EDITS_H
#define PARSER_SOURCE_EDITS_H

#include "../ast/ast-transform-internal.h"

QByteArray printSourceEdits(const FormatDocument &document,
                            const SpanList &edits);

#endif // PARSER_SOURCE_EDITS_H
