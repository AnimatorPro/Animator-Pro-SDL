/* test_objpaint_3d.c - the proxy view with the real objpaint.poe: the
 * rasterized model in the proxy and split layouts, the divider, the live
 * refresh of the 3D picture while painting in the 2D view, layout switches
 * that keep the camera and the texture zoom, and the cost of a split-layout
 * drain (printed, not checked).
 *
 * The fixture model is a unit quad (or, for the cost, a grid of 50k
 * triangles) with one blank texture the pencel's size, so the texture is
 * the fixture's frame.  The camera is the default one framed on the model.
 *
 * A Ctrl+click in the split layout's 3D view picks the part under it
 * (ObjPick, with the divider's columns taken off mode_click's x) and makes
 * it the active one, whose wires then show in the highlight colour.
 *
 * Idle over the 3D view, with paint on for it, the brush ring shows the
 * brush's footprint on the model: clipped at its edge, none off it.
 *
 * With OBJPAINT_PNG_DIR set in the environment the tests write
 * objpaint_3d_proxy.png, objpaint_3d_split.png, objpaint_3d_pick.png and
 * objpaint_3d_ring.png there: the screen in the proxy layout, in the split
 * layout, in the split layout with the picked part highlighted, and with
 * the brush ring over the model's right edge.
 *
 * objpaint.poc itself drives the 3D view in the last tests: its View menu
 * switches layouts, Alt drags in the 3D view orbit, pan and dolly the
 * camera, F frames the active part, Ctrl+click and [ ] choose it, its
 * Paint menu sets the paint options with radio and check marks, and the
 * layout, the part, the camera and the paint options come back on
 * resume.  The model there is
 * tests/objpaint/parts.obj, two parts side by side; the script's
 * requesters are answered by the requester hook, its drags read scripted
 * input.  With OBJPAINT_PNG_DIR set those tests also write
 * objpaint_poc_3d.png, objpaint_poc_2d.png and objpaint_poc_mixed.png: the
 * three layouts with the wireframe on and the left part active, and
 * objpaint_poc_refit_mixed.png: the Mixed layout after the 3D one, the
 * script's framing fitted to the narrower view.
 *
 * Live drags: the script's drag loops poll PhysicalPollInput, which shows
 * each rendered frame with the cursor on it and, with nothing new, waits a
 * few milliseconds (a fake clock here) instead of spinning; the menu loop's
 * wait presents nothing while nothing changes; a ModeRedraw that only
 * re-renders does not copy the window into ref again.  Presents are
 * counted through pj_sdl_set_present_hook. */

#define INPUT_INTERNALS
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#include <SDL3/SDL.h>
#include <poco/poco.h>

#include "brush.h"
#include "errcodes.h"
#include "golden_frame.h"
#include "input.h"
#include "input/idr_sdl.h"
#include "idriver.h"
#include "jfile.h"
#include "jimk.h"
#include "menus.h"
#include "picdrive.h"
#include "pj_sdl/pj_sdl.h"
#include "pocolib.h"
#include "present.h"
#include "qpoco.h"
#include "smode.h"
#include "u8file.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "wndo.h"
#include "zoom.h"

#ifndef OBJPAINT_POE
#error OBJPAINT_POE must name the built objpaint.poe
#endif
#ifndef OBJPAINT_POC
#error OBJPAINT_POC must name src/resource/objpaint.poc
#endif

#define PEN_W UNDO_FIXTURE_WIDTH
#define PEN_H UNDO_FIXTURE_HEIGHT

/* The design's gradient (6.5). */
#define GRAD_TOP_RGB 0x87CEEBu
#define GRAD_BOTTOM_RGB 0x0047ABu

#define QUAD_OBJ                           \
	"v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n" \
	"vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"     \
	"f 1/1 2/2 3/3\nf 1/1 3/3 4/4\n"

/* mode_menu: 1 the layout layout_to; 2 frame the whole model in the proxy
 * view; 3 and 4 keep the module's state in s1 and s2, 4 then compares
 * them; 5 orbit the camera by a drag; 6 wires off, 7 on.  mode_click:
 * Ctrl+click in the 3D view picks the group and the material under the
 * click and makes the group the active part. */
#define SCRIPT                                      \
	"#pragma poco library \"objpaint.poe\"\n"       \
	"int start_layout, tw, th, layout_to;\n"        \
	"int loaded = -99, attached = -1, same = -1;\n" \
	"int err1 = -99, err2 = -99;\n"                 \
	"int picked_g = -9, picked_m = -9;\n"           \
	"char s1[512], s2[512];\n"                      \
	"void mode_enter(void)\n{\n"                    \
	"\tModeSetLayout(start_layout);\n"              \
	"\tModeSetTextureZoom(8, 5, 4);\n"              \
	"\tattached = ObjViewAttach();\n"               \
	"}\n"                                           \
	"void mode_menu(int id)\n{\n"                   \
	"\tif (id == 1) ModeSetLayout(layout_to);\n"    \
	"\tif (id == 2) {\n"                            \
	"\t\tObjFrame(1, 0, -1);\n"                     \
	"\t\tModeRedraw(1);\n"                          \
	"\t}\n"                                         \
	"\tif (id == 3) err1 = ObjGetState(s1, 512);\n" \
	"\tif (id == 4) {\n"                            \
	"\t\terr2 = ObjGetState(s2, 512);\n"            \
	"\t\tsame = strcmp(s1, s2) == 0;\n"             \
	"\t}\n"                                         \
	"\tif (id == 5) {\n"                            \
	"\t\tObjNavBegin(1, 0, 0, 0);\n"                \
	"\t\tObjNavDrag(30, 10);\n"                     \
	"\t\tObjNavEnd();\n"                            \
	"\t\tModeRedraw(1);\n"                          \
	"\t}\n"                                         \
	"\tif (id == 6 || id == 7) {\n"                 \
	"\t\tObjSetOption(0, id == 7);\n"              \
	"\t\tModeRedraw(1);\n"                          \
	"\t}\n"                                         \
	"}\n"                                           \
	"Boolean mode_click(int view, int x, int y, int buttons, int mods)\n{\n" \
	"\tif (view != 1 || (mods & 2) == 0)\n"         \
	"\t\treturn 0;\n"                               \
	"\tif (ModeGetLayout() == 3)\n"                  \
	"\t\tx -= 2;\n"                                 \
	"\tpicked_g = ObjPick(view, x, y, 0);\n"         \
	"\tpicked_m = ObjPick(view, x, y, 1);\n"         \
	"\tObjSetActivePart(0, picked_g);\n"            \
	"\tModeRedraw(1);\n"                             \
	"\treturn 1;\n"                                  \
	"}\n"                                           \
	"void main(void)\n{\n"                          \
	"\tloaded = ObjLoad(\"%s\");\n"                 \
	"\tif (loaded >= 0)\n"                          \
	"\t\tloaded = ObjTextureAddBlank(%d, %d);\n"    \
	"\tObjTexturePlanSizes(&tw, &th);\n"            \
	"\tstart_layout = %d;\n"                        \
	"\tEnterMode(\"view\", 0);\n"                   \
	"}\n"

#define VIEW_MU "Pull view\n{\n\"View\",100\n\t{\n\t\"Item\",101\n\t}\n}\n"

/*----------------------------------------------------------------------------
 * The fixture
 *--------------------------------------------------------------------------*/

typedef void (*Session_body)(PocoActivation* activation);

static Session_body session_body;
static PocoActivation* act;
static Errcode body_begin;

static void test_setup(void)
{
}

static void sp_teardown(void);

static void test_teardown(void)
{
	pj_sdl_set_present_hook(NULL, NULL);
	pj_set_input_wait_hook(NULL);
	sp_teardown();
	smode_set_runner(NULL, NULL);
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(2) < 0) {
		return 0;
	}
	if (undo_init() < 0) {
		return 0;
	}
	undo_clear_all();
	undo_fixture_draw_pattern(7);
	return 1;
}

static int write_file(const char* path, const char* text)
{
	FILE* f = fopen(path, "w");

	if (f == NULL) {
		return -1;
	}
	fputs(text, f);
	return fclose(f) == 0 ? 0 : -1;
}

static int copy_file(const char* from, const char* to)
{
	char buf[8192];
	size_t n;
	int err = 0;
	FILE* in = fopen(from, "rb");
	FILE* out;

	if (in == NULL) {
		return -1;
	}
	out = fopen(to, "wb");
	if (out == NULL) {
		fclose(in);
		return -1;
	}
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		if (fwrite(buf, 1, n, out) != n) {
			err = -1;
			break;
		}
	}
	if (ferror(in)) {
		err = -1;
	}
	fclose(in);
	if (fclose(out) != 0) {
		err = -1;
	}
	return err;
}

/* A grid of n x n quads over the unit square, UVs 0..1: 2 n n triangles. */
static int write_grid(const char* path, int n)
{
	FILE* f = fopen(path, "w");
	int i, j;

	if (f == NULL) {
		return -1;
	}
	for (j = 0; j <= n; j++) {
		for (i = 0; i <= n; i++) {
			fprintf(f, "v %g %g 0\nvt %g %g\n", (double)i / n, (double)j / n, (double)i / n,
					(double)j / n);
		}
	}
	for (j = 0; j < n; j++) {
		for (i = 0; i < n; i++) {
			int a = j * (n + 1) + i + 1, b = a + 1, c = a + n + 2, d = a + n + 1;

			fprintf(f, "f %d/%d %d/%d %d/%d\nf %d/%d %d/%d %d/%d\n", a, a, b, b, c, c, a, a, c, c,
					d, d);
		}
	}
	return fclose(f) == 0 ? 0 : -1;
}

static void sp_set_quiet(bool on);

static Errcode run_body(PocoActivation* activation, void* data)
{
	(void)data;
	act = activation;
	sp_set_quiet(false);
	session_body(activation);
	sp_set_quiet(true);
	act = NULL;
	return Success;
}

/* Run the script on the quad (grid > 0: a grid of that many quads a side)
 * with the session opening in layout; body runs the session.  An error the
 * script meets outside the session goes to stderr, not to a requester that
 * would wait for a click: the test then fails on body_begin. */
static Errcode run_script(Session_body body, int layout, int grid)
{
	static char script[4096];
	char obj[1024];
	char path[1024];
	char mu[1024];
	char poe[1024];
	Errcode err;

	session_body = body;
	body_begin = Err_uninit;
	smode_set_runner(run_body, NULL);
	snprintf(obj, sizeof(obj), "%s/model.obj", undo_fixture_dir());
	snprintf(path, sizeof(path), "%s/objpaint_3d.poc", undo_fixture_dir());
	snprintf(mu, sizeof(mu), "%s/objpaint_3d.mu", undo_fixture_dir());
	snprintf(poe, sizeof(poe), "%s/objpaint.poe", undo_fixture_dir());
	snprintf(script, sizeof(script), SCRIPT, obj, PEN_W, PEN_H, layout);
	if (copy_file(OBJPAINT_POE, poe) < 0 || write_file(path, script) < 0 ||
		write_file(mu, VIEW_MU) < 0 ||
		(grid > 0 ? write_grid(obj, grid) : write_file(obj, QUAD_OBJ)) < 0) {
		return Err_create;
	}
	sp_set_quiet(true);
	err = qrun_pocofile(path, false);
	sp_set_quiet(false);
	return err;
}

static int global_int(const char* name)
{
	PocoCallbackValue value = poco_activation_get_global(act, name);

	return value.kind == POCO_CALLBACK_VALUE_INT ? value.value.int_value : -999;
}

static void set_global_int(const char* name, int v)
{
	PocoCallbackValue value = {0};

	value.kind = POCO_CALLBACK_VALUE_INT;
	value.value.int_value = v;
	poco_activation_set_global(act, name, value);
}

/* Open the session and frame the model; the first drain gives the module
 * the frame. */
static bool open_framed(void)
{
	body_begin = smode_begin(act);
	if (body_begin < Success || smode_view_ops() == NULL) {
		return false;
	}
	smode_drain();
	smode_dispatch_menu(2);
	return true;
}

static void dump_png(const char* name)
{
	const char* dir = getenv("OBJPAINT_PNG_DIR");
	char path[1024];
	GoldenFrame f;

	if (dir == NULL) {
		return;
	}
	memset(&f, 0, sizeof(f));
	if (golden_capture_screen(&f) == 0) {
		snprintf(path, sizeof(path), "%s/%s.png", dir, name);
		golden_dump_png(&f, path);
		golden_frame_free(&f);
	}
}

static uint32_t pencel_rgb(Pixel i)
{
	const Rgb3* c = &vb.pencel->cmap->ctab[i];

	return ((uint32_t)c->r << 16) | ((uint32_t)c->g << 8) | (uint32_t)c->b;
}

/* Is c the colour of some pixel of the pencel? */
static bool is_texel_colour(uint32_t c)
{
	int x, y;

	for (y = 0; y < vb.pencel->height; y++) {
		for (x = 0; x < vb.pencel->width; x++) {
			if (pencel_rgb((Pixel)pj_get_dot(vb.pencel, x, y)) == c) {
				return true;
			}
		}
	}
	return false;
}

