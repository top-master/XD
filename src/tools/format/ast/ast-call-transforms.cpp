// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./ast-transform-internal.h"

#include "../format-document.h"
#include "../format-rules.h"
#include "../parser/class-helpers.h"
#include "../parser/class-relations.h"
#include "../parser/code-helpers.h"
#include "../parser/comment-helpers.h"
#include "../parser/comment-layout.h"
#include "../parser/condition-context.h"
#include "../parser/condition-layout.h"
#include "../parser/expression-layout.h"
#include "../parser/layout-helpers.h"
#include "../parser/scope-conditions.h"
#include "../parser/type-mapping.h"

#include "config-condition.h"
#include "config-object.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMap>
#include <QtCore/QRegularExpression>
#include <QtCore/QtAlgorithms>

/*!
    Finds the leading method or `operator` name token before `paren`.
*/
int declarationName(
        int paren,
        const FormatDocument *document)
{
    int name = paren - 1;
    bool isOperator = false;
    // Walks backward up to 16 tokens looking for `operator` or delimiter.
    for (int k = paren - 1; k >= qMax(1, paren - 16); --k) {
        const Token token = document->token(k);
        // Prefers the `operator` keyword token over trailing symbol parts.
        if (token == OPERATOR) {
            name = k;
            isOperator = true;
            break;
        }
        // Stops if a declaration boundary or prior call paren intervenes.
        if (token == SEMIC
            || token == LBRACE
            || token == RBRACE
            || token == COLON
            || ((token == LPAREN
                    || token == RPAREN
                )
                && k < paren - 2
            )
        ) {
            break;
        }
    }
    // Rejects unnamed parenthesized groups without an identifier head.
    if ( ! isOperator && document->token(name) != IDENTIFIER) {
        return -1;
    }
    // Steps left over `~` so destructors start on the tilde token.
    if ( ! isOperator && document->token(name - 1) == TILDE) {
        return name - 1;
    }
    // Extends leftward across `Scope::` qualifiers preceding `name`.
    while (name >= 2
        && document->token(name - 1) == SCOPE
        && document->token(name - 2) == IDENTIFIER
    ) {
        name -= 2;
    }
    return name;
}

/*!
    Tells whether every line of @p lines fits within @p limit.
*/
static bool linesFitLimit(
        const QList<QByteArray > & lines,
        int limit)
{
    const int linesCount = lines.size();
    for (int index = 0; index < linesCount; ++index) {
        if (textWidth(lines.at(index)) > limit) {
            return false;
        }
    }
    return true;
}

/*!
    Puts @p suffix on a line of its own indented by @p closePad when it sits
    at the end of the last of @p lines, or reindents an existing line that
    holds only @p suffix.
*/
static void setSuffixLine(
        QList<QByteArray > *lines,
        const QByteArray &suffix,
        const QByteArray &closePad)
{
    if (lines->isEmpty() || suffix.isEmpty()) {
        return;
    }
    QByteArray &last = (*lines)[lines->size() - 1];
    if (last.trimmed() == suffix) {
        last = closePad + suffix;
        return;
    }
    if (last.endsWith(suffix)) {
        last.chop(suffix.size());
        while (last.endsWith(' ')) {
            last.chop(1);
        }
        lines->append(closePad + suffix);
    }
}

/*!
    Adjusts the aligned-under signature @p lines for the close style: moves
    the suffix to its own line next to the `(` when only the suffix overflows
    @p limit, or lays the signature out after `(` like the open style when an
    argument still exceeds @p limit.
*/
static void closeAlignedSignatureLines(
        FormatExpressionLayout *layout,
        int open,
        const QByteArray &prefix,
        const QByteArray &suffix,
        const QByteArray &basePad,
        int limit,
        QList<QByteArray > *lines)
{
    if (lines->isEmpty() || suffix.isEmpty()) {
        return;
    }
    const QByteArray underPad(textWidth(prefix), ' ');
    const QByteArray underClosePad = underPad.isEmpty()
        ? underPad : underPad.left(underPad.size() - 1);
    const int lastIndex = lines->size() - 1;
    const bool suffixSeparate = lines->at(lastIndex).trimmed() == suffix;
    if (suffixSeparate) {
        (*lines)[lastIndex] = underClosePad + suffix;
    }
    bool argTooWide = false;
    for (int i = 0; i < lines->size() && ! argTooWide; ++i) {
        QByteArray line = lines->at(i);
        if (i == lastIndex && suffixSeparate) {
            continue;
        }
        if (line.endsWith(suffix)) {
            line.chop(suffix.size());
        }
        argTooWide = textWidth(line) > limit;
    }
    if (argTooWide) {
        bool fits = false;
        QList<QByteArray > broken = layout->layoutDeclaration(
            open,
            prefix,
            suffix,
            true,
            true,
            basePad,
            limit,
            &fits
        );
        const QByteArray closePad = basePad.size() >= 4
            ? basePad.left(basePad.size() - 4) : basePad;
        setSuffixLine(&broken, suffix, closePad);
        *lines = broken;
        return;
    }
    if ( ! suffixSeparate
        && lines->at(lastIndex).endsWith(suffix)
        && textWidth(lines->at(lastIndex)) > limit
    ) {
        QByteArray &last = (*lines)[lastIndex];
        last.chop(suffix.size());
        while (last.endsWith(' ')) {
            last.chop(1);
        }
        lines->append(underClosePad + suffix);
    }
}

