/* test_objpaint.c - objpaint.poe without Animator: the descriptor, the
 * builtins called through its binding table, and the view-service hookup
 * against a fake host.  Later work adds its cases here. */
#include "minunit.h"

#include <stdio.h>
#include <string.h>

#include "op_module.h"
#include "smode.h"

/*----------------------------------------------------------------------------
 * A fake host and view service
 *--------------------------------------------------------------------------*/

static struct {
	int service_requests;
	bool serve;
	int set_ops_calls;
	const AniModeViewOps* ops;
	void* ud;
} host_seen;

static Errcode fake_set_ops(const AniModeViewOps* ops, void* ud)
{
	host_seen.set_ops_calls++;
	host_seen.ops = ops;
	host_seen.ud = ud;
	return Success;
}

static void fake_get_view_rect(int view, Rectangle* out)
{
	(void)view;
	memset(out, 0, sizeof(*out));
}

static const AniModeViewService fake_service = {
	SMODE_VIEW_SERVICE_ABI,
	fake_set_ops,
	fake_get_view_rect,
};

static const void* fake_get_service(const PocoModuleHost* host, const char* name, uint32_t abi)
{
	(void)host;
	host_seen.service_requests++;
	if (host_seen.serve && strcmp(name, SMODE_VIEW_SERVICE_NAME) == 0 &&
		abi == SMODE_VIEW_SERVICE_ABI) {
		return &fake_service;
	}
	return NULL;
}

static PocoModuleHost fake_host = {
	POCO_MODULE_HOST_ABI_VERSION,
	NULL,
	NULL,
	fake_get_service,
};

static const PocoModuleDescriptor* desc;
static void* module_data;

static void test_setup(void)
{
	memset(&host_seen, 0, sizeof(host_seen));
	desc = poco_module_get();
	module_data = NULL;
	if (desc != NULL && desc->initialize != NULL) {
		desc->initialize(&fake_host, &module_data);
	}
}

static void test_teardown(void)
{
	if (desc != NULL && desc->cleanup != NULL) {
		desc->cleanup(module_data);
	}
}

/* The binding whose prototype names fn, NULL if there is none. */
static PocoNativeFunction binding(const char* fn)
{
	size_t i;
	size_t n = strlen(fn);

	for (i = 0; i < desc->library->binding_count; i++) {
		const char* p = strstr(desc->library->bindings[i].prototype, fn);
		if (p != NULL && p[n] == '(') {
			return desc->library->bindings[i].function;
		}
	}
	return NULL;
}

typedef int (*IntVoidFn)(void);
typedef int (*ProbeFn)(void* s, int x, int y);

/*----------------------------------------------------------------------------
 * Tests
 *--------------------------------------------------------------------------*/

MU_TEST(objpaint_host_independent_test_executable_runs)
{
	mu_check(desc != NULL);
	mu_check(desc->abi_version == POCO_MODULE_ABI_VERSION);
	mu_check(desc->library != NULL);
	mu_check(strcmp(desc->library->identity, OBJPAINT_LIBRARY_NAME) == 0);
	mu_check(desc->initialize != NULL && desc->cleanup != NULL);
	/* initialize asks for nothing: no session exists while a script loads */
	mu_assert_int_eq(0, host_seen.service_requests);
}

MU_TEST(module_version_builtin_answers_through_the_binding_table)
{
	IntVoidFn version = (IntVoidFn)binding("ObjModuleVersion");

	mu_check(version != NULL);
	mu_assert_int_eq(OBJPAINT_MODULE_VERSION, version());
}

MU_TEST(probe_pixel_of_no_screen_is_minus_one)
{
	ProbeFn probe = (ProbeFn)binding("ObjProbePixel");

	mu_check(probe != NULL);
	mu_assert_int_eq(-1, probe(NULL, 0, 0));
}

MU_TEST(attach_without_the_service_registers_nothing)
{
	IntVoidFn attach = (IntVoidFn)binding("ObjViewAttach");

	mu_check(attach != NULL);
	mu_assert_int_eq(0, attach());
	mu_assert_int_eq(1, host_seen.service_requests);
	mu_assert_int_eq(0, host_seen.set_ops_calls);
}