static uint32_t proxy_px(int x, int y)
{
	uint32_t* direct;
	UBYTE* ref;

	if (smode_view_buffers(SMODE_VIEW_PROXY, &direct, &ref) < Success) {
		return 0xFFFFFFFFu;
	}
	return direct[(size_t)y * smode_view_wndo(SMODE_VIEW_PROXY)->width + x];
}

/*----------------------------------------------------------------------------
 * The proxy layout
 *--------------------------------------------------------------------------*/

static struct {
	int loaded, attached;
	bool ok[16];
	int n[16];
	uint32_t px[16];
	Rectangle r;
} seen;

static void body_proxy(PocoActivation* activation)
{
	Wndo* p;
	int w, h;

	(void)activation;
	seen.loaded = global_int("loaded");
	if (!open_framed() || (p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	seen.attached = global_int("attached");
	smode_view_rect(SMODE_VIEW_PROXY, &seen.r);
	seen.n[0] = vb.screen->wndo.width;
	seen.n[1] = vb.screen->wndo.height;
	seen.ok[0] = smode_view_wndo(SMODE_VIEW_TEXTURE) == NULL;
	w = p->width;
	h = p->height;
	/* the model in the middle, in its texels' colours */
	seen.px[0] = proxy_px(w / 2, h / 2);
	seen.ok[1] = is_texel_colour(seen.px[0]);
	/* the gradient around it, top row to bottom row, edge to edge */
	seen.px[1] = proxy_px(0, 0);
	seen.px[2] = proxy_px(w - 1, 0);
	seen.px[3] = proxy_px(0, h - 1);
	seen.px[4] = proxy_px(w - 1, h - 1);
	dump_png("objpaint_3d_proxy");
}

MU_TEST(proxy_layout_shows_the_rasterized_model_over_the_whole_screen)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_script(body_proxy, SMODE_LAYOUT_PROXY, 0);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.loaded >= 0);
	mu_assert_int_eq(1, seen.attached);
	mu_check(seen.ok[0]);
	mu_assert_int_eq(0, seen.r.x);
	mu_assert_int_eq(0, seen.r.y);
	mu_assert_int_eq(seen.n[0], seen.r.width);
	mu_assert_int_eq(seen.n[1], seen.r.height);
	mu_check(seen.ok[1]);
	mu_check(seen.px[1] == GRAD_TOP_RGB);
	mu_check(seen.px[2] == GRAD_TOP_RGB);
	mu_check(seen.px[3] == GRAD_BOTTOM_RGB);
	mu_check(seen.px[4] == GRAD_BOTTOM_RGB);
}

/*----------------------------------------------------------------------------
 * The split layout and live refresh
 *--------------------------------------------------------------------------*/

static void body_split_live(PocoActivation* activation)
{
	Wndo* p;
	Pixel c;
	int x, y, w, h, i;
	uint32_t before;

	(void)activation;
	if (!open_framed() || (p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL ||
		smode_view_wndo(SMODE_VIEW_TEXTURE) == NULL) {
		return;
	}
	w = p->width;
	h = p->height;
	/* the divider, then the module's picture: the gradient's top row */
	seen.px[0] = proxy_px(0, 0);
	seen.px[1] = proxy_px(1, h - 1);
	seen.px[2] = proxy_px(2, 0);
	/* the model, framed in the rectangle right of the divider */
	before = proxy_px(2 + (w - 2) / 2, h / 2);
	seen.ok[0] = is_texel_colour(before);
	dump_png("objpaint_3d_split");
	/* a colour the model does not show there yet */
	for (c = 1; c < 255 && pencel_rgb(c) == before; c++) {
	}
	seen.px[3] = pencel_rgb(c);
	/* paint every texel, as a tool in the 2D view does: through the zoom
	 * mirror, inside the tool bracket, with no drain */
	smode_set_in_tool(true);
	for (y = 0; y < vb.pencel->height; y++) {
		for (x = 0; x < vb.pencel->width; x++) {
			both_put_dot((Raster*)vb.pencel, c, (Coor)x, (Coor)y);
		}
	}
	/* not drawn yet */
	seen.px[4] = proxy_px(2 + (w - 2) / 2, h / 2);
	/* the wait tasks' next turn, as the tool's input loop gives it (each
	 * check runs the task at the head of the list, so as many checks as
	 * there are tasks), with no time passing */
	for (i = 0; i < 16; i++) {
		check_waitasks();
		seen.px[5] = proxy_px(2 + (w - 2) / 2, h / 2);
		if (seen.px[5] == seen.px[3]) {
			break;
		}
	}
	seen.n[0] = i;
	smode_set_in_tool(false);
	smode_invalidate(SMODE_DIRTY_PIXELS);
	smode_drain();
	seen.px[6] = proxy_px(2 + (w - 2) / 2, h / 2);
}

MU_TEST(painting_in_the_2d_view_refreshes_the_3d_picture_within_one_waitask_tick)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_script(body_split_live, SMODE_LAYOUT_SPLIT, 0);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.px[0] == SMODE_DIVIDER_RGB);
	mu_check(seen.px[1] == SMODE_DIVIDER_RGB);
	mu_check(seen.px[2] == GRAD_TOP_RGB);
	mu_check(seen.ok[0]);
	mu_check(seen.px[4] != seen.px[3]);
	mu_check(seen.px[5] == seen.px[3]);
	mu_check(seen.n[0] < 16);
	mu_check(seen.px[6] == seen.px[3]);
}

/*----------------------------------------------------------------------------
 * Picking
 *--------------------------------------------------------------------------*/

static void ctrl_click(int x, int y)
{
	bool used = false;

	smode_dispatch_click(SMODE_VIEW_PROXY, x, y, SMODE_BUTTON_PEN, SMODE_CTRL, &used);
	smode_drain();
}

static void body_pick(PocoActivation* activation)
{
	Wndo* p;
	int x, w, h, n = 0;

	(void)activation;
	if (!open_framed() || (p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	w = p->width;
	h = p->height;
	/* no active part: no wire is white */
	for (x = 2; x < w; x++) {
		seen.n[7] += proxy_px(x, h / 2) == 0xFFFFFFu;
	}
	/* wires off: the model's last column on the middle row is a model
	 * pixel, and the next column right of it is background */
	smode_dispatch_menu(6);
	smode_drain();
	for (x = w - 1; x > 2 && proxy_px(x, h / 2) == proxy_px(w - 1, h / 2); x--) {
	}
	seen.n[0] = x;
	ctrl_click(x, h / 2);
	seen.n[1] = global_int("picked_g");
	seen.n[2] = global_int("picked_m");
	/* the gradient, and the divider */
	ctrl_click(w - 1, h / 2);
	seen.n[3] = global_int("picked_g");
	ctrl_click(0, h / 2);
	seen.n[4] = global_int("picked_g");
	/* the model again, then wires on: the active part's are white */
	ctrl_click(2 + (w - 2) / 2, h / 2);
	seen.n[5] = global_int("picked_g");
	smode_dispatch_menu(7);
	smode_drain();
	for (x = 2; x < w; x++) {
		n += proxy_px(x, h / 2) == 0xFFFFFFu;
	}
	seen.n[6] = n;
	dump_png("objpaint_3d_pick");
}

MU_TEST(ctrl_click_in_the_split_3d_view_picks_the_part_under_the_click)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_script(body_pick, SMODE_LAYOUT_SPLIT, 0);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.n[0] > 2);
	mu_assert_int_eq(0, seen.n[1]);
	mu_assert_int_eq(0, seen.n[2]);
	mu_assert_int_eq(-1, seen.n[3]);
	mu_assert_int_eq(-1, seen.n[4]);
	mu_assert_int_eq(0, seen.n[5]);
	mu_check(seen.n[6] >= seen.n[7] + 2);
}

/*----------------------------------------------------------------------------
 * The brush ring
 *--------------------------------------------------------------------------*/

/* The cursor at window point x, y of the proxy view, idle; the ring
 * tracked there. */
static int ring_at(Wndo* p, int x, int y, int* xy, int capacity)
{
	icb.sx = (SHORT)(p->behind.x + x);
	icb.sy = (SHORT)(p->behind.y + y);
	icb.state = 0;
	smode_views_track_ring();
	return smode_view_ring(xy, capacity);
}

static int ring_xy[2 * (32 * 32 + 1)];

static double ms_since(clock_t t0, int n);

static void body_ring(PocoActivation* activation)
{
	enum { CAP = 32 * 32 + 1, N = 200 };

	Wndo* p;
	int x, w, h, n, i, edge, cy;
	clock_t t0;
	SHORT sx = icb.sx, sy = icb.sy;
	GoldenFrame f;

	(void)activation;
	if (!open_framed() || (p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	w = p->width;
	h = p->height;
	cy = h / 2;
	smode_set_paint(SMODE_VIEW_PROXY, true);
	/* the model's right edge on the middle row, wires off */
	smode_dispatch_menu(6);
	smode_drain();
	for (x = w - 1; x > 2 && proxy_px(x, cy) == proxy_px(w - 1, cy); x--) {
	}
	edge = x;
	seen.n[0] = edge;
	/* a 17 x 17 round brush centred on the edge (the quad's corner, seen
	 * from the default camera): clipped there */
	n = ring_at(p, edge, cy, ring_xy, CAP);
	seen.n[1] = n;
	for (i = 0; i < n; i++) {
		int rx = ring_xy[2 * i], ry = ring_xy[2 * i + 1];
		uint32_t bg = proxy_px(w - 1, ry); /* the gradient on that row */

		/* nothing on the background, and the cut along the silhouette */
		seen.n[2] += rx > edge || proxy_px(rx, ry) == bg;
		seen.n[3] += proxy_px(rx - 1, ry) == bg || proxy_px(rx + 1, ry) == bg ||
					 (ry > 0 && proxy_px(rx, ry - 1) == proxy_px(w - 1, ry - 1)) ||
					 (ry + 1 < h && proxy_px(rx, ry + 1) == proxy_px(w - 1, ry + 1));
	}
	dump_png("objpaint_3d_ring");
	/* shown in the contrast colour of the picture under it */
	memset(&f, 0, sizeof(f));
	if (golden_capture_screen(&f) == 0) {
		for (i = 0; i < n; i++) {
			size_t at = (size_t)(p->behind.y + ring_xy[2 * i + 1]) * f.width +
						(size_t)(p->behind.x + ring_xy[2 * i]);
			uint32_t c = ((uint32_t)f.rgb[3 * at] << 16) | ((uint32_t)f.rgb[3 * at + 1] << 8) |
						 f.rgb[3 * at + 2];

			seen.n[4] += c != pj_present_ring_contrast(
								  proxy_px(ring_xy[2 * i], ring_xy[2 * i + 1]));
		}
		golden_frame_free(&f);
	}
	/* wholly on the model: a bigger ring, all of it */
	seen.n[5] = ring_at(p, 2 + (w - 2) / 2, cy, ring_xy, CAP);
	/* on the gradient: none */
	seen.n[6] = ring_at(p, w - 3, 3, ring_xy, CAP);
	/* the cost of a footprint at a moving cursor */
	t0 = clock();
	for (i = 0; i < N; i++) {
		ring_at(p, 2 + (w - 2) / 2 + (i & 7), cy, NULL, 0);
	}
	printf("brush ring footprint (17 x 17 brush, real module): %.4f ms per cursor move\n",
		   ms_since(t0, N));
	icb.sx = sx;
	icb.sy = sy;
	smode_views_track_ring();
	seen.ok[2] = true;
}

MU_TEST(ring_on_the_real_module_is_clipped_at_the_model_edge)
{
	SHORT use = vs.use_brush, type = vs.pen_brush_type, size = vs.circle_brush_size;

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	vs.use_brush = 1;
	vs.circle_brush_size = 16;
	set_brush_type(CIRCLE_BRUSH);
	run_script(body_ring, SMODE_LAYOUT_SPLIT, 0);
	vs.use_brush = use;
	vs.circle_brush_size = size;
	set_brush_type(type);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.ok[2]);
	mu_check(seen.n[0] > 2);
	mu_check(seen.n[1] > 0);
	mu_assert_int_eq(0, seen.n[2]);
	mu_check(seen.n[3] >= 5); /* the cut along the model's silhouette */
	mu_assert_int_eq(0, seen.n[4]);
	mu_check(seen.n[5] > seen.n[1]);
	mu_assert_int_eq(0, seen.n[6]);
}

/*----------------------------------------------------------------------------
 * Layout switches
 *--------------------------------------------------------------------------*/

static uint32_t* snapshot_proxy(void)
{
	Wndo* p = smode_view_wndo(SMODE_VIEW_PROXY);
	uint32_t* direct;
	UBYTE* ref;
	uint32_t* copy;
	size_t n;

	if (p == NULL || smode_view_buffers(SMODE_VIEW_PROXY, &direct, &ref) < Success) {
		return NULL;
	}
	n = (size_t)p->width * p->height;
	copy = malloc(n * sizeof(uint32_t));
	if (copy != NULL) {
		memcpy(copy, direct, n * sizeof(uint32_t));
	}
	return copy;
}

static void to_layout(int layout)
{
	set_global_int("layout_to", layout);
	smode_dispatch_menu(1);
}

static void body_switch(PocoActivation* activation)
{
	Wndo* p;
	uint32_t* a = NULL;
	uint32_t* b = NULL;
	int s, x0, y0, i;
	size_t n = 0;

	(void)activation;
	if (!open_framed()) {
		return;
	}
	/* a camera of its own: framed, then orbited */
	smode_dispatch_menu(5);
	smode_dispatch_menu(3);
	seen.n[0] = global_int("err1");
	p = smode_view_wndo(SMODE_VIEW_PROXY);
	if (p != NULL) {
		n = (size_t)p->width * p->height;
		a = snapshot_proxy();
	}
	/* the zoom mode_enter asked for, kept while no texture view is open */
	smode_texture_zoom(&seen.n[1], &seen.n[2], &seen.n[3]);
	/* texture, split, texture, proxy */
	to_layout(SMODE_LAYOUT_TEXTURE);
	seen.ok[0] = smode_layout() == SMODE_LAYOUT_TEXTURE;
	smode_texture_zoom(&s, &x0, &y0);
	seen.ok[1] =
		s == 8 && x0 == 5 && y0 == 4 && vs.zoomscale == 8 && vl.zrect.x == 5 && vl.zrect.y == 4;
	to_layout(SMODE_LAYOUT_SPLIT);
	seen.ok[2] = smode_layout() == SMODE_LAYOUT_SPLIT;
	smode_texture_zoom(&s, &x0, &y0);
	seen.ok[3] = s == 8 && x0 == 5 && y0 == 4 && vs.zoomscale == 8;
	to_layout(SMODE_LAYOUT_TEXTURE);
	to_layout(SMODE_LAYOUT_PROXY);
	seen.ok[4] = smode_layout() == SMODE_LAYOUT_PROXY;
	b = snapshot_proxy();
	smode_dispatch_menu(4);
	seen.n[4] = global_int("err2");
	seen.n[5] = global_int("same");
	/* the same camera draws the same picture */
	seen.ok[5] = a != NULL && b != NULL;
	if (seen.ok[5]) {
		for (i = 0; i < (int)n; i++) {
			if (a[i] != b[i]) {
				seen.n[6]++;
			}
		}
	}
	free(a);
	free(b);
	to_layout(SMODE_LAYOUT_TEXTURE);
	smode_texture_zoom(&s, &x0, &y0);
	seen.ok[6] = s == 8 && x0 == 5 && y0 == 4;
}

MU_TEST(layout_switch_between_texture_proxy_and_split_keeps_camera_and_zoom)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_script(body_switch, SMODE_LAYOUT_PROXY, 0);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(Success, seen.n[0]);
	mu_assert_int_eq(8, seen.n[1]);
	mu_assert_int_eq(5, seen.n[2]);
	mu_assert_int_eq(4, seen.n[3]);
	mu_check(seen.ok[0]);
	mu_check(seen.ok[1]);
	mu_check(seen.ok[2]);
	mu_check(seen.ok[3]);
	mu_check(seen.ok[4]);
	mu_assert_int_eq(Success, seen.n[4]);
	mu_assert_int_eq(1, seen.n[5]);
	mu_check(seen.ok[5]);
	mu_assert_int_eq(0, seen.n[6]);
	mu_check(seen.ok[6]);
}

