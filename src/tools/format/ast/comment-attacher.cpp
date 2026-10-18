// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./comment-attacher.h"

namespace {

enum CommentLinePosition {
    OwnLine = 0,
    EndOfLine,
    InlineRemaining
};

bool hasNewlineBeforeOnLine(
        const QByteArray & source,
        int offset)
{
    int i = qMin(offset, source.size()) - 1;
    // Walks backward past spaces and tabs looking for a preceding line break.
    while (i >= 0) {
        const char ch = source.at(i);
        // Confirms the comment started on its own line once a break is hit.
        if (ch == '\n' || ch == '\r') {
            return true;
        }
        // Returns false as soon as non-whitespace code precedes the comment.
        if (ch != ' ' && ch != '\t') {
            return false;
        }
        --i;
    }
    return true;
}

bool hasNewlineAfterOnLine(
        const QByteArray & source,
        int endOffset)
{
    int i = qMax(0, endOffset);
    // Walks forward past horizontal whitespace checking for an EOL break.
    const int sourceCount = source.size();
    while (i < sourceCount) {
        const char ch = source.at(i);
        // Confirms nothing follows the comment on this line past `\r` or `\n`.
        if (ch == '\n' || ch == '\r') {
            return true;
        }
        // Rejects end-of-line classification when trailing code follows.
        if (ch != ' ' && ch != '\t') {
            return false;
        }
        ++i;
    }
    return true;
}

bool onlyTieBreakerCharsBetween(
        const QByteArray & source,
        int from,
        int to)
{
    const int safeFrom = qMax(0, from);
    const int safeTo = qMin(to, source.size());
    // Scans `[from, to)` permitting only whitespace and opening delimiters.
    for (int i = safeFrom; i < safeTo; ++i) {
        const char ch = source.at(i);
        // Rejects the gap if any substantial punctuation or token lies inside.
        if (ch != ' '
            && ch != '\t'
            && ch != '\r'
            && ch != '\n'
            && ch != '('
            && ch != '['
            && ch != '{'
        ) {
            return false;
        }
    }
    return true;
}

CommentLinePosition classifyPosition(
        const QByteArray & source,
        const AstComment *comment)
{
    const bool ownLine = ! comment->trailingHint
        && hasNewlineBeforeOnLine(source, comment->offset);
    // Uses `OwnLine` when only indentation precedes the comment on its line.
    if (ownLine) {
        return OwnLine;
    }
    // Uses `EndOfLine` when code precedes the comment and nothing follows it.
    if (hasNewlineAfterOnLine(source, comment->endOffset())) {
        return EndOfLine;
    }
    return InlineRemaining;
}

void locateAstNeighborhood(
        AstNode *root,
        AstComment *comment,
        AstNode **enclosingOut,
        AstNode **precedingOut,
        AstNode **followingOut)
{
    AstNode *enclosing = root;
    AstNode *preceding = Q_NULLPTR;
    AstNode *following = Q_NULLPTR;

    const int commentStart = comment->offset;
    const int commentEnd = comment->endOffset();

    // Descends binary-searching ordered children to find innermost host node.
    for (;;) {
        const QVector<AstNode * > & kids = enclosing->children;
        int low = 0;
        int high = kids.size();
        AstNode *nextEnclosing = Q_NULLPTR;
        preceding = Q_NULLPTR;
        following = Q_NULLPTR;

        // Binary-searches `kids` for an enclosing span or adjacent neighbors.
        while (low < high) {
            const int mid = low + (high - low) / 2;
            AstNode *child = kids.at(mid);
            // Descends when `child` strictly or fully wraps the comment span.
            if (child->startOffset <= commentStart
                && commentEnd <= child->endOffset
            ) {
                nextEnclosing = child;
                break;
            }
            // Advances lower bound when `child` ends at or before `comment`.
            if (child->endOffset <= commentStart) {
                preceding = child;
                low = mid + 1;
            } else {
                // Shrinks upper bound when `child` starts after `comment`.
                following = child;
                high = mid;
            }
        }

        // Fills missing immediate siblings around `nextEnclosing` and descends.
        if (nextEnclosing) {
            // Looks up immediate left or right neighbors if
            // binary search skipped.
            if (preceding == Q_NULLPTR || following == Q_NULLPTR) {
                const int idx = kids.indexOf(nextEnclosing);
                // Uses left sibling of `nextEnclosing` when not yet resolved.
                if (idx > 0 && ! preceding) {
                    preceding = kids.at(idx - 1);
                }
                // Uses right sibling of `nextEnclosing` when not yet resolved.
                if (idx >= 0 && idx + 1 < kids.size() && ! following) {
                    following = kids.at(idx + 1);
                }
            }
            enclosing = nextEnclosing;
            continue;
        }
        break;
    }

    *enclosingOut = enclosing;
    *precedingOut = preceding;
    *followingOut = following;
}

void assignComment(
        AstNode *target,
        AstComment *comment,
        AstComment::Placement placement)
{
    // Guards against missing AST targets or comment records.
    if ( ! target || ! comment) {
        return;
    }
    comment->placement = placement;
    target->comments.append(comment);
}

bool handleEmptyContainer(
        AstNode *enclosing,
        AstComment *comment)
{
    // Leaves non-empty containers for neighbor-based attachment rules.
    if ( ! enclosing || ! enclosing->children.isEmpty()) {
        return false;
    }
    // Attaches comment as Dangling inside empty braces, classes, or units.
    if (enclosing->kind == AstNode::CompoundStmt
        || enclosing->kind == AstNode::ClassDecl
        || enclosing->kind == AstNode::NamespaceDecl
        || enclosing->kind == AstNode::InitListExpr
        || enclosing->kind == AstNode::TranslationUnit
    ) {
        assignComment(enclosing, comment, AstComment::Dangling);
        return true;
    }
    return false;
}

bool handleOwnLineSpecific(
        AstNode *enclosing,
        AstNode *preceding,
        AstNode *following,
        AstComment *comment)
{
    // Handles empty container blocks before inspecting control siblings.
    if (handleEmptyContainer(enclosing, comment)) {
        return true;
    }
    // Binds comments directly preceding `else` branch onto `elseBranch`.
    if (enclosing->kind == AstNode::IfStmt
        && following
        && following == enclosing->elseBranch
    ) {
        assignComment(following, comment, AstComment::Leading);
        return true;
    }
    // Binds comments above control-statement bodies onto `enclosing->body`.
    if ((enclosing->kind == AstNode::IfStmt
            || enclosing->kind == AstNode::WhileStmt
            || enclosing->kind == AstNode::ForStmt
        )
        && following
        && following == enclosing->body
    ) {
        assignComment(following, comment, AstComment::Leading);
        return true;
    }
    Q_UNUSED(preceding);
    return false;
}

bool handleEndOfLineSpecific(
        AstNode *enclosing,
        AstNode *preceding,
        AstNode *following,
        AstComment *comment)
{
    // Handles empty containers first when no sibling nodes exist.
    if (handleEmptyContainer(enclosing, comment)) {
        return true;
    }
    // Attaches end-of-line comments between `if` and `else` onto `if`.
    if (preceding
        && preceding->kind == AstNode::IfStmt
        && following
        && following == enclosing->elseBranch
    ) {
        assignComment(preceding, comment, AstComment::Trailing);
        return true;
    }
    // Attaches end-of-line comments after `if`/`while`/`for` condition.
    if (preceding
        && (enclosing->kind == AstNode::IfStmt
            || enclosing->kind == AstNode::WhileStmt
            || enclosing->kind == AstNode::ForStmt
        )
        && preceding == enclosing->cond
    ) {
        assignComment(preceding, comment, AstComment::Trailing);
        return true;
    }
    return false;
}

bool handleInlineSpecific(
        AstNode *enclosing,
        AstNode *preceding,
        AstNode *following,
        const QByteArray & source,
        AstComment *comment)
{
    // Handles empty containers first before inline tie-breaking.
    if (handleEmptyContainer(enclosing, comment)) {
        return true;
    }
    // Attaches inline comments right after `preceding` as Trailing.
    if (preceding
        && following
        && onlyTieBreakerCharsBetween(
            source,
            preceding->endOffset,
            comment->offset
        )
    ) {
        assignComment(preceding, comment, AstComment::Trailing);
        return true;
    }
    return false;
}

} // namespace

