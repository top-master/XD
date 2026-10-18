// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./doc-printer.h"

#include <QtCore/QHash>
#include <QtCore/QSet>
#include <QtCore/QSharedPointer>

namespace {

enum PrintMode {
    ModeBreak = 1,
    ModeFlat = 2
};

struct IndentCommand
{
    enum Type {
        TabIndent = 0,
        WidthSpaces = 2,
        LiteralString = 3
    };

    inline IndentCommand(
            Type t = TabIndent,
            int w = 0,
            const QByteArray & s = QByteArray())
        : type(t), width(w), text(s)
    {
    }

    Type type;
    int width;
    QByteArray text;
};

struct IndentRootSnapshot
{
    QByteArray value;
    int length;
    QVector<IndentCommand > queue;
};

struct IndentState
{
    inline IndentState()
        : length(0), hasRoot(false)
    {
        this->root.length = 0;
    }

    QByteArray value;
    int length;
    QVector<IndentCommand > queue;
    bool hasRoot;
    IndentRootSnapshot root;
};

IndentState rebuildIndent(
        const QVector<IndentCommand > & queue,
        bool hasRoot,
        const IndentRootSnapshot & root,
        const DocPrinter::Options & options)
{
    IndentState next;
    next.queue = queue;
    next.hasRoot = hasRoot;
    next.root = root;

    int lastTabs = 0;
    int lastSpaces = 0;

    // Replays alignment queue commands to materialize indent byte prefix.
    const int queueCount = queue.size();
    for (int i = 0; i < queueCount; ++i) {
        const IndentCommand & cmd = queue.at(i);
        // Emits tab, literal string, or accumulated space indentation.
        switch (cmd.type) {
        case IndentCommand::TabIndent: {
            // Appends a tab stop using tabs or spaces matching `useTabs`.
            if (options.useTabs) {
                // Flushes buffered width steps as leading tabs before step.
                if (lastTabs > 0) {
                    next.value.append(QByteArray(lastTabs, '\t'));
                    next.length += options.tabWidth * lastTabs;
                }
                lastTabs = 0;
                lastSpaces = 0;
                next.value.append('\t');
                next.length += options.tabWidth;
            } else {
                // Flushes buffered alignment width spaces before tab step.
                if (lastSpaces > 0) {
                    next.value.append(QByteArray(lastSpaces, ' '));
                    next.length += lastSpaces;
                }
                lastTabs = 0;
                lastSpaces = 0;
                next.value.append(QByteArray(options.tabWidth, ' '));
                next.length += options.tabWidth;
            }
            break;
        }
        case IndentCommand::LiteralString: {
            // Flushes pending tabs or spaces before literal string anchor.
            if (options.useTabs && lastTabs > 0) {
                next.value.append(QByteArray(lastTabs, '\t'));
                next.length += options.tabWidth * lastTabs;
            } else if ( ! options.useTabs && lastSpaces > 0) {
                // Flushes accumulated alignment spaces before literal string.
                next.value.append(QByteArray(lastSpaces, ' '));
                next.length += lastSpaces;
            }
            lastTabs = 0;
            lastSpaces = 0;
            next.value.append(cmd.text);
            next.length += cmd.text.size();
            break;
        }
        case IndentCommand::WidthSpaces:
            lastTabs += 1;
            lastSpaces += cmd.width;
            break;
        }
    }

    // Emits any trailing accumulated alignment spaces at end of prefix.
    if (lastSpaces > 0) {
        next.value.append(QByteArray(lastSpaces, ' '));
        next.length += lastSpaces;
    }
    return next;
}

IndentState makeIndented(
        const IndentState & state,
        const DocPrinter::Options & options)
{
    QVector<IndentCommand > queue = state.queue;
    queue.append(IndentCommand(IndentCommand::TabIndent));
    return rebuildIndent(queue, state.hasRoot, state.root, options);
}

IndentState makeAligned(
        const IndentState & state,
        const DocNode *alignNode,
        const DocPrinter::Options & options)
{
    // Saves a named root alignment snapshot for later `AlignResetRoot`.
    if (alignNode->alignKind == DocNode::AlignMarkRoot) {
        IndentState marked = state;
        marked.hasRoot = true;
        marked.root.value = state.value;
        marked.root.length = state.length;
        marked.root.queue = state.queue;
        return marked;
    }
    // Restores indentation back to the latest marked root snapshot.
    if (alignNode->alignKind == DocNode::AlignResetRoot) {
        // Clears indentation when no alignment root was previously marked.
        if ( ! state.hasRoot) {
            return IndentState();
        }
        IndentState restored;
        restored.value = state.root.value;
        restored.length = state.root.length;
        restored.queue = state.root.queue;
        restored.hasRoot = state.hasRoot;
        restored.root = state.root;
        return restored;
    }
    // Pops the innermost alignment command on `AlignDedent`.
    if (alignNode->alignKind == DocNode::AlignDedent) {
        QVector<IndentCommand > queue = state.queue;
        // Avoids underflow when alignment queue is already empty.
        if ( ! queue.isEmpty()) {
            queue.remove(queue.size() - 1);
        }
        return rebuildIndent(queue, state.hasRoot, state.root, options);
    }
    // Appends literal alignment prefix bytes for `AlignString`.
    if (alignNode->alignKind == DocNode::AlignString) {
        QVector<IndentCommand > queue = state.queue;
        queue.append(IndentCommand(
            IndentCommand::LiteralString,
            0,
            alignNode->text
        ));
        return rebuildIndent(queue, state.hasRoot, state.root, options);
    }
    QVector<IndentCommand > queue = state.queue;
    queue.append(
        IndentCommand(IndentCommand::WidthSpaces, alignNode->alignWidth)
    );
    return rebuildIndent(queue, state.hasRoot, state.root, options);
}

struct PrintCommand
{
    inline PrintCommand()
        : mode(ModeFlat), doc(Q_NULLPTR), fillIndex(0)
    {
    }

