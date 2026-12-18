// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-analyze.h"

#include <QtCore/QStringList>

/*!
    Tells whether compiled condition bytecode @a program evaluates to a
    boolean result rather than a numeric threshold.

    @warning Because we run a program no matter if it results to Boolean or
        Integer or Real-number, we can simply check the type of the resulting
        QVariant and there's no need to analyze and/or predict
        a programs outcome.
*/
bool Config::Evaluator::isBooleanProgram(const QStringList & program)
{
    // Empty bytecode stands for a static numeric threshold, not a boolean rule.
    if (program.size() <= 1 || program.first() != QLL("@expression")) {
        return false;
    }
    QList<bool > reachesEnd;
    // Seeds reachability for each bytecode slot up to the trailing exit index.
    const int programCount = program.size();
    for (int i = 0; i <= programCount; ++i) {
        reachesEnd << (i == program.size());
    }
    // Propagates exit reachability backward across unconditional choice jumps.
    for (int i = programCount - 1; i >= 1; --i) {
        const QString & item = program.at(i);
        // Tracks `goto:<target>` chains ending at the top-level exit.
        if (item.startsWith(QLL("goto:"))) {
            const int target = item.mid(5).toInt();
            // Marks this jump when its target reaches top-level completion.
            if (target >= 0
                && target <= program.size()
                && reachesEnd.at(target)
            ) {
                reachesEnd[i] = true;
            }
        }
    }
    bool checked = false;
    // Verifies every terminal instruction before an exit yields a boolean.
    for (int i = 1; i < programCount; ++i) {
        // Skips instructions that do not finish top-level evaluation.
        if ( ! reachesEnd.at(i + 1)) {
            continue;
        }
        const QString & op = program.at(i);
        // Ignores unconditional jump placeholders themselves.
        if (op.startsWith(QLL("goto:"))) {
            continue;
        }
        checked = true;
        const bool isBoolOp = op.startsWith(QLL("v:"))
            || op.startsWith(QLL("f:"))
            || op == QLL("op:!")
            || op == QLL("op:&")
            || op == QLL("op:&&")
            || op == QLL("op:|")
            || op == QLL("op:||")
            || op == QLL("op:==")
            || op == QLL("op:!=")
            || op == QLL("op:<")
            || op == QLL("op:<=")
            || op == QLL("op:>")
            || op == QLL("op:>=");
        // Rejects count/math/text terminal opcodes as non-boolean expressions.
        if ( ! isBoolOp) {
            return false;
        }
    }
    return checked;
}
