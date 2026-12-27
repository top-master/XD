// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./format-process-runner.h"

#ifndef QT_NO_PROCESS

#include <QtCore/QCoreApplication>
#include <QtCore/QProcess>

/*!
    @class FormatProcessRunner
    @internal

    Formats the files of a run in up to jobCount() child processes of the
    tool itself, each given a slice of the files with the `--worker` option,
    which makes it print its results in the form that encode() writes.
*/

/*!
    Builds the runner that formats with @a formatter as @a options say.
*/
FormatProcessRunner::FormatProcessRunner(
        const Formatter *formatter,
        const FormatOptions & options)
    : super(formatter, options)
{
}

/*!
    Formats @a files in child processes, tells the listener of each result as
    the children write them (see tellFinished()), and returns the results in
    the order of @a files; a file whose child process failed gets that
    failure as its error.
*/
QList<FormatFileResult > FormatProcessRunner::run(const QStringList & files)
{
    QString error;
    // Aborts all workers cleanly if runner preflight preparation fails.
    if ( ! this->prepareRun(files, &error)) {
        return this->runFailure(files, error);
    }
    // Starts no child for no files, since a child given none fails as a
    // command line without paths.
    if (files.isEmpty()) {
        return QList<FormatFileResult >();
    }
    const int jobs = this->jobCount(files.size());

    // Starts one child per slice of the files.
    QList<QProcess * > processes;
    QList<QStringList > slices;
    // Preallocates one file list bucket per worker process.
    for (int i = 0; i < jobs; ++i) {
        slices.append(QStringList());
    }
    // Distributes files round-robin across worker slices for balance.
    const int filesCount = files.size();
    for (int i = 0; i < filesCount; ++i) {
        slices[i % jobs].append(files.at(i));
    }
    // Spawns each worker process with forwarded stderr and its file slice.
    for (int i = 0; i < jobs; ++i) {
        QProcess *process = new QProcess;
        process->setProcessChannelMode(QProcess::ForwardedErrorChannel);
        process->start(
            QCoreApplication::applicationFilePath(),
            this->workerArguments() + slices.at(i)
        );
        processes.append(process);
    }

    // Gathers each child's results as the child writes them, and tells the
    // listener of each result in the order of the files, once the files
    // before it are done.
    QList<FormatFileResult > results;
    QList<bool > done;
    // Seeds default missing-result failures for every scheduled file.
    for (int i = 0; i < filesCount; ++i) {
        FormatFileResult result;
        result.path = files.at(i);
        result.error = QString(QLL("worker gave no result"));
        results.append(result);
        done.append(false);
    }
    QList<QList<FormatFileResult > > partial;
    QList<bool > ended;
    // Initializes per-worker line decode buffers and completion flags.
    const int processesCount = processes.size();
    for (int i = 0; i < processesCount; ++i) {
        partial.append(QList<FormatFileResult >());
        ended.append(false);
    }
    int told = 0;
    int running = processes.size();
    // Polls active worker pipes and flushes completed results in order.
    while (running > 0) {
        // Visits every worker process that has not yet finished exiting.
        const int processesTotal = processes.size();
        for (int i = 0; i < processesTotal; ++i) {
            // Skips workers whose pipe and exit status were already retired.
            if (ended.at(i)) {
                continue;
            }
            QProcess *process = processes.at(i);
            // Waits briefly for stdout data if no full line is buffered yet.
            if ( ! process->canReadLine()) {
                process->waitForReadyRead(100);
            }
            const bool finished = process->state() == QProcess::NotRunning;

            // Reads the complete lines, and all that is left of
            // a child that ended.
            while (process->canReadLine()
                || (finished
                    && process->bytesAvailable() > 0
                )
            ) {
                QByteArray line = process->readLine();
                // Strips trailing `\n` from the worker status record line.
                if (line.endsWith('\n')) {
                    line.chop(1);
                }
                // Strips trailing `\r` from CRLF worker pipe output.
                if (line.endsWith('\r')) {
                    line.chop(1);
                }
                // Decodes `file`, `issue`, `request`, or `warning` until `end`.
                const QString path = FormatProcessRunner::decodeEnd(line);
                if (path.isEmpty()) {
                    FormatProcessRunner::decode(line, &partial[i]);
                    continue;
                }
                // Moves the finished record for `path` into `results`.
                const int partialCount = partial.at(i).size();
                for (int p = 0; p < partialCount; ++p) {
                    // Searches partial records of worker `i` for `path`.
                    if (partial.at(i).at(p).path != path) {
                        continue;
                    }
                    const int index = files.indexOf(path);
                    // Stores the first completed result into `results[index]`.
                    if (index >= 0 && ! done.at(index)) {
                        results[index] = partial.at(i).at(p);
                        done[index] = true;
                    }
                    partial[i].removeAt(p);
                    break;
                }
            }

            // Ends the child: a file it gave no result for gets its failure.
            if (finished) {
                ended[i] = true;
                --running;
                const bool failed = process->exitStatus()
                        != QProcess::NormalExit
                    || process->error() == QProcess::FailedToStart;
                const QStringList & slice = slices.at(i);
                // Marks unfinished files from exited worker `i` as done.
                const int sliceCount = slice.size();
                for (int f = 0; f < sliceCount; ++f) {
                    const int index = files.indexOf(slice.at(f));
                    // Ignores files already reported before process exit.
                    if (index < 0 || done.at(index)) {
                        continue;
                    }
                    // Records process failure reason on crashed worker files.
                    if (failed) {
                        results[index].error = QString(QLL("worker failed: %1"))
                            .arg(process->errorString());
                    }
                    done[index] = true;
                }
            }
            // Emits contiguous completed results in caller-supplied file order.
            while (told < filesCount && done.at(told)) {
                this->tellFinished(results.at(told));
                ++told;
            }
        }
    }
    qDeleteAll(processes);
    return results;
}