    inline PrintCommand(
            const IndentState & ind,
            PrintMode m,
            const DocNode *d,
            int fillIdx = 0)
        : indent(ind), mode(m), doc(d), fillIndex(fillIdx)
    {
    }

    IndentState indent;
    PrintMode mode;
    const DocNode *doc;
    int fillIndex;
};

int trimTrailingSpaces(QByteArray *out)
{
    int removed = 0;
    int i = out->size() - 1;
    // Counts contiguous trailing spaces and tabs at the end of `out`.
    while (i >= 0 && (out->at(i) == ' ' || out->at(i) == '\t')) {
        ++removed;
        --i;
    }
    // Truncates counted trailing horizontal whitespace when non-zero.
    if (removed > 0) {
        out->chop(removed);
    }
    return removed;
}

struct FitsEntry
{
    inline FitsEntry(
            PrintMode m = ModeFlat,
            const DocNode *d = Q_NULLPTR,
            int fillIdx = 0)
        : mode(m), doc(d), fillIndex(fillIdx)
    {
    }

    PrintMode mode;
    const DocNode *doc;
    int fillIndex;
};

bool fits(
        const PrintCommand & next,
        const QVector<PrintCommand > & restCommands,
        int width,
        bool hasLineSuffix,
        const QHash<QByteArray, PrintMode > & groupModeMap,
        bool mustBeFlat = false)
{
    // Retains zero remaining columns only if trailing nodes trim or stay empty.
    if (width == 0 && next.doc && next.doc->kind != DocNode::Line) {
        // Zero columns can still fit empty or whitespace-trimmable groups.
    }

    int restIdx = restCommands.size();
    QVector<FitsEntry > cmds;
    cmds.reserve(32);
    cmds.append(FitsEntry(next.mode, next.doc, next.fillIndex));

    QByteArray out;

    // Simulates printing while remaining width budget has not overflowed.
    while (width >= 0) {
        // Pulls from pending outer commands once local command stack empties.
        if (cmds.isEmpty()) {
            // Succeeds if all remaining commands fit without line overflow.
            if (restIdx == 0) {
                return true;
            }
            --restIdx;
            const PrintCommand & rc = restCommands.at(restIdx);
            cmds.append(FitsEntry(rc.mode, rc.doc, rc.fillIndex));
            continue;
        }

        const FitsEntry entry = cmds.last();
        cmds.pop_back();
        const DocNode *doc = entry.doc;
        // Ignores null doc command placeholders during measurement.
        if ( ! doc) {
            continue;
        }
        const PrintMode mode = entry.mode;

        // Evaluates printed width or break termination for `doc->kind`.
        switch (doc->kind) {
        case DocNode::Text: {
            out.append(doc->text);
            width -= doc->text.size();
            break;
        }
        case DocNode::Verbatim: {
            // Multi-line verbatim blocks never fit inside a flat line check.
            if (doc->text.contains('\n') || doc->text.contains('\r')) {
                return false;
            }
            out.append(doc->text);
            width -= doc->text.size();
            break;
        }
        case DocNode::Concat: {
            // Pushes concat parts in reverse order onto LIFO stack.
            const int partsCount = doc->parts.size();
            for (int i = partsCount - 1; i >= 0; --i) {
                cmds.append(FitsEntry(mode, doc->parts.at(i)));
            }
            break;
        }
        case DocNode::Fill: {
            // Pushes remaining fill parts in reverse LIFO measurement order.
            const int partsTotal = doc->parts.size();
            for (int i = partsTotal - 1; i >= entry.fillIndex; --i) {
                cmds.append(FitsEntry(mode, doc->parts.at(i)));
            }
            break;
        }
        case DocNode::Indent:
        case DocNode::Align:
        case DocNode::IndentIfBreak:
        case DocNode::Label: {
            cmds.append(FitsEntry(mode, doc->contents));
            break;
        }
        case DocNode::Trim: {
            const int trimmed = trimTrailingSpaces(&out);
            width += trimmed;
            break;
        }
        case DocNode::Group: {
            // Rejects broken nested groups when flat fit is strictly required.
            if (mustBeFlat && doc->breakState != DocNode::BreakNone) {
                return false;
            }
            const PrintMode groupMode =
                doc->breakState != DocNode::BreakNone
                ? ModeBreak : mode;
            const DocNode *contents = ( ! doc->expandedStates.isEmpty()
                && groupMode == ModeBreak)
                ? doc->expandedStates.last() : doc->contents;
            cmds.append(FitsEntry(groupMode, contents));
            break;
        }
        case DocNode::IfBreak: {
            const PrintMode targetMode = doc->id.isEmpty()
                ? mode : groupModeMap.value(doc->id, ModeFlat);
            const DocNode *branch = targetMode == ModeBreak ? doc->breakContents
                                                            : doc->flatContents;
            cmds.append(FitsEntry(mode, branch));
            break;
        }
        case DocNode::Line: {
            // Handles line breaks based on flat mode, soft, and hard flags.
            if (mode == ModeFlat || doc->soft) {
                // Measures flat breaks as one space unless marked soft or hard.
                if ( ! doc->hard) {
                    // Emits one space width only for non-soft line breaks.
                    if ( ! doc->soft) {
                        out.append(' ');
                        width -= 1;
                    }
                    break;
                }
                return ! mustBeFlat;
            }
            return ! mustBeFlat;
        }
        case DocNode::LineSuffix: {
            hasLineSuffix = true;
            break;
        }
        case DocNode::LineSuffixBoundary: {
            // Breaks line if deferred trailing comments precede boundary.
            if (hasLineSuffix) {
                return false;
            }
            break;
        }
        case DocNode::BreakParent:
            break;
        }
    }
    return false;
}

void breakParentGroup(QVector<const DocNode * > & groupStack)
{
    // Propagates broken state to innermost non-conditional parent group.
    if ( ! groupStack.isEmpty()) {
        const DocNode *parent = groupStack.last();
        // Marks plain flat parent groups broken; conditional
        // groups manage self.
        if (parent->expandedStates.isEmpty()
            && parent->breakState == DocNode::BreakNone
        ) {
            parent->breakState = DocNode::BreakPropagated;
        }
    }
}

struct TraverseFrame
{
    inline TraverseFrame(
            const DocNode *n = Q_NULLPTR,
            bool ex = false)
        : node(n), exiting(ex)
    {
    }

