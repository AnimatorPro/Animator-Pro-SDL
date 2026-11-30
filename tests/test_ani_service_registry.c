/**
 * test_ani_service_registry.c - Animator's registry of host services offered
 * to generic Poco native modules (src/ani_poco/service_registry.c).
 */

#include "minunit.h"

#include "ani_poco_services.h"

static const int view_table = 1;
static const int other_table = 2;

static void test_setup(void)
{
	ani_poco_unregister_service("ani.test.view");
	ani_poco_unregister_service("ani.test.other");
}

static void test_teardown(void)
{
	test_setup();
}

MU_TEST(ani_service_registry_returns_registered_table_for_matching_abi)
{
	mu_assert_int_eq(0, ani_poco_register_service("ani.test.view", 3u, &view_table));
	mu_assert_int_eq(0, ani_poco_register_service("ani.test.other", 1u, &other_table));
	mu_check(ani_poco_find_service("ani.test.view", 3u) == &view_table);
	mu_check(ani_poco_find_service("ani.test.other", 1u) == &other_table);

	/* Registering a name again replaces its entry. */
	mu_assert_int_eq(0, ani_poco_register_service("ani.test.view", 4u, &other_table));
	mu_check(ani_poco_find_service("ani.test.view", 4u) == &other_table);
	mu_check(ani_poco_find_service("ani.test.view", 3u) == NULL);
}

MU_TEST(ani_service_registry_returns_null_for_unknown_name_or_wrong_abi)
{
	mu_assert_int_eq(0, ani_poco_register_service("ani.test.view", 3u, &view_table));
	mu_check(ani_poco_find_service("ani.test.missing", 3u) == NULL);
	mu_check(ani_poco_find_service("ani.test.view", 2u) == NULL);
	mu_check(ani_poco_find_service("ani.test.view", 4u) == NULL);
	mu_check(ani_poco_find_service(NULL, 3u) == NULL);

	ani_poco_unregister_service("ani.test.view");
	mu_check(ani_poco_find_service("ani.test.view", 3u) == NULL);

	/* Invalid registrations are refused rather than stored. */
	mu_check(ani_poco_register_service(NULL, 1u, &view_table) != 0);
	mu_check(ani_poco_register_service("ani.test.view", 1u, NULL) != 0);
	mu_check(ani_poco_find_service("ani.test.view", 1u) == NULL);
}

MU_TEST_SUITE(ani_service_registry_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(ani_service_registry_returns_registered_table_for_matching_abi);
	MU_RUN_TEST(ani_service_registry_returns_null_for_unknown_name_or_wrong_abi);
}

int main(void)
{
	MU_RUN_SUITE(ani_service_registry_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
