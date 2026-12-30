# format

Applies the formatting rules to source files: it fixes each break a rule can
fix safely, and lists the ones a person has to fix. It formats comments in
qmake, shell, Rust, PHP, and Python files, and qmake scope operators.

Run it on the code you added or changed: on a file you wrote, or with `-L` on
the lines you edited in an existing file, so that the rest of the file keeps
the layout it has.

## Building

`bin/format` runs the tool, and builds it first when the host has none yet:
each host builds it under its own name (`format-linux`, `format-macos`, or
`format.exe` on Windows), the way `bin/qmake` picks `qmake-linux`. A
leading `--debug` there builds a debug tool instead of a release one, as
long as no tool is built yet. The build's output goes to
`bin/.format-build.log`.

`src/tools/format/build.sh` builds the tool alone, in `qt_static` mode;
hence it runs without the shared Qt libraries. It first builds only the parts
of XD the tool needs (`--no-xd-build` skips them), and takes the flags of any
build script; `--no-static` builds the tool shared instead.

## Usage

```
format [options] [paths...]
format --list-rules
```

- `paths`: the files to format. A path that ends with `/` or `\` is a
  directory instead, searched for supported files (see "Directories" below).
- `-L <range>`, `--range <range>`: formats only the lines of `<range>`, in any
  form that `git blame -L` takes (see "Line ranges" below). Give it more than
  once for more ranges; without it, the whole file is formatted.
- `--git <range>`: formats the source files that the git `<range>` changed,
  each only on the lines it changed, as `git diff --unified=0 <range>`
  shows them; the lines are those of the range's last revision, and the
  files on disk get formatted. `<range>` holds what `git diff` takes: two
  revisions in one argument (`--git "HEAD~ HEAD"`), or a range such as
  `HEAD~...HEAD`. A single revision without `..` stands for
  `<revision>...HEAD`; hence `--git HEAD~` formats what the last commit
  changed. A `<range>` that starts with `!` names the git command itself,
  for changes that are not committed yet: `--git !diff` formats the lines
  not staged, and `--git "!diff --cached"` the staged ones; the tool adds
  its diff options (`--unified=0` and the like) right after the command's
  name. A file that the ignore files leave out is skipped without a word;
  `--git` cannot run with `-L`.
- `--dir <path>`: formats supported files under the directory `<path>`,
  with or without a trailing slash. Give it more than once for more
  directories.
- `--check`: writes nothing; only tells which files need formatting.
- `--rules <names>`: runs only the rules of `<names>`, separated by commas.
- `--list-rules`: lists each rule's name and what it checks, then exits; the
  names are the ones `--rules` and the issues use.
- `-j <count>`, `--jobs <count>`: formats up to `<count>` files at once; the
  default is one file per CPU core.
- `--runner <kind>`: spreads the files with `thread` (the default), `process`
  (child processes of the tool), or `serial` (one file after the other). A
  build without threads has no `thread` kind, and one without processes has no
  `process` kind; `--help` lists the kinds of the build.
- `-c <setting>`, `--config <setting>`: sets `<setting>`, written as
  `<section>.<key>=<value>` (such as `-c=types.refsuffix=none`), over the
  `.formatrc` files; section and key may be in any case. Give it more than
  once for more settings (see "Settings" below).
- `--config-file <file>`: reads the settings of `<file>` in place of every
  `.formatrc` file.
- `--config-add <file>`: reads the settings of `<file>` over the `.formatrc`
  files; it overrides only the keys it sets. Give it more than once for more
  files.
- `--any-comment`: wraps again every comment paragraph that leaves room
  unused, not only the ones past `wrapMax`; the same as
  `-c comments.target=any`, for the paths named after it until the next
  comment option (see "Wrapping comments" below).
- `--no-comment`, `--no-comments`: turns off every comment change: every
  comment rule leaves every comment as it is; the same as
  `-c comments.target=none`, for the paths named after it until the next
  comment option. Order wins: `--no-comments first/ --any-comment second/`
  sets `none` for `first/` and `any` for `second/`.
- `--any-code`: lays the code out anew: it joins the lines of each
  expression, and the layout rules then break again whatever passes
  `wrapMax`; the same as `-c structure.target=any` (see "Laying out code"
  below). Use it for a full rewrite, when the line breaks the code already
  has are not worth keeping.
- `--rewrite`, `--anything`: the same as `--any-comment` and `--any-code`
  together.
- `-I <dir>`, `-i <dir>`: looks for the headers that quoted `#include`s name
  in `<dir>` too, after the file's own folder, the way a compiler does; give
  it more than once for more folders. A rule that reads a class from its
  header (`outline-this`) then finds a header kept in an include folder.
- `-p <file>`, `--project <file>`: formats the files that the qmake project
  `<file>` lists, as qmake reads it: the tool runs `qmake -E <file>` in a
  scratch folder (it writes no Makefile there), and reads `SOURCES`,
  `HEADERS`, `OBJECTIVE_SOURCES`, and the include folders of `INCLUDEPATH`. A
  `subdirs` project formats the projects of its `SUBDIRS` instead (through
  `<name>.file` or `<name>.subdir` when it sets them). A project formats only
  its own files: the ones its `STATIC_PLUGINS` bring in belong to the
  plugin's own project, which lists them in `PLUGIN_SOURCES` and
  `PLUGIN_HEADERS`. It skips, without a word, the files that the ignore files
  leave out (such as `src/3rdparty`). Give it more than once for more
  projects. A file that only a scope of another platform lists
  (`win32: SOURCES += ...`) counts only under that platform's spec (see
  `--specs`). `build.sh --format` runs the tool this way before it builds: on
  the build's own project, or with `--filter` on each project the filter
  picks; when it cross-compiles, for the host spec and the target spec.
- `--specs <names>`: reads each `--project` for each qmake spec of the
  comma-separated `<names>` (such as `linux-g++,win32-g++`), which pick the
  platform scopes; give it more than once for more specs. The first spec is
  read before any file is formatted, and a thread reads the others while the
  files found so far are formatted; a file that several specs list is
  formatted once. Without it, the spec of the platform and compiler the tool
  was built for (such as `linux-clang`).
- `--qmake <path>`: reads each `--project` with the qmake at `<path>`; by
  default the one beside the tool, else the first `qmake` on the `PATH`.
- `--skip-ignored`: skips each named path that the ignore files leave out,
  without a word (instead of the warning and the question, or of formatting
  it with `--headless`); with nothing left, the tool exits clean.
- `--ai`: to learn more about this option, read
  [`assets/ai-start.md`](./assets/ai-start.md).
