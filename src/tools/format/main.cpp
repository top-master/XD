// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./format-agent-guides.h"
#include "./format-process-runner.h"
#include "./format-project-files.h"
#include "./format-project-reader.h"
#include "./format-runner.h"
#include "./format-file-config.h"
#include "./format-document.h"
#include "./parser/condition-context.h"
#include "./formatter.h"

#include "config-scanner.h"
#include "console.h"
#include "ignore-parser.h"
#include "logger.h"

#include <QtCore/QCommandLineOption>
#include <QtCore/QCommandLineParser>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QDataStream>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QProcess>
#include <QtCore/QElapsedTimer>
#include <QtCore/QRegularExpression>

#if defined(Q_OS_WIN)
#  include <io.h>
#else
#  include <unistd.h>
#endif

/*!
    Names the exit codes of the tool: no change and no issue, a change made
    or needed (or an issue left), and an error that kept a file, or the
    whole run, from being formatted.
*/
enum ExitCode {
    ExitClean = 0,
    ExitDirty = 1,
    ExitError = 2
};

/*!
    Tells whether @a path names a directory by its spelling: a path that
    ends with a slash or a backslash.
*/
static bool isDirectorySpelling(const QString & path)
{
    return path.endsWith(QLatin1Char('/')) || path.endsWith(QLatin1Char('\\'));
}

/*!
    Builds the path that the relative @p path names from the shell's own
    folder, the logical working folder in `$PWD`, which keeps each symbolic
    link the shell went through; hence a `..` leaves such a link to the
    link's own parent, not to the parent of its target.

    @p path stays as given, and resolves from the process's working folder
    (the link's target), when it is absolute, when `$PWD` names no folder or
    another folder than the working one, when nothing exists at the logical
    path, or when both folders reach the same file. A directory spelling
    keeps its trailing slash (see isDirectorySpelling()).
*/
static QString logicalPath(const QString & path)
{
    // Leaves empty or already absolute paths unchanged.
    if (path.isEmpty() || QFileInfo(path).isAbsolute()) {
        return path;
    }
    const QString shellFolder = QDir::fromNativeSeparators(
        QString::fromLocal8Bit(qgetenv("PWD"))
    );
    const QString workingFolder = QDir::currentPath();
    // Uses physical `path` unless `$PWD` differs lexically for the same dir.
    if (shellFolder.isEmpty()
        || ! QFileInfo(shellFolder).isAbsolute()
        || shellFolder == workingFolder
        || QFileInfo(shellFolder).canonicalFilePath()
            != QFileInfo(workingFolder).canonicalFilePath()
    ) {
        return path;
    }
    QString logical = QDir::cleanPath(
        shellFolder + QLatin1Char('/') + QDir::fromNativeSeparators(path)
    );
    const QFileInfo logicalInfo(logical);
    const QFileInfo workingInfo(path);
    // Uses physical `path` if `$PWD/path` misses or hits the same target.
    if ( ! logicalInfo.exists()
        || (workingInfo.exists()
            && workingInfo.canonicalFilePath()
                == logicalInfo.canonicalFilePath()
        )
    ) {
        return path;
    }
    // Restores trailing slash on directory spellings after cleaning.
    if (isDirectorySpelling(path)) {
        logical += QLatin1Char('/');
    }
    return logical;
}

/*!
    Builds the list of @p paths, each one resolved through logicalPath().
*/
static QStringList logicalPaths(const QStringList & paths)
{
    QStringList resolved;
    // Resolves each CLI path through `$PWD` symlink preservation rules.
    const int pathsCount = paths.size();
    for (int i = 0; i < pathsCount; ++i) {
        resolved << logicalPath(paths.at(i));
    }
    return resolved;
}

/// Names the command line options that take a value, without their dashes.
static const char * const valueOptionNames[] = {
    "L",
    "range",
    "git",
    "dir",
    "rules",
    "c",
    "config",
    "config-file",
    "config-add",
    "j",
    "jobs",
    "runner",
    "I",
    "i",
    "p",
    "project",
    "specs",
    "qmake",
    "path-config",
    "snapshot-manifest"
};

/*!
    Tells whether the command line option @a name takes a value, so that the
    scan in readCommentTargetOptions() skips that value as a path.
*/
static bool optionTakesValue(const QString & name)
{
    const int count = int(sizeof(valueOptionNames) / sizeof(valueOptionNames[0]));
    for (int i = 0; i < count; ++i) {
        if (name == QLatin1String(valueOptionNames[i])) {
            return true;
        }
    }
    return false;
}

/*!
    Collects the `comments.target` setting that the comment options of the
    command line give each positional path: `--any-comment` (and `--rewrite`,
    which includes it) sets `any`, `--no-comment` and its alias
    `--no-comments` set `none`, and each one applies from where it stands to
    the next such option. @a last receives the setting that stands at the
    end, for the paths that are not positional arguments.
*/
static void readCommentTargetOptions(
        int argc,
        char *argv[],
        int positionalCount,
        QList<QStringList > *perPath,
        QStringList *last)
{
    QString assignment;
    int index = 0;
    bool literal = false;
    for (int i = 1; i < argc; ++i) {
        const QString argument = QString::fromLocal8Bit(argv[i]);
        if (literal) {
            if (index < positionalCount) {
                perPath->append(assignment.isEmpty()
                    ? QStringList() : QStringList() << assignment);
                ++index;
            }
            continue;
        }
        if (argument == QLL("--")) {
            literal = true;
            continue;
        }
        if (argument.startsWith(QLatin1Char('-')) && argument.size() > 1) {
            const bool longForm = argument.startsWith(QLL("--"));
            const int start = longForm ? 2 : 1;
            const int equals = argument.indexOf(QLatin1Char('='), start);
            const QString name = argument.mid(
                start,
                equals < 0 ? -1 : equals - start
            );
            if (name == QLL("any-comment")
                || name == QLL("rewrite")
                || name == QLL("anything")
            ) {
                assignment = QLL("comments.target=any");
                continue;
            }
            if (name == QLL("no-comment")
                || name == QLL("no-comments")
            ) {
                assignment = QLL("comments.target=none");
                continue;
            }
            if (equals < 0 && optionTakesValue(name)) {
                ++i;
            }
            continue;
        }
        if (index < positionalCount) {
            perPath->append(assignment.isEmpty() ? QStringList()
                                                 : QStringList() << assignment);
            ++index;
        }
    }
    last->clear();
    if ( ! assignment.isEmpty()) {
        *last << assignment;
    }
    while (perPath->size() < positionalCount) {
        perPath->append(QStringList());
    }
}

class FileSelectionContext : public FormatConditionContext
{
public:

    inline FileSelectionContext(
            const QString & path,
            const FormatFileConfig *config)
        : m_document(QByteArray(), path), m_config(config) {}

    inline const FormatFileConfig *fileConfig() const Q_DECL_OVERRIDE_IL
    { return m_config; }

    inline bool predicate(
            const QString & name,
            bool *value
        ) const Q_DECL_OVERRIDE_IL
    {
        // Evaluates constant `always` and `never` predicates directly.
        if (name == QLL("always") || name == QLL("never")) {
            *value = name == QLL("always");
            return true;
        }
        // Evaluates header and source predicates for `[General] extensions`.
        if (name == QLL("isHeader") || name == QLL("isNonHeader")) {
            Config::Cache::skip();
            *value = m_document.isHeader() == (name == QLL("isHeader"));
            return true;
        }
        return false;
    }

private:
    FormatDocument m_document;
    const FormatFileConfig *m_config;
};

