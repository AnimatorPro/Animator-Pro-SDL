/* test_smode_paint.c - painting in a script mode's proxy view (design
 * 4.12.3): the pen-down swaps the view's window in as the pencel, the
 * current pen tool runs on the module's index image, the stroke hooks in
 * tti_input flush each stroke into the real pencel, and the swap is undone
 * when the tool returns.
 *
 * The module is a fake ops table: its index image is a pattern of 16x16
 * blocks, its paint mask protects the columns GUARD_X0 to GUARD_X1, it refuses a
 * pen-down left of REFUSE_X, and its bake writes each changed pixel's index
 * into the texture at the pixel's position modulo the texture's size. */

#define INPUT_INTERNALS
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <poco/poco.h>

#include "ani_poco_services.h"
#include "errcodes.h"
#include "idriver.h"
#include "inks.h"
#include "input.h"
#include "jimk.h"
#include "mask.h"
#include "options.h"
#include "pentools.h"
#include "qpoco.h"
#include "rastcurs.h"
#include "rastext.h"
#include "redo.h"
#include "render.h"
#include "smode.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "wndo.h"
#include "zoom.h"

/*----------------------------------------------------------------------------
 * Scripted input (as test_smode_view.c)
 *--------------------------------------------------------------------------*/

typedef struct {
	SHORT x, y;
	LONG buttons;
	USHORT key;
	void (*probe)(void);
} Step;

#define MAX_STEPS 160

static Step steps[MAX_STEPS];
static int step_count;
static int step_ix;
static int tail_polls;
static LONG drv_pos[3], drv_min[3], drv_max[3], drv_clipmax[3];
static UBYTE drv_flags[3];
static Idriver step_drv;
static Idriver* saved_drv;
static LONG saved_p[2], saved_q[2];
static bool driver_installed;

/* Steps, then Escape while the session is idle (so the loop ends), and
 * Escape and right clicks if anything else waits. */
static Errcode step_input(Idriver* idr)
{
	idr->buttons = 0;
	idr->key_code = 0;
	if (step_ix < step_count) {
		const Step* s = &steps[step_ix++];

		if (s->probe != NULL) {
			s->probe();
		}
		drv_pos[0] = s->x;
		drv_pos[1] = s->y;
		idr->buttons = s->buttons;
		idr->key_code = s->key;
		return Success;
	}
	++tail_polls;
	if ((tail_polls & 1) != 0) {
		idr->key_code = ESCKEY;
	} else if (tail_polls > 200 && (tail_polls & 3) == 2) {
		idr->buttons = MBRIGHT;
	}
	return Success;
}

static Idr_library step_lib = {NULL, NULL, step_input, NULL};

static void add_step(int x, int y, LONG buttons, USHORT key, void (*probe)(void))
{
	Step* s;

	if (step_count >= MAX_STEPS) {
		return;
	}
	s = &steps[step_count++];
	s->x = (SHORT)x;
	s->y = (SHORT)y;
	s->buttons = buttons;
	s->key = key;
	s->probe = probe;
}

/* A click at x, y: there, down, up, up. */
static void add_click(int x, int y)
{
	add_step(x, y, 0, 0, NULL);
	add_step(x, y, MBPEN, 0, NULL);
	add_step(x, y, 0, 0, NULL);
	add_step(x, y, 0, 0, NULL);
}

static void add_right_click(int x, int y)
{
	add_step(x, y, 0, 0, NULL);
	add_step(x, y, MBRIGHT, 0, NULL);
	add_step(x, y, 0, 0, NULL);
}

static void add_key(int x, int y, USHORT key)
{
	add_step(x, y, 0, key, NULL);
	add_step(x, y, 0, 0, NULL);
}

/* A pen-down drag through screen points pts[0..n-1], then up.  probe runs
 * on the poll before the last point, inside the stroke. */
static void add_drag(const int* pts, int n, void (*probe)(void))
{
	int i;

	add_step(pts[0], pts[1], 0, 0, NULL);
	for (i = 0; i < n; i++) {
		add_step(pts[2 * i], pts[2 * i + 1], MBPEN, 0, i == n - 1 ? probe : NULL);
	}
	add_step(pts[2 * (n - 1)], pts[2 * (n - 1) + 1], 0, 0, NULL);
	add_step(pts[2 * (n - 1)], pts[2 * (n - 1) + 1], 0, 0, NULL);
}

static void install_driver(int x, int y)
{
	int i;

	memset(&step_drv, 0, sizeof(step_drv));
	step_drv.lib = &step_lib;
	step_drv.channel_count = 2;
	step_drv.does_keys = 1;
	step_drv.pos = drv_pos;
	step_drv.min = drv_min;
	step_drv.max = drv_max;
	step_drv.clipmax = drv_clipmax;
	step_drv.flags = drv_flags;
	for (i = 0; i < 2; i++) {
		drv_min[i] = 0;
		drv_max[i] = drv_clipmax[i] = 4000;
		saved_p[i] = icb.p[i];
		saved_q[i] = icb.q[i];
		icb.p[i] = icb.q[i] = 1;
	}
	drv_pos[0] = x;
	drv_pos[1] = y;
	saved_drv = icb.idriver;
	icb.idriver = &step_drv;
	driver_installed = true;
	step_ix = 0;
	tail_polls = 0;
}

static void remove_driver(void)
{
	int i;

	if (!driver_installed) {
		return;
	}
	icb.idriver = saved_drv;
	for (i = 0; i < 2; i++) {
		icb.p[i] = saved_p[i];
		icb.q[i] = saved_q[i];
	}
	icb.state = icb.hitstate = 0;
	icb.inkey = 0;
	icb.reuse = 0;
	driver_installed = false;
}

/*----------------------------------------------------------------------------
 * The script and the session
 *--------------------------------------------------------------------------*/

#define PAINT_SCRIPT                                                         \
	"int clicks, cview, cx, cy, click_w, click_h, start_layout;\n"           \
	"int refreshes, ref_w, ref_h;\n"                                         \
	"void mode_enter(void)\n{\n"                                             \
	"\tModeSetLayout(start_layout);\n"                                       \
	"}\n"                                                                    \
	"void mode_menu(int id)\n{\n}\n"                                         \
	"Boolean mode_click(int view, int x, int y, int buttons, int mods)\n{\n" \
	"\tclicks = clicks + 1;\n"                                               \
	"\tcview = view;\n\tcx = x;\n\tcy = y;\n"                                \
	"\tGetScreenSize(GetPicScreen(), &click_w, &click_h);\n"                 \
	"\treturn 1;\n"                                                          \
	"}\n"                                                                    \
	"void mode_refresh(int dirty)\n{\n"                                      \
	"\trefreshes = refreshes + 1;\n"                                         \
	"\tGetScreenSize(GetPicScreen(), &ref_w, &ref_h);\n"                     \
	"}\n"                                                                    \
	"int main(int argc, char **argv)\n{\n"                                   \
	"\tstart_layout = 2;\n"                                                  \
	"\tEnterMode(\"paint\", 1);\n"                                           \
	"\treturn 0;\n"                                                          \
	"}\n"

