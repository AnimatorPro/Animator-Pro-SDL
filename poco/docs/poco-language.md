# Poco language notes

Poco scripts are C.  This page records where an expression behaves in a way
worth knowing, and what each operator does where Poco once differed from C.
Anything not listed here follows C11.

## Line control

`#line 42 "original.poc"` sets the next line's logical location to line 42 of
`original.poc`. Omit the filename to retain the current logical filename.
The arguments may come from macros. The mapping affects `__LINE__` and
`__FILE__` as well as compiler diagnostics and statement locations in runtime
errors and the debugger. Compiled images retain mapped runtime locations.
The directive does not change how Poco resolves physical includes.

## Truth

`if`, `while`, `do`, `for`, `!`, `&&`, `||` and the condition of `?:` test an
operand the way C does: it is false exactly when it compares equal to zero of
its own type.  `0.5`, a `long` with only high bits set and any non-null
pointer are all true.

## `&&` and `||`

Both short-circuit: the right operand is evaluated only when the left one
leaves the result undecided, so `p != NULL && *p` never dereferences a null
pointer.  The result is an `int`, `0` or `1`.  A constant left operand is
decided at compile time, and a right operand it skips emits no code.

## Arithmetic result types

Operators give C's result types.  A `char` or `short` operand is promoted to
`int`, so `sizeof(c + c)` is `sizeof(int)` for a `char c`, and so are `-c`,
`~c` and `+c`.  Two arithmetic operands take the usual arithmetic conversions:
the result has the wider operand's type (`int`, `long`, `float`, `double` in
that order).  A shift has its promoted left operand's type: `i << 2L` is an
`int`.  A comparison is an `int`.  A compound assignment computes in the
promoted type and stores in its target's, so `c += 100` wraps as a `char`.

## The conditional operator `?:`

`cond ? a : b` evaluates `cond`, then exactly one of `a` and `b`.  It has C's
grammar:

- It binds below `||` and above assignment and the comma operator, and is
  right-associative: `a ? b : c ? d : e` is `a ? b : (c ? d : e)`.
- The middle operand is a full expression and may contain a comma
  (`c ? n++, n : 0`).  The last operand is a conditional expression, so
  `c ? a : b = d` is an error, as in C, rather than `(c ? a : b) = d`.
- The result is never an lvalue: it cannot be assigned, incremented or have
  its address taken.  A pointer result can still be dereferenced and indexed:
  `*(c ? p : q)`, `(c ? p : q)[i]`.

The result type follows C11 6.5.15:

| Middle and last operands | Result |
|---|---|
| both arithmetic | the usual arithmetic conversions: `int ? double` is `double`; `char` and `short` become `int` |
| both `void` | `void` (for example a conditional call `c ? f() : g();`) |
| pointers to the same type, arrays and functions included after they decay | that pointer type |
| `NULL` and a pointer | the pointer's type |
| `void *` and another pointer | `void *` |
| structure values | an error: select between pointers to the structures instead |
| anything else | an error naming both operand types |

In Poco the null pointer constant is `NULL`; an integer `0` is not a pointer,
so `c ? p : 0` is an error.

A constant condition picks its arm at compile time.  The other arm is still
parsed and type-checked but emits no code, so its side effects never happen,
and the whole expression is constant when the chosen arm is.  That makes `?:`
usable wherever C wants a constant: static and global initializers
(`int verbose = DEBUG ? 1 : 0;`), array sizes, enum values and `case` labels.

`#if` accepts `?:` with the same precedence and associativity:
`#if defined(LEVEL) ? LEVEL > 1 : 0`.

## Constants that cannot be evaluated

As in C, an operand that is never evaluated may be a constant that cannot be,
such as `1 / 0`: a right operand of `&&` or `||` skipped by a constant left
operand, or the arm of a constant `?:` that is not selected.  `int g = 0 ? 1 /
0 : 2;`, `0 && 1 / 0` and `1 || 1 / 0` compile quietly and are constant.
Where a constant is required (static initializers, array sizes, enum values,
`case` labels), an evaluated one is an error, `cannot evaluate constant
expression`.  In other code it runs as written, as in C, so `int x = 1 / 0;`
in a function stops at run time with `Attempt to divide by zero`.  `#if`
follows the same rule: `#if 1 / 0` is an error, `division by zero in #if`,
but `#if 0 && 1 / 0` and `#if 1 ? 2 : 1 / 0` are not.

`x % 0` is a division by zero too.  `INT_MIN / -1`, which overflows in C,
gives `INT_MIN`, and `INT_MIN % -1` gives `0` (likewise for `long`).

## Nesting limits

The compiler is recursive, so it limits how deeply each construct can nest.
The limits are counts, the same in every build and on every platform.  A
script that goes past one fails to compile with an error naming the
construct, for example `expression too deeply nested: the limit is 128 levels
of parentheses, calls, subscripts and assignments`.

| Construct | Limit | What counts as one level |
|---|---|---|
| Statements | 256 | A statement directly in a function body is at depth 1; each enclosing `{ }` block, `if`, `else`, `while`, `do`, `for` or `switch` adds one.  An `if` with a braced body takes two, so 127 `if (x) {` can nest. |
| Expressions | 128 | A full expression is at depth 1; each parenthesised sub-expression, function-call argument, array subscript, assignment's right-hand side and `?:` middle operand inside it adds one.  `x = (((1)));` reaches depth 5. |
| Prefix operators | 256 | `-`, `+`, `!`, `~`, `*`, `&`, `++`, `--`, casts and `sizeof` applied to one another, as in `- - x` or `(int)(long)x`. |
| `?:` chains | 256 | `?:` operators chained through their last operand: `a ? b : c ? d : ...`. |
| Declarators | 128 | A declarator is at depth 1; each enclosing pair of parentheses and each function parameter list it is in adds one.  `x` in `int ((x));` is at depth 3. |
| `struct` and `union` definitions | 64 | Definitions written inside one another. |
| Initializers | 128 | A variable's initializer is at depth 1; each brace level for an array element or structure member adds one. |
| `#if` and `#elif` expressions | 256 | The expression is at depth 1; each parenthesised sub-expression and `?:` operand adds one.  A line holds at most 252 parentheses, so a script cannot reach this limit. |

All of them are at or above the minimums C11 (5.2.4.1) requires of a
compiler: 127 nested blocks, 63 nested parenthesised expressions, 63
nested parenthesised declarators, 12 declarators modifying one type and 63
nested structure definitions.  A compile with any one construct at its limit
fits in a 512 KB thread stack, AddressSanitizer builds included, so a host
can compile on a secondary thread.

Constructs nested inside one another also have a combined limit, because
their stack adds up: each level costs about what it takes on the stack in
the hungriest build (an expression level the most, a `?:` level the least),
and a compile whose nesting costs more than 448 KB in all fails with `nesting
too deep: statements, expressions, declarations and #if nested inside one
another pass the compiler's combined limit`.  No construct alone reaches it,
and it too is a count, the same in every build.  Every construct at its own
limit at once (255 `switch` blocks around 126 nested calls around 256 `?:`
and 256 casts, say) passes it; anything it allows fits a 512 KB thread
stack.
