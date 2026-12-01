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
 * the brush ring over the model's right edge. */

#define INPUT_INTERNALS
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL.h>
#include <poco/poco.h>

#include "brush.h"
#include "errcodes.h"
#include "golden_frame.h"
#include "input.h"
#include "jimk.h"
#include "present.h"
#include "qpoco.h"
#include "smode.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "wndo.h"
#include "zoom.h"

#ifndef OBJPAINT_POE
#error OBJPAINT_POE must name the built objpaint.poe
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

static void test_teardown(void)
{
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

static Errcode run_body(PocoActivation* activation, void* data)
{
	(void)data;
	act = activation;
	session_body(activation);
	act = NULL;
	return Success;
}

/* Run the script on the quad (grid > 0: a grid of that many quads a side)
 * with the session opening in layout; body runs the session. */
static Errcode run_script(Session_body body, int layout, int grid)
{
	static char script[4096];
	char obj[1024];
	char path[1024];
	char mu[1024];
	char poe[1024];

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
	return qrun_pocofile(path, false);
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

MU_TEST_SUITE(objpaint_3d_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(proxy_layout_shows_the_rasterized_model_over_the_whole_screen);
	MU_RUN_TEST(painting_in_the_2d_view_refreshes_the_3d_picture_within_one_waitask_tick);
	MU_RUN_TEST(ctrl_click_in_the_split_3d_view_picks_the_part_under_the_click);
	MU_RUN_TEST(ring_on_the_real_module_is_clipped_at_the_model_edge);
	MU_RUN_TEST(layout_switch_between_texture_proxy_and_split_keeps_camera_and_zoom);
	MU_RUN_TEST(split_drain_cost_is_reported);
}

int main(void)
{
	MU_RUN_SUITE(objpaint_3d_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
