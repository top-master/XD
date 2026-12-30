// Copyright (C) 2015 The XD Company Ltd.
// SPDX-License-Identifier: Apache-2.0

#include "./format-file-config.h"

#include "./format-project-paths.h"

#include "config-flags.h"

#include "./parser/condition-context.h"
#include "./parser/scope-conditions.h"
#include "./rules/template-object.h"

#include "config-any-space.h"
#include "config-cache.h"
#include "config-choice.h"
#include "config-code.h"
#include "config-condition.h"
#include "config-object.h"
#include "config-scopes.h"
#include "config-name.h"
#include "config-numbers.h"
#include "config-regexp.h"
#include "config-word.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/qfunction.h>

#include <limits>

/*!
    @class FormatFileConfig
    @internal

    Carries the choices of a project's `.formatrc` files for one file under
    formatting, where the rule files leave a choice to the project:

    * `refSuffix` (`[Types]`): the spacing after the `&` of a named
      reference declaration, `Type & name` for a space;
    * `moveSuffix` (`[Types]`): the same after the `&&` of a named rvalue
      reference declaration;
    * `wrapBegin` (`[Structure]`): the columns a long line wraps at, tried in
      order, such as `75 | 51`; the code rules take the first one (see
      wrapColumn()); `75` without a `.formatrc`;
    * `wrapMax` (`[Structure]`): the column no line may pass, for the code
      rules that wrap a line; 80 without a `.formatrc`;
    * `wrapStringLines` (`[Structure]`): wraps a string literal at its
      `\n` escapes so each line starts its own literal; a line shorter than
      this many characters joins the one before it, and `0` turns the
      wrapping off; 3 without a `.formatrc`;
    * `wrapTernaryAt` (`[Structure]`): the column a conditional expression's
      `?` and `:` lines wrap at; a condition or a column, such as `cfg.wrapMax`
      (the default), `cfg.wrapBegin`, or `75`;
    * `wrapTernaryCondition` (`[Structure]`): `true` (also spelled `on`)
      always moves a conditional's `?` away from the condition that holds it,
      even when both fit on one line, and `false` (also spelled `off`, the
      default) keeps the condition on the `?` line while it fits;
    * `joinTernary` (`[Structure]`): `true` (also spelled `on`, the default)
      keeps the `?` and `:` branches of a broken conditional on one line
      while they fit, and `false` (also spelled `off`) gives each a line of
      its own;
    * `commentWrapBegin` and `commentWrapMax` (`[Comments]`, as `wrapBegin`
      and `wrapMax`): the same for comments (see FormatCommentWidthRule);
      `[Comments]` extends every key of `[Structure]` whose name starts with
      `wrap` (`wrapArgsAt` too, which no comment rule reads yet), hence each
      follows its `[Structure]` key until a `.formatrc` overrides it in
      `[Comments]`;
    * `wrapExtendsForKeywords` and `wrapEmptyLimit` (`[Comments]`): how many
      columns past `wrapMax` a comment line may run to end on a code keyword,
      and how many free columns the break before it would leave at least
      (see FormatCommentWidthRule); 20 and 8 without a `.formatrc`;
    * `wrapComma` (`[Comments]`): `soft` (the default) lets a line break
      after a word's `,` only within `wrapEmptyLimit` columns of the wrap
      column, and `hard` within the 25 columns of the other punctuation;
    * `wrapDot` (`[Comments]`): `hard` (the default) breaks a line after a
      sentence's `.` within the 25 columns of the other punctuation, `soft`
      within `wrapEmptyLimit` columns only, and `always` wherever it stands
      before the column; `keep-as-is`, or its alias `keep`, keeps an
      existing line break after the `.` and adds none where the line was
      unbroken before; a `.` of a name such as `section.key` counts not,
      since no space follows it;
    * `unwrapCode` (`[Comments]`): whether a multiline inline code span in a
      comment may unwrap into one line; when it may not, the span becomes a
      fenced code block that keeps its original lines. The condition is
      evaluated with `spaceUsed` equal to the width in columns that the
      unwrapped line would use; `false` and `off` turn unwrapping off, and
      `true` and `on` turn it on. `spaceUsed <= cfg.structure.wrapBegin`
      without a `.formatrc`;
    * `target` (`[Comments]`): `long` (the default) keeps every comment
      paragraph whose lines fit, `any` also lays out anew one whose lines
      leave room unused (see FormatCommentWidthRule), and `none` turns off
      every comment rule; the command line's `--any-comment` sets `any`, and
      `--no-comment` or `--no-comments` sets `none`;
    * `markNamespaceEnd` (`[Comments]`): how a named namespace's closing
      `}` is marked: `text` writes `// Namespace \`Name\`.`, `code` writes
      `// namespace Name`; `keep-as-is | text` and `keep-as-is | code` keep
      an existing mark of either style and otherwise write the named style;
      `text` without a `.formatrc`;
    * `docTagSign` (`[Comments]`): the sign a new doc-comment writes its
      commands with, `@` (the default) or `\` (also spelled `at` and
      `backslash`), see FormatDocTagSignRule;
    * `thisMode` (`[Relations]`): where a member function reaches a member of
      its own class, or of a base class, through `this->`: a condition (see
      Config::Condition) of the names FormatScopeConditions::names() lists,
      compiled for FormatScopeConditions::holds();
      `is-base-member | already-existing | (is-outline & is-header)` without
      a `.formatrc`;
    * `wrapChainAt` (`[Structure]`): where an operator chain that does not
      fit one line breaks before its operators (see FormatExpressionLayout):
      a condition of the same names, which may compare `spaceUsed`
      (the share of `wrapMax` used up to where an operator starts)
      with percents, such as `(spaceUsed > 40% & is-non-header) | (spaceUsed > 30% & is-header)`;
      the operators before it stay on the chain's first line. `spaceUsed > 40%`
      without a `.formatrc`;
    * `wrapArgsAt` (`[Structure]`): where a call whose arguments do not fit
      one line breaks after its `(`, one argument per line
      (see FormatExpressionLayout): a condition like `wrapChainAt`,
      where `spaceUsed` is the share of `wrapMax` used up to the `(`.
      It follows `wrapChainAt` until a `.formatrc` sets it, since an
      argument list is a chain of commas;
    * `wrapSignatureAt` (`[Structure]`): `wrapArgsAt` for the parameter
      list of a declaration or definition (a function, a method, or a
      constructor), which past `wrapMax` starts on the next line where it holds
      (see FormatExpressionLayout); the other `wrapArgs` keys still apply there.
      `! is-header || cfg.wrapSignatureStyle == "wrap"
      ? (spaceUsed > cfg.wrapArgsAt * 0.875) : (spaceUsed > cfg.wrapMax)`
      without a `.formatrc`: past 87.5% of the share `wrapArgsAt` gives at the
      place in a file that uses the `wrap` signature style, and never in a
      header, which uses `keep-as-is`;
    * `wrapSignatureStyle` (`[Structure]`): how a signature that breaks lays
      out its parameters: `compact` aligns them under the `(`, with the `)`
      after the last one, and `wrap` starts them on the next line, two steps
      (8 spaces) past the head, one parameter per line, with the words after
      the parameters on a line one step (4 spaces) past the head; in the
      aligned layout, when only the `)` and its followers overflow, they move
      to a line of their own next to the `(`, one column left of the
      parameters, and when a parameter still passes `wrapMax`, the signature
      uses the split layout too; `keep-as-is`, or its alias `keep`, keeps an
      existing break after the `(` in the `wrap` style, else aligns the
      parameters under the `(` in the `compact` style, and does not add a
      break where there was none; `open` and `expand` name `wrap`, while
      `pad`, `close`, `closed`, and `collapse` name `compact`. A condition
      picks it per file, hence `is-header ? keep-as-is : wrap` without a
      `.formatrc`. The aliases compare equal to the word they name, as
      `open == "wrap"`;
    * `wrapSpecifiers` (`[Structure]`): `true` puts the `)` of a signature
      that broke over lines, and the words after it, such as `const` or
      `Q_DECL_OVERRIDE_IL`, on a line of their own, one step past the head,
      and `false` leaves them at the last parameter unless the aligned
      `compact` layout overflows, which moves them next to the `(`
      (see FormatExpressionLayout); `cfg.wrapSignatureStyle == "wrap"
      && argCount(0) > 1` without a `.formatrc`, hence a signature of more
      than one parameter in the `wrap` style, and never in the `compact`
      one;
    * `wrapArgsOver` (`[Structure]`): how many arguments, or parameters, a
      list holds at most before it may always break, whatever `wrapArgsAt` says
      (see FormatExpressionLayout). A constructor counts its `:` and `,`
      member initializers as arguments too. A condition can instead decide per
      target using its argument count, remaining space, and scope;
      3 without a `.formatrc`;
    * `wrapConditionsOver` (`[Structure]`): how many of the `&&` and `||`
      operands of an `if` or `while` the range that `wrapConditionsPer`
      names holds once the condition breaks (see FormatConditionLayout);
      past that number, every operator of the range breaks.
      A condition that holds gives 1, and one that does not gives 0
      (as many as fit); a 0 for the whole condition leaves it as it is.
      `spaceRemaining` is the share of `wrapMax` left after the range's `(`,
      or after the operand that may end a line.
      `spaceRemaining < 20% || count(cfg.wrapConditionsPer) > 2 ? 1 : 2`
      without a `.formatrc`;
    * `wrapConditionsPer` (`[Structure]`): the range that
      `wrapConditionsOver` counts: `line`, the operands of each line; `pair`,
      those of the closest pair of parentheses, or of one argument when the
      operands are a call's argument; `pair-bundle`, those of the closest
      parentheses of a call, else of the `if` or `while`, nested groups
      included; or `pair-root`, every operand of the `if` or `while`.
      `pair-bundle` without a `.formatrc`;
    * `joinArgs` (`[Structure]`): how many arguments of a broken list may
      share a line, where the list would else give each argument a line of
      its own (see FormatExpressionLayout); a condition, evaluated at each
      argument that ends such a line (see FormatDocument::joinArgsAt()),
      may instead give the number, as in `hasMoreArgs() ? 2 : 1`; 1 without
      a `.formatrc`;
    * `operatorPadding` (`[Structure]`): extra indentation steps for an
      operator that starts a continuation line in a chain, none while it
      stays in the middle of a line; 1 without a `.formatrc`;
    * `operatorPlacement` (`[Structure]`): `start` keeps an early binary
      operator with the call it introduces and `middle` allows the next
      operator on the closing line, but never a comparison operator (see
      FormatExpressionLayout); `isOperator("<<") ? middle : start` without a
      `.formatrc`, hence `<<` uses middle placement and other operators
      start;
    * `wrapSubChain` (`[Structure]`): how a member after one joined to a
      closing-bracket line breaks: `always`, `wrap-begin`, `wrap-end`, or
      `never`; `always` without a `.formatrc`;
    * `target` (`[Structure]`): `long` (the default) keeps the line breaks
      that the code already has where they fit, and `any` lays the code out
      anew, as if each expression sat on one line;
      the command line's `--any-code` sets `any`;
    * `wrapMistakes` (`[Structure]`): how a list the user broke over lines
      is laid out anew when one of its lines strays from the average count
      of items per line (see FormatExpressionLayout): `average`, that count per
      line; a number, such as `cfg.joinArgs`, that many per line; or `never`,
      the user's lines stay. A condition picks it at each list, such as
      `is(array) ? average : never`, the default, where `is()` asks the list
      in question (see FormatConditionObject);
    * `compact` (`[Structure]`): `always` closes wrapped condition groups on
      their last operand line (`)) {` or `))`); `never` puts every broken
      `)` on a line of its own; the default condition `is-complex || is-root ? never : always`
      closes simple condition sub-groups inline while giving control roots
      and complex groups their own closing line;
    * `reusePadding` (`[Structure]`): `always` lets a wrapped condition
      sub-group at the end of a parenthesized group reuse its parent's
      continuation step when nothing follows it in that parent, and
      `never` keeps its own step; the default is `cfg.compact == "always" ? always : never`;
    * `typeArgSpace` (`[Structure]`): `true` inserts a space
      before each template closing `>`; `false` (the default) leaves
      existing spacing in place; `templateCloseSpace` is another spelling
      of this key;
    * `bodyBraces` (`[Structure]`): `true` (the default) lets
      a body that closes in a chain of brackets move to its own lines,
      and `false` leaves such a body as it is; a condition selects the
      bodies where the rule applies.

    Each spacing key takes any run of spaces and/or tabs to write there
    (`" "` for one space, `"\t"` for a tab, `""` or `none` for no space),
    `keep-as-is` (the spacing found stays), or `regexp/<pattern>/<replacement>/`
    (see Config::RegExp); FormatSpacing carries the choice.
    Without a `.formatrc`, `refSuffix` is a space, as the C++ rules ask,
    and `moveSuffix` keeps what it finds.

    The `.formatrc` files apply level by level (see Config::Scanner::levelFiles()),
    then the FormatConfig of the command line.
*/