- `--headless`: asks nothing. Without it, the tool warns about each named
  path that the ignore files leave out (naming the rule), and asks whether to
  go on; an answer of `n` or `no` stops the run, any other answer (or an input
  that ended) goes on.
- `--silent`: suppresses progress and warnings while keeping errors visible.
- `--diagnose`: repeats enabled rules on the formatted result and reports
  the names of rules that would change it again. The repeated result is
  discarded.
- `--worker`: prints the results in the form a parent `format` process reads;
  the `process` runner passes it to its children.

A relative path that an option or a `paths` entry names resolves from the
shell's own folder first (the one `$PWD` names, which keeps each symbolic
link the shell went through), hence `../<name>` reaches a sibling of the
link; when nothing exists there, it resolves from the link's target.

## Directories

A directory is searched with all of its subdirectories, for the files ending
in `.h`, `.hh`, `.hpp`, `.hxx`, `.c`, `.cc`, `.cpp`, `.cxx`, `.m`, or `.mm`.

The search leaves out what the project's ignore files leave out, the way git
does:

- The project's root is the folder that holds the closest `.git` (a folder,
  or a file as in a worktree) above the searched path; without one, the
  searched folder itself.
- Each folder from the root down may hold a `.gitignore` and a
  `.formatignore`. They are read in that order, from the root down; the last
  rule that matches a path decides. Hence a folder's files override the ones
  of the folders above it, and a `.formatignore` overrides the `.gitignore`
  beside it. Both take git's patterns, such as `!/<path>` to keep a path that
  `.gitignore` leaves out.
- The `.git` folder is always left out.
- A path named on the command line (a file, or a folder with or without
  `--dir`) is never left out, and nor is a folder on the way to it, as if a
  `!/<path>` rule followed all the others. The files inside a named folder
  still follow the rules.

A path given without a trailing slash is always a file. When it names a
directory, the tool stops with an error; add the slash, or pass the path with
`--dir`.

## Settings

A project may set choices the rules leave open, in `.formatrc` files (in the
`.ini` form, with sections and keys in any case). Just like git reads its
`.gitignore` files, the tool reads each `.formatrc` from the project's root
(the folder of the closest `.git`) down to the file's own folder: for
`a/b/c/my.cpp`, first the `.formatrc` of the root, then `a/.formatrc`, and so
on until `a/b/c/.formatrc`. A deeper file overrides the keys it sets again.

```
[Types]
refSuffix = keep-as-is
moveSuffix = " "
```

A value that stands in `{` and `}` may run over several lines; the reader
joins its lines with a space and leaves the braces out, hence a long
condition reads as it would on one line:

```
[Structure]
wrapSpecifiers = {
    is-definition && args.lineCount > 4 ? yes :
    is-declaration && args.lineCount > 1 ? yes : no
}
```

`yes` and `no` are aliases of `true` and `false`, for a yes-or-no key.

- `extensions` (in `[General]`): the source extensions selected by a
  directory, project, or `--git` scan. Give a comma-separated list such as
  `h, cpp, mm`, a bracketed list such as `[h, cpp, mm]`, or a regular
  expression such as `/[.](h|cpp)$/`. A regular expression is matched against
  the file name and its extension; double a backslash in a `.formatrc` value
  for the `.ini` reader. An explicitly named file is still
  formatted. Without this setting the tool accepts `h`, `hh`, `hpp`, `hxx`,
  `h++`, `c`, `cc`, `cpp`, `cxx`, `c++`, `m`, `mm`, `pro`, `pri`, `sh`,
  `bash`, `zsh`, `ksh`, `rs`, `php`, `py`, `pyi`, and `pyw`.
- `typedefSuper` (in `[Structure]`): when `super-typedef` adds a private
  `typedef <Base> super;`, select `always`, `never`, `keep-as-is`, or
  `if-needed`. The last adds the typedef when the class uses a qualified
  base member in its body or a related file. Existing typedefs stay in place.
  A condition may select a value; the default is
  `isNewClass() && isNeeded() ? always : never`. A class is new when all its
  lines are selected by `-L` or `--git`. `&&`, `||`, and the conditional
  choice evaluate only the branches they need.
- `replaceSuperSites` (in `[Structure]`): a condition selecting base-qualified
  uses to rewrite through `super::`. Its default is
  `isNewClass() && hasSuperTypedef()`. `hasSuperTypedef()` also holds when a
  related header is in the current run and its settings will add the matching
  typedef. The rule reads related files with the same stem and quoted headers,
  using `extensions` to select them. A different existing `super` alias is
  left alone.
- `refSuffix`: the spacing after the `&` of a named reference declaration:
  any run of spaces and/or tabs to write there, such as `" "` (one space,
  `Type & name`; the default), `"  "` (two), `"\t"` (a tab), or `""` or
  `none` (no space, `Type &name`); `keep-as-is` (the spacing there stays); or
  a replacement by regular expression (see below). The space before the `&`
  is always one.
- `moveSuffix`: the same for the `&&` of a named rvalue reference
  declaration; the default is `keep-as-is`.
- `typeArgSpace` (in `[Structure]`): `true` inserts a space before
  each template closing `>` and splits `>>`. The default, `false`, leaves
  existing spacing unchanged. Enable it when the compiler needs this spacing.
  `templateCloseSpace` is another spelling of this key.
- `wrapBegin` (in `[Structure]`): the column a long line wraps at, or
  several joined by `|`, tried in order; the default is `75`. A long
  condition, conditional expression, or call breaks at the first of them (see
  "Laying out code" below).
- `wrapMax` (in `[Structure]`): the column no line may pass, for the code
  lines that the parameter, call, operator, and `connect()` rules wrap; the
  default is `80`.
- `wrapStringLines` (in `[Structure]`): wraps a string literal at its `\n`
  escapes so each line starts its own literal; a line shorter than this
  many characters joins the one before it, and `0` turns the wrapping off;
  the default is `3`.
- `target` (in `[Structure]`): `long` (the default) keeps the line breaks
  that the code already has where they fit; `any` joins the lines of each
  expression first, hence the layout rules lay it out anew (see
  `line-join`). `--any-code` sets `any`.
- `compact` (in `[Structure]`): `always` lets a call that ends the
  condition of an `if` or a `while`, its `(` on the keyword's line, close
  the condition right after its own `)`, as `)) {`; `never` (the default)
  closes the condition on a line of its own, which changes fewer lines of
  existing code.
- `wrapMistakes` (in `[Structure]`): how `args-wrap` lays out anew a list
  the user broke over lines when a line's count of items strays from the
  average per line (a shorter last line never does): `average`, that count
  per line; a number, such as `cfg.joinArgs`, that many per line; or
  `never`, the user's lines stay. A condition picks it at each list; the
  default is `is(array) ? average : never`, where `is(array)` holds for a
  brace initializer list (and `is(call)` for a call's arguments,
  `is(condition)` for the condition of an `if` or a `while`).
