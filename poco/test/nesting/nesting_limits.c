/*
 * The compiler's nesting limits.
 *
 * Every recursive construct of the language has an explicit depth limit
 * (PO_MAX_*_NESTING in poco_limits.h).  These tests generate scripts that
 * nest one construct exactly to its limit and one level past it, and check
 * that the first compiles, that the second is refused with an error naming
 * the construct, that the refusals and the crashes that once hid behind them
 * end in an error rather than a crash or a hang, and that a compile at every
 * limit fits in a 512 KB thread stack.
 *
 *   poco_nesting_limits <mode>
 *
 * modes:
 *   declarator-parens    nested declarator parentheses report an error
 *   struct-definitions   nested struct definitions report an error
 *   memory-safe          every construct at its limit, and scripts whose
 *                        compiler allocations pass one arena block, compile
 *                        (run this under AddressSanitizer)
 *   same-in-every-build  at the limit compiles, one past it does not
 *   five-parens          ((((( ))))) compiles and runs
 *   stack-512k           every construct at its limit compiles on a 512 KB
 *                        thread; prints the stack each one used
 *   reports-construct    one past the limit names the construct
 */
#include <poco/poco.h>

#include "poco_limits.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*----------------------------------------------------------------------------
 * a growable text buffer for the generated scripts.
 *--------------------------------------------------------------------------*/

typedef struct text {
	char* s;
	size_t len;
	size_t cap;
} Text;

static void text_add(Text* t, const char* fmt, ...)
{
	va_list args;
	int n;

	for (;;) {
		size_t room = t->cap - t->len;

		va_start(args, fmt);
		n = vsnprintf(t->s == NULL ? NULL : t->s + t->len, room, fmt, args);
		va_end(args);
		if (n < 0) {
			fprintf(stderr, "poco_nesting_limits: vsnprintf failed\n");
			exit(2);
		}
		if (t->s != NULL && (size_t)n < room) {
			t->len += (size_t)n;
			return;
		}
		t->cap = (t->cap + (size_t)n + 1) * 2;
		t->s = realloc(t->s, t->cap);
		if (t->s == NULL) {
			fprintf(stderr, "poco_nesting_limits: out of memory\n");
			exit(2);
		}
		t->s[t->len] = '\0';
	}
}

static void text_repeat(Text* t, int count, const char* piece)
{
	int i;

	for (i = 0; i < count; i++) {
		text_add(t, "%s", piece);
	}
}

/*----------------------------------------------------------------------------
 * script generators.  each writes a whole script nesting its construct n
 * times; one opener per line keeps every line inside the 512-character limit.
 *--------------------------------------------------------------------------*/

static const char prelude[] =
	"int a[4];\n"
	"int f(int v)\n{\n\treturn v;\n}\n";

/* main() { int x = 0; <open> x = 1 + 2; <close> return x; }
 *
 * the innermost statements and expressions are constant arithmetic, so the
 * compiler runs its constant folder - the interpreter - at the deepest point
 * of the nesting, as the worst case does. */
static void gen_body(Text* t, int n, const char* open, const char* close)
{
	text_add(t, "%sint main()\n{\n\tint x = 0;\n", prelude);
	text_repeat(t, n, open);
	text_add(t, "\tx = 1 + 2;\n");
	text_repeat(t, n, close);
	text_add(t, "\treturn x;\n}\n");
}

/* main() { int x = 0; return <before>... x <after>...; } */
static void gen_return(Text* t, int n, const char* before, const char* inner, const char* after)
{
	text_add(t, "%sint main()\n{\n\tint x = 0;\n\treturn\n", prelude);
	text_repeat(t, n, before);
	text_add(t, "%s\n", inner);
	text_repeat(t, n, after);
	text_add(t, ";\n}\n");
}

static void gen_blocks(Text* t, int n)
{
	gen_body(t, n, "{\n", "}\n");
}

static void gen_ifs(Text* t, int n)
{
	gen_body(t, n, "if (x)\n", "");
}

static void gen_if_blocks(Text* t, int n)
{
	gen_body(t, n, "if (x) {\n", "}\n");
}

static void gen_else_chain(Text* t, int n)
{
	gen_body(t, n, "if (x) x = 2; else\n", "");
}