/*----------------------------------------------------------------------------
 * The cost of a drain in the split layout (not a check)
 *--------------------------------------------------------------------------*/

#define GRID_N 158 /* 49928 triangles */

static double ms_since(clock_t t0, int n)
{
	return (double)(clock() - t0) * 1000.0 / CLOCKS_PER_SEC / n;
}

static void body_cost(PocoActivation* activation)
{
	enum { N = 20 };

	Wndo* t;
	Wndo* p;
	clock_t t0;
	double full, live, idle, host, px;
	int i;

	(void)activation;
	if (!open_framed() || (t = smode_view_wndo(SMODE_VIEW_TEXTURE)) == NULL ||
		(p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	/* a texel change: both views re-render */
	t0 = clock();
	for (i = 0; i < N; i++) {
		smode_texture_changed(NULL);
		smode_drain();
	}
	full = ms_since(t0, N);
	/* the live refresh: the proxy view only */
	t0 = clock();
	for (i = 0; i < N; i++) {
		smode_texture_changed(NULL);
		smode_views_live_refresh(pj_clock_1000() + (long)(i + 1) * SMODE_LIVE_REFRESH_MS * 2);
	}
	live = ms_since(t0, N);
	/* nothing changed */
	t0 = clock();
	for (i = 0; i < N; i++) {
		smode_drain();
	}
	idle = ms_since(t0, N);
	/* the host's share, which grows with the pixels: the refs copied from
	 * the windows and the built-in renderer, with the module unregistered */
	smode_view_service()->set_ops(NULL, NULL);
	t0 = clock();
	for (i = 0; i < N; i++) {
		smode_views_refresh();
	}
	host = ms_since(t0, N);
	px = (double)t->width * t->height + (double)p->width * p->height;
	seen.ok[0] = true;
	printf(
		"split drain, %d triangles, texture view %dx%d + proxy view %dx%d: "
		"both views %.2f ms, live refresh (proxy) %.2f ms, nothing changed %.3f ms; "
		"host only (refs and built-in render) %.3f ms, %.2f ms scaled to 1920x1080\n",
		2 * GRID_N * GRID_N, t->width, t->height, p->width, p->height, full, live, idle, host,
		host * 1920.0 * 1080.0 / px);
}

MU_TEST(split_drain_cost_is_reported)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	run_script(body_cost, SMODE_LAYOUT_SPLIT, GRID_N);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.ok[0]);
}

/*----------------------------------------------------------------------------
 * objpaint.poc in the 3D view
 *--------------------------------------------------------------------------*/

/* objpaint.mu's items and panel buttons. */
#define ITEM_QUIT 106
#define ITEM_3D 202
#define ITEM_2D 203
#define ITEM_MIXED 204
#define ITEM_UP_Y 208
#define ITEM_COLOURS 209
#define ITEM_PART_SELECT 401
#define ITEM_PART_NEXT 402
#define ITEM_FRAME_PART 404
#define ITEM_LIMIT_OFF 501 /* .. 506: Off, Part, Material, UV Island, Normal Cone, Plane */
#define ITEM_CONNECTED 507
#define ITEM_GLANCING 508
#define ITEM_PAINT_BACKFACES 509
#define ITEM_TEXEL_BRUSH 511
#define ITEM_SEAM_PADDING 512
#define BUTTON_WIRE 3
#define BUTTON_3D 4
#define BUTTON_2D 5
#define BUTTON_MIXED 6

#define SP_FRAMES 3

static const char* sp_at(const char* rel)
{
	static char buf[8][1024];
	static int next;
	char* b = buf[next];

	next = (next + 1) % 8;
	snprintf(b, sizeof(buf[0]), "%s/%s", undo_fixture_dir(), rel);
	return b;
}

/* The script, its menus, the export include, the module and the model. */
static int sp_stage(void)
{
	static const char* const fixtures[] = {"parts.obj", "quad.mtl", "a.png", "b.bmp"};
	char from[1024];
	size_t i;

	if (copy_file(OBJPAINT_POC, sp_at("objpaint.poc")) < 0 ||
		copy_file(OBJPAINT_MU, sp_at("objpaint.mu")) < 0 ||
		(pj_mkdir_utf8(sp_at("objpaint")) != 0 && !pj_folder_exists(sp_at("objpaint"))) ||
		copy_file(OBJPAINT_EXPORT_POC, sp_at("objpaint/export.poc")) < 0 ||
		copy_file(OBJPAINT_POE, sp_at("objpaint.poe")) < 0) {
		return -1;
	}
	for (i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); i++) {
		snprintf(from, sizeof(from), "%s/%s", OBJPAINT_FIXTURE_DIR, fixtures[i]);
		if (copy_file(from, sp_at(fixtures[i])) < 0) {
			return -1;
		}
	}
	return 0;
}

static const char* const sp_state_names[] = {
	"$objpaint.obj",   "$objpaint.count", "$objpaint.size",  "$objpaint.frame", "$objpaint.layout",
	"$objpaint.state", "$objpaint.part",  "$objpaint.tex.0", "$objpaint.tex.1", "$objpaint.tex.2"};

static void sp_clear_state(void)
{
	size_t i;

	for (i = 0; i < sizeof(sp_state_names) / sizeof(sp_state_names[0]); i++) {
		po_libglobalv.plGlobalVarDelete((char*)sp_state_names[i]);
	}
}

/* The variable's value, "" if it is not set. */
static const char* sp_gvar(const char* name)
{
	static char value[2048];

	value[0] = '\0';
	if (po_libglobalv.plGlobalVarGet((char*)name, value) < Success) {
		value[0] = '\0';
	}
	return value;
}

/* The requesters: Qfile gets parts.obj, Qquestion yes, a message closes;
 * Qlist the item that is sp_list_want (none: cancelled), Qmenu the choice
 * sp_menu_answer and Qcolor sp_color_answer, kept with what they showed.
 * Anything else, or a Qmenu or Qcolor with no answer set, is unexpected. */
static int sp_questions, sp_files, sp_unexpected;
static int sp_lists, sp_menus, sp_colors;
static const char* sp_list_want;
static int sp_menu_answer = -1, sp_color_answer = -1;
/* Qnumber: what it was asked last, and the answer, -1 to cancel. */
static int sp_numbers, sp_number_answer = -1;
static int sp_number_start, sp_number_min, sp_number_max;
static char sp_number_head[256];
static int sp_list_count, sp_menu_count;
static char sp_list_items[8][64];
static char sp_menu_items[8][64];
static char sp_list_head[64], sp_menu_head[64];

static void sp_keep_items(const Po_request* req, char items[8][64], char* head, int* count)
{
	int i;

	*count = req->count;
	snprintf(head, 64, "%s", req->text != NULL ? req->text : "");
	for (i = 0; i < 8; i++) {
		snprintf(items[i], 64, "%s", i < req->count ? req->buttons[i] : "");
	}
}

static int sp_hook(const Po_request* req, void* data)
{
	int i;

	(void)data;
	switch (req->kind) {
		case PO_REQ_TEXT:
			return 1;
		case PO_REQ_QUESTION:
			++sp_questions;
			return 1;
		case PO_REQ_FILE:
			++sp_files;
			snprintf(req->path, (size_t)req->path_size, "%s", sp_at("parts.obj"));
			return 1;
		case PO_REQ_LIST:
			++sp_lists;
			sp_keep_items(req, sp_list_items, sp_list_head, &sp_list_count);
			for (i = 0; sp_list_want != NULL && i < req->count; i++) {
				if (strcmp(req->buttons[i], sp_list_want) == 0) {
					return i + 1;
				}
			}
			return 0;
		case PO_REQ_MENU:
			++sp_menus;
			sp_keep_items(req, sp_menu_items, sp_menu_head, &sp_menu_count);
			if (sp_menu_answer < 0) {
				++sp_unexpected;
				return 0;
			}
			return sp_menu_answer;
		case PO_REQ_NUMBER:
			++sp_numbers;
			sp_number_start = *req->number;
			sp_number_min = req->min;
			sp_number_max = req->max;
			snprintf(sp_number_head, sizeof(sp_number_head), "%s",
					 req->text != NULL ? req->text : "");
			if (sp_number_answer < 0) {
				return 0;
			}
			*req->number = sp_number_answer;
			return 1;
		case PO_REQ_COLOR:
			++sp_colors;
			if (sp_color_answer < 0) {
				++sp_unexpected;
				return 0;
			}
			return sp_color_answer;
		default:
			++sp_unexpected;
			return 0;
	}
}

/* Scripted input for the drags mode_click loops over. */
typedef struct {
	SHORT x, y;
	LONG buttons;
} Sp_step;

static Sp_step sp_steps[32];
static int sp_step_count, sp_step_ix;
/* After the steps: with sp_hold_until >= 0, sp_hold_buttons at the last
 * step's place until the fake clock reaches it (or SP_HOLD_CAP polls),
 * then sp_after_buttons.  sp_polls counts every read. */
#define SP_HOLD_CAP 5000
static long sp_hold_until = -1;
static LONG sp_hold_buttons, sp_after_buttons;
static int sp_polls, sp_hold_polls;
/* The fake clock: pj_wait_input_event() advances it instead of waiting. */
static long sp_fake_ms;
static int sp_waits;
static LONG sp_pos[3], sp_min[3], sp_max[3], sp_clipmax[3];
static UBYTE sp_flags[3];
static Idriver sp_drv;
static Idriver* sp_saved_drv;
static LONG sp_saved_p[2], sp_saved_q[2];
static bool sp_driver_installed;

