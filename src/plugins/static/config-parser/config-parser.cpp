// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./config-parser.h"

#include "./config-condition.h"
#include "./config-escape.h"
#include "./config-numbers.h"
#include "./config-object.h"
#include "./config-regexp.h"
#include "./config-scanner.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>

/*!
    @namespace Config
    @internal

    Reads a tool's settings files: Scanner finds them from a project's root
    down, and Parser reads them, checking each value against the Schema the
    tool gives, made of Section, Key, and ValueMatcher
    (such as Word or AnySpace).
*/

/*!
    @class Config::Parser
    @internal

    Reads a tool's settings: `.ini` files (sections and keys in any case) and
    `<section>.<key>=<value>` assignments, each overriding what came before,
    checked against the tool's Config::Schema. readLevels() reads the files
    that Config::Scanner finds level by level.

    ```ini
    [Comments]
    wrapMax = 80
    ```
*/

/*!
    Builds the parser of the settings @a schema lists, each at its default,
    and each key that extends another one following that key.
*/
Config::Parser::Parser(const QRef<const Config::Schema > & schema)
    : m_schema(schema), m_context(Q_NULLPTR)
{
    this->init();
}

void Config::Parser::init()
{
    // Skip default population when no schema descriptor was provided.
    if (this->m_schema.isNull()) {
        return;
    }
    // Initialize every non-extending schema key to its static default value.
    const int sectionsCount = this->m_schema->sections().size();
    for (int s = 0; s < sectionsCount; ++s) {
        const QList<Config::Key > & keys =
            this->m_schema->sections().at(s).keys();
        // Seed defaults for standalone keys, leaving extending keys dynamic.
        const int keysCount = keys.size();
        for (int k = 0; k < keysCount; ++k) {
            // Insert root keys whose defaults do not inherit from another key.
            if (keys.at(k).extends.isEmpty()) {
                this->m_settings.values.insert(
                    keys.at(k).name,
                    keys.at(k).defaultValue
                );
            }
        }
    }
}

/*!
    Destroys the parser.
*/
Config::Parser::~Parser()
{
}

namespace {

/*!
    Builds a fallback schema when a parser has none.
*/
Q_GLOBAL_STATIC(Config::Schema, emptySchema)

} // namespace

/*!
    Builds the schema this parser checks against, or an empty schema
    when none was given.
*/
const Config::Schema &Config::Parser::schema() const
{
    return this->m_schema ? *this->m_schema : *emptySchema();
}

