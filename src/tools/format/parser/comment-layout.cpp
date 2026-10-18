// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./comment-layout.h"

#include "../format-document.h"
#include "../lexer/format-lexer.h"

#include <QtCore/QMap>
#include <QtCore/QVector>

namespace {

/*!
    Collects unprotected comments completely contained in `[offset, offset+length)`.
*/
QList<FormatComment > unprotectedCommentsInRange(
        const FormatDocument *document,
        int offset,
        int length)
{
    QList<FormatComment > comments;
    const int end = offset + length;
    // Scans comments intersecting `[offset, end)` excluding protected blocks.
    const int documentCount = document->comments().size();
    for (int i = document->commentAfter(offset); i < documentCount && document->comments().at(i).offset < end; ++i) {
        const FormatComment & comment = document->comments().at(i);
        // Keeps fully enclosed unprotected comments within the replaced slice.
        if (comment.offset + comment.length <= end
            && ! document->isProtectedComment(i)
        ) {
            comments.append(comment);
        }
    }
    return comments;
}

/*!
    Returns true when `text[from..to)` contains only spaces or tabs.
*/
bool isHorizontalGap(
        const QByteArray & text,
        int from,
        int to)
{
    // Checks every byte between adjacent comments for horizontal whitespace.
    for (int i = from; i < to; ++i) {
        const char c = text.at(i);
        // Rejects newlines or code bytes separating same-line comments.
        if (c != ' ' && c != '\t') {
            return false;
        }
    }
    return true;
}

/*!
    Returns true when `text[from..to)` only has spaces or opening brackets.
*/
bool isTieBreakerGap(
        const QByteArray & text,
        int from,
        int to)
{
    // Walks backward-anchoring tie gap between inline comment and next token.
    for (int i = from; i < to; ++i) {
        const char c = text.at(i);
        // Rejects non-whitespace, non-opener characters inside the tie gap.
        if (c != ' '
            && c != '\t'
            && c != '\r'
            && c != '\n'
            && c != '('
            && c != '['
            && c != '{'
        ) {
            return false;
        }
    }
    return true;
}

/*!
    Counts leading spaces and tabs at the line holding `offset`.
*/
int lineIndentLength(
        const QByteArray & text,
        int offset)
{
    int start = text.lastIndexOf('\n', offset > 0 ? offset - 1 : 0);
    start = start < 0 ? 0 : start + 1;
    int width = 0;
    // Advances across leading whitespace bytes from `start`.
    const int textCount = text.size();
    while (start + width < textCount
        && (text.at(start + width) == ' '
            || text.at(start + width) == '\t'
        )
    ) {
        ++width;
    }
    return width;
}

/*!
    Extracts the leading indentation bytes of the line holding `offset`.
*/
QByteArray indentAtOffset(
        const QByteArray & text,
        int offset)
{
    int start = text.lastIndexOf('\n', offset > 0 ? offset - 1 : 0);
    start = start < 0 ? 0 : start + 1;
    return text.mid(start, lineIndentLength(text, offset));
}

/*!
    Computes the 1-based line number of byte `offset` in `text`.
*/
int lineNumberAtOffset(
        const QByteArray & text,
        int offset)
{
    int line = 1;
    const int limit = qMin(offset, text.size());
    // Counts newline bytes preceding `limit`.
    for (int i = 0; i < limit; ++i) {
        // Advances line counter at each LF newline byte.
        if (text.at(i) == '\n') {
            ++line;
        }
    }
    return line;
}

/*!
    Lexes `text`, returning non-comment tokens and optionally
    collecting comments.
*/
Symbols tokenizeCode(
        const QByteArray & text,
        QList<FormatComment > *comments = Q_NULLPTR)
{
    const Symbols all = qMove(FormatLexer::tokenize(
        text,
        FormatLexer::Options(true)
    ));
    Symbols code;
    code.reserve(all.size());
    // Separates code symbols from whitespace and extracted comment spans.
    const int allCount = all.size();
    for (int i = 0; i < allCount; ++i) {
        const Symbol & symbol = all.at(i);
        // Skips zero-width, whitespace, and newline tokens.
        if (symbol.len <= 0
            || symbol.token == WHITESPACE
            || symbol.token == PP_WHITESPACE
            || symbol.token == NOTOKEN
            || symbol.token == PP_NEWLINE
            || symbol.token == NEWLINE
        ) {
            continue;
        }
        // Records `//` and `/* */` comments if caller requested `comments`.
        if (symbol.token == CPP_COMMENT || symbol.token == C_COMMENT) {
            // Appends discovered comment span metadata to `comments`.
            if (comments) {
                FormatComment entry;
                entry.offset = symbol.from;
                entry.length = symbol.len;
                comments->append(entry);
            }
            continue;
        }
        code.append(symbol);
    }
    return code;
}

} // namespace

