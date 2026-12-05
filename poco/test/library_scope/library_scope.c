/*
 * Library scope: by default a top-level named call cleans up every library
 * when it returns, which frees whatever the script allocated.  An activation
 * set to POCO_LIBRARY_SCOPE_ACTIVATION initialises its libraries once and
 * cleans them up only at reset or release, so script state survives between
 * the host's calls.  A counting host library observes each init and cleanup.
 */
#include <poco/poco.h>

#include <stdint.h>
#include <stdio.h>

#ifndef POCO_LIBRARY_SCOPE_FIXTURE_DIR
#error "POCO_LIBRARY_SCOPE_FIXTURE_DIR must name the library-scope fixture directory"
#endif

static int init_count;
static int cleanup_count;
static int failures;

static void check(int condition, const char* test, const char* context)
{
	if (!condition) {
		fprintf(stderr, "poco_library_scope: %s: %s\n", test, context);
		++failures;
	}
}

static PocoStatus count_initialize(PocoLibrary* library)
{
	(void)library;
	++init_count;
	return POCO_STATUS_OK;
}

static void count_cleanup(PocoLibrary* library)
{
	(void)library;
	++cleanup_count;
}

static int host_cleanups(void)
{
	return cleanup_count;
}

typedef struct Fixture {
	PocoVm* vm;
	PocoProgram* program;
	PocoActivation* activation;
} Fixture;

static int fixture_open(Fixture* fixture, const char* test)
{
	static const PocoBinding bindings[] = {
		{"int host_cleanups();", (PocoNativeFunction)host_cleanups, NULL, 0},
	};
	static const PocoLibrary library = {
		"test.library_scope", bindings,      sizeof(bindings) / sizeof(bindings[0]),
		count_initialize,     count_cleanup, NULL,
	};
	char path[1024];

	fixture->vm = NULL;
	fixture->program = NULL;
	fixture->activation = NULL;
	init_count = 0;
	cleanup_count = 0;
	if (snprintf(path, sizeof(path), "%s/library_scope.poc", POCO_LIBRARY_SCOPE_FIXTURE_DIR) >=
		(int)sizeof(path)) {
		check(0, test, "fixture path fits");
		return 0;
	}
	if (poco_vm_create(NULL, &fixture->vm) != POCO_STATUS_OK ||
		poco_vm_register_standard_library(fixture->vm) != POCO_STATUS_OK ||
		poco_vm_register_library(fixture->vm, &library) != POCO_STATUS_OK ||
		poco_vm_compile_file(fixture->vm, path, &fixture->program) != POCO_STATUS_OK ||
		poco_activation_acquire(fixture->program, &fixture->activation) != POCO_STATUS_OK) {
		check(0, test, "set up VM, program and activation");
		return 0;
	}
	return 1;
}

static void fixture_close(Fixture* fixture)
{
	poco_activation_release(fixture->activation);
	poco_program_destroy(fixture->program);
	poco_vm_destroy(fixture->vm);
}

/* Invoke a named function taking zero or one int argument; returns the status. */
static PocoStatus call_int(PocoActivation* activation, const char* name, int argument_count,
						   int argument, int* out_value)
{
	PocoCall* call = NULL;
	PocoCallbackValue result;
	PocoStatus status;

	*out_value = -1;
	status = poco_call_begin(activation, name, &call);
	if (status == POCO_STATUS_OK && argument_count > 0) {
		status = poco_call_push_int(call, argument);
	}
	if (status == POCO_STATUS_OK) {
		status = poco_call_invoke(call, &result);
		if (status == POCO_STATUS_OK && result.kind == POCO_CALLBACK_VALUE_INT) {
			*out_value = result.value.int_value;
		}
	}
	poco_call_end(call);
	return status;
}

static void library_scope_default_cleans_up_after_each_top_level_call(void)
{
	const char* test = "library_scope_default_cleans_up_after_each_top_level_call";
	Fixture fixture;
	int32_t main_result = -1;
	int value;

	if (!fixture_open(&fixture, test)) {
		return;
	}
	check(poco_activation_run(fixture.activation, NULL, &main_result) == POCO_STATUS_OK &&
			  main_result == 7,
		  test, "run main");
	check(init_count == 1 && cleanup_count == 1, test, "run cleans up when main returns");
	check(call_int(fixture.activation, "bump", 0, 0, &value) == POCO_STATUS_OK && value == 8, test,
		  "first named call");
	check(init_count == 2 && cleanup_count == 2, test, "first named call cleans up");
	check(call_int(fixture.activation, "keep_block", 1, 55, &value) == POCO_STATUS_OK && value == 1,
		  test, "allocate a script block");
	check(init_count == 3 && cleanup_count == 3, test, "allocating call cleans up");
	check(call_int(fixture.activation, "release_kept", 0, 0, &value) != POCO_STATUS_OK, test,
		  "the block was already freed by the previous call's cleanup");
	fixture_close(&fixture);
}

