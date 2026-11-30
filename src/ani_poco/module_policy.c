#include <poco/poco.h>

#include "jimk.h"
#include "ani_poco_adapter.h"

/* The Animator bindings report through the running activation now
 * (src/ani_poco/ani_builtin_err.h), so no host-owned global slot is needed. */

/* This Animator-private fallback remains invisible to Poco core. */
extern void animhost_ensure_pocolib(void);

static PocoStatus install_legacy_poe_policy(void* user_data, const PocoModuleInfo* module)
{
	(void)user_data;
	if (module == NULL || module->resolved_path == NULL) {
		return POCO_STATUS_NULL_REFERENCE;
	}

	animhost_ensure_pocolib();
	return POCO_STATUS_OK;
}

/* Generic modules reach Animator only through services registered by name
 * and ABI version (ani_poco_services.h). */
static const void* find_registered_service(const PocoModuleHost* host, const char* service_name,
										   uint32_t service_abi_version)
{
	(void)host;
	return ani_poco_find_service(service_name, service_abi_version);
}

static const PocoModuleHooks legacy_poe_module_hooks = {
	.on_load = install_legacy_poe_policy,
	.on_unload = NULL,
	.user_data = NULL,
	.allow_legacy_poe = 1,
	.get_service = find_registered_service,
};

void ani_poco_configure_legacy_poe(PocoVmOptions* options)
{
	if (options != NULL) {
		options->module_hooks = &legacy_poe_module_hooks;
	}
}
