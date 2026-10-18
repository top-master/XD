// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#ifndef LOGGER_H
#define LOGGER_H

#include <QtCore/QByteArray>
#include <QtCore/QIODevice>
#include <QtCore/QString>
#include <QtCore/QStringList>

class Logger
{
public:

    Logger(
            const QString & name,
            QIODevice *output,
            QIODevice *errors);

    /*! Writes @a line to the output, on a line of its own. */
    Q_ALWAYS_INLINE void logLine(const QString & line)
    {
        this->logRaw(line.toLocal8Bit() + '\n');
    }
    void logRaw(const QByteArray & bytes);
    void logError(const QString & message);
    void logDiagnostic(const QString & line);
    void logWarning(const QString & message);

    inline void setSilent(bool silent) { m_silent = silent; }
    inline bool isSilent() const { return m_silent; }
    inline void setStyled(bool styled) { m_styled = styled; }
    inline void setWidth(int width) { m_width = width; }
    static QStringList wrap(
            const QString & text,
            int width);

private:
    QString m_name;
    QIODevice *m_output;
    QIODevice *m_errors;
    bool m_silent;
    bool m_styled;
    int m_width;
};

#endif // LOGGER_H
