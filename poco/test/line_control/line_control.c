#include <poco/poco.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { \
	if (!(test)) { \
		fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test); \
		exit(1); \
	} \
} while (0)

typedef struct Location {
	char file[256];
	long line;
} Location;

static void save_location(Location* target, const char* file, long line)
{
	target->line = line;
	snprintf(target->file, sizeof(target->file), "%s", file != NULL ? file : "");
}

static void diagnostic(void* context, const PocoDiagnostic* report)
{
	save_location(context, report->source_name, report->line);
}

static PocoProgram* compile(PocoVm* vm, const char* source)
{
	PocoProgram* program = NULL;

	if (poco_vm_compile_buffer(vm, "generated.poc", source, strlen(source), &program) != POCO_STATUS_OK) {
		fprintf(stderr, "%s\n", poco_get_last_error(vm));
		exit(1);
	}
	return program;
}

static void preprocessor(PocoVm* vm)
{
	const char source[] =
		"#define ROW 0041\n"
		"#define FILE_TOKEN \"rig\\\\left\\\"hand.ls\"\n"
		"#if 0\n"
		"#line ignored\n"
		"#endif\n"
		"#line ROW FILE_TOKEN\n"
		"int main(void) {\n"
		"  if (__LINE__ != 42 || strcmp(__FILE__, \"rig\\\\left\\\"hand.ls\") != 0) return 1;\n"
		"#line 900\n"
		"  if (__LINE__ != 900 || strcmp(__FILE__, \"rig\\\\left\\\"hand.ls\") != 0) return 2;\n"
		"#line 9 \\\n"
		"      \"other.ls\"\n"
		"  if (__LINE__ != 9 || strcmp(__FILE__, \"other.ls\") != 0) return 3;\n"
		"#line 2147483646 \"\"\n"
		"  return strcmp(__FILE__, \"\") != 0 || __LINE__ != 2147483646;\n"
		"}\n";
	const char* invalid[] = {
		"#line\n", "#line 0\n", "#line -1\n", "#line 0x10\n", "#line 2147483648\n",
		"#line 15 bad\n", "#line 15 \"one.ls\" \"two.ls\"\n", "#line 15 \"abc\\000def\"\n",
	};
	int32_t result = -1;
	PocoProgram* program = compile(vm, source);

	CHECK(poco_vm_run(vm, program, NULL, &result) == POCO_STATUS_OK && result == 0);
	poco_program_destroy(program);
	for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
		CHECK(poco_vm_compile_buffer(vm, "invalid.poc", invalid[i], strlen(invalid[i]),
									 &program) != POCO_STATUS_OK && program == NULL);
		CHECK(strstr(poco_get_last_error(vm), "expected #line") != NULL);
	}
}

static void expect_location(const Location* location, const char* file, long line)
{
	if (strcmp(location->file, file) != 0 || location->line != line) {
		fprintf(stderr, "Expected %s:%ld, got %s:%ld\n", file, line, location->file, location->line);
		exit(1);
	}
}

static void compiler_diagnostics(PocoVm* vm, Location* location)
{
	const char source[] =
		"#line 215 \"arm.ls\"\n"
		"int main(void)\n"
		"{\n"
		"    return unknown;\n"
		"}\n";
	PocoProgram* program = NULL;
	int32_t result;

	CHECK(poco_vm_compile_buffer(vm, "generated.poc", source, sizeof(source) - 1,
								 &program) != POCO_STATUS_OK && program == NULL);
	expect_location(location, "arm.ls", 217);
	CHECK(strstr(poco_get_last_error(vm), "arm.ls near line 217") != NULL);
	CHECK(poco_vm_compile_file(vm, "line_control/physical.poc", &program) == POCO_STATUS_OK);
	CHECK(poco_vm_run(vm, program, NULL, &result) == POCO_STATUS_OK && result == 0);
	poco_program_destroy(program);
}

static void breakpoint(PocoDebugSession* session, void* context)
{
	PocoDebugLocation location;
	Location* target = context;

	CHECK(poco_debug_current_location(session, &location) == POCO_STATUS_OK);
	save_location(target, location.file, location.line);
	CHECK(poco_debug_continue(session) == POCO_STATUS_OK);
}

static void run_fault(PocoProgram* program, int second, Location* reported)
{
	PocoActivation* activation = NULL;
	PocoDebugSession* session = NULL;
	PocoCall* call = NULL;
	PocoCallbackValue result;
	Location paused = {{0}, 0};
	const char* file = second ? "right.ls" : "left.ls";

	CHECK(poco_activation_acquire(program, &activation) == POCO_STATUS_OK);
	CHECK(poco_activation_init(activation) == POCO_STATUS_OK);
	CHECK(poco_debug_attach(activation, breakpoint, &paused, &session) == POCO_STATUS_OK);
	CHECK(poco_debug_add_line_breakpoint(session, 170) == POCO_STATUS_OK);
	CHECK(poco_call_begin(activation, "mapped", &call) == POCO_STATUS_OK);
	CHECK(poco_call_push_int(call, second) == POCO_STATUS_OK);
	CHECK(poco_call_invoke(call, &result) != POCO_STATUS_OK);
	expect_location(reported, file, 170);
	expect_location(&paused, file, 170);
	poco_call_end(call);
	poco_activation_release(activation);
}

static void runtime(PocoVm* vm, Location* reported, int serialized)
{
	const char source[] =
		"int mapped(int second) {\n"
		"    int zero = 0;\n"
		"    if (second) {\n"
		"#line 170 \"right.ls\"\n"
		"        return 1 / zero;\n"
		"    }\n"
		"#line 170 \"left.ls\"\n"
		"    return 2 / zero;\n"
		"}\n";
	PocoProgram* program = compile(vm, source);

	if (serialized) {
		PocoProgram* reopened = NULL;
		FILE* image = tmpfile();

		CHECK(image != NULL);
		CHECK(poco_program_serialize_file(program, POCO_DEBUG_LEVEL_MINIMAL, image) ==
			  POCO_STATUS_OK);
		poco_program_destroy(program);
		rewind(image);
		CHECK(poco_vm_deserialize_file(vm, image, &reopened) == POCO_STATUS_OK);
		fclose(image);
		program = reopened;
	}

	run_fault(program, 0, reported);
	run_fault(program, 1, reported);
	poco_program_destroy(program);
}

int main(int argc, char** argv)
{
	PocoVm* vm = NULL;
	Location reported = {{0}, 0};
	PocoVmOptions options = {0};

	CHECK(argc == 2);
	options.diagnostic_callback = diagnostic;
	options.diagnostic_user_data = &reported;
	CHECK(poco_vm_create(&options, &vm) == POCO_STATUS_OK);
	CHECK(poco_vm_register_standard_library(vm) == POCO_STATUS_OK);
	if (strcmp(argv[1], "preprocessor") == 0) {
		preprocessor(vm);
	} else if (strcmp(argv[1], "diagnostics") == 0) {
		compiler_diagnostics(vm, &reported);
		runtime(vm, &reported, 0);
	} else {
		CHECK(strcmp(argv[1], "serialized") == 0);
		runtime(vm, &reported, 1);
	}
	poco_vm_destroy(vm);
	return 0;
}