static bool matchesSource(
        const QString &path,
        const FormatConfig &config,
        QHash<QString, FormatFileConfig > *cache,
        bool *matches,
        QString *error)
{
    const QString directory = QFileInfo(path).absolutePath();
    // Parses and caches resolved `.formatrc` settings per directory.
    if ( ! cache->contains(directory)) {
        // Reads the settings used to choose source files.
        Config::Parser parser(FormatFileConfig::schema());
        // Aborts on directory-level `.formatrc` parse failures.
        if ( ! FormatFileConfig::readParser(
            path,
            config,
            &parser,
            error
        )) {
            return false;
        }
        FormatFileConfig fileConfig;
        // Aborts on critical condition name mismatches in config settings.
        if ( ! FormatFileConfig::fromParser(parser, &fileConfig, error)) {
            return false;
        }
        cache->insert(directory, fileConfig);
    }
    FormatFileConfig fileConfig = cache->value(directory);
    const QString key = QString(QLL("general.extensions"));
    // Re-evaluates dynamic `[General] extensions` expressions per file path.
    if (fileConfig.hasExpression(key)) {
        const FileSelectionContext context(
            path,
            &fileConfig
        );
        const QVariant extensions = fileConfig.resolveSetting(
            key,
            &context
        );
        // Overrides `extensions` string when conditional expression resolved.
        if (extensions.isValid()) {
            fileConfig.extensions = extensions.toString();
        }
    }
    *matches = fileConfig.acceptsFile(path);
    return true;
}

/*!
    Builds the path of the qmake that runs a project: the one beside the tool
    when it is there, else the first `qmake` on the `PATH`.
*/
static QString defaultQmake()
{
#if defined(Q_OS_WIN)
    const QString beside = QCoreApplication::applicationDirPath() + QLL("/qmake.exe");
#else
    const QString beside = QCoreApplication::applicationDirPath() + QLL("/qmake");
#endif
    return QFileInfo(beside).isFile() ? beside : QString(QLL("qmake"));
}

/*!
    Builds the name of the qmake spec that `--specs` reads a project for when
    it names none: the spec of the platform and compiler the tool was built
    for, such as `linux-clang`.
*/
static QString runtimeSpec()
{
#if defined(Q_OS_WIN) && defined(Q_CC_MSVC)
#  if _MSC_VER >= 1910
    return QString(QLL("win32-msvc2017"));
#  elif _MSC_VER >= 1900
    return QString(QLL("win32-msvc2015"));
#  elif _MSC_VER >= 1800
    return QString(QLL("win32-msvc2013"));
#  elif _MSC_VER >= 1700
    return QString(QLL("win32-msvc2012"));
#  elif _MSC_VER >= 1600
    return QString(QLL("win32-msvc2010"));
#  elif _MSC_VER >= 1500
    return QString(QLL("win32-msvc2008"));
#  else
    return QString(QLL("win32-msvc2005"));
#  endif
#elif defined(Q_OS_WIN) && defined(Q_CC_CLANG)
    return QString(QLL("win32-clang"));
#elif defined(Q_OS_WIN)
    return QString(QLL("win32-g++"));
#elif defined(Q_OS_MAC) && defined(Q_CC_CLANG)
    return QString(QLL("macx-clang"));
#elif defined(Q_OS_MAC)
    return QString(QLL("macx-g++"));
#elif defined(Q_OS_FREEBSD) && defined(Q_CC_CLANG)
    return QString(QLL("freebsd-clang"));
#elif defined(Q_OS_FREEBSD)
    return QString(QLL("freebsd-g++"));
#elif defined(Q_CC_CLANG)
    return QString(QLL("linux-clang"));
#else
    return QString(QLL("linux-g++"));
#endif
}

/*!
    Builds the list of @a taken files that the ignore files of @a ignores
    keep and that @a known does not hold yet.
*/
static QStringList keptProjectFiles(
        const QStringList & taken,
        IgnoreParser *ignores,
        const QStringList & known)
{
    QStringList kept;
    // Filters out duplicates and files excluded by ignore rules.
    const int takenCount = taken.size();
    for (int i = 0; i < takenCount; ++i) {
        // Keeps newly seen project files not matching any ignore pattern.
        if ( ! known.contains(taken.at(i))
            && ! ignores->isIgnored(taken.at(i), false)
        ) {
            kept << taken.at(i);
        }
    }
    return kept;
}

/*!
    Builds the arguments of the git command that prints the changes the
    `--git` @p range names, with no context lines: its words, split at
    spaces, are revisions for `git diff` (such as `HEAD~ HEAD`), and a
    single revision without `..` stands for `<revision>...HEAD`, the change
    from the commit both revisions share up to `HEAD`.

    A @p range that starts with `!` names the git command itself instead,
    such as `!diff` for the changes not staged yet, or `!diff --cached` for
    the staged ones. The tool puts its options for the diff's form right
    after the command's name.
*/
static QStringList gitDiffArguments(const QString & range)
{
    const bool isCommand = range.trimmed().startsWith(QLatin1Char('!'));
    QStringList words = range.trimmed().mid(isCommand ? 1 : 0).split(
        QRegularExpression(QString(QLL("\\s+"))),
        QString::SkipEmptyParts
    );
    // Expands single revision `<rev>` shorthand to `<rev>...HEAD`.
    if ( ! isCommand
        && words.size() == 1
        && ! words.first().contains(QLL(".."))
    ) {
        words.first() += QLL("...HEAD");
    }
    const QString command = isCommand
        && ! words.isEmpty()
        ? words.takeFirst() : QString(QLL("diff"));
    return QStringList() << QString(QLL("-c"))
        << QString(QLL("core.quotePath=false"))
        << command
        << QString(QLL("--no-color"))
        << QString(QLL("--no-ext-diff"))
        << QString(QLL("--unified=0"))
        << words
        << QString(QLL("--"));
}

/*!
    Runs git with @p arguments in the working folder, and hands what it
    prints to @p output. Returns false, with @p error, when git fails to
    start or exits with an error.
*/
static bool runGit(
        const QStringList & arguments,
        QByteArray *output,
        QString *error)
{
#ifndef QT_NO_PROCESS
    QProcess process;
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start(QString(QLL("git")), arguments);
    // Reports failure if `git` cannot launch or finish cleanly.
    if ( ! process.waitForStarted() || ! process.waitForFinished(-1)) {
        *error = QString(QLL("--git: cannot run git"));
        output->clear();
        return false;
    }
    *output = process.readAllStandardOutput();
    // Propagates `git` non-zero exit diagnostics when the invocation fails.
    if (process.exitStatus() != QProcess::NormalExit
        || process.exitCode() != 0
    ) {
        const QString diagnostics = QString::fromLocal8Bit(
            process.readAllStandardError()
        );
        *error = QString(QLL("--git: git %1 failed: %2"))
            .arg(arguments.join(QLatin1Char(' ')), diagnostics.trimmed());
        output->clear();
        return false;
    }
    return true;
#else
    Q_UNUSED(arguments);
    output->clear();
    *error = QString(QLL("--git: this build cannot run processes"));
    return false;
#endif
}