/*!
    Spells the default `[Relations] thisMode` (see FormatFileConfig).
*/
static const char defaultThisModeText[] = "is-base-member | already-existing | (is-outline & is-header)";

/*!
    Spells the default `[Structure] typedefSuper` (see FormatFileConfig).
*/
static const char defaultTypedefSuperText[] =
    "isNewClass() && isNeeded() ? always : never";

/*!
    Spells the default `[Structure] replaceSuperSites` (see FormatFileConfig).
*/
static const char defaultReplaceSuperSitesText[] =
    "isNewClass() && hasSuperTypedef()";

/*!
    Spells the default `[Structure] wrapChainAt`, which `[Structure]
    wrapArgsAt` follows (see FormatFileConfig).
*/
static const char defaultWrapChainAtText[] = "spaceUsed > 40%";

/*!
    Spells the default `[Structure] wrapSignatureAt` (see FormatFileConfig):
    past 87.5% of the share `[Structure] wrapArgsAt` gives at the place in a
    file that uses the `wrap` signature style, and never in a header, which
    uses `compact`.
*/
static const char defaultWrapSignatureAtText[] = "! is-header || cfg.wrapSignatureStyle == \"wrap\""
    " ? (spaceUsed > cfg.wrapArgsAt * 0.875)"
    " : (spaceUsed > cfg.wrapMax)";

/*!
    Spells the default `[Structure] wrapSignatureStyle` (see FormatFileConfig):
    a header keeps the signature breaks it has, while any other file starts
    its broken parameters on a line of their own.
*/
static const char defaultWrapSignatureStyleText[] =
    "is-header ? \"keep-as-is\" : wrap";

/*!
    Spells the default `[Comments] unwrapCode` (see FormatFileConfig):
    a multiline inline code span may unwrap while the unwrapped line would
    end within `[Structure] wrapBegin`.
*/
static const char defaultUnwrapCodeText[] =
    "spaceUsed <= cfg.structure.wrapBegin";

/*!
    Spells the default `[Structure] wrapSpecifiers` (see FormatFileConfig):
    a signature that broke over lines in the `wrap` style puts its `)` and
    the words after it on a line of their own once it holds more than one
    parameter; the `compact` style leaves them at the last parameter.
*/
static const char defaultWrapSpecifiersText[] =
    "cfg.wrapSignatureStyle == \"wrap\" && argCount(0) > 1";

/*!
    Spells the default `[Structure] wrapTernaryAt` (see FormatFileConfig):
    the same column `[Structure] wrapMax` gives at the place.
*/
static const char defaultWrapTernaryAtText[] = "cfg.wrapMax";

/*!
    Spells the default `[Structure] wrapConditionsOver`
    (see FormatFileConfig): one operand per line once less than a fifth of
    `wrapMax` is left on the line or the targeted range holds over two
    operands, else two.
*/
static const char defaultWrapConditionsOverText[] =
    "spaceRemaining < 20% || count(cfg.wrapConditionsPer) > 2 ? 1 : 2";

/*!
    Spells the default `[Structure] operatorPadding`
    (see FormatFileConfig): one step where an operator starts a
    continuation line.
*/
static const char defaultOperatorPaddingText[] = "1";

/*!
    Spells the default `[Structure] operatorPlacement`
    (see FormatFileConfig): `<<` takes middle placement, and every other
    operator starts the continuation.
*/
static const char defaultOperatorPlacementText[] =
    "isOperator(\"<<\") ? middle : start";

/*!
    Spells the default `[Structure] wrapMistakes` (see FormatFileConfig): a
    brace list takes the average count of items per line, any other list
    keeps the user's lines.
*/
static const char defaultWrapMistakesText[] =
    "is(array) ? \"average\" : \"never\"";

/*!
    Spells the default `[Structure] compact` (see FormatFileConfig): keeps
    simple sub-groups inline while giving control roots and complex groups
    their own closing lines.
*/
static const char defaultCompactText[] =
    "is-complex || is-root ? never : always";

/*!
    Spells the default `[Structure] reusePadding` (see FormatFileConfig):
    lets a wrapped sub-group reuse its parent's padding wherever `compact`
    resolves to `always`, and keeps its own step otherwise.
*/
static const char defaultReusePaddingText[] =
    "cfg.compact == \"always\" ? always : never";

/*!
    Spells the default `[Structure] joinChain` (see FormatFileConfig): keeps
    a member chain joined while its receiver's bracketed content is short
    and the chain is not complex.
*/
static const char defaultJoinChainText[] =
    "chainContents(0) < 15 && ! isChainComplex ? always : never";

/*!
    Spells the default `[Lint] byRefVariable` (see FormatFileConfig): a
    warning while the project targets C++11, where some compilers mishandle
    a non-const reference local, and nothing otherwise.
*/
static const char defaultByRefVariableText[] =
    "hasStd(\"C++11\") ? warn : ignore";

/*!
    Builds the name of the settings files the tool reads in each folder.
*/
QString FormatFileConfig::fileName()
{
    return QString(QLL(".formatrc"));
}

QString FormatFileConfig::defaultExtensions()
{
    return QString(QLL("h,hh,hpp,hxx,h++,c,cc,cpp,cxx,c++,m,mm,"
                       "pro,pri,sh,bash,zsh,ksh,rs,php,py,pyi,pyw"));
}

QStringList FormatFileConfig::superConditionNames()
{
    return QStringList() << QString(QLL("isNewClass"))
        << QString(QLL("isNeeded"))
        << QString(QLL("hasSuperTypedef"));
}

QStringList FormatFileConfig::superChoices()
{
    return QStringList() << QString(QLL("always"))
        << QString(QLL("never"))
        << QString(QLL("keep-as-is"))
        << QString(QLL("if-needed"));
}

/*!
    Builds the levels a `[Lint]` key picks from: `ignore`, `warn`, and `error`.
*/
QStringList FormatFileConfig::lintLevels()
{
    return QStringList() << QString(QLL("ignore"))
        << QString(QLL("warn"))
        << QString(QLL("error"));
}

static bool extensionPattern(
        const QString &text,
        QRegularExpression *pattern)
{
    QString value = text.trimmed();
    // Unwraps `regexp/.../`, `/.../`, `regexp:...`, or regex metacharacters.
    if (value.startsWith(QLL("regexp/"))
        && value.endsWith(QLatin1Char('/'))
    ) {
        value = value.mid(7, value.size() - 8);
    } else if (value.startsWith(QLatin1Char('/'))
        && value.endsWith(QLatin1Char('/'))
        && value.size() >= 2
    ) {
        // Strips enclosing slashes from `/pattern/` extension matchers.
        value = value.mid(1, value.size() - 2);
    } else if (value.startsWith(QLL("regexp:"))) {
        // Strips explicit `regexp:` scheme prefix.
        value.remove(0, 7);
    } else if (value.contains(QLatin1Char('^'))
        || value.contains(QLatin1Char('$'))
        || value.contains(QLatin1Char('|'))
        || value.contains(QLatin1Char('('))
        || value.contains(QLatin1Char('\\'))
        || value.contains(QLatin1Char('?'))
        || value.contains(QLatin1Char('{'))
        || value.contains(QLL(".*"))
        || value.contains(QLL(".+"))
    ) {
        // Keeps raw regex syntax intact when tokens contain metacharacters.
    } else {
        // Treats plain comma-separated values as literal file extensions.
        return false;
    }
    *pattern = QRegularExpression(
        value,
        QRegularExpression::CaseInsensitiveOption
    );
    return true;
}

QStringList FormatFileConfig::defaultMacroBlocks()
{
    return listItems(QString(QLL(
        "[foreach, Q_FOREACH, forever, Q_FOREVER, Q_IF, Q_IF_X, defer, Q_DEFER]"
    )));
}

/*!
    Builds the items of the list @a text: separated by commas, with or
    without brackets around them (`[a, b]`), each trimmed, and without the
    double or single quotes around it.
*/
QStringList FormatFileConfig::listItems(const QString &text)
{
    QString value = text.trimmed();
    // Removes optional outer `[...]` list delimiters around `value`.
    if (value.startsWith(QLatin1Char('['))
        && value.endsWith(QLatin1Char(']'))
    ) {
        value = value.mid(1, value.size() - 2);
    }
    QStringList items = value.split(
        QLatin1Char(','),
        QString::SkipEmptyParts
    );
    // Trims and unquotes every comma-separated list item in place.
    const int itemsCount = items.size();
    for (int i = 0; i < itemsCount; ++i) {
        QString item = items.at(i).trimmed();
        // Strips matching surrounding double or single quotes from `item`.
        if (item.size() >= 2
            && ((item.startsWith(QLatin1Char('"'))
                    && item.endsWith(QLatin1Char('"'))
                )
                || (item.startsWith(QLatin1Char('\''))
                    && item.endsWith(QLatin1Char('\''))
                )
            )
        ) {
            item = item.mid(1, item.size() - 2);
        }
        items[i] = item;
    }
    return items;
}

