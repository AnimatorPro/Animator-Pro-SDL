/* test_smode_view.c - a script mode's views: the texture view covers the
 * screen below the menus, shows the pencel through the zoom machinery, runs
 * the pen tool at texel coordinates and hands Alt or paint-off pen-downs to
 * mode_click; the session closes the views and gives the user's zoom back,
 * and the view's zoom never reaches a settings file. */

#define INPUT_INTERNALS
#include "minunit.h"

#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <poco/poco.h>

#include "errcodes.h"
#include "idriver.h"
#include "inks.h"
#include "input.h"
#include "jimk.h"
#include "menus.h"
#include "pentools.h"
#include "ptrmacro.h"
#include "redo.h"
#include "render.h"
#include "smode.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vsetfile.h"
#include "wndo.h"
#include "zoom.h"
#include "rastcurs.h"
#include "undo_sites.h"
#include "qpoco.h"
#include "timesels.h"
#include "ani_poco_services.h"

/*----------------------------------------------------------------------------
 * Scripted input
 *--------------------------------------------------------------------------*/

/* One poll of the input driver, in screen coordinates.  The probe (when not
 * NULL) runs first, so it sees what the steps before it did. */
typedef struct {
	SHORT x, y;
	LONG buttons;
	USHORT key;
	SDL_Keymod mod;
	void (*probe)(void);
} Step;

#define MAX_STEPS 64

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

/* Steps, then (once they have run out) Escape while the session is idle,
 * so the loop always ends. */
static Errcode step_input(Idriver* idr)
{
	idr->buttons = 0;
	idr->key_code = 0;
	if (step_ix < step_count) {
		const Step* s = &steps[step_ix++];

		if (s->probe != NULL) {
			s->probe();
		}
		SDL_SetModState(s->mod);
		drv_pos[0] = s->x;
		drv_pos[1] = s->y;
		idr->buttons = s->buttons;
		idr->key_code = s->key;
		return Success;
	}
	SDL_SetModState(SDL_KMOD_NONE);
	++tail_polls;
	if (smode_active() && !smode_closing() && !smode_in_callback() && (tail_polls & 1) != 0) {
		idr->key_code = ESCKEY;
	}
	return Success;
}

static Idr_library step_lib = {NULL, NULL, step_input, NULL};

static void add_step(int x, int y, LONG buttons, USHORT key, SDL_Keymod mod, void (*probe)(void))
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
	s->mod = mod;
	s->probe = probe;
}

/* A click at x, y: there, down, up, up. */
static void add_click(int x, int y, SDL_Keymod mod)
{
	add_step(x, y, 0, 0, mod, NULL);
	add_step(x, y, MBPEN, 0, mod, NULL);
	add_step(x, y, 0, 0, mod, NULL);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
}

static void add_key(int x, int y, USHORT key)
{
	add_step(x, y, 0, key, SDL_KMOD_NONE, NULL);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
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

	SDL_SetModState(SDL_KMOD_NONE);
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
	driver_installed = false;
}

/*----------------------------------------------------------------------------
 * A pen tool that records where it ran
 *--------------------------------------------------------------------------*/

static struct {
	int calls;
	Wndo* w;
	SHORT mx, my;
	bool input_ok; /* pti_input accepted the pen-down */
} tool;

static Errcode probe_doptool(Pentool* pt, Wndo* w)
{
	(void)pt;
	tool.calls++;
	tool.w = w;
	tool.input_ok = pti_input();
	tool.mx = icb.mx;
	tool.my = icb.my;
	return Success;
}

static Pentool probe_tool;
static Pentool* saved_ptool;

static void use_probe_tool(void)
{
	memset(&tool, 0, sizeof(tool));
	memset(&probe_tool, 0, sizeof(probe_tool));
	probe_tool.ot.name = "probe";
	probe_tool.ot.type = PTOOL_OPT;
	probe_tool.ot.id = TEST_PTOOL;
	probe_tool.doptool = probe_doptool;
	probe_tool.cursor = &plain_ptool_cursor.hdr;
	saved_ptool = vl.ptool;
	vl.ptool = &probe_tool;
}

/*----------------------------------------------------------------------------
 * The fixture and the script
 *--------------------------------------------------------------------------*/

static int view_flags; /* EnterMode's flags: 0, or SMODE_UNDO_LIVE */

static void test_setup(void)
{
	step_count = 0;
	view_flags = 0;
	saved_ptool = NULL;
}

static void test_teardown(void)
{
	remove_driver();
	if (saved_ptool != NULL) {
		vl.ptool = saved_ptool;
		saved_ptool = NULL;
	}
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
	/* loud: the session's menu loop needs the input screen */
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
	fclose(f);
	return 0;
}

#define VIEW_SCRIPT                                                                    \
	"int clicks, cview, cx, cy, cbuttons, cmods, mods_seen;\n"                         \
	"int start_layout, start_scale, layout_to, zs, zx, zy, gs, gx, gy, paint_on;\n"    \
	"int vr_x, vr_y, vr_w, vr_h, at_x, at_y, at, refreshes, last_dirty, layout_seen;\n" \
	"void mode_enter(void)\n{\n"                                                       \
	"\tModeSetLayout(start_layout);\n"                                                 \
	"\tModeSetTextureZoom(start_scale, 0, 0);\n"                                       \
	"}\n"                                                                              \
	"void mode_menu(int id)\n{\n"                                                      \
	"\tif (id == 1) ModeSetLayout(layout_to);\n"                                       \
	"\tif (id == 2) {\n"                                                               \
	"\t\tModeSetTextureZoom(zs, zx, zy);\n"                                            \
	"\t\tModeGetTextureZoom(&gs, &gx, &gy);\n"                                         \
	"\t}\n"                                                                            \
	"\tif (id == 3) ModeSetPaint(0, paint_on);\n"                                      \
	"\tif (id == 4) {\n"                                                               \
	"\t\tModeGetViewRect(0, &vr_x, &vr_y, &vr_w, &vr_h);\n"                            \
	"\t\tat = ModeViewAt(at_x, at_y);\n"                                               \
	"\t\tlayout_seen = ModeGetLayout();\n"                                             \
	"\t}\n"                                                                            \
	"\tif (id == 5) ModeRedraw(0);\n"                                                  \
	"\tif (id == 6 || id == 7) {\n"                                                     \
	"\t\tSetPixel(GetPicScreen(), 9, 3, 3);\n"                                        \
	"\t\tSetColorMap(5, 1, 2, 3);\n"                                                  \
	"\t}\n"                                                                            \
	"\tif (id == 7) ModeInvalidate(6);\n"                                              \
	"}\n"                                                                              \
	"Boolean mode_key(int key, int mods)\n{\n"                                         \
	"\tint c = key & 0xff;\n"                                                          \
	"\tif (c == 'n') {\n\t\tModeSetLayout(0);\n\t\treturn 1;\n\t}\n"                   \
	"\tif (c == 't') {\n\t\tModeSetLayout(1);\n\t\treturn 1;\n\t}\n"                   \
	"\treturn 0;\n"                                                                    \
	"}\n"                                                                              \
	"Boolean mode_click(int view, int x, int y, int buttons, int mods)\n{\n"           \
	"\tclicks = clicks + 1;\n"                                                         \
	"\tcview = view;\n\tcx = x;\n\tcy = y;\n"                                          \
	"\tcbuttons = buttons;\n\tcmods = mods;\n"                                         \
	"\tmods_seen = GetModifiers();\n"                                                  \
	"\treturn 1;\n"                                                                    \
	"}\n"                                                                              \
	"void mode_refresh(int dirty)\n{\n"                                                \
	"\trefreshes = refreshes + 1;\n\tlast_dirty = dirty;\n"                            \
	"}\n"                                                                              \
	"void main(void)\n{\n"                                                             \
	"\tstart_layout = 1;\n"                                                            \
	"\tstart_scale = 2;\n"                                                             \
	"\tEnterMode(\"view\", %d);\n"                                                     \
	"}\n"