namespace {

/*!
    Tells whether the trimmed line @a line holds nothing to read: it is empty,
    or a comment, which starts with `;` or `#`.
*/
static bool isBlankOrComment(const QByteArray & line)
{
    return line.isEmpty() || line.startsWith(';') || line.startsWith('#');
}

/*!
    Describes what one scan of an `.ini` line finds outside of double quotes,
    where a `\` takes the character after it along (see scanLine()).
*/
struct LineScan
{
    /// Places the line's first `=`, or -1 for a line without one.
    int equals;
    /// Places the `;` that starts the line's comment, else the line's size.
    int comment;
    /// Tells that a value in double quotes is still open at the line's end.
    bool inQuotes;
    /// Tells that the line ends in a `\`, alone or before its line feed.
    bool escapedEnd;
    /// Counts the `{` less the `}` that stand outside double quotes.
    int braces;
};

/*!
    Scans the `.ini` line @a line for its `=`, its comment, an open value in
    double quotes, and an escaped line break; hence each reader of a line
    takes them the same way.
*/
static LineScan scanLine(const QByteArray & line)
{
    LineScan scan = { -1, int(line.size()), false, false, 0 };
    // Scan bytes left to right for unquoted `=`, comments, and escapes.
    const int lineCount = line.size();
    for (int i = 0; i < lineCount; ++i) {
        const char c = line.at(i);
        // Handle escapes, quotes, braces, first separator `=`, and comments.
        if (c == '\\') {
            // Detect trailing backslash line continuations
            // before skipping escaped byte.
            if (i + 1 >= line.size()
                || (line.at(i + 1) == '\n'
                    && i + 2 >= line.size()
                )
            ) {
                scan.escapedEnd = true;
                break;
            }
            ++i;
        } else if (c == '"') {
            // Toggle quoted-string tracking when crossing unescaped quotes.
            scan.inQuotes = ! scan.inQuotes;
        } else if ( ! scan.inQuotes && (c == '{' || c == '}')) {
            // Counts braces that stay open past the line's end.
            scan.braces += c == '{' ? 1 : -1;
        } else if (c == '=' && ! scan.inQuotes && scan.equals < 0) {
            // Record the first unquoted assignment delimiter.
            scan.equals = i;
        } else if (c == ';' && ! scan.inQuotes) {
            // Stop scanning where an inline comment starts outside quotes.
            scan.comment = i;
            break;
        }
    }
    return scan;
}

/*!
    Tells whether the `.ini` line @a line goes on in the next one, as `.ini`
    files take it: a value in double quotes goes on past a line break, a line
    that ends in a `\` (an escaped line break) goes on too, and a line that
    stands in `{` while no `}` closes it yet goes on as well (see
    bracedValue()). A `;`
    outside double quotes starts a comment, which ends the line, and a line
    that starts with `;` or `#` is a comment as a whole, which never goes on.
*/
static bool continuesOnNextLine(const QByteArray & line)
{
    // Blank lines and pure comment lines never splice onto subsequent lines.
    if (isBlankOrComment(line.trimmed())) {
        return false;
    }
    const LineScan scan = scanLine(line);
    return scan.escapedEnd
        || scan.braces > 0
        || (scan.comment == line.size()
            && scan.inQuotes
        );
}

/*!
    Builds the key or section name @a text of an `.ini` line, as `.ini`
    files spell one, in UTF-8: a `\` stands for a `/`, and `%<hex><hex>` or
    `%U<hex><hex><hex><hex>` for the character of that code.
*/
static QString iniKey(const QByteArray & text)
{
    QString key;
    QByteArray run;
    // Decode INI section or key path separators and `%XX` / `%UXXXX` escapes.
    const int textCount = text.size();
    for (int i = 0; i < textCount; ++i) {
        const char c = text.at(i);
        // Normalize backslashes in section or key names into forward slashes.
        if (c == '\\') {
            run += '/';
            continue;
        }
        // Copy non-escape bytes verbatim into the pending UTF-8 slice.
        if (c != '%' || i + 1 >= text.size()) {
            run += c;
            continue;
        }

        // Takes a `%` code only when each of its characters is a hexadecimal
        // digit, with no sign, prefix, or space; else the `%` stays as it is.
        const bool wide = text.at(i + 1) == 'U';
        const int digits = wide ? 4 : 2;
        const int first = i + (wide ? 2 : 1);
        uint code = 0;
        int read = 0;
        // Keep `%` literal unless all expected hex digits parse cleanly.
        if ( ! Config::Escape::readDigits(
            QString::fromLatin1(text.mid(first, digits)),
            0,
            16,
            digits,
            &code,
            &read
        )) {
            run += '%';
            continue;
        }
        key += QString::fromUtf8(run);
        run.clear();
        key += QChar(ushort(code));
        i = first + digits - 1;
    }
    return key + QString::fromUtf8(run);
}

/*!
    Builds the value @a text of an `.ini` line (the bytes after its `=`),
    as `.ini` files spell one: the spaces around it drop out, a part in
    double quotes keeps its quotes and its text as written (see readLine(),
    which decodes a value all in quotes), and elsewhere a `\` starts an
    escape: `\a`, `\b`, `\f`, `\n`, `\r`, `\t`, `\v`, `\"`, `\?`, `\'`,
    `\\`, `\x<hex>...`, `\<octal>...`, an escaped line break (which drops
    out), or any other character (which drops out with it). A comma stays a
    plain character, and a value that starts with `@@` loses one `@`.
*/
static QString iniValue(const QByteArray & text)
{
    QString value;
    QByteArray run;
    bool inQuotes = false;
    int chopLimit = 0;
    int i = 0;
    // Skip leading horizontal spaces and tabs after `=`.
    const int textCount = text.size();
    while (i < textCount && (text.at(i) == ' ' || text.at(i) == '\t')) {
        ++i;
    }
    // Decode INI value escapes while preserving double-quoted spans verbatim.
    while (i < textCount) {
        const char c = text.at(i++);

        // Keeps a quoted part as written, quotes and escapes included.
        if (inQuotes || c == '"') {
            run += c;
            // Exit quotes on closing `"`, else keep
            // escaped chars inside quotes intact.
            if (c == '"') {
                inQuotes = ! inQuotes;
            } else if (c == '\\' && i < text.size()) {
                // Copy the byte following `\` inside
                // quotes without unescaping it.
                run += text.at(i++);
            }
            continue;
        }
        // Buffer ordinary unescaped characters before
        // decoding any backslash escape.
        if (c != '\\') {
            run += c;
            continue;
        }
        value += QString::fromUtf8(run);
        run.clear();
        // Drop a lone backslash trailing at the end of the line.
        if (i >= text.size()) {
            break;
        }
        const char escaped = text.at(i++);

        // Drops the UTF-8 character and continuation bytes after `\`.
        if (uchar(escaped) >= 0x80) {
            // Skip any UTF-8 continuation bytes belonging
            // to the dropped character.
            while (i < textCount && (uchar(text.at(i)) & 0xC0) == 0x80) {
                ++i;
            }
            chopLimit = value.size();
            continue;
        }
        char simple = 0;
        // Decode single-character INI escapes such as `\n` or `\t`.
        if (Config::Escape::simple(escaped, &simple)) {
            value += QLatin1Char(simple);
            chopLimit = value.size();
            continue;
        }
        const bool isHex = escaped == 'x';
        // Decode `\x...` hex or `\...` octal character escapes into UTF-16.
        if (isHex
            || Config::Escape::digitOf(QLatin1Char(escaped), 8) >= 0
        ) {
            // Reads every digit, an octal escape's first one included. A value
            // past U+10FFFF, which names no character, becomes U+FFFD.
            const int from = isHex ? i : i - 1;
            uint codePoint = 0;
            int read = 0;
            // Append the decoded scalar or replacement
            // character when digits parse.
            if (Config::Escape::readDigits(
                QString::fromLatin1(text),
                from,
                isHex ? 16 : 8,
                0,
                &codePoint,
                &read
            )) {
                Config::Escape::appendCodePoint(
                    &value,
                    Config::Escape::isCodePoint(codePoint) ? codePoint : 0xFFFD
                );
            }
            i = from + read;
        }
        chopLimit = value.size();
    }
    value += QString::fromUtf8(run);

    // Drops the spaces at the end of the value.
    int end = value.size();
    // Trim unescaped trailing spaces and tabs back to `chopLimit`.
    while (end > chopLimit
        && (value.at(end - 1) == QLatin1Char(' ')
            || value.at(end - 1) == QLatin1Char('\t')
        )
    ) {
        --end;
    }
    value.truncate(end);
    // Unescape doubled leading `@@` markers used for Qt INI compatibility.
    if (value.startsWith(QLL("@@"))) {
        value.remove(0, 1);
    }
    return value;
}

/*!
    Builds the value @a text of an `.ini` line that stands in `{` and `}`,
    which may run over several lines (see continuesOnNextLine()): each line
    is trimmed and they join with a space, the braces left out; any other
    value reads as it is.
*/
static QString bracedValue(const QString & text)
{
    const QString trimmed = text.trimmed();
    // Leaves values outside braces untouched.
    if (trimmed.size() < 2
        || ! trimmed.startsWith(QLatin1Char('{'))
        || ! trimmed.endsWith(QLatin1Char('}'))
    ) {
        return text;
    }
    QStringList parts;
    const QStringList lines = trimmed.mid(1, trimmed.size() - 2)
        .split(QLatin1Char('\n'));
    // Joins each line of the braces with a single space.
    const int linesCount = lines.size();
    for (int i = 0; i < linesCount; ++i) {
        const QString line = lines.at(i).trimmed();
        // Leaves out the empty lines around a braced value.
        if ( ! line.isEmpty()) {
            parts << line;
        }
    }
    return parts.join(QLatin1Char(' '));
}

} // namespace