static Errcode sp_input(Idriver* idr)
{
	idr->buttons = 0;
	idr->key_code = 0;
	SDL_SetModState(SDL_KMOD_NONE);
	++sp_polls;
	if (sp_step_ix < sp_step_count) {
		const Sp_step* st = &sp_steps[sp_step_ix++];

		sp_pos[0] = st->x;
		sp_pos[1] = st->y;
		idr->buttons = st->buttons;
	} else if (sp_hold_until >= 0) {
		if (sp_fake_ms < sp_hold_until && sp_hold_polls < SP_HOLD_CAP) {
			++sp_hold_polls;
			idr->buttons = sp_hold_buttons;
		} else {
			idr->buttons = sp_after_buttons;
		}
	}
	return Success;
}

static void sp_fake_wait(int millis)
{
	sp_fake_ms += millis;
	++sp_waits;
}

static Idr_library sp_lib = {NULL, NULL, sp_input, NULL};

static void sp_install_driver(int x, int y)
{
	int i;

	memset(&sp_drv, 0, sizeof(sp_drv));
	sp_drv.lib = &sp_lib;
	sp_drv.channel_count = 2;
	sp_drv.does_keys = 1;
	sp_drv.pos = sp_pos;
	sp_drv.min = sp_min;
	sp_drv.max = sp_max;
	sp_drv.clipmax = sp_clipmax;
	sp_drv.flags = sp_flags;
	for (i = 0; i < 2; i++) {
		sp_min[i] = 0;
		sp_max[i] = sp_clipmax[i] = 4000;
		sp_saved_p[i] = icb.p[i];
		sp_saved_q[i] = icb.q[i];
		icb.p[i] = icb.q[i] = 1;
	}
	sp_pos[0] = x;
	sp_pos[1] = y;
	sp_saved_drv = icb.idriver;
	icb.idriver = &sp_drv;
	sp_driver_installed = true;
}

static void sp_remove_driver(void)
{
	int i;

	SDL_SetModState(SDL_KMOD_NONE);
	if (!sp_driver_installed) {
		return;
	}
	icb.idriver = sp_saved_drv;
	for (i = 0; i < 2; i++) {
		icb.p[i] = sp_saved_p[i];
		icb.q[i] = sp_saved_q[i];
	}
	icb.state = icb.hitstate = 0;
	icb.inkey = 0;
	sp_driver_installed = false;
	sp_hold_until = -1;
	sp_hold_buttons = sp_after_buttons = 0;
}

/* A pen-down at window point (x, y) of view with mods, dragged by (dx, dy)
 * and released, through mode_click.  Whether the script took it. */
static bool sp_drag(int view, int x, int y, int dx, int dy, int mods)
{
	Rectangle r;
	bool used = false;

	smode_view_rect(view, &r);
	sp_step_count = 0;
	sp_step_ix = 0;
	sp_steps[0] = (Sp_step){(SHORT)(r.x + x + dx / 2), (SHORT)(r.y + y + dy / 2), MBPEN};
	sp_steps[1] = (Sp_step){(SHORT)(r.x + x + dx), (SHORT)(r.y + y + dy), MBPEN};
	sp_steps[2] = (Sp_step){(SHORT)(r.x + x + dx), (SHORT)(r.y + y + dy), MBPEN};
	sp_steps[3] = (Sp_step){(SHORT)(r.x + x + dx), (SHORT)(r.y + y + dy), 0};
	sp_steps[4] = (Sp_step){(SHORT)(r.x + x + dx), (SHORT)(r.y + y + dy), 0};
	sp_step_count = 5;
	sp_install_driver(r.x + x, r.y + y);
	smode_dispatch_click(view, x, y, SMODE_BUTTON_PEN, mods, &used);
	sp_remove_driver();
	smode_drain();
	return used;
}

/* The views' render counts as sp_drag_path's dispatch returned. */
static unsigned long sp_dispatch_renders[SMODE_VIEW_COUNT];

/* As sp_drag, through n moves of (dx, dy) from (x, y) (n < 30), then one
 * still read with the pen down and the release. */
static bool sp_drag_path(int view, int x, int y, int n, int dx, int dy, int mods)
{
	Rectangle r;
	bool used = false;
	int i;

	smode_view_rect(view, &r);
	sp_step_count = 0;
	sp_step_ix = 0;
	for (i = 1; i <= n; i++) {
		sp_steps[sp_step_count++] =
			(Sp_step){(SHORT)(r.x + x + i * dx), (SHORT)(r.y + y + i * dy), MBPEN};
	}
	sp_steps[sp_step_count++] =
		(Sp_step){(SHORT)(r.x + x + n * dx), (SHORT)(r.y + y + n * dy), MBPEN};
	sp_steps[sp_step_count++] = (Sp_step){(SHORT)(r.x + x + n * dx), (SHORT)(r.y + y + n * dy), 0};
	sp_install_driver(r.x + x, r.y + y);
	smode_dispatch_click(view, x, y, SMODE_BUTTON_PEN, mods, &used);
	for (i = 0; i < SMODE_VIEW_COUNT; i++) {
		sp_dispatch_renders[i] = smode_view_renders(i);
	}
	sp_remove_driver();
	smode_drain();
	return used;
}

/* The presents: how many, and at each the views' render counts and the
 * cursor sprite (sp_pr_vis[i] false if none was drawn). */
#define SP_PR_CAP 64
static int sp_presents;
static unsigned long sp_pr_renders[SP_PR_CAP][SMODE_VIEW_COUNT];
static bool sp_pr_vis[SP_PR_CAP];
static int sp_pr_x[SP_PR_CAP], sp_pr_y[SP_PR_CAP];

static void sp_on_present(void* data)
{
	int i;

	(void)data;
	if (sp_presents < SP_PR_CAP) {
		for (i = 0; i < SMODE_VIEW_COUNT; i++) {
			sp_pr_renders[sp_presents][i] = smode_view_renders(i);
		}
		sp_pr_vis[sp_presents] =
			pj_present_cursor_sprite_at(&sp_pr_x[sp_presents], &sp_pr_y[sp_presents]) != 0;
	}
	++sp_presents;
}

/* Present what is pending, then count presents from zero. */
static void sp_count_presents(void)
{
	present_changes();
	sp_presents = 0;
	pj_sdl_set_present_hook(sp_on_present, NULL);
}

static void sp_stop_presents(void)
{
	pj_sdl_set_present_hook(NULL, NULL);
}

/* Was every render of view from after `from` to `to` presented: some
 * present saw each count? */
static bool sp_every_render_presented(int view, unsigned long from, unsigned long to)
{
	unsigned long k;
	int i;

	for (k = from + 1; k <= to; k++) {
		for (i = 0; i < sp_presents && i < SP_PR_CAP; i++) {
			if (sp_pr_renders[i][view] == k) {
				break;
			}
		}
		if (i == sp_presents || i == SP_PR_CAP) {
			return false;
		}
	}
	return true;
}

/* The cursor over window point (x, y) of view, for mode_key. */
static void sp_cursor(int view, int x, int y)
{
	Rectangle r;

	smode_view_rect(view, &r);
	icb.sx = (SHORT)(r.x + x);
	icb.sy = (SHORT)(r.y + y);
}

static bool sp_key(int key, int mods)
{
	bool used = false;

	smode_dispatch_key(key, mods, &used);
	smode_drain();
	return used;
}

typedef void (*Sp_body)(PocoActivation* activation, int session);

static Sp_body sp_body;
static PocoActivation* sp_act;
static int sp_sessions;
static void* sp_quiet_token;
static bool sp_quiet;

static void sp_set_quiet(bool on)
{
	if (on && !sp_quiet) {
		sp_quiet_token = undo_fixture_errors_to_stderr(true, NULL);
		sp_quiet = true;
	} else if (!on && sp_quiet) {
		undo_fixture_errors_to_stderr(false, sp_quiet_token);
		sp_quiet_token = NULL;
		sp_quiet = false;
	}
}

/* The painter starts with no model when the flic holds none: such a
 * session picks Model > Load Model, whose file requester the hook
 * answers, and main comes back with the model.  True if it did. */
static bool load_from_empty_session(PocoActivation* activation)
{
	PocoCallbackValue v = poco_activation_get_global(activation, "have_model");

	if (v.kind != POCO_CALLBACK_VALUE_INT || v.value.int_value != 0) {
		return false;
	}
	sp_set_quiet(false);
	if (smode_begin(activation) >= Success) {
		smode_dispatch_menu(101); /* Model > Load Model */
		smode_end();
	}
	sp_set_quiet(true);
	return true;
}

static Errcode sp_run_body(PocoActivation* activation, void* data)
{
	(void)data;
	if (load_from_empty_session(activation)) {
		return Success;
	}
	sp_act = activation;
	sp_set_quiet(false);
	sp_body(activation, sp_sessions++);
	sp_set_quiet(true);
	sp_act = NULL;
	return Success;
}

static int sp_never_abort(void* data)
{
	(void)data;
	return 0;
}

static void sp_add_picture_drivers(void)
{
	extern Local_pdr BMP_local_pdr;
	extern Local_pdr PNG_local_pdr;

	add_local_pdr(&BMP_local_pdr);
	add_local_pdr(&PNG_local_pdr);
}

/* Run objpaint.poc as the Poco menu does; each session goes to body. */
static Errcode sp_run(Sp_body body)
{
	sp_sessions = 0;
	sp_body = body;
	smode_set_runner(sp_run_body, NULL);
	smode_set_abort_check(sp_never_abort, NULL);
	po_set_requester_hook(sp_hook, NULL);
	sp_add_picture_drivers();
	return qrun_pocofile((char*)sp_at("objpaint.poc"), false);
}

static bool sp_staged;

static int sp_begin(void)
{
	if (undo_fixture_init(SP_FRAMES) < Success || undo_init() < Success) {
		return 0;
	}
	undo_clear_all();
	undo_fixture_draw_pattern(5);
	sp_clear_state();
	sp_questions = sp_files = sp_unexpected = 0;
	sp_lists = sp_menus = sp_colors = 0;
	sp_list_want = NULL;
	sp_menu_answer = sp_color_answer = -1;
	sp_numbers = 0;
	sp_number_answer = -1;
	sp_list_count = sp_menu_count = 0;
	sp_set_quiet(true);
	sp_staged = true;
	return sp_stage() == 0;
}

static void sp_teardown(void)
{
	sp_remove_driver();
	if (!sp_staged) {
		return;
	}
	sp_staged = false;
	po_set_requester_hook(NULL, NULL);
	smode_set_abort_check(NULL, NULL);
	sp_set_quiet(false);
	sp_clear_state();
}

/* Call the script's write_state(), so $objpaint.* holds the session as it
 * is now. */
static void sp_write_state(void)
{
	PocoCall* pc = NULL;
	PocoCallbackValue result = {0};

	if (poco_call_begin(sp_act, "write_state", &pc) == POCO_STATUS_OK) {
		poco_call_invoke(pc, &result);
	}
	poco_call_end(pc);
}

typedef struct {
	bool ok;
	double tx, ty, tz, dist, az, el;
} Sp_camera;

/* The camera in the module's state, as write_state() leaves it. */
static Sp_camera sp_camera(void)
{
	Sp_camera c;
	const char* st;

	memset(&c, 0, sizeof(c));
	sp_write_state();
	st = strstr(sp_gvar("$objpaint.state"), "target=");
	c.ok = st != NULL && sscanf(st, "target=%lf,%lf,%lf dist=%lf az=%lf el=%lf", &c.tx, &c.ty,
								&c.tz, &c.dist, &c.az, &c.el) == 6;
	return c;
}

static bool near(double a, double b)
{
	return fabs(a - b) < 1e-6;
}

static bool same_camera(const Sp_camera* a, const Sp_camera* b)
{
	return a->ok && b->ok && near(a->tx, b->tx) && near(a->ty, b->ty) && near(a->tz, b->tz) &&
		   near(a->dist, b->dist) && near(a->az, b->az) && near(a->el, b->el);
}

static Pull* sp_find_item(SHORT id)
{
	Menuhdr* pull = smode_pull();
	Pull* p;
	Pull* ip;

	if (pull == NULL) {
		return NULL;
	}
	for (p = pull->mbs; p != NULL; p = p->next) {
		for (ip = p->children->children; ip != NULL; ip = ip->next) {
			if (ip->id == id) {
				return ip;
			}
		}
	}
	return NULL;
}

/* The item's check mark, as the pull-down would show it now. */
static bool sp_checked(SHORT id)
{
	Pull* item;

	smode_apply_pull_state();
	item = sp_find_item(id);
	return item != NULL && ((char*)item->data)[0] == '*';
}

/* The radio marks: which of 3D, 2D and Mixed are checked, as bits 1, 2, 4,
 * and the panel's layout buttons that are on, as bits 8, 16, 32. */
static int sp_radio(void)
{
	return (sp_checked(ITEM_3D) ? 1 : 0) | (sp_checked(ITEM_2D) ? 2 : 0) |
		   (sp_checked(ITEM_MIXED) ? 4 : 0) | (smode_panel_button_on(BUTTON_3D) ? 8 : 0) |
		   (smode_panel_button_on(BUTTON_2D) ? 16 : 0) |
		   (smode_panel_button_on(BUTTON_MIXED) ? 32 : 0);
}