#define VIEW_MU "Pull view\n{\n\"View\",100\n\t{\n\t\"Item\",101\n\t}\n}\n"

typedef void (*Session_body)(PocoActivation* activation);

static Session_body session_body;
static PocoActivation* act;
static Errcode body_begin;

static Errcode run_body(PocoActivation* activation, void* data)
{
	(void)data;
	act = activation;
	session_body(activation);
	act = NULL;
	return Success;
}

/* Run the script; body runs the session.  What the run returns is how
 * the session ended, Err_abort when the driver's Escape closed its loop, so
 * tests check body_begin instead. */
static Errcode run_view_script(Session_body body)
{
	static char script[8192];
	char path[1024];
	char mu[1024];

	session_body = body;
	body_begin = Err_uninit;
	smode_set_runner(run_body, NULL);
	snprintf(path, sizeof(path), "%s/view.poc", undo_fixture_dir());
	snprintf(mu, sizeof(mu), "%s/view.mu", undo_fixture_dir());
	snprintf(script, sizeof(script), VIEW_SCRIPT, view_flags);
	if (write_file(path, script) < 0 || write_file(mu, VIEW_MU) < 0) {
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

/* Open the session with the texture layout at scale. */
static Errcode begin_texture_session(int scale)
{
	set_global_int("start_layout", SMODE_LAYOUT_TEXTURE);
	set_global_int("start_scale", scale);
	body_begin = smode_begin(act);
	return body_begin;
}

/*----------------------------------------------------------------------------
 * Helpers
 *--------------------------------------------------------------------------*/

static Wndo* texview(void)
{
	return smode_view_wndo(SMODE_VIEW_TEXTURE);
}

/* Position of w in the screen's window list, 0 at the top; -1 if absent. */
static int wndo_rank(const Wndo* w)
{
	Dlnode* next;
	Wndo* lw;
	int rank = 0;

	if (w == NULL) {
		return -1;
	}
	for (lw = (Wndo*)(vb.screen->wilist.head); (next = ((Dlnode*)lw)->next) != NULL;
		 lw = (Wndo*)next) {
		lw = TOSTRUCT(Wndo, W_node, lw);
		if (lw == w) {
			return rank;
		}
		++rank;
	}
	return -1;
}

/* The top window, hidden ones aside, holding screen point x, y. */
static Wndo* wndo_at(int x, int y)
{
	Dlnode* next;
	Wndo* lw;

	for (lw = (Wndo*)(vb.screen->wilist.head); (next = ((Dlnode*)lw)->next) != NULL;
		 lw = (Wndo*)next) {
		lw = TOSTRUCT(Wndo, W_node, lw);
		if (!(lw->flags & WNDO_HIDDEN) && ptin_wndo(lw, (SHORT)x, (SHORT)y)) {
			return lw;
		}
	}
	return NULL;
}

/* Screen point of the texel tx, ty at the current texture zoom (the top
 * left screen pixel of its fat pixel, plus off). */
static void texel_point(int tx, int ty, int off, int* x, int* y)
{
	Rectangle* box = zoom_box_rect_for_test();
	Wndo* w = texview();

	*x = w->behind.x + box->x + (tx - vl.zrect.x) * vs.zoomscale + off;
	*y = w->behind.y + box->y + (ty - vl.zrect.y) * vs.zoomscale + off;
}

static Wndo* panel_wndo(void)
{
	return smode_menu.mw != NULL ? &smode_menu.mw->w : NULL;
}

static Wndo* pull_wndo(void)
{
	Menuhdr* pull = smode_pull();

	return pull != NULL && pull->mw != NULL ? &pull->mw->w : NULL;
}

/*----------------------------------------------------------------------------
 * Layout and windows
 *--------------------------------------------------------------------------*/

static struct {
	int probes;
	int panel, pull, view, pencel; /* ranks */
	bool view_at_point;            /* the view is the top window at the click point */
	bool view_at_point2;
	int px, py, px2, py2;
	Pixel panel_px[2][64];
	Rectangle panel_rect;
} seen;

static void probe_ranks(void)
{
	seen.probes++;
	seen.panel = wndo_rank(panel_wndo());
	seen.pull = wndo_rank(pull_wndo());
	seen.view = wndo_rank(texview());
	seen.pencel = wndo_rank(PENWNDO);
	seen.view_at_point = texview() != NULL && wndo_at(seen.px, seen.py) == texview();
	seen.view_at_point2 = texview() != NULL && wndo_at(seen.px2, seen.py2) == texview();
}

static void body_layout(PocoActivation* activation)
{
	Wndo* w;
	Rectangle r;
	int x, y;

	(void)activation;
	memset(&seen, 0, sizeof(seen));
	if (begin_texture_session(2) < Success) {
		return;
	}
	w = texview();
	mu_check(w != NULL);
	if (w == NULL) {
		return;
	}
	mu_assert_int_eq(SMODE_LAYOUT_TEXTURE, smode_layout());
	mu_check(smode_view_wndo(SMODE_VIEW_PROXY) == NULL); /* one view */
	/* it covers the screen */
	mu_assert_int_eq(0, w->behind.x);
	mu_assert_int_eq(0, w->behind.y);
	mu_assert_int_eq(vb.screen->wndo.width, w->width);
	mu_assert_int_eq(vb.screen->wndo.height, w->height);
	/* and looks like the zoom window to the rest of the program */
	mu_assert_int_eq(ZOOM_WNDOID, w->userid);
	mu_check(w->procmouse == zoom_view_procmouse);
	mu_check(w->doit == smode_texview_doit);
	mu_check(zoom_view_attached());
	mu_check(vl.zoomwndo == w);
	mu_check(vs.zoom_open);
	mu_check(zoom_disabled());

	/* ModeGetViewRect, ModeViewAt and ModeGetLayout */
	set_global_int("at_x", vb.screen->wndo.width / 2);
	set_global_int("at_y", vb.screen->wndo.height / 2);
	smode_dispatch_menu(4);
	mu_assert_int_eq(0, global_int("vr_x"));
	mu_assert_int_eq(0, global_int("vr_y"));
	mu_assert_int_eq(vb.screen->wndo.width, global_int("vr_w"));
	mu_assert_int_eq(vb.screen->wndo.height, global_int("vr_h"));
	mu_assert_int_eq(SMODE_VIEW_TEXTURE, global_int("at"));
	mu_assert_int_eq(SMODE_LAYOUT_TEXTURE, global_int("layout_seen"));
	mu_assert_int_eq(-1, smode_view_at(-1, 5));
	mu_assert_int_eq(-1, smode_view_at(vb.screen->wndo.width, 5));
	mu_check(smode_view_rect(SMODE_VIEW_TEXTURE, &r) >= Success);
	mu_check(r.width == w->width && r.height == w->height);
	mu_check(smode_view_rect(SMODE_VIEW_PROXY, &r) == Err_not_found);
	mu_check(r.width == 0 && r.height == 0);

	/* With the session's menus up: the panel and the menu bar are above
	 * the view, the pencel below it. */
	texel_point(5, 3, 1, &x, &y);
	seen.px = x;
	seen.py = y;
	install_driver(x, y);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_ranks);
	smode_menu_loop();
	remove_driver();
}

MU_TEST(texture_layout_opens_one_view_below_the_panel_covering_the_screen)
{
	mu_check(begin());
	run_view_script(body_layout);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(1, seen.probes);
	mu_check(seen.panel >= 0);
	mu_check(seen.pull >= 0);
	mu_check(seen.view > seen.panel);
	mu_check(seen.view > seen.pull);
	mu_check(seen.pencel > seen.view);
	mu_check(seen.view_at_point);
	mu_check(!smode_active());
	mu_check(texview() == NULL);
}

static struct {
	unsigned long before, after;
	Pixel pencel_px, view_px;
	bool pencel_open;
} paint_seen;

static void body_box_apply(PocoActivation* activation)
{
	Rectangle rect;
	Rectangle* box;
	Wndo* w;

	(void)activation;
	if (begin_texture_session(2) < Success) {
		return;
	}
	w = texview();
	if (w == NULL) {
		return;
	}
	box = zoom_box_rect_for_test();
	id_set_curink(opq_INKID);
	vs.ccolor = 0x41;
	vs.fillp = 1;
	vs.use_brush = 0;
	vs.use_grid = 0;
	set_render_clip(NULL);
	rect.x = 10;
	rect.y = 8;
	rect.width = 6;
	rect.height = 5;
	paint_seen.before = undo_fixture_checksum();
	box_apply(&rect);
	paint_seen.after = undo_fixture_checksum();
	paint_seen.pencel_px = (Pixel)pj_get_dot(vb.pencel, 12, 10);
	paint_seen.view_px = (Pixel)pj_get_dot(w, box->x + (12 - vl.zrect.x) * vs.zoomscale + 1,
										   box->y + (10 - vl.zrect.y) * vs.zoomscale + 1);
	paint_seen.pencel_open = wndo_rank(PENWNDO) > wndo_rank(w);
}

MU_TEST(pencel_stays_paintable_under_the_view)
{
	mu_check(begin());
	memset(&paint_seen, 0, sizeof(paint_seen));
	run_view_script(body_box_apply);
	mu_assert_int_eq(Success, body_begin);
	mu_check(paint_seen.pencel_open);
	mu_check(paint_seen.after != paint_seen.before); /* box_apply changed the frame */
	mu_assert_int_eq(0x41, paint_seen.pencel_px);
	mu_assert_int_eq(0x41, paint_seen.view_px); /* and the view mirrors it */
}

/*----------------------------------------------------------------------------
 * Input in the texture view
 *--------------------------------------------------------------------------*/

static struct {
	int clicks;
	int cview, cx, cy, cbuttons, cmods, mods_seen;
	int tex_x, tex_y; /* the texel clicked */
	int vx, vy;       /* view-relative point clicked */
	unsigned long before, after;
	Wndo* view;
} in;

/* Run the loop with steps already added, then read what the script saw. */
static void run_loop(int x, int y)
{
	install_driver(x, y);
	smode_menu_loop();
	remove_driver();
	in.clicks = global_int("clicks");
	in.cview = global_int("cview");
	in.cx = global_int("cx");
	in.cy = global_int("cy");
	in.cbuttons = global_int("cbuttons");
	in.cmods = global_int("cmods");
	in.mods_seen = global_int("mods_seen");
}

static void body_pen_tool(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	in.view = texview();
	in.tex_x = 9;
	in.tex_y = 6;
	texel_point(in.tex_x, in.tex_y, 1, &x, &y);
	seen.px = x;
	seen.py = y;
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_ranks);
	add_click(x, y, SDL_KMOD_NONE);
	run_loop(x, y);
}