namespace {

/*!
    @class FileParser
    @internal

    Reads a settings file and keeps each setting it stores, which the
    schema then answers for the reads that follow (see Parser::readFile()).
*/
class FileParser : public Config::Parser
{
    typedef Config::Parser super;
public:

    inline explicit FileParser(const QRef<const Config::Schema > & schema)
        : super(schema) {}

    /// The settings of the file read so far, in the order they came.
    QList<Config::Schema::StoredSetting > stored;

protected:

    inline bool append(
            const QString &name,
            const QString &shown,
            const QString &value,
            QString *error) Q_DECL_OVERRIDE_IL
    {
        if ( ! super::append(name, shown, value, error)) {
            return false;
        }
        this->stored.last().append = true;
        this->stored.last().value = value;
        return true;
    }

    inline void store(
            const QString & name,
            const QString & section,
            const QString & entry,
            const QString & value
        ) Q_DECL_OVERRIDE_IL
    {
        Config::Schema::StoredSetting setting;
        setting.name = name;
        setting.section = section;
        setting.entry = entry;
        setting.value = value;
        this->stored.append(setting);
        super::store(name, section, entry, value);
    }
};

} // namespace

/*!
    Reads the `.ini` file @a file over the settings so far; returns false,
    with @a error naming the file, for a key or a value that the
    schema does not take (see readData()).

    The schema keeps the settings a file gave at its size and last
    modification time, hence a run that reads a file once per file it
    formats parses it once only.
*/
bool Config::Parser::readFile(
        const QString & file,
        QString *error)
{
    const QString origin = QDir::fromNativeSeparators(file);
    const QFileInfo info(file);
    // Fail clearly when the named settings file does not exist on disk.
    if ( ! info.isFile()) {
        *error = QString(QLL("%1: no such settings file")).arg(origin);
        return false;
    }
    const QString path = info.absoluteFilePath();
    const qint64 size = info.size();
    const qint64 modified = info.lastModified().toMSecsSinceEpoch();
    bool kept = false;
    QSharedPointer<const Config::Schema::FileSettings > known
        = this->m_schema->settingsOfFile(path, size, modified, &kept);
    this->m_origin = QDir::cleanPath(path);
    if ( ! kept) {
        QFile input(file);
        // Fail when an existing settings file cannot be opened for reading.
        if ( ! input.open(QIODevice::ReadOnly)) {
            *error = QString(QLL("%1: cannot read the settings file")).arg(origin);
            return false;
        }
        FileParser parser(this->m_schema);
        const bool valid = parser.readData(&input, origin, error);
        QSharedPointer<Config::Schema::FileSettings > settings(
                new Config::Schema::FileSettings);
        settings->valid = valid;
        settings->settings = parser.stored;
        if ( ! valid) {
            settings->error = *error;
        }
        this->m_schema->keepFileSettings(path, size, modified, settings);
        known = settings;
    }
    // Repeats a read failure that this exact file gave before.
    if ( ! known->valid) {
        *error = known->error;
        return false;
    }
    // Replay additions against the list inherited by this particular reader.
    const int settingsTotal = known->settings.size();
    for (int i = 0; i < settingsTotal; ++i) {
        const Config::Schema::StoredSetting & setting =
            known->settings.at(i);
        if (setting.append) {
            if ( ! this->append(
                setting.name, setting.name, setting.value, error
            ))
            {
                *error = origin + QLL(": ") + *error;
                return false;
            }
        } else {
            this->store(
                setting.name, setting.section, setting.entry, setting.value
            );
        }
    }
    return true;
}

/*!
    Reads the `.ini` text @a data over the settings so far, line by line,
    naming @a origin in an error; returns false for a key or a value that
    the schema does not take.

    A line ends in a line feed, a carriage return and a line feed, or a lone
    carriage return alike. A line goes on in the next one only where `.ini`
    files take it so (see continuesOnNextLine()). A value keeps its commas
    as plain characters, with the spaces after them, whether or not it
    stands in double quotes.
*/
bool Config::Parser::readData(
        const QByteArray &data,
        const QString &origin,
        QString *error)
{
    this->m_origin = origin;
    // Leaves out the byte order mark that some editors write first.
    QByteArray text = data.startsWith("\xEF\xBB\xBF") ? data.mid(3) : data;
    text.replace("\r\n", "\n");
    text.replace('\r', '\n');
    QString section;
    QByteArray line;
    int from = 0;
    // Assemble logical INI lines across continuations and parse each statement.
    const int textCount = text.size();
    while (from < textCount) {
        // Takes the next line onto the ones the line before goes on in.
        int next = text.indexOf('\n', from);
        next = next < 0 ? text.size() : next + 1;
        line += text.mid(from, next - from);
        from = next;
        // Wait for the next physical line if quotes or trailing `\` stay open.
        if (continuesOnNextLine(line) && from < text.size()) {
            continue;
        }
        // Abort parsing immediately if any logical line fails validation.
        if ( ! this->readLine(line, &section, origin, error)) {
            return false;
        }
        line.clear();
    }
    return true;
}

