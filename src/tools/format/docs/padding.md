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

- The statement starts at column 0.
- `const QString myVariable =` is the base. It does not wrap.
- The comparison is a part of that base. It does not fit on the first line,
  hence it wraps, and its operator gets one step: `        ==`.
- The ternary is always a part of the comparison. Its `?` is directly inside
  the comparison, not inside a wrapped part of it, hence it gets one step:
  `    ?`.

When the comparison stays on the first line, only the ternary wraps:

```
const QString myVariable = somethingThatFitsA == somethingLongThatFitsB
        ? "a value here" : "another value here";
```

The condition stayed on the first line, so the ternary starts one step past
the base. The comparison adds no step of its own, because it did not wrap.
The `?` still starts two steps from column 0, since the ternary is a part of
the comparison and the comparison is a part of the base.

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

## Where the rules live

- `ternaryLines()` in `parser/layout-helpers.cpp` picks the lines of a
  conditional expression: one line, then a break at `:`, then the condition
  on its own line, then a line for each of `?` and `:`.
- `comparisonLines()` in `parser/condition-layout.cpp` breaks before a
  comparison operator that passes `wrapMax`.
- `collectLineJoin()` in `ast/ast-transforms.cpp` keeps the breaks that these
  layouts made, so a later pass never joins them again.