#define PAINT_MU "Pull paint\n{\n\"Paint\",100\n\t{\n\t\"Item\",101\n\t}\n}\n"

typedef void (*Session_body)(void);

static Session_body session_body;
static PocoActivation* act;
static Errcode body_begin;

static Errcode run_body(PocoActivation* activation, void* data)
{
	(void)data;
	act = activation;
	session_body();
	act = NULL;
	return Success;
}

static int write_file(const char* path, const char* text)
{
	FILE* f = fopen(path, "w");

	if (f == NULL) {
		return -1;
	}
	fputs(text, f);
	fclose(f);
	return 0;
}

static Errcode run_paint_script(Session_body body)
{
	char path[1024];
	char mu[1024];

	session_body = body;
	body_begin = Err_uninit;
	smode_set_runner(run_body, NULL);
	snprintf(path, sizeof(path), "%s/paint.poc", undo_fixture_dir());
	snprintf(mu, sizeof(mu), "%s/paint.mu", undo_fixture_dir());
	if (write_file(path, PAINT_SCRIPT) < 0 || write_file(mu, PAINT_MU) < 0) {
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

/*----------------------------------------------------------------------------
 * The fake module
 *--------------------------------------------------------------------------*/

#define REFUSE_X 16 /* left of this a pen-down is not paintable */
/* the paint mask protects these columns */
#define GUARD_X0 100
#define GUARD_X1 108
#define MAX_BAKES 8
#define PEN_COLOR 0x47
/* A key nothing takes: it ends a tool waiting for its next stroke. */
#define END_KEY 'x'

static Pixel index_px(int x, int y)
{
	return (Pixel)(40 + (((x / 16) + (y / 16)) & 7));
}

static struct {
	int render, render_clean, render_index, stroke_begin, bake, texture_changed, frame_changed;
	char order[64]; /* 'S' stroke_begin, 'B' bake, 'I' render_index */
	int order_n;
	bool bake_writes_nothing;
	Rcel* real_pencel;
	Rcel* real_undof;
	bool bake_not_real, texture_changed_not_real, frame_changed_not_real;
	bool bake_suspended;    /* the global undo was suspended at a bake */
	bool bake_outside_rect; /* before and after differ outside rect */
	bool bake_in_guard;     /* a changed pixel in the protected columns */
	bool bake_before_wrong; /* before is not the index image */
	int bake_changed[MAX_BAKES];
	Rectangle bake_rect[MAX_BAKES];
	unsigned bake_flags;
	int index_w, index_h, mask_w, mask_h;
	bool index_window_pencel; /* vb.pencel was the real pencel at render_index */
	int begin_x, begin_y;
	bool begin_mask_clear;
	int written;
} fake;

static int fake_ud;

static void fake_note(char what)
{
	if (fake.order_n < (int)sizeof(fake.order) - 1) {
		fake.order[fake.order_n++] = what;
	}
}

static void fake_render(void* ud, int view, int kind, const AniModeDirect* out,
						const AniModeTexXform* tx, unsigned flags)
{
	int x, y;

	(void)ud;
	(void)view;
	(void)tx;
	if (kind != SMODE_VIEW_PROXY) {
		return;
	}
	fake.render++;
	if (flags & SMODE_RENDER_CLEAN) {
		fake.render_clean++;
	}
	for (y = 0; y < out->height; y++) {
		for (x = 0; x < out->width; x++) {
			out->pixels[(size_t)y * out->pitch + x] = 0x00102030u;
		}
	}
}

static void fake_render_index(void* ud, int view, Rcel* target, Pixel fill)
{
	Pixel row[1024];
	int x, y;

	(void)ud;
	(void)view;
	(void)fill;
	fake.render_index++;
	fake_note('I');
	fake.index_w = target->width;
	fake.index_h = target->height;
	fake.index_window_pencel = vb.pencel == fake.real_pencel;
	for (y = 0; y < target->height; y++) {
		for (x = 0; x < target->width && x < 1024; x++) {
			row[x] = index_px(x, y);
		}
		pj_put_hseg(target, row, 0, y, target->width);
	}
}

static bool fake_stroke_begin(void* ud, int x, int y, Bitmap* mask)
{
	int mx, my;

	(void)ud;
	fake.stroke_begin++;
	fake_note('S');
	fake.begin_x = x;
	fake.begin_y = y;
	fake.mask_w = mask->width;
	fake.mask_h = mask->height;
	fake.begin_mask_clear = true;
	for (my = 0; my < mask->height; my++) {
		for (mx = 0; mx < mask->width; mx++) {
			if (pj_get_dot(mask, mx, my) != 0) {
				fake.begin_mask_clear = false;
			}
		}
	}
	for (my = 0; my < mask->height; my++) {
		for (mx = GUARD_X0; mx < GUARD_X1 && mx < mask->width; mx++) {
			pj_put_dot(mask, 1, mx, my);
		}
	}
	return x >= REFUSE_X;
}

static int fake_stroke_bake(void* ud, Rcel* before, Rcel* after, const Rectangle* rect,
							Rcel* texture, Bitmap* user_mask, unsigned flags)
{
	int x, y, n = 0;

	(void)ud;
	(void)user_mask;
	if (fake.bake < MAX_BAKES) {
		fake.bake_rect[fake.bake] = *rect;
	}
	fake.bake_flags = flags;
	fake_note('B');
	if (vb.pencel != fake.real_pencel || texture != fake.real_pencel || undof != fake.real_undof) {
		fake.bake_not_real = true;
	}
	if (undo_global_suspended()) {
		fake.bake_suspended = true;
	}
	for (y = 0; y < before->height; y++) {
		for (x = 0; x < before->width; x++) {
			Pixel b = pj_get_dot(before, x, y);
			Pixel a = pj_get_dot(after, x, y);
			bool in = x >= rect->x && x < rect->x + rect->width && y >= rect->y &&
					  y < rect->y + rect->height;

			if (b != index_px(x, y)) {
				fake.bake_before_wrong = true;
			}
			if (a == b) {
				continue;
			}
			if (!in) {
				fake.bake_outside_rect = true;
			}
			if (x >= GUARD_X0 && x < GUARD_X1) {
				fake.bake_in_guard = true;
			}
			n++;
			if (!fake.bake_writes_nothing) {
				pj_put_dot(texture, a, x % texture->width, y % texture->height);
			}
		}
	}
	if (fake.bake < MAX_BAKES) {
		fake.bake_changed[fake.bake] = n;
	}
	fake.bake++;
	if (fake.bake_writes_nothing) {
		return 0;
	}
	fake.written += n;
	return n;
}

static void fake_texture_changed(void* ud, Rcel* texture, const Rectangle* rect)
{
	(void)ud;
	(void)rect;
	fake.texture_changed++;
	if (texture != fake.real_pencel || vb.pencel != fake.real_pencel) {
		fake.texture_changed_not_real = true;
	}
}

static void fake_frame_changed(void* ud, int frame_ix, const Cmap* cmap)
{
	(void)ud;
	(void)frame_ix;
	(void)cmap;
	fake.frame_changed++;
	if (vb.pencel != fake.real_pencel || undof != fake.real_undof) {
		fake.frame_changed_not_real = true;
	}
}

static const AniModeViewOps paint_ops = {
	fake_render, fake_render_index,    fake_stroke_begin,  fake_stroke_bake, NULL,
	NULL,        fake_texture_changed, fake_frame_changed,
};

static void fake_reset(void)
{
	memset(&fake, 0, sizeof(fake));
	fake.real_pencel = vb.pencel;
	fake.real_undof = undof;
}

/*----------------------------------------------------------------------------
 * Tools
 *--------------------------------------------------------------------------*/

static Pentool* saved_ptool;
static bool ptool_saved;

static void use_tool(SHORT id, int ink)
{
	Pentool* pt = id_find_option(ptool_list, id);

	if (!ptool_saved) {
		saved_ptool = vl.ptool;
		ptool_saved = true;
	}
	if (pt != NULL) {
		vl.ptool = pt;
	}
	id_set_curink(ink);
	vs.ccolor = PEN_COLOR;
	vs.fillp = 1;
	vs.use_brush = 0;
	vs.use_grid = 0;
	vs.use_mask = 0;
	vs.make_mask = 0;
	vs.multi = 0;
	vs.cycle_draw = 0;
	set_render_clip(NULL);
}

/* A pen tool that records what it ran against. */
static struct {
	int calls;
	Wndo* w;
	int w_w, w_h; /* its size */
	bool input_ok;
	SHORT mx, my;
	Rcel* pencel;
	int undof_w, undof_h, mask_w, mask_h;
	BYTE use_mask, make_mask, multi, zoom_open;
	Wndo* zoomwndo;
	bool suspended, armed, hooks;
	Pixel at_px; /* the window's pixel at the probe point */
	int px, py;  /* the probe point, window coordinates */
	int paint;   /* pixels to paint: 0 none, < 0 the index already there */
	unsigned long undo_before;
} tool;

static Errcode probe_doptool(Pentool* pt, Wndo* w)
{
	int i;

	(void)pt;
	tool.calls++;
	tool.w = w;
	tool.w_w = w->width;
	tool.w_h = w->height;
	tool.input_ok = pti_input();
	tool.mx = icb.mx;
	tool.my = icb.my;
	tool.pencel = vb.pencel;
	tool.undof_w = undof->width;
	tool.undof_h = undof->height;
	tool.mask_w = mask_rast != NULL ? mask_rast->width : -1;
	tool.mask_h = mask_rast != NULL ? mask_rast->height : -1;
	tool.use_mask = vs.use_mask;
	tool.make_mask = vs.make_mask;
	tool.multi = vs.multi;
	tool.zoom_open = vs.zoom_open;
	tool.zoomwndo = vl.zoomwndo;
	tool.suspended = undo_global_suspended();
	tool.armed = smode_proxy_stroke_armed();
	tool.hooks = pentool_stroke_flush != NULL && pentool_stroke_begin != NULL;
	tool.at_px = pj_get_dot(vb.pencel, tool.px, tool.py);
	if (tool.input_ok) {
		for (i = 0; i < (tool.paint < 0 ? -tool.paint : tool.paint); i++) {
			int x = tool.mx + i, y = tool.my;
			Pixel c = tool.paint < 0 ? pj_get_dot(vb.pencel, x, y) : PEN_COLOR;

			pj_put_dot(vb.pencel, c, x, y);
		}
	}
	return Success;
}

static Pentool probe_tool;

static void use_probe_tool(int paint)
{
	memset(&tool, 0, sizeof(tool));
	tool.paint = paint;
	memset(&probe_tool, 0, sizeof(probe_tool));
	probe_tool.ot.name = "probe";
	probe_tool.ot.type = PTOOL_OPT;
	probe_tool.ot.id = TEST_PTOOL;
	probe_tool.doptool = probe_doptool;
	probe_tool.cursor = &plain_ptool_cursor.hdr;
	if (!ptool_saved) {
		saved_ptool = vl.ptool;
		ptool_saved = true;
	}
	vl.ptool = &probe_tool;
}

/*----------------------------------------------------------------------------
 * Fixture
 *--------------------------------------------------------------------------*/

static void test_setup(void)
{
	step_count = 0;
	ptool_saved = false;
	memset(&fake, 0, sizeof(fake));
}

static void test_teardown(void)
{
	remove_driver();
	if (ptool_saved) {
		vl.ptool = saved_ptool;
		ptool_saved = false;
	}
	id_set_curink(opq_INKID);
	smode_set_runner(NULL, NULL);
	if (vs.zoom_open && vl.zoomwndo != NULL && !zoom_view_attached()) {
		close_zwinmenu();
	}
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

static const AniModeViewService* view_service(void)
{
	return (const AniModeViewService*)ani_poco_find_service(SMODE_VIEW_SERVICE_NAME,
															SMODE_VIEW_SERVICE_ABI);
}

static Wndo* proxy(void)
{
	return smode_view_wndo(SMODE_VIEW_PROXY);
}

/* What the script saw, read as the body ends. */
static struct {
	int clicks, cview, cx, cy, click_w, click_h, refreshes, ref_w, ref_h;
	Wndo* proxy;
} script;

static void read_script(void)
{
	script.clicks = global_int("clicks");
	script.cview = global_int("cview");
	script.cx = global_int("cx");
	script.cy = global_int("cy");
	script.click_w = global_int("click_w");
	script.click_h = global_int("click_h");
	script.refreshes = global_int("refreshes");
	script.ref_w = global_int("ref_w");
	script.ref_h = global_int("ref_h");
}

static int layout_to_open = SMODE_LAYOUT_PROXY;

/* Open the session in layout_to_open with the fake ops and paint on for
 * the proxy view; the counters start from zero. */
static bool open_paint_session(void)
{
	const AniModeViewService* svc;

	memset(&script, 0, sizeof(script));

	set_global_int("start_layout", layout_to_open);
	body_begin = smode_begin(act);
	if (body_begin < Success || smode_view_wndo(SMODE_VIEW_PROXY) == NULL) {
		return false;
	}
	svc = view_service();
	if (svc == NULL || svc->set_ops(&paint_ops, &fake_ud) < Success) {
		return false;
	}
	smode_set_paint(SMODE_VIEW_PROXY, true);
	smode_drain();
	fake_reset();
	script.proxy = proxy();
	return true;
}

/* The module's picture starts this many columns into the proxy window. */
static int divider(void)
{
	return layout_to_open == SMODE_LAYOUT_SPLIT ? SMODE_DIVIDER_COLS : 0;
}

/* Screen point of module point mx, my. */
static void module_point(int mx, int my, int* x, int* y)
{
	Wndo* w = proxy();

	*x = w->behind.x + divider() + mx;
	*y = w->behind.y + my;
}

static void run_loop(int x, int y)
{
	install_driver(x, y);
	smode_menu_loop();
	remove_driver();
}

static unsigned long pencel_sum(void)
{
	Pixel row[1024];
	unsigned long h = 5381;
	int x, y;

	for (y = 0; y < fake.real_pencel->height; y++) {
		pj_get_hseg(fake.real_pencel, row, 0, y, fake.real_pencel->width);
		for (x = 0; x < fake.real_pencel->width; x++) {
			h = h * 33 + row[x];
		}
	}
	return h;
}

/* Does the proxy window (right of the divider) hold the index image? */
static bool window_is_index_image(void)
{
	Wndo* w = proxy();
	int x, y;

	for (y = 0; y < w->height; y++) {
		for (x = divider(); x < w->width; x++) {
			if (pj_get_dot(w, x, y) != index_px(x - divider(), y)) {
				return false;
			}
		}
	}
	return true;
}

/* Is the proxy window all fill (idle)? */
static bool window_is_fill(void)
{
	Wndo* w = proxy();
	int x, y;

	for (y = 0; y < w->height; y++) {
		for (x = 0; x < w->width; x++) {
			if (pj_get_dot(w, x, y) != 0) {
				return false;
			}
		}
	}
	return true;
}

/* What probes saw. */
static struct {
	int n;
	unsigned long undo[8], redo[8], sum[8];
	int bakes[8], begins[8];
	bool armed[8], index_image[8];
	int ring[8];
	Rcel* pencel[8];
	char dirty[8];
} seen;

static void probe_snap(void)
{
	int i = seen.n;

	if (i >= 8) {
		return;
	}
	seen.undo[i] = (unsigned long)undo_stack_count();
	seen.redo[i] = (unsigned long)redo_stack_count();
	seen.sum[i] = pencel_sum();
	seen.bakes[i] = fake.bake;
	seen.begins[i] = fake.stroke_begin;
	seen.armed[i] = smode_proxy_stroke_armed();
	seen.index_image[i] = proxy() != NULL && window_is_index_image();
	seen.ring[i] = smode_view_ring(NULL, 0);
	seen.pencel[i] = vb.pencel;
	seen.dirty[i] = dirty_frame;
	seen.n++;
}

/*----------------------------------------------------------------------------
 * The pen-down runs the tool against the view's window
 *--------------------------------------------------------------------------*/

static int session_divider_x; /* where the click went, window coordinates */
static int session_click_y;

static void body_probe_click(void)
{
	int x, y;

	if (!open_paint_session()) {
		return;
	}
	tool.px = divider() + 40;
	tool.py = 30;
	module_point(30, 20, &x, &y);
	session_divider_x = x - proxy()->behind.x;
	session_click_y = y - proxy()->behind.y;
	add_click(x, y);
	add_step(x, y, 0, 0, probe_snap);
	run_loop(x, y);
	read_script();
}

MU_TEST(proxy_pen_down_runs_the_current_tool_against_the_view_window)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_SPLIT;
	use_probe_tool(0);
	run_paint_script(body_probe_click);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(1, tool.calls);
	mu_check(tool.w != NULL && tool.w == script.proxy);
	mu_check(tool.pencel == (Rcel*)tool.w); /* the window is the pencel */
	mu_check(tool.input_ok);
	mu_assert_int_eq(session_divider_x, tool.mx); /* window coordinates */
	mu_assert_int_eq(session_click_y, tool.my);
	mu_assert_int_eq(tool.w_w, tool.undof_w); /* a view-sized undof */
	mu_assert_int_eq(tool.w_h, tool.undof_h);
	mu_assert_int_eq(tool.w_w, tool.mask_w); /* and mask */
	mu_assert_int_eq(tool.w_h, tool.mask_h);
	mu_assert_int_eq(1, tool.use_mask);
	mu_assert_int_eq(0, tool.make_mask);
	mu_assert_int_eq(0, tool.multi);
	mu_assert_int_eq(0, tool.zoom_open);
	mu_check(tool.zoomwndo == NULL); /* the texture view is detached */
	mu_check(tool.suspended);
	mu_check(tool.armed);
	mu_check(tool.hooks);
	/* the window held the index image, rendered right of the divider */
	mu_assert_int_eq(index_px(40, 30), tool.at_px);
	mu_assert_int_eq(1, fake.render_index);
	mu_check(fake.index_window_pencel);
	mu_assert_int_eq(tool.w_w - SMODE_DIVIDER_COLS, fake.index_w);
	mu_assert_int_eq(tool.w_h, fake.index_h);
	mu_check(fake.render_clean >= 1); /* the picture without wires */
	/* the stroke began at the module's point, with a cleared mask */
	mu_assert_int_eq(1, fake.stroke_begin);
	mu_assert_int_eq(30, fake.begin_x);
	mu_assert_int_eq(20, fake.begin_y);
	mu_assert_int_eq(tool.w_w - SMODE_DIVIDER_COLS, fake.mask_w);
	mu_check(fake.begin_mask_clear);
	mu_assert_int_eq(0, script.clicks);
	/* after the tool: no stroke armed, no hooks, the real pencel */
	mu_check(seen.n >= 1);
	mu_check(!seen.armed[0]);
	mu_check(seen.pencel[0] == fake.real_pencel);
	mu_check(pentool_stroke_flush == NULL);
	mu_check(pentool_stroke_begin == NULL);
	mu_assert_int_eq(0, fake.bake); /* the tool changed nothing */
}

/*----------------------------------------------------------------------------
 * Swap out restores every global the swap changed
 *--------------------------------------------------------------------------*/

typedef struct {
	Rcel* pencel;
	Rcel* undof;
	Bitmap* mask;
	Vsettings vs;
	Wndo* zoomwndo;
	Rectangle zrect;
	Short_xy rgc, flicent, quickcent, zwincent;
	SHORT rgr, flidiag_scale, zwinw, zwinh;
	Rectangle grid, expand_pos;
	Rendata rdta;
	bool suspended;
	int rbf_exists;
} Globals;

static Globals before_g, during_g, after_g;
static bool during_taken;

static void take_globals(Globals* g)
{
	memset(g, 0, sizeof(*g));
	g->pencel = vb.pencel;
	g->undof = undof;
	g->mask = mask_rast;
	g->vs = vs;
	g->zoomwndo = vl.zoomwndo;
	g->zrect = vl.zrect;
	g->rgc = vl.rgc;
	g->flicent = vl.flicent;
	g->quickcent = vl.quickcent;
	g->zwincent = vl.zwincent;
	g->rgr = vl.rgr;
	g->flidiag_scale = vl.flidiag_scale;
	g->zwinw = vl.zwinw;
	g->zwinh = vl.zwinh;
	g->grid = vl.grid;
	g->expand_pos = vl.expand_pos;
	g->rdta = rdta;
	g->suspended = undo_global_suspended();
}

static void probe_during(void)
{
	take_globals(&during_g);
	during_taken = true;
}

static void probe_after(void)
{
	take_globals(&after_g);
}

static void body_globals(void)
{
	int pts[8];
	int i, x, y;

	if (!open_paint_session()) {
		return;
	}
	use_tool(DRAW_PTOOL, rad_INKID);
	/* settings the swap replaces, at values it does not use */
	vs.multi = 1;
	vs.use_mask = 0;
	vs.make_mask = 1;
	vs.use_grid = 0;
	vs.twin.x = 3;
	vs.twin.y = 4;
	vs.twin.width = 20;
	vs.twin.height = 10;
	set_render_clip(NULL);
	take_globals(&before_g);
	for (i = 0; i < 4; i++) {
		module_point(40 + 30 * i, 40 + 10 * i, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 4, probe_during);
	x = pts[6];
	y = pts[7];
	add_key(x, y, END_KEY);
	add_step(x, y, 0, 0, probe_after);
	run_loop(x, y);
}

MU_TEST(swap_out_restores_every_saved_global_exactly)
{
	Vsettings vs_after;

	mu_check(begin());
	layout_to_open = SMODE_LAYOUT_SPLIT; /* the texture view holds the zoom */
	during_taken = false;
	run_paint_script(body_globals);
	mu_assert_int_eq(Success, body_begin);
	mu_check(during_taken);
	mu_assert_int_eq(1, fake.bake);
	/* during the stroke: the window, at the view's size, and the zoom
	 * detached */
	mu_check(during_g.pencel != before_g.pencel);
	mu_check(during_g.undof != before_g.undof);
	mu_check(during_g.mask != before_g.mask);
	mu_check(before_g.zoomwndo != NULL);
	mu_check(during_g.zoomwndo == NULL);
	mu_assert_int_eq(0, during_g.vs.zoom_open);
	mu_assert_int_eq(0, during_g.vs.multi);
	mu_assert_int_eq(1, during_g.vs.use_mask);
	mu_assert_int_eq(0, during_g.vs.make_mask);
	mu_check(during_g.suspended);
	/* pencel-relative settings rescaled to the view (R Grad, the grid) */
	mu_check(during_g.flidiag_scale != before_g.flidiag_scale);
	mu_check(during_g.rgc.x != before_g.rgc.x || during_g.rgr != before_g.rgr);
	/* after: every one back exactly */
	mu_check(after_g.pencel == before_g.pencel);
	mu_check(after_g.undof == before_g.undof);
	mu_check(after_g.mask == before_g.mask);
	mu_check(after_g.zoomwndo == before_g.zoomwndo);
	mu_check(memcmp(&after_g.zrect, &before_g.zrect, sizeof(Rectangle)) == 0);
	mu_check(memcmp(&after_g.rgc, &before_g.rgc, sizeof(Short_xy)) == 0);
	mu_check(memcmp(&after_g.flicent, &before_g.flicent, sizeof(Short_xy)) == 0);
	mu_check(memcmp(&after_g.quickcent, &before_g.quickcent, sizeof(Short_xy)) == 0);
	mu_check(memcmp(&after_g.zwincent, &before_g.zwincent, sizeof(Short_xy)) == 0);
	mu_assert_int_eq(before_g.rgr, after_g.rgr);
	mu_assert_int_eq(before_g.flidiag_scale, after_g.flidiag_scale);
	mu_assert_int_eq(before_g.zwinw, after_g.zwinw);
	mu_assert_int_eq(before_g.zwinh, after_g.zwinh);
	mu_check(memcmp(&after_g.grid, &before_g.grid, sizeof(Rectangle)) == 0);
	mu_check(memcmp(&after_g.expand_pos, &before_g.expand_pos, sizeof(Rectangle)) == 0);
	mu_check(memcmp(&after_g.rdta, &before_g.rdta, sizeof(Rendata)) == 0);
	mu_check(!after_g.suspended);
	/* the settings: all as they were but the Repeat record, cleared (it is
	 * in view coordinates) */
	mu_assert_int_eq(REDO_NONE, after_g.vs.redo.type);
	vs_after = after_g.vs;
	vs_after.redo = before_g.vs.redo;
	mu_check(memcmp(&vs_after, &before_g.vs, sizeof(Vsettings)) == 0);
}

/*----------------------------------------------------------------------------
 * Strokes and flushes
 *--------------------------------------------------------------------------*/

static void body_multi_stroke(void)
{
	int pts[6];
	int s, i, x = 0, y = 0;

	if (!open_paint_session()) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	probe_snap(); /* 0: before */
	for (s = 0; s < 3; s++) {
		/* the second stroke crosses the protected columns */
		for (i = 0; i < 3; i++) {
			module_point(20 + 50 * s + 40 * i, 60 + 15 * s + 10 * (i & 1), &pts[2 * i],
						 &pts[2 * i + 1]);
		}
		/* inside each stroke: what the bakes have done so far */
		add_drag(pts, 3, probe_snap); /* 1, 2, 3 */
		x = pts[4];
		y = pts[5];
	}
	add_key(x, y, END_KEY);
	add_step(x, y, 0, 0, probe_snap); /* 4: after the tool */
	run_loop(x, y);
}

MU_TEST(each_stroke_of_a_multi_stroke_draw_is_flushed_at_the_next_tti_input)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	run_paint_script(body_multi_stroke);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(5, seen.n);
	/* one Draw call, three strokes, each baked as the next began */
	mu_assert_string_eq("ISBISBISBI", fake.order); /* 'I': each bake re-renders */
	mu_assert_int_eq(0, seen.bakes[1]);            /* in stroke 1: nothing baked yet */
	mu_assert_int_eq(1, seen.bakes[2]);            /* in stroke 2: stroke 1 baked */
	mu_assert_int_eq(2, seen.bakes[3]);
	mu_assert_int_eq(3, seen.bakes[4]);
	mu_check(seen.armed[1] && seen.armed[2] && seen.armed[3]);
	mu_check(!seen.armed[4]);
	mu_check(fake.bake_changed[0] > 0 && fake.bake_changed[1] > 0 && fake.bake_changed[2] > 0);
	mu_check(!fake.bake_not_real);
	mu_check(!fake.bake_suspended);
	mu_check(!fake.bake_outside_rect);
	mu_check(!fake.bake_before_wrong);
	mu_check(!fake.bake_in_guard); /* the paint mask held */
	/* one undo step per stroke */
	mu_assert_int_eq((int)seen.undo[0] + 1, (int)seen.undo[2]);
	mu_assert_int_eq((int)seen.undo[0] + 2, (int)seen.undo[3]);
	mu_assert_int_eq((int)seen.undo[0] + 3, (int)seen.undo[4]);
	mu_check(seen.sum[4] != seen.sum[0]);
	mu_check(fake.texture_changed >= 3);
	mu_check(!fake.texture_changed_not_real);
}

static void body_one_probe_stroke(void)
{
	int x, y;

	if (!open_paint_session()) {
		return;
	}
	probe_snap(); /* 0 */
	module_point(60, 50, &x, &y);
	add_click(x, y);
	add_step(x, y, 0, 0, probe_snap); /* 1 */
	run_loop(x, y);
}

MU_TEST(flush_with_no_changed_index_bakes_nothing_and_pushes_no_undo)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	use_probe_tool(-5); /* writes the indices already there */
	run_paint_script(body_one_probe_stroke);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(2, seen.n);
	mu_assert_int_eq(1, tool.calls);
	mu_check(tool.input_ok);
	mu_assert_int_eq(0, fake.bake);
	mu_assert_int_eq(1, fake.render_index); /* nothing re-rendered */
	mu_assert_int_eq((int)seen.undo[0], (int)seen.undo[1]);
	mu_assert_int_eq((int)seen.redo[0], (int)seen.redo[1]);
	mu_check(seen.sum[0] == seen.sum[1]);
}

static unsigned long undone_sum;
static unsigned long undo_after_undo;

static void probe_undo(void)
{
	undo_perform();
	undone_sum = pencel_sum();
	undo_after_undo = (unsigned long)undo_stack_count();
}

static void body_probe_then_undo(void)
{
	int x, y;

	if (!open_paint_session()) {
		return;
	}
	probe_snap(); /* 0 */
	module_point(60, 50, &x, &y);
	add_click(x, y);
	add_step(x, y, 0, 0, probe_snap); /* 1 */
	add_step(x, y, 0, 0, probe_undo);
	run_loop(x, y);
}

MU_TEST(flush_that_writes_texels_is_exactly_one_undo_frame_step)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	use_probe_tool(5);
	run_paint_script(body_probe_then_undo);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(2, seen.n);
	mu_assert_int_eq(1, fake.bake);
	mu_assert_int_eq(5, fake.bake_changed[0]);
	mu_assert_int_eq(5, fake.written);
	mu_assert_int_eq(60, fake.bake_rect[0].x); /* the changed pixels */
	mu_assert_int_eq(50, fake.bake_rect[0].y);
	mu_assert_int_eq(5, fake.bake_rect[0].width);
	mu_assert_int_eq(1, fake.bake_rect[0].height);
	mu_check(seen.sum[1] != seen.sum[0]);
	mu_assert_int_eq((int)seen.undo[0] + 1, (int)seen.undo[1]);
	/* one Undo takes the whole stroke back */
	mu_check(undone_sum == seen.sum[0]);
	mu_assert_int_eq((int)seen.undo[0], (int)undo_after_undo);
}