/*!
    @class AstCommentAttacher
    @internal

    Attaches every comment in @a comments onto its enclosing, preceding, or
    following AST node in one binary-search pass with brace and
    control-flow tie breaking.
*/

/*!
    Attaches every comment in @a comments directly to nodes inside @a root using
    byte spans from @a source.
*/
void AstCommentAttacher::attach(
        AstNode *root,
        QVector<AstComment * > *comments,
        const QByteArray & source)
{
    // Exits immediately when root AST or comment list is empty.
    if ( ! root || ! comments || comments->isEmpty()) {
        return;
    }

    // Locates enclosing, preceding, or following AST nodes for each comment.
    const int commentsCount = comments->size();
    for (int i = 0; i < commentsCount; ++i) {
        AstComment *comment = comments->at(i);
        // Skips null placeholders inside the AST comment array.
        if ( ! comment) {
            continue;
        }
        AstNode *enclosing = Q_NULLPTR;
        AstNode *preceding = Q_NULLPTR;
        AstNode *following = Q_NULLPTR;
        locateAstNeighborhood(
            root,
            comment,
            &enclosing,
            &preceding,
            &following
        );

        comment->enclosingNode = enclosing;
        comment->precedingNode = preceding;
        comment->followingNode = following;

        const CommentLinePosition linePos = classifyPosition(
            source,
            comment
        );

        // Applies tie breaking when text immediately precedes a block comment.
        if (linePos != OwnLine
            && preceding
            && following
            && ! comment->trailingHint
            && onlyTieBreakerCharsBetween(
                source,
                preceding->endOffset,
                comment->offset
            )
            && ! hasNewlineAfterOnLine(source, comment->endOffset())
        ) {
            assignComment(following, comment, AstComment::Leading);
            continue;
        }

        // Dispatches `OwnLine`, `EndOfLine`, and
        // `InlineRemaining` placement rules.
        if (linePos == OwnLine) {
            // Applies control-flow-specific `OwnLine`
            // placement overrides first.
            if (handleOwnLineSpecific(
                enclosing,
                preceding,
                following,
                comment
            )) {
                continue;
            }
            // Prefers Leading on `following`, else Trailing, else Dangling.
            if (following) {
                assignComment(following, comment, AstComment::Leading);
            } else if (preceding) {
                // Attaches to preceding sibling when comment ends the block.
                assignComment(preceding, comment, AstComment::Trailing);
            } else {
                // Attaches as Dangling when container holds no sibling nodes.
                assignComment(enclosing, comment, AstComment::Dangling);
            }
        } else if (linePos == EndOfLine) {
            // Applies control-flow-specific `EndOfLine`
            // overrides before fallback.
            if (handleEndOfLineSpecific(
                enclosing,
                preceding,
                following,
                comment
            )) {
                continue;
            }
            // Prefers Trailing on `preceding`, else Leading, else Dangling.
            if (preceding) {
                assignComment(preceding, comment, AstComment::Trailing);
            } else if (following) {
                // Attaches Leading to `following` when nothing preceded EOL.
                assignComment(following, comment, AstComment::Leading);
            } else {
                // Attaches Dangling inside containers with no code nodes.
                assignComment(enclosing, comment, AstComment::Dangling);
            }
        } else {
            // Applies `InlineRemaining` rules for mid-line block comments.
            if (handleInlineSpecific(
                enclosing,
                preceding,
                following,
                source,
                comment
            )) {
                continue;
            }
            // Defaults mid-line comments to Leading on the following AST node.
            if (following) {
                assignComment(following, comment, AstComment::Leading);
            } else if (preceding) {
                // Falls back to Trailing when no sibling node follows inline.
                assignComment(preceding, comment, AstComment::Trailing);
            } else {
                // Falls back to Dangling when inside a tokenless container.
                assignComment(enclosing, comment, AstComment::Dangling);
            }
        }
    }
}