MU_TEST(pen_down_in_texture_view_runs_the_current_pen_tool_at_texel_coords)
{
	mu_check(begin());
	memset(&in, 0, sizeof(in));
	memset(&seen, 0, sizeof(seen));
	use_probe_tool();
	run_view_script(body_pen_tool);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.view_at_point);
	mu_assert_int_eq(1, tool.calls);
	mu_check(tool.w == in.view);
	mu_check(tool.input_ok);
	mu_assert_int_eq(in.tex_x, tool.mx);
	mu_assert_int_eq(in.tex_y, tool.my);
	mu_assert_int_eq(0, in.clicks);
}

static void body_alt_click(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	in.view = texview();
	texel_point(9, 6, 1, &x, &y);
	in.vx = x - in.view->behind.x;
	in.vy = y - in.view->behind.y;
	add_click(x, y, SDL_KMOD_LALT);
	run_loop(x, y);
}

MU_TEST(alt_pen_down_calls_mode_click_with_view_relative_coords)
{
	mu_check(begin());
	memset(&in, 0, sizeof(in));
	use_probe_tool();
	run_view_script(body_alt_click);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(0, tool.calls);
	mu_assert_int_eq(1, in.clicks);
	mu_assert_int_eq(SMODE_VIEW_TEXTURE, in.cview);
	mu_assert_int_eq(in.vx, in.cx);
	mu_assert_int_eq(in.vy, in.cy);
	mu_assert_int_eq(SMODE_BUTTON_PEN, in.cbuttons);
	mu_assert_int_eq(SMODE_ALT, in.cmods);
	mu_assert_int_eq(SMODE_ALT, in.mods_seen); /* GetModifiers inside mode_click */
}

static void body_paint_off(PocoActivation* activation)
{
	Rectangle* box;
	int x, y, ox, oy;

	(void)activation;
	if (begin_texture_session(1) < Success || texview() == NULL) {
		return;
	}
	set_global_int("paint_on", 0);
	smode_dispatch_menu(3);
	mu_check(!smode_paint(SMODE_VIEW_TEXTURE));
	in.view = texview();
	box = zoom_box_rect_for_test();
	texel_point(9, 6, 0, &x, &y);
	/* in the surround, left of the texture */
	ox = in.view->behind.x + box->x - 8;
	oy = y;
	seen.px = x;
	seen.py = y;
	seen.px2 = ox;
	seen.py2 = oy;
	in.vx = ox - in.view->behind.x;
	in.vy = oy - in.view->behind.y;
	in.before = undo_fixture_checksum();
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_ranks);
	add_click(x, y, SDL_KMOD_NONE);
	add_click(ox, oy, SDL_KMOD_NONE);
	add_click(ox, oy, SDL_KMOD_LSHIFT);
	run_loop(x, y);
	in.after = undo_fixture_checksum();
}