static void gen_while_blocks(Text* t, int n)
{
	gen_body(t, n, "while (x) {\n", "}\n");
}

static void gen_for_blocks(Text* t, int n)
{
	gen_body(t, n, "for (;x;) {\n", "}\n");
}

static void gen_do_blocks(Text* t, int n)
{
	gen_body(t, n, "do {\n", "} while (x);\n");
}

static void gen_switch_blocks(Text* t, int n)
{
	gen_body(t, n, "switch (x) { case 1:\n", "}\n");
}

static void gen_parens(Text* t, int n)
{
	gen_return(t, n, "(\n", "1 + 2", ")\n");
}

static void gen_calls(Text* t, int n)
{
	gen_return(t, n, "f(\n", "1 + 2", ")\n");
}

static void gen_subscripts(Text* t, int n)
{
	gen_return(t, n, "a[\n", "1 - 1", "]\n");
}

static void gen_assignments(Text* t, int n)
{
	gen_return(t, n, "x =\n", "1 + 2", "");
}

static void gen_middles(Text* t, int n)
{
	gen_return(t, n, "x ?\n", "1 + 2", ": 0\n");
}

static void gen_negations(Text* t, int n)
{
	gen_return(t, n, "-\n", "1", "");
}

static void gen_nots(Text* t, int n)
{
	gen_return(t, n, "!\n", "1", "");
}

static void gen_casts(Text* t, int n)
{
	gen_return(t, n, "(int)\n", "1", "");
}

static void gen_conditionals(Text* t, int n)
{
	gen_return(t, n, "x ? 1 :\n", "1 + 2", "");
}

/* int ((...(zz)...)); */
static void gen_declarator_parens(Text* t, int n)
{
	text_add(t, "int\n");
	text_repeat(t, n, "(\n");
	text_add(t, "zz[1 + 2]\n");
	text_repeat(t, n, ")\n");
	text_add(t, ";\n%sint main()\n{\n\treturn 0;\n}\n", prelude);
}

/* int (*p0)(int (*p1)(int (*p2)(...int pn...))); */
static void gen_function_params(Text* t, int n)
{
	int i;

	text_add(t, "int\n");
	for (i = 0; i < n; i++) {
		text_add(t, "(*p%d)(int\n", i);
	}
	text_add(t, "q\n");
	text_repeat(t, n, ")\n");
	text_add(t, ";\n%sint main()\n{\n\treturn 0;\n}\n", prelude);
}

/* struct s0 { int a0; struct s1 { int a1; ... } m1; } m0; */
static void gen_struct_definitions(Text* t, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		text_add(t, "struct s%d { int a%d[1 + 2];\n", i, i);
	}
	for (i = n - 1; i >= 0; i--) {
		text_add(t, "} m%d;\n", i);
	}
	text_add(t, "%sint main()\n{\n\treturn 0;\n}\n", prelude);
}

/* struct s1 { int a; }; struct s2 { struct s1 m; }; ...
 * struct sn v = { { ... { 1 } ... } }; */
static void gen_initializers(Text* t, int n)
{
	int i;

	text_add(t, "struct s1 { int a; };\n");
	for (i = 2; i <= n; i++) {
		text_add(t, "struct s%d { struct s%d m; };\n", i, i - 1);
	}
	text_add(t, "struct s%d v =\n", n);
	text_repeat(t, n, "{\n");
	text_add(t, "1 + 2\n");
	text_repeat(t, n, "}\n");
	text_add(t, ";\n%sint main()\n{\n\treturn v", prelude);
	text_repeat(t, n - 1, ".m");
	text_add(t, ".a;\n}\n");
}

/* #if ((...(1)...)) */
static void gen_pp_parens(Text* t, int n)
{
	text_add(t, "#if ");
	text_repeat(t, n, "(");
	text_add(t, "1");
	text_repeat(t, n, ")");
	text_add(t, "\nint main()\n{\n\treturn 1;\n}\n#endif\n");
}