static char dirty_before;

static void body_stroke_baking_nothing(void)
{
	int x, y;

	if (!open_paint_session()) {
		return;
	}
	fake.bake_writes_nothing = true;
	dirty_frame = 0;
	dirty_before = dirty_frame;
	probe_snap(); /* 0 */
	module_point(60, 50, &x, &y);
	add_click(x, y);
	add_step(x, y, 0, 0, probe_snap); /* 1 */
	run_loop(x, y);
}

MU_TEST(bake_that_writes_nothing_pops_its_undo_entry)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	use_probe_tool(5);
	run_paint_script(body_stroke_baking_nothing);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(2, seen.n);
	mu_assert_int_eq(1, fake.bake);
	mu_assert_int_eq(5, fake.bake_changed[0]);
	mu_assert_int_eq((int)seen.undo[0], (int)seen.undo[1]);
	mu_assert_int_eq((int)seen.redo[0], (int)seen.redo[1]);
	mu_check(seen.sum[0] == seen.sum[1]);
	mu_assert_int_eq(dirty_before, seen.dirty[1]);
}

/*----------------------------------------------------------------------------
 * A refused pen-down
 *--------------------------------------------------------------------------*/

static int refused_vx, refused_vy;

static void body_refused(void)
{
	int x, y;

	if (!open_paint_session()) {
		return;
	}
	probe_snap(); /* 0 */
	module_point(REFUSE_X - 6, 40, &x, &y);
	refused_vx = x - proxy()->behind.x;
	refused_vy = y - proxy()->behind.y;
	add_click(x, y);
	add_step(x, y, 0, 0, probe_snap); /* 1 */
	run_loop(x, y);
	read_script();
}