/*!
    Builds the arguments that make a child format its files as the options
    say, with the serial runner, and print its results for decode().
*/
QStringList FormatProcessRunner::workerArguments() const
{
    QStringList arguments;
    arguments << QString(QLL("--worker")) << QString(QLL("--runner=serial"));
    // Forwards each `-L` line-range specification to the child worker.
    const int lineSpecsCount = this->m_options.lineSpecs.size();
    for (int i = 0; i < lineSpecsCount; ++i) {
        arguments << QString(QLL("-L")) << this->m_options.lineSpecs.at(i);
    }
    // Forwards `--git` selection unless using a shared snapshot manifest.
    if ( ! this->m_options.git.isEmpty()
        && this->m_options.config.snapshotManifest.isEmpty()
    ) {
        arguments << QString(QLL("--git")) << this->m_options.git;
    }
    const QStringList checks = this->m_options.config.checks.isEmpty()
        ? this->m_options.rules : this->m_options.config.checks;
    // Forwards explicit rule filter list when configured or requested.
    if ( ! checks.isEmpty()) {
        arguments << QString(QLL("--rules=")) + checks.join(QLatin1Char(','));
    }
    // Forwards read-only `--check` verification mode flag.
    if (this->m_options.check) {
        arguments << QString(QLL("--check"));
    }
    // Forwards `--ai` agent-mode prompt generation flag.
    if (this->m_options.agent) {
        arguments << QString(QLL("--ai"));
    }
    if (formatModes.isDiagnosePending()) {
        arguments << QString(QLL("--diagnose"));
    }
    if (formatModes.isSilent()) {
        arguments << QString(QLL("--silent"));
    }
    // Forwards verbose warning output flag.
    if (this->m_options.config.verbose) {
        arguments << QString(QLL("--verbose"));
    }
    const FormatConfig & config = this->m_options.config;
    // Forwards the qmake path when the parent resolved one.
    if ( ! config.qmake.isEmpty()) {
        arguments << QString(QLL("--qmake")) << config.qmake;
    }
    // Forwards shared snapshot manifest path when prepared by parent.
    if ( ! config.snapshotManifest.isEmpty()) {
        arguments << QString(QLL("--snapshot-manifest"))
            << config.snapshotManifest;
    }
    // Forwards explicit configuration file path when supplied.
    if ( ! config.file.isEmpty()) {
        arguments << QString(QLL("--config-file")) << config.file;
    }
    // Forwards each `--config-add` snippet file path in order.
    const int addsCount = config.adds.size();
    for (int i = 0; i < addsCount; ++i) {
        arguments << QString(QLL("--config-add")) << config.adds.at(i);
    }
    // Forwards each inline `--config` assignment option in order.
    const int assignmentsCount = config.assignments.size();
    for (int i = 0; i < assignmentsCount; ++i) {
        arguments << QString(QLL("--config")) << config.assignments.at(i);
    }
    // Forwards each path-scoped setting, with the path written in hex so
    // that the colon before the setting never splits a path.
    QHash<QString, QStringList >::const_iterator scoped =
        config.pathAssignments.constBegin();
    for (; scoped != config.pathAssignments.constEnd(); ++scoped) {
        const QString path = QString::fromLatin1(scoped.key().toUtf8().toHex());
        const QStringList & settings = scoped.value();
        const int settingsCount = settings.size();
        for (int i = 0; i < settingsCount; ++i) {
            arguments << QString(QLL("--path-config"))
                << path + QLatin1Char(':') + settings.at(i);
        }
    }
    // Forwards each `-I` include search path to child workers.
    const int includePathsCount = config.includePaths.size();
    for (int i = 0; i < includePathsCount; ++i) {
        arguments << QString(QLL("-I")) << config.includePaths.at(i);
    }
    arguments << QString(QLL("--"));
    return arguments;
}