typedef struct construct {
	const char* name;
	void (*gen)(Text* t, int n);
	int limit;  /* the PO_MAX_*_NESTING that governs it */
	int offset; /* n at the limit is (limit - offset) / divisor */
	int divisor;
	const char* error; /* what an over-the-limit compile must report */
	int reach;         /* if not 0, the deepest a script can write: below
						* the limit, so the limit cannot be passed */
} Construct;

#define STATEMENT_ERROR "stack overflow (statements too deeply nested)"
#define EXPRESSION_ERROR "expression too deeply nested"
#define UNARY_ERROR "unary operators too deeply nested"
#define CONDITIONAL_ERROR "?: operators too deeply nested"
#define DECLARATOR_ERROR "declarator too deeply nested"
#define STRUCT_ERROR "struct/union definitions too deeply nested"
#define INITIALIZER_ERROR "initializer too deeply nested"
#define PP_ERROR "#if expression too deeply nested"

static const Construct constructs[] = {
	{"blocks", gen_blocks, PO_MAX_STATEMENT_NESTING, 1, 1, STATEMENT_ERROR},
	{"unbraced ifs", gen_ifs, PO_MAX_STATEMENT_NESTING, 1, 1, STATEMENT_ERROR},
	{"else-if chain", gen_else_chain, PO_MAX_STATEMENT_NESTING, 1, 1, STATEMENT_ERROR},
	{"if blocks", gen_if_blocks, PO_MAX_STATEMENT_NESTING, 1, 2, STATEMENT_ERROR},
	{"while blocks", gen_while_blocks, PO_MAX_STATEMENT_NESTING, 1, 2, STATEMENT_ERROR},
	{"for blocks", gen_for_blocks, PO_MAX_STATEMENT_NESTING, 1, 2, STATEMENT_ERROR},
	{"do blocks", gen_do_blocks, PO_MAX_STATEMENT_NESTING, 1, 2, STATEMENT_ERROR},
	{"switch blocks", gen_switch_blocks, PO_MAX_STATEMENT_NESTING, 1, 1, STATEMENT_ERROR},
	{"parentheses", gen_parens, PO_MAX_EXPRESSION_NESTING, 1, 1, EXPRESSION_ERROR},
	{"calls", gen_calls, PO_MAX_EXPRESSION_NESTING, 1, 1, EXPRESSION_ERROR},
	{"subscripts", gen_subscripts, PO_MAX_EXPRESSION_NESTING, 1, 1, EXPRESSION_ERROR},
	{"assignments", gen_assignments, PO_MAX_EXPRESSION_NESTING, 1, 1, EXPRESSION_ERROR},
	{"?: middle operands", gen_middles, PO_MAX_EXPRESSION_NESTING, 1, 1, EXPRESSION_ERROR},
	{"negations", gen_negations, PO_MAX_UNARY_NESTING, 0, 1, UNARY_ERROR},
	{"nots", gen_nots, PO_MAX_UNARY_NESTING, 0, 1, UNARY_ERROR},
	{"casts", gen_casts, PO_MAX_UNARY_NESTING, 0, 1, UNARY_ERROR},
	{"?: chain", gen_conditionals, PO_MAX_CONDITIONAL_NESTING, 0, 1, CONDITIONAL_ERROR},
	{"declarator parentheses", gen_declarator_parens, PO_MAX_DECLARATOR_NESTING, 1, 1,
	 DECLARATOR_ERROR},
	{"function-pointer parameters", gen_function_params, PO_MAX_DECLARATOR_NESTING, 1, 2,
	 DECLARATOR_ERROR},
	{"struct definitions", gen_struct_definitions, PO_MAX_STRUCT_NESTING, 0, 1, STRUCT_ERROR},
	{"initializers", gen_initializers, PO_MAX_INITIALIZER_NESTING, 1, 1, INITIALIZER_ERROR},
	/* a #if line is at most 511 characters long: 252 parentheses */
	{"#if parentheses", gen_pp_parens, PO_MAX_PP_EXPRESSION_NESTING, 1, 1, PP_ERROR, 252},
};

#define CONSTRUCT_COUNT ((int)(sizeof(constructs) / sizeof(constructs[0])))

static int deepest(const Construct* c)
{
	if (c->reach != 0) {
		return c->reach;
	}
	return (c->limit - c->offset) / c->divisor;
}