- `bodyBraces` (in `[Structure]`): `true` (the default) lets `body-braces`
  give a body that closes in a chain of brackets its own lines; `false`
  leaves such a body as it is. A condition such as `is-header` or
  `!is-header && is-outline` selects the bodies where the rule applies.
- `wrapBegin` and `wrapMax` in `[Comments]`: the same for comments (see
  "Wrapping comments" below). `[Comments]` takes every key of `[Structure]`
  whose name starts with `wrap` (`wrapArgsAt` below too, which no comment
  rule reads yet), and each one follows its `[Structure]` key, default
  included, until a `.formatrc` sets it in `[Comments]`:

  ```
  [Structure]
  ; Code and comments wrap at 100.
  wrapMax = 100
  [Comments]
  ; Comments wrap at 90 instead.
  wrapMax = 90
  ```
- `wrapExtendsForKeywords` and `wrapEmptyLimit` (in `[Comments]`): how many
  columns past `wrapMax` a comment line may run to keep a code keyword at its
  end, and how many columns the break before that keyword must leave free at
  least; the defaults are `20` and `8`.
- `wrapComma` (in `[Comments]`): `soft` (the default) lets a comment line
  break after a word's `,` only within `wrapEmptyLimit` columns of the wrap
  column; `hard` lets it break there within the 25 columns of the other
  punctuation. A `),` counts as its `)` either way.
- `wrapDot` (in `[Comments]`): what a comment line does with the `.` that
  ends a sentence. `hard` (the default) counts it as the other punctuation:
  a line breaks after it within 25 columns of the wrap column. `soft` counts
  it as a word's `,`: a line breaks after it within `wrapEmptyLimit` columns
  only. `always` breaks after it wherever it stands before that column, hence
  each sentence ends a line. `keep-as-is`, or its alias `keep`, keeps an
  existing line break after the `.`, and adds none where the line was
  unbroken before. A `.` of a name such as `section.key` counts not, since
  no space follows it.
- `unwrapCode` (in `[Comments]`): whether a multiline inline code span in a
  comment may unwrap into one line. When it may not, the span becomes a
  fenced code block that keeps its original lines. The condition is
  evaluated with `spaceUsed` equal to the width in columns that the
  unwrapped line would use; `false` and `off` turn unwrapping off, and `true`
  and `on` turn it on. The default is
  `spaceUsed <= cfg.structure.wrapBegin`.
  ```
  [Comments]
  unwrapCode = off
  ```
- `target` (in `[Comments]`): `long` (the default) wraps again only a comment
  paragraph with a line past `wrapMax`; `any` also wraps one whose lines leave
  room unused; `none` turns off every comment rule (see "Wrapping comments"
  below). `--any-comment` sets `any`; `--no-comment` and `--no-comments` set
  `none`.
- `markNamespaceEnd` (in `[Comments]`): sets the closing namespace comment
  to `text` or `code`. Combine `keep-as-is` with either style to preserve an
  existing recognized comment and use that style for a missing comment.
  The default is `text`.