/*!
    Adjusts wrapped signature lines when trailing comments sit inside `(...)`.
*/
QList<QByteArray > commentedSignatureLines(
        const FormatDocument *document,
        int paren,
        int close,
        const QList<QByteArray > & lines,
        const QByteArray & prefix,
        const QByteArray & suffix,
        const QByteArray & indent,
        int limit)
{
    QList<QByteArray > result = lines;
    // Leaves single-line results untouched without post-processing.
    if (result.size() < 2) {
        return result;
    }

    const int name = declarationName(paren, document);
    // Splits return type onto its own line when declaration
    // head still hugs `(`.
    if (name > 0
        && document->symbolLine(name) == document->symbolLine(paren)
    ) {
        const int column = document->codeSlice(
            document->lineStart(document->symbolLine(paren)),
            document->symbols().at(name).from
        ).size();
        // Splits the leading `prefix` at `column` when the name sits mid-line.
        if (column > 0
            && column < result.first().size()
            && result.first().startsWith(prefix)
        ) {
            const QByteArray head = result.first();
            result[0] = head.left(column).trimmed();
            result.insert(1, indent + head.mid(column));
        }
    }

    // Skips closer suffix splitting unless `suffix` ends the
    // final line cleanly.
    if (suffix.contains('\n') || ! result.last().endsWith(suffix)) {
        return result;
    }
    QByteArray last = result.last();
    last.chop(suffix.size());
    QByteArray rest = suffix.mid(1);
    // Trims leading horizontal whitespace from trailing
    // signature suffix `rest`.
    while (rest.startsWith(' ') || rest.startsWith('\t')) {
        rest.remove(0, 1);
    }
    // Trims trailing horizontal whitespace from `rest`.
    while (rest.endsWith(' ') || rest.endsWith('\t')) {
        rest.chop(1);
    }
    QByteArray brace;
    // Detaches trailing `{` so function body brace aligns on its own line.
    if (rest.endsWith('{')) {
        brace = "{";
        rest.chop(1);
        // Trims spaces exposed ahead of the detached opening `{` brace.
        while (rest.endsWith(' ') || rest.endsWith('\t')) {
            rest.chop(1);
        }
    }
    bool trailsLast = false;
    // Checks whether a `//` line comment sits directly after the final param.
    const int commentsCount = document->comments().size();
    for (int index = 0; index < commentsCount && ! trailsLast; ++index) {
        const FormatComment & comment = document->comments().at(index);
        trailsLast = comment.isLine()
            && comment.offset >= document->symbolEnd(close - 1)
            && comment.offset < document->symbols().at(close).from
            && document->commentLine(index)
                == document->symbolEndLine(close - 1);
    }
    const QByteArray pad = continuationPad(indent.size());
    result.removeLast();
    QByteArray parameterLine = last;
    // Places `)` after the final param unless a `//` comment guards that line.
    if ( ! trailsLast) {
        parameterLine += ')';
        const bool joins = rest.startsWith(';') || rest.startsWith(',');
        // Attaches `const`/`;` suffix inline when fitting within `limit`.
        if ( ! rest.isEmpty()
            && brace.isEmpty()
            && textWidth(parameterLine) + (joins ? 0 : 1) + textWidth(rest)
                <= limit
        ) {
            parameterLine += joins ? rest : ' ' + rest;
            rest.clear();
        }
        result << parameterLine;
    } else {
        // Moves `)` onto a padded continuation line below the trailing comment.
        result << parameterLine;
        QByteArray closeLine = pad + ')';
        const bool joins = rest.startsWith(';') || rest.startsWith(',');
        // Joins short suffix markers onto the indented closing `)` line.
        if ( ! rest.isEmpty()
            && textWidth(closeLine) + (joins ? 0 : 1) + textWidth(rest) <= limit
        ) {
            closeLine += joins ? rest : ' ' + rest;
            rest.clear();
        }
        result << closeLine;
    }
    // Emits remaining suffix tokens (`const`, `override`, `= 0`) on a new line.
    if ( ! rest.isEmpty()) {
        result << pad + rest;
    }
    // Emits the opening `{` on its own declaration-indented line if present.
    if ( ! brace.isEmpty()) {
        result << indent + brace;
    }
    return result;
}