/*----------------------------------------------------------------------------
 * compiling.
 *--------------------------------------------------------------------------*/

typedef struct outcome {
	PocoStatus status;
	char message[1024];
} Outcome;

static Outcome compile_text(const char* name, const Text* t)
{
	PocoVm* vm = NULL;
	PocoProgram* program = NULL;
	Outcome out;

	memset(&out, 0, sizeof(out));
	if (poco_vm_create(NULL, &vm) != POCO_STATUS_OK ||
		poco_vm_register_standard_library(vm) != POCO_STATUS_OK) {
		fprintf(stderr, "poco_nesting_limits: VM creation failed\n");
		exit(2);
	}
	out.status = poco_vm_compile_buffer(vm, name, t->s, t->len, &program);
	snprintf(out.message, sizeof(out.message), "%s", poco_get_last_error(vm));
	if (program != NULL) {
		poco_program_destroy(program);
	}
	poco_vm_destroy(vm);
	return out;
}

static Outcome compile_construct(const Construct* c, int n)
{
	Text t = {0};
	Outcome out;

	c->gen(&t, n);
	out = compile_text(c->name, &t);
	free(t.s);
	return out;
}

static int failures;

static void fail(const char* fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	fprintf(stderr, "FAIL: ");
	vfprintf(stderr, fmt, args);
	fprintf(stderr, "\n");
	va_end(args);
	failures++;
}

/* n of c compiles */
static void expect_compiles(const Construct* c, int n)
{
	Outcome out = compile_construct(c, n);

	if (out.status != POCO_STATUS_OK) {
		fail("%s nested %d deep did not compile: %s", c->name, n, out.message);
	}
}

/* n of c is refused, with error in the report */
static void expect_refused(const Construct* c, int n, const char* error)
{
	Outcome out = compile_construct(c, n);

	if (out.status == POCO_STATUS_OK) {
		fail("%s nested %d deep compiled", c->name, n);
	} else if (error != NULL && strstr(out.message, error) == NULL) {
		fail("%s nested %d deep: expected \"%s\", got: %s", c->name, n, error, out.message);
	}
}

/*----------------------------------------------------------------------------
 * the modes.
 *--------------------------------------------------------------------------*/

/* int ((((zz)))) went into a runaway recursion once the nesting check
 * aborted, and a declarator's stars spun forever if the abort came while it
 * counted them. */
static void declarator_parens(void)
{
	static const int depths[] = {PO_MAX_DECLARATOR_NESTING, 200, 1000, 5000};
	const Construct* c = NULL;
	Text t = {0};
	Outcome out;
	int i;

	for (i = 0; i < CONSTRUCT_COUNT; i++) {
		if (constructs[i].gen == gen_declarator_parens) {
			c = &constructs[i];
		}
	}
	expect_compiles(c, 97);
	for (i = 0; i < (int)(sizeof(depths) / sizeof(depths[0])); i++) {
		expect_refused(c, depths[i], DECLARATOR_ERROR);
	}

	/* stars, then a line too long to read: the abort comes mid-count */
	text_add(&t, "int * *\n");
	text_repeat(&t, 600, "*");
	text_add(&t, " zz;\nint main()\n{\n\treturn 0;\n}\n");
	out = compile_text("stars", &t);
	free(t.s);
	if (out.status == POCO_STATUS_OK || strstr(out.message, "line too long") == NULL) {
		fail("stars running into an over-long line: %s", out.message);
	}
}

/* 19 nested struct definitions crashed in po_get_type_size once the nesting
 * check aborted. */
static void struct_definitions(void)
{
	static const int depths[] = {19, 40, PO_MAX_STRUCT_NESTING};
	static const int over[] = {PO_MAX_STRUCT_NESTING + 1, 200, 2000};
	const Construct* c = NULL;
	int i;

	for (i = 0; i < CONSTRUCT_COUNT; i++) {
		if (constructs[i].gen == gen_struct_definitions) {
			c = &constructs[i];
		}
	}
	for (i = 0; i < (int)(sizeof(depths) / sizeof(depths[0])); i++) {
		expect_compiles(c, depths[i]);
	}
	for (i = 0; i < (int)(sizeof(over) / sizeof(over[0])); i++) {
		expect_refused(c, over[i], STRUCT_ERROR);
	}
}