static struct {
	Errcode begin[2];
	bool ok[16];
	int n[16];
	Sp_camera cam[8];
	char status[4][256];
	char state[2][512];
	uint32_t px_top[8];
	int view_h;
} sp;

static bool sp_open(PocoActivation* activation, int session)
{
	sp.begin[session] = smode_begin(activation);
	if (sp.begin[session] < Success) {
		return false;
	}
	smode_drain();
	return true;
}

static void sp_quit(void)
{
	smode_dispatch_menu(ITEM_QUIT);
	smode_end();
}

/* The fresh load of parts.obj: Qfile, then the flic replaced. */
static bool sp_fresh_ok(void)
{
	return sp_unexpected == 0 && sp_files == 1 && sp_questions == 1;
}

/*------------------------------------------------------------ the View menu */

static void body_view_menu(PocoActivation* activation, int session)
{
	if (!sp_open(activation, session)) {
		return;
	}
	sp.n[0] = smode_layout();
	sp.n[1] = sp_radio();
	sp_key(']', 0); /* the left part, for the PNGs */
	dump_png("objpaint_poc_2d");
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	sp.n[2] = smode_layout();
	sp.n[3] = sp_radio();
	sp.ok[0] =
		smode_view_wndo(SMODE_VIEW_PROXY) != NULL && smode_view_wndo(SMODE_VIEW_TEXTURE) == NULL;
	dump_png("objpaint_poc_3d");
	smode_dispatch_menu(ITEM_MIXED);
	smode_drain();
	sp.n[4] = smode_layout();
	sp.n[5] = sp_radio();
	sp.ok[1] =
		smode_view_wndo(SMODE_VIEW_PROXY) != NULL && smode_view_wndo(SMODE_VIEW_TEXTURE) != NULL;
	dump_png("objpaint_poc_mixed");
	/* the panel's 2D button does what the item does */
	smode_dispatch_button(BUTTON_2D);
	smode_drain();
	sp.n[6] = smode_layout();
	sp.n[7] = sp_radio();
	sp.ok[2] = smode_panel_button_on(BUTTON_WIRE);
	sp_quit();
}

MU_TEST(objpaint_view_menu_switches_layout_and_radio_checkmarks)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_view_menu);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_assert_int_eq(SMODE_LAYOUT_TEXTURE, sp.n[0]);
	mu_assert_int_eq(2 | 16, sp.n[1]);
	mu_assert_int_eq(SMODE_LAYOUT_PROXY, sp.n[2]);
	mu_assert_int_eq(1 | 8, sp.n[3]);
	mu_check(sp.ok[0]);
	mu_assert_int_eq(SMODE_LAYOUT_SPLIT, sp.n[4]);
	mu_assert_int_eq(4 | 32, sp.n[5]);
	mu_check(sp.ok[1]);
	mu_assert_int_eq(SMODE_LAYOUT_TEXTURE, sp.n[6]);
	mu_assert_int_eq(2 | 16, sp.n[7]);
	mu_check(sp.ok[2]);
	mu_assert_string_eq("1", sp_gvar("$objpaint.layout"));
}

/*----------------------------------------------------------- navigation */

static void body_nav(PocoActivation* activation, int session)
{
	Wndo* p;
	int cx, cy;

	if (!sp_open(activation, session)) {
		return;
	}
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	if ((p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	cx = p->width / 2;
	cy = p->height / 2;
	sp.view_h = p->height;
	sp.cam[0] = sp_camera(); /* framed on entering the 3D view */
	/* Alt: orbit */
	sp.ok[0] = sp_drag(SMODE_VIEW_PROXY, cx, cy, 20, 10, SMODE_ALT);
	sp.cam[1] = sp_camera();
	/* Alt+Shift: pan */
	sp.ok[1] = sp_drag(SMODE_VIEW_PROXY, cx, cy, 20, 10, SMODE_ALT | SMODE_SHIFT);
	sp.cam[2] = sp_camera();
	/* Alt+Ctrl: dolly, right is closer */
	sp.ok[2] = sp_drag(SMODE_VIEW_PROXY, cx, cy, 2, 1, SMODE_ALT | SMODE_CTRL);
	sp.cam[3] = sp_camera();
	/* all three held: Ctrl+Alt comes first, a dolly */
	sp.ok[3] = sp_drag(SMODE_VIEW_PROXY, cx, cy, 2, 1, SMODE_ALT | SMODE_CTRL | SMODE_SHIFT);
	sp.cam[4] = sp_camera();
	/* no Alt: no navigation */
	sp.ok[4] = sp_drag(SMODE_VIEW_PROXY, cx, cy, 20, 10, 0);
	sp.cam[5] = sp_camera();
	sp_quit();
}

MU_TEST(objpaint_alt_drag_orbits_shift_pans_ctrl_dollies_with_boomer_precedence)
{
	const Sp_camera* c;
	double k;

	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_nav);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	c = sp.cam;
	mu_check(c[0].ok);
	mu_check(sp.view_h > 0);
	/* Boomer's rates are per pixel of its 900-pixel window: scaled to the view */
	k = 900.0 / sp.view_h;
	/* orbit: 0.5 k degrees a pixel, the target and distance kept */
	mu_check(sp.ok[0]);
	mu_check(c[1].ok);
	mu_check(near(c[1].az, c[0].az - 20 * 0.5 * k));
	mu_check(near(c[1].el, c[0].el + 10 * 0.5 * k));
	mu_check(near(c[1].dist, c[0].dist) && near(c[1].tx, c[0].tx) && near(c[1].ty, c[0].ty) &&
			 near(c[1].tz, c[0].tz));
	/* pan: the target moves, nothing else */
	mu_check(sp.ok[1]);
	mu_check(!near(c[2].tx, c[1].tx) || !near(c[2].ty, c[1].ty) || !near(c[2].tz, c[1].tz));
	mu_check(near(c[2].dist, c[1].dist) && near(c[2].az, c[1].az) && near(c[2].el, c[1].el));
	/* dolly: closer by 1 k % a pixel right, nothing else */
	mu_check(sp.ok[2]);
	mu_check(near(c[3].dist, c[2].dist * (1.0 - 2 * 0.01 * k)));
	mu_check(near(c[3].tx, c[2].tx) && near(c[3].ty, c[2].ty) && near(c[3].tz, c[2].tz) &&
			 near(c[3].az, c[2].az) && near(c[3].el, c[2].el));
	/* Ctrl+Shift+Alt dollies */
	mu_check(sp.ok[3]);
	mu_check(near(c[4].dist, c[3].dist * (1.0 - 2 * 0.01 * k)));
	mu_check(near(c[4].tx, c[3].tx) && near(c[4].ty, c[3].ty) && near(c[4].tz, c[3].tz) &&
			 near(c[4].az, c[3].az) && near(c[4].el, c[3].el));
	/* a plain pen-down is not the script's */
	mu_check(!sp.ok[4]);
	mu_check(same_camera(&c[5], &c[4]));
}

static void body_alt_2d(PocoActivation* activation, int session)
{
	Wndo* t;
	int s0, x0, y0, s1, x1, y1;
	unsigned long sum;

	if (!sp_open(activation, session)) {
		return;
	}
	smode_dispatch_menu(ITEM_MIXED);
	smode_drain();
	if ((t = smode_view_wndo(SMODE_VIEW_TEXTURE)) == NULL) {
		return;
	}
	/* wider than the view, so a pan moves it */
	smode_set_texture_zoom(8, 2, 2);
	smode_drain();
	sp.cam[0] = sp_camera();
	smode_texture_zoom(&s0, &x0, &y0);
	sum = undo_fixture_checksum();
	sp.ok[0] = sp_drag(SMODE_VIEW_TEXTURE, t->width / 2, t->height / 2, 24, 12, SMODE_ALT);
	sp.n[0] = sp_step_ix; /* the whole drag was read */
	smode_texture_zoom(&s1, &x1, &y1);
	sp.ok[1] = s1 == s0 && x1 == x0 && y1 == y0;
	sp.ok[2] = undo_fixture_checksum() == sum;
	sp.cam[1] = sp_camera();
	/* while Alt+Shift pans it */
	sp.ok[3] =
		sp_drag(SMODE_VIEW_TEXTURE, t->width / 2, t->height / 2, -24, -12, SMODE_ALT | SMODE_SHIFT);
	smode_texture_zoom(&s1, &x1, &y1);
	sp.ok[4] = s1 == s0 && (x1 != x0 || y1 != y0);
	sp_quit();
}

MU_TEST(objpaint_plain_alt_drag_does_nothing_in_the_2d_view)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_alt_2d);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_check(sp.ok[0]);
	mu_check(sp.n[0] >= 4);
	mu_check(sp.ok[1]);
	mu_check(sp.ok[2]);
	mu_check(same_camera(&sp.cam[1], &sp.cam[0]));
	mu_check(sp.ok[3]);
	mu_check(sp.ok[4]);
}

/*------------------------------------------- the framing across layouts */

/* Is every pixel of column x of the proxy view background (each row's
 * gradient colour, as in the view's last column)? */
static bool sp_column_clear(int x)
{
	Wndo* p = smode_view_wndo(SMODE_VIEW_PROXY);
	int y;

	if (p == NULL) {
		return false;
	}
	for (y = 0; y < p->height; y++) {
		if (proxy_px(x, y) != proxy_px(p->width - 1, y)) {
			return false;
		}
	}
	return true;
}

/* The whole model in the picture: both edge columns of the rendered
 * rectangle (right of the divider in Mixed) are background. */
static bool sp_model_inside(void)
{
	Wndo* p = smode_view_wndo(SMODE_VIEW_PROXY);
	int x0 = smode_layout() == SMODE_LAYOUT_SPLIT ? 2 : 0;

	return p != NULL && sp_column_clear(x0) && sp_column_clear(p->width - 2);
}