// ```
// // Before:
// connect(sender, sig, receiver, slot, Qt::QueuedConnection);
// // After:
// connect(sender, sig,
//         receiver, slot,
//         Qt::QueuedConnection);
// ```
// Pairs sender and receiver arguments cleanly in Qt `connect` calls.
void collectConnectLayout(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    int connectSkipUntil = 0;
    // Scans call identifiers for 4-arg or 5-arg `connect` and `disconnect`.
    for (int i = 0; i < symbolEnd; ++i) {
        // Skips non-calls, directive lines, and nested spans already formatted.
        if (i < connectSkipUntil
            || source->token(i) != IDENTIFIER
            || source->token(i + 1) != LPAREN
            || source->isDirectiveLine(source->symbolLine(i))
        ) {
            continue;
        }
        const QByteArray name = source->lexem(i);
        // Filters call targets strictly to `connect` and `disconnect`.
        if (name != "connect" && name != "disconnect") {
            continue;
        }
        const Token before = i > 0 ? source->token(i - 1) : NOTOKEN;
        // Ignores function return-type declarations named `connect`/`disconnect`.
        if ((before == SCOPE
                && i >= 3
                && endsType(source->token(i - 3))
            )
            || (before != SCOPE
                && before != DOT
                && before != ARROW
                && endsType(before)
            )
        ) {
            continue;
        }
        const int open = i + 1;
        const int close = source->match(open);
        // Skips unmatched calls and spans with directives or
        // protected comments.
        if (close <= open
            || source->hasProtectedCommentBetween(
                source->symbols().at(open).from,
                source->symbols().at(close).from
            )
            || source->spansDirective(
                source->symbols().at(open).from,
                source->symbols().at(close).from
            )
        ) {
            continue;
        }
        QList<QByteArray > arguments;
        int from = open + 1;
        bool singleLines = true;
        // Extracts top-level arguments inside `open..close` checking newlines.
        for (int k = open + 1; k <= close; ++k) {
            const Token token = source->token(k);
            // Skips balanced nested brackets inside individual call arguments.
            if ((token == LPAREN
                    || token == LBRACK
                    || token == LBRACE
                )
                && k != close
            ) {
                k = qMax(k, source->match(k));
                continue;
            }
            // Advances until reaching the comma or closing `)` delimiter.
            if (token != COMMA && k != close) {
                continue;
            }
            // Rejects empty argument slots in malformed call expressions.
            if (k == from) {
                singleLines = false;
                break;
            }
            const int argStart = source->symbols().at(from).from;
            const int argEnd = source->symbolEnd(k - 1);
            const QByteArray argument = source->codeSlice(
                argStart,
                argEnd
            );
            singleLines = singleLines && ! argument.contains('\n');
            arguments.append(argument);
            from = k + 1;
        }
        const bool hasType = arguments.size() == 5
            && arguments.last().startsWith("Qt::");
        // Limits layout to single-line 4-arg or `Qt::*` 5-arg connections.
        if ( ! singleLines || (arguments.size() != 4 && ! hasType)) {
            continue;
        }
        const int line = source->symbolLine(open);
        const int column = QString::fromUtf8(
            source->codeSlice(
                source->lineStart(line),
                source->symbolEnd(open)
            )
        ).size();
        const QByteArray pad(
            column,
            ' '
        );
        const QByteArray rest = source->codeSlice(
            source->symbolEnd(close),
            contentEndOf(source, close)
        );
        QByteArray layout = arguments.at(0)
            + ", "
            + arguments.at(1)
            + ", "
            + arguments.at(2)
            + ", "
            + arguments.at(3);
        const int limit = wrapMaxAt(
            source,
            source->symbols().at(open).from
        );
        // Breaks into sender-signal, receiver-slot, and `Qt::ConnectionType`.
        if (hasType || column + layout.size() + 1 + rest.size() > limit) {
            const QByteArray pairEnd =
                source->text().mid(contentEndOf(source, open), 1) == "\r"
                ? QByteArray(",\r\n") : QByteArray(",\n");
            layout = arguments.at(0)
                + ", "
                + arguments.at(1)
                + pairEnd
                + pad
                + arguments.at(2)
                + ", "
                + arguments.at(3);
            // Places the optional 5th `Qt::*` connection type on its own line.
            if (hasType) {
                layout += pairEnd + pad + arguments.at(4);
            }
        }
        const int repStart = source->symbolEnd(open);
        const int repEnd = source->symbols().at(close).from;
        // Emits span rewrite only when formatted argument spacing differs.
        if (source->codeSlice(repStart, repEnd) != layout) {
            addSingleSpan(source, repStart, repEnd, layout, out, true);
        }
        connectSkipUntil = close + 1;
    }
}

