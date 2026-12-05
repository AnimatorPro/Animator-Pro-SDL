/*
 * Drives poco_service_module.poe through a VM whose module hooks may or may
 * not supply get_service, and checks what the module's initialize saw.
 * argv[1] picks the case so each one is its own CTest entry.
 */
#include <poco/poco.h>

#include <stdio.h>
#include <string.h>

#define SERVICE_ANSWER 1234

typedef struct ServiceState {
	int calls;
	char name[64];
	uint32_t abi;
	const PocoModuleHost* host;
	void* seen_user_data;
	int load_count;
} ServiceState;

static const int service_table = SERVICE_ANSWER;

static int check(int condition, const char* message)
{
	if (!condition) {
		fprintf(stderr, "poco_module_service_host: %s\n", message);
		return 0;
	}
	return 1;
}

static const void* host_get_service(const PocoModuleHost* host, const char* service_name,
									uint32_t service_abi_version)
{
	ServiceState* state;

	if (host == NULL || host->user_data == NULL) {
		return NULL;
	}
	state = host->user_data;
	++state->calls;
	state->host = host;
	state->seen_user_data = host->user_data;
	state->abi = service_abi_version;
	if (service_name != NULL) {
		snprintf(state->name, sizeof(state->name), "%s", service_name);
	}
	return &service_table;
}

static PocoStatus host_on_load(void* user_data, const PocoModuleInfo* module)
{
	(void)module;
	++((ServiceState*)user_data)->load_count;
	return POCO_STATUS_OK;
}

/* Compiles and runs service.poc, returning the module's ServiceAnswer(). */
static int run_service_script(const PocoModuleHooks* hooks, int32_t* out_result)
{
	PocoVmOptions vm_options = {
		.module_hooks = hooks,
	};
	PocoVm* vm = NULL;
	PocoProgram* program = NULL;
	char script_path[1024];
	int ok = 1;

	*out_result = 0;
	if (snprintf(script_path, sizeof(script_path), "%s/service.poc",
				 POCO_MODULE_SERVICE_FIXTURE_DIR) >= (int)sizeof(script_path)) {
		return check(0, "fixture path fits");
	}
	ok &= check(poco_vm_create(&vm_options, &vm) == POCO_STATUS_OK, "create VM");
	if (ok) {
		ok &= check(poco_vm_compile_file(vm, script_path, &program) == POCO_STATUS_OK,
					"compile service.poc");
	}
	if (ok) {
		ok &= check(poco_vm_run(vm, program, NULL, out_result) == POCO_STATUS_OK,
					"run service.poc");
	}
	poco_program_destroy(program);
	poco_vm_destroy(vm);
	return ok;
}

static int module_get_service_returns_null_without_a_host_hook(void)
{
	ServiceState state = {0};
	PocoModuleHooks load_only = {0};
	int32_t result = 0;
	int ok = 1;

	ok &= run_service_script(NULL, &result);
	ok &= check(result == -1, "no hooks: get_service returns NULL");

	load_only.on_load = host_on_load;
	load_only.user_data = &state;
	ok &= run_service_script(&load_only, &result);
	ok &= check(result == -1, "hooks without get_service: get_service returns NULL");
	ok &= check(state.load_count == 1 && state.calls == 0, "on_load ran, no service lookup");
	return ok;
}

static int module_get_service_forwards_name_and_abi_to_the_host_hook(void)
{
	ServiceState state = {0};
	PocoModuleHooks hooks = {0};
	int32_t result = 0;
	int ok = 1;

	/* get_service alone, with no on_load or on_unload, must still forward. */
	hooks.get_service = host_get_service;
	hooks.user_data = &state;
	ok &= run_service_script(&hooks, &result);
	ok &= check(state.calls == 1, "host hook called once");
	ok &= check(strcmp(state.name, "poco.fixture.service") == 0, "service name forwarded");
	ok &= check(state.abi == 7u, "requested ABI forwarded untouched");
	ok &= check(result == SERVICE_ANSWER, "module received the host's table");
	return ok;
}

static int module_get_service_passes_hook_user_data(void)
{
	ServiceState state = {0};
	PocoModuleHooks hooks = {0};
	int32_t result = 0;
	int ok = 1;

	hooks.on_load = host_on_load;
	hooks.get_service = host_get_service;
	hooks.user_data = &state;
	ok &= run_service_script(&hooks, &result);
	ok &= check(state.calls == 1, "host hook called once");
	ok &= check(state.seen_user_data == &state, "host user_data is the hooks' user_data");
	ok &= check(state.host != NULL, "hook received a host");
	ok &= check(result == SERVICE_ANSWER, "module received the host's table");
	return ok;
}

int main(int argc, char** argv)
{
	const char* name = argc > 1 ? argv[1] : "";

	if (strcmp(name, "module_get_service_returns_null_without_a_host_hook") == 0) {
		return module_get_service_returns_null_without_a_host_hook() ? 0 : 1;
	}
	if (strcmp(name, "module_get_service_forwards_name_and_abi_to_the_host_hook") == 0) {
		return module_get_service_forwards_name_and_abi_to_the_host_hook() ? 0 : 1;
	}
	if (strcmp(name, "module_get_service_passes_hook_user_data") == 0) {
		return module_get_service_passes_hook_user_data() ? 0 : 1;
	}
	fprintf(stderr, "poco_module_service_host: unknown case '%s'\n", name);
	return 2;
}
