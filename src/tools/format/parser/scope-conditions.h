// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef PARSER_SCOPE_CONDITIONS_H
#define PARSER_SCOPE_CONDITIONS_H

#include "../lang/class-members.h"
#include "../lang/member-scope.h"

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVariant>

class FormatDocument;

class FormatScopeConditions
{
public:

    explicit FormatScopeConditions(const FormatDocument *document);

    static QStringList names();

    inline const FormatDocument *document() const { return m_document; }

    /// Sets how many lines the arguments being laid out take once wrapped.
    inline void setWrappedLines(int lines) { m_wrappedLines = lines; }
    /// Builds the line count of setWrappedLines(), or -1 before it is set.
    inline int wrappedLines() const { return m_wrappedLines; }

    bool holds(
            const QString & key,
            const QStringList & program,
            int token);
    bool holds(
            const QString & key,
            const QStringList & program,
            int token,
            const QStringList & fallback);
    bool holds(
            const QString & key,
            const QStringList & program,
            int token,
            qreal percentUsed,
            const QStringList & fallback);
    int operatorPadding(int token);
    bool compactAlwaysAt(
            int token,
            const bool *isComplex = Q_NULLPTR,
            const bool *isRoot = Q_NULLPTR);
    bool reusePaddingAt(
            int token,
            const bool *isComplex = Q_NULLPTR);
    bool joinsChain(
            int first,
            int last,
            const QList<int > & operators);
    bool argsOver(
            int token,
            int count);
    bool argsOver(
            int token,
            int count,
            qreal spaceRemaining);
    bool argsOverIsRule(int token);
    bool wrapSpecifiers(int token);
    bool conditionsOver(
            int token,
            int count);
    bool conditionsOver(
            int token,
            int count,
            qreal spaceRemaining);
    int conditionsLimit(
            int token,
            int count);
    int conditionsLimit(
            int token,
            int count,
            qreal spaceRemaining);
    QVariant resolveAt(
            const QString & key,
            const QStringList & program,
            int token);
    QVariant settingAt(
            const QString & key,
            int token);
    int argumentCount(
            int token,
            int depth,
            int argument = 0
        ) const;
    int conditionArgumentCount(
            int token,
            int depth,
            int argument = 0
        ) const;
    bool conditionCount(
            int token,
            const QString & per,
            const int *knownCount,
            qreal *count
        ) const;
    void reserve(
            int token,
            int column);
    bool isComplex(int token) const;
    qreal spaceRemaining(int token) const;
    bool nameHolds(
            int token,
            const QString & name,
            bool *value,
            const bool *isComplex = Q_NULLPTR,
            const bool *isRoot = Q_NULLPTR);
    bool targetIs(
            int token,
            const QString & kind,
            bool *value
        ) const;
    bool operatorIs(
            int token,
            const QString & operatorText,
            bool *value
        ) const;
    QSet<QString > holding(int token);
    FormatMemberScope scopeOf(int token);
    FormatMemberScope functionScope(int brace);

private:

    bool choiceAlwaysAt(
            const QString & key,
            const QStringList & program,
            bool fallbackAlways,
            int token,
            const bool *isComplex,
            const bool *isRoot = Q_NULLPTR);
    bool holdsAt(
            const QString & key,
            const QStringList & program,
            int token,
            const qreal *spaceRemaining,
            const QStringList & fallback);
    bool countOver(
            int token,
            int count,
            const qreal *spaceRemaining,
            bool condition);
    int limitOf(
            int token,
            int count,
            const qreal *spaceRemaining);
    int countTargets(
            int target,
            int depth,
            int argument,
            bool condition
        ) const;
    int argumentTarget(int token) const;
    qreal remainingSpace(
            int token,
            bool direct = false
        ) const;
    int enclosingFunctionBody(int token) const;
    FormatClassMembers membersOf(const QByteArray & className);
    QSet<QByteArray > baseMembersOf(const FormatClassMembers & members);

    const FormatDocument *m_document;
    int m_wrappedLines;
    int m_reservedLine;
    int m_reservedColumn;
    QHash<QByteArray, FormatClassMembers > m_classes;
    QHash<int, FormatMemberScope > m_scopes;
};

#endif // PARSER_SCOPE_CONDITIONS_H
