#include <poco/poco.h>

#include <stddef.h>

/* Asks the host for one service during initialize and reports what came
 * back.  The service's shape is private to the fixture host: a single int. */
static const int* service_answer;

static int service_fixture_answer(void)
{
	return service_answer != NULL ? *service_answer : -1;
}

static PocoStatus service_fixture_initialize(const PocoModuleHost* host, void** out_module_data)
{
	if (host == NULL || out_module_data == NULL || host->get_service == NULL) {
		return POCO_STATUS_INTERNAL_ERROR;
	}
	service_answer = host->get_service(host, "poco.fixture.service", 7u);
	*out_module_data = NULL;
	return POCO_STATUS_OK;
}

static void service_fixture_cleanup(void* module_data)
{
	(void)module_data;
	service_answer = NULL;
}

static const PocoBinding service_fixture_bindings[] = {
	{"int ServiceAnswer(void);", (PocoNativeFunction)service_fixture_answer, NULL, 0},
};

static const PocoLibrary service_fixture_library = {
	"service-fixture",
	service_fixture_bindings,
	sizeof(service_fixture_bindings) / sizeof(service_fixture_bindings[0]),
	NULL,
	NULL,
	NULL,
};

static const PocoModuleDescriptor service_fixture_module = {
	POCO_MODULE_ABI_VERSION,	"service-fixture",		 &service_fixture_library,
	service_fixture_initialize, service_fixture_cleanup,
};

POCO_MODULE_EXPORT const PocoModuleDescriptor* poco_module_get(void)
{
	return &service_fixture_module;
}