/*!
    Reads the `.ini` text of @a device over the settings so far, as the
    readData() that reads a text does.
*/
bool Config::Parser::readData(
        QIODevice *device,
        const QString &origin,
        QString *error)
{
    return this->readData(device->readAll(), origin, error);
}

/*!
    Reads the `.ini` line @a line, under the section @a section (empty for
    the `[General]` one, which a section line in @a line changes), naming
    @a origin in an error.

    A key of an open section (see Config::Section::setOpen()) keeps its own
    spelling and each line it is given on, in order; any other key takes
    its value the way `.ini` files spell one (see iniValue()), and the
    latest line of a key wins. A value all in double quotes takes the
    escapes of a C++ string literal, as an assignment's does.

    A line that starts with `;` or `#` is a comment, and a `;` outside
    double quotes starts one, for every key. Any other line that is no
    section line and has no `<key> = <value>` is an error.
*/
bool Config::Parser::readLine(
        const QByteArray & line,
        QString *section,
        const QString & origin,
        QString *error)
{
    // Finds the line's `=` and its comment, outside double quotes.
    const QByteArray text = line.trimmed();
    // Ignore whitespace-only and comment lines.
    if (isBlankOrComment(text)) {
        return true;
    }
    const LineScan scan = scanLine(text);
    const int equals = scan.equals;
    const int end = scan.comment;

    // Rejects a line that is neither a whole section line nor a
    // `<key> = <value>` one.
    const bool isSection = text.startsWith('[');
    const int close = isSection ? text.indexOf(']') : -1;
    const bool isBad = isSection
        ? close < 0
            || close > end
            || ! text.mid(close + 1, end - close - 1).trimmed().isEmpty()
        : equals <= 0;
    // Report malformed section headers or missing `=` delimiters.
    if (isBad) {
        *error = QString(QLL("%1: not a %2 line: ")).arg(
            origin,
            isSection ? QString(QLL("[<section>]"))
                      : QString(QLL("<key> = <value>"))
        )
            + QString::fromUtf8(text.left(end).trimmed());
        return false;
    }

    // Starts a section.
    if (isSection) {
        *section = iniKey(text.mid(1, close - 1).trimmed());
        // Treat `[General]` symmetrically with
        // top-level entries outside sections.
        if (section->compare(QLL("General"), Qt::CaseInsensitive) == 0) {
            section->clear();
        }
        return true;
    }

    // Splits the key from its section, as a `/` in the key names a deeper one.
    QByteArray keyText = text.left(equals).trimmed();
    const bool isAppend = keyText.endsWith('+');
    if (isAppend) {
        keyText.chop(1);
        keyText = keyText.trimmed();
    }
    const QString path = (section->isEmpty() ? QString()
                                             : *section + QLatin1Char('/'))
        + iniKey(keyText);
    const int slash = path.lastIndexOf(QLatin1Char('/'));
    const QString sectionName = slash < 0 ? QString(QLL("General"))
                                          : path.left(slash);
    const QString key = path.mid(slash + 1);
    const QString name = sectionName + QLatin1Char('.') + key;
    const QString shown = QString(QLL("[%1] %2")).arg(sectionName, key);
    const QByteArray valueText = text.mid(equals + 1, end - equals - 1);
    QString value = this->m_schema->key(name).open
        ? QString::fromUtf8(valueText).trimmed() : iniValue(valueText);
    // Takes out the `{` and `}` of a value that runs over several lines.
    value = bracedValue(value);

    // Decodes a value all in double quotes.
    QString reason;
    // Unquote double-quoted string values and reject malformed C++ escapes.
    if ( ! Config::Escape::unquote(value, &value, &reason)) {
        *error = origin + QLL(": ") + shown + QLL(": ") + reason;
        return false;
    }
    // Validate and store the parsed key-value entry against the schema.
    if ( ! (isAppend ? this->append(name, shown, value, &reason)
                     : this->set(name, shown, value, &reason))) {
        *error = origin + QLL(": ") + reason;
        return false;
    }
    return true;
}

/*!
    @class Config::LayeredParser
    @internal

    Applies permanent and scoped groups of setting lines over a base parser.
    Scoped groups override permanent groups and are removed in reverse order.
*/

/*!
    @class Config::Lines
    @internal

    Stores the lines of one configuration layer.
*/

/*! Joins the setting lines with newlines for the `.ini` parser. */
QByteArray Config::Lines::text() const
{
    QByteArray result;
    // Concatenate stored config lines separated by single LF characters.
    const int linesCount = m_lines.size();
    for (int i = 0; i < linesCount; ++i) {
        // Insert a newline separator before every line after the first.
        if (i > 0) {
            result += '\n';
        }
        result += m_lines.at(i);
    }
    return result;
}