// ```
// // Before:
// void Foo::bar(const QString &first, const QString &last) {
// // After:
// void Foo::bar(const QString &first,
//               const QString &last) {
// ```
// Wraps long or already-broken function parameter declarations cleanly.
void collectWrapParameters(
        const FormatDocument *source,
        SpanList *out)
{
    const int symbolEnd = source->symbols().size();
    int parameterSkipUntil = 0;
    FormatScopeConditions conditions(source);
    // Scans `(` tokens starting non-empty declaration parameter lists.
    for (int index = 1; index < symbolEnd; ++index) {
        // Skips non-`(` tokens and parens inside already-processed signatures.
        if (index < parameterSkipUntil || source->token(index) != LPAREN) {
            continue;
        }
        const int closing = source->match(index);
        // Filters to balanced parameter-list parens with declaration syntax.
        if (closing <= index + 1 || ! isDeclarationParen(source, index)) {
            continue;
        }
        const int start = source->symbols().at(index).from;
        const int line = source->symbolLine(index);
        const int closeLine = source->symbolLine(closing);
        const FormatFileConfig & fileConfig = source->configAt(start);
        const int limit = wrapMaxAt(source, start);
        const QList<QPair<int, int > > items = splitArguments(
            source,
            index,
            closing
        );
        const bool commented = source->hasCommentBetween(
            source->symbolEnd(index),
            source->symbols().at(closing).from
        );
        bool eligible = ! items.isEmpty()
            && ! source->isDirectiveLine(line)
            && ! source->hasProtectedCommentBetween(
                source->symbolEnd(index),
                source->symbols().at(closing).from
            );
        const bool alreadyBroken = closeLine != line;
        // Finds the end of the signature followers on the closing line, such
        // as `Q_THROWS(?)`, stopping at a body, a semicolon, or a ctor list.
        int tailStop = -1;
        for (int k = closing + 1; k < symbolEnd; ++k) {
            const Token token = source->token(k);
            if (token == COLON
                || token == LBRACE
                || token == SEMIC
                || token == RBRACE
            ) {
                tailStop = k;
                break;
            }
            if ((token == LPAREN || token == LBRACK)
                && source->match(k) > k
            ) {
                k = source->match(k);
            }
        }
        const int suffixStop = tailStop >= 0
            && source->symbolLine(tailStop) == closeLine ? tailStop : -1;
        const bool sameLineColon = tailStop >= 0
            && source->token(tailStop) == COLON
            && source->symbolLine(tailStop) == closeLine;
        int initCount = 0;
        // Counts ctor member initializers as arguments too.
        if (tailStop >= 0 && source->token(tailStop) == COLON) {
            int initEnd = -1;
            for (int k = tailStop + 1; k < symbolEnd; ++k) {
                const Token token = source->token(k);
                if (token == LPAREN
                    || (token == LBRACE
                        && source->braceScope(k)
                            == FormatDocument::InitScope
                    )
                ) {
                    k = qMax(k, source->match(k));
                    continue;
                }
                if (token == LBRACE || token == SEMIC || token == RBRACE) {
                    initEnd = k;
                    break;
                }
            }
            if (initEnd > tailStop) {
                initCount = splitArguments(source, tailStop, initEnd).size();
            }
        }
        const int totalArgs = items.size() + initCount;
        // Leaves initializer-list heads unless the parameter list overflows.
        if (sameLineColon
            && (alreadyBroken
                || textWidth(source->codeSlice(
                    source->lineStart(line),
                    source->symbolEnd(closing),
                    true
                ))
                    <= limit
            )
        ) {
            continue;
        }
        // Requires plain single-line params when normalizing broken signatures.
        if (alreadyBroken) {
            eligible = eligible && items.size() >= 2;
            // Ensures un-commented broken parameters each span a single line.
            const int itemsCount = items.size();
            for (int item = 0; item < itemsCount && eligible && ! commented; ++item) {
                eligible = source->symbolLine(items.at(item).first)
                        == source->symbolEndLine(items.at(item).second);
            }
        } else {
            // Breaks a signature that holds more parameters than `[Structure] wrapArgsOver`
            // lets it, such as one per line for a signature, or one whose
            // line exceeds `limit`.
            const bool over = eligible
                && conditions.argsOver(index, totalArgs);
            eligible = eligible
                && (over
                    || textWidth(source->codeLineText(line)) > limit
                );
            const int last = source->lastSymbolOfLine(line);
            // Checks width up to inline `{` when an inline
            // body shares the line.
            for (int token = closing + 1; token <= last && eligible; ++token) {
                // Uses width before `{` as the signature length when inline.
                if (source->token(token) == LBRACE) {
                    eligible = over
                        || textWidth(source->codeSlice(
                            source->lineStart(line),
                            source->symbols().at(token).from,
                            true
                        ))
                            > limit;
                }
            }
        }
        // Skips parameter lists ineligible under line and comment constraints.
        if ( ! eligible) {
            continue;
        }
        const int from = source->lineStart(line);
        const int suffixTo = ! commented && suffixStop >= 0
            ? source->symbolEnd(suffixStop - 1)
            : contentEnd(source, closeLine);
        const QByteArray prefix = source->codeSlice(
            from,
            source->symbolEnd(index)
        );
        const QByteArray suffix = source->codeSlice(
            source->symbols().at(closing).from,
            suffixTo
        );
        const QString signatureStyle = conditions.settingAt(
            QString(QLL("structure.wrapSignatureStyle")),
            index
        ).toString();
        const bool keepSignatureAsIs = signatureStyle == QLL("keep-as-is")
            || signatureStyle == QLL("keep");
        const bool openStyle = signatureStyle == QLL("wrap")
            || signatureStyle == QLL("open")
            || signatureStyle == QLL("expand");
        const bool closeStyle = ! keepSignatureAsIs && ! openStyle;
        const QByteArray pad = source->indentOf(line) + "        ";
        const QByteArray closePad = pad.size() >= 4
            ? pad.left(pad.size() - 4) : pad;
        int emptyBodyClose = -1;
        // Expands an empty same-line body once the signature breaks.
        if ( ! commented
            && suffixStop >= 0
            && source->token(suffixStop) == LBRACE
            && source->match(suffixStop) == suffixStop + 1
            && source->symbolLine(suffixStop) == closeLine
            && source->symbolLine(suffixStop + 1) == closeLine
        ) {
            emptyBodyClose = suffixStop + 1;
        }
        FormatExpressionLayout layout(
            source,
            &conditions,
            0
        );
        QList<QByteArray > lines;
        bool fits = false;
        // Re-wraps already-split signatures or wraps
        // overflowing single-line ones.
        if (alreadyBroken) {
            if (keepSignatureAsIs) {
                // Preserves breaks after `(` when the first param
                // already sits below.
                if (line < source->symbolLine(items.first().first)) {
                    lines = layout.layoutDeclaration(
                        index,
                        prefix,
                        suffix,
                        true,
                        commented,
                        pad,
                        limit,
                        &fits
                    );
                } else {
                    // Compares aligned-under-paren layout against
                    // 8-space indent layout.
                    bool fitsUnder = false;
                    bool fitsBroken = false;
                    const QList<QByteArray > under = layout.layoutDeclaration(
                        index,
                        prefix,
                        suffix,
                        false,
                        false,
                        QByteArray(textWidth(prefix), ' '),
                        limit,
                        &fitsUnder
                    );
                    const QList<QByteArray > broken = layout.layoutDeclaration(
                        index,
                        prefix,
                        suffix,
                        true,
                        commented,
                        pad,
                        limit,
                        &fitsBroken
                    );
                    Q_UNUSED(fitsBroken);
                    // Keeps aligned-under padding for `keep-as-is` when it
                    // fits, else breaks after `(` so the parameters fit.
                    if ( ! commented) {
                        lines = fitsUnder ? under : broken;
                    } else {
                        lines = broken;
                    }
                }
            } else if (openStyle) {
                lines = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    true,
                    true,
                    pad,
                    limit,
                    &fits
                );
                if ( ! commented) {
                    setSuffixLine(&lines, suffix, closePad);
                }
            } else if (closeStyle) {
                if (conditions.argsOver(index, totalArgs)) {
                    lines = layout.layoutDeclaration(
                        index,
                        prefix,
                        suffix,
                        true,
                        true,
                        pad,
                        limit,
                        &fits
                    );
                    if ( ! commented) {
                        setSuffixLine(&lines, suffix, closePad);
                    }
                } else {
                    bool fitsUnder = false;
                    QList<QByteArray > under = layout.layoutDeclaration(
                        index,
                        prefix,
                        suffix,
                        false,
                        false,
                        QByteArray(textWidth(prefix), ' '),
                        limit,
                        &fitsUnder
                    );
                    if ( ! commented) {
                        closeAlignedSignatureLines(
                            &layout,
                            index,
                            prefix,
                            suffix,
                            pad,
                            limit,
                            &under
                        );
                    }
                    lines = under;
                }
            }
        } else {
            // Wraps a single-line signature per count threshold or head width.
            const QByteArray head = prefix
                + sourceText(
                    source,
                    items.first().first,
                    items.first().second)
                + (items.size() == 1 ? suffix : ",");
            // Forces break after `(` when `argsOver` threshold is exceeded.
            if (conditions.argsOver(index, totalArgs)) {
                lines = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    true,
                    true,
                    pad,
                    limit,
                    &fits
                );
                if ( ! commented && ! keepSignatureAsIs) {
                    setSuffixLine(&lines, suffix, closePad);
                }
            } else if (openStyle) {
                lines = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    true,
                    true,
                    pad,
                    limit,
                    &fits
                );
                if ( ! commented) {
                    setSuffixLine(&lines, suffix, closePad);
                }
            } else if (closeStyle) {
                bool fitsUnder = false;
                QList<QByteArray > under = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    false,
                    false,
                    QByteArray(textWidth(prefix), ' '),
                    limit,
                    &fitsUnder
                );
                if ( ! commented) {
                    closeAlignedSignatureLines(
                        &layout,
                        index,
                        prefix,
                        suffix,
                        pad,
                        limit,
                        &under
                    );
                }
                lines = under;
            } else if (textWidth(head) <= limit
                && ! commented
                && (keepSignatureAsIs
                    || ! conditions.holds(
                        QString(QLL("structure.wrapSignatureAt")),
                        fileConfig.wrapSignatureAt,
                        index,
                        FormatFileConfig::schema()
                            ->programFor(
                                QString(QLL("structure.wrapSignatureAt"))
                            )
                    )
                )
            ) {
                // Aligns parameters under `(` when `head` fits within `limit`;
                // `keep-as-is` does not add a break after the `(`.
                bool fitsUnder = false;
                const QList<QByteArray > under = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    false,
                    false,
                    QByteArray(textWidth(prefix), ' '),
                    limit,
                    &fitsUnder
                );
                // Breaks after `(` when the aligned layout does not fit.
                if (keepSignatureAsIs && ! linesFitLimit(under, limit)) {
                    lines = layout.layoutDeclaration(
                        index,
                        prefix,
                        suffix,
                        true,
                        commented,
                        pad,
                        limit,
                        &fits
                    );
                } else {
                    lines = under;
                }
            } else {
                // Breaks after `(` onto 8-space indented parameter lines.
                lines = layout.layoutDeclaration(
                    index,
                    prefix,
                    suffix,
                    true,
                    commented,
                    pad,
                    limit,
                    &fits
                );
            }
        }
        // Expands an empty body after a signature that breaks over lines.
        const bool expandedBody = emptyBodyClose >= 0 && lines.size() > 1;
        if (expandedBody) {
            const QByteArray baseIndent = source->indentOf(line);
            lines << baseIndent + "{" << baseIndent + "}";
        }
        // Post-processes split lines when parameters carry inline comments.
        if (commented) {
            lines = commentedSignatureLines(
                source,
                index,
                closing,
                lines,
                prefix,
                suffix,
                source->indentOf(line),
                limit
            );
        }
        const int to = expandedBody
            ? source->symbolEnd(emptyBodyClose)
            : suffixTo;
        const QByteArray newline = source->text().contains("\r\n")
            ? QByteArray("\r\n") : QByteArray("\n");
        const QByteArray wrapped = lines.join(newline);
        // Emits signature span rewrite when resulting text differs.
        if (wrapped != source->codeSlice(from, to)) {
            addSingleSpan(source, from, to, wrapped, out, true);
        }
        parameterSkipUntil = closing + 1;
    }
}