MU_TEST(modesetpaint_false_routes_every_click_to_mode_click)
{
	mu_check(begin());
	memset(&in, 0, sizeof(in));
	memset(&seen, 0, sizeof(seen));
	use_probe_tool();
	run_view_script(body_paint_off);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.view_at_point && seen.view_at_point2);
	mu_assert_int_eq(0, tool.calls);
	mu_assert_int_eq(3, in.clicks);
	/* the last one: in the surround, with Shift */
	mu_assert_int_eq(in.vx, in.cx);
	mu_assert_int_eq(in.vy, in.cy);
	mu_assert_int_eq(SMODE_SHIFT, in.cmods);
	mu_check(in.after == in.before);
}

static void body_outside(PocoActivation* activation)
{
	Rectangle* box;
	int x, y, ox, oy;

	(void)activation;
	if (begin_texture_session(1) < Success || texview() == NULL) {
		return;
	}
	in.view = texview();
	box = zoom_box_rect_for_test();
	/* the texture at scale 1 is smaller than the view: centred in it */
	mu_assert_int_eq(vb.pencel->width, box->width);
	mu_assert_int_eq(vb.pencel->height, box->height);
	mu_assert_int_eq((in.view->width - vb.pencel->width) / 2, box->x);
	mu_assert_int_eq((in.view->height - vb.pencel->height) / 2, box->y);
	texel_point(20, 20, 0, &x, &y);
	ox = in.view->behind.x + box->x - 6;
	oy = y;
	seen.px = ox;
	seen.py = oy;
	seen.px2 = in.view->behind.x + box->x + box->width + 3;
	seen.py2 = in.view->behind.y + box->y + box->height + 2;
	in.before = undo_fixture_checksum();
	add_step(ox, oy, 0, 0, SDL_KMOD_NONE, probe_ranks);
	add_click(ox, oy, SDL_KMOD_NONE);
	add_click(seen.px2, seen.py2, SDL_KMOD_NONE);
	run_loop(ox, oy);
	in.after = undo_fixture_checksum();
}

MU_TEST(click_outside_the_centred_texture_does_not_paint)
{
	mu_check(begin());
	memset(&in, 0, sizeof(in));
	memset(&seen, 0, sizeof(seen));
	use_probe_tool();
	run_view_script(body_outside);
	mu_assert_int_eq(Success, body_begin);
	mu_check(seen.view_at_point && seen.view_at_point2);
	mu_assert_int_eq(0, tool.calls);
	mu_assert_int_eq(0, in.clicks);
	mu_check(in.after == in.before);
}

/*----------------------------------------------------------------------------
 * Texture zoom
 *--------------------------------------------------------------------------*/

static int min_int(int a, int b)
{
	return a < b ? a : b;
}

static void body_zoom(PocoActivation* activation)
{
	Rectangle* box;
	Wndo* w;
	int vw, vh, zrw, zrh, s, sx, sy;

	(void)activation;
	if (begin_texture_session(2) < Success || (w = texview()) == NULL) {
		return;
	}
	vw = w->width;
	vh = w->height;
	box = zoom_box_rect_for_test();
	/* scale 2: centred where the texture is smaller than the view */
	mu_assert_int_eq(min_int(vb.pencel->width * 2, vw), box->width);
	mu_assert_int_eq(min_int(vb.pencel->height * 2, vh), box->height);
	mu_assert_int_eq((vw - box->width) / 2, box->x);
	mu_assert_int_eq((vh - box->height) / 2, box->y);

	/* scale 8, panned: the texture fills the view */
	set_global_int("zs", 8);
	set_global_int("zx", 10);
	set_global_int("zy", 7);
	smode_dispatch_menu(2);
	zrw = min_int((vw + 7) / 8, vb.pencel->width);
	zrh = min_int((vh + 7) / 8, vb.pencel->height);
	mu_assert_int_eq(8, global_int("gs"));
	mu_assert_int_eq(min_int(10, vb.pencel->width - zrw), global_int("gx"));
	mu_assert_int_eq(min_int(7, vb.pencel->height - zrh), global_int("gy"));
	mu_assert_int_eq(8, vs.zoomscale);
	mu_assert_int_eq(global_int("gx"), vl.zrect.x);
	mu_assert_int_eq(global_int("gy"), vl.zrect.y);
	mu_check(vl.zoomwndo == w);
	/* the view shows the pencel from there */
	mu_assert_int_eq(pj_get_dot(vb.pencel, vl.zrect.x, vl.zrect.y),
					 pj_get_dot(w, box->x, box->y));
	mu_assert_int_eq(pj_get_dot(vb.pencel, vl.zrect.x + 3, vl.zrect.y + 2),
					 pj_get_dot(w, box->x + 3 * 8 + 5, box->y + 2 * 8 + 7));

	/* a source past the pencel is kept inside it, and reads back so */
	set_global_int("zx", 1000);
	set_global_int("zy", -50);
	smode_dispatch_menu(2);
	mu_assert_int_eq(vb.pencel->width - zrw, global_int("gx"));
	mu_assert_int_eq(0, global_int("gy"));

	/* back to 1: centred, the whole pencel */
	set_global_int("zs", 1);
	smode_dispatch_menu(2);
	mu_assert_int_eq(1, global_int("gs"));
	mu_assert_int_eq(0, global_int("gx"));
	mu_assert_int_eq(0, global_int("gy"));
	mu_assert_int_eq(vb.pencel->width, box->width);
	mu_assert_int_eq((vw - vb.pencel->width) / 2, box->x);

	/* scales out of range are refused and change nothing */
	mu_assert_int_eq(Err_bad_input, smode_set_texture_zoom(0, 0, 0));
	mu_assert_int_eq(Err_bad_input, smode_set_texture_zoom(17, 0, 0));
	smode_texture_zoom(&s, &sx, &sy);
	mu_assert_int_eq(1, s);
	mu_assert_int_eq(1, vs.zoomscale);

	/* ModeRedraw redraws the view from the pencel */
	pj_set_rast(w, 0);
	smode_dispatch_menu(5);
	mu_assert_int_eq(pj_get_dot(vb.pencel, 4, 5), pj_get_dot(w, box->x + 4, box->y + 5));
	mu_check(smode_active() && !smode_closing());
}

MU_TEST(modesettexturezoom_pans_and_scales_and_reads_back)
{
	mu_check(begin());
	run_view_script(body_zoom);
	mu_assert_int_eq(Success, body_begin);
}

/*----------------------------------------------------------------------------
 * Layout changes and session end
 *--------------------------------------------------------------------------*/

static Wndo* first_view;

