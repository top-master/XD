// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./source-edits.h"
#include "../ast/ast-printer.h"

/*!
    Prints the source of @a document with the non-overlapping @a edits.
*/
QByteArray printSourceEdits(const FormatDocument &document,
                            const SpanList &edits)
{
    if (edits.isEmpty()) {
        return document.text();
    }
    AstArena arena;
    const AstParseResult ast = document.buildAst(&arena);
    AstTransformState state;
    state.spanRewrites = AstTransforms::filterSourceEdits(&document, edits);
    DocPrinter::Options options;
    options.printWidth = document.config().wrapMax;
    options.endOfLine = document.text().contains("\r\n") ? "\r\n" : "\n";
    return AstPrinter::print(ast.root, state, document, options);
}