MU_TEST(stroke_begin_refusal_exits_the_tool_and_redispatches_to_mode_click)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	use_probe_tool(5);
	run_paint_script(body_refused);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(2, seen.n);
	/* the tool ran, its pen-down was refused, and it painted nothing */
	mu_assert_int_eq(1, tool.calls);
	mu_check(!tool.input_ok);
	mu_assert_int_eq(1, fake.stroke_begin);
	mu_assert_int_eq(0, fake.bake);
	/* the click went to mode_click once, as an idle click would */
	mu_assert_int_eq(1, script.clicks);
	mu_assert_int_eq(SMODE_VIEW_PROXY, script.cview);
	mu_assert_int_eq(refused_vx, script.cx);
	mu_assert_int_eq(refused_vy, script.cy);
	/* with the swap undone */
	mu_assert_int_eq(UNDO_FIXTURE_WIDTH, script.click_w);
	mu_assert_int_eq(UNDO_FIXTURE_HEIGHT, script.click_h);
	mu_check(!seen.armed[1]);
	mu_check(seen.pencel[1] == fake.real_pencel);
	mu_check(seen.sum[0] == seen.sum[1]);
	mu_assert_int_eq((int)seen.undo[0], (int)seen.undo[1]);
}

/*----------------------------------------------------------------------------
 * Tools' own undo pushes
 *--------------------------------------------------------------------------*/