    const DocNode *node;
    bool exiting;
};

void pushChild(
        QVector<TraverseFrame > & stack,
        const DocNode *child)
{
    // Pushes non-null child nodes onto the break-propagation stack.
    if (child) {
        stack.append(TraverseFrame(child, false));
    }
}

} // namespace

/*!
    @class DocPrinter
    @internal

    Converts an arena-built `DocNode` layout tree into formatted bytes in one
    iterative pass without mutating source text incrementally.
*/

/*!
    Propagates `BreakParent` directives up through enclosing non-conditional
    groups so outer layouts break consistently when an inner construct
    forces a line break.
*/
void DocPrinter::propagateBreaks(const DocNode *root)
{
    // Exits immediately when given an empty layout tree.
    if ( ! root) {
        return;
    }
    QSet<const DocNode * > visitedGroups;
    QVector<const DocNode * > groupStack;
    QVector<TraverseFrame > stack;
    stack.reserve(128);
    stack.append(TraverseFrame(root, false));

    // Walks layout tree iteratively bubbling `BreakParent` up group stack.
    while ( ! stack.isEmpty()) {
        const TraverseFrame frame = stack.last();
        stack.pop_back();
        const DocNode *node = frame.node;
        // Skips null child placeholders pushed onto traversal stack.
        if ( ! node) {
            continue;
        }

        // Unwinds `groupStack` on exit frame and propagates broken state up.
        if (frame.exiting) {
            // Pops closed group and propagates break state to its parent.
            if (node->kind == DocNode::Group && ! groupStack.isEmpty()) {
                const DocNode *group = groupStack.last();
                groupStack.pop_back();
                // Marks enclosing group broken if child group ended up broken.
                if (group->breakState != DocNode::BreakNone) {
                    breakParentGroup(groupStack);
                }
            }
            continue;
        }

        // Propagates break immediately to nearest enclosing
        // group on `BreakParent`.
        if (node->kind == DocNode::BreakParent) {
            breakParentGroup(groupStack);
            continue;
        }

        // Tracks active group nesting and deduplicates DAG-shared group nodes.
        if (node->kind == DocNode::Group) {
            stack.append(TraverseFrame(node, true));
            groupStack.append(node);
            // Skips traversing children of an already propagated group node.
            if (visitedGroups.contains(node)) {
                continue;
            }
            visitedGroups.insert(node);
        }

        // Enqueues child layout subtrees in reverse stack order.
        switch (node->kind) {
        case DocNode::Concat:
        case DocNode::Fill: {
            // Pushes concat or fill children right-to-left for preorder walk.
            const int partsCount = node->parts.size();
            for (int i = partsCount - 1; i >= 0; --i) {
                pushChild(stack, node->parts.at(i));
            }
            break;
        }
        case DocNode::Indent:
        case DocNode::Align:
        case DocNode::IndentIfBreak:
        case DocNode::LineSuffix:
        case DocNode::Label:
            pushChild(stack, node->contents);
            break;
        case DocNode::Group: {
            // Pushes alternative expanded states right-to-left for checks.
            const int expandedStatesCount = node->expandedStates.size();
            for (int i = expandedStatesCount - 1; i >= 0; --i) {
                pushChild(stack, node->expandedStates.at(i));
            }
            // Uses plain group contents when no conditional states are set.
            if (node->expandedStates.isEmpty()) {
                pushChild(stack, node->contents);
            }
            break;
        }
        case DocNode::IfBreak:
            pushChild(stack, node->flatContents);
            pushChild(stack, node->breakContents);
            break;
        default:
            break;
        }
    }
}