/*!
    Attaches each unprotected comment in [@a offset, @a offset + @a length)
    to its anchor token among the @a tokenCount tokens starting at
    @a firstToken of @a document as leading or trailing, matching line and
    inline tie-break placement.
*/
QList<AttachedComment > attachComments(
        const FormatDocument *document,
        int offset,
        int length,
        int firstToken,
        int tokenCount)
{
    const QList<FormatComment > comments = unprotectedCommentsInRange(
        document,
        offset,
        length
    );
    QList<AttachedComment > attached;
    // Returns empty attachment list when no unprotected comments exist inside.
    if (comments.isEmpty()) {
        return attached;
    }

    const QByteArray & source = document->text();
    const int end = offset + length;
    const int symbolCount = document->symbols().size();
    QVector<int > precedingTokens(
        comments.size(),
        -1
    );
    QVector<int > followingTokens(
        comments.size(),
        symbolCount
    );
    QVector<AttachedComment::Placement > placements(
        comments.size(),
        AttachedComment::Inline
    );

    // Records the nearest preceding and following code token per comment.
    const int commentsCount = comments.size();
    for (int i = 0; i < commentsCount; ++i) {
        const FormatComment & entry = comments.at(i);
        precedingTokens[i] = document->symbolAfter(entry.offset) - 1;
        followingTokens[i] = document->symbolAfter(
            entry.offset + entry.length
        );
    }

    // Classifies each comment as `OwnLine`, `EndOfLine`, or Inline placement.
    for (int i = 0; i < commentsCount; ++i) {
        const int preceding = precedingTokens.at(i);
        const int following = followingTokens.at(i);

        // Groups earlier comments on the same line when checking
        // own-line placement.
        int start = comments.at(i).offset;
        // Walks left across adjacent comments separated only by spaces.
        for (int k = i - 1; k >= 0; --k) {
            // Stops extending leftward once a token or newline intervenes.
            if (precedingTokens.at(k) != preceding
                || ! isHorizontalGap(
                    source,
                    comments.at(k).offset + comments.at(k).length,
                    start
                )
            ) {
                break;
            }
            start = comments.at(k).offset;
        }
        // Groups later comments on the same line when checking
        // end-of-line placement.
        int tail = comments.at(i).offset + comments.at(i).length;
        // Walks right across adjacent comments separated only by spaces.
        for (int k = i + 1; k < commentsCount; ++k) {
            // Stops extending rightward once a token or newline intervenes.
            if (followingTokens.at(k) != following
                || ! isHorizontalGap(source, tail, comments.at(k).offset)
            ) {
                break;
            }
            tail = comments.at(k).offset + comments.at(k).length;
        }
        const bool hasLeadingBreak = preceding < 0
            || document->symbolEndLine(preceding) < document->lineOf(start);
        const bool endOfLine = following >= symbolCount
            || document->symbolLine(following) > document->lineOf(
                tail - 1
            );
        // Picks `OwnLine`, `EndOfLine`, or Inline based on
        // adjacent line breaks.
        if (hasLeadingBreak && endOfLine) {
            placements[i] = AttachedComment::OwnLine;
        } else if (endOfLine) {
            // Attaches comments ending a code line as `EndOfLine` trailing.
            placements[i] = AttachedComment::EndOfLine;
        } else {
            // Keeps comments followed by code on the same line as Inline.
            placements[i] = AttachedComment::Inline;
        }
    }

    // Binds each classified comment to a span-local leading or trailing token.
    for (int i = 0; i < commentsCount; ++i) {
        AttachedComment entry;
        entry.comment = comments.at(i);
        entry.placement = placements.at(i);
        const int precedingGlobal = precedingTokens.at(i);
        const int followingGlobal = followingTokens.at(i);
        const int precedingInSpan = precedingGlobal >= firstToken
            ? precedingGlobal - firstToken : -1;
        const int followingInSpan =
            followingGlobal < firstToken + tokenCount
            ? followingGlobal - firstToken : tokenCount;

        // Attaches `OwnLine` comments to the following token or fallback tail.
        if (entry.placement == AttachedComment::OwnLine) {
            // Anchors `OwnLine` comment to its following token when in span.
            if (followingInSpan < tokenCount) {
                entry.role = AttachedComment::Leading;
                entry.anchorToken = followingInSpan;
            } else if (precedingInSpan >= 0) {
                // Falls back to trailing anchor after last preceding token.
                entry.role = AttachedComment::Trailing;
                entry.anchorToken = precedingInSpan;
            } else {
                // Anchors orphan comment at the start of an empty span.
                entry.role = AttachedComment::Leading;
                entry.anchorToken = 0;
            }
            attached.append(entry);
            continue;
        }
        // Attaches `EndOfLine` comments to the preceding
        // token on the same line.
        if (entry.placement == AttachedComment::EndOfLine) {
            // Prefers trailing anchor after the preceding token on that line.
            if (precedingInSpan >= 0) {
                entry.role = AttachedComment::Trailing;
                entry.anchorToken = precedingInSpan;
            } else if (followingInSpan < tokenCount) {
                // Attaches leading to following token when no preceding sits.
                entry.role = AttachedComment::Leading;
                entry.anchorToken = followingInSpan;
            } else {
                // Defaults `EndOfLine` placement to trailing token index zero.
                entry.role = AttachedComment::Trailing;
                entry.anchorToken = 0;
            }
            attached.append(entry);
            continue;
        }

        // Resolves inline comments between tokens on one line in
        // contiguous groups.
        int groupEnd = i + 1;
        // Collects contiguous Inline comments sharing the exact same gap.
        while (groupEnd < commentsCount
            && placements.at(groupEnd) == AttachedComment::Inline
            && precedingTokens.at(groupEnd) == precedingGlobal
            && followingTokens.at(groupEnd) == followingGlobal
        ) {
            ++groupEnd;
        }
        int firstLeading = groupEnd;
        int gapEnd = followingGlobal < symbolCount
            ? document->symbols().at(followingGlobal).from : end;
        const bool afterStatement = precedingGlobal >= 0
            && (document->token(precedingGlobal) == SEMIC
                || document->token(precedingGlobal) == RBRACE
            );
        const bool beforeBrace = followingGlobal < symbolCount
            && document->token(followingGlobal) == LBRACE;
        const bool lineHead = precedingGlobal < 0
            || document->symbolEndLine(precedingGlobal)
                    < document->lineOf(comments.at(i).offset);
        // Splits inline comment group between trailing-left and leading-right.
        if (lineHead) {
            firstLeading = i;
        } else if ( ! afterStatement && ! beforeBrace) {
            // Pulls inline comments hugging next token via tie-breaker gap.
            for (int k = groupEnd; k > i; --k) {
                const FormatComment & item = comments.at(k - 1);
                // Shifts tie boundary leftward across tight tie-breaker gaps.
                if (isTieBreakerGap(
                    source,
                    item.offset + item.length,
                    gapEnd
                )) {
                    gapEnd = item.offset;
                    firstLeading = k - 1;
                } else {
                    // Stops shifting once a non-tie gap separates items.
                    break;
                }
            }
        }
        // Emits `AttachedComment` records for every item in `i..groupEnd`.
        for (int k = i; k < groupEnd; ++k) {
            AttachedComment item;
            item.comment = comments.at(k);
            item.placement = AttachedComment::Inline;
            // Assigns trailing or leading role around `firstLeading`.
            if (k < firstLeading) {
                item.role = AttachedComment::Trailing;
                item.anchorToken = precedingInSpan >= 0 ? precedingInSpan : 0;
            } else {
                // Anchors comment as leading before the following token.
                item.role = AttachedComment::Leading;
                item.anchorToken = followingInSpan < tokenCount
                    ? followingInSpan : tokenCount;
            }
            attached.append(item);
        }
        i = groupEnd - 1;
    }
    return attached;
}

