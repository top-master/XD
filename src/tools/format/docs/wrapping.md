# Wrapping

This file explains choices that decide where a line breaks, especially when
several breaks could keep the lines within the wrap columns. `padding.md`
explains the indent each break adds.

## Compare condition

A comparison that is the first operand of an assignment keeps the assignment
line and breaks before its comparison operator while the part before the
operator still fits on the `=` line. Moving the whole value below the `=`
would leave most of that line empty, so it is the last choice, taken only
when the first line of the value does not fit after the `=`:

```
const bool leadsWithCall = m_document->token(operators.first() - 1)
        == RPAREN
    && m_document->match(operators.first() - 1) > first
    && ! this->fits(column, text, trailing, first);
```

Breaking before a comparison operator takes priority over breaking inside
one of its sides, since the two sides of a comparison should look as
complete as possible. A side breaks within itself only when it still does
not fit its line after the comparison breaks.

The comparison operator starts its line one step past the comparison's own
step (see the comparison samples in `padding.md`). The layout records the
comparison breaks it made (`BreakProfile` in `parser/expression-layout.cpp`)
so that moving the value below the `=` keeps them while the first line
fits after the `=`. The comparison's left side goes on one line when it
fits: when it does not fit on the `=` line but the whole comparison fits
on one line below the `=`, the value moves below the `=`. A comparison
line that fits on the line before it within `wrapMax` joins that line,
whether or not the source already broke at its comparison operator.

A comparison after a wrapped call or parenthesized operand breaks below the
line that ends the operand, never on its closing bracket line. Its operator
line starts one step past the operand's line, also when the closing bracket
has a line of its own:

```
const bool wordComma = before == QLatin1Char(',')
    && (isTrue
        || isFalse
    )
        != QLL('false')
    && fileConfig.wrapComma == FormatFileConfig::WrapCommaSoft;
```

The code for these choices lives in:

- `FormatExpressionLayout::layout()` in `parser/expression-layout.cpp`: the
  assignment branch that decides whether the value moves below the `=`, and
  the `BreakProfile` comparison that keeps its comparison breaks;
- `FormatExpressionLayout::layoutChain()` in `parser/expression-layout.cpp`:
  the comparison operator's step after a closing line;
- `FormatExpressionLayout::layoutChainRest()` in
  `parser/expression-layout.cpp`: comparison operators stay off closing
  bracket lines.

## Wrapped condition and ternary

When a ternary's condition has wrapped over lines, its `?` and `:` branches
stay on a line of their own after the condition, as described in the
Ternary section of `padding.md`. The ternary's true side and false side are
inside it, hence each is laid out as a separate expression when it does not
fit its branch line; a comparison in a side wraps within that side rather
than beside the condition. If `target = any` leaves `?` and `:` on one
overflowing line after a wrapped condition, `collectWrapTernaries()` in
`ast/ast-transforms.cpp` lays the statement out anew through
`FormatExpressionLayout::layout()`, and a condition that must break keeps
its breaks instead of letting the branches share its line.