static void body_line_and_box(void)
{
	int x0, y0, x1, y1;

	if (!open_paint_session()) {
		return;
	}
	fake.bake_writes_nothing = true;
	probe_snap(); /* 0 */
	module_point(30, 30, &x0, &y0);
	module_point(120, 80, &x1, &y1);
	/* Line: two clicks */
	add_step(x0, y0, 0, 0, NULL);
	add_click(x0, y0);
	add_step(x1, y1, 0, 0, NULL);
	add_click(x1, y1);
	add_step(x1, y1, 0, 0, probe_snap); /* 1 */
	run_loop(x1, y1);
	/* Box: the same two clicks */
	step_count = 0;
	use_tool(BOX_PTOOL, opq_INKID);
	add_step(x0, y0, 0, 0, NULL);
	add_click(x0, y0);
	add_step(x1, y1, 0, 0, NULL);
	add_click(x1, y1);
	add_step(x1, y1, 0, 0, probe_snap); /* 2 */
	if (!smode_closing()) {
		run_loop(x1, y1);
	}
}

MU_TEST(tool_pushes_against_the_proxy_never_reach_the_global_stack)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	use_tool(LINE_PTOOL, opq_INKID);
	run_paint_script(body_line_and_box);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.n >= 2);
	/* the Line was drawn and handed to the bake, which wrote nothing */
	mu_check(fake.bake >= 1);
	mu_check(fake.bake_changed[0] > 0);
	/* Line's own undo_begin pushed nothing */
	mu_assert_int_eq((int)seen.undo[0], (int)seen.undo[1]);
	mu_assert_int_eq((int)seen.redo[0], (int)seen.redo[1]);
	mu_check(seen.sum[0] == seen.sum[1]);
	if (seen.n >= 3) {
		mu_assert_int_eq(2, fake.bake);
		mu_check(fake.bake_changed[1] > 0);
		mu_assert_int_eq((int)seen.undo[0], (int)seen.undo[2]);
	}
}