/*!
    Re-emits the unprotected comments inside [@a offset, @a offset + @a length)
    of @a document at their matching token boundaries inside @a requested,
    without copying or re-tokenizing the document.
*/
// ```
// // Preserves inner `// keep` or `/* tag */` comments across span rewrites:
// // Before:
// call(a, /* tag */ b);
// // After:
// call(a,
//      /* tag */ b);
// ```
QByteArray restoreCommentsInReplacement(
        const FormatDocument *document,
        int offset,
        int length,
        const QByteArray & requested)
{
    const QList<FormatComment > comments = unprotectedCommentsInRange(
        document,
        offset,
        length
    );
    // Returns `requested` unchanged when no comments lie in the old span.
    if (comments.isEmpty()) {
        return requested;
    }

    const QByteArray & original = document->text();
    QByteArray text = requested;
    QList<FormatComment > embeddedComments;
    Symbols after = tokenizeCode(text, &embeddedComments);
    // Strips comments already embedded verbatim in `requested` before matching.
    if ( ! embeddedComments.isEmpty()) {
        QList<FormatComment > unmatched = comments;
        bool stripped = false;
        // Walks reverse so removals do not invalidate earlier
        // offsets in `text`.
        const int embeddedCommentsCount = embeddedComments.size();
        for (int i = embeddedCommentsCount - 1; i >= 0; --i) {
            const FormatComment & candidate = embeddedComments.at(i);
            // Removes `candidate` if it matches one of the original comments.
            for (int orig = unmatched.size() - 1; orig >= 0; --orig) {
                const FormatComment & comment = unmatched.at(orig);
                // Strips identical embedded comment text from `text`.
                if (requested.mid(candidate.offset, candidate.length)
                        == original.mid(comment.offset, comment.length)
                ) {
                    text.remove(candidate.offset, candidate.length);
                    unmatched.removeAt(orig);
                    stripped = true;
                    break;
                }
            }
        }
        // Re-tokenizes `text` once embedded duplicates have been stripped.
        if (stripped) {
            after = tokenizeCode(text);
        }
    }

    const int rangeEnd = offset + length;
    const int firstBefore = document->symbolAfter(offset);
    int lastBefore = document->symbolAfter(rangeEnd);
    // Excludes tokens whose end extends beyond `rangeEnd`.
    while (lastBefore > firstBefore
        && document->symbolEnd(lastBefore - 1) > rangeEnd
    ) {
        --lastBefore;
    }
    const int beforeCount = lastBefore - firstBefore;
    const int afterCount = after.size();

    const QList<AttachedComment > attached = attachComments(
        document,
        offset,
        length,
        firstBefore,
        beforeCount
    );

    QVector<int > destinations(
        beforeCount,
        -1
    );
    // Aligns pre-rewrite and post-rewrite token streams using trim + LCS.
    if (beforeCount > 0 && afterCount > 0) {
        QVector<QByteArray > beforeTokens;
        QVector<QByteArray > afterTokens;
        beforeTokens.reserve(beforeCount);
        afterTokens.reserve(afterCount);
        // Extracts lexemes from the original replaced document span.
        for (int i = 0; i < beforeCount; ++i) {
            beforeTokens.append(document->lexem(firstBefore + i));
        }
        // Extracts lexemes from the cleaned replacement token stream.
        for (int i = 0; i < afterCount; ++i) {
            const Symbol & symbol = after.at(i);
            afterTokens.append(text.mid(symbol.from, symbol.len));
        }

        int prefix = 0;
        // Maps identical leading tokens directly 1-to-1 across both streams.
        while (prefix < beforeCount
            && prefix < afterCount
            && beforeTokens.at(prefix) == afterTokens.at(prefix)
        ) {
            destinations[prefix] = prefix;
            ++prefix;
        }
        int beforeEnd = beforeCount;
        int afterEnd = afterCount;
        // Maps identical trailing tokens directly 1-to-1 backward from ends.
        while (beforeEnd > prefix
            && afterEnd > prefix
            && beforeTokens.at(beforeEnd - 1)
                == afterTokens.at(afterEnd - 1)
        ) {
            destinations[--beforeEnd] = --afterEnd;
        }
        const int midBefore = beforeEnd - prefix;
        const int midAfter = afterEnd - prefix;
        // Runs DP longest-common-subsequence matching across changed middle.
        if (midBefore > 0 && midAfter > 0) {
            QVector<QVector<int > > shared(
                midBefore + 1,
                QVector<int >(midAfter + 1, 0)
            );
            // Builds LCS length table backward across `midBefore x midAfter`.
            for (int b = midBefore - 1; b >= 0; --b) {
                // Computes suffix match length for row `b`, column `a`.
                for (int a = midAfter - 1; a >= 0; --a) {
                    shared[b][a] = beforeTokens.at(prefix + b)
                            == afterTokens.at(prefix + a)
                        ? shared.at(b + 1).at(a + 1) + 1
                        : qMax(shared.at(b + 1).at(a), shared.at(b).at(a + 1));
                }
            }
            int b = 0;
            int a = 0;
            // Reconstructs matched token index pairs from the LCS DP table.
            while (b < midBefore && a < midAfter) {
                // Maps equal tokens and advances otherwise
                // along higher LCS path.
                if (beforeTokens.at(prefix + b) == afterTokens.at(
                    prefix + a
                )) {
                    destinations[prefix + b++] = prefix + a++;
                } else if (shared.at(b + 1).at(a) >= shared.at(b).at(
                    a + 1
                )) {
                    // Skips unmatched original token when
                    // `b + 1` keeps higher LCS.
                    ++b;
                } else {
                    // Skips inserted replacement token when `a + 1` keeps LCS.
                    ++a;
                }
            }
        }
    }

    QMap<int, QList<AttachedComment > > gaps;
    // Maps each attached comment onto its target token gap in `after`.
    const int attachedCount = attached.size();
    for (int i = 0; i < attachedCount; ++i) {
        const AttachedComment & item = attached.at(i);
        int gap = afterCount;
        // Routes empty spans, trailing anchors, or next surviving token gaps.
        if (beforeCount == 0) {
            gap = (item.role == AttachedComment::Trailing) ? 0 : afterCount;
        } else if (item.role == AttachedComment::Trailing
            && item.anchorToken >= 0
            && destinations.at(item.anchorToken) >= 0
        ) {
            // Places trailing comment directly after its mapped anchor token.
            gap = destinations.at(item.anchorToken) + 1;
        } else {
            // Scans forward for the first surviving destination token index.
            const int startToken = qBound(
                0,
                item.anchorToken,
                beforeCount
            );
            // Finds earliest mapped token index from `startToken` onward.
            for (int token = startToken; token < beforeCount; ++token) {
                // Stops at the first surviving token after `startToken`.
                if (destinations.at(token) >= 0) {
                    gap = destinations.at(token);
                    break;
                }
            }
        }
        gaps[gap].append(item);
    }

    QByteArray restored = text;
    QMap<int, QList<AttachedComment > >::const_iterator gap = gaps.constEnd();
    // Splices restored comment blocks reverse by gap offset so offsets hold.
    while (gap != gaps.constBegin()) {
        --gap;
        const int beforeEnd = gap.key() > 0
            ? after.at(gap.key() - 1).from + after.at(gap.key() - 1).len : 0;
        const int afterStart = gap.key() < afterCount ? after.at(gap.key()).from
                                                      : text.size();
        const QByteArray whitespace = text.mid(
            beforeEnd,
            afterStart - beforeEnd
        );
        const int newline = whitespace.lastIndexOf('\n');
        QByteArray padding = newline >= 0 ? whitespace.mid(newline + 1)
                                          : indentAtOffset(text, afterStart);
        // Uses document indent on line 1 when no newline sits in `whitespace`.
        if (lineNumberAtOffset(text, afterStart) == 1 && newline < 0) {
            padding = document->indentOf(document->lineOf(offset));
        }
        const int outside = document->symbolAfter(rangeEnd);
        const bool tokenAtEnd = gap.key() == afterCount
            && outside < document->symbols().size()
            && document->symbols().at(outside).from == rangeEnd;
        // Inherits following outside token indentation when flush at span end.
        if (tokenAtEnd && newline < 0) {
            padding = document->indentOf(document->symbolLine(outside));
        }

        QByteArray replacement;
        const QList<AttachedComment > & entries = gap.value();
        // Formats every comment queued in the current destination token gap.
        const int entriesCount = entries.size();
        for (int index = 0; index < entriesCount; ++index) {
            const AttachedComment & attachedEntry = entries.at(index);
            const FormatComment & comment = attachedEntry.comment;
            QByteArray body = original.mid(comment.offset, comment.length);
            const int commentEnd = comment.offset + comment.length;
            const bool followingContent = gap.key() < afterCount
                || index + 1 < entries.size();
            const QByteArray trailing = original.mid(
                commentEnd,
                rangeEnd - commentEnd
            );
            const bool atRangeEnd = ! followingContent
                && ! trailing.contains('\n')
                && trailing.trimmed().isEmpty();
            const bool newlineOutside = atRangeEnd
                && rangeEnd < original.size()
                && (original.at(rangeEnd) == '\n'
                    || (rangeEnd + 1 < original.size()
                        && original.at(rangeEnd) == '\r'
                        && original.at(rangeEnd + 1) == '\n'
                    )
                );
            const bool eofOutside = atRangeEnd && rangeEnd == original.size();
            // Strips trailing `\r` captured inside CRLF line-comment spans.
            if (comment.isLine()
                && body.endsWith('\r')
                && ! newlineOutside
                && commentEnd < original.size()
                && original.at(commentEnd) == '\n'
            ) {
                body.chop(1);
            }
            const int lineEnd = document->lineEnd(
                document->lineOf(comment.offset + comment.length - 1)
            );
            const int newlineOffset = lineEnd < original.size()
                ? lineEnd : original.lastIndexOf('\n', comment.offset - 1);
            const bool crlf = newlineOffset > 0
                && original.at(newlineOffset - 1) == '\r';
            const QByteArray lineBreak = crlf
                && ! (comment.isLine() && body.endsWith('\r'))
                ? "\r\n" : "\n";

            const bool ownLine = attachedEntry.placement
                    == AttachedComment::OwnLine;
            const bool leadsInline = attachedEntry.placement
                    == AttachedComment::Inline
                && attachedEntry.role == AttachedComment::Leading;
            // Preserves whitespace or tight open paren before inline leading.
            if (leadsInline && replacement.isEmpty()) {
                const bool nextToOpen = comment.offset > 0
                    && original.at(comment.offset - 1) == '('
                    && gap.key() > 0
                    && after.at(gap.key() - 1).token == LPAREN;
                replacement = newline >= 0 ? whitespace : nextToOpen
                    ? QByteArray() : QByteArray(" ");
            }
            // Emits `OwnLine` padding or trailing inline space before `body`.
            if (ownLine) {
                // Sets opening indentation or line break before `ownLine` text.
                if (replacement.isEmpty()) {
                    // Keeps gap whitespace, inline start, or fresh newline pad.
                    if (newline >= 0) {
                        replacement = whitespace.left(newline + 1) + padding;
                    } else if (beforeEnd == 0
                        && gap.key() == 0
                        && document->lineOf(offset)
                            == document->lineOf(comment.offset)
                    ) {
                        // Computes relative padding when starting mid-line.
                        const int existing = offset
                            - document->lineStart(document->lineOf(offset));
                        replacement = padding.mid(
                            qMin(existing, padding.size())
                        );
                    } else {
                        // Starts a fresh line using resolved padding.
                        replacement = lineBreak + padding;
                    }
                } else if ( ! replacement.endsWith(padding)
                    || ! replacement.contains('\n')
                ) {
                    // Separates consecutive comments onto padded new lines.
                    replacement += lineBreak + padding;
                }
            } else if ( ! leadsInline
                && (replacement.isEmpty()
                    || ! replacement.endsWith(' ')
                )
            ) {
                // Ensures a single separating space before inline or EOL text.
                replacement += ' ';
            }
            replacement += body;
            // Preserves trailing `\r` ahead of an outside CRLF newline.
            if (newlineOutside
                && trailing.endsWith('\r')
                && ! body.endsWith('\r')
            ) {
                replacement += '\r';
            }
            const bool needsNewline = followingContent
                || newline >= 0
                || (lineEnd < original.size()
                    && original.at(lineEnd) == '\n'
                );
            // Terminates line or `OwnLine` comments or pads inline block text.
            if ((comment.isLine()
                    || ownLine
                )
                && needsNewline
                && ! newlineOutside
            ) {
                replacement += lineBreak;
                // Restores next-line indentation ahead of following tokens.
                if (followingContent || tokenAtEnd) {
                    replacement += padding;
                }
            } else if ( ! comment.isLine()
                && ! ownLine
                && ! newlineOutside
                && ! eofOutside
            ) {
                // Restores original whitespace or single
                // space after block text.
                if (attachedEntry.role == AttachedComment::Trailing
                    && newline >= 0
                    && followingContent
                ) {
                    replacement += whitespace;
                } else {
                    // Separates inline block comment from the following token.
                    replacement += ' ';
                }
            }
        }
        // Restores single-line leading space and whitespace on wrapped lines.
        if (newline >= 0 && ! replacement.contains('\n')) {
            replacement = replacement.trimmed();
            replacement.prepend(' ');
            replacement += whitespace;
        } else if (newline < 0
            && gap.key() < afterCount
            && ! replacement.contains('\n')
            && (after.at(gap.key()).token == COMMA
                || after.at(gap.key()).token == RPAREN
                || after.at(gap.key()).token == SEMIC
                || after.at(gap.key()).token == RANGLE
                || after.at(gap.key()).token == GTGT
            )
        ) {
            // Strips trailing spaces ahead of punctuation like `,`, `)`, `;`.
            while (replacement.endsWith(' ')) {
                replacement.chop(1);
            }
        }
        restored.replace(beforeEnd, afterStart - beforeEnd, replacement);
    }
    return restored;
}
