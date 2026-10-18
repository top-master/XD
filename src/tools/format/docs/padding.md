# Padding levels

A line that continues a statement starts one step (4 spaces) past the line
that opened the statement. Each further break that a wrapped part causes adds
one more step. This file explains where each step comes from, so that the code
and the tests can point here instead of repeating the rule.

## One step per wrapped part

The indent of a continuation line is the number of wrapped parts around it.
Take a declaration named `myVariable`:

```
const QString myVariable = somethingLongThatForcesCompareOperatorToFall
        == somethingLongThatForcesTernaryOperatorToFallToTheNextLine
        ? "a value here" : "another value here";
```

- `const QString myVariable =` is the base of the statement.
- The comparison is the condition of the ternary. It does not fit on the
  first line, hence it wraps, and its operator gets one step past the base:
  `        ==`.
- The ternary holds that comparison as its condition. Its `?` follows the
  comparison's step: `        ?`. Its true side and false side are inside the
  ternary, hence each is laid out as a separate expression when it does not
  fit its branch line.

When the comparison fits on the first line, only the ternary wraps, and it
keeps the step that the comparison in its condition takes:

```
const QString myVariable = somethingThatFitsA == somethingLongThatFitsB
        ? "a value here" : "another value here";
```

The comparison adds no line of its own, but the ternary is the parent of the
comparison, so the `?` starts two steps from column 0.

## A wrapped operand adds a step

A parenthesized operand of a logical chain is a part of the chain. When the
chain wraps, the operand starts one step in. What the operand holds starts one
step past that.

```
const QString myVariable = somethingLongThatForcesCompareOperatorToFall
        == somethingLongThatForcesTernaryOperatorToFallToTheNextLine
        ? "a value here" : "another value here"
    && (somethingLongThatForcesCompareOperatorToFall
        == somethingLongThatForcesTernaryOperatorToFallToTheNextLine
        ? "a value here" : "another value here");
```

- `&&` wraps to one step.
- The comparison inside the parentheses starts on the line of the `(`.
  It wraps to two steps: one for the chain operand, one for itself.
- The ternary of that comparison follows the comparison, hence it also starts
  at two steps.

A comparison that fits keeps the same shape:

```
const QString myVariable = somethingThatFitsA == somethingLongThatFitsB
        ? "a value here" : "another value here"
    && (somethingThatFitsAgainOnItsOwnLine == somethingLongThatFitsB
        ? "a value here" : "another value here");
```

## Operators keep their own step

A comparison operator that wraps starts its line, one step past the part that
holds it. Its right operand then starts one step past the operator. When the
right operand is a call that does not fit, the call keeps its arguments on
lines of their own, at the same step:

```
                if (brackets.isEmpty()
                    && comparisonRank(after) >= 0
                    && hasTernary(source, index, limit)
                    && textWidth(source->codeSlice(
                        source->lineStart(source->symbolLine(index)),
                        source->symbolEnd(limit),
                        true
                    ))
                        > wrapMaxAt(
                            source,
                            source->symbols().at(index).from)
                ) {
```

- The `&&` operands start at one step past `if (`.
- The call `textWidth(` wraps its arguments at two steps.
- The `>` did not fit after `))`, hence it starts a line at two steps.
- The arguments of `wrapMaxAt(` start at three steps, one past the `>`.

## Containers and wrapped arguments

Every operator is the base container of its right side: the lines of that side
inherit one padding level from the line that opens the statement or operand
holding it. An operand that is a parenthesized group keeps this padding level:
its content starts one step past its closing bracket, and its closing bracket
starts one step past that base line.

A function or method call is the different case: its arguments start one step
past the call's line, and its closing bracket returns to that line, without
the operator's padding level. Operators and parenthesized groups around the
call keep that padding level as described above.

Inside a wrapped argument of a call, the lines that continue that argument
inherit one padding level beyond its first line. An operator that continues a
wrapped argument therefore starts one step past the argument's first line,
even when it follows a line that holds only closing brackets, so that the
reader can see where each argument begins without looking for its comma.

## Ternary

A conditional expression tries to keep its `?` and `:` branches next to the
comparison in its condition while they fit. `ternaryLines()` in
`parser/layout-helpers.cpp` tries these forms in order:

1. the whole ternary on one line;
2. the condition on its line, and `? middle : tail` on the next;
3. the condition on its line, then `? middle` and `: tail` on lines of their
   own.

The condition stays on the line before the ternary when it fits there, so only
the ternary wraps. The ternary lines use the step that the comparison in its
condition takes, as the samples above show. The ternary's true side and false
side are inside the ternary, hence each is laid out as a separate expression
when it does not fit its branch line; a comparison in a side wraps within that
side rather than beside the condition. A logical operator after the `:` that
starts a parenthesized operand belongs to the chain around the ternary, hence
it takes the chain's step, not the ternary's.

## Where the rules live

- `ternaryLines()` in `parser/layout-helpers.cpp` picks the lines of a
  conditional expression, in the order described in "Ternary" above.
- `comparisonLines()` in `parser/layout-helpers.cpp` breaks before a
  comparison operator that passes `wrapMax`.
- `collectLineJoin()` in `ast/ast-transforms.cpp` keeps the breaks that these
  layouts made, so a later pass never joins them again.