/*!
    Answers the width of the one-line form of the argument list that
    @a layout lays out from @a i to @a close, building it on the first ask
    of @a width and keeping it for the asks after that.
*/
static int listOneLineWidth(
        FormatExpressionLayout &layout,
        int i,
        int close,
        int *width)
{
    // Builds the list's one-line form on its first ask, then reuses its width.
    if (*width < 0) {
        *width = textWidth(layout.oneLine(i, close));
    }
    return *width;
}

/*!
    Wraps overflowing function call and braced initializer argument lists.
*/
bool collectWrapArgumentsPass(
        FormatDocument *source,
        bool allowPreBreak,
        SpanList *out,
        bool *hadPreBreak)
{
    const int symbolEnd = source->symbols().size();
    // Resets the caller's pre-break output flag at the start of each pass.
    if (hadPreBreak) {
        *hadPreBreak = false;
    }
    FormatScopeConditions conditions(source);
    bool any = false;
    // Evaluates `(` call openers and `{` init braces across `source`.
    for (int i = 1; i < symbolEnd; ++i) {
        // Skips tokens other than opening parentheses or braces.
        if (source->token(i) != LPAREN && source->token(i) != LBRACE) {
            continue;
        }
        const int close = source->match(i);
        const bool isCall = source->token(i) == LPAREN
            && isFunctionCallParen(source, i);
        const bool isBrace = source->token(i) == LBRACE
            && source->braceScope(i) == FormatDocument::InitScope;
        // Ignores empty delimiters and non-call, non-initializer delimiters.
        if (close <= i + 1 || ( ! isCall && ! isBrace)) {
            continue;
        }
        const bool commentedList = source->hasCommentBetween(
            source->symbols().at(i).from + 1,
            source->symbols().at(close).from
        );
        const int line = source->symbolLine(i);
        const int from = source->symbols().at(i).from;
        const FormatFileConfig & fileConfig = source->configAt(from);
        const int closeFrom = source->symbols().at(close).from;
        const int closeEnd = source->symbolEnd(close);

        bool isPlain = ! source->hasProtectedCommentBetween(
            from + 1,
            closeFrom
        )
            && ! source->spansDirective(from, closeEnd);
        // Validates `i..close` contains no top-level `;` or protected comments.
        for (int k = i + 1; k < close && isPlain; ++k) {
            const Token token = source->token(k);
            // Skips over matched nested brackets while checking plain status.
            if ((token == LPAREN
                    || token == LBRACK
                    || token == LBRACE
                )
                && source->match(k) > k
            ) {
                k = source->match(k);
                continue;
            }
            isPlain = token != SEMIC;
        }
        const QList<QPair<int, int > > arguments = splitArguments(
            source,
            i,
            close
        );
        const bool isSplit = source->symbolLine(i) != source->symbolLine(close);
        // Skips unplain spans and calls with zero parsed arguments.
        if ( ! isPlain || arguments.isEmpty()) {
            continue;
        }
        int indent = textWidth(source->indentOf(line));
        const int headKeyword = controlKeywordFor(source, i);
        const bool isHeadLine = headKeyword >= 0
            && source->symbolLine(headKeyword) == line;
        const int headClose = headKeyword >= 0 ? source->match(headKeyword + 1)
                                               : -1;
        const int headOffset = headKeyword >= 0
            ? source->symbols().at(headKeyword).from : from;
        const bool hugsHead = isCall
            && isHeadLine
            && (source->token(headKeyword) == IF
                || source->token(headKeyword) == WHILE
            )
            && close + 1 == headClose
            && ! source->hasProtectedCommentBetween(
                closeEnd,
                source->symbols().at(headClose).from
            )
            && compactAlwaysAt(source, headOffset);
        // Adds condition-operand continuation pad inside `if`/`while` heads.
        if (isHeadLine && ! hugsHead) {
            indent += 4;
        }
        const int previousOperator = precedingChainOperator(
            source,
            close + 1,
            false
        );
        const bool inlineOperator = previousOperator >= 0
            && source->token(previousOperator) != QUESTION
            && source->firstSymbolOfLine(source->symbolLine(previousOperator))
                != previousOperator;
        const int extraPad = inlineOperator
            ? operatorPaddingFor(source, &conditions, previousOperator) : 0;
        FormatExpressionLayout layout(
            source,
            &conditions,
            indent
        );
        layout.setKeepsCommentedLines(commentedList);
        const int column = source->columnAt(from);
        // Measures the list's one-line form, and its width, only when a check
        // below asks for them; most lists fit and need neither.
        int listWidth = -1;
        const bool endsInChain = layout.hasChain(
            arguments.last().first,
            arguments.last().second
        );
        const int closeLine = source->symbolLine(close);
        const int lastArgEnd = source->symbolEnd(arguments.last().second);
        const int lastArgLine = source->symbolEndLine(arguments.last().second);
        const Token afterClose = source->token(close + 1);
        const bool keepInlineCloser = isCall
            && afterClose != DOT
            && afterClose != ARROW
            && ! source->hasCommentBetween(lastArgEnd, closeFrom);
        const bool orphanedClose = keepInlineCloser
            && closeLine > lastArgLine
            && (lastArgLine == line
                || isCallInConditionChain(source, i)
            )
            && compactAlwaysAt(source, from);
        const bool hasMultipleOrChain = arguments.size() >= 2 || endsInChain;
        const bool argumentsBelow = source->symbolLine(arguments.first().first)
            > line;
        // ```
        // // Before:
        // QSharedPointer<const T >(new C(...))
        // // After:
        // QSharedPointer<const T >(
        //     new C(...))
        // ```
        // Wraps single-argument wrapper calls when inner head exceeds max.
        bool wrapsOverflowingSingleArg = false;
        bool wrapsTernarySingleArg = false;
        // Checks single-argument calls whose argument still starts on `line`.
        if (isCall
            && ! argumentsBelow
            && arguments.size() == 1
            && ! endsInChain
        ) {
            const QPair<int, int > & singleArg = arguments.first();
            int question = -1;
            int colon = -1;
            wrapsTernarySingleArg = afterClose != DOT
                && afterClose != ARROW
                && findTernary(
                    source,
                    singleArg.first,
                    singleArg.second,
                    &question,
                    &colon
                );
            int headEnd = -1;
            // Finds the inner `(` or `{` head token inside `singleArg`.
            for (int k = singleArg.first; k <= singleArg.second; ++k) {
                const Token token = source->token(k);
                // Stops at the first matched opener closing `singleArg`'s head.
                if ((token == LPAREN
                        || token == LBRACE
                    )
                    && source->match(k) > k
                ) {
                    headEnd = k;
                    break;
                }
            }
            // Wraps overflowing wrapper calls (`oneLine > wrapMax`) whose inner
            // call head itself already reaches `wrapBegin` (`wrapColumn`).
            wrapsOverflowingSingleArg = headEnd >= 0
                && column + listOneLineWidth(layout, i, close, &listWidth)
                    + closingTrailingWidth(source, close)
                        > wrapMaxAt(source, from)
                && column
                    + 1
                    + textWidth(
                        layout.oneLine(singleArg.first, headEnd)
                    )
                        >= wrapColumn(source, from)
                && reachesWrapArgsAt(source, &conditions, i);
        }
        // The ternary `wrapMax` exception applies to every list inside it.
        const int listLimit = insideTernaryBranch(source, i)
            ? wrapMaxAt(source, from) : wrapColumn(source, from);
        bool lineOverflowsMax = false;
        // Checks whether any existing line of an already-split list overflows.
        for (int l = line; isSplit && l <= closeLine && ! lineOverflowsMax; ++l) {
            lineOverflowsMax = textWidth(source->codeLineText(l))
                > wrapMaxAt(source, source->lineStart(l));
        }
        const bool exceedsMax = arguments.size() >= 2
            && ! endsInChain
            && (isSplit
                ? lineOverflowsMax
                : column + listOneLineWidth(layout, i, close, &listWidth)
                    + closingTrailingWidth(source, close)
                        > listLimit);
        bool mayBreak = false;
        if (hasMultipleOrChain
            || wrapsOverflowingSingleArg
            || wrapsTernarySingleArg
        ) {
            if (conditions.argsOverIsRule(i)) {
                mayBreak = wrapsOverflowingSingleArg
                    || wrapsTernarySingleArg
                    || (hasMultipleOrChain
                        && conditions.argsOver(i, arguments.size())
                    );
            } else {
                mayBreak = isBrace
                    || wrapsTernarySingleArg
                    || (endsInChain
                        && ( ! isSplit
                            || argumentsBelow
                            || lineOverflowsMax
                        )
                    )
                    || exceedsMax
                    || (hasMultipleOrChain
                        && conditions.argsOver(i, arguments.size())
                    )
                    || reachesWrapArgsAt(source, &conditions, i);
            }
        }
        const bool breaksByTernary = wrapsTernarySingleArg
            && isSplit
            && ! codeTargetAnyAt(source, from)
            ? lineOverflowsMax
            : column + listOneLineWidth(layout, i, close, &listWidth)
                + closingTrailingWidth(source, close)
                    > listLimit;
        const bool needsBreak = mayBreak && breaksByTernary;
        const bool isMisplaced = mayBreak
            && hasMisplacedLines(source, i, close, indent, extraPad);
        // Leaves fitting lists untouched or only joins an orphaned `)`.
        if ( ! needsBreak && ! isMisplaced) {
            // Pulls an orphaned call `)` back onto the last argument line.
            if (orphanedClose) {
                const SpanList before = *out;
                addSingleSpan(
                    source,
                    lastArgEnd,
                    closeFrom,
                    QByteArray(),
                    out,
                    true
                );
                // Marks pass progress when joining the closer emits a rewrite.
                if (out->size() > before.size()) {
                    any = true;
                }
            }
            continue;
        }
        const int keptJoinCount = keepsUserLines(
            source,
            i,
            close,
            arguments,
            &conditions,
            fileConfig
        );
        const bool keepsLines = keptJoinCount < 0;
        // Keeps user-broken calls already aligned beneath their first argument.
        if (keepsLines
            && headKeyword < 0
            && isAlignedUnderFirst(source, i, close, arguments)
            && ! reachesWrapArgsAt(source, &conditions, i)
        ) {
            continue;
        }

        // Inserts an outer break before inline lambdas or logical calls first.
        if (allowPreBreak) {
            const int body = needsBreak ? inlineFunctionBody(source, i) : -1;
            // Breaks right before an inline function body brace if it exists.
            if (body >= 0) {
                const int gapStart = source->symbolEnd(body - 1);
                const QByteArray padIndent = source->indentOf(line);
                const SpanList before = *out;
                addSingleSpan(
                    source,
                    gapStart,
                    source->symbols().at(body).from,
                    "\n" + padIndent,
                    out,
                    true
                );
                // Signals pass 0 re-parse once a pre-break rewrite is queued.
                if (out->size() > before.size()) {
                    any = true;
                    // Records pre-break activity for caller diagnostics if set.
                    if (hadPreBreak) {
                        *hadPreBreak = true;
                    }
                    continue;
                }
            }
            QByteArray logicalIndent;
            int logicalOperator = -1;
            // Breaks at a preceding `&&`/`||` so the call drops
            // onto its own line.
            if (isCall && needsBreak) {
                logicalOperator = logicalBreakBeforeCall(
                    source,
                    i,
                    &logicalIndent
                );
            }
            if (logicalOperator >= 0) {
                const int gapStart = source->symbolEnd(
                    logicalOperator - 1
                );
                const SpanList before = *out;
                addSingleSpan(
                    source,
                    gapStart,
                    source->symbols().at(logicalOperator).from,
                    "\n" + logicalIndent,
                    out,
                    true
                );
                // Re-parses in pass 1 once the call drops below the operator.
                if (out->size() > before.size()) {
                    any = true;
                    // Sets caller pre-break indicator when provided.
                    if (hadPreBreak) {
                        *hadPreBreak = true;
                    }
                    continue;
                }
            }
        }

        const QByteArray text = layout.layoutList(
            i,
            i,
            close,
            column,
            keepsLines,
            qMax(0, keptJoinCount),
            extraPad
        );
        const int length = (hugsHead ? source->symbols().at(headClose).from
                                     : closeEnd)
            - from;
        // Emits the laid-out argument span whenever output text differs.
        if (source->codeSlice(from, from + length) != text) {
            const SpanList before = *out;
            addSingleSpan(source, from, from + length, text, out, true);
            // Marks pass progress and requests agent regrouping if ungrouped.
            if (out->size() > before.size()) {
                any = true;
                // Notifies agent callers when `layout` fell
                // back to one-per-line.
                if (layout.brokeUngrouped()) {
                    const int wrapMax = wrapMaxAt(source, from);
                    source->request(
                        from,
                        "args-wrap",
                        QString(QLL("the tool put each argument on a line of its own; "
                            "put the arguments that belong together on one "
                            "line, each line within %1 columns")).arg(wrapMax),
                        closeLine - line + 1,
                        wrapMax
                    );
                }
            }
        }
    }
    return any;
}