/* n functions of about ten lines: the line-number table passes one 64 KB
 * arena block at about 2,000. */
static void gen_many_functions(Text* t, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		text_add(t,
				 "int fn%d(int v)\n{\n\tint i, s = 0;\n\tfor (i = 0; i < v; i++) {\n"
				 "\t\tif (i & 1)\n\t\t\ts += i * %d;\n\t\telse\n\t\t\ts -= i;\n\t}\n"
				 "\treturn s;\n}\n",
				 i, i);
	}
	text_add(t, "int main()\n{\n\treturn fn%d(3);\n}\n", n - 1);
}

/* one function whose code passes 64 KB */
static void gen_long_function(Text* t, int statements)
{
	int i;

	text_add(t, "int main()\n{\n\tint x = 0;\n");
	for (i = 0; i < statements; i++) {
		text_add(t, "\tx = x * 3 + %d;\n", i);
	}
	text_add(t, "\treturn x;\n}\n");
}

static void memory_safe(void)
{
	Text t = {0};
	Outcome out;
	int i;

	for (i = 0; i < CONSTRUCT_COUNT; i++) {
		expect_compiles(&constructs[i], deepest(&constructs[i]));
	}

	gen_many_functions(&t, 2500);
	out = compile_text("many functions", &t);
	if (out.status != POCO_STATUS_OK) {
		fail("2,500 functions did not compile: %s", out.message);
	}
	t.len = 0;
	gen_long_function(&t, 6000);
	out = compile_text("long function", &t);
	if (out.status != POCO_STATUS_OK) {
		fail("a function of 6,000 statements did not compile: %s", out.message);
	}
	free(t.s);
}

/* the deepest n of c that compiles, found by bisection */
static int deepest_compiling(const Construct* c)
{
	int lo = 0;                /* compiles (nothing nested) */
	int hi = c->limit * 4 + 4; /* does not */

	while (hi - lo > 1) {
		int mid = lo + (hi - lo) / 2;

		if (compile_construct(c, mid).status == POCO_STATUS_OK) {
			lo = mid;
		} else {
			hi = mid;
		}
	}
	return lo;
}

static void same_in_every_build(void)
{
	int i;

	for (i = 0; i < CONSTRUCT_COUNT; i++) {
		const Construct* c = &constructs[i];
		int n = deepest(c);
		int found = deepest_compiling(c);

		printf("%-28s compiles at %d, refused at %d\n", c->name, found, found + 1);
		if (c->reach != 0) {
			/* the line runs out first; the limit is past what fits */
			if (found != n || (c->limit - c->offset) / c->divisor <= n) {
				fail("%s: the deepest that compiles is %d, expected %d below the limit", c->name,
					 found, n);
			}
		} else if (found != n) {
			fail("%s: the deepest that compiles is %d, the limit allows %d", c->name, found, n);
		}
	}
}

static void reports_construct(void)
{
	int i;

	for (i = 0; i < CONSTRUCT_COUNT; i++) {
		const Construct* c = &constructs[i];

		if (c->reach != 0) {
			continue; /* the limit cannot be passed */
		}
		expect_refused(c, deepest(c) + 1, c->error);
		expect_refused(c, deepest(c) + 64, c->error);
	}
}

static void five_parens(void)
{
	static const char source[] = "int main()\n{\n\tint x;\n\tx = (((((1)))));\n\treturn x;\n}\n";
	PocoVm* vm = NULL;
	PocoProgram* program = NULL;
	int32_t result = 0;

	if (poco_vm_create(NULL, &vm) != POCO_STATUS_OK ||
		poco_vm_register_standard_library(vm) != POCO_STATUS_OK) {
		fail("VM creation failed");
		return;
	}
	if (poco_vm_compile_buffer(vm, "five.poc", source, sizeof(source) - 1, &program) !=
		POCO_STATUS_OK) {
		fail("x = (((((1))))); did not compile: %s", poco_get_last_error(vm));
	} else if (poco_vm_run(vm, program, NULL, &result) != POCO_STATUS_OK || result != 1) {
		fail("x = (((((1))))); ran to %d", (int)result);
	}
	if (program != NULL) {
		poco_program_destroy(program);
	}
	poco_vm_destroy(vm);
}