static void snap_panel(int which)
{
	Wndo* p = panel_wndo();
	int i, x, y;

	if (p == NULL) {
		return;
	}
	seen.panel_rect.x = p->behind.x;
	seen.panel_rect.y = p->behind.y;
	seen.panel_rect.width = p->width;
	seen.panel_rect.height = p->height;
	for (i = 0; i < 64; i++) {
		x = p->behind.x + (i * 7) % p->width;
		y = p->behind.y + (i * 5) % p->height;
		seen.panel_px[which][i] = (Pixel)pj_get_dot((Raster*)vb.screen->viscel, x, y);
	}
}

static void probe_before(void)
{
	snap_panel(0);
	first_view = texview();
}

static void probe_after(void)
{
	snap_panel(1);
	probe_ranks();
}

static void body_layout_change(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	texel_point(5, 3, 1, &x, &y);
	seen.px = x;
	seen.py = y;
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_before);
	add_key(x, y, 'n');
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
	add_key(x, y, 't');
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_after);
	run_loop(x, y);
	in.cx = global_int("refreshes");
	in.cy = global_int("last_dirty");
}

MU_TEST(layout_change_inside_a_session_keeps_menus_on_top)
{
	mu_check(begin());
	memset(&in, 0, sizeof(in));
	memset(&seen, 0, sizeof(seen));
	first_view = NULL;
	run_view_script(body_layout_change);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(1, seen.probes);
	mu_check(first_view != NULL);
	mu_check(seen.panel >= 0 && seen.pull >= 0);
	mu_check(seen.view > seen.panel);
	mu_check(seen.view > seen.pull);
	mu_check(seen.pencel > seen.view);
	mu_check(seen.view_at_point);
	/* the panel was not redrawn or moved */
	mu_check(memcmp(seen.panel_px[0], seen.panel_px[1], sizeof(seen.panel_px[0])) == 0);
	/* the script was told */
	mu_check(in.cx >= 2);
	mu_check((in.cy & SMODE_DIRTY_LAYOUT) != 0);
}

static struct {
	SHORT scale, zcentx, zcenty;
	int num_wins;
	Wndo* zoomwndo;
	Rectangle zrect;
} user;

static void body_session_end(PocoActivation* activation)
{
	(void)activation;
	if (begin_texture_session(1) < Success || texview() == NULL) {
		return;
	}
	in.view = texview();
	mu_check(zoom_view_attached());
	mu_check(vl.zoomwndo == in.view);
	mu_assert_int_eq(1, vs.zoomscale);
	vs.zcentx = vs.zcenty = 0x1234; /* the pan tool's save_zrectpos */
	set_global_int("zs", 3);
	set_global_int("zx", 4);
	set_global_int("zy", 4);
	smode_dispatch_menu(2);
	mu_assert_int_eq(3, vs.zoomscale);
}

MU_TEST(session_end_closes_views_and_restores_user_zoom)
{
	mu_check(begin());
	memset(&in, 0, sizeof(in));
	/* the user's zoom window is open, at 4 */
	vs.zoomscale = 4;
	vs.zcentx = vs.zcenty = 0x4000;
	vl.zwinw = 96;
	vl.zwinh = 64;
	vl.zwincent.x = 80;
	vl.zwincent.y = 60;
	vs.zoom_open = 1;
	init_zoom();
	mu_check(vl.zoomwndo != NULL);
	user.scale = vs.zoomscale;
	user.zcentx = vs.zcentx;
	user.zcenty = vs.zcenty;
	user.num_wins = vb.screen->num_wins;
	user.zrect = vl.zrect;

	run_view_script(body_session_end);
	mu_assert_int_eq(Success, body_begin);
	mu_check(!smode_active());
	mu_check(texview() == NULL);
	mu_check(!zoom_view_attached());
	mu_assert_int_eq(user.num_wins, vb.screen->num_wins); /* the view is gone */
	mu_assert_int_eq(SMODE_LAYOUT_NONE, smode_layout());
	/* the user's zoom window is back, as it was */
	mu_check(vs.zoom_open);
	mu_check(vl.zoomwndo != NULL);
	mu_assert_int_eq(ZOOM_WNDOID, vl.zoomwndo->userid);
	mu_assert_int_eq(user.scale, vs.zoomscale);
	mu_assert_int_eq(user.zcentx, vs.zcentx);
	mu_assert_int_eq(user.zcenty, vs.zcenty);
	mu_check(memcmp(&user.zrect, &vl.zrect, sizeof(Rectangle)) == 0);
	mu_check(!zoom_disabled());
	close_zwinmenu();
}

/*----------------------------------------------------------------------------
 * Settings files
 *--------------------------------------------------------------------------*/

static struct {
	Vsettings file;    /* the temp settings file, flushed while attached */
	SHORT view_scale;  /* vs.zoomscale after reloading it */
	UBYTE view_open;   /* vs.zoom_open after reloading it */
	bool still_view;   /* vl.zoomwndo is still the view */
	Errcode flush_err, read_err, reload_err;
} set_seen;

static void body_settings(PocoActivation* activation)
{
	(void)activation;
	if (begin_texture_session(1) < Success || texview() == NULL) {
		return;
	}
	vs.zcentx = vs.zcenty = 0x2222; /* the pan tool's save_zrectpos */
	set_seen.flush_err = flush_tsettings(true);
	set_seen.read_err = reload_tsettings(&set_seen.file, NULL);
	/* What otempflx does: vs reloaded from the file in place. */
	set_seen.reload_err = reload_tsettings(&vs, NULL);
	set_seen.view_scale = vs.zoomscale;
	set_seen.view_open = vs.zoom_open;
	set_seen.still_view = vl.zoomwndo == texview() && zoom_view_attached();
	/* The view still mirrors paint. */
	upd_zoom_dot(0x33, 2, 2);
}

MU_TEST(view_zoom_does_not_leak_into_the_settings_files)
{
	mu_check(begin());
	memset(&set_seen, 0, sizeof(set_seen));
	/* The file says 6 (as a settings file loaded mid-session would);
	 * the user is at 5, zoom closed. */
	vs.zoom_open = 0;
	vs.zoomscale = 6;
	vs.zcentx = vs.zcenty = 0x1111;
	mu_check(flush_tsettings(true) >= Success);
	vs.zoomscale = 5;

	run_view_script(body_settings);
	mu_assert_int_eq(Success, body_begin);
	mu_check(set_seen.flush_err >= Success);
	mu_check(set_seen.read_err >= Success);
	mu_check(set_seen.reload_err >= Success);
	/* what was written is the user's zoom, not the view's */
	mu_assert_int_eq(0, set_seen.file.zoom_open);
	mu_assert_int_eq(5, set_seen.file.zoomscale);
	mu_assert_int_eq(0x1111, set_seen.file.zcentx);
	mu_assert_int_eq(0x1111, set_seen.file.zcenty);
	/* loading it back left the view alone */
	mu_assert_int_eq(1, set_seen.view_scale);
	mu_assert_int_eq(1, set_seen.view_open);
	mu_check(set_seen.still_view);
	/* the user's settings come back at the end */
	mu_assert_int_eq(5, vs.zoomscale);
	mu_check(!vs.zoom_open);
	mu_assert_int_eq(0x1111, vs.zcentx);
}