/*!
    Prints @a root using @a options and returns the formatted UTF-8/byte output.

    ```cpp
    // Flat fit (width 80): `foo(a, b);`
    // Broken fit (width <): `foo(\n    a,\n    b\n);`
    ```
*/
QByteArray DocPrinter::print(
        const DocNode *root,
        const Options & options)
{
    // Returns empty byte array cleanly when root doc is null.
    if ( ! root) {
        return QByteArray();
    }

    DocPrinter::propagateBreaks(root);

    DocNode hardLineNoBreak(DocNode::Line);
    hardLineNoBreak.hard = true;

    QVector<PrintCommand > cmds;
    cmds.reserve(256);
    cmds.append(PrintCommand(IndentState(), ModeBreak, root));

    QVector<PrintCommand > lineSuffix;
    QHash<QByteArray, PrintMode > groupModeMap;

    QByteArray out;
    out.reserve(512);
    int pos = 0;
    bool shouldRemeasure = false;

    // Executes Doc layout commands iteratively using explicit command stack.
    while ( ! cmds.isEmpty()) {
        const PrintCommand cmd = cmds.last();
        cmds.pop_back();
        const DocNode *doc = cmd.doc;
        // Ignores null node entries on the printer command stack.
        if ( ! doc) {
            continue;
        }
        const PrintMode mode = cmd.mode;

        // Dispatches printing, indentation, or line-fitting for `doc->kind`.
        switch (doc->kind) {
        case DocNode::Text: {
            out.append(doc->text);
            pos += doc->text.size();
            break;
        }
        case DocNode::Verbatim: {
            out.append(doc->text);
            const int lastLf = doc->text.lastIndexOf('\n');
            const int lastCr = doc->text.lastIndexOf('\r');
            const int lastNl = qMax(lastLf, lastCr);
            // Recomputes column offset after last newline of verbatim block.
            if (lastNl >= 0) {
                pos = doc->text.size() - (lastNl + 1);
            } else {
                // Advances column offset for single-line verbatim text.
                pos += doc->text.size();
            }
            break;
        }
        case DocNode::Concat: {
            // Pushes concat parts in reverse order for left-to-right printing.
            const int partsCount = doc->parts.size();
            for (int i = partsCount - 1; i >= 0; --i) {
                cmds.append(PrintCommand(
                    cmd.indent,
                    mode,
                    doc->parts.at(i)
                ));
            }
            break;
        }
        case DocNode::Indent: {
            cmds.append(PrintCommand(
                makeIndented(cmd.indent, options),
                mode,
                doc->contents
            ));
            break;
        }
        case DocNode::Align: {
            cmds.append(PrintCommand(
                makeAligned(cmd.indent, doc, options),
                mode,
                doc->contents
            ));
            break;
        }
        case DocNode::Trim: {
            pos -= trimTrailingSpaces(&out);
            // Clamps column offset at zero after trimming leading spaces.
            if (pos < 0) {
                pos = 0;
            }
            break;
        }
        case DocNode::Group: {
            PrintMode chosenMode = ModeBreak;
            const DocNode *chosenContents = doc->contents;

            // Inherits flat mode when already flat and not remeasuring.
            if (mode == ModeFlat && ! shouldRemeasure) {
                chosenMode = doc->breakState != DocNode::BreakNone ? ModeBreak
                                                                   : ModeFlat;
            } else {
                // Tries fitting group flat or picks first fitting branch.
                shouldRemeasure = false;
                const PrintCommand flatCandidate(
                    cmd.indent,
                    ModeFlat,
                    doc->contents
                );
                // Uses flat mode when unbroken and `fits`
                // passes remaining width.
                if (doc->breakState == DocNode::BreakNone
                    && fits(
                        flatCandidate,
                        cmds,
                        options.printWidth - pos,
                        ! lineSuffix.isEmpty(),
                        groupModeMap
                    )
                ) {
                    chosenMode = ModeFlat;
                } else if ( ! doc->expandedStates.isEmpty()) {
                    // Evaluates conditionalGroup states in priority order.
                    const int lastIdx = doc->expandedStates.size() - 1;
                    chosenContents = doc->expandedStates.at(lastIdx);
                    chosenMode = ModeBreak;
                    // Picks earliest alternative state fitting `printWidth`.
                    for (int i = 0; i <= lastIdx; ++i) {
                        const PrintMode stateMode = (i == lastIdx) ? ModeBreak
                                                                   : ModeFlat;
                        const DocNode *stateDoc = doc->expandedStates.at(i);
                        const PrintCommand candidate(
                            cmd.indent,
                            stateMode,
                            stateDoc
                        );
                        // Commits state when it fits or reached final fallback.
                        if (i == lastIdx
                            || fits(
                                candidate,
                                cmds,
                                options.printWidth - pos,
                                ! lineSuffix.isEmpty(),
                                groupModeMap
                            )
                        ) {
                            chosenContents = stateDoc;
                            chosenMode = stateMode;
                            break;
                        }
                    }
                } else {
                    // Breaks group across lines when flat candidate overflows.
                    chosenMode = ModeBreak;
                }
            }

            // Stores chosen break mode for named
            // `IfBreak`/`IndentIfBreak` refs.
            if ( ! doc->id.isEmpty()) {
                groupModeMap[doc->id] = chosenMode;
            }
            cmds.append(PrintCommand(
                cmd.indent,
                chosenMode,
                chosenContents
            ));
            break;
        }
        case DocNode::Fill: {
            const int idx = cmd.fillIndex;
            const QVector<const DocNode * > & parts = doc->parts;
            const int remainingCount = parts.size() - idx;
            // Exits fill when no alternating parts remain to emit.
            if (remainingCount <= 0) {
                break;
            }
            const int remainingWidth = options.printWidth - pos;
            const DocNode *content = parts.at(idx);
            const PrintCommand contentFlat(
                cmd.indent,
                ModeFlat,
                content
            );
            const PrintCommand contentBreak(
                cmd.indent,
                ModeBreak,
                content
            );

            // Prints final trailing content item flat or broken by fit check.
            if (remainingCount == 1) {
                // Uses flat mode for the last item if it fits current line.
                if (fits(
                    contentFlat,
                    cmds,
                    remainingWidth,
                    ! lineSuffix.isEmpty(),
                    groupModeMap
                )) {
                    cmds.append(contentFlat);
                } else {
                    // Breaks inside the trailing fill item when too wide.
                    cmds.append(contentBreak);
                }
                break;
            }

            const DocNode *whitespace = parts.at(idx + 1);
            const PrintCommand wsFlat(
                cmd.indent,
                ModeFlat,
                whitespace
            );
            const PrintCommand wsBreak(
                cmd.indent,
                ModeBreak,
                whitespace
            );

            // Prints final content plus trailing whitespace pair.
            if (remainingCount == 2) {
                QVector<PrintCommand > emptyRest;
                const bool contentFits = fits(
                    contentFlat,
                    emptyRest,
                    remainingWidth,
                    ! lineSuffix.isEmpty(),
                    groupModeMap
                );
                // Uses flat separator if trailing item fits remaining width.
                if (contentFits) {
                    cmds.append(wsFlat);
                    cmds.append(contentFlat);
                } else {
                    // Emits line break and broken layout when pair overflows.
                    cmds.append(wsBreak);
                    cmds.append(contentBreak);
                }
                break;
            }

            DocNode pairNode(DocNode::Concat);
            pairNode.parts.append(content);
            pairNode.parts.append(whitespace);

            DocNode tripleNode(DocNode::Concat);
            tripleNode.parts.append(content);
            tripleNode.parts.append(whitespace);
            tripleNode.parts.append(parts.at(idx + 2));

            QVector<PrintCommand > emptyRest;
            const bool contentAndWsFit = fits(
                PrintCommand(cmd.indent, ModeFlat, &pairNode),
                emptyRest,
                remainingWidth,
                ! lineSuffix.isEmpty(),
                groupModeMap,
                true
            );
            const bool nextPairFits = fits(
                PrintCommand(cmd.indent, ModeFlat, &tripleNode),
                emptyRest,
                remainingWidth,
                ! lineSuffix.isEmpty(),
                groupModeMap,
                true
            );

            cmds.append(PrintCommand(cmd.indent, mode, doc, idx + 2));
            // Packs content+ws+next flat when all three fit; else breaks.
            if (nextPairFits) {
                cmds.append(wsFlat);
                cmds.append(contentFlat);
            } else if (contentAndWsFit) {
                // Keeps `content` flat before inserting line break at `ws`.
                cmds.append(wsBreak);
                cmds.append(contentFlat);
            } else {
                // Breaks both `content` and separator onto following line.
                cmds.append(wsBreak);
                cmds.append(contentBreak);
            }
            break;
        }
        case DocNode::IfBreak: {
            const PrintMode targetMode = doc->id.isEmpty()
                ? mode : groupModeMap.value(doc->id, ModeFlat);
            const DocNode *branch = targetMode == ModeBreak ? doc->breakContents
                                                            : doc->flatContents;
            cmds.append(PrintCommand(cmd.indent, mode, branch));
            break;
        }
        case DocNode::IndentIfBreak: {
            const PrintMode groupMode = groupModeMap.value(
                doc->id,
                ModeFlat
            );
            const bool shouldIndent = doc->negate ? (groupMode == ModeFlat)
                                                  : (groupMode == ModeBreak);
            const IndentState nextIndent = shouldIndent
                ? makeIndented(cmd.indent, options) : cmd.indent;
            cmds.append(PrintCommand(nextIndent, mode, doc->contents));
            break;
        }
        case DocNode::LineSuffix: {
            lineSuffix.append(PrintCommand(
                cmd.indent,
                mode,
                doc->contents
            ));
            break;
        }
        case DocNode::LineSuffixBoundary: {
            // Inserts hard line break if deferred trailing suffixes remain.
            if ( ! lineSuffix.isEmpty()) {
                cmds.append(PrintCommand(
                    cmd.indent,
                    mode,
                    &hardLineNoBreak
                ));
            }
            break;
        }
        case DocNode::Line: {
            // Emits inline space or triggers hard-line remeasurement in flat.
            if (mode == ModeFlat) {
                // Emits space for regular lines in flat mode; elides softline.
                if ( ! doc->hard) {
                    // Emits single space when not marked zero-width soft.
                    if ( ! doc->soft) {
                        out.append(' ');
                        ++pos;
                    }
                    break;
                }
                shouldRemeasure = true;
            }
            // Flushes deferred end-of-line suffixes before writing newline.
            if ( ! lineSuffix.isEmpty()) {
                cmds.append(cmd);
                // Pushes suffixes right-to-left ahead of deferred line cmd.
                const int lineSuffixCount = lineSuffix.size();
                for (int i = lineSuffixCount - 1; i >= 0; --i) {
                    cmds.append(lineSuffix.at(i));
                }
                lineSuffix.clear();
                break;
            }
            // Emits raw unindented newline on literal breaks, else indents.
            if (doc->literal) {
                out.append('\n');
                pos = 0;
            } else {
                // Trims trailing spaces, writes newline, and applies indent.
                trimTrailingSpaces(&out);
                out.append(options.endOfLine);
                out.append(cmd.indent.value);
                pos = cmd.indent.length;
            }
            break;
        }
        case DocNode::Label: {
            cmds.append(PrintCommand(cmd.indent, mode, doc->contents));
            break;
        }
        case DocNode::BreakParent:
            break;
        }

        // Flushes trailing deferred suffixes when command stack drains empty.
        if (cmds.isEmpty() && ! lineSuffix.isEmpty()) {
            // Pushes final end-of-file line suffixes in print order.
            const int lineSuffixTotal = lineSuffix.size();
            for (int i = lineSuffixTotal - 1; i >= 0; --i) {
                cmds.append(lineSuffix.at(i));
            }
            lineSuffix.clear();
        }
    }

    return out;
}