- `docTagSign` (in `[Comments]`): the sign that a new doc-comment writes its
  commands with (`@p`, `@class`, or `\a`, `\class`): `@` (the default), or a
  backslash. In a `.formatrc`, write the backslash as `backslash`, since the
  `.ini` form reads a lone `\` as an escape; `at` names `@` too.
  The rule `doc-tag-sign` uses it for a doc-comment whose lines are all
  among the lines to format (with `-L` or `--git`) while others are not; any
  other doc-comment takes the sign most of the file's commands use, hence
  one file never mixes the two (the setting decides a tie, or a file with no
  command yet). A sign inside backticks stays as it is.
- `thisMode` (in `[Relations]`): where a member function reaches a member
  of its class, or of a base class, through `this->` (the rule
  `outline-this` adds the `this->` there, and drops it elsewhere): a
  condition of names joined by `|` (or) and `&` (and, which binds closer),
  with parentheses for grouping. The names hold for a member name:
  - `always` everywhere, and `never` nowhere;
  - `already-existing` where the code already says `this->`;
  - `is-base-member` for a base class's member;
  - `is-template` in a template, or a member of a class template;
  - `is-outline` in a body written outside the class body
    (`void Widget::run() { ... }`);
  - `is-header` in a header (`.h`, `.hh`, `.hpp`, `.hxx`, `.h++`, or a file
    without a suffix), and `is-non-header` in any other file.

  The default, `is-base-member | already-existing | (is-outline & is-header)`,
  keeps each `this->` there is, and adds one for a base class's member, and
  for every member in an outline body of a header. Other choices, each one a
  `thisMode` line of its own:

  ```
  [Relations]
  ; Every member, everywhere.
  thisMode = always
  ; No new `this->`, and none dropped.
  thisMode = never | already-existing
  ; Only the base members of templates (found through `this->` alone).
  thisMode = (is-base-member & is-template) | already-existing
  ```
- `operatorPadding` (in `[Structure]`): additional indentation steps for
  an operator that starts a continuation line in a chain. It can be a
  number or a condition; it is `1` by default, while an operator that
  stays in the middle of a line takes none.
- `operatorPlacement` (in `[Structure]`): `start` keeps an early binary
  operator with the call it introduces and starts the next continuation with
  its operator. `middle` allows the next operator on the closing line, but
  never a comparison operator (`==`, `!=`, `<`, `>`, `<=`, `>=`): a comparison
  keeps its own line below the line its head ends on. The default is
  `isOperator("<<") ? middle : start`, where `isOperator("<operator>")` holds
  when the token at the place is that operator: `<<` uses middle placement and
  other operators start unless a file sets it. A wrapped conditional aligns
  its `?` and `:` in both modes.
- `wrapChainAt` (in `[Structure]`): where an operator chain that does not
  fit one line breaks before its operators (see `operator-wrap` under
  "Laying out code" below): a condition of the same names, which may
  compare `spaceUsed`, the share of `wrapMax` used up to where an operator
  starts (right after what comes before it), with a percent from `0%` to
  `100%`. The chain's leading operators where it does not hold stay on its
  first line, while that line fits, and each operator from the first one
  where it holds gets a line of its own. The default is `spaceUsed > 40%`;
  `spaceUsed > 0%` breaks before every operator, and `spaceUsed > 100%`
  only where the line would not fit. A
  percent alone is no condition: compare it, as in `spaceUsed > 40%`.
- `wrapArgsAt` (in `[Structure]`): where a call whose arguments do not fit
  one line breaks after its `(` (see `args-wrap` under "Laying out code"
  below): a condition like
  `wrapChainAt`, whose `spaceUsed` is the share of `wrapMax` used up to
  right after the `(`; with `wrapMax = 80`, `spaceUsed > 40%` holds from
  column 33 on. Until a `.formatrc` sets it, it follows `wrapChainAt` (an
  argument list being a chain of commas), hence `spaceUsed > 40%` by
  default; a name alone needs no share:

  ```
  [Structure]
  ; Breaks sooner in a header.
  wrapArgsAt = (spaceUsed > 40% & is-non-header) | (spaceUsed > 30% & is-header)
  ; Breaks every wrapped call of a source file.
  wrapArgsAt = is-non-header
  ```
- `wrapSignatureAt` (in `[Structure]`): `wrapArgsAt` for the parameters of
  a declaration or definition (a function, a method, or a constructor),
  which start on the next line where it holds once the line passes
  `wrapMax` (see `param-wrap` under "Laying out code" below). The other
  `wrapArgs` keys, such as `wrapArgsOver`, apply there as for a call. The
  default follows `wrapSignatureStyle`:

  ```
  [Structure]
  wrapSignatureAt = { ! is-header || cfg.wrapSignatureStyle == "wrap"
      ? (spaceUsed > cfg.wrapArgsAt * 0.875)
      : (spaceUsed > cfg.wrapMax)
  }
  ```

  Hence past 87.5% of the share `wrapArgsAt` gives at that place, that is
  past `35%` (column 29 on) while `wrapArgsAt` is `spaceUsed > 40%` in a
  file that uses the `wrap` signature style, and never in a header, which
  uses `keep-as-is`. A condition may read `cfg.wrapChainAt`, `cfg.wrapArgsAt`,
  and `cfg.wrapSignatureAt` as such a percent, the `spaceUsed` past which
  the key holds at the place.
- `wrapSignatureStyle` (in `[Structure]`): how a signature that breaks lays
  out its parameters: `compact` aligns them under the `(`, with the `)`
  after the last one, and `wrap` starts them on the next line, one step past
  the head of the signature. In the split layout, `wrap` puts each parameter
  on its own line two steps (8 spaces) past the head, with the `)` and the
  words after it on a line one step (4 spaces) past the head. In the aligned
  layout, when only the `)` and its followers overflow, they move to a line
  of their own next to the `(`, one column left of the parameters. When a
  parameter still passes `wrapMax`, the signature uses the split layout too.
  `keep-as-is`, or its alias `keep`, keeps an existing break after the `(`
  in the `wrap` style, else aligns them under the `(` in the `compact`
  style, and adds no break where there was none. `open` and `expand` name
  `wrap`; `pad`, `close`, `closed`, and `collapse` name `compact`. An alias
  compares equal to the word it names, hence `wrapSignatureStyle = open`
  holds `cfg.wrapSignatureStyle == "wrap"`. A condition picks it per file;
  the default is `is-header ? keep-as-is : wrap`.
- `wrapSpecifiers` (in `[Structure]`): `true` puts the `)` of a signature
  whose parameters broke over lines, and the words after it, such as
  `const` or `Q_DECL_OVERRIDE_IL`, on a line of their own, one step past the
  head of the signature; `false` leaves them at the last parameter unless
  the aligned `compact` layout overflows, which moves them next to the `(`.
  The default is `cfg.wrapSignatureStyle == "wrap" && argCount(0) > 1`,
  hence a broken list of more than one parameter in the `wrap` style, and
  never in the `compact` one; a condition may pick the signatures, as
  `is-definition && args.lineCount > 4 ? true : is-declaration ? false : true`
  does. The condition is asked right after the parameters are wrapped, hence
  `args.lineCount` counts the lines the arguments take as laid out, not the
  ones they had before, and a line that holds only the `(` or the `)` counts
  nothing. A `)`, a `{`, or a `:` right after the `)` names no word to move,
  so the line stays there.
- `wrapArgsOver` (in `[Structure]`): how many arguments, or parameters, a
  list holds at most before it may always break, whatever `wrapArgsAt`
  says; the default is `3`. It can also be a condition evaluated at the
  opening parenthesis, for example:

  ```ini
  wrapArgsOver = argCount(0) > 3 && (spaceRemaining <= 18.75% || isSignature)
  ```

  A constructor counts its `:` and `,` member initializers as arguments too.
  `value` and `argCount(0)` give the target's argument or parameter count.
  `spaceRemaining` is the share of `wrapMax` left after the opening
  parenthesis, from 0 to 1, measured only when the condition reaches it,
  and `spaceUsed` is 1 less it; a percent is that share of 1 (`18.75%` is
  0.1875), hence `spaceRemaining * cfg.wrapMax` gives the columns left.
  `isSignature` identifies a function declaration or definition, and so
  does `isDeclaration` (`isDecl`), while `isDefinition` (`isDef`) holds
  where a body follows its `)`.
  A condition decides whether the target's argument list may be wrapped and
  preserves an existing list when it is false, including with `target=any`.
  A name is case-sensitive; a `-` or `_` sign in it drops out and
  upper-cases the letter after it, hence `space-remaining`,
  `space_remaining` and `spaceRemaining` name the same thing (see
  `nameMismatch` for a name of another case). `argCount` is available in
  conditions on other keys too.
  A negative depth visits parent calls; a positive depth visits calls in
  the target's arguments. At positive depths, the optional second argument
  selects a one-based argument, or zero selects all arguments. Calls at the
  selected depth contribute their argument counts; no reachable call gives
  `-1`, and a call without arguments contributes zero.
- `joinArgs` (in `[Structure]`): how many arguments of a broken list may
  share a line, where the tool would else give each argument a line of its
  own. Even when `wrapArgsAt` or `wrapArgsOver` breaks a list, the tool then
  puts up to that many arguments on one line, while the line fits `wrapMax`;
  the default, `1`, keeps an argument per line. A number, or math that gives
  one (such as `1 + 7 - 3`), applies only to the arguments the tool breaks; the lines the user broke stay as they are. A
  condition, with a choice `<condition> ? <then> : <else>` as in C, decides
  at every argument that ends a line instead, and its number counts the
  arguments that line may hold, the next one included:

  ```ini
  joinArgs = hasMoreArgs() && isWrapping() && argCount(1) == 0 && spaceRemaining >= 40% ? 2 : 1
  ```

  There, `hasMoreArgs()` holds when another argument follows, and
  `isWrapping()` when the tool breaks the list, hence the argument would
  else get a line of its own (a line the user broke does not count).
  `argCount(1)` counts the arguments of the calls in this argument (`0` for
  an argument without a call), and `spaceRemaining` is the share of
  `wrapMax` left after this argument's `,`. `value` gives the list's
  argument count, and the other names of `wrapArgsOver` hold too.
- `wrapConditionsOver` (in `[Structure]`): how many operands of an `if` or
  `while`, separated by `&&` and `||`, the range that `wrapConditionsPer`
  names holds once the condition breaks. Past that number, every operator
  of the range breaks; up to it, the operands join while they fit:

  ```ini
  wrapConditionsOver = spaceRemaining < 20% ? 1 : 2
  ```

  That is the default: two operands per range, and one once less than a
  fifth of `wrapMax` is left after the range's `(` (for `line`, after the
  operand that may end the line). `spaceRemaining` is that share, while
  `value` counts the range's operands. A condition that holds counts as
  `1`, and one that does not as `0`, which lets the range take as many
  operands as fit. A `0` for the whole condition keeps the line breaks it
  already has, as `never` does.
- `wrapConditionsPer` (in `[Structure]`): the range whose operands
  `wrapConditionsOver` counts:
  - `line`: each line, asked again at each operand that may end one;
  - `pair`: the closest pair of parentheses, or one argument of them when
    they hold a call's arguments;
  - `pair-bundle` (the default): the closest parentheses of a call, else
    those of the `if` or `while`, with the groups in between counted
    along;
  - `pair-root`: the parentheses of the `if` or `while`, with every operand
    in them.

  In `if (ready && check(a || b, c && d))`, the `pair` of `a || b` is the
  first argument of `check`, its `pair-bundle` is the parentheses of
  `check`, and its `pair-root` is those of the `if`. The operators inside a
  call's arguments count toward their ranges; their line breaks come from
  the rules that wrap arguments.

  Any condition of the tool may read another setting as `cfg.<key>`, from
  the section of the setting that the condition belongs to. For example,
  `[Comments] wrapMax = cfg.wrapBegin + 10` reads `[Comments] wrapBegin`.
  `cfg.<section>.<key>` reads a key of another section, such as
  `cfg.comments.wrapMax` or `cfg.replace.types.target`. The keys come from
  the schema, and each gives the value at that place. A threshold such as
  `wrapChainAt`, `wrapArgsAt`, or `wrapSignatureAt` gives the percent past
  which it holds.
  Hence
  `wrapConditionsOver = cfg.wrapArgsOver` follows `wrapArgsOver`. A setting
  that reaches itself through `cfg` misses that value, just like a name
  that has no answer at the place.
- `wrapSubChain` (in `[Structure]`): whether another member follows a member
  joined to a line of closing brackets. `always` (the default) puts it on a
  new line; `wrap-begin` keeps it while it fits `wrapBegin`, `wrap-end` while
  it fits `wrapMax`, and `never` keeps it on that line.
- `nameMismatch` (in `[Code]`): what a condition does with a name that
  differs from a known one in case alone, such as `is-heaDer`. Each mode
  reports `failed to find the name is-heaDer (maybe is-header was meant).`
  (`function` for a name such as `argCount`), with the suggestion spelled
  the way the condition spells the name: `warn` (the default) logs it as a
  warning and uses the name meant; `error` logs it as an error, and the key
  keeps its default; `critical` does the same, then stops before it changes
  the files the setting applies to.
- `macroBlocks` (in `[Code]`): macros treated as block openers without
  looking up their definitions. The default is `[foreach, Q_FOREACH, forever,
  Q_FOREVER, Q_IF, Q_IF_X, defer, Q_DEFER]`.
  Use `macroBlocks += [MY_BLOCK]` to extend the list. The same operator
  works for `compilers`, `includePaths`, and `standards` in files, inline
  settings, and command-line assignments.
- `macroExpand` (in `[Code]`): `off` or `false` (the default) avoids
  scanning macro definitions and includes. `partial` ignores conditions and
  treats a macro as a block when any definition opens one. `on` or `true`
  applies `#undef` and known conditions; compiler-dependent conditions may
  remain unresolved. `macroBlocks` applies in every mode.
- `compilers` (in `[Code]`): the compilers the project builds with, named
  by their qmake spec, as a list such as `win32-msvc2010` or
  `[win32-msvc2010, linux-g++]`; empty by default. A condition asks about
  one with `hasCompiler("<spec>")`, in any case, for the limits of a
  compiler rather than of a standard.
- `root` (in `[Code]`): the qmake project file whose include folders the
  preprocessor reads for each compiler of `compilers`, such as
  `"/path/to/project.pro"`. A relative path is relative to the formatted
  file's folder; empty by default, which uses the closest `.pro` file at or
  above each formatted file.
- `includePrefix` (in `[Code]`): the folder that the paths of `includePaths`
  are relative to, as a path or a condition. It defaults to `CONFIG_DIR`, a
  function that gives the folder of the `.formatrc` that set the setting;
  for the default `includePrefix`, it uses the `.formatrc` that set
  `includePaths`.
- `includePaths` (in `[Code]`): the folders, relative to `includePrefix`,
  that hold the headers the preprocessor reads for `#include`, as a list
  such as `["src", "include"]`; empty by default.
- `standards` (in `[Lint]`): the C++ standards the project may target, as a
  list such as `c++11` (the default) or `[c++11, c++17]`; a `[Lint]` key's
  condition asks about one with `hasStd("<standard>")`, in any case.
- `byRefVariable` (in `[Lint]`): what `reference-local` does with a local
  that a non-const reference names, such as `int & offset = list[i];`,
  which a pointer should name instead (`int *offset = &(list[i]);`): `warn`
  reports it, `error` reports it to the error output in place of the
  standard one, without stopping the tool, and `ignore` reports nothing. A
  condition may pick one; the default is `hasStd("C++11") ? warn : ignore`,
  since some compilers of that standard mishandle such a local.
- `inlineOverride` (in `[Lint]`): the marker that `inline-keyword` gives an
  inline function a class body defines with `override` or
  `Q_DECL_OVERRIDE`. With `override` (the default) or `Q_DECL_OVERRIDE`,
  the marker stays. Another name takes its place, such as XD's
  `Q_DECL_OVERRIDE_IL`, which expands to nothing on MSVC 2010, as that
  compiler rejects `override` together with `inline`. Such a function gets
  `inline` like any other. An empty value (`inlineOverride =`) drops the
  marker of a function that is already inline. A condition may pick the
  marker, each one in double quotes:

  ```ini
  inlineOverride = hasCompiler("win32-msvc2010") ? "Q_DECL_OVERRIDE_IL" : "override"
  ```

The command line then overrides the `.formatrc` files, in this order:

1. `--config-file <file>`, when given, is read in place of every `.formatrc`.
2. Each `--config-add <file>`, in the order given, overrides the keys it sets.
3. Each `-c <section>.<key>=<value>`, in the order given. A value in double
   quotes is read as a C++ string literal, with every escape one takes
   (`-c 'types.refSuffix="\t"'` for a tab, `\x20`, `\u00a0`, and so on); a
   value without quotes stays as it is, backslashes included.

### Settings in comments

A `Format rule:` comment overrides the settings that follow it in that file.
It accepts an assignment on the same line, or a fenced block of assignments
or `.formatrc` text. A block comment may carry the same forms.

````cpp
// Format rule: structure.wrapMax=70
// Format rule:
// ```
// [Structure]
// wrapBegin = 60
// wrapMax = 70
// ```
````

`Format rule begin:` starts a nested override, and `Format rule end.` removes
the innermost one. A plain `Format rule:` adds a permanent override, including
when it appears inside a nested override. An unmatched end produces a warning;
an unmatched begin is ignored and produces a suggestion with `--verbose`.
These comments override the directory and command-line settings for their
locations, and the formatter preserves them.

`@formatter:` is an alias for `Format rule:`. It accepts optional backticks
around a same-line assignment and ignores whitespace outside quoted values.
`@formatter.push:` and `@formatter.begin:` start a nested override;
`@formatter.pop.` and `@formatter.end` end it. A fenced block may follow
the alias in the same way as a `Format rule:` comment.

`@formatter: off` leaves the text through the next `@formatter: on`
untouched. Configuration directives between the two comments still apply;
`--verbose` reports them. An `off` without a later `on` leaves the rest of
the file untouched. An unrecognized bare command produces a warning with an
`off` suggestion.
The spelling `@formater:` is accepted too.

### Renaming types

`[Replace.types]` turns calls of the names its keys match (constructions
included) where new logic writes them; the `replace-types` rule applies it.
Each key is a full name from the global scope, and its value says what a
call of it turns into, such as XD's own:

```
[Replace.types]
QLatin1String = isLiteral($1) ? "QLL(%1)" : null
::QLatin1Literal = ::QLL
```

- A value that is a name renames the call and keeps its arguments.
- An expression can use `$1`, `$2`, and so on for the call's arguments.
  It may build a replacement with `+`, or use a condition
  that yields `null` to leave the call unchanged. `isLiteral($1)` holds when
  the argument text starts with a double quote. The same expression works
  for any mapped call. A key with placeholders binds its
  arguments in the specified order and matches only calls of that arity.
  Only the branch selected by a condition reads its arguments. In a
  replacement, `%1`, `%2`, and so on insert those arguments as written
  through `QString::arg()`.
- A value that is a call template turns the call into that call:
  `args[0]`, `args[1]`, and so on stand for one argument as written, and
  `args.join(", ")` for all of them joined by the given separator; `$1`, `$2`,
  and so on are short for `args[0]`, `args[1]`, and so on; `$*` and `$@`,
  outside double quotes, for `args.join(", ")`; and `$$` stands for a `$`. A
  call that lacks an argument the template takes is reported.
- `args.lineCount` gives the number of lines a signature's parameters take
  once the tool has wrapped the list, in a condition such as
  `[Structure] wrapSpecifiers` that the tool asks at that point. A list that
  stays on one line counts one; a line that holds only the `(` or the `)`,
  with no argument on it, counts nothing. In a call template it answers
  nothing, as the call is not laid out yet.
- A `*` in a key matches any part of a name. In a name or template value,
  each `*` stands for what it matched. In an expression, a `*` in the
  resulting call's name stands for it.
- A key that starts with `&` continues the latest key that does not: the `&`
  stands for that key. A second `&` in a key sets what a later `&` stands for
  to the text before it, and drops out.
- A result that calls a name another key matches turns again; hence lines
  chain:

  ```
  [Replace.types]
  std::x::y::OldClass = NewClass::create(args.join(", "))
  &::destroy* = NewClass::dispose*
  ```

  turns `OldClass(a, b)` into `NewClass::create(a, b)`, and
  `OldClass::destroyAll(p)` into `NewClass::disposeAll(p)`.
- A name is matched, and written, as the location sees it: the namespaces it
  sits in, and the ones a `using namespace` before it brings in, need no
  qualifier. Under `using namespace std::x::y;`, the key
  `::std::x::y::z::Old = ::std::x::y::z::New` writes `z::Old("a")` as
  `z::New("a")`.
- A call counts in an expression, or as a statement of a function's body; a
  constructor's declaration and a `new` stay as they are. The type of the
  result may differ from the old one; check that the code still builds.
- `target` (a condition) picks the locations; its default, `isNew`, holds on a
  line `-L` or `--git` selects, and on every line without them.
- `action` is `replace` (the default) or `report`, which reports each call
  instead of turning it.
- A value of `keep-as-is` turns a key a shallower `.formatrc` set off again.

### Replacements by regular expression

A spacing key also takes `regexp/<pattern>/<replacement>/`. On each line where
the rule looks up that key (for `refSuffix`, a line with a named reference
declaration), the tool replaces every match of the pattern with the
replacement, once per run. In the replacement, `\0` stands for the whole
match, `\1` to `\99` for the pattern's groups (for `(abc.*)(xyz.*)`, `\2\1`
swaps them), and `\\` for one backslash; a group the pattern lacks is an
error. A `\/` stands for a `/` in either part.

```
[Types]
refSuffix = regexp/[^&]&\\s*/&/ | keep-as-is
```

In a `.formatrc`, a backslash starts an escape of the `.ini` form (`\t` is a
tab, and an unknown one such as `\s` is dropped whole); hence each backslash
of a pattern or a replacement is written twice there, as above. On the
command line, a value without quotes needs no doubling:
`-c 'types.refSuffix=regexp/[^&]&\s*/&/ | keep-as-is'`.

- A `| <value>` after it names the choice for a line the pattern matches
  nothing on, such as `| keep-as-is` or `| " "`; without one, that line gets
  the key's default. The value after `|` cannot be a `regexp/` itself.
- A line the replacement took is left to it: the rule changes nothing else
  on that line, even where the result no longer matches the pattern.
- The replacement runs once per run, not until nothing matches; hence a
  pattern that matches its own result runs again on the next run of the
  tool. Write a replacement whose result the pattern no longer matches.

A section, a key, or a value the tool does not know is an error: on the
command line, before any file is formatted; in a `.formatrc`, for each file
it applies to.

## Wrapping comments

A paragraph of a comment with a line past `wrapMax` is wrapped again, from
its first line on. With `target = any` (or `--any-comment`), so is one with a
line that ends `wrapEmptyLimit` columns or more short of the wrap column while
the next line's first word would fit on it; the default, `target = long`,
leaves such a paragraph as it is, so that a diff touches only the comments
that are too long. With `target = none` (or `--no-comment`, `--no-comments`),
no comment rule changes a comment. Each line breaks at the space nearest the wrap column
(`wrapBegin`) that follows a `,`, `;`, `)`, or `.`, or that comes before a
`(`, within 25 columns before the wrap column (for a word's `,`, see
`wrapComma`) and not past `wrapMax`. Else a word that points to what follows
(`a`, `an`, `the`, `and`, `or`, `but`, `nor`, `where`, `which`, `that`,
`when`, `while`, `whose`, `whom`) ends the line, when it ends within
`wrapEmptyLimit` columns before the wrap column; else the line breaks at the
last plain space up to the wrap column, or, when a word reaches past it, at
the first one within `wrapMax`. No
break falls inside backtick code, and a last line of 17 characters or fewer
takes words from the line before it.

Doxygen and QDoc commands keep their arguments whole. No break parts a
command that takes one word (`@a`, `@b`, `@c`, `@e`, `@em`, `@p`, `@anchor`,
`@ref`, `@link`, `@l`, `@copydoc`, `@copybrief`, `@copydetails`, `@emoji`,
`@refitem`, written with `@` or `\`) from its word. A line opened by a
command whose arguments run to the end of the line is neither wrapped nor
reported, however long: the commands with a `(round)` argument in the Doxygen
manual (such as `@fn <declaration>`, `@var`, `@typedef`, `@property`,
`@overload`, `@section <name> <title>`, `@if`), the block commands that take
only words (such as `@class <name> <header>`, `@enum`, `@namespace`,
`@relates`, `@include <file>`), and the QDoc topic commands (`@variable`,
`@macro`, `@inmodule`, `@qmltype`, and the like).

A code keyword that the break would push to the next line stays on the line
instead, when the break would leave at least `wrapEmptyLimit` columns free
before the wrap column; the line may then pass `wrapMax` by up to
`wrapExtendsForKeywords` columns. A code keyword is a name in backticks, or a
word with `::`, `->`, `()`, an underscore, or an inner capital (such as
`QSslConfiguration::setSessionTicketKey`). Such a line counts as fitting; it
is not reported or wrapped again.

With `wrapBegin = 75 | 51`, the paragraph wraps at 75 first; when its last line
fills less than half of that width, it wraps at 51 instead, and so on down
the list. The first run whose last line fills at least half its width wins;
when none does, the run whose last line fills the most.

A paragraph ends at a blank line, a fenced block, a command line such as
`\class`, a separator line (a rule of dashes), or a list item; a list item's
own lines go on under its text. A line that ends with a hyphen after a letter
joins the next one without a space (`session-` and `ticket` give
`session-ticket`). A comment at the end of a line of code is not wrapped, and
a line that no break brings within `wrapMax` is reported.

## Laying out code

The code rules lay out a few constructs on their own:

- `not-space` puts a space on each side of a logical not (`if (!ready)`
  becomes `if ( ! ready)`); a run of signs stays together (`!! x`). It leaves
  `!=`, `operator!`, preprocessor lines, and a side that has its space
  already.
- `line-join` joins the lines of each expression when `[Structure] target`
  is `any` (`--any-code`), and does nothing otherwise: a break inside a
  `(`, a `[`, or an initializer list, and a statement's break before an
  operator line, after an `=`, or before the `:` of a conditional
  expression. The rules below then break again whatever passes the wrap
  column, hence the code gets a full rewrite instead of keeping the line
  breaks it had. It keeps a break next to a comment or a directive, and one
  between two string literals.
- `body-braces` runs after every other rule: a function, class, enum, or
  namespace body (any body but a statement's block) whose closing `}` stands on a line that holds only a chain of closing
  brackets (`} }`, `) }`, or `); }`) gets its own lines. The text after its
  `{` moves to the next line, one step in, its later lines move in until
  the shallowest stands at that step, and its `}` closes on a line of its
  own. A `}` that shares its line with other code (`{ return count(); }`)
  is compact formatting and stays. `[Structure] bodyBraces = false` turns
  the rule off.
- `namespace-braces` ends the line of `namespace xyz {` at its `{` and
  puts the namespace's `}` on a line of its own, at the same indent; a
  named namespace's `}` gets the comment `// Namespace \`xyz\`.` after it,
  in place of any other comment there (such as `// namespace xyz`). A
  `using namespace` directive and a namespace alias stay as they are.