/* What load_vsettings and reload_tsettings do to vs while a view is
 * attached: the file's zoom lands in vs, then the hook runs. */
static void body_load(PocoActivation* activation)
{
	(void)activation;
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	vs.zoom_open = 0;
	vs.zoomscale = 6;
	vs.zcentx = vs.zcenty = 0x1111;
	zoom_view_settings_loaded();
	set_seen.view_scale = vs.zoomscale;
	set_seen.view_open = vs.zoom_open;
	set_seen.still_view = vl.zoomwndo == texview() && zoom_view_attached();
}

MU_TEST(settings_loaded_while_attached_become_the_users)
{
	mu_check(begin());
	memset(&set_seen, 0, sizeof(set_seen));
	vs.zoom_open = 0;
	vs.zoomscale = 5;
	vs.zcentx = vs.zcenty = 0x3333;

	run_view_script(body_load);
	mu_assert_int_eq(Success, body_begin);
	/* the view keeps its own zoom */
	mu_assert_int_eq(2, set_seen.view_scale);
	mu_assert_int_eq(1, set_seen.view_open);
	mu_check(set_seen.still_view);
	/* and what was loaded is the user's once the session ends */
	mu_assert_int_eq(6, vs.zoomscale);
	mu_assert_int_eq(0x1111, vs.zcentx);
	mu_assert_int_eq(0x1111, vs.zcenty);
	mu_check(!vs.zoom_open);
}

/*----------------------------------------------------------------------------
 * The native view service, through a fake ops table
 *--------------------------------------------------------------------------*/

#define FAKE_RGB 0x00ABCDEFu

/* What the fake module saw. */
static struct {
	int render, texture_changed, frame_changed;
	int order[32]; /* 'R' render, 'T' texture_changed, 'F' frame_changed */
	int order_n;
	void* ud;
	int view, kind;
	bool tx_null;
	AniModeTexXform tx;
	unsigned flags;
	AniModeDirect out;
	Rcel* texture;
	Rectangle rect;
	int frame_ix;
	const Cmap* cmap;
	int refreshes_at_frame; /* the script's refresh count as frame_changed ran */
} fake;

static int fake_ud;

static void fake_note(int what)
{
	if (fake.order_n < (int)(sizeof(fake.order) / sizeof(fake.order[0]))) {
		fake.order[fake.order_n++] = what;
	}
}

static void fake_render(void* ud, int view, int kind, const AniModeDirect* out,
						const AniModeTexXform* tx, unsigned flags)
{
	int x, y;

	fake.render++;
	fake_note('R');
	fake.ud = ud;
	fake.view = view;
	fake.kind = kind;
	fake.tx_null = tx == NULL;
	if (tx != NULL) {
		fake.tx = *tx;
	}
	fake.flags = flags;
	fake.out = *out;
	for (y = 0; y < out->height; y++) {
		for (x = 0; x < out->width; x++) {
			out->pixels[(size_t)y * out->pitch + x] = FAKE_RGB;
		}
	}
}

static void fake_texture_changed(void* ud, Rcel* texture, const Rectangle* rect)
{
	fake.texture_changed++;
	fake_note('T');
	fake.ud = ud;
	fake.texture = texture;
	fake.rect = *rect;
}

static void fake_frame_changed(void* ud, int frame_ix, const Cmap* cmap)
{
	fake.frame_changed++;
	fake_note('F');
	fake.ud = ud;
	fake.frame_ix = frame_ix;
	fake.cmap = cmap;
	fake.refreshes_at_frame = act != NULL ? global_int("refreshes") : -1;
}

static const AniModeViewOps fake_ops = {
	fake_render, NULL, NULL, NULL, NULL, NULL, fake_texture_changed, fake_frame_changed,
};

static void fake_reset(void)
{
	memset(&fake, 0, sizeof(fake));
}

static const AniModeViewService* view_service(void)
{
	return (const AniModeViewService*)ani_poco_find_service(SMODE_VIEW_SERVICE_NAME,
															SMODE_VIEW_SERVICE_ABI);
}

/* Open a texture session at scale, register the fake ops and drain the
 * first report; the counters start from zero. */
static bool begin_with_fake_ops(int scale)
{
	const AniModeViewService* svc;

	if (begin_texture_session(scale) < Success || texview() == NULL) {
		return false;
	}
	svc = view_service();
	if (svc == NULL || svc->set_ops(&fake_ops, &fake_ud) < Success) {
		return false;
	}
	smode_drain();
	fake_reset();
	return true;
}

static bool full_pencel(const Rectangle* r)
{
	return r->x == 0 && r->y == 0 && r->width == vb.pencel->width &&
		   r->height == vb.pencel->height;
}

static struct {
	bool ok[16];
	int n[8];
	uint32_t px[4];
	Rectangle r;
} svc_seen;

static void body_service_availability(PocoActivation* activation)
{
	const AniModeViewService* svc;
	Rectangle r;

	(void)activation;
	svc_seen.ok[0] = view_service() == NULL; /* main has run, no session yet */
	if (begin_texture_session(2) < Success) {
		return;
	}
	svc = view_service();
	svc_seen.ok[1] = svc != NULL && svc == smode_view_service();
	svc_seen.ok[2] = svc != NULL && svc->abi_version == 1;
	svc_seen.ok[3] = ani_poco_find_service(SMODE_VIEW_SERVICE_NAME, 2) == NULL;
	if (svc != NULL) {
		svc->get_view_rect(SMODE_VIEW_TEXTURE, &r);
		svc_seen.ok[4] = r.x == 0 && r.y == 0 && r.width == texview()->width &&
						 r.height == texview()->height;
		svc->get_view_rect(SMODE_VIEW_PROXY, &r);
		svc_seen.ok[5] = r.width == 0 && r.height == 0;
	}
	smode_end();
	svc_seen.ok[6] = view_service() == NULL;
	svc_seen.ok[7] = smode_view_service()->set_ops(&fake_ops, &fake_ud) == Err_uninit;
}

MU_TEST(service_is_available_by_name_only_while_a_session_is_open)
{
	mu_check(begin());
	memset(&svc_seen, 0, sizeof(svc_seen));
	mu_check(view_service() == NULL);
	run_view_script(body_service_availability);
	mu_assert_int_eq(Success, body_begin);
	mu_check(svc_seen.ok[0]);
	mu_check(svc_seen.ok[1]);
	mu_check(svc_seen.ok[2]);
	mu_check(svc_seen.ok[3]);
	mu_check(svc_seen.ok[4]);
	mu_check(svc_seen.ok[5]);
	mu_check(svc_seen.ok[6]);
	mu_check(svc_seen.ok[7]);
	mu_check(view_service() == NULL);
}

