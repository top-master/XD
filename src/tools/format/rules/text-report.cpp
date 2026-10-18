// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./text-report.h"

#include "../format-document.h"

#include <QtCore/QString>

/*!
    @class FormatTextReportRule
    @internal

    Reports each line of the whole text (code, strings and comments) that
    matches one regular expression, with one message.
*/

/*!
    Reports the lines of @a document that match the pattern.
*/
void FormatTextReportRule::run(FormatDocument *document) const
{
    // Scan every source line and report matches that are not suppressed.
    const int lineCount = document->lineCount();
    for (int line = 1; line <= lineCount; ++line) {
        const QString text = QString::fromUtf8(document->lineText(line));
        // Fast-path when the file contains no inline
        // format-suppression regions.
        if ( ! document->hasDisabledFormatting()) {
            // Emit one report at the line start if the
            // pattern matches anywhere.
            if (this->m_pattern.match(text).hasMatch()) {
                document->report(
                    document->lineStart(line),
                    this->name().toLatin1().constData(),
                    this->m_message
                );
            }
            continue;
        }
        QRegularExpressionMatchIterator matches =
            this->m_pattern.globalMatch(text);
        // Check each match offset individually against active disable guards.
        while (matches.hasNext()) {
            const QRegularExpressionMatch match = matches.next();
            const int offset = document->lineStart(line)
                + text.left(match.capturedStart()).toUtf8().size();
            // Report only the first enabled match on the line.
            if ( ! document->isFormattingDisabled(offset)) {
                document->report(
                    offset,
                    this->name().toLatin1().constData(),
                    this->m_message
                );
                break;
            }
        }
    }
}