/*----------------------------------------------------------------------------
 * tti_input with and without hooks
 *--------------------------------------------------------------------------*/

static int flushes, begins;
static bool begin_answer;
static SHORT begin_x, begin_y;

static void count_flush(void)
{
	flushes++;
}

static bool count_begin(SHORT x, SHORT y)
{
	begins++;
	begin_x = x;
	begin_y = y;
	return begin_answer;
}

/* A pen-down just hit over the pencel's window at pencel point 5, 6. */
static void pen_down_over_pencel(void)
{
	Wndo* pw = (Wndo*)vb.pencel;

	icb.sx = (SHORT)(pw->behind.x + 5);
	icb.sy = (SHORT)(pw->behind.y + 6);
	icb.mx = 5;
	icb.my = 6;
	icb.state = icb.hitstate = MBPEN;
	icb.reuse = 0;
	icb.mset.wndoid = 0;
}

MU_TEST(hooks_cost_nothing_when_no_proxy_stroke_is_armed)
{
	bool plain, hooked, refused;
	UBYTE reuse_after_refusal;

	mu_check(begin());
	/* nothing armed: no hooks */
	mu_check(pentool_stroke_flush == NULL);
	mu_check(pentool_stroke_begin == NULL);
	mu_check(!smode_proxy_stroke_armed());
	/* with no hooks, tti_input accepts the pen-down as it always has */
	pen_down_over_pencel();
	plain = tti_input();
	mu_assert_int_eq(0, icb.reuse);
	/* with hooks: flush, then begin with the pen-down's point */
	flushes = begins = 0;
	begin_answer = true;
	pentool_stroke_flush = count_flush;
	pentool_stroke_begin = count_begin;
	pen_down_over_pencel();
	hooked = tti_input();
	mu_assert_int_eq(1, flushes);
	mu_assert_int_eq(1, begins);
	mu_assert_int_eq(5, begin_x);
	mu_assert_int_eq(6, begin_y);
	/* a refusal reuses the input and ends the tool */
	begin_answer = false;
	pen_down_over_pencel();
	refused = tti_input();
	reuse_after_refusal = icb.reuse;
	pentool_stroke_flush = NULL;
	pentool_stroke_begin = NULL;
	icb.state = icb.hitstate = 0;
	icb.reuse = 0;
	mu_check(plain);
	mu_check(hooked);
	mu_check(!refused);
	mu_assert_int_eq(1, reuse_after_refusal);
	mu_assert_int_eq(2, flushes);
	mu_assert_int_eq(2, begins);
}

