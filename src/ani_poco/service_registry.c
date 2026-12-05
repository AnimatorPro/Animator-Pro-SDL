#include "ani_poco_services.h"

#include <stddef.h>
#include <string.h>

#define ANI_POCO_SERVICE_CAPACITY 16
#define ANI_POCO_SERVICE_NAME_MAX 64

typedef struct AniPocoService {
	char name[ANI_POCO_SERVICE_NAME_MAX];
	uint32_t abi_version;
	const void* table;
} AniPocoService;

static AniPocoService services[ANI_POCO_SERVICE_CAPACITY];

static AniPocoService* find_entry(const char* name)
{
	size_t index;

	for (index = 0; index < ANI_POCO_SERVICE_CAPACITY; ++index) {
		if (services[index].table != NULL && strcmp(services[index].name, name) == 0) {
			return &services[index];
		}
	}
	return NULL;
}

int ani_poco_register_service(const char* name, uint32_t abi_version, const void* table)
{
	AniPocoService* entry;
	size_t length;
	size_t index;

	if (name == NULL || table == NULL) {
		return -1;
	}
	length = strlen(name);
	if (length == 0 || length >= ANI_POCO_SERVICE_NAME_MAX) {
		return -1;
	}
	entry = find_entry(name);
	for (index = 0; entry == NULL && index < ANI_POCO_SERVICE_CAPACITY; ++index) {
		if (services[index].table == NULL) {
			entry = &services[index];
		}
	}
	if (entry == NULL) {
		return -1;
	}
	memcpy(entry->name, name, length + 1);
	entry->abi_version = abi_version;
	entry->table = table;
	return 0;
}

void ani_poco_unregister_service(const char* name)
{
	AniPocoService* entry;

	if (name == NULL) {
		return;
	}
	entry = find_entry(name);
	if (entry != NULL) {
		memset(entry, 0, sizeof(*entry));
	}
}

const void* ani_poco_find_service(const char* name, uint32_t abi_version)
{
	const AniPocoService* entry;

	if (name == NULL) {
		return NULL;
	}
	entry = find_entry(name);
	if (entry == NULL || entry->abi_version != abi_version) {
		return NULL;
	}
	return entry->table;
}