static QStringList extensionList(const QString &text)
{
    QStringList extensions = FormatFileConfig::listItems(text);
    // Normalizes `*.ext` or `.ext` items to lowercase bare extensions.
    const int extensionsCount = extensions.size();
    for (int i = 0; i < extensionsCount; ++i) {
        QString extension = extensions.at(i);
        // Strips wildcard `*.` or single `.` extension prefix.
        if (extension.startsWith(QLL("*."))) {
            extension.remove(0, 2);
        } else if (extension.startsWith(QLatin1Char('.'))) {
            // Strips leading dot from `.ext` extension spellings.
            extension.remove(0, 1);
        }
        extensions[i] = extension.toLower();
    }
    return extensions;
}

class FormatExtensionsMatcher : public Config::ValueMatcher
{
public:

    Config::Match match(
            const QString & value,
            const Config::Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE
    {
        Q_ASSERT(context != Q_NULLPTR);
        Q_UNUSED(context);
        Config::Match out;
        QRegularExpression pattern;
        // Validates either a regex pattern or a plain list of file suffixes.
        if (extensionPattern(value, &pattern)) {
            // Rejects invalid regular expressions in `[General] extensions`.
            if ( ! pattern.isValid()) {
                return out;
            }
        } else {
            // Parses comma-separated suffixes and validates each item shape.
            const QStringList extensions = extensionList(value);
            // Rejects empty values except explicit `[]` empty list syntax.
            if (extensions.isEmpty() && value.trimmed() != QLL("[]")) {
                return out;
            }
            // Rejects empty items or accidental regex or bracket syntax chars.
            const int extensionsTotal = extensions.size();
            for (int i = 0; i < extensionsTotal; ++i) {
                // Fails when suffix `i` contains empty slots or path tokens.
                if (extensions.at(i).isEmpty()
                    || extensions.at(i).contains(QLatin1Char('/'))
                    || extensions.at(i).contains(QLatin1Char('['))
                    || extensions.at(i).contains(QLatin1Char(']'))
                ) {
                    return out;
                }
            }
        }
        out.result = value;
        out.isValid = true;
        return out;
    }

    QString describe() const Q_DECL_OVERRIDE
    {
        return QString(QLL("a list of extensions or a /regular expression/"));
    }
};

/*!
    Matches a file path as it reads, quoted or empty, such as `[Code] root`
    or `[Code] includePrefix`.
*/
class FormatPathMatcher : public Config::ValueMatcher
{
public:

    inline Config::Match match(
            const QString & value,
            const Config::Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE_IL
    {
        Q_ASSERT(context != Q_NULLPTR);
        Q_UNUSED(context);
        Config::Match out;
        out.result = value;
        out.isValid = true;
        return out;
    }

    inline QString describe() const Q_DECL_OVERRIDE_IL
    {
        return QString(QLL("a file path"));
    }
};

/*!
    Matches a list of names (see listItems()), such as the C++ standards a
    project may target, `c++11` or `[c++11, c++17]`, each name matching a
    pattern; an empty list matches only where it is allowed.
*/
class FormatNameListMatcher : public Config::ValueMatcher
{
public:

    inline FormatNameListMatcher(
            const QString & pattern,
            const QString & description,
            bool allowsEmpty)
        : m_pattern(pattern), m_description(description)
        , m_allowsEmpty(allowsEmpty)
    {
    }

    inline Config::Match match(
            const QString & value,
            const Config::Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE_IL
    {
        Q_ASSERT(context != Q_NULLPTR);
        Q_UNUSED(context);
        Config::Match out;
        const QStringList names = FormatFileConfig::listItems(value);
        const QRegularExpression pattern(m_pattern);
        // Rejects empty name lists unless explicitly permitted by schema key.
        if (names.isEmpty() && ! m_allowsEmpty) {
            return out;
        }
        // Verifies every parsed list item matches `m_pattern`.
        const int namesCount = names.size();
        for (int i = 0; i < namesCount; ++i) {
            // Fails validation if any item violates the key pattern.
            if ( ! pattern.match(names.at(i)).hasMatch()) {
                return out;
            }
        }
        out.result = value;
        out.isValid = true;
        return out;
    }

    inline QString describe() const Q_DECL_OVERRIDE_IL
    {
        return m_description;
    }

    inline bool append(
            const QString &current,
            const QString &addition,
            QString *result
        ) const Q_DECL_OVERRIDE_IL
    {
        QStringList items = FormatFileConfig::listItems(current);
        items += FormatFileConfig::listItems(addition);
        *result = items.join(QString(QLL(", ")));
        const Config::Evaluator::CompileContext context;
        return this->match(*result, &context).isValid;
    }

private:
    QString m_pattern;
    QString m_description;
    bool m_allowsEmpty;
};

bool FormatFileConfig::acceptsFile(const QString &path) const
{
    const QFileInfo info(path);
    QRegularExpression pattern;
    // Tests regex extension pattern against name or suffix or checks list.
    if (extensionPattern(this->extensions, &pattern)) {
        return pattern.match(info.fileName()).hasMatch()
            || pattern.match(info.suffix()).hasMatch();
    }
    return extensionList(this->extensions).contains(info.suffix().toLower());
}

/*!
    Matches a call replacement or an expression that builds one.
*/
class FormatReplacementMatcher : public Config::ValueMatcher
{
    typedef Config::ValueMatcher super;
public:

    Config::Match match(
            const QString & value,
            const Config::Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE;
    QString describe() const Q_DECL_OVERRIDE;
    QString explain(
            const QString & value,
            const Config::Evaluator::CompileContext *context
        ) const Q_DECL_OVERRIDE;
};

/*!
    Matches the replacement expression @a value into a Config::Match.
*/
Config::Match FormatReplacementMatcher::match(
        const QString & value,
        const Config::Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    Config::Match out;
    out.error = this->explain(value, context);
    // Rejects replacement values whose syntax explanation is non-empty.
    if ( ! out.error.isEmpty()) {
        return out;
    }
    out.result = value.trimmed();
    out.isValid = true;
    return out;
}

/*!
    Describes the accepted replacement expression.
*/
QString FormatReplacementMatcher::describe() const
{
    return QString(QLL("a call name, template, or replacement expression"));
}

/*!
    Describes why the replacement expression @a value does not compile.
*/
QString FormatReplacementMatcher::explain(
        const QString & value,
        const Config::Evaluator::CompileContext *context
    ) const
{
    Q_ASSERT(context != Q_NULLPTR);
    Q_UNUSED(context);
    const QSharedPointer<Config::Scopes::Scope > scope = FormatTemplateObject::argumentScope(
        value
    );
    Q_UNUSED(scope);
    const QStringList words;
    const Config::Evaluator::CompileContext subContext(
        FormatReplaceTypesContext().names(),
        &words,
        Config::NameMismatchError
    );
    Config::Condition::compile(value, &subContext);
    // Accepts values that compile cleanly as template replacement code.
    if (subContext.lastCompiled()) {
        return QString();
    }
    // Also accepts plain qualified replacement call names verbatim.
    if (Config::Name(true).match(value, &subContext).isValid) {
        return QString();
    }
    return subContext.lastErrorForCompile();
}

class FormatSchema : public Config::Schema
{
    Q_DISABLE_COPY(FormatSchema)
public:

    FormatSchema();
};

/*!
    Builds the schema of the settings the tool takes, each at its default,
    which its code compiles over the names of the tool's conditions (see
    Config::Code); a choice spells its word in double quotes, and the matcher
    of its key checks it afterwards (see Config::Choice).
*/
FormatSchema::FormatSchema()
{
    qRegisterMetaType<FormatFileConfig::MarkNamespaceStyle>();
    const Config::Matchers spacings = Config::Matchers()
        << Config::AnySpace::create()
        << Config::Word::create(QString(QLL("keep-as-is")))
        << Config::RegExp::create();
    QHash<QString, QString > aliases;
    aliases.insert(QString(QLL("none")), QString());
    Config::Section types(QString(QLL("Types")));
    types.addKey(
        QString(QLL("refSuffix")),
        spacings,
        QString(QLL(" ")),
        aliases
    );
    types.addKey(
        QString(QLL("moveSuffix")),
        spacings,
        QString(QLL("keep-as-is")),
        aliases
    );
    this->setNames(
        FormatScopeConditions::names() + FormatFileConfig::superConditionNames()
    );
    Config::Section general(QString(QLL("General")));
    general.addKey(
        QString(QLL("extensions")),
        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(
            new FormatExtensionsMatcher
        ),
        FormatFileConfig::defaultExtensions()
    );
    this->addSection(general);
    this->addSection(types);
    Config::Section structure(QString(QLL("Structure")));
    structure.addKey(
        QString(QLL("typedefSuper")),
        FormatFileConfig::superChoices(),
        FormatFileConfig::defaultTypedefSuper()
    );
    structure.addKey(
        QString(QLL("replaceSuperSites")),
        Config::Matchers() << Config::Boolean::create(),
        FormatFileConfig::defaultReplaceSuperSites()
    );
    structure.addKey(
        QString(QLL("wrapBegin")),
        Config::Matchers() << Config::Numbers::create(20, 200),
        QString(QLL("75"))
    );
    structure.addKey(
        QString(QLL("wrapMax")),
        Config::Matchers() << Config::Numbers::create(20, 200, 1),
        QString(QLL("80"))
    );
    structure.addKey(
        QString(QLL("wrapStringLines")),
        Config::Matchers() << Config::Numbers::create(
            0,
            std::numeric_limits<qint64 >::max(),
            1
        ),
        QString(QLL("3"))
    );
    structure.addKey(
        QString(QLL("wrapTernaryAt")),
        Config::Matchers() << Config::Numbers::create(20, 200, 1),
        Config::Code(defaultWrapTernaryAtText)
    );
    QHash<QString, QString > onOff;
    onOff.insert(QString(QLL("on")), QString(QLL("true")));
    onOff.insert(QString(QLL("off")), QString(QLL("false")));
    structure.addKey(
        QString(QLL("wrapTernaryCondition")),
        Config::Matchers() << Config::Boolean::create(),
        QString(QLL("false")),
        onOff
    );
    structure.addKey(
        QString(QLL("joinTernary")),
        Config::Matchers() << Config::Boolean::create(),
        QString(QLL("true")),
        onOff
    );
    structure.addKey(
        QString(QLL("padding")),
        spacings,
        QString(QLL("    ")),
        aliases
    );
    structure.addKey(
        QString(QLL("wrapChainAt")),
        Config::Matchers() << Config::Boolean::create(),
        Config::Code(defaultWrapChainAtText),
        QHash<QString, QString >(),
        Q_NULLPTR,
        true
    );
    structure.addFollower(
        QString(QLL("wrapArgsAt")),
        QString(QLL("wrapChainAt"))
    );
    structure.addKey(
        QString(QLL("wrapSignatureAt")),
        Config::Matchers() << Config::Boolean::create(),
        Config::Code(defaultWrapSignatureAtText),
        QHash<QString, QString >(),
        Q_NULLPTR,
        true
    );
    QHash<QString, QString > signatureStyles;
    signatureStyles.insert(QString(QLL("open")), QString(QLL("wrap")));
    signatureStyles.insert(QString(QLL("expand")), QString(QLL("wrap")));
    signatureStyles.insert(QString(QLL("pad")), QString(QLL("compact")));
    signatureStyles.insert(QString(QLL("close")), QString(QLL("compact")));
    signatureStyles.insert(
        QString(QLL("closed")),
        QString(QLL("compact"))
    );
    signatureStyles.insert(
        QString(QLL("collapse")),
        QString(QLL("compact"))
    );
    signatureStyles.insert(
        QString(QLL("keep")),
        QString(QLL("keep-as-is"))
    );
    structure.addKey(
        QString(QLL("wrapSignatureStyle")),
        QStringList() << QString(QLL("wrap"))
            << QString(QLL("compact"))
            << QString(QLL("keep-as-is")),
        Config::Code(defaultWrapSignatureStyleText),
        signatureStyles
    );
    structure.addKey(
        QString(QLL("wrapSpecifiers")),
        Config::Matchers() << Config::Boolean::create(),
        Config::Code(defaultWrapSpecifiersText),
        QHash<QString, QString >(),
        Q_NULLPTR,
        true
    );
    structure.addKey(
        QString(QLL("wrapArgsOver")),
        Config::Matchers() << Config::Numbers::create(
            1,
            std::numeric_limits<qint64 >::max(),
            1
        ) << Config::Boolean::create(),
        QString(QLL("3")),
        QHash<QString, QString >(),
        &FormatConditionContext::setCountObjects
    );
    structure.addKey(
        QString(QLL("wrapConditionsOver")),
        Config::Matchers() << Config::Numbers::create(
            0,
            std::numeric_limits<qint64 >::max(),
            1
        ),
        Config::Code(defaultWrapConditionsOverText),
        QHash<QString, QString >(),
        &FormatConditionContext::setCountObjects
    );
    structure.addKey(
        QString(QLL("wrapConditionsPer")),
        QStringList() << QString(QLL("line"))
            << QString(QLL("pair"))
            << QString(QLL("pair-bundle"))
            << QString(QLL("pair-root")),
        QString(QLL("pair-bundle"))
    );
    structure.addKey(
        QString(QLL("joinArgs")),
        Config::Matchers() << Config::Numbers::create(
            1,
            std::numeric_limits<qint64 >::max(),
            1
        ),
        QString(QLL("1")),
        QHash<QString, QString >(),
        &FormatConditionContext::setCountObjects
    );
    structure.addKey(
        QString(QLL("operatorPadding")),
        Config::Matchers() << Config::Numbers::create(
            0,
            std::numeric_limits<qint64 >::max(),
            1
        ),
        QString::fromLatin1(defaultOperatorPaddingText),
        QHash<QString, QString >(),
        &FormatConditionContext::setCountObjects
    );
    structure.addKey(
        QString(QLL("operatorPlacement")),
        QStringList() << QString(QLL("start")) << QString(QLL("middle")),
        Config::Code(defaultOperatorPlacementText)
    );
    structure.addKey(
        QString(QLL("wrapSubChain")),
        QStringList() << QString(QLL("always"))
            << QString(QLL("wrap-begin"))
            << QString(QLL("wrap-end"))
            << QString(QLL("never")),
        QString(QLL("always"))
    );
    structure.addKey(
        QString(QLL("target")),
        QStringList() << QString(QLL("long")) << QString(QLL("any")),
        QString(QLL("long"))
    );
    structure.addKey(
        QString(QLL("compact")),
        FormatFileConfig::compactChoices(),
        Config::Code(defaultCompactText)
    );
    structure.addKey(
        QString(QLL("reusePadding")),
        FormatFileConfig::compactChoices(),
        Config::Code(defaultReusePaddingText)
    );
    structure.addKey(
        QString(QLL("joinChain")),
        FormatFileConfig::compactChoices(),
        Config::Code(defaultJoinChainText)
    );
    structure.addKey(
        QString(QLL("wrapMistakes")),
        FormatFileConfig::wrapMistakesWords(),
        Config::Code(defaultWrapMistakesText)
    );
    structure.addKey(
        QString(QLL("typeArgSpace")),
        Config::Matchers() << Config::Boolean::create(),
        QString(QLL("false"))
    );
    structure.addAlias(
        QString(QLL("templateCloseSpace")),
        QString(QLL("typeArgSpace"))
    );
    structure.addKey(
        QString(QLL("bodyBraces")),
        Config::Matchers() << Config::Boolean::create(),
        QString(QLL("true"))
    );
    Config::Section comments(QString(QLL("Comments")));
    comments.extendPrefixed(structure, QString(QLL("wrap")));
    comments.addKey(
        QString(QLL("wrapExtendsForKeywords")),
        Config::Matchers() << Config::Numbers::create(0, 100, 1),
        QString(QLL("20"))
    );
    comments.addKey(
        QString(QLL("wrapEmptyLimit")),
        Config::Matchers() << Config::Numbers::create(0, 100, 1),
        QString(QLL("8"))
    );
    comments.addKey(
        QString(QLL("wrapComma")),
        QStringList() << QString(QLL("soft")) << QString(QLL("hard")),
        QString(QLL("soft"))
    );
    QHash<QString, QString > dotAliases;
    dotAliases.insert(QString(QLL("keep")), QString(QLL("keep-as-is")));
    comments.addKey(
        QString(QLL("wrapDot")),
        QStringList() << QString(QLL("soft"))
            << QString(QLL("hard"))
            << QString(QLL("always"))
            << QString(QLL("keep-as-is")),
        QString(QLL("hard")),
        dotAliases
    );
    QHash<QString, QString > unwrapAliases;
    unwrapAliases.insert(QString(QLL("on")), QString(QLL("true")));
    unwrapAliases.insert(QString(QLL("off")), QString(QLL("false")));
    comments.addKey(
        QString(QLL("unwrapCode")),
        Config::Matchers() << Config::Boolean::create(),
        Config::Code(defaultUnwrapCodeText),
        unwrapAliases
    );
    comments.addKey(
        QString(QLL("target")),
        QStringList() << QString(QLL("long")) << QString(QLL("any"))
            << QString(QLL("none")),
        QString(QLL("long"))
    );
    QHash<QString, QString > signs;
    signs.insert(QString(QLL("at")), QString(QLL("@")));
    signs.insert(QString(QLL("backslash")), QString(QLL("\\")));
    comments.addKey(
        QString(QLL("docTagSign")),
        QStringList() << QString(QLL("@")) << QString(QLL("\\")),
        QString(QLL("@")),
        signs
    );
    comments.addKey(
        QString(QLL("markNamespaceEnd")),
        Config::Matchers() << Config::Flags::create(
            QString(QLL("FormatFileConfig::MarkNamespaceStyle")),
            true
        ),
        QString(QLL("text"))
    );
    this->addSection(comments);
    Config::Section relations(QString(QLL("Relations")));
    relations.addKey(
        QString(QLL("thisMode")),
        Config::Matchers() << Config::Boolean::create(),
        Config::Code(defaultThisModeText)
    );
    this->addSection(relations);
    this->addSection(structure);
    Config::Section replaceTypes(QString(QLL("Replace.types")));
    replaceTypes.addKey(
        QString(QLL("target")),
        Config::Matchers() << Config::Boolean::create(),
        QString(QLL("isNew"))
    );
    replaceTypes.addKey(
        QString(QLL("action")),
        QStringList() << QString(QLL("replace")) << QString(QLL("report")),
        QString(QLL("replace"))
    );
    replaceTypes.setOpen(
        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(
            new FormatReplacementMatcher
        ) << Config::Word::create(QString(QLL("keep-as-is")))
    );
    this->addSection(replaceTypes);
    Config::Section code(QString(QLL("Code")));
    code.addKey(
        QString(QLL("nameMismatch")),
        QStringList() << QString(QLL("warn"))
            << QString(QLL("error"))
            << QString(QLL("critical")),
        QString(QLL("warn"))
    );
    QHash<QString, QString > macroAliases;
    macroAliases.insert(QString(QLL("false")), QString(QLL("off")));
    macroAliases.insert(QString(QLL("no")), QString(QLL("off")));
    macroAliases.insert(QString(QLL("true")), QString(QLL("on")));
    macroAliases.insert(QString(QLL("yes")), QString(QLL("on")));
    code.addKey(
        QString(QLL("macroExpand")),
        QStringList() << QLL("off") << QLL("partial") << QLL("on"),
        QString(QLL("off")),
        macroAliases
    );
    code.addKey(
        QString(QLL("macroBlocks")),
        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(
            new FormatNameListMatcher(
                QString(QLL("^[A-Za-z_][A-Za-z0-9_]*$")),
                QString(QLL("a list of macro names")),
                true
            )
        ),
        FormatFileConfig::defaultMacroBlocks().join(QString(QLL(", ")))
    );
    code.addKey(
        QString(QLL("compilers")),
        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(
            new FormatNameListMatcher(
                QString(QLL("^[A-Za-z0-9+._-]+$")),
                QString(QLL("a list of qmake specs, such as win32-msvc2010, or nothing")),
                true
            )
        ),
        QString()
    );
    code.addKey(
        QString(QLL("root")),
        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(
            new FormatPathMatcher
        ),
        QString()
    );
    code.addKey(
        QString(QLL("includePrefix")),
        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(
            new FormatPathMatcher
        ),
        Config::Code("CONFIG_DIR")
    );
    code.addKey(
        QString(QLL("includePaths")),
        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(
            new FormatNameListMatcher(
                QString(QLL("^.+$")),
                QString(QLL("a list of folders relative to includePrefix, such as [src, include], or nothing")),
                true
            )
        ),
        QString()
    );
    this->addSection(code);
    Config::Section lint(QString(QLL("Lint")));
    lint.addKey(
        QString(QLL("standards")),
        Config::Matchers() << QSharedPointer<const Config::ValueMatcher >(
            new FormatNameListMatcher(
                QString(QLL("^[A-Za-z0-9+]+$")),
                QString(QLL("a list of C++ standards, such as c++11 or [c++11, c++17]")),
                false
            )
        ),
        QString(QLL("c++11"))
    );
    lint.addKey(
        QString(QLL("byRefVariable")),
        FormatFileConfig::lintLevels(),
        Config::Code(defaultByRefVariableText)
    );
    lint.addKey(
        QString(QLL("inlineOverride")),
        Config::Matchers() << Config::Name::create()
            << Config::Word::create(QString())
            << Config::Choice::create(),
        QString(QLL("override"))
    );
    this->addSection(lint);
}

/*!
    Builds the schema of the settings once, which schema() answers and the
    pieces that resolve() converts with ask (see FormatSchema).
*/
Q_GLOBAL_STATIC(FormatSchema, sharedSchema)

/*!
    Answers the schema of the settings, which it builds at the first call and
    every later call answers (see FormatSchema).
*/
QRef<const Config::Schema > FormatFileConfig::schema()
{
    return sharedSchema();
}

/*!
    Resolves @a program, which a setting @a key (`<section>.<key>`) compiled,
    at the place that @a context answers (see Config::Condition::resolve()),
    into the value of the type that the setting takes, as its matchers in
    the schema convert it (see Config::Schema::convert()): whether a
    condition holds, the number a count gives, or the word a choice picks.
    The context records whether resolution and conversion passed;
    a missing term or an invalid result leaves its default to decide.
*/
QVariant FormatFileConfig::resolve(
        const QString & key,
        const QStringList & program,
        const Config::Evaluator::Context *context)
{
    return FormatFileConfig::schema()->resolve(key, program, context);
}

/*!
    Builds the count that @a count, the number of a count setting (such as
    `joinArgs`, which takes any qint64 from 1 on), stands for as an int:
    past the int range, that range's end, which no list reaches.
*/
int FormatFileConfig::countOf(const QVariant & count)
{
    // Parses string numeric range or value representations such as `"2"`.
    if (count.type() == QVariant::String) {
        const QList<qint64 > numbers = Config::Numbers::parse(count.toString());
        // Bounds the first parsed value to the `int` range when non-empty.
        if ( ! numbers.isEmpty()) {
            return int(qBound(
                qint64(std::numeric_limits<int >::min()),
                numbers.first(),
                qint64(std::numeric_limits<int >::max())
            ));
        }
    }
    return int(qBound(
        qreal(std::numeric_limits<int >::min()),
        count.toDouble(),
        qreal(std::numeric_limits<int >::max())
    ));
}

/*!
    Resolves @a program, which the setting @a key compiled, at the place
    that @a context answers. Keeps values that do not depend on the place.
*/
QVariant FormatFileConfig::resolveCached(
        const QString & key,
        const QStringList & program,
        const Config::Evaluator::Context *context
    ) const
{
    bool found = false;
    QVariant value = this->m_cache.get(key, program, &found);
    // Returns cached invariant setting values without re-evaluating `program`.
    if (found) {
        context->markResolved();
        return value;
    }
    const Config::CacheScope scope(key);
    Q_UNUSED(scope);
    value = FormatFileConfig::schema()->resolve(key, program, context);
    // Caches valid position-independent results when `Cache::skip` unset.
    if (value.isValid()) {
        this->m_cache.add(key, program, value);
    }
    return value;
}

/*!
    Builds the program that the value text of the setting @a key compiled
    before, or names none while no ask compiled that text.
*/
const QStringList *FormatFileConfig::compiledProgram(const QString & key) const
{
    const QHash<QString, QStringList >::const_iterator known =
        m_programCache.constFind(key);
    // Answers the kept program, which these settings keep until a new load.
    if (known != m_programCache.constEnd()) {
        return &*known;
    }
    return Q_NULLPTR;
}

/*!
    Keeps @a program, which the value text of the setting @a key compiled,
    to spare the compile of each later ask of the same text.
*/
void FormatFileConfig::keepProgram(
        const QString & key,
        const QStringList & program
    ) const
{
    m_programCache.insert(key, program);
}

/*!
    Resolves @a key from these settings at @a context.
*/
QVariant FormatFileConfig::resolveSetting(
        const QString & key,
        const Config::Evaluator::Context *context
    ) const
{
    // Breaks cyclic `cfg.<key>` references cleanly with an explicit error.
    if (Config::Cache::isResolving(key)) {
        context->markResolveFailed(
            QString(QLL("recursive setting %1")).arg(key)
        );
        return QVariant();
    }
    const QRef<const Config::Schema > schema = FormatFileConfig::schema();
    const QString text = settings.value(schema, key);
    // Answers from the program this setting's text compiled before, which
    // spares both the compile and the schema lookup of each ask at a place.
    const QStringList *known = this->compiledProgram(key);
    if (known) {
        return this->resolveCached(key, *known, context);
    }
    const Config::Key field = schema->key(key);
    const bool expression = schema->isExpression(key, text, context);
    // Resolves non-expression values via literal matchers or
    // direct schema cast.
    if ( ! expression) {
        // Checks key matchers for a fast context-aware literal conversion.
        const int matchersCount = field.matchers.size();
        for (int i = 0; i < matchersCount; ++i) {
            const Config::Match matched =
                field.matchers.at(i)->matchLiteral(text, context);
            // Evaluates and marks resolved when matcher `i`
            // accepts literal text.
            if (matched.isValid) {
                const QVariant literal =
                    field.matchers.at(i)->settingValue(
                        matched.result,
                        context
                    );
                // Signals resolution success vs missing
                // context on literal match.
                if (literal.isValid()) {
                    context->markResolved();
                } else {
                    // Marks failure when the matched literal yielded no value.
                    context->markResolveFailed(
                        QString(QLL("cannot resolve setting %1")).arg(key)
                    );
                }
                return literal;
            }
        }
        const QVariant literal = schema->convert(key, text);
        // Accepts raw converted literal value when `schema->convert` succeeds.
        if (literal.isValid()) {
            context->markResolved();
            return literal;
        }
    }
    const QStringList program = schema->compile(key, text, context);
    // Records compile errors and returns invalid when `text` fails parsing.
    if ( ! context->lastCompiled()) {
        context->markResolveFailed(context->lastErrorForCompile());
        return QVariant();
    }
    // Keeps the program of a setting that reads its place, which the next
    // ask of the same text answers without another compile.
    if (expression) {
        this->keepProgram(key, program);
    }
    return this->resolveCached(key, program, context);
}

bool FormatFileConfig::hasExpression(const QString & key) const
{
    // Answers again what these settings told of the key at the first ask.
    const QHash<QString, bool >::const_iterator known =
        m_expressionCache.constFind(key);
    if (known != m_expressionCache.constEnd()) {
        return *known;
    }
    const bool expression = this->computedHasExpression(key);
    m_expressionCache.insert(key, expression);
    return expression;
}

/*!
    Tells whether the settings hold an expression, rather than a plain value,
    for @a key; this parses the text of the setting on each call.
*/
bool FormatFileConfig::computedHasExpression(const QString & key) const
{
    // Treated as literal defaults when no parsed settings values are stored.
    if (settings.values.isEmpty()) {
        return false;
    }
    const QRef<const Config::Schema > schema = FormatFileConfig::schema();
    const Config::Key field = schema->key(key);
    const QString text = settings.value(*schema, key);
    const Config::Evaluator::CompileContext context;
    bool expression = schema->isExpression(key, text, &context);
    // Falls back to matcher and schema literal checks for non-obvious text.
    if ( ! expression) {
        expression = field.allowsCode();
        // Clears `expression` if any key matcher claims `text` literally.
        const int matchersCount = field.matchers.size();
        for (int i = 0; i < matchersCount; ++i) {
            // Treats `text` as a literal once a matcher accepts it verbatim.
            if (field.matchers.at(i)->matchLiteral(text, &context).isValid) {
                expression = false;
                break;
            }
        }
        // Clears `expression` if schema conversion parses a constant directly.
        if (expression && schema->convert(key, text).isValid()) {
            expression = false;
        }
    }
    return expression;
}

/*!
    Logs @a error, a condition that did not compile; @a mismatched tells a
    name mismatch, which `[Code] nameMismatch = error` logs as an error.
*/
static void reportCondition(
        const QString & error,
        bool mismatched)
{
    // Routes explicit name mismatches through `qCritical`; others `qWarning`.
    if (mismatched) {
        qCritical("Invalid format condition: %s", qPrintable(error));
        return;
    }
    qWarning("Invalid format condition: %s", qPrintable(error));
}

/*!
    Compiles the condition @a text into @a program, over the names of
    FormatScopeConditions or, when @a words is given, the choice of those words
    (see Config::Condition::compile()); a text that does not compile leaves
    @a program at its default, and is logged. A name that differs from a
    known one in case alone is handled as @a mismatch says; for `critical`,
    returns false with @a error, and the file keeps its text.
*/
static bool compileCondition(
        const QString & text,
        QStringList *program,
        Config::NameMismatch mismatch = Config::NameMismatchWarn,
        QString *error = Q_NULLPTR,
        const QStringList *words = Q_NULLPTR,
        const QString & section = QString())
{
    const Config::CfgSectionScope sectionScope(section);
    const Config::Evaluator::CompileContext context(
        FormatScopeConditions::names(),
        words,
        mismatch
    );
    const QStringList compiled = Config::Condition::compile(
        text,
        &context
    );
    // Rejects under critical mismatch mode or logs while keeping defaults.
    if ( ! context.lastCompiled()) {
        // Aborts loading immediately on case mismatch in `critical` mode.
        if (context.mismatched()
            && mismatch == Config::NameMismatchCritical
        ) {
            *error = context.lastErrorForCompile();
            program->clear();
            return false;
        }
        reportCondition(
            context.lastErrorForCompile(),
            context.mismatched()
        );
        return true;
    }
    *program = compiled;
    return true;
}

/*!
    Compiles the setting @a key of @a parser into @a program: the program
    that schema() compiled for the key's default, which is the key's value
    when no file sets it (see Config::Code), else the condition the value
    holds (see compileCondition()).
*/
static bool readProgram(
        const Config::Parser & parser,
        const QString & key,
        QStringList * program,
        Config::NameMismatch mismatch,
        QString * error,
        const QStringList * words = Q_NULLPTR)
{
    const Config::Key schemaKey = parser.schema().key(key);
    const QString value = parser.rawCode(key);
    const QStringList defaultProgram = parser.schema().programFor(key);
    // Reuses precompiled schema default program when setting stayed default.
    if ( ! defaultProgram.isEmpty() && value == schemaKey.defaultValue) {
        *program = defaultProgram;
        return true;
    }
    return compileCondition(
        value,
        program,
        mismatch,
        error,
        words,
        parser.schema().sectionOf(key).name()
    );
}

/*!
    Builds the default `[Structure] typedefSuper`, for a file whose `.formatrc`
    files leave it unset.
*/
QString FormatFileConfig::defaultTypedefSuper()
{
    return QString::fromLatin1(defaultTypedefSuperText);
}

/*!
    Builds the default `[Structure] replaceSuperSites`, for files no
    `.formatrc` sets it for.
*/
QString FormatFileConfig::defaultReplaceSuperSites()
{
    return QString::fromLatin1(defaultReplaceSuperSitesText);
}

/*!
    Reads the command line's settings @a config into @a parser, after any
    `.formatrc` it read: the `--config-add` files, then the `-c` assignments;
    returns false, with @a error, for a setting outside of the schema.
*/
bool FormatFileConfig::readConfig(
        Config::Parser *parser,
        const FormatConfig & config,
        const QString & path,
        QString *error)
{
    // Applies `--config-add` override files in command-line order.
    const int addsCount = config.adds.size();
    for (int i = 0; i < addsCount; ++i) {
        // Stops and reports `error` if an override file fails validation.
        if ( ! parser->readFile(config.adds.at(i), error)) {
            return false;
        }
    }
    // Applies inline `-c section.key=value` assignments in order.
    const int assignmentsCount = config.assignments.size();
    for (int i = 0; i < assignmentsCount; ++i) {
        QString reason;
        // Stops with `-c <reason>` if any CLI assignment is invalid.
        if ( ! parser->assign(config.assignments.at(i), &reason)) {
            *error = QLL("-c ") + reason;
            return false;
        }
    }
    // Applies the settings given for the longest command-line path that
    // holds `path`, after the run's own settings.
    if ( ! path.isEmpty() && ! config.pathAssignments.isEmpty()) {
        const QString target = QDir::cleanPath(
            QFileInfo(path).absoluteFilePath()
        );
        QString best;
        QHash<QString, QStringList >::const_iterator it =
            config.pathAssignments.constBegin();
        for (; it != config.pathAssignments.constEnd(); ++it) {
            const QString & scope = it.key();
            const bool within = target == scope
                || target.startsWith(
                    scope + (scope.endsWith(QLatin1Char('/'))
                        ? QString() : QString(QLatin1Char('/')))
                );
            if (within && scope.size() > best.size()) {
                best = scope;
            }
        }
        if ( ! best.isEmpty()) {
            const QStringList & scoped = config.pathAssignments.value(best);
            const int scopedCount = scoped.size();
            for (int i = 0; i < scopedCount; ++i) {
                QString reason;
                if ( ! parser->assign(scoped.at(i), &reason)) {
                    *error = QLL("-c ") + reason;
                    return false;
                }
            }
        }
    }
    return true;
}

/*!
    Reads the settings of the file at @a path into @a fileConfig: the
    `.formatrc` files from its project's root down to its folder (or the
    `--config-file` of @a config instead), then the rest of @a config;
    returns false, with @a error naming the file, the key, and the values it
    takes, for a setting the schema does not take.
*/
bool FormatFileConfig::load(
        const QString & path,
        const FormatConfig & config,
        FormatFileConfig *fileConfig,
        QString *error)
{
    Config::Parser parser(FormatFileConfig::schema());
    // Parses hierarchical `.formatrc` files and command-line overrides.
    if ( ! FormatFileConfig::readParser(path, config, &parser, error)) {
        return false;
    }
    QString reason;
    // Converts validated keys into `fileConfig` and checks name mismatches.
    if ( ! FormatFileConfig::fromParser(parser, fileConfig, &reason)) {
        *error = QString(QLL("%1: [Code] nameMismatch = critical: %2"))
            .arg(path, reason);
        return false;
    }
    fileConfig->projectIncludePaths.clear();
    if (fileConfig->macroExpand != MacroOff) {
        fileConfig->projectIncludePaths = FormatProjectPaths::includePaths(
            path,
            fileConfig->root,
            fileConfig->compilers,
            config.qmake
        );
    }
    return true;
}

/*!
    Reads the settings for @a path and @a config into @a parser, reporting
    validation errors in @a error.
*/
bool FormatFileConfig::readParser(
        const QString &path,
        const FormatConfig &config,
        Config::Parser *parser,
        QString *error)
{
    // Reads explicit `--config-file` or walks hierarchical `.formatrc` files.
    if ( ! config.file.isEmpty()) {
        // Aborts when the explicit config file cannot be parsed.
        if ( ! parser->readFile(config.file, error)) {
            return false;
        }
    } else if ( ! path.isEmpty()
        && ! parser->readLevels(path, FormatFileConfig::fileName(), error)
    ) {
        // Aborts when directory-level `.formatrc` files contain errors.
        return false;
    }
    // Layers CLI `--config-add` and `-c` overrides over loaded file keys.
    if ( ! FormatFileConfig::readConfig(parser, config, path, error)) {
        return false;
    }
    return true;
}

/*!
    Tells whether @a program, which Config::Condition::compile() made, is a
    constant: numbers and signs alone, no name and no call.
*/
static bool isConstant(const QStringList & program)
{
    // Rejects programs that are not compiled expression bytecode.
    if (program.isEmpty() || program.first() != QLL("@expression")) {
        return false;
    }
    // Rejects programs referencing any variable lookup or function call.
    const int programCount = program.size();
    for (int i = 1; i < programCount; ++i) {
        const QString & item = program.at(i);
        // Permits only pure numeric literals, operators, and branch opcodes.
        if ( ! item.startsWith(QLL("n:"))
            && ! item.startsWith(QLL("op:"))
            && ! item.startsWith(QLL("jfalse:"))
            && ! item.startsWith(QLL("jtrue:"))
            && ! item.startsWith(QLL("jelse:"))
            && ! item.startsWith(QLL("goto:"))
        ) {
            return false;
        }
    }
    return true;
}

/*!
    Builds the columns of @a value, a wrap column setting such as `wrapBegin = 75 | 51`,
    in order (see Config::Numbers::parse()); its schema keeps each one
    within the int range.
*/
static QList<int > columnsOf(const QString & value)
{
    const QList<qint64 > numbers = Config::Numbers::parse(value);
    QList<int > columns;
    // Narrow-converts validated 64-bit schema numbers into column integers.
    const int numbersCount = numbers.size();
    for (int i = 0; i < numbersCount; ++i) {
        columns << int(numbers.at(i));
    }
    return columns;
}

/*!
    Compiles the setting @a key of @a parser into @a program and handles
    name mismatches as @a mismatch specifies.
*/
static bool compileSetting(
        const Config::Parser & parser,
        const QString & key,
        QStringList *program,
        Config::NameMismatch mismatch,
        QString *error)
{
    const Config::Evaluator::CompileContext context(
        FormatScopeConditions::names(),
        Q_NULLPTR,
        mismatch
    );
    const QStringList compiled = parser.schema().compile(
        key,
        parser.rawCode(key),
        &context
    );
    // Rejects under critical mismatch mode or logs while keeping defaults.
    if ( ! context.lastCompiled()) {
        // Fails loading under critical mismatch mode on identifier typos.
        if (context.mismatched()
            && mismatch == Config::NameMismatchCritical
        ) {
            *error = context.lastErrorForCompile();
            program->clear();
            return false;
        }
        reportCondition(
            context.lastErrorForCompile(),
            context.mismatched()
        );
        return true;
    }
    *program = compiled;
    return true;
}

/*!
    Reads the setting @a key of @a parser, which takes a count or a
    condition: a count, or math that gives one (such as `1 + 7 - 3`), goes
    to @a count, as the setting converts it (see FormatFileConfig::resolve()),
    and clears @a program; any other condition is compiled into @a program,
    which then decides in place of the count. Returns false, with @a error,
    when a name mismatch fails it under @a mismatch `critical`.
*/
static bool readCountOrCondition(
        const Config::Parser & parser,
        const QString & key,
        int *count,
        QStringList *program,
        Config::NameMismatch mismatch,
        QString *error)
{
    const Config::Key schemaKey = parser.schema().key(key);
    const QString value = parser.rawCode(key);
    const QStringList defaultProgram = parser.schema().programFor(key);
    // Reuses precompiled default program when setting matches default text.
    if ( ! defaultProgram.isEmpty() && value == schemaKey.defaultValue) {
        *program = defaultProgram;
        return true;
    }
    bool isNumber = false;
    const qint64 number = value.toLongLong(&isNumber);
    // Stores plain integer settings directly in `*count` with no program.
    if (isNumber) {
        *count = FormatFileConfig::countOf(number);
        program->clear();
        return true;
    }
    // Compiles conditional or arithmetic expressions for `key`.
    if ( ! compileSetting(parser, key, program, mismatch, error)) {
        *count = 0;
        return false;
    }
    // Folds context-free constant arithmetic into `*count` ahead of time.
    if (isConstant(*program)) {
        const Config::Evaluator::Context context(false);
        const QVariant constant = FormatFileConfig::resolve(
            key,
            *program,
            &context
        );
        // Discards bytecode when constant folding yields a valid integer.
        if (context.lastResolvePassed()) {
            *count = FormatFileConfig::countOf(constant);
            program->clear();
        }
    }
    return true;
}

/*!
    Builds @a entries, the lines of `[Replace.types]` in their order, with
    each `&` of a key expanded: a key that starts with `&` takes the key of
    the latest line that does not, in place of that `&`. A second `&` in a
    key sets what a later `&` stands for to the expanded text before it, and
    drops out; hence `&::Inner&::make*` under `::A` is `::A::Inner::make*`,
    and a later `&` stands for `::A::Inner`.

    ```ini
    [Replace.types]
    ::Foo = ::Bar
    &::make* = &::create*
    ```
*/
QList<QPair<QString, QString > > FormatFileConfig::expandPrevious(
        const QList<QPair<QString, QString > > & entries)
{
    QList<QPair<QString, QString > > expanded;
    QString previous;
    // Expands shorthand leading `&` and second `&` anchors across entries.
    const int entriesCount = entries.size();
    for (int i = 0; i < entriesCount; ++i) {
        QString key = entries.at(i).first;
        // Records full keys as new anchors or expands `&` shorthand prefixes.
        if ( ! key.startsWith(QLatin1Char('&'))) {
            previous = key;
        } else {
            // Substitutes leading `&` and updates anchor at optional 2nd `&`.
            key = previous + key.mid(1);
            const int second = key.indexOf(
                QLatin1Char('&'),
                previous.size()
            );
            // Splits out the second `&` as the prefix for subsequent keys.
            if (second >= 0) {
                previous = key.left(second);
                key.remove(second, 1);
            }
        }
        expanded.append(qMakePair(key, entries.at(i).second));
    }
    return expanded;
}

/*!
    Checks the condition @a text over @a names, as @a mismatch says (see
    compileCondition()), for a setting that a rule compiles later: on a
    name mismatch, `error` puts @a defaultValue in @a text, and `critical`
    returns false with @a error.
*/
static bool checkCondition(
        QString *text,
        const QStringList & names,
        const QString & defaultValue,
        Config::NameMismatch mismatch,
        QString *error,
        const QString & section)
{
    const Config::CfgSectionScope sectionScope(section);
    const Config::Evaluator::CompileContext context(
        names,
        Q_NULLPTR,
        mismatch
    );
    Config::Condition::compile(*text, &context);
    // Accepts cleanly compiled expressions or non-mismatching fallback text.
    if (context.lastCompiled() || ! context.mismatched()) {
        return true;
    }
    // Fails parsing immediately on name mismatch when `critical` is set.
    if (mismatch == Config::NameMismatchCritical) {
        *error = context.lastErrorForCompile();
        return false;
    }
    reportCondition(context.lastErrorForCompile(), true);
    *text = defaultValue;
    return true;
}

FormatFileConfig::WrapDot FormatFileConfig::wrapDotOf(const QString & value)
{
    const QString word = value.trimmed().toLower();
    if (word == QLL("always")) {
        return WrapDotAlways;
    }
    if (word == QLL("keep-as-is") || word == QLL("keep")) {
        return WrapDotKeep;
    }
    return word == QLL("soft") ? WrapDotSoft : WrapDotHard;
}

class FormatSettingsContext : public FormatConditionContext
{
public:

    inline explicit FormatSettingsContext(const FormatFileConfig *config)
        : m_config(config) {}
    inline const FormatFileConfig *fileConfig() const Q_DECL_OVERRIDE_IL
    { return m_config; }
private:
    const FormatFileConfig *m_config;
};

/*!
    Converts the validated values in @a parser to @a fileConfig.
    The conditions handle a name that differs from a known one in case
    alone as `[Code] nameMismatch` says (see Config::NameMismatch);
    returns false, with @a error, for such a name under `critical`.
*/
bool FormatFileConfig::fromParser(
        Config::Parser &parser,
        FormatFileConfig *fileConfig,
        QString *error)
{
    fileConfig->settings = parser.settings();
    fileConfig->m_expressionCache.clear();
    fileConfig->m_programCache.clear();
    const FormatSettingsContext settingsContext(fileConfig);
    const Config::Evaluator::Context *previousContext = parser.setContext(
        &settingsContext
    );
    Q_DEFER { parser.setContext(previousContext); };
    const Config::NameMismatch mismatch = Config::Condition::nameMismatch(
        parser.code(QString(QLL("code.nameMismatch")))
    );
    fileConfig->nameMismatch = mismatch;
    fileConfig->standards = listItems(
        parser.code(QString(QLL("lint.standards")))
    );
    const QString macroMode = parser.value(
        QString(QLL("code.macroExpand"))
    ).toString();
    fileConfig->macroExpand = macroMode == QLL("on") ? MacroOn
        : macroMode == QLL("partial") ? MacroPartial : MacroOff;
    fileConfig->macroBlocks = listItems(
        parser.code(QString(QLL("code.macroBlocks")))
    );
    fileConfig->compilers = listItems(
        parser.code(QString(QLL("code.compilers")))
    );
    fileConfig->root = parser.code(QString(QLL("code.root")));
    fileConfig->includePrefix = parser.code(
        QString(QLL("code.includePrefix"))
    ).trimmed();
    // Uses no prefix where even the default `CONFIG_DIR` has no file.
    if (fileConfig->includePrefix == QLL("CONFIG_DIR")) {
        fileConfig->includePrefix.clear();
    }
    fileConfig->includePaths = listItems(
        parser.code(QString(QLL("code.includePaths")))
    );
    fileConfig->inlineOverride = FormatFileConfig::inlineMarker(
        parser.rawCode(QString(QLL("lint.inlineOverride"))),
        *fileConfig
    );
    fileConfig->byRefVariable = FormatFileConfig::lintLevel(
        parser.rawCode(QString(QLL("lint.byRefVariable"))),
        *fileConfig
    );
    fileConfig->extensions = parser.code(QString(QLL("general.extensions")));
    fileConfig->typedefSuper = parser.rawCode(
        QString(QLL("structure.typedefSuper"))
    );
    fileConfig->replaceSuperSites = parser.rawCode(
        QString(QLL("structure.replaceSuperSites"))
    );
    fileConfig->replaceTypesTarget = parser.rawCode(
        QString(QLL("replace.types.target"))
    );

    // Reports the mismatches of the conditions that rules compile later;
    // those rules then use the names meant.
    const QStringList superChoices = FormatFileConfig::superChoices();
    const QStringList superNames = FormatFileConfig::superConditionNames()
        + FormatScopeConditions::names();
    const Config::Evaluator::CompileContext superContext(
        superNames,
        &superChoices,
        mismatch
    );
    const QString structureSection = parser.schema()
        .sectionOf(QString(QLL("structure.typedefSuper")))
        .name();
    {
        const Config::CfgSectionScope sectionScope(structureSection);
        Config::Condition::compile(
            fileConfig->typedefSuper,
            &superContext
        );
    }
    // Rejects or resets `typedefSuper` on case mismatch before final compile.
    if ( ! superContext.lastCompiled() && superContext.mismatched()) {
        // Aborts loading on `typedefSuper` mismatch in `critical` mode.
        if (mismatch == Config::NameMismatchCritical) {
            *error = superContext.lastErrorForCompile();
            return false;
        }
        reportCondition(superContext.lastErrorForCompile(), true);
        fileConfig->typedefSuper = FormatFileConfig::defaultTypedefSuper();
    }
    // Validates `replaceSuperSites` and `replaceTypesTarget` condition names.
    if ( ! checkCondition(
            &fileConfig->replaceSuperSites,
            superNames,
            FormatFileConfig::defaultReplaceSuperSites(),
            mismatch,
            error,
            structureSection
        )
        || ! checkCondition(
            &fileConfig->replaceTypesTarget,
            FormatReplaceTypesContext().names(),
            parser.schema().key(QString(QLL("replace.types.target")))
                .defaultValue,
            mismatch,
            error,
            parser.schema().sectionOf(QString(QLL("replace.types.target")))
                .name()
        )
    ) {
        return false;
    }
    superContext.setMismatchMode(Config::NameMismatchIgnore);
    {
        const Config::CfgSectionScope sectionScope(structureSection);
        fileConfig->typedefSuperProgram = Config::Condition::compile(
            fileConfig->typedefSuper,
            &superContext
        );
    }
    const Config::Evaluator::CompileContext sitesContext(superNames);
    {
        const Config::CfgSectionScope sectionScope(structureSection);
        fileConfig->replaceSuperSitesProgram = Config::Condition::compile(
            fileConfig->replaceSuperSites,
            &sitesContext
        );
    }
    fileConfig->replaceTypesAction = parser.code(
        QString(QLL("replace.types.action"))
    );
    fileConfig->replaceTypes = FormatFileConfig::expandPrevious(
        parser.openEntries(QString(QLL("replace.types")))
    );
    const Config::Schema &schema = parser.schema();
    const QString refSuffix = QString(QLL("types.refSuffix"));
    const QString moveSuffix = QString(QLL("types.moveSuffix"));
    fileConfig->refSuffix = FormatFileConfig::toSpacing(
        parser.code(refSuffix),
        schema.key(refSuffix).defaultValue
    );
    fileConfig->moveSuffix = FormatFileConfig::toSpacing(
        parser.code(moveSuffix),
        schema.key(moveSuffix).defaultValue
    );
    fileConfig->wrapBegin
        = columnsOf(parser.code(QString(QLL("structure.wrapBegin"))));
    fileConfig->wrapMax = parser.value(QString(QLL("structure.wrapMax")))
        .toInt();
    fileConfig->wrapStringLines = parser.value(
        QString(QLL("structure.wrapStringLines"))
    ).toInt();
    fileConfig->wrapTernaryAt = parser.value(
        QString(QLL("structure.wrapTernaryAt"))
    ).toInt();
    fileConfig->wrapTernaryCondition = parser.value(
        QString(QLL("structure.wrapTernaryCondition"))
    ).toBool();
    fileConfig->joinTernary = parser.value(
        QString(QLL("structure.joinTernary"))
    ).toBool();
    fileConfig->typeArgSpace = parser.value(
        QString(QLL("structure.typeArgSpace"))
    ).toBool();
    fileConfig->padding = parser.code(
        QString(QLL("structure.padding"))
    ).toLatin1();
    const int scopes = Config::Scopes::count();
    // Lays out one operand per line where a condition misses a value.
    fileConfig->wrapConditionsOver = 1;
    const bool counted = readCountOrCondition(
        parser,
        QString(QLL("structure.wrapArgsOver")),
        &fileConfig->wrapArgsOver,
        &fileConfig->wrapArgsOverCondition,
        mismatch,
        error
    )
        && readCountOrCondition(
            parser,
            QString(QLL("structure.wrapConditionsOver")),
            &fileConfig->wrapConditionsOver,
            &fileConfig->wrapConditionsOverCondition,
            mismatch,
            error)
        && readCountOrCondition(
            parser,
            QString(QLL("structure.operatorPadding")),
            &fileConfig->operatorPadding,
            &fileConfig->operatorPaddingCondition,
            mismatch,
            error)
        && readCountOrCondition(
            parser,
            QString(QLL("structure.joinArgs")),
            &fileConfig->joinArgs,
            &fileConfig->joinArgsCondition,
            mismatch,
            error
        );
    Config::Scopes::popUntil(scopes);
    // Aborts if any count-or-condition setting failed validation.
    if ( ! counted) {
        return false;
    }
    fileConfig->operatorsInMiddle =
        parser.rawCode(QString(QLL("structure.operatorPlacement")))
        .trimmed().toLower()
            == QLL("middle");
    fileConfig->wrapSubChain = parser.code(
        QString(QLL("structure.wrapSubChain"))
    );
    fileConfig->wrapConditionsPer = parser.code(
        QString(QLL("structure.wrapConditionsPer"))
    );
    fileConfig->commentWrapBegin
        = columnsOf(parser.code(QString(QLL("comments.wrapBegin"))));
    fileConfig->commentWrapMax = parser.value(QString(QLL("comments.wrapMax")))
        .toInt();
    fileConfig->wrapExtendsForKeywords
        = parser.value(QString(QLL("comments.wrapExtendsForKeywords"))).toInt();
    fileConfig->wrapEmptyLimit = parser.value(QString(QLL("comments.wrapEmptyLimit")))
        .toInt();
    fileConfig->wrapComma = parser.code(QString(QLL("comments.wrapComma")))
            == QLL("hard") ? WrapCommaHard : WrapCommaSoft;
    fileConfig->wrapDot = FormatFileConfig::wrapDotOf(
        parser.code(QString(QLL("comments.wrapDot")))
    );
    const QString unwrapCode = parser.rawCode(
        QString(QLL("comments.unwrapCode"))
    ).trimmed().toLower();
    fileConfig->unwrapCode = true;
    fileConfig->unwrapCodeCondition.clear();
    const QVariant unwrapLiteral = parser.schema().convert(
        QString(QLL("comments.unwrapCode")), unwrapCode
    );
    if (unwrapLiteral.isValid()) {
        fileConfig->unwrapCode = unwrapLiteral.toBool();
    } else if ( ! readProgram(
        parser,
        QString(QLL("comments.unwrapCode")),
        &fileConfig->unwrapCodeCondition,
        mismatch,
        error
    )) {
        return false;
    }
    const QString target = parser.code(QString(QLL("comments.target")));
    fileConfig->commentTarget = target == QLL("any")
        ? CommentTargetAny : target == QLL("none")
            ? CommentTargetNone : CommentTargetLong;
    fileConfig->codeTarget = parser.code(QString(QLL("structure.target")))
            == QLL("any") ? CodeTargetAny : CodeTargetLong;
    fileConfig->compact = FormatFileConfig::compactOf(
        parser.rawCode(QString(QLL("structure.compact")))
    );
    fileConfig->reusePadding = FormatFileConfig::compactOf(
        parser.rawCode(QString(QLL("structure.reusePadding")))
    );
    fileConfig->joinChain = FormatFileConfig::compactOf(
        parser.rawCode(QString(QLL("structure.joinChain")))
    );
    fileConfig->docTagSign = parser.code(QString(QLL("comments.docTagSign")))
            == QLL("\\") ? '\\' : '@';
    fileConfig->markNamespaceEnd = 0;
    fileConfig->markNamespaceEndFallback = MarkNamespaceStyleText;
    bool namespaceEndFallbackSet = false;
    const QStringList namespaceEndParts = parser.code(
        QString(QLL("comments.markNamespaceEnd"))
    ).split(QLatin1Char('|'));
    const int namespaceEndCount = namespaceEndParts.size();
    for (int i = 0; i < namespaceEndCount; ++i) {
        const QString part = namespaceEndParts.at(i).trimmed().toLower();
        if (part == QLL("keep-as-is")) {
            fileConfig->markNamespaceEnd |= MarkNamespaceStyleKeepAsIs;
        } else if (part == QLL("code")) {
            fileConfig->markNamespaceEnd |= MarkNamespaceStyleCode;
            if ( ! namespaceEndFallbackSet) {
                fileConfig->markNamespaceEndFallback = MarkNamespaceStyleCode;
                namespaceEndFallbackSet = true;
            }
        } else if (part == QLL("text")) {
            fileConfig->markNamespaceEnd |= MarkNamespaceStyleText;
            if ( ! namespaceEndFallbackSet) {
                fileConfig->markNamespaceEndFallback = MarkNamespaceStyleText;
                namespaceEndFallbackSet = true;
            }
        }
    }
    const QStringList words = FormatFileConfig::wrapMistakesWords();
    const QStringList compactWords = FormatFileConfig::compactChoices();
    return readProgram(
        parser,
        QString(QLL("structure.compact")),
        &fileConfig->compactCondition,
        mismatch,
        error,
        &compactWords
    )
        && readProgram(
            parser,
            QString(QLL("structure.reusePadding")),
            &fileConfig->reusePaddingCondition,
            mismatch,
            error,
            &compactWords)
        && readProgram(
            parser,
            QString(QLL("structure.joinChain")),
            &fileConfig->joinChainCondition,
            mismatch,
            error,
            &compactWords)
        && readProgram(
            parser,
            QString(QLL("structure.wrapSpecifiers")),
            &fileConfig->wrapSpecifiers,
            mismatch,
            error)
        && readProgram(
            parser,
            QString(QLL("structure.bodyBraces")),
            &fileConfig->bodyBraces,
            mismatch,
            error)
        && readProgram(
            parser,
            QString(QLL("relations.thisMode")),
            &fileConfig->thisMode,
            mismatch,
            error)
        && readProgram(
            parser,
            QString(QLL("structure.wrapChainAt")),
            &fileConfig->wrapChainAt,
            mismatch,
            error)
        && readProgram(
            parser,
            QString(QLL("structure.wrapArgsAt")),
            &fileConfig->wrapArgsAt,
            mismatch,
            error)
        && readProgram(
            parser,
            QString(QLL("structure.wrapSignatureAt")),
            &fileConfig->wrapSignatureAt,
            mismatch,
            error)
        && readProgram(
            parser,
            QString(QLL("structure.wrapMistakes")),
            &fileConfig->wrapMistakes,
            mismatch,
            error,
            &words
        );
}

namespace {

/*!
    Answers a `[Lint]` key's choice from the settings it is given, as far as
    they are read: `hasStd()` from `[Lint] standards`, and `hasCompiler()`
    from `[Code] compilers` (see FormatConditionContext).
*/
class FormatLintContext : public FormatConditionContext
{
public:

