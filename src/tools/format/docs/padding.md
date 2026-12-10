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
- The comparison is a part of that base. It does not fit on the first line,
  hence it wraps, and its operator gets one step past the base: `        ==`.
- The ternary is always a part of the comparison. Its `?` follows the
  comparison's step: `        ?`.

When the comparison fits on the first line, only the ternary wraps, and it
keeps the step of the comparison around it:

```
const QString myVariable = somethingThatFitsA == somethingLongThatFitsB
        ? "a value here" : "another value here";
```

The comparison adds no line of its own, but the ternary is still inside it,
so the `?` starts two steps from column 0.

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

## Ternary

A conditional expression keeps its `?` and `:` branches next to the
comparison that holds them while they fit. `ternaryLines()` in
`parser/layout-helpers.cpp` tries these forms in order:

1. the whole ternary on one line;
2. the condition on its line, and `? middle : tail` on the next;
3. the condition on its line, then `? middle` and `: tail` on lines of their
   own.

The condition stays on the line before the ternary when it fits there, so only
the ternary wraps. The ternary lines use the step of the comparison around
them, as the samples above show. A logical operator after the `:` that starts
a parenthesized operand belongs to the chain around the ternary, hence it
takes the chain's step, not the ternary's.

## Where the rules live

- `ternaryLines()` in `parser/layout-helpers.cpp` picks the lines of a
  conditional expression, in the order described in "Ternary" above.
- `comparisonLines()` in `parser/layout-helpers.cpp` breaks before a
  comparison operator that passes `wrapMax`.
- `collectLineJoin()` in `ast/ast-transforms.cpp` keeps the breaks that these
  layouts made, so a later pass never joins them again.
