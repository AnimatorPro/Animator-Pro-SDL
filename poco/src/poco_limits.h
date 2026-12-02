/*
 * poco_limits.h - the compiler's fixed sizes, build tweakables and the few
 * one-line helpers every Poco translation unit wants.
 *
 * Split out of poco_internal.h so that the type headers below it
 * (poco_typemodel.h, poco_frames.h, poco_pp_state.h) can be self-contained
 * without dragging the whole control block in.
 */
#ifndef POCO_LIMITS_H
#define POCO_LIMITS_H

#include <stddef.h>

/* STRING_EXPERIMENT selects the experimental String type (see POSTRING.C).
 * It is defined by the POCO_STRING_EXPERIMENT CMake option, not here; builds
 * outside CMake get the default-off behaviour by simply not defining it. */

#if 1
#ifndef DEVELOPMENT
#define DEVELOPMENT /* Include code to check 'cannot happen' cases. */
#endif
#endif

#ifndef VRSN_NUM
#define VRSN_NUM 184 /* this is usually defined externally via -D	*/
#endif

/* Case-insensitive compare: POSIX spells it strcasecmp, the Microsoft C
 * runtime _stricmp. */
#ifndef stricmp
#if defined(_WIN32)
#define stricmp _stricmp
#else
#define stricmp strcasecmp
#endif
#endif

/* Thread-local storage class, spelled for the compilers this builds under. */
#if defined(_MSC_VER)
#define POCO_THREAD_LOCAL __declspec(thread)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define POCO_THREAD_LOCAL _Thread_local
#elif defined(__GNUC__) || defined(__clang__)
#define POCO_THREAD_LOCAL __thread
#else
#define POCO_THREAD_LOCAL
#endif

/* Keep a function out of its callers.  The parser's recursive functions
 * use it on helpers with large locals, so that inlining does not add those
 * locals to every level of a deep recursion. */
#if defined(_MSC_VER)
#define PO_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define PO_NOINLINE __attribute__((noinline))
#else
#define PO_NOINLINE
#endif

/*****************************************************************************
 * miscellanious macros...
 *	 these could also be considered tweakable, but do it with care.
 ****************************************************************************/
#define VRSN_TO_STR(a) #a
#define VRSN_STR (VRSN_TO_STR(VRSN_NUM))

/*****************************************************************************
 * nesting limits.
 *
 * The parser is recursive descent, so how deeply a script nests decides how
 * deep the compiler recurses on the machine stack.  Each recursive construct
 * has its own depth counter and limit; going past one is a compile error
 * naming the construct.  The limits are counts, not stack bytes, so they are
 * the same in every build (-O0, -O2, sanitizers) and on every platform.
 *
 * They are at least the C11 translation minimums (5.2.4.1) and generous
 * beyond them, yet a compile that nests any one construct to its limit fits
 * in a 512 KB thread stack, AddressSanitizer included
 * (poco_nesting_at_every_limit_fits_a_512k_thread_stack measures it).
 * Raising one means measuring that again.  poco/docs/poco-language.md lists
 * them for script authors.
 ****************************************************************************/

/* Statements inside a function body: a statement directly in the body is at
 * depth 1, and each enclosing { } block, if, else, while, do, for or switch
 * adds one (so an if with a braced body takes two). */
#define PO_MAX_STATEMENT_NESTING 256

/* Sub-expressions: a full expression is at depth 1, and each parenthesised
 * expression, function-call argument, array subscript, assignment's right
 * hand side and ?: middle operand inside it adds one. */
#define PO_MAX_EXPRESSION_NESTING 128

/* Prefix operators (- + ! ~ * & ++ --), casts and sizeof applied to one
 * another, as in - - - x or (int)(long)x. */
#define PO_MAX_UNARY_NESTING 256

/* ?: operators chained through their third operand: a ? b : c ? d : ... */
#define PO_MAX_CONDITIONAL_NESTING 256

/* Declarators: a declarator is at depth 1, and each enclosing pair of
 * parentheses, and each function parameter list it is in, adds one: x in
 * int ((x)) is at depth 3, and the int parameter of g in
 * int (*f)(int (*g)(int)) at depth 5. */
#define PO_MAX_DECLARATOR_NESTING 128

/* struct and union definitions written inside one another. */
#define PO_MAX_STRUCT_NESTING 64

/* Initializers: a variable's initializer is at depth 1, and each nested
 * brace level for an array element or struct member adds one. */
#define PO_MAX_INITIALIZER_NESTING 128

/* #if and #elif expressions: the expression is at depth 1, and each
 * parenthesised sub-expression and ?: operand adds one.  A line of SZTOKE
 * characters holds at most 252 parentheses, so no script reaches it. */
#define PO_MAX_PP_EXPRESSION_NESTING 256

/* Constructs nested inside one another.  Each limit above holds for one
 * construct; nesting several at once (statements, then a declaration's
 * declarator or initializer, then expressions, ?: and casts, and a #if line
 * read at the bottom) adds their stack together.  Each level therefore also
 * adds its construct's cost below - about the most stack one level takes in
 * any build, AddressSanitizer included, in bytes - and a compile whose
 * nesting costs more than PO_MAX_NESTING_COST in all is refused.  One
 * construct alone never reaches it, so the limits above are unchanged; the
 * deepest combination it allows fits a 512 KB thread stack with room for
 * the compile's own frames
 * (poco_combined_nesting_fits_a_512k_thread_stack measures it).  Like the
 * limits, it is a count, the same in every build. */
#define PO_NEST_COST_STATEMENT 960
#define PO_NEST_COST_EXPRESSION 2240
#define PO_NEST_COST_UNARY 960
#define PO_NEST_COST_CONDITIONAL 480
#define PO_NEST_COST_DECLARATOR 2500
#define PO_NEST_COST_STRUCT 3040
#define PO_NEST_COST_INITIALIZER 1440
#define PO_NEST_COST_PP_EXPRESSION 1024
#define PO_MAX_NESTING_COST (448L * 1024)

#define HASH_SIZE 256           /* hash table size, must change pocoutil.asm if this changes!!! */
#define SZTOKE 512              /* max line length, token length */
#define MAX_SYM_LEN 40          /* max significant chars in sym name */
#define MAX_STRLIT_LEN 4096     /* max size of one string literal */
#define SMALL_CODE_SIZE 48      /* size of small code buffer */
#define SMALLBLK_CACHE_SIZE 512 /* Used for code_buf and line_data caching. */
#define MAX_TYPE_COMPS 21

#define FUNC_MAGIC 0x27680317L /* magic number validates a function frame */

typedef char PoBoolean; /* small/fast boolean datatype for poco */

#endif /* POCO_LIMITS_H */
