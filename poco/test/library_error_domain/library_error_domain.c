/*
 * An error a library routine detects is named in the words of the library
 * that detected it.  A host links its own get_errtext for its own codes (as
 * Animator does, where -2 is "out of memory"), but Poco's standard library
 * reports Poco's codes (-2 is a NULL pointer) whatever the host: those are
 * named from Poco's table, a host routine's from the host's.
 */
#include <poco/poco.h>

#include <stdio.h>
#include <string.h>

/* The host's table, which a host links in place of Poco's fallback. */
size_t get_errtext(int err, char* buf);
size_t get_errtext(int err, char* buf)
{
	sprintf(buf, "host error %d", err);
	return strlen(buf);
}

/* libpoco's slot for the running routine's error. */
int* poco_active_builtin_error(void);

static int host_fail(void)
{
	return *poco_active_builtin_error() = -2;
}

static const PocoBinding host_bindings[] = {
	{"int host_fail(void);", (PocoNativeFunction)host_fail, NULL, 0},
};
static const PocoLibrary host_library = {
	"test.host", host_bindings, sizeof(host_bindings) / sizeof(host_bindings[0]), NULL, NULL, NULL,
};

static const char source[] = "int standard_tick(void)\n"
							 "{\n"
							 "\tsprintf(NULL, \"x\");\n"
							 "\treturn 0;\n"
							 "}\n"
							 "\n"
							 "int host_tick(void)\n"
							 "{\n"
							 "\thost_fail();\n"
							 "\treturn 0;\n"
							 "}\n";

static int failures;
static char reported[512];

static void record(void* user_data, const PocoDiagnostic* diagnostic)
{
	(void)user_data;
	snprintf(reported, sizeof(reported), "%s",
			 diagnostic->message != NULL ? diagnostic->message : "(null)");
}

static void expect(PocoProgram* program, const char* function, const char* message)
{
	PocoActivation* activation = NULL;
	PocoCall* call = NULL;
	PocoCallbackValue result;

	reported[0] = '\0';
	if (poco_activation_acquire(program, &activation) != POCO_STATUS_OK ||
		poco_activation_init(activation) != POCO_STATUS_OK ||
		poco_call_begin(activation, function, &call) != POCO_STATUS_OK) {
		fprintf(stderr, "library_error_domain: %s: cannot call\n", function);
		++failures;
	} else if (poco_call_invoke(call, &result) == POCO_STATUS_OK) {
		fprintf(stderr, "library_error_domain: %s: call succeeded\n", function);
		++failures;
	} else if (strcmp(reported, message) != 0) {
		fprintf(stderr, "library_error_domain: %s: reported \"%s\"\n"
						"                      expected \"%s\"\n",
				function, reported, message);
		++failures;
	}
	poco_call_end(call);
	poco_activation_release(activation);
}

int main(void)
{
	PocoVm* vm = NULL;
	PocoVmOptions options = {0};
	PocoProgram* program = NULL;

	options.diagnostic_callback = record;
	if (poco_vm_create(&options, &vm) != POCO_STATUS_OK ||
		poco_vm_register_standard_library(vm) != POCO_STATUS_OK ||
		poco_vm_register_library(vm, &host_library) != POCO_STATUS_OK) {
		fprintf(stderr, "library_error_domain: create VM\n");
		return 1;
	}
	if (poco_vm_compile_buffer(vm, "domain.poc", source, strlen(source), &program) !=
		POCO_STATUS_OK) {
		fprintf(stderr, "library_error_domain: compile: %s\n", poco_get_last_error(vm));
		poco_vm_destroy(vm);
		return 1;
	}
	/* Poco's sprintf reports Poco's -2 */
	expect(program, "standard_tick",
		   "Trying to use a NULL pointer (in standard_tick, detected by sprintf())");
	/* the host's routine reports the host's -2 */
	expect(program, "host_tick", "host error -2 (in host_tick, detected by host_fail())");
	poco_program_destroy(program);
	poco_vm_destroy(vm);
	return failures != 0 ? 1 : 0;
}