/*!
    Writes @a result as lines a parent's decode() reads back: a `file` line,
    then one `issue` line per issue (`error` for one that `isError` marks)
    and one `request` line per request, and last an `end` line that
    tells the result is complete (see decodeEnd());
    each field is separated by a tab, and each text is in percent-encoding.

    ```text
    file\tfoo.cpp\t1\t
    issue\tfoo.cpp\t12\t12\tcomment-width\tWrap%20line\t80
    end\tfoo.cpp
    ```
*/
QByteArray FormatProcessRunner::encode(const FormatFileResult & result)
{
    const QByteArray path = result.path.toUtf8().toPercentEncoding();
    QByteArray text = "file\t" + path
        + '\t'
        + (result.changed ? '1' : '0')
        + '\t'
        + result.error.toUtf8().toPercentEncoding()
        + '\n';
    // Encodes every diagnostic issue or error emitted for this file.
    const int issuesCount = result.issues.size();
    for (int i = 0; i < issuesCount; ++i) {
        text += FormatProcessRunner::encodeIssue(
            result.issues.at(i).isError ? "error" : "issue",
            path,
            result.issues.at(i)
        );
    }
    // Encodes every deferred `--ai` agent rewrite request for this file.
    const int requestsCount = result.requests.size();
    for (int i = 0; i < requestsCount; ++i) {
        text += FormatProcessRunner::encodeIssue(
            "request",
            path,
            result.requests.at(i)
        );
    }
    // Encodes every warning record emitted for this file.
    const int warningsCount = result.warnings.size();
    for (int i = 0; i < warningsCount; ++i) {
        text += FormatProcessRunner::encodeIssue(
            "warning",
            path,
            result.warnings.at(i)
        );
    }
    text += "end\t" + path + '\n';
    return text;
}

/*!
    Builds the result file path from an `end` line that encode() wrote;
    empty for any other line.
*/
QString FormatProcessRunner::decodeEnd(const QByteArray & line)
{
    const QList<QByteArray > fields = line.split('\t');
    // Requires a two-field tab record tagged with `"end"`.
    if (fields.size() != 2 || fields.at(0) != "end") {
        return QString();
    }
    return QString::fromUtf8(QByteArray::fromPercentEncoding(fields.at(1)));
}

/*!
    Reads one @a line that encode() wrote into @a results: a `file` line
    appends a result, and an `issue` (or `error`) line adds to the last
    result of its file; returns false for a line of neither kind.
*/
bool FormatProcessRunner::decode(
        const QByteArray & line,
        QList<FormatFileResult > *results)
{
    const QList<QByteArray > fields = line.split('\t');
    // Starts a new file entry on a 4-field `"file"` header record.
    if (fields.size() == 4 && fields.at(0) == "file") {
        FormatFileResult result;
        result.path = QString::fromUtf8(
            QByteArray::fromPercentEncoding(fields.at(1))
        );
        result.changed = fields.at(2) == "1";
        result.error = QString::fromUtf8(
            QByteArray::fromPercentEncoding(fields.at(3))
        );
        results->append(result);
        return true;
    }
    // Appends issue, error, request, or warning records onto matching file.
    if ((fields.size() == 6
            || fields.size() == 7
        )
        && (fields.at(0) == "issue"
            || fields.at(0) == "error"
            || fields.at(0) == "request"
            || fields.at(0) == "warning"
        )
    ) {
        const QString path = QString::fromUtf8(
            QByteArray::fromPercentEncoding(fields.at(1))
        );
        // Finds the most recent entry in `results` matching `path`.
        const int resultsCount = results->size();
        for (int i = resultsCount - 1; i >= 0; --i) {
            // Skips entries for other file paths.
            if (results->at(i).path != path) {
                continue;
            }
            FormatIssue issue(
                fields.at(2).toInt(),
                QByteArray::fromPercentEncoding(fields.at(4)),
                QString::fromUtf8(
                    QByteArray::fromPercentEncoding(fields.at(5))
                ),
                fields.at(3).toInt(),
                fields.size() == 7 ? fields.at(6).toInt() : 0
            );
            // Routes the decoded record into issues, requests, or warnings.
            if (fields.at(0) == "issue" || fields.at(0) == "error") {
                issue.isError = fields.at(0) == "error";
                (*results)[i].issues.append(issue);
            } else if (fields.at(0) == "request") {
                // Appends `--ai` agent rewrite requests separately.
                (*results)[i].requests.append(issue);
            } else {
                // Appends verbose configuration warnings to `warnings`.
                (*results)[i].warnings.append(issue);
            }
            return true;
        }
    }
    return false;
}

/*!
    Builds the line that carries @a issue of the file @a path (already
    percent-encoded) as a @a kind line (`issue` or `request`): its kind,
    path, first and last line, rule, message, and column limit.
*/
QByteArray FormatProcessRunner::encodeIssue(
        const char *kind,
        const QByteArray & path,
        const FormatIssue & issue)
{
    return QByteArray(kind) + '\t'
        + path
        + '\t'
        + QByteArray::number(issue.line)
        + '\t'
        + QByteArray::number(issue.endLine)
        + '\t'
        + issue.rule.toPercentEncoding()
        + '\t'
        + issue.message.toUtf8().toPercentEncoding()
        + '\t'
        + QByteArray::number(issue.columnLimit)
        + '\n';
}

#endif // QT_NO_PROCESS