/*!
    Adds @a line without whitespace outside quoted values.
*/
void Config::Lines::appendCompact(const QByteArray &line)
{
    const QString input = QString::fromUtf8(line);
    QString compact;
    bool quoted = false;
    bool escaped = false;
    // Strip unquoted spaces while keeping whitespace and escapes inside quotes.
    const int inputCount = input.size();
    for (int i = 0; i < inputCount; ++i) {
        const QChar value = input.at(i);
        // Track quotes and escapes, else drop whitespace outside double quotes.
        if (quoted) {
            compact += value;
            // Clear escape flag, start a new escape,
            // or close the active quote span.
            if (escaped) {
                escaped = false;
            } else if (value == QLatin1Char('\\')) {
                // Keep the backslash and mark the next character escaped.
                escaped = true;
            } else if (value == QLatin1Char('"')) {
                // Close the double-quoted literal region.
                quoted = false;
            }
        } else if (value == QLatin1Char('"')) {
            // Enter double-quoted literal preservation mode.
            quoted = true;
            compact += value;
        } else if ( ! value.isSpace()) {
            // Preserve non-whitespace characters outside double quotes.
            compact += value;
        }
    }
    this->append(compact.toUtf8());
}

/*! Builds the layers over the settings in @a base. */
Config::LayeredParser::LayeredParser(const Parser &base)
    : Parser(base), m_layerBegin(0), m_layerEnd(1)
{
}

bool Config::LayeredParser::append(
        const QString &name,
        const QString &shown,
        const QString &value,
        QString *error)
{
    QList<Settings > layers = m_layers;
    Settings active = m_settings;
    for (int layer = m_layerBegin; layer < m_layerEnd; ++layer) {
        Settings *target = layer < layers.size() ? &layers[layer] : &active;
        if ( ! appendToSettings(schemaRef(), target, m_origin, name, shown, value, error)) {
            return false;
        }
    }
    m_layers = layers;
    m_settings = active;
    clearValueCache();
    return true;
}

/*!
    Stores @a value in each layer from m_layerBegin up to m_layerEnd (see
    Parser::store()); the index past m_layers stands for the innermost
    layer, Parser's own settings.
*/
void Config::LayeredParser::store(
        const QString & name,
        const QString & section,
        const QString & entry,
        const QString & value)
{
    this->clearValueCache();
    int layer = this->m_layerBegin;
    // Apply the setting write across the configured contiguous slice of layers.
    do {
        Settings *target = layer < this->m_layers.size()
            ? &this->m_layers[layer] : &this->m_settings;
        Config::Parser::storeInto(
            target,
            name,
            section,
            entry,
            value,
            this->m_origin
        );
    } while (++layer < this->m_layerEnd);
}

/*!
    Reads @a lines from @a origin into the layers that m_layerBegin and
    m_layerEnd name, reporting errors in @a error: an `.ini` text when its
    first line that is no comment starts a section, else one
    `<section>.<key>=<value>` assignment per line, past its comments.
*/
bool Config::LayeredParser::apply(
        const Lines &lines,
        const QString &origin,
        QString *error)
{
    // Parse as full INI text if the first non-comment line opens a `[section]`.
    const int linesCount = lines.m_lines.size();
    for (int i = 0; i < linesCount; ++i) {
        const QByteArray line = lines.m_lines.at(i).trimmed();
        // Skip leading blank and comment lines when probing input syntax.
        if (isBlankOrComment(line)) {
            continue;
        }
        // Dispatch to the section-aware INI parser when a bracket header opens.
        if (line.startsWith('[')) {
            return this->readData(lines.text(), origin, error);
        }
        break;
    }
    // Otherwise apply each `<section>.<key>=<value>` assignment line in order.
    for (int i = 0; i < linesCount; ++i) {
        // Cuts the line at its comment, as `.ini` mode does.
        QByteArray line = lines.m_lines.at(i).trimmed();
        line = line.left(scanLine(line).comment).trimmed();
        // Reject malformed or schema-invalid override
        // assignments with origin info.
        if ( ! isBlankOrComment(line)
            && ! this->assignFrom(QString::fromUtf8(line), origin, error)
        ) {
            *error = origin + QLL(": ") + *error;
            return false;
        }
    }
    return true;
}

/*!
    Adds permanent @a lines from @a origin, reporting errors in @a error.

    They come after every scope open so far; hence they change the permanent
    layer and each scope's alike, read once, and a scope's value of a key they
    set gives way to theirs. The layers stay as they were on an error.
*/
bool Config::LayeredParser::addLines(
        const Lines &lines,
        const QString &origin,
        QString *error)
{
    const QList<Settings > layers = this->m_layers;
    const Settings settings = this->m_settings;
    this->m_layerBegin = 0;
    const bool applied = this->apply(lines, origin, error);
    this->m_layerBegin = this->m_layers.size();
    // Roll back all layer mutations if applying permanent lines failed.
    if ( ! applied) {
        this->m_layers = layers;
        this->m_settings = settings;
        this->clearValueCache();
    }
    return applied;
}

/*!
    Adds scoped @a lines from @a origin, reporting errors in @a error: the
    settings so far go below as a layer of their own, and only the scope's
    layer reads the lines; the layers stay as they were on an error.
*/
bool Config::LayeredParser::pushLines(
        const Lines &lines,
        const QString &origin,
        QString *error)
{
    this->m_layers.append(this->m_settings);
    this->m_layerBegin = this->m_layers.size();
    this->m_layerEnd = this->m_layerBegin + 1;
    // Discard the pushed layer snapshot if reading scoped lines fails.
    if ( ! this->apply(lines, origin, error)) {
        this->m_settings = this->m_layers.takeLast();
        this->clearValueCache();
        this->m_layerBegin = this->m_layers.size();
        this->m_layerEnd = this->m_layerBegin + 1;
        return false;
    }
    return true;
}

/*!
    Removes the innermost scope, reporting errors in @a error: its layer
    goes, and the settings of the layer below it count again.
*/
bool Config::LayeredParser::popLines(QString *error)
{
    // Guard against unbalanced pops when no scoped override layer is active.
    if (this->m_layers.isEmpty()) {
        *error = QString(QLL("no scoped settings layer"));
        return false;
    }
    this->m_settings = this->m_layers.takeLast();
    this->clearValueCache();
    this->m_layerBegin = this->m_layers.size();
    this->m_layerEnd = this->m_layerBegin + 1;
    return true;
}