static void body_refit(PocoActivation* activation, int session)
{
	Wndo* p;

	if (!sp_open(activation, session)) {
		return;
	}
	/* the script's framing, 3D then Mixed then 3D */
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	sp.cam[0] = sp_camera();
	sp.ok[0] = sp_model_inside();
	smode_dispatch_menu(ITEM_MIXED);
	smode_drain();
	sp.cam[1] = sp_camera();
	sp.ok[1] = sp_model_inside();
	dump_png("objpaint_poc_refit_mixed");
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	sp.cam[2] = sp_camera();
	/* an orbit makes it the user's: kept */
	if ((p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	sp_drag(SMODE_VIEW_PROXY, p->width / 2, p->height / 2, 10, 0, SMODE_ALT);
	sp.cam[3] = sp_camera();
	smode_dispatch_menu(ITEM_MIXED);
	smode_drain();
	sp.cam[4] = sp_camera();
	/* so is the user's own framing: Shift+F in Mixed, then 3D */
	sp_key('F', SMODE_SHIFT);
	sp.cam[5] = sp_camera();
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	sp.cam[6] = sp_camera();
	sp_quit();
}

MU_TEST(objpaint_layout_switch_refits_the_scripts_framing_and_keeps_the_users_camera)
{
	const Sp_camera* c;

	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_refit);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	c = sp.cam;
	mu_check(c[0].ok && c[1].ok && c[2].ok);
	mu_check(sp.ok[0]);
	/* the narrower view: farther, the target and the angles kept */
	mu_check(c[1].dist > c[0].dist * 1.2);
	mu_check(near(c[1].tx, c[0].tx) && near(c[1].ty, c[0].ty) && near(c[1].tz, c[0].tz) &&
			 near(c[1].az, c[0].az) && near(c[1].el, c[0].el));
	mu_check(sp.ok[1]);
	mu_check(same_camera(&c[2], &c[0]));
	mu_check(!same_camera(&c[3], &c[2]));
	mu_check(same_camera(&c[4], &c[3]));
	mu_check(c[5].ok && !same_camera(&c[5], &c[4]));
	mu_check(same_camera(&c[6], &c[5]));
}

/*------------------------------------------------------- framing and parts */

static void body_frame(PocoActivation* activation, int session)
{
	Wndo* p;

	if (!sp_open(activation, session)) {
		return;
	}
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	if ((p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	sp_cursor(SMODE_VIEW_PROXY, p->width / 2, p->height / 2);
	/* panned away, then f with no part: the whole model, the angles kept */
	sp_drag(SMODE_VIEW_PROXY, p->width / 2, p->height / 2, 30, 0, SMODE_ALT | SMODE_SHIFT);
	sp.cam[0] = sp_camera();
	sp.ok[0] = sp_key('f', 0);
	sp.cam[1] = sp_camera();
	/* the left part active: f frames it */
	sp_key(']', 0);
	sp.ok[1] = sp_key('f', 0);
	sp.cam[2] = sp_camera();
	/* Shift+F: the whole model, the part still active */
	sp.ok[2] = sp_key('F', SMODE_SHIFT);
	sp.cam[3] = sp_camera();
	snprintf(sp.status[0], sizeof(sp.status[0]), "%s", smode_panel_status());
	/* and Part > Frame Part as f */
	smode_dispatch_menu(ITEM_FRAME_PART);
	sp.cam[4] = sp_camera();
	sp_quit();
}

MU_TEST(objpaint_f_frames_active_part_and_shift_f_frames_all)
{
	const Sp_camera* c;

	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_frame);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	c = sp.cam;
	mu_check(c[0].ok);
	mu_check(!near(c[0].tx, 1.5));
	mu_check(sp.ok[0]);
	mu_check(near(c[1].tx, 1.5) && near(c[1].ty, 0.5) && near(c[1].tz, 0.0));
	mu_check(near(c[1].az, c[0].az) && near(c[1].el, c[0].el));
	mu_check(sp.ok[1]);
	mu_check(near(c[2].tx, 0.5) && near(c[2].ty, 0.5) && near(c[2].tz, 0.0));
	mu_check(c[2].dist < c[1].dist);
	mu_check(sp.ok[2]);
	mu_check(same_camera(&c[3], &c[1]));
	mu_check(strstr(sp.status[0], "part left") != NULL);
	mu_check(same_camera(&c[4], &c[2]));
}

static void body_fit_2d(PocoActivation* activation, int session)
{
	Wndo* t;
	Wndo* p;
	int s, x0, y0;

	if (!sp_open(activation, session)) {
		return;
	}
	smode_dispatch_menu(ITEM_MIXED);
	smode_drain();
	if ((t = smode_view_wndo(SMODE_VIEW_TEXTURE)) == NULL ||
		(p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	sp_key(']', 0);
	/* over the 2D view: back to 100 %, the camera left alone */
	smode_set_texture_zoom(4, 3, 3);
	sp.cam[0] = sp_camera();
	sp_cursor(SMODE_VIEW_TEXTURE, t->width / 2, t->height / 2);
	sp.ok[0] = sp_key('f', 0);
	smode_texture_zoom(&s, &x0, &y0);
	sp.n[0] = s;
	sp.cam[1] = sp_camera();
	/* over the 3D view: the zoom left alone, the part framed */
	smode_set_texture_zoom(4, 3, 3);
	sp_cursor(SMODE_VIEW_PROXY, p->width / 2, p->height / 2);
	sp.ok[1] = sp_key('f', 0);
	smode_texture_zoom(&s, &x0, &y0);
	sp.n[1] = s;
	sp.cam[2] = sp_camera();
	sp_quit();
}

MU_TEST(objpaint_f_over_the_2d_view_returns_to_100_percent)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_fit_2d);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_check(sp.ok[0]);
	mu_assert_int_eq(1, sp.n[0]);
	mu_check(same_camera(&sp.cam[1], &sp.cam[0]));
	mu_check(sp.ok[1]);
	mu_assert_int_eq(4, sp.n[1]);
	mu_check(sp.cam[2].ok && near(sp.cam[2].tx, 0.5));
}

static void body_pick_part(PocoActivation* activation, int session)
{
	Wndo* p;
	Rectangle r;
	int cx, cy;

	if (!sp_open(activation, session)) {
		return;
	}
	smode_dispatch_menu(ITEM_MIXED);
	smode_drain();
	if ((p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	smode_view_rect(SMODE_VIEW_PROXY, &r);
	/* the left part fills the middle of the picture, right of the divider */
	cx = 2 + (p->width - 2) / 2;
	cy = p->height / 2;
	sp_cursor(SMODE_VIEW_PROXY, cx, cy);
	sp_key(']', 0);
	sp_key('f', 0);
	sp_key(']', 0); /* the right part active */
	snprintf(sp.status[0], sizeof(sp.status[0]), "%s", smode_panel_status());
	sp.ok[0] = sp_drag(SMODE_VIEW_PROXY, cx, cy, 0, 0, SMODE_CTRL);
	snprintf(sp.status[1], sizeof(sp.status[0]), "%s", smode_panel_status());
	sp_write_state();
	snprintf(sp.state[0], sizeof(sp.state[0]), "%s", sp_gvar("$objpaint.part"));
	/* the gradient in the top corner: none */
	sp.ok[1] = sp_drag(SMODE_VIEW_PROXY, p->width - 2, 1, 0, 0, SMODE_CTRL);
	snprintf(sp.status[2], sizeof(sp.status[0]), "%s", smode_panel_status());
	sp_write_state();
	snprintf(sp.state[1], sizeof(sp.state[0]), "%s", sp_gvar("$objpaint.part"));
	sp_quit();
}

MU_TEST(objpaint_ctrl_click_selects_the_part_under_the_cursor)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_pick_part);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_check(strstr(sp.status[0], "part right") != NULL);
	mu_check(sp.ok[0]);
	mu_check(strstr(sp.status[1], "part left") != NULL);
	mu_assert_string_eq("0 0", sp.state[0]);
	mu_check(sp.ok[1]);
	mu_check(strstr(sp.status[2], "  part ") == NULL);
	mu_assert_string_eq("0 -1", sp.state[1]);
}

static void body_brackets(PocoActivation* activation, int session)
{
	int i;

	if (!sp_open(activation, session)) {
		return;
	}
	snprintf(sp.status[0], sizeof(sp.status[0]), "%s", smode_panel_status());
	sp.ok[0] = sp_key(']', 0);
	snprintf(sp.status[1], sizeof(sp.status[0]), "%s", smode_panel_status());
	sp.ok[1] = sp_key(']', 0);
	snprintf(sp.status[2], sizeof(sp.status[0]), "%s", smode_panel_status());
	/* past the last: All */
	sp.ok[2] = sp_key(']', 0);
	snprintf(sp.status[3], sizeof(sp.status[0]), "%s", smode_panel_status());
	/* [ from All: the last; the Part menu's Next as ] */
	sp.ok[3] = sp_key('[', 0);
	sp.ok[4] = strstr(smode_panel_status(), "part right") != NULL;
	smode_dispatch_menu(ITEM_PART_NEXT);
	sp.ok[5] = strstr(smode_panel_status(), "  part ") == NULL;
	for (i = 0; i < 2; i++) {
		sp_key('[', 0);
	}
	sp.ok[6] = strstr(smode_panel_status(), "part left") != NULL;
	sp_quit();
}

MU_TEST(objpaint_bracket_keys_step_parts_and_status_line_names_the_part)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_brackets);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_check(strstr(sp.status[0], "parts.obj") != NULL);
	mu_check(strstr(sp.status[0], "  part ") == NULL);
	mu_check(sp.ok[0]);
	mu_check(strstr(sp.status[1], "parts.obj  texture 1 of 2  a.png  part left") != NULL);
	mu_check(sp.ok[1]);
	mu_check(strstr(sp.status[2], "part right") != NULL);
	mu_check(sp.ok[2]);
	mu_check(strstr(sp.status[3], "  part ") == NULL);
	mu_check(sp.ok[3]);
	mu_check(sp.ok[4]);
	mu_check(sp.ok[5]);
	mu_check(sp.ok[6]);
	mu_assert_string_eq("0 0", sp_gvar("$objpaint.part"));
}

/* Part > Select...: All, the groups, then the materials; the chosen line
 * becomes the active part, of its kind; cancelled, nothing changes. */
static void body_select(PocoActivation* activation, int session)
{
	if (!sp_open(activation, session)) {
		return;
	}
	sp_list_want = "right";
	smode_dispatch_menu(ITEM_PART_SELECT);
	sp.n[0] = sp_lists;
	sp.n[1] = sp_list_count;
	snprintf(sp.status[0], sizeof(sp.status[0]), "%s", smode_panel_status());
	sp_write_state();
	snprintf(sp.state[0], sizeof(sp.state[0]), "%s", sp_gvar("$objpaint.part"));
	sp_list_want = "B (material)";
	smode_dispatch_menu(ITEM_PART_SELECT);
	sp_write_state();
	snprintf(sp.state[1], sizeof(sp.state[0]), "%s", sp_gvar("$objpaint.part"));
	/* cancelled: still material B */
	sp_list_want = NULL;
	smode_dispatch_menu(ITEM_PART_SELECT);
	sp_write_state();
	sp.ok[0] = strcmp(sp_gvar("$objpaint.part"), sp.state[1]) == 0;
	/* the list opens on the active part; All: none */
	sp_list_want = "All";
	smode_dispatch_menu(ITEM_PART_SELECT);
	snprintf(sp.status[1], sizeof(sp.status[0]), "%s", smode_panel_status());
	sp.n[2] = sp_lists;
	sp_quit();
}

MU_TEST(objpaint_part_select_lists_all_groups_and_materials_and_picks_one)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_select);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_assert_int_eq(1, sp.n[0]);
	mu_assert_int_eq(5, sp.n[1]);
	mu_assert_string_eq("All", sp_list_items[0]);
	mu_assert_string_eq("left", sp_list_items[1]);
	mu_assert_string_eq("right", sp_list_items[2]);
	mu_assert_string_eq("A (material)", sp_list_items[3]);
	mu_assert_string_eq("B (material)", sp_list_items[4]);
	mu_check(strstr(sp.status[0], "part right") != NULL);
	mu_assert_string_eq("0 1", sp.state[0]);
	mu_assert_string_eq("1 1", sp.state[1]);
	mu_check(sp.ok[0]);
	mu_assert_int_eq(4, sp.n[2]);
	mu_check(strstr(sp.status[1], "  part ") == NULL);
}

/* View > View Colours...: Qmenu names the six elements, Qcolor's palette
 * entry becomes the chosen one's colour, in RGB; cancelling either step
 * changes nothing. */
static void body_colours(PocoActivation* activation, int session)
{
	Wndo* p;
	Pixel c;

	if (!sp_open(activation, session)) {
		return;
	}
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	if ((p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	sp.px_top[0] = proxy_px(0, 0);
	/* a palette colour the gradient's top is not */
	for (c = 1; c < 255 && pencel_rgb(c) == sp.px_top[0]; c++) {
	}
	sp.px_top[1] = pencel_rgb(c);
	/* cancelled at the menu: no Qcolor */
	sp_menu_answer = 0;
	smode_dispatch_menu(ITEM_COLOURS);
	smode_drain();
	sp.n[0] = sp_colors;
	/* cancelled at the colour */
	sp_menu_answer = 1;
	sp_color_answer = 0;
	smode_dispatch_menu(ITEM_COLOURS);
	smode_drain();
	sp.n[1] = sp_colors;
	sp.px_top[2] = proxy_px(0, 0);
	/* Background Top, colour c */
	sp_color_answer = (int)c + 1;
	smode_dispatch_menu(ITEM_COLOURS);
	smode_drain();
	sp.px_top[3] = proxy_px(0, 0);
	sp.px_top[4] = proxy_px(0, p->height - 1);
	sp.n[2] = sp_menus;
	sp_quit();
}

MU_TEST(objpaint_view_colours_sets_the_chosen_element_to_the_palette_colour)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_colours);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_assert_int_eq(GRAD_TOP_RGB, sp.px_top[0]);
	mu_assert_int_eq(6, sp_menu_count);
	mu_assert_string_eq("Background Top", sp_menu_items[0]);
	mu_assert_int_eq(0, sp.n[0]);
	mu_assert_int_eq(1, sp.n[1]);
	mu_assert_int_eq(GRAD_TOP_RGB, sp.px_top[2]);
	mu_assert_int_eq(sp.px_top[1], sp.px_top[3]);
	mu_assert_int_eq(GRAD_BOTTOM_RGB, sp.px_top[4]);
	mu_assert_int_eq(3, sp.n[2]);
	/* saved with the state at exit */
	snprintf(sp.state[0], sizeof(sp.state[0]), "grad_top=%06lx ", (unsigned long)sp.px_top[1]);
	mu_check(strstr(sp_gvar("$objpaint.state"), sp.state[0]) != NULL);
}

/*---------------------------------------------------------- Up Axis Y */

static void body_up_y(PocoActivation* activation, int session)
{
	if (!sp_open(activation, session)) {
		return;
	}
	sp.ok[0] = sp_checked(ITEM_UP_Y);
	smode_dispatch_menu(ITEM_UP_Y);
	sp.ok[1] = sp_checked(ITEM_UP_Y);
	sp_write_state();
	sp.ok[2] = strstr(sp_gvar("$objpaint.state"), " up_y=1 ") != NULL;
	smode_dispatch_menu(ITEM_UP_Y);
	sp.ok[3] = sp_checked(ITEM_UP_Y);
	sp_write_state();
	sp.ok[4] = strstr(sp_gvar("$objpaint.state"), " up_y=0 ") != NULL;
	smode_dispatch_menu(ITEM_UP_Y);
	sp_quit();
}

MU_TEST(objpaint_up_axis_y_item_toggles_option_and_checkmark)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_up_y);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_check(!sp.ok[0]);
	mu_check(sp.ok[1]);
	mu_check(sp.ok[2]);
	mu_check(!sp.ok[3]);
	mu_check(sp.ok[4]);
	/* saved at exit, on */
	mu_check(strstr(sp_gvar("$objpaint.state"), " up_y=1 ") != NULL);
}