static void body_render_op(PocoActivation* activation)
{
	uint32_t* direct;
	UBYTE* ref;
	Wndo* w;
	size_t mid;

	(void)activation;
	if (!begin_with_fake_ops(2) || smode_view_buffers(SMODE_VIEW_TEXTURE, &direct, &ref) < Success) {
		return;
	}
	w = texview();
	mid = (size_t)(w->height / 2) * w->width + w->width / 2;
	/* ModeRedraw renders through the op, not the built-in renderer */
	smode_dispatch_menu(5);
	svc_seen.n[0] = fake.render;
	svc_seen.ok[0] = fake.ud == &fake_ud;
	svc_seen.px[0] = direct[0];   /* surround */
	svc_seen.px[1] = direct[mid]; /* texture */
	/* unregistered: the built-in renderer is back */
	fake_reset();
	svc_seen.ok[1] = smode_view_service()->set_ops(NULL, NULL) >= Success;
	svc_seen.ok[2] = smode_view_ops() == NULL;
	smode_dispatch_menu(5);
	svc_seen.n[1] = fake.render;
	svc_seen.px[2] = direct[0];
	svc_seen.px[3] = direct[mid];
}

MU_TEST(registered_render_op_replaces_the_builtin_renderer)
{
	mu_check(begin());
	memset(&svc_seen, 0, sizeof(svc_seen));
	run_view_script(body_render_op);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(1, svc_seen.n[0]);
	mu_check(svc_seen.ok[0]);
	mu_check(svc_seen.px[0] == FAKE_RGB);
	mu_check(svc_seen.px[1] == FAKE_RGB);
	mu_check(svc_seen.ok[1]);
	mu_check(svc_seen.ok[2]);
	mu_assert_int_eq(0, svc_seen.n[1]);
	mu_check(svc_seen.px[2] == SMODE_SURROUND_RGB);
	mu_check(svc_seen.px[3] != FAKE_RGB);
}

static void body_render_args(PocoActivation* activation)
{
	uint32_t* direct;
	UBYTE* ref;
	Rectangle* box;
	Wndo* w;

	(void)activation;
	if (!begin_with_fake_ops(2)) {
		return;
	}
	/* a pan and zoom re-renders with the new transform */
	set_global_int("zs", 16);
	set_global_int("zx", 5);
	set_global_int("zy", 4);
	smode_dispatch_menu(2);
	if (smode_view_buffers(SMODE_VIEW_TEXTURE, &direct, &ref) < Success) {
		return;
	}
	w = texview();
	box = zoom_box_rect_for_test();
	svc_seen.ok[0] = fake.render >= 1;
	svc_seen.ok[1] = fake.view == SMODE_VIEW_TEXTURE && fake.kind == SMODE_VIEW_TEXTURE;
	svc_seen.ok[2] = !fake.tx_null && fake.tx.scale == 16 && fake.tx.src_x == vl.zrect.x &&
					 fake.tx.src_y == vl.zrect.y && vl.zrect.x == 5 && vl.zrect.y == 4;
	svc_seen.ok[3] = fake.tx.box_x == box->x && fake.tx.box_y == box->y &&
					 fake.tx.box_w == box->width && fake.tx.box_h == box->height;
	svc_seen.ok[4] = fake.tx.tex_w == vb.pencel->width && fake.tx.tex_h == vb.pencel->height;
	svc_seen.ok[5] = fake.out.pixels == direct && fake.out.pitch == w->width &&
					 fake.out.width == w->width && fake.out.height == w->height;
	svc_seen.ok[6] = fake.flags == 0;
}

MU_TEST(render_op_receives_kind_and_texture_transform)
{
	mu_check(begin());
	memset(&svc_seen, 0, sizeof(svc_seen));
	run_view_script(body_render_args);
	mu_assert_int_eq(Success, body_begin);
	mu_check(svc_seen.ok[0]);
	mu_check(svc_seen.ok[1]);
	mu_check(svc_seen.ok[2]);
	mu_check(svc_seen.ok[3]);
	mu_check(svc_seen.ok[4]);
	mu_check(svc_seen.ok[5]);
	mu_check(svc_seen.ok[6]);
}

/* Paint as a tool does: through the zoom mirror, inside the tool bracket. */
static void tool_dot(int x, int y)
{
	smode_set_in_tool(true);
	both_put_dot((Raster*)vb.pencel, (Pixel)(pj_get_dot(vb.pencel, x, y) + 1), x, y);
	smode_set_in_tool(false);
}

static void body_dirty_rect(PocoActivation* activation)
{
	(void)activation;
	if (!begin_with_fake_ops(2)) {
		return;
	}
	tool_dot(8, 8);
	tool_dot(12, 10);
	tool_dot(9, 9);
	smode_invalidate(SMODE_DIRTY_PIXELS);
	smode_drain();
	svc_seen.n[0] = fake.texture_changed;
	svc_seen.r = fake.rect;
	svc_seen.ok[0] = fake.texture == vb.pencel && fake.ud == &fake_ud;
	/* texture_changed comes before the re-render */
	svc_seen.ok[1] = fake.order_n == 2 && fake.order[0] == 'T' && fake.order[1] == 'R';
	svc_seen.n[1] = fake.frame_changed;
	/* nothing new: the next drain reports nothing */
	smode_invalidate(SMODE_DIRTY_OVERLAY);
	smode_drain();
	svc_seen.n[2] = fake.texture_changed;
}

MU_TEST(texture_changed_gets_the_accumulated_dirty_rect_once_per_drain)
{
	mu_check(begin());
	memset(&svc_seen, 0, sizeof(svc_seen));
	run_view_script(body_dirty_rect);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(1, svc_seen.n[0]);
	mu_assert_int_eq(8, svc_seen.r.x);
	mu_assert_int_eq(8, svc_seen.r.y);
	mu_assert_int_eq(5, svc_seen.r.width);
	mu_assert_int_eq(3, svc_seen.r.height);
	mu_check(svc_seen.ok[0]);
	mu_check(svc_seen.ok[1]);
	mu_assert_int_eq(0, svc_seen.n[1]);
	mu_assert_int_eq(1, svc_seen.n[2]);
}

static bool press_undo(void)
{
	bool used;

	icb.hitstate |= KEYHIT;
	icb.inkey = '\b';
	used = smode_keys();
	icb.hitstate &= ~KEYHIT;
	icb.inkey = 0;
	return used;
}

static void body_undo_full(PocoActivation* activation)
{
	(void)activation;
	if (!begin_with_fake_ops(2)) {
		return;
	}
	/* a small stroke the user then undoes */
	start_line_undo();
	tool_dot(8, 8);
	end_line_undo();
	smode_drain();
	fake_reset();
	svc_seen.ok[0] = press_undo();
	svc_seen.n[0] = fake.texture_changed;
	svc_seen.r = fake.rect;
	svc_seen.ok[1] = fake.render >= 1 && fake.order[0] == 'T';
}

