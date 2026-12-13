// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./us-spelling.h"

#include <QtCore/QGlobalStatic>
#include <QtCore/QRegularExpression>
#include <QtCore/QString>
#include <QtCore/QVector>

namespace {

/// One British spelling, and the US spelling that takes its place.
struct SpellingPair
{
    QRegularExpression british;
    QByteArray us;
};

/// Holds the pairs, with each word's matcher compiled once per process.
struct SpellingTable
{
    SpellingTable();

    QVector<SpellingPair > pairs;
};

/// Lists each British spelling, and the US spelling that takes its place.
const char *const spellingWords[][2] = {
    { "colour", "color" },
    { "colours", "colors" },
    { "behaviour", "behavior" },
    { "behaviours", "behaviors" },
    { "favour", "favor" },
    { "honour", "honor" },
    { "neighbour", "neighbor" },
    { "centre", "center" },
    { "licence", "license" },
    { "cancelled", "canceled" },
    { "cancelling", "canceling" },
    { "travelled", "traveled" },
    { "modelled", "modeled" },
    { "labelled", "labeled" },
    { "signalled", "signaled" },
    { "initialise", "initialize" },
    { "initialised", "initialized" },
    { "initialises", "initializes" },
    { "initialising", "initializing" },
    { "initialisation", "initialization" },
    { "organise", "organize" },
    { "organised", "organized" },
    { "recognise", "recognize" },
    { "recognised", "recognized" },
    { "realise", "realize" },
    { "realised", "realized" },
    { "optimise", "optimize" },
    { "optimised", "optimized" },
    { "serialise", "serialize" },
    { "serialised", "serialized" },
    { "normalise", "normalize" },
    { "normalised", "normalized" },
    { "finalise", "finalize" },
    { "analyse", "analyze" },
    { "analysed", "analyzed" },
    { "catalogue", "catalog" },
    { "dialogue", "dialog" },
    { "grey", "gray" },
    { "whilst", "while" },
    { "amongst", "among" },
    { "closeable", "closable" }
};

Q_GLOBAL_STATIC(SpellingTable, sharedSpellings)

/// Compiles one whole-word matcher per listed pair, in the listed order.
SpellingTable::SpellingTable()
{
    const int count = int(sizeof(spellingWords) / sizeof(spellingWords[0]));
    pairs.reserve(count);
    // Matches each word where it stands alone, in either case.
    for (int i = 0; i < count; ++i) {
        SpellingPair pair;
        pair.british = QRegularExpression(
            QLL("\\b") + QString::fromLatin1(spellingWords[i][0]) + QLL("\\b"),
            QRegularExpression::CaseInsensitiveOption
        );
        pair.us = QByteArray(spellingWords[i][1]);
        pairs.append(pair);
    }
}

/// Answers the listed pairs, which it builds at the first call.
const QVector<SpellingPair > &spellingPairs()
{
    return sharedSpellings()->pairs;
}

} // namespace

/*!
    Builds @a text with each British spelling of a common word written the
    US way, keeping an upper-case first letter.
*/
static QString mapSpelling(
        const QString & text,
        const void *)
{
    const QVector<SpellingPair > & pairs = spellingPairs();
    QString result = text;
    // Apply every configured British-to-US spelling pair across the prose text.
    const int pairsCount = pairs.size();
    for (int p = 0; p < pairsCount; ++p) {
        const QRegularExpression & word = pairs.at(p).british;
        const QString us = QString::fromLatin1(pairs.at(p).us);
        int at = 0;
        // Replace each whole-word match sequentially while advancing
        // past replacements.
        for (;;) {
            const QRegularExpressionMatch found = word.match(result, at);
            // Stop scanning once no further matches of this word remain.
            if ( ! found.hasMatch()) {
                break;
            }
            QString spelled = us;
            // Preserve leading capitalization when the source word
            // started uppercase.
            if (result.at(found.capturedStart()).isUpper()) {
                spelled[0] = spelled.at(0).toUpper();
            }
            result.replace(
                found.capturedStart(),
                found.capturedLength(),
                spelled
            );
            at = found.capturedStart() + spelled.size();
        }
    }
    return result;
}

/*!
    @class FormatUsSpellingRule
    @internal

    Spells common words of comments the US way (`color`, `initialize`).

    ```cpp
    // Before: // Initialises colour state.
    // After:  // Initializes color state.
    ```
*/

/*!
    Builds the rule, with mapSpelling() as its map.
*/
FormatUsSpellingRule::FormatUsSpellingRule()
    : super(
        "us-spelling",
        "Spells common words the US way in comments.",
        mapSpelling
    )
{
}
