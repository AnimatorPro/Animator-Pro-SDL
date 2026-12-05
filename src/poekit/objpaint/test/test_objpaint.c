/* test_objpaint.c - objpaint.poe without Animator: the descriptor, the
 * builtins called through its binding table, and the view-service hookup
 * against a fake host.  Later work adds its cases here. */
#include "minunit.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "op_camera.h"
#include "op_model.h"
#include "op_module.h"
#include "op_view.h"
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
	Rectangle proxy_rect; /* what get_view_rect answers for the proxy view */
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
	memset(out, 0, sizeof(*out));
	if (view == SMODE_VIEW_PROXY) {
		*out = host_seen.proxy_rect;
	}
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

MU_TEST(proxy_render_with_no_model_is_the_gradient)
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
	/* the 3D view's background, top row to bottom row */
	for (i = 0; i < 3; i++) {
		mu_check(px[i] == OP_GRAD_TOP_RGB);
		mu_check(px[3 + i] == OP_GRAD_BOTTOM_RGB);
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

typedef void (*FrameFn)(int view, int kind, int ix);
typedef void (*NavBeginFn)(int view, int nav, int x, int y);
typedef void (*NavDragFn)(int x, int y);
typedef void (*NavEndFn)(void);
typedef int (*GetStateFn)(char* buf, int size);
typedef int (*SetStateFn)(char* state);

/* ObjFrame, ObjNavBegin, ObjNavDrag and ObjNavEnd move the proxy view's
 * camera, framing in the size the service gives the view; other views are
 * ignored, and the camera rides in the state string. */
MU_TEST(camera_builtins_frame_and_navigate_the_proxy_view_camera)
{
	FrameFn frame = (FrameFn)binding("ObjFrame");
	NavBeginFn nav_begin = (NavBeginFn)binding("ObjNavBegin");
	NavDragFn nav_drag = (NavDragFn)binding("ObjNavDrag");
	NavEndFn nav_end = (NavEndFn)binding("ObjNavEnd");
	GetStateFn get_state = (GetStateFn)binding("ObjGetState");
	SetStateFn set_state = (SetStateFn)binding("ObjSetState");
	OpModel* m = op_module_model();
	OpView* v = op_module_view();
	OpSphere s;
	char buf[OP_STATE_SIZE];
	double placed_dist;

	mu_check(frame != NULL && nav_begin != NULL && nav_drag != NULL && nav_end != NULL);
	mu_check(!v->camera.placed);

	/* no model: a unit box at the origin, without a crash */
	host_seen.serve = true;
	frame(SMODE_VIEW_PROXY, 0, -1);
	mu_check(v->camera.placed);
	mu_check(isfinite(v->camera.distance) && v->camera.distance > 0);

	/* a model's box, in a wide view: the vertical angle decides */
	m->tri_count = 1;
	m->bmin = op_v3(-1, -1, 0);
	m->bmax = op_v3(3, 1, 2);
	host_seen.proxy_rect.width = 200;
	host_seen.proxy_rect.height = 100;
	frame(SMODE_VIEW_TEXTURE, 0, -1); /* not the proxy view: ignored */
	mu_check(v->camera.target[0] == 0.0);
	frame(SMODE_VIEW_PROXY, 0, -1);
	mu_check(op_camera_box_sphere(m->bmin, m->bmax, false, &s));
	mu_check(fabs(v->camera.target[0] - 1.0) < 1e-12 && fabs(v->camera.target[2] - 1.0) < 1e-12);
	mu_check(fabs(v->camera.distance - s.r / sin(22.5 * 3.14159265358979323846 / 180.0)) < 1e-9);
	placed_dist = v->camera.distance;
	/* a part out of range: nothing */
	frame(SMODE_VIEW_PROXY, 0, 5);
	frame(SMODE_VIEW_PROXY, 1, 0);
	mu_check(v->camera.distance == placed_dist);

	/* orbit through the builtins, at the view's height: 100 pixels make
	 * Boomer's half degree 4.5, so 20 pixels turn 90 */
	nav_begin(SMODE_VIEW_PROXY, OBJ_NAV_ORBIT, 10, 10);
	nav_drag(30, 10);
	mu_check(fabs(v->camera.azimuth + 45.0) < 1e-12);
	nav_end();
	nav_drag(50, 10);
	mu_check(fabs(v->camera.azimuth + 45.0) < 1e-12);
	/* the texture view has no camera */
	nav_begin(SMODE_VIEW_TEXTURE, OBJ_NAV_ORBIT, 10, 10);
	nav_drag(50, 10);
	mu_check(fabs(v->camera.azimuth + 45.0) < 1e-12);
	/* dolly clamps to 0.02 R of the model's sphere */
	nav_begin(SMODE_VIEW_PROXY, OBJ_NAV_DOLLY, 0, 0);
	nav_drag(1000, 0);
	mu_check(fabs(v->camera.distance - 0.02 * s.r) < 1e-12);
	nav_end();

	/* the camera survives the state string */
	mu_assert_int_eq(Success, get_state(buf, sizeof(buf)));
	mu_check(strstr(buf, " dist=") != NULL && strstr(buf, " up_y=0") != NULL);
	op_view_init(v);
	mu_check(!v->camera.placed);
	mu_assert_int_eq(Success, set_state(buf));
	mu_check(v->camera.placed);
	mu_check(fabs(v->camera.distance - 0.02 * s.r) < 1e-12);
	mu_check(fabs(v->camera.azimuth + 45.0) < 1e-12);

	m->tri_count = 0;
}

MU_TEST_SUITE(objpaint_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(objpaint_host_independent_test_executable_runs);
	MU_RUN_TEST(module_version_builtin_answers_through_the_binding_table);
	MU_RUN_TEST(probe_pixel_of_no_screen_is_minus_one);
	MU_RUN_TEST(attach_without_the_service_registers_nothing);
	MU_RUN_TEST(attach_with_the_service_registers_a_full_ops_table);
	MU_RUN_TEST(proxy_render_with_no_model_is_the_gradient);
	MU_RUN_TEST(cleanup_withdraws_ops_it_registered);
	MU_RUN_TEST(camera_builtins_frame_and_navigate_the_proxy_view_camera);
}

int test_obj_run(void);   /* test_obj.c */
int test_image_run(void); /* test_image.c */
int test_quant_run(void); /* test_quant.c */
int test_frames_run(void); /* test_frames.c */
int test_view_run(void);   /* test_view.c */
int test_export_run(void); /* test_export.c */
int test_raster_run(void); /* test_raster.c */
int test_camera_run(void); /* test_camera.c */
int test_paint_run(void);  /* test_paint.c */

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
	failures += test_camera_run();
	failures += test_paint_run();
	return failures != 0;
}