/*!
    Reads the files named @a fileName that apply to @a path (see
    Config::Scanner::levelFiles()) over the settings so far, from the
    root's level down.
*/
bool Config::Parser::readLevels(
        const QString & path,
        const QString & fileName,
        QString *error)
{
    const QStringList files = Config::Scanner::levelFiles(path, fileName);
    // Load discovered settings files from project root down to `path`.
    const int filesCount = files.size();
    for (int i = 0; i < filesCount; ++i) {
        // Abort cascading config load on the first failing file.
        if ( ! this->readFile(files.at(i), error)) {
            return false;
        }
    }
    return true;
}

/*!
    Reads the assignment @a assignment (`<section>.<key>=<value>`, the name
    in any case) over the settings so far; returns false, with @a error, for
    a name or a value the schema does not take.

    A value in double quotes takes the escapes of a C++ string literal (see
    Config::Escape); a value without quotes stays as it is, hence a regular
    expression's backslashes need no doubling there.
*/
bool Config::Parser::assign(
        const QString & assignment,
        QString *error)
{
    return this->assignFrom(
        assignment,
        QString(QLL("<command-line>")),
        error
    );
}

bool Config::Parser::assignFrom(
        const QString & assignment,
        const QString & origin,
        QString *error)
{
    const int equals = assignment.indexOf(QLatin1Char('='));
    // Reject CLI-style assignments missing a non-empty key before `=`.
    if (equals <= 0) {
        *error = QString(QLL("%1: not a <section>.<key>=<value> setting"))
            .arg(assignment);
        return false;
    }
    QString name = assignment.left(equals).trimmed();
    const bool isAppend = name.endsWith(QLatin1Char('+'));
    if (isAppend) {
        name.chop(1);
        name = name.trimmed();
    }
    QString value = assignment.mid(equals + 1);

    // Reads a value in double quotes as a C++ string literal, and leaves any
    // other value as it is.
    QString reason;
    // Unquote double-quoted assignment values and reject invalid escapes.
    if ( ! Config::Escape::unquote(value, &value, &reason)) {
        *error = name + QLL(": ") + reason;
        return false;
    }
    this->m_origin = origin;
    return isAppend ? this->append(name, name, value, error)
                    : this->set(name, name, value, error);
}

/*!
    Builds the value of the setting @a name (in any case), after every file
    and assignment read so far; a key that extends another one and that
    nothing overrode yet takes that key's value (see Config::Key::extends).
    A literal's matcher builds its typed result; an expression runs at the
    current context. Results that do not read their place are cached until
    the settings or context change. If resolution fails at a place, the
    default is converted when possible; without a place, the result is invalid.
*/
QVariant Config::Parser::value(const QString & name) const
{
    const Config::Evaluator::Context empty(false);
    const Config::Evaluator::Context *context = m_context ? m_context : &empty;
    const Config::Key field = this->schema().key(name);
    if (field.isNull()) {
        return QVariant();
    }
    const QString &key = field.name;
    const QString source = this->rawCode(key);
    const QStringList signature = QStringList() << source;
    bool found = false;
    const QVariant cached = m_valueCache.get(key, signature, &found);
    if (found) {
        context->markResolved();
        return cached;
    }
    const Config::CacheScope scope(key);
    const QVariant result = this->resolveValue(field, source, context);
    if (result.isValid() && context->lastResolvePassed()) {
        m_valueCache.add(key, signature, result);
    }
    return result;
}

QVariant Config::Parser::resolveValue(
        const Config::Key &key,
        const QString &code,
        const Config::Evaluator::Context *context
    ) const
{
    const QString &name = key.name;
    if ( ! m_schema->isExpression(name, code, context)) {
        const QString literal = key.aliases.value(code.toLower(), code);
        const int matchersCount = key.matchers.size();
        for (int i = 0; i < matchersCount; ++i) {
            const QSharedPointer<const Config::ValueMatcher > &matcher =
                key.matchers.at(i);
            const Config::Match match = matcher->matchLiteral(literal, context);
            if (match.isValid) {
                const QVariant result = matcher->settingValue(match.result, context);
                if (result.isValid()) {
                    context->markResolved();
                    return result;
                }
            }
        }
        const QVariant result = m_schema->convert(name, literal);
        if (result.isValid()) {
            context->markResolved();
            return result;
        }
    }
    const QVariant result = m_schema->eval(name, code, context);
    if (context->lastResolvePassed()) {
        return result;
    }
    return context->hasPlace() ? m_schema->convert(name, key.defaultValue)
                               : QVariant();
}

/*!
    Builds code for @a name. Unlike value().toString(), this preserves a
    literal's spelling and, if resolution fails, returns the default at a
    place or the stored expression without a place.
*/
QString Config::Parser::code(const QString & name) const
{
    const Config::Evaluator::Context empty(false);
    const Config::Evaluator::Context *context = m_context ? m_context : &empty;
    const QString value = this->m_settings.value(this->m_schema, name);
    const Config::Key key = this->schema().key(name);
    if (key.isNull()) {
        return QString();
    }
    // Return direct literal matches before invoking
    // the schema expression engine.
    if ( ! m_schema->isExpression(name, value, context)) {
        // Test key matchers literally when the stored text needs no evaluation.
        const int matchersCount = key.matchers.size();
        for (int i = 0; i < matchersCount; ++i) {
            // Return literal value immediately once a matcher claims it.
            if (key.matchers.at(i)->matchLiteral(value, context).isValid) {
                context->markResolved();
                return value;
            }
        }
        const QVariant literal = m_schema->convert(name, value);
        // Apply literal schema conversion such as aliases before fallback eval.
        if (literal.isValid()) {
            context->markResolved();
            return literal.toString();
        }
    }
    const QVariant resolved = this->m_schema->eval(name, value, context);
    // Return evaluated expression text on success.
    if (context->lastResolvePassed()) {
        return resolved.toString();
    }
    return context->hasPlace() ? key.defaultValue : value;
}