/*----------------------------------------------------------------------------
 * the 512 KB thread stack.
 *
 * each construct at its limit compiles on a thread created with a 512 KB
 * stack, so a deeper recursion would fault on the guard page.  each is also
 * compiled once on a 1 MB stack painted with a pattern, to report how much
 * of it the compile used.
 *--------------------------------------------------------------------------*/

#define STACK_LIMIT (512 * 1024)
#define PAINTED_SIZE (1024 * 1024)
#define PAINT 0xA5

typedef struct stack_job {
	const Construct* c;
	Outcome out;
} Stack_job;

static void* stack_job_run(void* arg)
{
	Stack_job* job = arg;

	job->out = compile_construct(job->c, deepest(job->c));
	return NULL;
}

static int run_thread(Stack_job* job, size_t size, void* stack)
{
	pthread_attr_t attr;
	pthread_t thread;
	int err;

	pthread_attr_init(&attr);
	if (stack != NULL) {
		err = pthread_attr_setstack(&attr, stack, size);
	} else {
		err = pthread_attr_setstacksize(&attr, size);
	}
	if (err == 0) {
		err = pthread_create(&thread, &attr, stack_job_run, job);
	}
	pthread_attr_destroy(&attr);
	if (err == 0) {
		err = pthread_join(thread, NULL);
	}
	return err;
}

static void stack_512k(void)
{
	unsigned char* block;
	unsigned char* painted;
	size_t worst = 0;
	int i;

	/* a stack wants page alignment; 64 KB covers every page size in use */
	block = malloc(PAINTED_SIZE + 65536);
	if (block == NULL) {
		fail("could not allocate the painted stack");
		return;
	}
	painted = block + (65536 - (uintptr_t)block % 65536) % 65536;
	for (i = 0; i < CONSTRUCT_COUNT; i++) {
		Stack_job job;
		size_t used;
		size_t low;

		job.c = &constructs[i];
		if (run_thread(&job, STACK_LIMIT, NULL) != 0) {
			fail("could not run a thread with a 512 KB stack");
			break;
		}
		if (job.out.status != POCO_STATUS_OK) {
			fail("%s at %d did not compile on a 512 KB stack: %s", job.c->name, deepest(job.c),
				 job.out.message);
		}

		memset(painted, PAINT, PAINTED_SIZE);
		if (run_thread(&job, PAINTED_SIZE, painted) != 0) {
			fail("could not run a thread on the painted stack");
			break;
		}
		for (low = 0; low < PAINTED_SIZE && painted[low] == PAINT; low++) {
		}
		used = PAINTED_SIZE - low;
		if (used > worst) {
			worst = used;
		}
		printf("%-28s at %4d: %4zu KB of stack\n", job.c->name, deepest(job.c), used / 1024);
		if (used > STACK_LIMIT) {
			fail("%s at %d used %zu bytes of stack, more than 512 KB", job.c->name, deepest(job.c),
				 used);
		}
	}
	printf("worst: %zu KB of 512 KB\n", worst / 1024);
	free(block);
}

int main(int argc, char** argv)
{
	static const struct {
		const char* name;
		void (*run)(void);
	} modes[] = {
		{"declarator-parens", declarator_parens},
		{"struct-definitions", struct_definitions},
		{"memory-safe", memory_safe},
		{"same-in-every-build", same_in_every_build},
		{"five-parens", five_parens},
		{"stack-512k", stack_512k},
		{"reports-construct", reports_construct},
	};

	int i;

	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc != 2) {
		fprintf(stderr, "usage: poco_nesting_limits <mode>\n");
		return 2;
	}
	for (i = 0; i < (int)(sizeof(modes) / sizeof(modes[0])); i++) {
		if (strcmp(argv[1], modes[i].name) == 0) {
			modes[i].run();
			if (failures != 0) {
				fprintf(stderr, "%d failure(s)\n", failures);
				return 1;
			}
			printf("ok\n");
			return 0;
		}
	}
	fprintf(stderr, "poco_nesting_limits: unknown mode '%s'\n", argv[1]);
	return 2;
}