static void library_scope_activation_keeps_script_malloc_across_named_calls(void)
{
	const char* test = "library_scope_activation_keeps_script_malloc_across_named_calls";
	Fixture fixture;
	int value;

	if (!fixture_open(&fixture, test)) {
		return;
	}
	check(poco_activation_set_library_scope(fixture.activation, POCO_LIBRARY_SCOPE_ACTIVATION) ==
			  POCO_STATUS_OK,
		  test, "set activation scope");
	check(poco_activation_run(fixture.activation, NULL, NULL) == POCO_STATUS_OK, test, "run main");
	check(call_int(fixture.activation, "keep_block", 1, 1234, &value) == POCO_STATUS_OK &&
			  value == 1,
		  test, "allocate a script block");
	check(call_int(fixture.activation, "read_kept", 0, 0, &value) == POCO_STATUS_OK &&
			  value == 1234,
		  test, "a later call reads the block");
	check(call_int(fixture.activation, "release_kept", 0, 0, &value) == POCO_STATUS_OK &&
			  value == 1,
		  test, "a later call frees the block");
	check(init_count == 1 && cleanup_count == 0, test, "libraries initialised once, never cleaned");
	check(call_int(fixture.activation, "cleanups_seen", 0, 0, &value) == POCO_STATUS_OK &&
			  value == 0,
		  test, "script sees no cleanup either");
	fixture_close(&fixture);
}

static void library_scope_activation_cleans_up_once_at_release(void)
{
	const char* test = "library_scope_activation_cleans_up_once_at_release";
	Fixture fixture;
	int value;
	int index;

	if (!fixture_open(&fixture, test)) {
		return;
	}
	check(poco_activation_set_library_scope(fixture.activation, POCO_LIBRARY_SCOPE_ACTIVATION) ==
			  POCO_STATUS_OK,
		  test, "set activation scope");
	check(poco_activation_run(fixture.activation, NULL, NULL) == POCO_STATUS_OK, test, "run main");
	check(call_int(fixture.activation, "keep_block", 1, 9, &value) == POCO_STATUS_OK, test,
		  "allocate a block left for release to free");
	for (index = 0; index < 3; ++index) {
		check(call_int(fixture.activation, "bump", 0, 0, &value) == POCO_STATUS_OK &&
				  value == 8 + index,
			  test, "named call");
	}
	check(init_count == 1 && cleanup_count == 0, test, "no cleanup between calls");
	poco_activation_release(fixture.activation);
	fixture.activation = NULL;
	check(init_count == 1 && cleanup_count == 1, test, "release cleans up exactly once");
	fixture_close(&fixture);
}

static void library_scope_activation_cleans_up_at_reset_and_reinitialises(void)
{
	const char* test = "library_scope_activation_cleans_up_at_reset_and_reinitialises";
	Fixture fixture;
	int32_t main_result = -1;
	int value;

	if (!fixture_open(&fixture, test)) {
		return;
	}
	check(poco_activation_set_library_scope(fixture.activation, POCO_LIBRARY_SCOPE_ACTIVATION) ==
			  POCO_STATUS_OK,
		  test, "set activation scope");
	check(poco_activation_run(fixture.activation, NULL, NULL) == POCO_STATUS_OK, test, "run main");
	check(call_int(fixture.activation, "keep_block", 1, 5, &value) == POCO_STATUS_OK, test,
		  "allocate a block");
	check(poco_activation_reset(fixture.activation) == POCO_STATUS_OK, test, "reset");
	check(init_count == 1 && cleanup_count == 1, test, "reset cleans up once");
	check(poco_activation_reset(fixture.activation) == POCO_STATUS_OK && cleanup_count == 1, test,
		  "a second reset does not clean up again");
	check(poco_activation_run(fixture.activation, NULL, &main_result) == POCO_STATUS_OK &&
			  main_result == 7,
		  test, "run main again");
	check(init_count == 2 && cleanup_count == 1, test, "run reinitialises the libraries");
	check(call_int(fixture.activation, "read_counter", 0, 0, &value) == POCO_STATUS_OK &&
			  value == 7,
		  test, "named call after rerun");
	check(call_int(fixture.activation, "keep_block", 1, 6, &value) == POCO_STATUS_OK &&
			  call_int(fixture.activation, "read_kept", 0, 0, &value) == POCO_STATUS_OK &&
			  value == 6,
		  test, "reinitialised memory library allocates and keeps blocks");
	check(init_count == 2 && cleanup_count == 1, test, "still no cleanup between calls");
	poco_activation_release(fixture.activation);
	fixture.activation = NULL;
	check(cleanup_count == 2, test, "release cleans up the second initialisation");
	fixture_close(&fixture);
}