MU_TEST(undo_reports_a_full_frame_texture_change)
{
	mu_check(begin());
	memset(&svc_seen, 0, sizeof(svc_seen));
	view_flags = SMODE_UNDO_LIVE;
	run_view_script(body_undo_full);
	mu_assert_int_eq(Success, body_begin);
	mu_check(svc_seen.ok[0]);
	mu_assert_int_eq(1, svc_seen.n[0]);
	mu_check(full_pencel(&svc_seen.r));
	mu_check(svc_seen.ok[1]);
}

static void body_frame_seek(PocoActivation* activation)
{
	int i;

	(void)activation;
	if (!begin_with_fake_ops(2)) {
		return;
	}
	svc_seen.n[0] = global_int("refreshes");
	flxtime_data.seek_frame(1, flxtime_data.data);
	svc_seen.ok[0] = undo_fixture_frame() == 1;
	svc_seen.n[1] = fake.frame_changed;
	svc_seen.n[2] = fake.frame_ix;
	svc_seen.ok[1] = fake.cmap == vb.pencel->cmap;
	svc_seen.n[3] = fake.refreshes_at_frame;
	svc_seen.n[4] = global_int("refreshes");
	svc_seen.n[5] = fake.texture_changed;
	svc_seen.r = fake.rect;
	/* texture, frame, then the re-render */
	svc_seen.ok[2] = fake.order_n >= 3 && fake.order[0] == 'T' && fake.order[1] == 'F';
	for (i = 2; i < fake.order_n; i++) {
		svc_seen.ok[2] = svc_seen.ok[2] && fake.order[i] == 'R';
	}
}

MU_TEST(frame_seek_calls_frame_changed_before_mode_refresh)
{
	mu_check(begin());
	memset(&svc_seen, 0, sizeof(svc_seen));
	run_view_script(body_frame_seek);
	mu_assert_int_eq(Success, body_begin);
	mu_check(svc_seen.ok[0]);
	mu_assert_int_eq(1, svc_seen.n[1]);
	mu_assert_int_eq(1, svc_seen.n[2]);
	mu_check(svc_seen.ok[1]);
	mu_assert_int_eq(svc_seen.n[0], svc_seen.n[3]);   /* before mode_refresh */
	mu_assert_int_eq(svc_seen.n[0] + 1, svc_seen.n[4]); /* which then ran once */
	mu_assert_int_eq(1, svc_seen.n[5]);
	mu_check(full_pencel(&svc_seen.r));
	mu_check(svc_seen.ok[2]);
}

static void body_unregister(PocoActivation* activation)
{
	(void)activation;
	if (!begin_with_fake_ops(2)) {
		return;
	}
	svc_seen.ok[0] = smode_view_ops() == &fake_ops;
	smode_end();
	svc_seen.ok[1] = smode_view_ops() == NULL;
	svc_seen.n[0] = fake.render + fake.texture_changed + fake.frame_changed;
}

MU_TEST(ops_are_unregistered_at_session_end)
{
	mu_check(begin());
	memset(&svc_seen, 0, sizeof(svc_seen));
	run_view_script(body_unregister);
	mu_assert_int_eq(Success, body_begin);
	mu_check(svc_seen.ok[0]);
	mu_check(svc_seen.ok[1]);
	mu_assert_int_eq(0, svc_seen.n[0]); /* no op is called on the way out */
	mu_check(smode_view_ops() == NULL);
	mu_check(view_service() == NULL);
}

/* Decision (#461): the host sets no dirty bits for a script's own drawing
 * or colour-map builtins.  SetPixel and SetColorMap in a callback reach
 * neither mode_refresh nor the service; ModeInvalidate(MODE_DIRTY_PIXELS |
 * MODE_DIRTY_CMAP) after them reports the whole pencel and the frame. */
static void body_script_drawing(PocoActivation* activation)
{
	(void)activation;
	if (!begin_with_fake_ops(2)) {
		return;
	}
	svc_seen.n[0] = global_int("refreshes");
	smode_dispatch_menu(6);
	svc_seen.n[1] = global_int("refreshes");
	svc_seen.n[2] = fake.texture_changed + fake.frame_changed;
	svc_seen.ok[0] = pj_get_dot(vb.pencel, 3, 3) == 9; /* it did draw */
	smode_dispatch_menu(7);
	svc_seen.n[3] = global_int("refreshes");
	svc_seen.n[4] = global_int("last_dirty");
	svc_seen.n[5] = fake.texture_changed;
	svc_seen.n[6] = fake.frame_changed;
	svc_seen.r = fake.rect;
}

MU_TEST(script_drawing_reaches_the_service_only_through_mode_invalidate)
{
	mu_check(begin());
	memset(&svc_seen, 0, sizeof(svc_seen));
	run_view_script(body_script_drawing);
	mu_assert_int_eq(Success, body_begin);
	mu_check(svc_seen.ok[0]);
	mu_assert_int_eq(svc_seen.n[0], svc_seen.n[1]); /* no mode_refresh */
	mu_assert_int_eq(0, svc_seen.n[2]);             /* nor the service */
	mu_assert_int_eq(svc_seen.n[0] + 1, svc_seen.n[3]);
	mu_assert_int_eq(SMODE_DIRTY_PIXELS | SMODE_DIRTY_CMAP, svc_seen.n[4]);
	mu_assert_int_eq(1, svc_seen.n[5]);
	mu_assert_int_eq(1, svc_seen.n[6]);
	mu_check(full_pencel(&svc_seen.r));
}

MU_TEST_SUITE(smode_view_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(texture_layout_opens_one_view_below_the_panel_covering_the_screen);
	MU_RUN_TEST(pencel_stays_paintable_under_the_view);
	MU_RUN_TEST(pen_down_in_texture_view_runs_the_current_pen_tool_at_texel_coords);
	MU_RUN_TEST(alt_pen_down_calls_mode_click_with_view_relative_coords);
	MU_RUN_TEST(modesetpaint_false_routes_every_click_to_mode_click);
	MU_RUN_TEST(click_outside_the_centred_texture_does_not_paint);
	MU_RUN_TEST(modesettexturezoom_pans_and_scales_and_reads_back);
	MU_RUN_TEST(layout_change_inside_a_session_keeps_menus_on_top);
	MU_RUN_TEST(session_end_closes_views_and_restores_user_zoom);
	MU_RUN_TEST(view_zoom_does_not_leak_into_the_settings_files);
	MU_RUN_TEST(settings_loaded_while_attached_become_the_users);
	MU_RUN_TEST(service_is_available_by_name_only_while_a_session_is_open);
	MU_RUN_TEST(registered_render_op_replaces_the_builtin_renderer);
	MU_RUN_TEST(render_op_receives_kind_and_texture_transform);
	MU_RUN_TEST(texture_changed_gets_the_accumulated_dirty_rect_once_per_drain);
	MU_RUN_TEST(undo_reports_a_full_frame_texture_change);
	MU_RUN_TEST(frame_seek_calls_frame_changed_before_mode_refresh);
	MU_RUN_TEST(ops_are_unregistered_at_session_end);
	MU_RUN_TEST(script_drawing_reaches_the_service_only_through_mode_invalidate);
}

int main(void)
{
	MU_RUN_SUITE(smode_view_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