/*----------------------------------------------------------------------------
 * The real pencel outside the tool
 *--------------------------------------------------------------------------*/

static int frame_after;

static void probe_frame(void)
{
	frame_after = vs.frame_ix;
}

static void body_frame_seek(void)
{
	int pts[6];
	int i, x, y;

	if (!open_paint_session()) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	for (i = 0; i < 3; i++) {
		module_point(30 + 20 * i, 40 + 10 * i, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 3, NULL);
	x = pts[4];
	y = pts[5];
	/* the next-frame key while Draw waits for its next stroke */
	add_key(x, y, RARROW);
	add_step(x, y, 0, 0, probe_frame);
	add_step(x, y, 0, 0, probe_snap); /* 0 */
	run_loop(x, y);
	read_script();
}

MU_TEST(frame_seek_and_callbacks_never_see_the_swapped_pencel)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	frame_after = -1;
	run_paint_script(body_frame_seek);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(1, fake.bake);
	mu_check(!fake.bake_not_real);
	/* the key ended Draw, then moved to the next frame */
	mu_assert_int_eq(1, frame_after);
	mu_check(fake.frame_changed >= 1);
	mu_check(!fake.frame_changed_not_real);
	mu_check(!fake.texture_changed_not_real);
	mu_check(seen.n >= 1 && seen.pencel[0] == fake.real_pencel);
	/* mode_refresh ran, and its GetPicScreen was the real pencel */
	mu_check(script.refreshes >= 1);
	mu_assert_int_eq(UNDO_FIXTURE_WIDTH, script.ref_w);
	mu_assert_int_eq(UNDO_FIXTURE_HEIGHT, script.ref_h);
}

/*----------------------------------------------------------------------------
 * What the n-02-05 spike did not run: Poly, Move, Text, the pen cursor
 *--------------------------------------------------------------------------*/

static void body_poly(void)
{
	int x0, y0, x1, y1, x2, y2;

	if (!open_paint_session()) {
		return;
	}
	use_tool(POLYF_PTOOL, opq_INKID);
	vs.closed_curve = 1;
	probe_snap(); /* 0 */
	module_point(40, 30, &x0, &y0);
	module_point(140, 40, &x1, &y1);
	module_point(90, 110, &x2, &y2);
	add_click(x0, y0);
	add_step(x1, y1, 0, 0, NULL);
	add_click(x1, y1);
	add_step(x2, y2, 0, 0, NULL);
	add_click(x2, y2);
	add_right_click(x2, y2);
	add_step(x2, y2, 0, 0, probe_snap); /* 1 */
	run_loop(x2, y2);
}

MU_TEST(poly_tool_in_the_proxy_bakes_one_undo_step)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	run_paint_script(body_poly);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(2, seen.n);
	mu_assert_int_eq(1, fake.bake);
	mu_check(fake.bake_changed[0] > 100); /* a filled triangle */
	/* inside the triangle's box */
	mu_check(fake.bake_rect[0].x >= 39 && fake.bake_rect[0].x <= 41);
	mu_check(fake.bake_rect[0].y >= 29 && fake.bake_rect[0].y <= 31);
	mu_check(!fake.bake_outside_rect);
	mu_check(!fake.bake_before_wrong);
	mu_assert_int_eq((int)seen.undo[0] + 1, (int)seen.undo[1]);
	mu_assert_int_eq(REDO_NONE, vs.redo.type);
}

static void body_move(void)
{
	int x0, y0, x1, y1, xg, yg, xd, yd;

	if (!open_paint_session()) {
		return;
	}
	use_tool(MOVE_PTOOL, opq_INKID);
	probe_snap(); /* 0 */
	/* the box: 32,32 to 63,63 (two blocks of the image); then grab it and
	 * put it down 40 to the right */
	module_point(32, 32, &x0, &y0);
	module_point(63, 63, &x1, &y1);
	module_point(40, 40, &xg, &yg);
	module_point(80, 40, &xd, &yd);
	add_click(x0, y0);
	add_step(x1, y1, 0, 0, NULL);
	add_click(x1, y1);
	add_step(xg, yg, 0, 0, NULL);
	add_click(xg, yg);
	add_step(xg + 20, yg, 0, 0, NULL);
	add_step(xd, yd, 0, 0, NULL);
	add_click(xd, yd);
	add_step(xd, yd, 0, 0, probe_snap); /* 1 */
	run_loop(xd, yd);
}

MU_TEST(move_tool_in_the_proxy_moves_indices_and_bakes_one_undo_step)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	run_paint_script(body_move);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(2, seen.n);
	mu_assert_int_eq(1, fake.bake);
	mu_check(fake.bake_changed[0] > 0);
	mu_check(!fake.bake_outside_rect);
	mu_check(!fake.bake_before_wrong);
	mu_check(!fake.bake_in_guard);
	mu_assert_int_eq((int)seen.undo[0] + 1, (int)seen.undo[1]);
	mu_check(seen.sum[1] != seen.sum[0]);
}

static Rectangle twin_before;