static void named_call_after_activation_run_sees_globals_set_by_main(void)
{
	const char* test = "named_call_after_activation_run_sees_globals_set_by_main";
	int scope;

	for (scope = 0; scope < 2; ++scope) {
		Fixture fixture;
		int value;

		if (!fixture_open(&fixture, test)) {
			return;
		}
		check(poco_activation_set_library_scope(
				  fixture.activation, scope == 0 ? POCO_LIBRARY_SCOPE_CALL
												 : POCO_LIBRARY_SCOPE_ACTIVATION) == POCO_STATUS_OK,
			  test, "set scope");
		check(call_int(fixture.activation, "read_counter", 0, 0, &value) == POCO_STATUS_OK &&
				  value == 0,
			  test, "before any run, globals are zero: named calls do not auto-init");
		check(poco_activation_reset(fixture.activation) == POCO_STATUS_OK, test, "reset");
		check(poco_activation_run(fixture.activation, NULL, NULL) == POCO_STATUS_OK, test,
			  "run global init and main");
		/* poco_activation_run marks the activation as needing a reset before
		 * another run; named calls are still accepted against its globals. */
		check(poco_activation_run(fixture.activation, NULL, NULL) == POCO_STATUS_PARAMETER_RANGE,
			  test, "second run without reset is refused");
		check(call_int(fixture.activation, "read_counter", 0, 0, &value) == POCO_STATUS_OK &&
				  value == 7,
			  test, "named call sees the global main set");
		check(call_int(fixture.activation, "bump", 0, 0, &value) == POCO_STATUS_OK && value == 8,
			  test, "named call updates it");
		check(call_int(fixture.activation, "read_counter", 0, 0, &value) == POCO_STATUS_OK &&
				  value == 8,
			  test, "the next named call sees the update");
		fixture_close(&fixture);
	}
}

static void library_scope_setting_survives_reset(void)
{
	const char* test = "library_scope_setting_survives_reset";
	Fixture fixture;
	int value;

	check(poco_activation_set_library_scope(NULL, POCO_LIBRARY_SCOPE_ACTIVATION) ==
			  POCO_STATUS_NULL_REFERENCE,
		  test, "null activation is rejected");
	if (!fixture_open(&fixture, test)) {
		return;
	}
	check(poco_activation_set_library_scope(fixture.activation, (PocoLibraryScope)2) ==
			  POCO_STATUS_PARAMETER_RANGE,
		  test, "unknown scope is rejected");
	check(poco_activation_set_library_scope(fixture.activation, POCO_LIBRARY_SCOPE_ACTIVATION) ==
			  POCO_STATUS_OK,
		  test, "set activation scope");
	check(poco_activation_run(fixture.activation, NULL, NULL) == POCO_STATUS_OK, test, "run main");
	check(poco_activation_reset(fixture.activation) == POCO_STATUS_OK, test, "reset");
	check(poco_activation_run(fixture.activation, NULL, NULL) == POCO_STATUS_OK, test,
		  "run main after reset");
	check(call_int(fixture.activation, "bump", 0, 0, &value) == POCO_STATUS_OK, test,
		  "named call after reset");
	check(init_count == 2 && cleanup_count == 1, test,
		  "after reset, run and call still keep the libraries initialised");

	check(poco_activation_set_library_scope(fixture.activation, POCO_LIBRARY_SCOPE_CALL) ==
			  POCO_STATUS_OK,
		  test, "switch back to call scope");
	check(call_int(fixture.activation, "bump", 0, 0, &value) == POCO_STATUS_OK, test,
		  "named call in call scope");
	check(cleanup_count == 2, test, "call scope cleans up when the call returns");
	fixture_close(&fixture);
}

int main(void)
{
	library_scope_default_cleans_up_after_each_top_level_call();
	library_scope_activation_keeps_script_malloc_across_named_calls();
	library_scope_activation_cleans_up_once_at_release();
	library_scope_activation_cleans_up_at_reset_and_reinitialises();
	named_call_after_activation_run_sees_globals_set_by_main();
	library_scope_setting_survives_reset();
	if (failures != 0) {
		fprintf(stderr, "poco_library_scope: %d failure(s)\n", failures);
		return 1;
	}
	printf("poco_library_scope: ok\n");
	return 0;
}