/*---------------------------------------------------------- the Paint menu */

static bool sp_resuming;

/* The Limit items' radio marks, bit k for item ITEM_LIMIT_OFF + k. */
static int sp_limit_radio(void)
{
	int k, bits = 0;

	for (k = 0; k < 6; k++) {
		bits |= sp_checked((SHORT)(ITEM_LIMIT_OFF + k)) ? 1 << k : 0;
	}
	return bits;
}

/* The module's state word ("name=value") as write_state() saves it now. */
static bool sp_state_has(const char* word)
{
	char want[128];

	sp_write_state();
	snprintf(want, sizeof(want), " %s ", word);
	if (strstr(sp_gvar("$objpaint.state"), want) != NULL) {
		return true;
	}
	/* the last word has no space after it */
	snprintf(want, sizeof(want), " %s", word);
	{
		const char* st = sp_gvar("$objpaint.state");
		size_t ls = strlen(st), lw = strlen(want);

		return ls >= lw && strcmp(st + ls - lw, want) == 0;
	}
}

/* The Paint menu's check marks: bit 0 Connected Only, 1 Paint Backfaces,
 * 2 Texel-Size Brush. */
static int sp_paint_marks(void)
{
	return (sp_checked(ITEM_CONNECTED) ? 1 : 0) | (sp_checked(ITEM_PAINT_BACKFACES) ? 2 : 0) |
		   (sp_checked(ITEM_TEXEL_BRUSH) ? 4 : 0);
}

static void body_paint_menu(PocoActivation* activation, int session)
{
	char word[64];
	int k;

	if (!sp_open(activation, session)) {
		return;
	}
	sp.n[0] = sp_limit_radio();
	sp.n[1] = sp_paint_marks();
	sp.ok[0] = sp_state_has("limit=0");
	/* each limit item: its mark alone, and the module's mode */
	for (k = 5; k >= 0; k--) {
		smode_dispatch_menu(ITEM_LIMIT_OFF + k);
		smode_drain();
		snprintf(word, sizeof(word), "limit=%d", k);
		sp.n[2 + k] = sp_limit_radio() | (sp_state_has(word) ? 1 << 8 : 0);
	}
	/* Normal Cone: connected by default, then not */
	smode_dispatch_menu(ITEM_LIMIT_OFF + 4);
	sp.n[8] = sp_paint_marks();
	smode_dispatch_menu(ITEM_CONNECTED);
	sp.n[9] = sp_paint_marks();
	sp.ok[1] = sp_state_has("limit_connected=0");
	smode_dispatch_menu(ITEM_CONNECTED);
	sp.n[10] = sp_paint_marks();
	sp.ok[2] = sp_state_has("limit_connected=1");
	/* Part: the choice holds */
	smode_dispatch_menu(ITEM_LIMIT_OFF + 1);
	sp.n[11] = sp_paint_marks();
	/* the toggles */
	smode_dispatch_menu(ITEM_PAINT_BACKFACES);
	smode_dispatch_menu(ITEM_TEXEL_BRUSH);
	sp.n[12] = sp_paint_marks();
	sp.ok[3] = sp_state_has("paint_backfaces=1") && sp_state_has("texel_brush=1");
	smode_dispatch_menu(ITEM_PAINT_BACKFACES);
	smode_dispatch_menu(ITEM_TEXEL_BRUSH);
	sp.n[13] = sp_paint_marks();
	sp.ok[4] = sp_state_has("paint_backfaces=0") && sp_state_has("texel_brush=0");
	/* Glancing Cutoff...: cancelled, then 70 */
	smode_dispatch_menu(ITEM_GLANCING);
	sp.ok[5] = sp_state_has("glancing=80");
	sp.n[14] = sp_number_start;
	sp.n[15] = sp_number_max;
	snprintf(sp.status[0], sizeof(sp.status[0]), "%s", sp_number_head);
	sp_number_answer = 70;
	smode_dispatch_menu(ITEM_GLANCING);
	sp.ok[6] = sp_state_has("glancing=70");
	/* Seam Padding...: 3 */
	sp_number_answer = 3;
	smode_dispatch_menu(ITEM_SEAM_PADDING);
	sp.ok[7] = sp_state_has("seam_padding=3");
	sp.ok[8] = sp_number_start == 1 && sp_number_min == 0 && sp_number_max == 4;
	snprintf(sp.status[1], sizeof(sp.status[1]), "%s", sp_number_head);
	sp_number_answer = -1;
	sp_quit();
}

MU_TEST(objpaint_paint_menu_sets_limit_mode_and_radio_checkmarks)
{
	int k;

	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_paint_menu);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	/* Off by default, nothing else on */
	mu_assert_int_eq(1, sp.n[0]);
	mu_assert_int_eq(0, sp.n[1]);
	mu_check(sp.ok[0]);
	for (k = 0; k < 6; k++) {
		mu_assert_int_eq((1 << k) | (1 << 8), sp.n[2 + k]);
	}
	/* Connected Only: on for the cone by default, then off, then on */
	mu_assert_int_eq(1, sp.n[8]);
	mu_assert_int_eq(0, sp.n[9]);
	mu_check(sp.ok[1]);
	mu_assert_int_eq(1, sp.n[10]);
	mu_check(sp.ok[2]);
	mu_assert_int_eq(1, sp.n[11]);
	/* Paint Backfaces and Texel-Size Brush on, then off */
	mu_assert_int_eq(1 | 2 | 4, sp.n[12]);
	mu_check(sp.ok[3]);
	mu_assert_int_eq(1, sp.n[13]);
	mu_check(sp.ok[4]);
	/* the cutoff asked from its value, 0 .. 90; cancelling keeps it */
	mu_assert_int_eq(3, sp_numbers);
	mu_check(sp.ok[5]);
	mu_assert_int_eq(80, sp.n[14]);
	mu_assert_int_eq(90, sp.n[15]);
	mu_check(strstr(sp.status[0], "90") != NULL);
	mu_check(sp.ok[6]);
	mu_check(sp.ok[7]);
	mu_check(sp.ok[8]);
	mu_check(sp.status[1][0] != 0);
	mu_assert_int_eq(0, sp_unexpected);
}

static void body_paint_resume(PocoActivation* activation, int session)
{
	if (session > 0 || !sp_open(activation, session)) {
		return;
	}
	if (!sp_resuming) {
		smode_dispatch_menu(ITEM_LIMIT_OFF + 5); /* Plane */
		smode_dispatch_menu(ITEM_CONNECTED);
		smode_dispatch_menu(ITEM_PAINT_BACKFACES);
		smode_dispatch_menu(ITEM_TEXEL_BRUSH);
		sp_number_answer = 70;
		smode_dispatch_menu(ITEM_GLANCING);
		sp_number_answer = 3;
		smode_dispatch_menu(ITEM_SEAM_PADDING);
		sp_number_answer = -1;
		sp.n[0] = sp_limit_radio();
		sp.n[1] = sp_paint_marks();
		sp_quit();
		return;
	}
	sp.n[2] = sp_limit_radio();
	sp.n[3] = sp_paint_marks();
	sp.ok[0] = sp_state_has("limit=5") && sp_state_has("limit_connected=0") &&
			   sp_state_has("paint_backfaces=1") && sp_state_has("texel_brush=1") &&
			   sp_state_has("glancing=70") && sp_state_has("seam_padding=3");
	/* the dialogs start from the restored values */
	smode_dispatch_menu(ITEM_GLANCING);
	sp.n[4] = sp_number_start;
	smode_dispatch_menu(ITEM_SEAM_PADDING);
	sp.n[5] = sp_number_start;
	sp_quit();
}

MU_TEST(objpaint_paint_options_survive_quit_and_resume)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_paint_resume);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_assert_int_eq(1 << 5, sp.n[0]);
	mu_assert_int_eq(2 | 4, sp.n[1]);
	/* the next run resumes */
	sp_resuming = true;
	sp.begin[0] = Err_uninit;
	sp_run(body_paint_resume);
	sp_resuming = false;
	mu_assert_int_eq(0, sp_unexpected);
	mu_assert_int_eq(1, sp_questions); /* replace; the resume asks nothing */
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_assert_int_eq(1 << 5, sp.n[2]);
	mu_assert_int_eq(2 | 4, sp.n[3]);
	mu_check(sp.ok[0]);
	mu_assert_int_eq(70, sp.n[4]);
	mu_assert_int_eq(3, sp.n[5]);
}

/*--------------------------------------------------------------- resume */

static void body_resume(PocoActivation* activation, int session)
{
	Wndo* p;

	if (session > 0 || !sp_open(activation, session)) {
		return;
	}
	if (!sp_resuming) {
		smode_dispatch_menu(ITEM_MIXED);
		smode_drain();
		if ((p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
			return;
		}
		sp_key(']', 0);
		sp_drag(SMODE_VIEW_PROXY, p->width / 2, p->height / 2, 14, -6, SMODE_ALT);
		sp_drag(SMODE_VIEW_PROXY, p->width / 2, p->height / 2, 9, 0, SMODE_ALT | SMODE_CTRL);
		sp.cam[0] = sp_camera();
		sp_quit();
		return;
	}
	sp.n[0] = smode_layout();
	sp.n[1] = sp_radio();
	snprintf(sp.status[0], sizeof(sp.status[0]), "%s", smode_panel_status());
	sp.cam[1] = sp_camera();
	sp_quit();
}

MU_TEST(objpaint_camera_and_layout_survive_quit_and_resume)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_resume);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_check(sp.cam[0].ok);
	mu_assert_string_eq("3", sp_gvar("$objpaint.layout"));
	/* the next run resumes */
	sp_resuming = true;
	sp.begin[0] = Err_uninit;
	sp_run(body_resume);
	sp_resuming = false;
	mu_assert_int_eq(0, sp_unexpected);
	mu_assert_int_eq(1, sp_files);
	mu_assert_int_eq(1, sp_questions); /* replace; the resume asks nothing */
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_assert_int_eq(SMODE_LAYOUT_SPLIT, sp.n[0]);
	mu_assert_int_eq(4 | 32, sp.n[1]);
	mu_check(strstr(sp.status[0], "part left") != NULL);
	mu_check(same_camera(&sp.cam[1], &sp.cam[0]));
}

/*---------------------------------------------------------- live drags */

#define NAV_MOVES 10

/* Does view's ref hold its window's indices? */
static bool sp_ref_matches(int view)
{
	Wndo* w = smode_view_wndo(view);
	uint32_t* direct;
	UBYTE* ref;
	UBYTE* row;
	bool same = true;
	int y;

	if (w == NULL || smode_view_buffers(view, &direct, &ref) < Success ||
		(row = malloc((size_t)w->width)) == NULL) {
		return false;
	}
	for (y = 0; y < w->height && same; y++) {
		pj_get_hseg(w, row, 0, (Coor)y, w->width);
		same = memcmp(row, ref + (size_t)y * w->width, (size_t)w->width) == 0;
	}
	free(row);
	return same;
}

/* An Alt drag in the 3D view: what it rendered and presented, where the
 * cursor was at each present, and the ref copies. */
static void body_nav_present(PocoActivation* activation, int session)
{
	Wndo* p;
	unsigned long r0, reads0;
	int i;

	if (!sp_open(activation, session)) {
		return;
	}
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	if ((p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	smode_redraw(SMODE_VIEW_PROXY); /* ref as the window is now */
	r0 = smode_view_renders(SMODE_VIEW_PROXY);
	reads0 = smode_view_ref_reads(SMODE_VIEW_PROXY);
	sp_count_presents();
	sp.ok[0] =
		sp_drag_path(SMODE_VIEW_PROXY, p->width / 2, p->height / 2, NAV_MOVES, 3, 1, SMODE_ALT);
	sp_stop_presents();
	sp.n[0] = (int)(sp_dispatch_renders[SMODE_VIEW_PROXY] - r0);
	sp.n[1] = sp_presents;
	sp.ok[1] =
		sp_every_render_presented(SMODE_VIEW_PROXY, r0, sp_dispatch_renders[SMODE_VIEW_PROXY]);
	/* the cursor at each present of a move: drawn, one move on from the
	 * last (the first present may show the click before any move) */
	sp.ok[2] = sp_presents >= NAV_MOVES && sp_presents <= SP_PR_CAP;
	for (i = sp_presents - NAV_MOVES; sp.ok[2] && i < sp_presents; i++) {
		sp.ok[2] = sp_pr_vis[i] &&
				   (i == sp_presents - NAV_MOVES ||
					(sp_pr_x[i] - sp_pr_x[i - 1] == 3 && sp_pr_y[i] - sp_pr_y[i - 1] == 1));
	}
	/* navigation leaves the window alone: no ref copy */
	sp.n[2] = (int)(smode_view_ref_reads(SMODE_VIEW_PROXY) - reads0);
	sp.ok[3] = sp_ref_matches(SMODE_VIEW_PROXY);
	/* a write to the window: the next ModeRedraw copies it */
	reads0 = smode_view_ref_reads(SMODE_VIEW_PROXY);
	pj_put_dot((Raster*)p, 5, (Coor)(p->width / 3), (Coor)(p->height / 3));
	smode_redraw(SMODE_VIEW_PROXY);
	sp.n[3] = (int)(smode_view_ref_reads(SMODE_VIEW_PROXY) - reads0);
	sp.ok[4] = sp_ref_matches(SMODE_VIEW_PROXY);
	sp_quit();
}

MU_TEST(drag_in_the_3d_view_presents_every_rendered_frame)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_nav_present);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_check(sp.ok[0]);
	mu_assert_int_eq(NAV_MOVES, sp.n[0]); /* one render per move */
	mu_check(sp.n[1] > 0);
	mu_check(sp.ok[1]);                 /* each one presented */
	mu_check(sp.n[1] <= NAV_MOVES + 1); /* and not more than once */
}