/*!
    Builds the stored expression or literal for @a name without evaluating
    it. Parsing may already have normalized aliases and decoded quotes, so
    this is not necessarily the exact code from the configuration file.
*/
QString Config::Parser::rawCode(const QString & name) const
{
    return m_settings.value(m_schema, name);
}

// Changing the context invalidates cached values. Keep this method non-const.
const Config::Evaluator::Context *Config::Parser::setContext(
        const Config::Evaluator::Context *context)
{
    const Config::Evaluator::Context *previous = m_context;
    if (previous != context) {
        this->clearValueCache();
    }
    m_context = context;
    return previous;
}

void Config::Parser::clearValueCache()
{
    m_valueCache.clear();
}

/*!
    Builds @a name from these settings, following schema defaults and keys.
*/
QString Config::Settings::value(
        const Config::Schema & schema,
        const QString & name
    ) const
{
    Config::Key key = schema.key(name);
    QHash<QString, QString >::const_iterator found = values.constFind(
        key.isNull() ? name.toLower() : key.name
    );
    // Walk `key.extends` chains until an overridden
    // value or root key is reached.
    const auto valuesEnd = values.constEnd();
    while (found == valuesEnd && ! key.extends.isEmpty()) {
        key = schema.key(key.extends);
        found = values.constFind(key.name);
    }
    return found == values.constEnd() ? key.defaultValue : found.value();
}

QString Config::Settings::value(
        const QRef<const Config::Schema > & schema,
        const QString & name
    ) const
{
    return schema ? this->value(*schema, name) : QString();
}

/*!
    Builds the path of the file, or label of the assignment, that set the
    latest value of @a name (`<section>.<key>`, in any case), or an empty
    string when no file or assignment set it.
*/
QString Config::Settings::origin(const QString & name) const
{
    return this->origins.value(name.toLower());
}

/*!
    Builds the keys, with their values, that files and assignments gave the
    open @a section (in any case, see Config::Section::setOpen()): each in
    its own spelling, in the order they came, a key given twice included.
    Hence a tool can read a line in the light of the ones before it.
*/
QList<QPair<QString, QString > > Config::Parser::openEntries(
        const QString & section) const
{
    return this->m_settings.openEntries.value(section.toLower());
}

/*!
    Stores @a value as the setting @a name, a key the schema checked, and, for a
    key of the open @a section (else empty), as its @a entry there (see
    openEntries()); a Config::LayeredParser stores it in each
    layer a read aims at.
*/
void Config::Parser::store(
        const QString & name,
        const QString & section,
        const QString & entry,
        const QString & value)
{
    this->clearValueCache();
    Config::Parser::storeInto(
        &this->m_settings,
        name,
        section,
        entry,
        value,
        this->m_origin
    );
}

/*!
    Stores @a value into @a settings, the way store() does, from @a origin.
*/
void Config::Parser::storeInto(
        Settings *settings,
        const QString & name,
        const QString & section,
        const QString & entry,
        const QString & value,
        const QString & origin)
{
    settings->values.insert(name, value);
    settings->origins.insert(name, origin);
    // Record declaration-order entries for open sections such as
    // `[Replace.types]`.
    if ( ! section.isEmpty()) {
        settings->openEntries[section].append(qMakePair(entry, value));
    }
}

/*!
    Appends a literal list to the existing setting when its matcher supports it.
*/
bool Config::Parser::append(
        const QString &name,
        const QString &shown,
        const QString &value,
        QString *error)
{
    const Config::Key key = m_schema->key(name);
    if ( ! key.isNull()) {
        const QString current = m_settings.value(m_schema, key.name);
        for (int i = 0; i < key.matchers.size(); ++i) {
            QString combined;
            if (key.matchers.at(i)->append(current, value, &combined)) {
                return this->set(name, shown, combined, error);
            }
        }
    }
    *error = QString(QLL("%1: cannot append this value to the setting")).arg(shown);
    return false;
}

bool Config::Parser::appendToSettings(
        const QRef<const Schema > &schema,
        Settings *settings,
        const QString &origin,
        const QString &name,
        const QString &shown,
        const QString &value,
        QString *error)
{
    Parser parser(schema);
    parser.m_settings = *settings;
    parser.m_origin = origin;
    if ( ! parser.append(name, shown, value, error)) {
        return false;
    }
    *settings = parser.m_settings;
    return true;
}

