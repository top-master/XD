// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef CONFIG_WORD_H
#define CONFIG_WORD_H

#include "./config-value-matcher.h"

namespace Config {

class Word : public ValueMatcher
{
    typedef ValueMatcher super;
public:

    explicit Word(const QString & word);

    static QSharedPointer<const ValueMatcher > create(const QString & word);

    Match match(
            const QString & value,
            const Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE;
    QString describe() const Q_DECL_OVERRIDE;
    QStringList enumKeys() const Q_DECL_OVERRIDE;

private:
    QString m_word;
};

} // Namespace `Config`.

#endif // CONFIG_WORD_H