static void body_text(void)
{
	int x0, y0, x1, y1, xo, yo, i;

	if (!open_paint_session()) {
		return;
	}
	use_tool(TEXT_PTOOL, opq_INKID);
	grab_uvfont(); /* the fixture boots with no font loaded */
	vs.twin.x = 2;
	vs.twin.y = 3;
	vs.twin.width = 30;
	vs.twin.height = 20;
	twin_before = vs.twin;
	probe_snap(); /* 0 */
	module_point(40, 40, &x0, &y0);
	module_point(160, 90, &x1, &y1);
	module_point(200, 120, &xo, &yo);
	add_click(x0, y0);
	add_step(x1, y1, 0, 0, NULL);
	add_click(x1, y1);
	add_key(x1, y1, 'H');
	add_key(x1, y1, 'I');
	/* a right click ends the editing; the text is pasted */
	add_step(xo, yo, 0, 0, NULL);
	add_right_click(xo, yo);
	/* the editor polls on a timer as well: let it finish */
	for (i = 0; i < 8; i++) {
		add_step(xo, yo, 0, 0, NULL);
	}
	add_step(xo, yo, 0, 0, probe_snap); /* 1 */
	run_loop(xo, yo);
}

MU_TEST(text_tool_in_the_proxy_pastes_and_keeps_the_users_text_window)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	run_paint_script(body_text);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(2, seen.n);
	mu_assert_int_eq(1, fake.bake);
	mu_check(fake.bake_changed[0] > 0);
	mu_check(!fake.bake_outside_rect);
	mu_check(!fake.bake_before_wrong);
	/* the text landed inside the box drawn in the view */
	mu_check(fake.bake_rect[0].x >= 40 && fake.bake_rect[0].y >= 40);
	mu_assert_int_eq((int)seen.undo[0] + 1, (int)seen.undo[1]);
	/* the text window is the user's, in pencel coordinates, again */
	mu_check(memcmp(&twin_before, &vs.twin, sizeof(Rectangle)) == 0);
}

static void body_cursor(void)
{
	int pts[6];
	int i, x, y;

	if (!open_paint_session()) {
		return;
	}
	use_tool(DRAW_PTOOL, opq_INKID);
	vs.use_brush = 1;
	for (i = 0; i < 3; i++) {
		module_point(30 + 20 * i, 40 + 10 * i, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 3, NULL);
	x = pts[4];
	y = pts[5];
	/* Draw waits for the next stroke with the cursor up, moving over the
	 * view */
	add_step(x, y, 0, 0, probe_snap); /* 0 */
	add_step(x + 7, y + 5, 0, 0, NULL);
	add_step(x + 9, y + 9, 0, 0, probe_snap); /* 1 */
	add_key(x + 9, y + 9, END_KEY);
	run_loop(x, y);
}

MU_TEST(pen_cursor_over_the_proxy_leaves_the_index_image_alone)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	run_paint_script(body_cursor);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.n >= 2);
	mu_assert_int_eq(1, fake.bake);
	/* waiting in tti_input with the cursor shown: the stroke is baked, the
	 * index image re-rendered, and no cursor or brush drawn into it */
	mu_check(seen.armed[0] && seen.armed[1]);
	mu_check(seen.index_image[0]);
	mu_check(seen.index_image[1]);
	mu_assert_int_eq(0, seen.ring[0]); /* no brush ring during a tool */
	mu_assert_int_eq(0, seen.ring[1]);
}

static void body_scrape(void)
{
	int x, y;

	if (!open_paint_session()) {
		return;
	}
	probe_snap(); /* 0 */
	module_point(60, 50, &x, &y);
	add_click(x, y);
	add_step(x, y, 0, 0, probe_snap); /* 1 */
	run_loop(x, y);
	read_script();
}

MU_TEST(scrape_ink_pen_down_goes_to_mode_click_without_a_swap)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	use_probe_tool(5);
	id_set_curink(rvl_INKID);
	run_paint_script(body_scrape);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(0, tool.calls);
	mu_assert_int_eq(0, fake.render_index);
	mu_assert_int_eq(0, fake.stroke_begin);
	mu_assert_int_eq(1, script.clicks);
	mu_assert_int_eq(SMODE_VIEW_PROXY, script.cview);
	mu_check(seen.sum[0] == seen.sum[1]);
}

static bool fill_after, ref_after;

static void probe_fill(void)
{
	uint32_t* direct;
	UBYTE* ref;
	Wndo* w = proxy();
	size_t i, n;

	fill_after = window_is_fill();
	ref_after = smode_view_buffers(SMODE_VIEW_PROXY, &direct, &ref) >= Success;
	n = (size_t)w->width * w->height;
	for (i = 0; ref_after && i < n; i++) {
		if (ref[i] != 0) {
			ref_after = false;
		}
	}
}

static void body_one_probe_stroke_fill(void)
{
	int x, y;

	if (!open_paint_session()) {
		return;
	}
	module_point(60, 50, &x, &y);
	add_click(x, y);
	add_step(x, y, 0, 0, probe_fill);
	run_loop(x, y);
}

MU_TEST(idle_proxy_window_returns_to_the_fill_after_a_stroke)
{
	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	layout_to_open = SMODE_LAYOUT_PROXY;
	use_probe_tool(5);
	run_paint_script(body_one_probe_stroke_fill);
	mu_assert_int_eq(Success, body_begin);
	mu_check(fill_after);
	mu_check(ref_after);
	mu_assert_int_eq(1, fake.bake);
}

MU_TEST_SUITE(smode_paint_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(hooks_cost_nothing_when_no_proxy_stroke_is_armed);
	MU_RUN_TEST(proxy_pen_down_runs_the_current_tool_against_the_view_window);
	MU_RUN_TEST(swap_out_restores_every_saved_global_exactly);
	MU_RUN_TEST(each_stroke_of_a_multi_stroke_draw_is_flushed_at_the_next_tti_input);
	MU_RUN_TEST(flush_with_no_changed_index_bakes_nothing_and_pushes_no_undo);
	MU_RUN_TEST(flush_that_writes_texels_is_exactly_one_undo_frame_step);
	MU_RUN_TEST(bake_that_writes_nothing_pops_its_undo_entry);
	MU_RUN_TEST(stroke_begin_refusal_exits_the_tool_and_redispatches_to_mode_click);
	MU_RUN_TEST(tool_pushes_against_the_proxy_never_reach_the_global_stack);
	MU_RUN_TEST(frame_seek_and_callbacks_never_see_the_swapped_pencel);
	MU_RUN_TEST(poly_tool_in_the_proxy_bakes_one_undo_step);
	MU_RUN_TEST(move_tool_in_the_proxy_moves_indices_and_bakes_one_undo_step);
	MU_RUN_TEST(text_tool_in_the_proxy_pastes_and_keeps_the_users_text_window);
	MU_RUN_TEST(pen_cursor_over_the_proxy_leaves_the_index_image_alone);
	MU_RUN_TEST(scrape_ink_pen_down_goes_to_mode_click_without_a_swap);
	MU_RUN_TEST(idle_proxy_window_returns_to_the_fill_after_a_stroke);
}

int main(void)
{
	MU_RUN_SUITE(smode_paint_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