/*!
    Builds the path that git prints as @p name in a diff: as it is, or, for
    a name with a quote, a backslash, or a control character, in double
    quotes with C escapes (`\t`, `\"`, `\\`, or three octal digits a byte).
*/
static QString gitPath(const QByteArray & name)
{
    // Decodes unquoted UTF-8 diff paths directly without escape decoding.
    if (name.size() < 2
        || ! name.startsWith('"')
        || ! name.endsWith('"')
    ) {
        return QString::fromUtf8(name);
    }
    QByteArray path;
    const int end = name.size() - 1;
    // Unescapes C escape sequences and octal byte codes inside quotes.
    for (int i = 1; i < end; ++i) {
        // Copies literal unescaped bytes directly into `path`.
        if (name.at(i) != '\\' || i + 1 >= end) {
            path += name.at(i);
            continue;
        }
        ++i;
        const char escaped = name.at(i);
        // Decodes up to 3 octal digits into a raw UTF-8 byte value.
        if (escaped >= '0' && escaped <= '7') {
            int value = 0;
            int digits = 0;
            // Accumulates 1 to 3 octal digits following `\`.
            while (digits < 3
                && i < end
                && name.at(i) >= '0'
                && name.at(i) <= '7'
            ) {
                value = value * 8 + (name.at(i) - '0');
                ++i;
                ++digits;
            }
            --i;
            path += char(value);
            continue;
        }
        // Maps standard C backslash character escapes to raw bytes.
        switch (escaped) {
        case 'a': path += '\a'; break;
        case 'b': path += '\b'; break;
        case 'f': path += '\f'; break;
        case 'n': path += '\n'; break;
        case 'r': path += '\r'; break;
        case 't': path += '\t'; break;
        case 'v': path += '\v'; break;
        default: path += escaped; break;
        }
    }
    return QString::fromUtf8(path);
}

/*!
    Reads the lines that the git command of @p arguments changed (see
    gitDiffArguments()): for each file that still exists after the change,
    its git-blame style ranges of changed lines (`<first>,<last>`) go into
    @p lineSpecs, keyed by the file's absolute path. A file whose change only
    removed lines gets none. Returns false, with @p error, when git fails.
*/
static bool readGitChanges(
        const QStringList & arguments,
        QHash<QString, QStringList > *lineSpecs,
        QString *error)
{
    QByteArray topLevel;
    // Resolves repository root directory to anchor diff-relative paths.
    if ( ! runGit(
        QStringList() << QString(QLL("rev-parse"))
            << QString(QLL("--show-toplevel")),
        &topLevel,
        error
    )) {
        return false;
    }
    const QString root = QDir::fromNativeSeparators(
        QString::fromLocal8Bit(topLevel).trimmed()
    );
    QByteArray diff;
    // Captures unified=0 git diff output for changed hunk extraction.
    if ( ! runGit(arguments, &diff, error)) {
        return false;
    }

    // Walks each file's header, which names the file after the change,
    // then its hunks; a line of content never counts as a header line.
    const QRegularExpression hunk(
            QString(QLL("^@@ -\\d+(?:,\\d+)? \\+(\\d+)(?:,(\\d+))? @@")));
    const QList<QByteArray > lines = diff.split('\n');
    QString file;
    bool inHeader = false;
    // Extracts post-change file paths and `+first,count` line ranges.
    const int linesCount = lines.size();
    for (int i = 0; i < linesCount; ++i) {
        QByteArray line = lines.at(i);
        // Strips CRLF carriage return before matching diff prefixes.
        if (line.endsWith('\r')) {
            line.chop(1);
        }
        // Enters a new file diff header block on `diff ...` lines.
        if (line.startsWith("diff ")) {
            inHeader = true;
            file.clear();
            continue;
        }
        // Captures destination path from `+++ b/<path>`, skipping deletions.
        if (inHeader && line.startsWith("+++ ")) {
            const QByteArray name = line.mid(4);
            // Resolves non-deleted destination path relative to git root.
            if (name != "/dev/null") {
                QString path = gitPath(name);
                // Strips standard `b/` prefix from git destination paths.
                if (path.startsWith(QLL("b/"))) {
                    path.remove(0, 2);
                }
                file = QDir::cleanPath(root + QLatin1Char('/') + path);
            }
            continue;
        }
        // Skips content and metadata lines that are not `@@` hunk headers.
        if ( ! line.startsWith("@@ ")) {
            continue;
        }
        inHeader = false;
        const QRegularExpressionMatch found = hunk.match(
            QString::fromLatin1(line)
        );
        // Ignores deleted files or malformed hunk header lines.
        if (file.isEmpty() || ! found.hasMatch()) {
            continue;
        }
        const int first = found.captured(1).toInt();
        const int count = found.captured(2).isEmpty()
            ? 1 : found.captured(2).toInt();
        // Records non-empty post-change line intervals as `<first>,<last>`.
        if (count > 0) {
            (*lineSpecs)[file] << QString(QLL("%1,%2")).arg(first).arg(
                first + count - 1
            );
        }
    }
    return true;
}

/*!
    Tells whether the file descriptor @a fd is a terminal; Qt has no
    interface for it, hence the platform's own call.
*/
static bool isTerminal(int fd)
{
#if defined(Q_OS_WIN)
    return _isatty(fd) != 0;
#else
    return isatty(fd) != 0;
#endif
}

/*!
    Builds the requests of @a results for the agent, one `#: <path>:<line>:
    <rule>: <message>` line each (`<line>-<last line>` for several lines),
    and lists each file they concern in @a asked, once. A request whose rule
    has a prompt template gets, in place of its message, the prompt file that
    @a guides writes for it: `Run prompt at: "<path>"`.
*/
static QString agentRequests(
        const QList<FormatFileResult > & results,
        FormatAgentGuides *guides,
        QStringList *asked)
{
    QString text;
    // Emits `#:` action lines for every deferred request across all files.
    const int resultsCount = results.size();
    for (int i = 0; i < resultsCount; ++i) {
        const FormatFileResult & result = results.at(i);
        // Formats each per-file request and records its host file path once.
        const int requestsCount = result.requests.size();
        for (int k = 0; k < requestsCount; ++k) {
            const FormatIssue & request = result.requests.at(k);
            const QString lines = request.endLine > request.line
                ? QString(QLL("%1-%2")).arg(request.line).arg(request.endLine)
                : QString::number(request.line);
            const QString prompt = guides->write(result.path, request);
            const QString message = prompt.isEmpty()
                ? request.message
                : QString(QLL("Run prompt at: \"%1\"")).arg(prompt);
            text += QString(QLL("#: %1:%2: %3: %4\n")).arg(
                QDir::fromNativeSeparators(result.path),
                lines,
                QString::fromLatin1(request.rule),
                message
            );
            // Collects affected file paths once for post-prompt reformatting.
            if ( ! asked->contains(result.path)) {
                *asked << result.path;
            }
        }
    }
    return text;
}