    inline explicit FormatLintContext(const FormatFileConfig *config)
        : m_config(config) {}

    inline const FormatFileConfig *fileConfig() const Q_DECL_OVERRIDE_IL
    {
        return m_config;
    }

private:
    const FormatFileConfig *m_config;
};

/*!
    Resolves the `[Lint]` choice @a value into @a word, where `hasStd()`
    and `hasCompiler()` answer from @a config, as the setting @a key
    (`<section>.<key>`) converts it (see resolve());
    logs a choice that cannot pick one, naming that key, and returns false
    for such a choice.
*/
static bool resolveLintChoice(
        const QString & value,
        const FormatFileConfig & config,
        const QString & key,
        QString *word)
{
    const FormatLintContext context(&config);
    context.setMismatchMode(Config::NameMismatchWarn);
    QString error;
    const QStringList program = FormatFileConfig::schema()->compile(
        key,
        value,
        &context
    );
    // Evaluates compiled lint condition or logs compile error and warns.
    if (context.lastCompiled()) {
        const QVariant resolved = FormatFileConfig::resolve(
            key,
            program,
            &context
        );
        // Returns the resolved lint choice string when evaluation succeeds.
        if (context.lastResolvePassed()) {
            *word = resolved.toString();
            return true;
        }
        error = QString(QLL("cannot evaluate condition: %1")).arg(value);
    } else {
        // Captures compile diagnostics when `value` could not compile.
        error = context.lastErrorForCompile();
    }
    qWarning(
        "Invalid %s: %s",
        qPrintable(key),
        qPrintable(error.isEmpty() ? value : error)
    );
    *word = QString();
    return false;
}

} // namespace

/*!
    Builds the include folders that `[Code] includePaths` lists, each
    relative to `[Code] includePrefix` unless it is absolute; each folder
    appears once, in order.
*/
QStringList FormatFileConfig::resolvedIncludePaths() const
{
    QStringList resolved;
    const QString prefix = QDir::fromNativeSeparators(
        this->includePrefix.trimmed()
    );
    const int pathsCount = this->includePaths.size();
    for (int i = 0; i < pathsCount; ++i) {
        QString path = QDir::fromNativeSeparators(
            this->includePaths.at(i).trimmed()
        );
        if (path.isEmpty()) {
            continue;
        }
        if ( ! prefix.isEmpty() && QFileInfo(path).isRelative()) {
            path = QDir(prefix).filePath(path);
        }
        path = QDir::cleanPath(path);
        if ( ! resolved.contains(path)) {
            resolved << path;
        }
    }
    return resolved;
}

/*!
    Builds the marker that the `[Lint] inlineOverride` value @a value names:
    a name, nothing, or a choice of texts in double quotes, where `hasStd()`
    and `hasCompiler()` answer from @a config, such as
    `hasCompiler("win32-msvc2010") ? "Q_DECL_OVERRIDE_IL" : "override"`. A
    choice that cannot pick one is logged, and gives `override`.
*/
QString FormatFileConfig::inlineMarker(
        const QString & value,
        const FormatFileConfig & config)
{
    const QString text = value.trimmed();
    const Config::Evaluator::CompileContext empty;
    // Accepts empty strings and plain identifier tokens directly as marker.
    if (text.isEmpty()
        || Config::Name(false).match(text, &empty).isValid
    ) {
        return text;
    }
    QString marker;
    // Evaluates conditional marker expressions, falling back to `override`.
    if ( ! resolveLintChoice(
        text,
        config,
        QString(QLL("lint.inlineOverride")),
        &marker
    )) {
        return QString(QLL("override"));
    }
    return marker.trimmed();
}

/*!
    Lists the words a `[Structure] wrapMistakes` choice may pick beside a
    number: `average` and `never`.
*/
QStringList FormatFileConfig::wrapMistakesWords()
{
    return QStringList() << QString(QLL("average")) << QString(QLL("never"));
}

/*!
    Lists the words a `[Structure] compact` condition may pick:
    `never` and `always`.
*/
QStringList FormatFileConfig::compactChoices()
{
    return QStringList() << QString(QLL("never")) << QString(QLL("always"));
}

/*!
    Maps @a value, a choice word or a Compact value, to the compact mode it
    means; an unknown word means CompactNever.
*/
FormatFileConfig::Compact FormatFileConfig::compactOf(const QVariant & value)
{
    if (value.type() == QVariant::Int) {
        return value.toInt() == int(CompactAlways) ? CompactAlways
                                                   : CompactNever;
    }
    const QString word = value.toString().trimmed();
    const QStringList choices = FormatFileConfig::compactChoices();
    const int choicesCount = choices.size();
    for (int i = 0; i < choicesCount; ++i) {
        if (choices.at(i).compare(word, Qt::CaseInsensitive) == 0) {
            return i == int(CompactAlways) ? CompactAlways : CompactNever;
        }
    }
    return CompactNever;
}

/*!
    Builds the level that the `[Lint]` choice @a value picks (see lintLevels()),
    where `hasStd()` and `hasCompiler()` answer from
    @a config; a choice that cannot pick one is logged, and gives `warn`.
*/
FormatFileConfig::LintLevel FormatFileConfig::lintLevel(
        const QString & value,
        const FormatFileConfig & config)
{
    QString level;
    // Defaults unresolvable `[Lint]` level expressions to `LintWarn`.
    if ( ! resolveLintChoice(
        value,
        config,
        QString(QLL("lint.byRefVariable")),
        &level
    )) {
        return LintWarn;
    }
    // Maps explicit `ignore` choice to `LintIgnore`.
    if (level == QLL("ignore")) {
        return LintIgnore;
    }
    return level == QLL("error") ? LintError : LintWarn;
}

/*!
    Builds the spacing of @a value, one of the values schema() lets a
    spacing key take: `keep-as-is`, the spaces and/or tabs to write, or a
    `regexp/<pattern>/<replacement>/`, whose spacing where the pattern
    matches nothing is the fallback after its `|` (empty for no space), or
    without a `|` the key's @a defaultValue.
*/
FormatSpacing FormatFileConfig::toSpacing(
        const QString & value,
        const QString & defaultValue)
{
    QString head;
    QString fallback;
    bool hasFallback = false;
    // Parses `regexp/.../` rules plus optional `| fallback` spacing specs.
    if (Config::RegExp::split(value, &head, &fallback, &hasFallback)) {
        FormatSpacing spacing = FormatFileConfig::toSpacing(hasFallback
                ? fallback : defaultValue,
            defaultValue
        );
        Config::RegExp::parse(
            head,
            &spacing.pattern,
            &spacing.replacement
        );
        return spacing;
    }
    // Preserves existing source whitespace verbatim on `keep-as-is`.
    if (value == QLL("keep-as-is")) {
        return FormatSpacing::keep();
    }
    return FormatSpacing(value.toLatin1());
}
