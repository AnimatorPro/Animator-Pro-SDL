# Poco language notes

Poco scripts are C.  This page records where an expression behaves in a way
worth knowing, and what each operator does where Poco once differed from C.
Anything not listed here follows C11.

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