/*!
    Builds the bytes of the file at @a path, or an empty array for a file
    that cannot be read.
*/
static QByteArray readFile(const QString & path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/*!
    @class FormatLogListener
    @internal

    Logs each file's result as soon as the runner finishes the file, and
    flushes the output, hence a long run shows its progress instead of
    looking stuck until its end. In a worker process (`--worker`), it writes
    each result for the parent instead (see FormatProcessRunner::encode()).
*/
class FormatLogListener : public FormatFileListener
{
    typedef FormatFileListener super;
public:

    inline FormatLogListener(
            Logger *logger,
            QFile *output,
            bool check,
            bool worker)
        : code(0), m_logger(logger), m_output(output), m_check(check)
        , m_worker(worker)
    {
    }

    void fileFinished(const FormatFileResult & result) Q_DECL_OVERRIDE;

    /// Adds up the exit code of the results logged so far (see logResults()).
    int code;

private:
    /// Writes each result.
    Logger *m_logger;
    /// Shows each result at once, as it is flushed after each one.
    QFile *m_output;
    /// Tells whether the run only checks the files.
    bool m_check;
    /// Tells whether the results go to a parent process.
    bool m_worker;
};

static int logResults(
        Logger *logger,
        const QList<FormatFileResult > & results,
        bool check);

/*!
    Logs @a result, or writes it for the parent when the process is a worker,
    and then flushes the output.
*/
void FormatLogListener::fileFinished(const FormatFileResult & result)
{
#ifndef QT_NO_PROCESS
    // Streams encoded tab records instead of human logs in `--worker` mode.
    if (this->m_worker) {
        this->m_logger->logRaw(FormatProcessRunner::encode(result));
        this->m_output->flush();
        return;
    }
#endif
    this->code = qMax(
        this->code,
        logResults(this->m_logger, QList<FormatFileResult >() << result, this->m_check)
    );
    this->m_output->flush();
}

/*!
    Writes each of @a results with @a logger the way a person reads them,
    and returns the exit code they add up to; @a check tells whether the
    run only checked the files.
*/
static int logResults(
        Logger *logger,
        const QList<FormatFileResult > & results,
        bool check)
{
    int code = ExitClean;
    // Logs errors, changes, issues, and warnings while aggregating exit code.
    const int resultsCount = results.size();
    for (int i = 0; i < resultsCount; ++i) {
        const FormatFileResult & result = results.at(i);
        const QString path = QDir::fromNativeSeparators(result.path);
        // Logs fatal file errors and escalates exit code to `ExitError`.
        if ( ! result.error.isEmpty()) {
            const QString error = QString(QLL("%1: error: %2"))
                .arg(path, result.error);
            if (logger->isSilent()) {
                logger->logError(error);
            } else {
                logger->logDiagnostic(error);
            }
            code = ExitError;
            continue;
        }
        // Reports modified files (or files needing edits under `--check`).
        if (result.changed) {
            logger->logLine(
                path + (check ? QLL(": needs formatting") : QLL(": formatted"))
            );
            code = qMax(code, int(ExitDirty));
        }
        // Prints all reported issues or errors and ensures `ExitDirty` status.
        const int issuesCount = result.issues.size();
        for (int k = 0; k < issuesCount; ++k) {
            const FormatIssue & issue = result.issues.at(k);
            const QString line = QString(QLL("%1:%2: %3: %4")).arg(path).arg(issue.line)
                .arg(QString::fromLatin1(issue.rule), issue.message);
            // Writes error-severity issues to stderr; info issues to stdout.
            if (issue.isError) {
                if (logger->isSilent()) {
                    logger->logError(line);
                } else {
                    logger->logDiagnostic(line);
                }
            } else {
                // Logs normal rule diagnostics on standard output.
                logger->logLine(line);
            }
            code = qMax(code, int(ExitDirty));
        }
        // Prints inline-configuration warnings onto diagnostic output stream.
        const int warningsCount = result.warnings.size();
        for (int k = 0; k < warningsCount; ++k) {
            logger->logDiagnostic(result.warnings.at(k).message);
        }
    }
    return code;
}

/*!
    Runs the tool: reads the command line, collects the files, formats them
    with the chosen runner, and prints the results.
*/
int main(
        int argc,
        char *argv[])
{
    QCoreApplication app(
        argc,
        argv
    );
    QElapsedTimer launchTimer;
    launchTimer.start();
    qint64 aiWaitMs = 0;
    QCoreApplication::setApplicationName(QString(QLL("format")));
    QCoreApplication::setApplicationVersion(QString::fromLatin1(QT_VERSION_STR));

    // Opens the standard streams for the logger and the console; the input
    // reads unbuffered, since `QFile` fills a buffered read of a pipe in
    // full, which waits forever for an answer that a pipe kept open sends.
    QFile output;
    output.open(1, QIODevice::WriteOnly);
    QFile errors;
    errors.open(2, QIODevice::WriteOnly | QIODevice::Unbuffered);
    QFile input;
    input.open(0, QIODevice::ReadOnly | QIODevice::Unbuffered);
    Logger logger(
        QCoreApplication::applicationName(),
        &output,
        &errors
    );
    logger.setStyled(isTerminal(2));
    const int columns = qgetenv("COLUMNS").toInt();
    logger.setWidth(columns > 0 ? columns : 80);
    Console console(
        &input,
        &errors
    );
    console.setTerminal(isTerminal(0) ? 0 : -1, isTerminal(2));

    // Declares the options.
    QCommandLineParser parser;
    parser.setApplicationDescription(QString(QLL("Applies the formatting rules to C, C++ and Objective-C files, and reports\n"
        "what a rule cannot fix on its own. A path that ends with / or \\ is a\n"
        "directory, which is searched for the files that its .gitignore and\n"
        ".formatignore files keep; any other path is a file.")));
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption lineOption(
        QStringList() << QString(QLL("L")) << QString(QLL("range")),
        QString(QLL("Formats only the lines of <range>, in any form git blame's -L "
            "takes; may be given more than once.")),
        QString(QLL("range"))
    );
    parser.addOption(lineOption);
    QCommandLineOption gitOption(
        QStringList() << QString(QLL("git")),
        QString(QLL("Formats only the lines that the git <range> changed, in each "
            "source file it changed: two revisions in one argument (\"HEAD~ HEAD\"), "
            "or any range git diff takes (HEAD~...HEAD); a single revision such as "
            "HEAD~ means HEAD~...HEAD. A <range> that starts with ! names the git "
            "command instead, such as !diff or \"!diff --cached\", for changes not "
            "committed yet. Cannot run with -L.")),
        QString(QLL("range"))
    );
    parser.addOption(gitOption);
    QCommandLineOption dirOption(
        QStringList() << QString(QLL("dir")),
        QString(QLL("Formats the source files under <path>, a directory with or "
            "without a trailing slash; may be given more than once.")),
        QString(QLL("path"))
    );
    parser.addOption(dirOption);
    QCommandLineOption checkOption(
        QStringList() << QString(QLL("check")),
        QString(QLL("Writes nothing, only tells which files need formatting."))
    );
    parser.addOption(checkOption);
    QCommandLineOption rulesOption(
        QStringList() << QString(QLL("rules")),
        QString(QLL("Runs only the comma-separated rules of <names>.")),
        QString(QLL("names"))
    );
    parser.addOption(rulesOption);
    QCommandLineOption configOption(
        QStringList() << QString(QLL("c")) << QString(QLL("config")),
        QString(QLL("Sets <setting> (<section>.<key>=<value>, the name in any case) over "
            "the .formatrc files; may be given more than once.")),
        QString(QLL("setting"))
    );
    parser.addOption(configOption);
    QCommandLineOption configFileOption(
        QStringList() << QString(QLL("config-file")),
        QString(QLL("Reads the settings of <file> in place of every .formatrc file.")),
        QString(QLL("file"))
    );
    parser.addOption(configFileOption);
    QCommandLineOption configAddOption(
        QStringList() << QString(QLL("config-add")),
        QString(QLL("Reads the settings of <file> over the .formatrc files, overriding "
            "only the keys it sets; may be given more than once.")),
        QString(QLL("file"))
    );
    parser.addOption(configAddOption);
    QCommandLineOption anyCommentOption(
        QStringList() << QString(QLL("any-comment")),
        QString(QLL("Rewraps every comment that leaves room unused, not only the "
            "ones past the limit; the same as -c comments.target=any, for the "
            "paths named after it until the next comment option."))
    );
    parser.addOption(anyCommentOption);
    QCommandLineOption noCommentOption(
        QStringList() << QString(QLL("no-comment"))
            << QString(QLL("no-comments")),
        QString(QLL("Turns off every comment change; the same as "
            "-c comments.target=none, for the paths named after it until the "
            "next comment option."))
    );
    parser.addOption(noCommentOption);
    QCommandLineOption anyCodeOption(
        QStringList() << QString(QLL("any-code")),
        QString(QLL("Lays the code out anew, not keeping the line breaks it already "
            "has; the same as -c structure.target=any."))
    );
    parser.addOption(anyCodeOption);
    QCommandLineOption rewriteOption(
        QStringList() << QString(QLL("rewrite")) << QString(QLL("anything")),
        QString(QLL("Lays out the code and wraps the comments anew; the same as "
            "--any-comment and --any-code together."))
    );
    parser.addOption(rewriteOption);
    QCommandLineOption listRulesOption(
        QStringList() << QString(QLL("list-rules")),
        QString(QLL("Lists the rules, and exits."))
    );
    parser.addOption(listRulesOption);
    QCommandLineOption jobsOption(
        QStringList() << QString(QLL("j")) << QString(QLL("jobs")),
        QString(QLL("Formats up to <count> files at once; one per CPU core by default.")),
        QString(QLL("count"))
    );
    parser.addOption(jobsOption);
    QCommandLineOption runnerOption(
        QStringList() << QString(QLL("runner")),
        QString(QLL("Spreads the files with <kind>: %1; %2 by default."))
            .arg(FormatRunner::kinds().join(QString(QLL(", "))))
            .arg(FormatRunner::defaultKind()),
        QString(QLL("kind"))
    );
    parser.addOption(runnerOption);
    QCommandLineOption includeOption(
        QStringList() << QString(QLL("I")) << QString(QLL("i")),
        QString(QLL("Looks for the headers that quoted includes name in <dir> too, after "
            "the file's own folder; may be given more than once.")),
        QString(QLL("dir"))
    );
    parser.addOption(includeOption);
    QCommandLineOption projectOption(
        QStringList() << QString(QLL("p")) << QString(QLL("project")),
        QString(QLL("Formats the sources and headers that the qmake project <file> "
            "lists, and those of the projects it holds, with its include folders, "
            "and skips the ones the ignore files leave out; may be given more "
            "than once.")),
        QString(QLL("file"))
    );
    parser.addOption(projectOption);
    QCommandLineOption specsOption(
        QStringList() << QString(QLL("specs")),
        QString(QLL("Reads each --project for each qmake spec of the comma-separated "
            "<names>, which pick the platform scopes, and formats a file that "
            "several of them list once; may be given more than once. The spec "
            "of the platform the tool runs on by default.")),
        QString(QLL("names"))
    );
    parser.addOption(specsOption);
    QCommandLineOption qmakeOption(
        QStringList() << QString(QLL("qmake")),
        QString(QLL("Reads each --project with the qmake at <path>; the one beside the "
            "tool by default, else the one on the PATH.")),
        QString(QLL("path"))
    );
    parser.addOption(qmakeOption);
    QCommandLineOption skipIgnoredOption(
        QStringList() << QString(QLL("skip-ignored")),
        QString(QLL("Skips each named path that the ignore files leave out, without a "
            "word, instead of formatting it."))
    );
    parser.addOption(skipIgnoredOption);
    QCommandLineOption agentOption(
        QStringList() << QString(QLL("ai")),
        QString(QLL("Asks the agent that runs the tool for the changes only it can "
            "make, as #: lines on the standard error, waits for q on the "
            "standard input, then formats each file it changed again."))
    );
    parser.addOption(agentOption);
    QCommandLineOption headlessOption(
        QStringList() << QString(QLL("headless")),
        QString(QLL("Asks nothing: formats a named path that the ignore files leave "
            "out without a warning."))
    );
    parser.addOption(headlessOption);
    QCommandLineOption silentOption(
        QStringList() << QString(QLL("silent")),
        QString(QLL("Suppresses progress, warnings, and other nonfatal output."))
    );
    parser.addOption(silentOption);
    QCommandLineOption diagnoseOption(
        QStringList() << QString(QLL("diagnose")),
        QString(QLL("Reports rules that change the formatted result again."))
    );
    parser.addOption(diagnoseOption);
    QCommandLineOption verboseOption(
        QStringList() << QString(QLL("verbose")),
        QString(QLL("Report additional formatting warnings."))
    );
    parser.addOption(verboseOption);
    QCommandLineOption workerOption(
        QStringList() << QString(QLL("worker")),
        QString(QLL("Prints the results for a parent format process (internal)."))
    );
    parser.addOption(workerOption);
    QCommandLineOption pathConfigOption(
        QStringList() << QString(QLL("path-config")),
        QString(QLL("Applies <setting> to the files under the encoded path (internal).")),
        QString(QLL("path-setting"))
    );
    parser.addOption(pathConfigOption);
    QCommandLineOption snapshotOption(
        QStringList() << QString(QLL("snapshot-manifest")),
        QString(QLL("Reads the parent formatting run's file snapshots (internal).")),
        QString(QLL("file"))
    );
    parser.addOption(snapshotOption);
    parser.addPositionalArgument(
        QString(QLL("paths")),
        QString(QLL("The files, and the directories (ending with / or \\), to format.")),
        QString(QLL("[paths...]"))
    );
    parser.process(app);
    formatModes.setIf(parser.isSet(diagnoseOption), FormatDiagnosePending);
    formatModes.setIf(parser.isSet(silentOption), FormatSilent);
    logger.setSilent(formatModes.isSilent() && ! parser.isSet(workerOption));
    if (formatModes.isDiagnosePending() || formatModes.isSilent()) {
        formatInstallMessageFilter();
    }

    // Hands the agent the usage instructions of agent mode before any other
    // line, since they say how to handle each line.
    FormatAgentGuides guides;
    // Writes agent instructions once from the coordinator
    // process in `--ai` mode.
    if (parser.isSet(agentOption) && ! parser.isSet(workerOption)) {
        const QString usage = guides.writeUsage();
        // Prints the usage guide location immediately when write succeeded.
        if ( ! usage.isEmpty()) {
            logger.logDiagnostic(
                QString(QLL("Read this tool's usage instructions at: \"%1\""))
                    .arg(usage)
            );
        }
    }

    // Selects the rules.
    Formatter formatter;
    QString error;
    QStringList rules;
    // Splits comma-separated `--rules` names when the user specified a subset.
    if (parser.isSet(rulesOption)) {
        rules = parser.value(rulesOption).split(
            QLatin1Char(','),
            QString::SkipEmptyParts
        );
    }
    // Fails fast when any `--rules` name is unrecognized.
    if ( ! formatter.selectRules(rules, &error)) {
        logger.logError(error);
        return ExitError;
    }
    // Prints registered rule names and summaries then exits on `--list-rules`.
    if (parser.isSet(listRulesOption)) {
        const QList<const FormatRule * > all = formatter.rules();
        // Lists one rule per output line in canonical execution order.
        const int allCount = all.size();
        for (int i = 0; i < allCount; ++i) {
            logger.logLine(
                all.at(i)->name()
                    + QLatin1Char('\t')
                    + all.at(i)->summary()
            );
        }
        return ExitClean;
    }

    // Reads the settings over the `.formatrc` files; a short `-c=<setting>`
    // hands its `=` on as the first character of the value.
    FormatConfig config;
    // Loads parent process snapshots when running as `--worker`.
    if (parser.isSet(snapshotOption)) {
        QFile manifest(parser.value(snapshotOption));
        // Restricts snapshot manifests to worker processes and checks I/O.
        if ( ! parser.isSet(workerOption)
            || ! manifest.open(QIODevice::ReadOnly)
        ) {
            logger.logError(QString(
                QLL("cannot read the formatting snapshot manifest")
            ));
            return ExitError;
        }
        QDataStream input(&manifest);
        input >> config.scheduledFiles
            >> config.snapshots
            >> config.fileLineSpecs
            >> config.lineSpecs;
        // Aborts on corrupt or truncated serialized manifest data.
        if (input.status() != QDataStream::Ok) {
            logger.logError(QString(
                QLL("invalid formatting snapshot manifest")
            ));
            return ExitError;
        }
        config.snapshotManifest = parser.value(snapshotOption);
    }
    config.file = logicalPath(parser.value(configFileOption));
    config.adds = logicalPaths(parser.values(configAddOption));
    const QStringList includes = logicalPaths(parser.values(includeOption));
    // Normalizes each `-I` include directory to an absolute cleaned path.
    const int includesCount = includes.size();
    for (int i = 0; i < includesCount; ++i) {
        config.includePaths << QDir::cleanPath(
            QFileInfo(includes.at(i)).absoluteFilePath()
        );
    }

    // Learns the files and include folders of each project from qmake.
    const QStringList projects = logicalPaths(parser.values(projectOption));
    const QString qmake = parser.isSet(qmakeOption)
        ? logicalPath(parser.value(qmakeOption)) : defaultQmake();
    QStringList specs;
    const QStringList specLists = parser.values(specsOption);
    // Collects comma-separated `--specs` names in order without duplicates.
    const int specListsCount = specLists.size();
    for (int i = 0; i < specListsCount; ++i) {
        const QStringList names = specLists.at(i).split(
            QLatin1Char(','),
            QString::SkipEmptyParts
        );
        // Trims each spec name and appends previously unseen entries.
        const int namesCount = names.size();
        for (int k = 0; k < namesCount; ++k) {
            const QString name = names.at(k).trimmed();
            // Deduplicates non-empty qmake spec names.
            if ( ! name.isEmpty() && ! specs.contains(name)) {
                specs << name;
            }
        }
    }
    // Defaults to the host compiler spec when `--specs` is omitted.
    if (specs.isEmpty()) {
        specs << runtimeSpec();
    }
    FormatProjectFiles projectFiles;
    FormatProjectReader reader(
        &projectFiles,
        projects,
        qmake,
        specs
    );
    // Reads the primary spec synchronously so CLI project errors fail early.
    if ( ! projects.isEmpty() && ! reader.readSpec(0, &error)) {
        logger.logError(error);
        return ExitError;
    }
    // Finishes project discovery immediately or reads remaining specs now.
    if (projects.isEmpty() || specs.size() == 1) {
        projectFiles.finish();
    } else {
        // Parses secondary `--specs` project configurations and fails on error.
        reader.readFrom(1);
        // Stops cleanly if qmake reported an error on a secondary spec.
        if ( ! reader.error().isEmpty()) {
            logger.logError(reader.error());
            return ExitError;
        }
    }
    const QStringList projectFolders = projectFiles.includePaths();
    // Merges project include folders discovered by qmake after `-I` paths.
    const int projectFoldersCount = projectFolders.size();
    for (int i = 0; i < projectFoldersCount; ++i) {
        // Appends unseen include folders from project discovery.
        if ( ! config.includePaths.contains(projectFolders.at(i))) {
            config.includePaths << projectFolders.at(i);
        }
    }
    const QStringList assignments = parser.values(configOption);
    // Normalizes `-c=...` spellings by stripping any leading `=` separator.
    const int assignmentsCount = assignments.size();
    for (int i = 0; i < assignmentsCount; ++i) {
        QString assignment = assignments.at(i);
        // Strips leading `=` introduced by `-c=key=value` short syntax.
        if (assignment.startsWith(QLatin1Char('='))) {
            assignment.remove(0, 1);
        }
        config.assignments << assignment;
    }
    // Sets the run's comment target from the last comment option on the line.
    QList<QStringList > positionalCommentTargets;
    QStringList lastCommentTarget;
    readCommentTargetOptions(
        argc,
        argv,
        parser.positionalArguments().size(),
        &positionalCommentTargets,
        &lastCommentTarget
    );
    config.assignments << lastCommentTarget;
    // Expands `--any-code` or `--rewrite` to `structure.target=any`.
    if (parser.isSet(anyCodeOption) || parser.isSet(rewriteOption)) {
        config.assignments << QString(QLL("structure.target=any"));
    }
    // Reads the path-scoped settings that a parent `--worker` process sent.
    const QStringList pathConfigs = parser.values(pathConfigOption);
    const int pathConfigsCount = pathConfigs.size();
    for (int i = 0; i < pathConfigsCount; ++i) {
        const QString entry = pathConfigs.at(i);
        const int colon = entry.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            continue;
        }
        const QString path = QString::fromUtf8(
            QByteArray::fromHex(entry.left(colon).toLatin1())
        );
        config.pathAssignments[path] << entry.mid(colon + 1);
    }

    // Checks the settings once, before any file is read.
    Config::Parser configCheck(FormatFileConfig::schema());
    // Validates explicit config files and `-c` overrides before discovery.
    if (( ! config.file.isEmpty()
            && ! configCheck.readFile(config.file, &error)
        )
        || ! FormatFileConfig::readConfig(
            &configCheck,
            config,
            QString(),
            &error
        )
    ) {
        logger.logError(error);
        return ExitError;
    }

    // Collects the files: every path named on the command line counts, and a
    // folder's files are the ones its ignore files keep.
    IgnoreParser ignores;
    ignores.addIgnoreFileName(QString(QLL(".formatignore")));
    QStringList folders;
    const QStringList dirs = logicalPaths(parser.values(dirOption));
    // Validates `--dir` paths as existing directories and registers them.
    const int dirsCount = dirs.size();
    for (int i = 0; i < dirsCount; ++i) {
        // Aborts if an explicit `--dir` argument does not name a directory.
        if ( ! QFileInfo(dirs.at(i)).isDir()) {
            logger.logError(QString(QLL("not a directory: %1"))
                .arg(QDir::fromNativeSeparators(dirs.at(i))));
            return ExitError;
        }
        folders << dirs.at(i);
    }
    QStringList files;
    const QStringList paths = logicalPaths(parser.positionalArguments());
    // Classifies positional arguments into explicit directories or files.
    const int pathsCount = paths.size();
    for (int i = 0; i < pathsCount; ++i) {
        const QString & path = paths.at(i);
        // Handles trailing-slash directory arguments separately from files.
        if (isDirectorySpelling(path)) {
            QString dir = path;
            dir.chop(1);
            // Fails when a trailing-slash directory argument does not exist.
            if ( ! QFileInfo(dir.isEmpty() ? path : dir).isDir()) {
                logger.logError(QString(QLL("not a directory: %1"))
                    .arg(QDir::fromNativeSeparators(path)));
                return ExitError;
            }
            const QString folder = dir.isEmpty() ? path : dir;
            folders << folder;
            const QStringList & scoped = positionalCommentTargets.at(i);
            if ( ! scoped.isEmpty()) {
                config.pathAssignments.insert(
                    QDir::cleanPath(QFileInfo(folder).absoluteFilePath()),
                    scoped
                );
            }
            continue;
        }
        const QFileInfo info(path);
        // Requires bare directory paths without `/` to pass `--dir` or `/`.
        if (info.isDir()) {
            logger.logError(QString(QLL("is a directory, end it with / or pass --dir: %1"))
                       .arg(QDir::fromNativeSeparators(path)));
            return ExitError;
        }
        files.append(path);
        const QStringList & scoped = positionalCommentTargets.at(i);
        if ( ! scoped.isEmpty()) {
            config.pathAssignments.insert(
                QDir::cleanPath(QFileInfo(path).absoluteFilePath()),
                scoped
            );
        }
        ignores.addExplicitPath(path);
    }
    QHash<QString, FormatFileConfig > sourceSettings;
    // Seeds ignore traversal caches along each explicitly named directory.
    const int foldersCount = folders.size();
    for (int i = 0; i < foldersCount; ++i) {
        ignores.addExplicitPath(folders.at(i));
    }

    // Reads the lines that the `--git` range changed.
    QHash<QString, QStringList > gitLineSpecs;
    // Resolves changed file line ranges from git when `--git` is specified.
    if (parser.isSet(gitOption)) {
        // Rejects simultaneous `--git` and `-L` since `--git` sets line specs.
        if (parser.isSet(lineOption)) {
            logger.logError(QString(QLL("--git cannot run with -L: the range picks the "
                                        "lines")));
            return ExitError;
        }
        // Queries changed diff hunks via `git` and fails on git errors.
        if ( ! readGitChanges(
            gitDiffArguments(parser.value(gitOption)),
            &gitLineSpecs,
            &error
        )) {
            logger.logError(error);
            return ExitError;
        }
    }

    // Skips each named path that the ignore files leave out, when asked to.
    if (parser.isSet(skipIgnoredOption)) {
        QStringList keptFiles;
        // Drops explicitly named files matched by `.formatignore`/`.gitignore`.
        const int filesCount = files.size();
        for (int i = 0; i < filesCount; ++i) {
            // Keeps files not matched by any exclusion rule.
            if (ignores.excludingRule(files.at(i), false).isEmpty()) {
                keptFiles << files.at(i);
            }
        }
        QStringList keptFolders;
        // Drops explicitly named folders matched by active ignore rules.
        const int foldersTotal = folders.size();
        for (int i = 0; i < foldersTotal; ++i) {
            // Keeps directories not excluded by active ignore patterns.
            if (ignores.excludingRule(folders.at(i), true).isEmpty()) {
                keptFolders << folders.at(i);
            }
        }
        const bool named = ! files.isEmpty() || ! folders.isEmpty();
        files = keptFiles;
        folders = keptFolders;
        // Exits cleanly when `--skip-ignored` filtered away all named paths.
        if (named && files.isEmpty() && folders.isEmpty()) {
            return ExitClean;
        }
    }

    // Warns about each named path that the ignore files leave out, and asks
    // whether to format it anyway.
    if ( ! parser.isSet(headlessOption)
        && ! parser.isSet(workerOption)
        && ! parser.isSet(skipIgnoredOption)
    ) {
        QStringList named = files;
        named << folders;
        int excluded = 0;
        // Warns on each explicitly requested path covered by an ignore rule.
        const int namedCount = named.size();
        for (int i = 0; i < namedCount; ++i) {
            const QString rule = ignores.excludingRule(
                named.at(i),
                QFileInfo(named.at(i)).isDir()
            );
            // Emits a warning showing the ignore rule that excludes `named[i]`.
            if ( ! rule.isEmpty()) {
                logger.logWarning(QString(QLL("%1 is left out by the ignore rule %2"))
                                  .arg(
                                      QDir::fromNativeSeparators(named.at(i)),
                                      rule
                                  ));
                ++excluded;
            }
        }
        // Asks with a `#:` line in agent mode, where only those lines ask.
        QString question = QString(QLL("Format the named paths that the ignore files leave "
                                       "out anyway?"));
        // Prefixes the prompt with `#: ` when interactive in `--ai` mode.
        if (parser.isSet(agentOption)) {
            question.prepend(QLL("#: "));
        }
        // Confirms formatting ignored paths or aborts when user declines.
        if (excluded > 0 && ! console.confirm(question)) {
            logger.logError(QString(QLL("stopped: a named path is left out by the ignore "
                                        "files")));
            return ExitError;
        }
    }
    // Walks each requested directory and adds matching source files.
    const int foldersSize = folders.size();
    for (int i = 0; i < foldersSize; ++i) {
        const QString root = QDir::cleanPath(folders.at(i));
        const QStringList found = ignores.findFiles(
            root,
            QStringList() << QString(QLL("*"))
        );

        // Names the files the way the folder was named on the command line.
        const QString absolute = QDir::cleanPath(
            QFileInfo(root).absoluteFilePath()
        );
        // Filters discovered files against `[General] extensions`.
        const int foundCount = found.size();
        for (int f = 0; f < foundCount; ++f) {
            bool matches = false;
            // Evaluates source extension matchers and fails on config errors.
            if ( ! matchesSource(
                found.at(f),
                config,
                &sourceSettings,
                &matches,
                &error
            )) {
                logger.logError(error);
                return ExitError;
            }
            // Appends matching paths preserving the CLI folder prefix form.
            if (matches) {
                files.append(root + found.at(f).mid(absolute.size()));
            }
        }
    }

    // Adds the projects' files that the ignore files keep.
    const QStringList projectSources = keptProjectFiles(
        projectFiles.takeUnparsed(false),
        &ignores,
        files
    );
    // Filters unignored `--project` files against source extension rules.
    const int projectSourcesCount = projectSources.size();
    for (int i = 0; i < projectSourcesCount; ++i) {
        bool matches = false;
        // Evaluates `[General] extensions` for each discovered project file.
        if ( ! matchesSource(
            projectSources.at(i),
            config,
            &sourceSettings,
            &matches,
            &error
        )) {
            logger.logError(error);
            return ExitError;
        }
        // Enqueues matching source and header files from qmake projects.
        if (matches) {
            files << projectSources.at(i);
        }
    }

    // Adds each source file that the `--git` range changed and the ignore
    // files keep; a worker formats only the files its parent hands it.
    if ( ! parser.isSet(workerOption)) {
        QStringList changed = gitLineSpecs.keys();
        changed.sort();
        QStringList sources;
        // Filters changed git files by extension configuration.
        const int changedCount = changed.size();
        for (int i = 0; i < changedCount; ++i) {
            bool matches = false;
            // Checks `[General] extensions` for each modified file in diff.
            if ( ! matchesSource(
                changed.at(i),
                config,
                &sourceSettings,
                &matches,
                &error
            )) {
                logger.logError(error);
                return ExitError;
            }
            // Collects modified source paths eligible for formatting.
            if (matches) {
                sources << changed.at(i);
            }
        }
        files << keptProjectFiles(sources, &ignores, files);
    }
    // Exits cleanly when `--git` produced no modified source files.
    if (files.isEmpty()
        && folders.isEmpty()
        && projects.isEmpty()
        && parser.isSet(gitOption)
    ) {
        return ExitClean;
    }
    // Exits cleanly when `--project` specs contained no matching sources.
    if (files.isEmpty()
        && folders.isEmpty()
        && ! projects.isEmpty()
        && projectFiles.isFinished()
    ) {
        return ExitClean;
    }
    // Reports usage error when no inputs, folders, or projects were given.
    if (files.isEmpty() && folders.isEmpty() && projects.isEmpty()) {
        logger.logError(QString(QLL("no files given; see --help")));
        return ExitError;
    }

    // Reads the run's options.
    FormatOptions options;
    options.lineSpecs = parser.isSet(snapshotOption)
        ? config.lineSpecs : parser.values(lineOption);
    options.git = parser.value(gitOption);
    options.fileLineSpecs = parser.isSet(snapshotOption) ? config.fileLineSpecs
                                                         : gitLineSpecs;
    options.rules = rules;
    options.config = config;
    options.config.verbose = parser.isSet(verboseOption);
    options.check = parser.isSet(checkOption);
    options.agent = parser.isSet(agentOption);
    // Rejects combining `--ai` agent edits with read-only `--check`.
    if (options.agent && options.check) {
        logger.logError(QString(QLL("--ai cannot run with --check: the agent's lines are the "
                                    "ones the tool writes")));
        return ExitError;
    }
    // Parses positive integer `-j` / `--jobs` worker concurrency limit.
    if (parser.isSet(jobsOption)) {
        bool ok = false;
        options.jobs = parser.value(jobsOption).toInt(&ok);
        // Rejects non-numeric or non-positive worker concurrency values.
        if ( ! ok || options.jobs < 1) {
            logger.logError(QString(QLL("not a job count: %1"))
                .arg(parser.value(jobsOption)));
            return ExitError;
        }
    }
    QScopedPointer<FormatRunner > runner(
            FormatRunner::create(
                parser.value(runnerOption),
                &formatter,
                options
            ));
    FormatLogListener listener(
        &logger,
        &output,
        options.check,
        parser.isSet(workerOption)
    );
    // Aborts when `--runner` selects an unknown or disabled backend kind.
    if (runner.isNull()) {
        logger.logError(
            QString(QLL("unknown runner: %1 (this build has: %2)")).arg(
                parser.value(runnerOption),
                FormatRunner::kinds().join(QString(QLL(", ")))
            )
        );
        return ExitError;
    }

    // Formats the files after every project spec has supplied its files.
    runner->setListener(&listener);
    QList<FormatFileResult > results = qMove(runner->run(files));
    // Exits immediately once `--worker` finishes encoding child results.
    if (parser.isSet(workerOption)) {
        return ExitClean;
    }

    int code = listener.code;
    // Elevates exit status to error if async project parsing failed.
    if ( ! reader.error().isEmpty()) {
        logger.logError(reader.error());
        code = ExitError;
    }

    // Asks the agent for what only it can change, and formats each file it
    // changed again, until no file it was asked about changes; each round
    // replaces the prompt files of the one before.
    bool answered = false;
    // Prompts agent rounds until no files change or no requests remain.
    while (options.agent) {
        guides.removePrompts();
        QStringList asked;
        const QString requests = agentRequests(results, &guides, &asked);
        // Exits agent loop once formatting produces no remaining requests.
        if (asked.isEmpty()) {
            break;
        }
        QList<QByteArray > before;
        // Snapshots bytes of each requested file before handing off to agent.
        const int askedCount = asked.size();
        for (int i = 0; i < askedCount; ++i) {
            before << readFile(asked.at(i));
        }
        output.flush();
        QElapsedTimer waitTimer;
        waitTimer.start();
        console.page(
            requests + QLL("#: Handle every request above, then type q.\n")
        );
        aiWaitMs += waitTimer.elapsed();
        answered = true;
        QStringList changed;
        // Identifies which requested files the agent actually modified.
        const int askedTotal = asked.size();
        for (int i = 0; i < askedTotal; ++i) {
            // Re-formats only files whose content changed since snapshot.
            if (readFile(asked.at(i)) != before.at(i)) {
                changed << asked.at(i);
            }
        }
        // Stops if the agent made no edits during the prompt round.
        if (changed.isEmpty()) {
            break;
        }
        results = qMove(runner->run(changed));
        code = qMax(code, listener.code);
    }

    // Removes the agent's files once it quit the tool; a run that asked it
    // nothing keeps them for it to read (see `FormatAgentGuides`).
    if (answered) {
        guides.remove();
    }
    // Reports total elapsed time from launch, excluding agent
    // wait in --ai mode.
    {
        int errorCount = 0;
        int warningCount = 0;
        const int resultsCount = results.size();
        for (int i = 0; i < resultsCount; ++i) {
            if ( ! results.at(i).error.isEmpty()) {
                ++errorCount;
            }
            const int issuesCount = results.at(i).issues.size();
            for (int k = 0; k < issuesCount; ++k) {
                if (results.at(i).issues.at(k).isError) {
                    ++errorCount;
                }
            }
            warningCount += results.at(i).warnings.size();
        }
        const qint64 totalMs = launchTimer.elapsed() - (options.agent ? aiWaitMs
                                                                      : 0);
        QString line = QString(QLL("#: formatted with %1 error(s) and %2 warning(s) in duration %3"))
            .arg(errorCount)
            .arg(warningCount)
            .arg(
                QElapsedTimer::toStringLabel(
                    totalMs,
                    QElapsedTimer::FormatFlags(
                        QElapsedTimer::Precise | QElapsedTimer::ForceEnglish
                    )
                )
            );
        if (options.agent) {
            line += QString(QLL(" (AI took %1)"))
                .arg(
                    QElapsedTimer::toStringLabel(
                        aiWaitMs,
                        QElapsedTimer::FormatFlags(
                            QElapsedTimer::Precise | QElapsedTimer::ForceEnglish
                        )
                    )
                );
        }
        logger.logLine(line);
    }
    return code;
}
