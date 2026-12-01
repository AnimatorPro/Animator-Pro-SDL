/*
 * Host services Animator offers to generic Poco native modules.
 *
 * A module asks for a service by name and ABI version through
 * PocoModuleHost.get_service, during its initialize or later through the
 * host it kept.  Animator answers from
 * this registry: a service is visible only while registered, and only to a
 * request for exactly the ABI version it was registered with.
 */
#ifndef ANI_POCO_SERVICES_H
#define ANI_POCO_SERVICES_H

#include <stdint.h>

/* Publish table under name for requests of exactly abi_version.  Registering
 * a name again replaces its entry.  The name is copied; the table must stay
 * valid until it is unregistered.  Returns 0, or -1 for a NULL or over-long
 * name, a NULL table, or a full registry. */
int ani_poco_register_service(const char* name, uint32_t abi_version, const void* table);

/* Withdraw the service registered under name.  Unknown names are ignored. */
void ani_poco_unregister_service(const char* name);

/* The table registered under name for abi_version, or NULL when the name is
 * unknown or registered with a different ABI version. */
const void* ani_poco_find_service(const char* name, uint32_t abi_version);

#endif /* ANI_POCO_SERVICES_H */