- `control-braces` wraps each body of `if`, `else`, `for`, `while`, `do`, and
  `foreach` in braces. In a header, a body on its keyword's line stays there
  (`if (x) { return; }`); in any other file it moves to a line of its own,
  one step (4 spaces) past the keyword's line, with its `}` on the next line,
  also when it had its braces already.
- `condition-wrap` breaks an `if` or `while` condition that passes the wrap
  column before each `&&` and `||` of its own level; each operand line
  starts with its operator, one step past the keyword's line. A nested group
  breaks too only when it does not fit on its line, and its operator lines,
  whatever their operator, then go one step past those of the group around
  it (two steps past the keyword's line, for a group opened there). A group
  that holds a parenthesized operand closes its `)` on a line of its own,
  and so does the condition, at the keyword's indent, with the body's `{`
  after it:

  ```
  if ((first == second
          || third == fourth)
      && ready
  ) {
  ```

  A condition without a `&&` or `||` of its own breaks before its loosest
  operator instead (such as `==`), two steps past the keyword's line, and
  only once its line passes `wrapMax`, not at the wrap column. When the
  comparison starts before `wrapBegin`, a later arithmetic operator is used
  instead if its resulting lines fit `wrapMax`. A
  continuation line whose operator binds tighter than that of an earlier
  line of its group (a `!=` below a `||`) continues that line's operand, one
  step past it (the rule `continuation-indent`).
- `operator-wrap` breaks a statement that passes `wrapMax` and holds a chain
  of binary operators (`<<`, `+`, `-`, `|`, `^`, `&&`, `||`, and the like)
  outside of its brackets, or as the last argument of its call. It breaks
  before the operators of the loosest level only, each operand on a line of
  its own, one step past the line it breaks from (the leading operators
  that start before `[Structure] wrapChainAt` stay on the chain's first
  line); a tighter level inside an
  operand breaks only when that operand still does not fit, one step
  further in. A chain of one operator whose right operand is a
  parenthesized group stays on its line up to the group's `(`, the group's
  chain breaking inside it; a group that follows the `)` of another one
  joins that line. A wrapped call between two operators of a chain
  closes beside its last argument when the closing parenthesis fits the wrap
  column. The next operator starts its own line, aligned with the preceding
  operator. This also applies to the call between `?` and `:`. At the end
  of a parenthesized operand, its closing parentheses can share a closing
  line before the next outer operator. A member can follow a line of closing brackets; subsequent
  members follow `wrapSubChain`. Logical operators keep their own lines after
  a line of closing brackets. A single member call breaks its
  arguments before its member access when the call head fits `wrapMax` at
  the start of a statement, or `wrapBegin` after an assignment:

  ```
  QTest::newRow("process runner") << (QStringList()
      << QString(QLL("--runner=process"))
      << QString(QLL("--config"))
  );
  QTest::newRow("thread runner")
      << (QStringList()
          << QString(QLL("--runner=thread"))
      ) << (QStringList()
          << QString(QLL("--config"))
      );
  ```
- `args-wrap` lays out a call's arguments or a brace initializer list when
  its one-line form would pass the wrap column and
  it may break: it takes more than `[Structure] wrapArgsOver` arguments,
  `[Structure] wrapArgsAt`
  holds at its `(`, its last argument is an operator chain in a one-line list
  or a list opened onto its own argument lines, or it is a brace list. On
  the same terms, it lays out a list the user broke over
  lines whose lines are not one step past the line of its opening. A call
  with one argument is considered when its list already spans lines and the
  argument holds an operator chain. A call
  that breaks moves every argument below its opening, one step in, and its
  closing bracket goes back to that line's indent. A list already broken
  after its opening keeps the arguments that share a line together when
  they fit. Continued adjacent string literals are indented one extra step.
  In the head of an `if` or `while`, the
  list steps from the condition's operand level:

  ```
  const QByteArray input = makeFile(
      "first",
      "second"
  );
  process.start(QString(QLL("git")), QStringList()
      << QString(QLL("-c")) << QString(QLL("user.name=format-test"))
      << arguments
  );
  if ( ! this->matchesLast(
          root,
          current,
          last ? isDirectory : true,
          &decider
      )
  ) {
  ```

  Both `operator-wrap` and `args-wrap` keep the user's line groups:
  arguments, or operands, that shared a line keep sharing one where it
  fits, and a line group that does not fit gets a line per item. A list or
  chain the user wrote on one line gets an item per line.
- `param-wrap` wraps the parameter list of a declaration or definition
  whose line passes `wrapMax` (a function, a constructor, a destructor, or
  an operator such as `operator==`, `operator()`, or `operator bool`). A
  list of more than `wrapArgsOver` parameters, with a constructor's `:` and
  `,` initializers counted as parameters, starts on the next line, two
  steps (8 spaces) past the line it starts on, one parameter per line. A
  shorter one wraps after a comma, each line under the first parameter, as
  many per line as fit; it starts on the next line instead when the first
  parameter does not fit under the `(`, or when `[Structure]
  wrapSignatureAt` holds at the `(`:

  ```
  void Widget::reloadEverythingNow(
          const QString & name, int id, const QObject *receiver);
  ```

  Where `[Structure] wrapSpecifiers` holds, the closing `)` and the words
  after it, such as `const` or a macro, take a line of their own, one step
  past the head of the signature:

  ```
  inline bool predicate(
          const QString & name,
          bool * value
      ) const Q_DECL_OVERRIDE_IL
  ```

  A constructor member-initializer list always leads each `:` and `,` on a
  line of its own, two steps (8 spaces) past the declaration head:

  ```
  inline ErrorPacketPrivate(int subclassId,
                            Packet::PktType type = Packet::Error) Q_THROWS(?)
          : PacketPrivate(subclassId, type)
          , errorType(ErrorPacket::NoError)
  {
  }
  ```

  A list the user broke over lines keeps its line groups: they stay under
  the first parameter while they fit there, lined up right; otherwise the
  list breaks at its `(`, each group on a line of its own, when every group
  fits that way; when one does not, the groups stay under the first
  parameter, and the last parameters of the group that does not fit go on
  to the next line:

  ```
  bool Config::Condition::compile(
          const QString & text, const QStringList & names,
          QStringList *program, QString *error, bool takesPercents)
  ```
- `ternary-wrap` breaks a statement with a conditional expression that passes
  the wrap column before its `?`, then before its `:` too when that line
  still does not fit. Its lines take the step of the comparison around them
  (see the Ternary section of [`docs/padding.md`](./docs/padding.md)).
  `condition-wrap` breaks an operand the same way:

  ```
  if ( ! myFirstCondition
      && (mySecond
          || (myThird
              && (ov = manager
                  ? manager->override()
                  : QSharedPointer<QHostInfoOverride >()
              )
          )
      )
  ) {
  ```

## Comments the rules leave alone

- a `TRACE/` record and a license header;
- the label of a closing line, such as `} // namespace` or
  `#endif // QT_NO_THREAD`, and a label between code on one line, such as a
  block comment that names an argument's parameter;
- a one-word comment, such as the text of a data row (`// ept-enco`), which
  keeps its case and gets no period;
- every comment of a data table that a comment saying `format: table`
  precedes: the braced initializer after that comment, up to its closing
  brace.

## Line ranges

A `<range>` takes the forms of `git blame -L`:

- `<start>,<end>`: the lines from `<start>` to `<end>`;
- `<start>,` and `<start>`: from `<start>` to the end of the file;
- `,<end>`: from the first line to `<end>`;
- `<start>,+<count>`: `<count>` lines from `<start>` on;
- `<start>,-<count>`: `<count>` lines up to `<start>`;
- `:<funcname>`: the function whose first line matches the regular expression
  `<funcname>`, up to the next function. A function's first line is one that
  starts with a letter, `_`, or `$`.

A `<start>` or `<end>` is a line number, or a `/<regex>/`: the first line that
matches the regular expression. The search starts after the range before it
(or at the first line for the first range); `^/<regex>/` always searches from
the first line.

Each range applies to every file of the run. A range that does not fit a file
(past its end, or a regex with no match) is an error for that file.

## Output and exit code

Each line names a file and what happened to it:

- `<path>: formatted`, or `<path>: needs formatting` with `--check`;
- `<path>:<line>: <rule>: <message>`, for a break a person has to fix;
- `<path>: error: <message>` (on the standard error), for a file the tool
  could not read, format, or write.

Every path the tool prints uses `/` between its folders, on Windows too.

The exit code is `0` when no file needed a change and no break is left, `1`
when the tool changed a file (or would have, with `--check`) or a break is
left, and `2` on an error.