/*!
    Sets the setting @a name (`<section>.<key>`, in any case) to @a value;
    returns false, with @a error naming the setting as @a shown and listing
    the values it takes, for a name or a value the schema does not take.
*/
bool Config::Parser::set(
        const QString & name,
        const QString & shown,
        const QString & value,
        QString *error)
{
    const Config::Key key = this->m_schema->key(name);
    // Report unknown sections or keys before attempting value matching.
    if (key.isNull()) {
        // Distinguish an unrecognized section from
        // an unlisted key inside a valid one.
        if (this->m_schema->sectionOf(name).isNull()) {
            *error = QString(QLL("unknown section of setting %1")).arg(shown);
        } else {
            *error = QString(QLL("unknown setting %1")).arg(shown);
        }
        return false;
    }
    const Config::Match match = this->matchValue(key, value);
    // Store validated values (tracking original key casing for open sections).
    if (match.isValid) {
        QString section;
        // Preserve original key spelling within open-ended schema sections.
        if (key.open) {
            section = this->m_schema->sectionOf(name).name().toLower();
        }
        this->store(
            key.name,
            section,
            name.mid(section.size() + 1),
            match.result
        );
        return true;
    }
    QStringList choices;
    QString reason;
    // Gather matcher descriptions and explanations in a single pass.
    const int matchersCount = key.matchers.size();
    for (int i = 0; i < matchersCount; ++i) {
        const QSharedPointer<const Config::ValueMatcher > & matcher =
            key.matchers.at(i);
        const QString description = matcher->describe();
        // Collect non-empty expected value descriptions.
        if ( ! description.isEmpty()) {
            choices << description;
        }
        // Keep the first specific diagnostic explanation produced by a matcher.
        if (reason.isEmpty()) {
            reason = matcher->explain(value, this->m_schema->context());
        }
    }
    // Fall back to `matchValue()`'s error if no matcher provided one directly.
    if (reason.isEmpty()) {
        reason = match.error;
    }
    *error = QString(QLL("%1 = %2: use %3%4")).arg(
        shown,
        value,
        choices.join(QString(QLL(" or "))),
        reason.isEmpty() ? QString() : QString(QLL("; ")) + reason
    );
    return false;
}

/*!
    Matches @a value (in any of its alias spellings) against the matchers of
    @a key, and answers a Config::Match carrying the matched value and
    any error reason; a `regexp/<pattern>/<replacement>/ | <fallback>` matches
    when its head matches and so does its fallback (which then keeps its matched
    spelling, and may be no `regexp/` itself).
*/
Config::Match Config::Parser::matchValue(
        const Config::Key & key,
        const QString & value
    ) const
{
    const QString section = this->m_schema->sectionOf(key.name).name();
    const Config::CfgSectionScope sectionScope(section);
    Config::Match out;
    const QString resolved = key.aliases.value(value.toLower(), value);
    QString head;
    QString fallback;
    bool hasFallback = false;
    // Validate `regexp/.../ | fallback` pairs
    // recursively while disallowing chaining.
    if (Config::RegExp::split(resolved, &head, &fallback, &hasFallback)
        && hasFallback
    ) {
        QString nestedHead;
        QString nestedFallback;
        bool nested = false;
        // Disallow nested regexp fallbacks inside split values.
        if (Config::RegExp::split(
            fallback,
            &nestedHead,
            &nestedFallback,
            &nested
        )) {
            return out;
        }
        const Config::Match headMatch = this->matchValue(key, head);
        // Abort early when the head regexp fails so its error stays intact.
        if ( ! headMatch.isValid) {
            out.error = headMatch.error;
            return out;
        }
        const Config::Match fallbackMatch = this->matchValue(
            key,
            fallback
        );
        // Abort early when the fallback matcher rejects its branch.
        if ( ! fallbackMatch.isValid) {
            out.error = fallbackMatch.error;
            return out;
        }
        out.result = headMatch.result + QLL(" |");
        // Preserve a single space before non-empty normalized fallback values.
        if ( ! fallbackMatch.result.isEmpty()) {
            out.result += QLatin1Char(' ') + fallbackMatch.result;
        }
        out.isValid = true;
        return out;
    }
    const Config::Evaluator::Context context(false);
    const bool multiNumber = Config::Numbers::parse(resolved).size() > 1;
    // Try literal matching first for multi-number lists and non-expressions.
    if (multiNumber
        || ! m_schema->isExpression(key.name, resolved, &context)
    ) {
        // Test each key matcher for a literal match hit.
        const int matchersCount = key.matchers.size();
        for (int i = 0; i < matchersCount; ++i) {
            const Config::Match matched = key.matchers.at(i)->matchLiteral(
                resolved,
                this->m_schema->context()
            );
            // Return normalized match result on first literal match hit.
            if (matched.isValid) {
                return matched;
            }
        }
    }
    // Reject unmatched pipe-joined lists and keys that forbid evaluated code.
    if (multiNumber || ! key.allowsCode()) {
        return out;
    }
    const QStringList program = this->m_schema->compile(
        key.name,
        resolved,
        &context
    );
    // Accept compiled expressions that reference
    // runtime state or resolve validly.
    if (context.lastCompiled()) {
        // Keep location-dependent or non-bool
        // expressions without pre-evaluating.
        const int programCount = program.size();
        for (int i = 0; i < programCount; ++i) {
            // Defer evaluation for predicates, calls, and non-boolean values.
            if (program.at(i).startsWith(QLL("r:"))
                || program.at(i).startsWith(QLL("f:"))
                || (program.at(i).startsWith(QLL("v:"))
                    && program.at(i) != QLL("v:true")
                    && program.at(i) != QLL("v:false")
                )
            ) {
                out.result = resolved;
                out.isValid = true;
                return out;
            }
        }
        const QVariant resolvedValue = Config::Condition::resolve(
            program,
            QSet<QString >(),
            &context
        );
        // Accept constant expressions if any matcher
        // converts the evaluated result.
        if (context.lastResolvePassed()) {
            // Probe matchers in order to validate the constant expression type.
            const int matchersTotal = key.matchers.size();
            for (int i = 0; i < matchersTotal; ++i) {
                // Confirm the resolved constant produces a valid setting value.
                if (key.matchers.at(i)->convert(resolvedValue).isValid()) {
                    out.result = resolved;
                    out.isValid = true;
                    return out;
                }
            }
        }
    } else {
        // Record schema compilation errors for callers formatting diagnostics.
        out.error = context.lastErrorForCompile();
    }
    return out;
}