MU_TEST(attach_with_the_service_registers_a_full_ops_table)
{
	IntVoidFn attach = (IntVoidFn)binding("ObjViewAttach");
	const AniModeViewOps* ops;

	host_seen.serve = true;
	mu_assert_int_eq(1, attach());
	mu_assert_int_eq(1, host_seen.set_ops_calls);
	ops = host_seen.ops;
	mu_check(ops != NULL);
	mu_check(ops->render != NULL && ops->render_index != NULL && ops->stroke_begin != NULL &&
			 ops->stroke_bake != NULL && ops->pick_index != NULL &&
			 ops->brush_footprint != NULL && ops->texture_changed != NULL &&
			 ops->frame_changed != NULL);
	/* the stubs do nothing harmful */
	mu_assert_int_eq(-1, ops->pick_index(host_seen.ud, 0, 1, 1));
	mu_check(!ops->stroke_begin(host_seen.ud, 1, 1, NULL));
	mu_assert_int_eq(0, ops->stroke_bake(host_seen.ud, NULL, NULL, NULL, NULL, NULL, 0));
	mu_assert_int_eq(0, ops->brush_footprint(host_seen.ud, 0, 0, 0, NULL, 0, 0, 0, 0, NULL, 0));
}

MU_TEST(stub_render_fills_the_view_with_the_surround)
{
	IntVoidFn attach = (IntVoidFn)binding("ObjViewAttach");
	uint32_t px[3 * 2 + 1];
	AniModeDirect out;
	int i;

	host_seen.serve = true;
	mu_assert_int_eq(1, attach());
	for (i = 0; i < 7; i++) {
		px[i] = 0xdeadbeefu;
	}
	out.pixels = px;
	out.pitch = 3;
	out.width = 3;
	out.height = 2;
	host_seen.ops->render(host_seen.ud, SMODE_VIEW_PROXY, SMODE_VIEW_PROXY, &out, NULL, 0);
	for (i = 0; i < 6; i++) {
		mu_check(px[i] == SMODE_SURROUND_RGB);
	}
	mu_check(px[6] == 0xdeadbeefu);
}

MU_TEST(cleanup_withdraws_ops_it_registered)
{
	IntVoidFn attach = (IntVoidFn)binding("ObjViewAttach");

	host_seen.serve = true;
	mu_assert_int_eq(1, attach());
	desc->cleanup(module_data);
	mu_assert_int_eq(2, host_seen.set_ops_calls);
	mu_check(host_seen.ops == NULL);
	/* load it again for teardown's cleanup, which has nothing to withdraw */
	desc->initialize(&fake_host, &module_data);
}

MU_TEST_SUITE(objpaint_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(objpaint_host_independent_test_executable_runs);
	MU_RUN_TEST(module_version_builtin_answers_through_the_binding_table);
	MU_RUN_TEST(probe_pixel_of_no_screen_is_minus_one);
	MU_RUN_TEST(attach_without_the_service_registers_nothing);
	MU_RUN_TEST(attach_with_the_service_registers_a_full_ops_table);
	MU_RUN_TEST(stub_render_fills_the_view_with_the_surround);
	MU_RUN_TEST(cleanup_withdraws_ops_it_registered);
}

int test_obj_run(void);   /* test_obj.c */
int test_image_run(void); /* test_image.c */
int test_quant_run(void); /* test_quant.c */
int test_frames_run(void); /* test_frames.c */
int test_view_run(void);   /* test_view.c */
int test_export_run(void); /* test_export.c */
int test_raster_run(void); /* test_raster.c */

int main(void)
{
	int failures;

	MU_RUN_SUITE(objpaint_suite);
	MU_REPORT();
	failures = MU_EXIT_CODE;
	failures += test_obj_run();
	failures += test_image_run();
	failures += test_quant_run();
	failures += test_frames_run();
	failures += test_view_run();
	failures += test_export_run();
	failures += test_raster_run();
	return failures != 0;
}