MU_TEST(cursor_moves_on_screen_during_a_navigation_drag)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_nav_present);
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_check(sp.ok[2]);
}

MU_TEST(proxy_moderedraw_skips_the_ref_copy_when_the_window_is_unchanged)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_nav_present);
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_assert_int_eq(NAV_MOVES, sp.n[0]);
	mu_assert_int_eq(0, sp.n[2]);
	mu_check(sp.ok[3]);
	mu_assert_int_eq(1, sp.n[3]);
	mu_check(sp.ok[4]);
}

/* Alt+Shift and Alt+Ctrl drags in the 2D view of the Mixed layout. */
static void body_2d_present(PocoActivation* activation, int session)
{
	Wndo* t;
	unsigned long r0;
	int s0, x0, y0, s1, x1, y1;

	if (!sp_open(activation, session)) {
		return;
	}
	smode_dispatch_menu(ITEM_MIXED);
	smode_drain();
	if ((t = smode_view_wndo(SMODE_VIEW_TEXTURE)) == NULL) {
		return;
	}
	smode_set_texture_zoom(8, 2, 2);
	smode_drain();
	/* pan: a texel a move */
	smode_texture_zoom(&s0, &x0, &y0);
	r0 = smode_view_renders(SMODE_VIEW_TEXTURE);
	sp_count_presents();
	sp.ok[0] = sp_drag_path(SMODE_VIEW_TEXTURE, t->width / 2, t->height / 2, 6, -8, -4,
							SMODE_ALT | SMODE_SHIFT);
	sp_stop_presents();
	smode_texture_zoom(&s1, &x1, &y1);
	sp.ok[1] = s1 == s0 && x1 == x0 + 6; /* y is at its limit */
	sp.n[0] = (int)(sp_dispatch_renders[SMODE_VIEW_TEXTURE] - r0);
	sp.n[1] = sp_presents;
	sp.ok[2] =
		sp_every_render_presented(SMODE_VIEW_TEXTURE, r0, sp_dispatch_renders[SMODE_VIEW_TEXTURE]);
	/* zoom: out a step a move, 8 to 6, 4, 3 */
	r0 = smode_view_renders(SMODE_VIEW_TEXTURE);
	sp_count_presents();
	sp.ok[3] = sp_drag_path(SMODE_VIEW_TEXTURE, t->width - 4, t->height / 2, 3, -32, 0,
							SMODE_ALT | SMODE_CTRL);
	sp_stop_presents();
	smode_texture_zoom(&s1, &x1, &y1);
	sp.n[2] = s1;
	sp.n[3] = (int)(sp_dispatch_renders[SMODE_VIEW_TEXTURE] - r0);
	sp.n[4] = sp_presents;
	sp.ok[4] =
		sp_every_render_presented(SMODE_VIEW_TEXTURE, r0, sp_dispatch_renders[SMODE_VIEW_TEXTURE]);
	sp_quit();
}

MU_TEST(pan_and_zoom_drags_in_the_2d_view_present_while_dragging)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_2d_present);
	mu_check(sp_fresh_ok());
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_check(sp.ok[0]);
	mu_check(sp.ok[1]);
	mu_check(sp.n[0] >= 6);
	mu_check(sp.n[1] >= 6);
	mu_check(sp.ok[2]);
	mu_check(sp.ok[3]);
	mu_assert_int_eq(3, sp.n[2]);
	mu_check(sp.n[3] >= 3);
	mu_check(sp.n[4] >= 3);
	mu_check(sp.ok[4]);
}

/* PhysicalPollInput's C side, with the pen up: still, a ModeRedraw, a
 * move. */
static void body_poll_present(PocoActivation* activation, int session)
{
	Wndo* p;
	Rectangle r;
	int i, x, y;

	if (!sp_open(activation, session)) {
		return;
	}
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	if ((p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	smode_view_rect(SMODE_VIEW_PROXY, &r);
	x = r.x + p->width / 2;
	y = r.y + p->height / 2;
	sp_step_count = 0;
	for (i = 0; i < 12; i++) {
		sp_steps[sp_step_count++] = (Sp_step){(SHORT)x, (SHORT)y, 0};
	}
	sp_steps[sp_step_count++] = (Sp_step){(SHORT)(x + 5), (SHORT)y, 0};
	sp_steps[sp_step_count++] = (Sp_step){(SHORT)(x + 5), (SHORT)y, 0};
	sp_steps[sp_step_count++] = (Sp_step){(SHORT)(x + 5), (SHORT)y, 0};
	sp_step_ix = 0;
	sp_install_driver(x, y);
	pj_set_input_wait_hook(sp_fake_wait);
	check_input(ANY_INPUT); /* the cursor at x, y */
	sp_count_presents();
	for (i = 0; i < 5; i++) {
		check_input_paced(ANY_INPUT); /* nothing changes */
	}
	sp.n[0] = sp_presents;
	smode_redraw(SMODE_VIEW_PROXY);
	check_input_paced(ANY_INPUT); /* presents the new picture */
	sp.n[1] = sp_presents;
	for (i = 0; i < 4; i++) {
		check_input_paced(ANY_INPUT); /* nothing again */
	}
	sp.n[2] = sp_presents;
	check_input_paced(ANY_INPUT); /* reads the move */
	check_input_paced(ANY_INPUT); /* presents the cursor there */
	check_input_paced(ANY_INPUT);
	sp.n[3] = sp_presents;
	sp_stop_presents();
	pj_set_input_wait_hook(NULL);
	sp_remove_driver();
	sp_quit();
}

MU_TEST(physical_poll_input_presents_only_when_something_changed)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_poll_present);
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_assert_int_eq(0, sp.n[0]);
	mu_assert_int_eq(1, sp.n[1]);
	mu_assert_int_eq(1, sp.n[2]);
	mu_assert_int_eq(2, sp.n[3]);
}

/* An Alt drag that stops with the pen down for a second of the fake
 * clock: how many polls that took. */
static void body_still_drag(PocoActivation* activation, int session)
{
	Wndo* p;
	Rectangle r;
	bool used = false;
	int x, y;

	if (!sp_open(activation, session)) {
		return;
	}
	smode_dispatch_menu(ITEM_3D);
	smode_drain();
	if ((p = smode_view_wndo(SMODE_VIEW_PROXY)) == NULL) {
		return;
	}
	smode_view_rect(SMODE_VIEW_PROXY, &r);
	x = p->width / 2;
	y = p->height / 2;
	sp_step_count = 0;
	sp_steps[sp_step_count++] = (Sp_step){(SHORT)(r.x + x + 4), (SHORT)(r.y + y), MBPEN};
	sp_step_ix = 0;
	sp_install_driver(r.x + x, r.y + y);
	sp_fake_ms = 0;
	sp_waits = sp_polls = sp_hold_polls = 0;
	sp_hold_until = 1000;
	sp_hold_buttons = MBPEN;
	sp_after_buttons = 0;
	pj_set_input_wait_hook(sp_fake_wait);
	smode_dispatch_click(SMODE_VIEW_PROXY, x, y, SMODE_BUTTON_PEN, SMODE_ALT, &used);
	pj_set_input_wait_hook(NULL);
	sp.ok[0] = used;
	sp.n[0] = sp_hold_polls;
	sp.n[1] = (int)sp_fake_ms;
	sp_remove_driver();
	smode_drain();
	sp_quit();
}

MU_TEST(a_drag_loop_does_not_busy_spin)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_still_drag);
	mu_assert_int_eq(Success, sp.begin[0]);
	mu_check(sp.ok[0]);
	/* a second of the pen held still: at most a poll every few ms */
	mu_check(sp.n[1] >= 1000);
	mu_check(sp.n[0] > 0);
	mu_check(sp.n[0] <= 1000 / 2);
}

/* The menu loop's wait with the mouse still for a second of the fake
 * clock, then a click. */
static void body_idle(PocoActivation* activation, int session)
{
	Wndo* t;
	Rectangle r;

	if (!sp_open(activation, session)) {
		return;
	}
	if ((t = smode_view_wndo(SMODE_VIEW_TEXTURE)) == NULL) {
		return;
	}
	smode_view_rect(SMODE_VIEW_TEXTURE, &r);
	sp_step_count = 0;
	sp_step_ix = 0;
	sp_install_driver(r.x + t->width / 2, r.y + t->height / 2);
	check_input(ANY_INPUT);
	sp_fake_ms = 0;
	sp_waits = sp_polls = sp_hold_polls = 0;
	sp_hold_until = 1000;
	sp_hold_buttons = 0;
	sp_after_buttons = MBPEN;
	pj_set_input_wait_hook(sp_fake_wait);
	sp_count_presents();
	wait_input(ANY_CLICK);
	sp_stop_presents();
	pj_set_input_wait_hook(NULL);
	sp.n[0] = sp_presents;
	sp.n[1] = sp_hold_polls;
	sp.n[2] = (int)sp_fake_ms;
	sp_remove_driver();
	sp_quit();
}

MU_TEST(idle_menu_loop_does_not_present_when_nothing_changed)
{
	mu_check(sp_begin());
	memset(&sp, 0, sizeof(sp));
	sp_run(body_idle);
	mu_assert_int_eq(Success, sp.begin[0]);
	/* the screen as the wait began, then nothing for a second */
	mu_check(sp.n[0] <= 1);
	mu_check(sp.n[2] >= 1000);
	mu_check(sp.n[1] > 0);
	mu_check(sp.n[1] <= 1000 / 2);
}

MU_TEST_SUITE(objpaint_3d_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(proxy_layout_shows_the_rasterized_model_over_the_whole_screen);
	MU_RUN_TEST(painting_in_the_2d_view_refreshes_the_3d_picture_within_one_waitask_tick);
	MU_RUN_TEST(ctrl_click_in_the_split_3d_view_picks_the_part_under_the_click);
	MU_RUN_TEST(ring_on_the_real_module_is_clipped_at_the_model_edge);
	MU_RUN_TEST(layout_switch_between_texture_proxy_and_split_keeps_camera_and_zoom);
	MU_RUN_TEST(split_drain_cost_is_reported);
	MU_RUN_TEST(objpaint_view_menu_switches_layout_and_radio_checkmarks);
	MU_RUN_TEST(objpaint_alt_drag_orbits_shift_pans_ctrl_dollies_with_boomer_precedence);
	MU_RUN_TEST(objpaint_plain_alt_drag_does_nothing_in_the_2d_view);
	MU_RUN_TEST(objpaint_layout_switch_refits_the_scripts_framing_and_keeps_the_users_camera);
	MU_RUN_TEST(objpaint_f_frames_active_part_and_shift_f_frames_all);
	MU_RUN_TEST(objpaint_f_over_the_2d_view_returns_to_100_percent);
	MU_RUN_TEST(objpaint_ctrl_click_selects_the_part_under_the_cursor);
	MU_RUN_TEST(objpaint_bracket_keys_step_parts_and_status_line_names_the_part);
	MU_RUN_TEST(objpaint_part_select_lists_all_groups_and_materials_and_picks_one);
	MU_RUN_TEST(objpaint_view_colours_sets_the_chosen_element_to_the_palette_colour);
	MU_RUN_TEST(objpaint_up_axis_y_item_toggles_option_and_checkmark);
	MU_RUN_TEST(objpaint_camera_and_layout_survive_quit_and_resume);
	MU_RUN_TEST(objpaint_paint_menu_sets_limit_mode_and_radio_checkmarks);
	MU_RUN_TEST(objpaint_paint_options_survive_quit_and_resume);
	MU_RUN_TEST(drag_in_the_3d_view_presents_every_rendered_frame);
	MU_RUN_TEST(cursor_moves_on_screen_during_a_navigation_drag);
	MU_RUN_TEST(proxy_moderedraw_skips_the_ref_copy_when_the_window_is_unchanged);
	MU_RUN_TEST(pan_and_zoom_drags_in_the_2d_view_present_while_dragging);
	MU_RUN_TEST(physical_poll_input_presents_only_when_something_changed);
	MU_RUN_TEST(a_drag_loop_does_not_busy_spin);
	MU_RUN_TEST(idle_menu_loop_does_not_present_when_nothing_changed);
}

int main(void)
{
	MU_RUN_SUITE(objpaint_3d_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
