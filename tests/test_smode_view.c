/* test_smode_view.c - a script mode's views: the texture view covers the
 * screen below the menus, shows the pencel through the zoom machinery, runs
 * the pen tool at texel coordinates and hands Alt or paint-off pen-downs to
 * mode_click; the session closes the views and gives the user's zoom back,
 * and the view's zoom never reaches a settings file.  The last tests run
 * modedemo (src/resource/modedemo.poc) in its texture view: tools and inks
 * paint through it, Alt+Shift and Alt+Ctrl drags pan and zoom it, F fits it.
 *
 * With MODEDEMO_PNG_DIR set in the environment the stroke test writes
 * modedemo_view_scale4.png and modedemo_view_scale1.png there: the screen
 * with a Draw stroke in progress at scale 4 and at scale 1. */

#define INPUT_INTERNALS
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <poco/poco.h>

#include "errcodes.h"
#include "golden_frame.h"
#include "idriver.h"
#include "inks.h"
#include "input.h"
#include "jimk.h"
#include "mask.h"
#include "menus.h"
#include "present.h"
#include "brush.h"
#include "options.h"
#include "pentools.h"
#include "ptrmacro.h"
#include "redo.h"
#include "render.h"
#include "smode.h"
#include "tagrast.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vsetfile.h"
#include "wndo.h"
#include "zoom.h"
#include "rastcurs.h"
#include "undo_sites.h"
#include "vpsubs.h"
#include "qpoco.h"
#include "timesels.h"
#include "ani_poco_services.h"

#ifndef MODEDEMO_DIR
#error MODEDEMO_DIR must name src/resource
#endif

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

#define MAX_STEPS 128

static Step steps[MAX_STEPS];
static int step_count;
static int step_ix;
static int tail_polls;
static int out_polls;
static LONG drv_pos[3], drv_min[3], drv_max[3], drv_clipmax[3];
static UBYTE drv_flags[3];
static Idriver step_drv;
static Idriver* saved_drv;
static LONG saved_p[2], saved_q[2];
static bool driver_installed;

/* Steps, then (once they have run out) Escape while the session is idle,
 * so the loop always ends; and Escape after a while inside a callback. */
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
	/* Outside a session (a restarted main's abort box, a report): after a
	 * while, Escape and right clicks rather than a hang. */
	if (!smode_active()) {
		++out_polls;
		if (out_polls > 50) {
			if ((out_polls & 3) == 1) {
				idr->key_code = ESCKEY;
			} else if ((out_polls & 3) == 2) {
				idr->buttons = MBRIGHT;
			}
		}
	}
	if (smode_active() && !smode_closing() && !smode_in_callback() && (tail_polls & 1) != 0) {
		idr->key_code = ESCKEY;
	}
	/* Something inside a callback (a requester) is waiting for input the
	 * test never gives: answer it with Escape and right clicks rather than
	 * hang. */
	if (smode_in_callback() && tail_polls > 2000) {
		if ((tail_polls & 3) == 1) {
			idr->key_code = ESCKEY;
		} else if ((tail_polls & 3) == 2) {
			idr->buttons = MBRIGHT;
		}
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
	out_polls = 0;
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
	smode_set_abort_check(NULL, NULL);
	smode_set_abort_confirm(NULL);
	smode_set_reporter(NULL, NULL);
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
	"int lastkey, xkeys, spun, spin_done, spin_ms;\n"                                  \
	"long t0;\n"                                                                       \
	"int exit_spin, exits, restarted;\n"                                               \
	"int *nullp;\n"                                                                    \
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
	"\tif (id == 8) {\n"                                                              \
	"\t\tt0 = Clock1000();\n"                                                         \
	"\t\tif (spin_ms == 0) spin_ms = 700;\n"                                           \
	"\t\twhile (Clock1000() - t0 < spin_ms)\n"                                         \
	"\t\t\tspun = spun + 1;\n"                                                        \
	"\t\tspin_done = 1;\n"                                                            \
	"\t}\n"                                                                           \
	"\tif (id >= 11 && id <= 15) {\n"                                                 \
	"\t\tt0 = Clock1000();\n"                                                         \
	"\t\twhile (Clock1000() - t0 < spin_ms)\n"                                         \
	"\t\t\tspun = spun + 1;\n"                                                        \
	"\t\tif (id == 11) *nullp = 1;\n"                                                 \
	"\t\tif (id == 12) ModeRestart(\"again\");\n"                                     \
	"\t\tif (id == 15) ModeRestart(\"spin\");\n"                                      \
	"\t\tif (id == 13) ExitMode(0);\n"                                                \
	"\t\tif (id == 14) ModeSetTextureZoom(8, 30, 20);\n"                              \
	"\t\tspin_done = 1;\n"                                                            \
	"\t}\n"                                                                           \
	"\tif (id == 10) {\n"                                                             \
	"\t\twhile (1)\n"                                                                 \
	"\t\t\tspun = spun + 1;\n"                                                        \
	"\t}\n"                                                                           \
	"}\n"                                                                              \
	"Boolean mode_key(int key, int mods)\n{\n"                                         \
	"\tint c = key & 0xff;\n"                                                          \
	"\tlastkey = c;\n"                                                                 \
	"\tif (c == 'x') xkeys = xkeys + 1;\n"                                             \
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
	"void mode_exit(void)\n{\n"                                                       \
	"\texits = exits + 1;\n"                                                           \
	"\tif (exit_spin) {\n"                                                             \
	"\t\tt0 = Clock1000();\n"                                                         \
	"\t\twhile (Clock1000() - t0 < 700)\n"                                            \
	"\t\t\tspun = spun + 1;\n"                                                        \
	"\t}\n"                                                                           \
	"}\n"                                                                              \
	"int main(int argc, char **argv)\n{\n"                                            \
	"\tstart_layout = 1;\n"                                                            \
	"\tstart_scale = 2;\n"                                                             \
	"\tif (argc == 2) {\n"                                                             \
	"\t\trestarted = 1;\n"                                                            \
	"\t\tif (argv[1][0] == 's') {\n"                                                  \
	"\t\t\twhile (1)\n"                                                               \
	"\t\t\t\tspun = spun + 1;\n"                                                      \
	"\t\t}\n"                                                                         \
	"\t}\n"                                                                           \
	"\tEnterMode(\"view\", %d);\n"                                                     \
	"\treturn 0;\n"                                                                   \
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

	/* a source may go past the pencel's edges, as far as leaves one pixel
	 * in view; it reads back as kept */
	set_global_int("zx", 1000);
	set_global_int("zy", -1000);
	smode_dispatch_menu(2);
	mu_assert_int_eq(vb.pencel->width - 1, global_int("gx"));
	mu_assert_int_eq(1 - (vh + 7) / 8, global_int("gy"));
	/* the view shows the last column at its left, and the top row at its
	 * bottom, the surround around them */
	mu_assert_int_eq(vb.pencel->width - 1, vl.zrect.x);
	mu_assert_int_eq(1, vl.zrect.width);
	mu_assert_int_eq(0, box->x);
	mu_assert_int_eq(0, vl.zrect.y);
	mu_assert_int_eq((vh + 7) / 8 * 8 - 8, box->y);
	set_global_int("zx", -3);
	set_global_int("zy", 2);
	smode_dispatch_menu(2);
	mu_assert_int_eq(-3, global_int("gx"));
	mu_assert_int_eq(3 * 8, box->x);
	mu_assert_int_eq(0, vl.zrect.x);
	mu_assert_int_eq(pj_get_dot(vb.pencel, 0, 2), pj_get_dot(w, box->x, box->y));

	/* back to 1 at 0, 0: centred, the whole pencel */
	set_global_int("zx", 0);
	set_global_int("zy", 0);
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
	int render_kind[SMODE_VIEW_COUNT]; /* renders per kind */
	AniModeDirect out_kind[SMODE_VIEW_COUNT];
	bool tx_null_kind[SMODE_VIEW_COUNT];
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
	if (kind >= 0 && kind < SMODE_VIEW_COUNT) {
		fake.render_kind[kind]++;
		fake.out_kind[kind] = *out;
		fake.tx_null_kind[kind] = tx == NULL;
	}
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

/* Open a session with layout at scale, register the fake ops and drain
 * the first report; the counters start from zero. */
static bool begin_layout_with_fake_ops(int layout, int scale)
{
	const AniModeViewService* svc;

	set_global_int("start_layout", layout);
	set_global_int("start_scale", scale);
	body_begin = smode_begin(act);
	if (body_begin < Success || smode_layout() != layout) {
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

/* Open a texture session at scale with the fake ops. */
static bool begin_with_fake_ops(int scale)
{
	return begin_layout_with_fake_ops(SMODE_LAYOUT_TEXTURE, scale) && texview() != NULL;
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
	svc_seen.ok[2] = svc != NULL && svc->abi_version == 2;
	svc_seen.ok[3] = ani_poco_find_service(SMODE_VIEW_SERVICE_NAME, 1) == NULL &&
					 ani_poco_find_service(SMODE_VIEW_SERVICE_NAME, 3) == NULL;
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

/*----------------------------------------------------------------------------
 * The proxy view and the split layout, through the fake ops
 *--------------------------------------------------------------------------*/

static Wndo* proxyview(void)
{
	return smode_view_wndo(SMODE_VIEW_PROXY);
}

/* The presented colour of screen point x, y. */
static uint32_t screen_rgb(const GoldenFrame* f, int x, int y)
{
	size_t i = (size_t)y * (size_t)f->width + (size_t)x;

	return ((uint32_t)f->rgb[3 * i] << 16) | ((uint32_t)f->rgb[3 * i + 1] << 8) | f->rgb[3 * i + 2];
}

/* A screen point inside w where w is the top window, searched from its
 * centre outwards along the middle row, then the rows above and below. */
static bool point_on(Wndo* w, int* x, int* y)
{
	int dy, dx, sx, sy;

	for (dy = 0; dy < w->height / 2; dy += 4) {
		for (dx = 0; dx < w->width / 2; dx += 4) {
			int s;

			for (s = 0; s < 4; s++) {
				sx = w->behind.x + w->width / 2 + ((s & 1) ? -dx : dx);
				sy = w->behind.y + w->height / 2 + ((s & 2) ? -dy : dy);
				if (wndo_at(sx, sy) == w) {
					*x = sx;
					*y = sy;
					return true;
				}
			}
		}
	}
	return false;
}

static struct {
	bool ok[24];
	int n[16];
	uint32_t px[8];
	Rectangle r[4];
	int mismatches, visible;
} px_seen;

static void body_split_layout(PocoActivation* activation)
{
	Wndo* t;
	Wndo* p;
	uint32_t* direct;
	UBYTE* ref;
	GoldenFrame f;
	int sw = vb.screen->wndo.width, sh = vb.screen->wndo.height;
	int y, bad = 0;

	(void)activation;
	if (!begin_layout_with_fake_ops(SMODE_LAYOUT_SPLIT, 2)) {
		return;
	}
	t = texview();
	p = proxyview();
	px_seen.ok[0] = t != NULL && p != NULL;
	if (!px_seen.ok[0]) {
		return;
	}
	smode_view_rect(SMODE_VIEW_TEXTURE, &px_seen.r[0]);
	smode_view_rect(SMODE_VIEW_PROXY, &px_seen.r[1]);
	px_seen.n[0] = sw;
	px_seen.n[1] = sh;
	/* the texture view is the zoom's window, the pen tool's target */
	px_seen.ok[1] = zoom_view_attached() && vl.zoomwndo == t;
	px_seen.ok[2] = smode_view_at(sw / 2 - 1, sh / 2) == SMODE_VIEW_TEXTURE &&
					smode_view_at(sw / 2, sh / 2) == SMODE_VIEW_PROXY;
	/* both views just above the pencel, below the menus */
	px_seen.ok[3] = wndo_rank(p) > wndo_rank(panel_wndo()) && wndo_rank(t) > wndo_rank(panel_wndo()) &&
					wndo_rank(p) < wndo_rank(PENWNDO) && wndo_rank(t) < wndo_rank(PENWNDO);
	/* ModeRedraw on the proxy view renders it, synchronously */
	smode_redraw(SMODE_VIEW_PROXY);
	px_seen.n[2] = fake.render_kind[SMODE_VIEW_PROXY];
	px_seen.n[3] = fake.render_kind[SMODE_VIEW_TEXTURE];
	if (smode_view_buffers(SMODE_VIEW_PROXY, &direct, &ref) < Success) {
		return;
	}
	for (y = 0; y < p->height; y++) {
		const uint32_t* row = direct + (size_t)y * p->width;

		if (row[0] != SMODE_DIVIDER_RGB || row[1] != SMODE_DIVIDER_RGB || row[2] != FAKE_RGB ||
			row[p->width - 1] != FAKE_RGB) {
			bad++;
		}
	}
	px_seen.n[4] = bad;
	/* what is presented: the divider where the proxy window is on top */
	memset(&f, 0, sizeof(f));
	if (golden_capture_screen(&f) == 0) {
		int x, sy;

		px_seen.ok[4] = point_on(p, &x, &sy);
		if (px_seen.ok[4]) {
			px_seen.px[0] = screen_rgb(&f, p->behind.x, sy);
			px_seen.px[1] = screen_rgb(&f, p->behind.x + 1, sy);
			px_seen.px[2] = screen_rgb(&f, p->behind.x + 2, sy);
		}
		golden_frame_free(&f);
	}
	/* back to the texture layout: one view over the screen again */
	px_seen.ok[5] = smode_set_layout(SMODE_LAYOUT_TEXTURE) >= Success && proxyview() == NULL &&
					texview() != NULL && texview()->width == sw;
	/* and to the proxy layout: one proxy view over the screen, no divider */
	px_seen.ok[6] = smode_set_layout(SMODE_LAYOUT_PROXY) >= Success && texview() == NULL &&
					proxyview() != NULL;
	smode_view_rect(SMODE_VIEW_PROXY, &px_seen.r[2]);
	if (px_seen.ok[6] && smode_view_buffers(SMODE_VIEW_PROXY, &direct, &ref) >= Success) {
		px_seen.px[3] = direct[0];
	}
}

MU_TEST(split_layout_puts_texture_left_proxy_right_with_divider_columns)
{
	int sw, sh;

	mu_check(begin());
	memset(&px_seen, 0, sizeof(px_seen));
	fake_reset();
	run_view_script(body_split_layout);
	mu_assert_int_eq(Success, body_begin);
	mu_check(px_seen.ok[0]);
	sw = px_seen.n[0];
	sh = px_seen.n[1];
	/* split_x defaults to the screen's centre */
	mu_assert_int_eq(0, px_seen.r[0].x);
	mu_assert_int_eq(0, px_seen.r[0].y);
	mu_assert_int_eq(sw / 2, px_seen.r[0].width);
	mu_assert_int_eq(sh, px_seen.r[0].height);
	mu_assert_int_eq(sw / 2, px_seen.r[1].x);
	mu_assert_int_eq(0, px_seen.r[1].y);
	mu_assert_int_eq(sw - sw / 2, px_seen.r[1].width);
	mu_assert_int_eq(sh, px_seen.r[1].height);
	mu_check(px_seen.ok[1]);
	mu_check(px_seen.ok[2]);
	mu_check(px_seen.ok[3]);
	mu_assert_int_eq(1, px_seen.n[2]);
	mu_assert_int_eq(0, px_seen.n[3]);
	/* two columns of (16, 16, 16) at the proxy view's left edge, every row */
	mu_assert_int_eq(0, px_seen.n[4]);
	mu_check(px_seen.ok[4]);
	mu_check(px_seen.px[0] == SMODE_DIVIDER_RGB);
	mu_check(px_seen.px[1] == SMODE_DIVIDER_RGB);
	mu_check(px_seen.px[2] == FAKE_RGB);
	mu_check(px_seen.ok[5]);
	mu_check(px_seen.ok[6]);
	mu_assert_int_eq(0, px_seen.r[2].x);
	mu_assert_int_eq(sw, px_seen.r[2].width);
	mu_assert_int_eq(sh, px_seen.r[2].height);
	mu_check(px_seen.px[3] == FAKE_RGB);
}

static void body_render_rect(PocoActivation* activation)
{
	const AniModeViewService* svc;
	uint32_t* direct;
	UBYTE* ref;
	Rectangle r;
	Wndo* p;

	(void)activation;
	if (!begin_layout_with_fake_ops(SMODE_LAYOUT_SPLIT, 2) || (p = proxyview()) == NULL ||
		smode_view_buffers(SMODE_VIEW_PROXY, &direct, &ref) < Success) {
		return;
	}
	svc = view_service();
	smode_redraw(SMODE_VIEW_PROXY);
	/* the module draws right of the divider: two columns in, two narrower */
	px_seen.ok[0] = fake.render_kind[SMODE_VIEW_PROXY] == 1 && fake.kind == SMODE_VIEW_PROXY &&
					fake.view == SMODE_VIEW_PROXY && fake.tx_null_kind[SMODE_VIEW_PROXY];
	px_seen.ok[1] = fake.out_kind[SMODE_VIEW_PROXY].pixels == direct + 2;
	px_seen.n[0] = fake.out_kind[SMODE_VIEW_PROXY].width;
	px_seen.n[1] = fake.out_kind[SMODE_VIEW_PROXY].height;
	px_seen.n[2] = fake.out_kind[SMODE_VIEW_PROXY].pitch;
	px_seen.n[3] = p->width;
	px_seen.n[4] = p->height;
	/* and the service gives the module that rectangle (ObjFrame's aspect) */
	memset(&r, 0, sizeof(r));
	svc->get_view_rect(SMODE_VIEW_PROXY, &r);
	px_seen.r[0] = r;
	px_seen.n[5] = p->behind.x;
	/* ModeGetViewRect is still the window */
	smode_view_rect(SMODE_VIEW_PROXY, &px_seen.r[1]);
	/* the texture view's rectangle is its window */
	svc->get_view_rect(SMODE_VIEW_TEXTURE, &px_seen.r[2]);
	px_seen.n[6] = texview()->width;
	/* in the proxy layout there is no divider: all of the view */
	fake_reset();
	if (smode_set_layout(SMODE_LAYOUT_PROXY) < Success || (p = proxyview()) == NULL ||
		smode_view_buffers(SMODE_VIEW_PROXY, &direct, &ref) < Success) {
		return;
	}
	px_seen.ok[2] = fake.render_kind[SMODE_VIEW_PROXY] == 1 &&
					fake.out_kind[SMODE_VIEW_PROXY].pixels == direct &&
					fake.out_kind[SMODE_VIEW_PROXY].width == p->width;
	svc->get_view_rect(SMODE_VIEW_PROXY, &px_seen.r[3]);
	px_seen.n[7] = p->width;
}

MU_TEST(module_render_rect_excludes_the_divider)
{
	mu_check(begin());
	memset(&px_seen, 0, sizeof(px_seen));
	fake_reset();
	run_view_script(body_render_rect);
	mu_assert_int_eq(Success, body_begin);
	mu_check(px_seen.ok[0]);
	mu_check(px_seen.ok[1]);
	mu_assert_int_eq(px_seen.n[3] - 2, px_seen.n[0]);
	mu_assert_int_eq(px_seen.n[4], px_seen.n[1]);
	mu_assert_int_eq(px_seen.n[3], px_seen.n[2]);
	mu_assert_int_eq(px_seen.n[5] + 2, px_seen.r[0].x);
	mu_assert_int_eq(0, px_seen.r[0].y);
	mu_assert_int_eq(px_seen.n[3] - 2, px_seen.r[0].width);
	mu_assert_int_eq(px_seen.n[4], px_seen.r[0].height);
	mu_assert_int_eq(px_seen.n[5], px_seen.r[1].x);
	mu_assert_int_eq(px_seen.n[3], px_seen.r[1].width);
	mu_assert_int_eq(px_seen.n[6], px_seen.r[2].width);
	mu_check(px_seen.ok[2]);
	mu_assert_int_eq(0, px_seen.r[3].x);
	mu_assert_int_eq(px_seen.n[7], px_seen.r[3].width);
}

static void body_idle_proxy(PocoActivation* activation)
{
	uint32_t* direct;
	UBYTE* ref;
	UBYTE* idx;
	UBYTE* cls;
	UBYTE* vis;
	GoldenFrame f;
	Wndo* p;
	int x, y;

	(void)activation;
	if (!begin_layout_with_fake_ops(SMODE_LAYOUT_PROXY, 2) || (p = proxyview()) == NULL ||
		smode_view_buffers(SMODE_VIEW_PROXY, &direct, &ref) < Success) {
		return;
	}
	smode_redraw(SMODE_VIEW_PROXY);
	idx = malloc((size_t)p->width);
	cls = malloc((size_t)p->width);
	vis = malloc((size_t)p->width);
	if (idx == NULL || cls == NULL || vis == NULL) {
		free(idx);
		free(cls);
		free(vis);
		return;
	}
	memset(&f, 0, sizeof(f));
	px_seen.ok[0] = golden_capture_screen(&f) == 0;
	px_seen.ok[1] = true;
	for (y = 0; y < p->height; y++) {
		pj_get_hseg(p, idx, 0, (Coor)y, p->width);
		wndo_get_class_hseg(p, cls, 0, (Coor)y, p->width);
		wndo_visible_row(p, (Coor)y, vis);
		for (x = 0; x < p->width; x++) {
			/* the index plane and ref hold one fill, picture class */
			if (idx[x] != ref[0] || ref[(size_t)y * p->width + x] != ref[0] ||
				cls[x] != PJ_CLASS_PIC) {
				px_seen.ok[1] = false;
			}
			if (px_seen.ok[0] && vis[x]) {
				px_seen.visible++;
				if (screen_rgb(&f, p->behind.x + x, p->behind.y + y) !=
					direct[(size_t)y * p->width + x]) {
					px_seen.mismatches++;
				}
			}
		}
	}
	if (px_seen.ok[0]) {
		golden_frame_free(&f);
	}
	free(idx);
	free(cls);
	free(vis);
	px_seen.n[0] = p->width * p->height;
}

MU_TEST(idle_proxy_view_presents_only_direct)
{
	mu_check(begin());
	memset(&px_seen, 0, sizeof(px_seen));
	fake_reset();
	run_view_script(body_idle_proxy);
	mu_assert_int_eq(Success, body_begin);
	mu_check(px_seen.ok[0]);
	mu_check(px_seen.ok[1]);
	/* most of the view is on top (the menus float over the rest) */
	mu_check(px_seen.visible > px_seen.n[0] / 2);
	mu_assert_int_eq(0, px_seen.mismatches);
}

static void body_proxy_click(PocoActivation* activation)
{
	Wndo* p;
	int x, y;

	(void)activation;
	set_global_int("start_layout", SMODE_LAYOUT_SPLIT);
	set_global_int("start_scale", 2);
	body_begin = smode_begin(act);
	if (body_begin < Success || (p = proxyview()) == NULL || !point_on(p, &x, &y)) {
		return;
	}
	in.view = p;
	in.vx = x - p->behind.x;
	in.vy = y - p->behind.y;
	/* a plain pen-down: no Alt, paint on for the texture view */
	add_click(x, y, SDL_KMOD_NONE);
	run_loop(x, y);
}

MU_TEST(pen_down_in_proxy_view_reaches_mode_click)
{
	mu_check(begin());
	memset(&in, 0, sizeof(in));
	use_probe_tool();
	run_view_script(body_proxy_click);
	mu_assert_int_eq(Success, body_begin);
	mu_check(in.view != NULL);
	mu_assert_int_eq(0, tool.calls); /* no painting in the proxy view yet */
	mu_assert_int_eq(1, in.clicks);
	mu_assert_int_eq(SMODE_VIEW_PROXY, in.cview);
	mu_assert_int_eq(in.vx, in.cx); /* relative to the proxy view's window */
	mu_assert_int_eq(in.vy, in.cy);
	mu_assert_int_eq(SMODE_BUTTON_PEN, in.cbuttons);
	mu_assert_int_eq(0, in.cmods);
}

/*----------------------------------------------------------------------------
 * The brush ring over the proxy view (design 7.2a), on fake ops whose
 * footprint is the brush stamp left of a model edge in the picture
 *--------------------------------------------------------------------------*/

static struct {
	int calls;
	int view, x, y, bw, bh, cx, cy, set;
	int edge; /* picture x from which there is no model */
} fring;

static int fake_footprint(void* ud, int view, int x, int y, const UBYTE* brush, int bw, int bh,
						  int cx, int cy, Short_xy* out, int capacity)
{
	int bx, by, n = 0;

	(void)ud;
	fring.calls++;
	fring.view = view;
	fring.x = x;
	fring.y = y;
	fring.bw = bw;
	fring.bh = bh;
	fring.cx = cx;
	fring.cy = cy;
	fring.set = 0;
	for (by = 0; by < bh; by++) {
		for (bx = 0; bx < bw; bx++) {
			if (brush[by * bw + bx] == 0) {
				continue;
			}
			fring.set++;
			if (x - cx + bx < fring.edge && n < capacity) {
				out[n].x = (SHORT)(x - cx + bx);
				out[n].y = (SHORT)(y - cy + by);
				n++;
			}
		}
	}
	return n;
}

static const AniModeViewOps fake_ring_ops = {
	fake_render, NULL, NULL, NULL, NULL, fake_footprint, fake_texture_changed, fake_frame_changed,
};

/* "Texel-Size Brush": the screen pixels per texel the fake module answers
 * everywhere (0: the option is off). */
static double fring_ppt;
static int fring_ppt_calls;

static double fake_ppt(void* ud, int view, int x, int y)
{
	(void)ud;
	(void)view;
	(void)x;
	(void)y;
	fring_ppt_calls++;
	return fring_ppt;
}

static const AniModeViewOps fake_ring_ppt_ops = {
	fake_render,        NULL,     NULL, NULL, NULL, fake_footprint, fake_texture_changed,
	fake_frame_changed, fake_ppt,
};

/* The ops ring_session registers. */
static const AniModeViewOps* ring_ops = &fake_ring_ops;

static struct {
	SHORT use_brush, type, circle, square;
	bool saved;
} brush_saved;

static void save_brush(void)
{
	brush_saved.use_brush = vs.use_brush;
	brush_saved.type = vs.pen_brush_type;
	brush_saved.circle = vs.circle_brush_size;
	brush_saved.square = vs.square_brush_size;
	brush_saved.saved = true;
	vs.use_brush = 1;
	vs.circle_brush_size = 4; /* 5 x 5 */
	set_brush_type(CIRCLE_BRUSH);
}

static void restore_brush(void)
{
	if (!brush_saved.saved) {
		return;
	}
	vs.use_brush = brush_saved.use_brush;
	vs.circle_brush_size = brush_saved.circle;
	vs.square_brush_size = brush_saved.square;
	set_brush_type(brush_saved.type);
	brush_saved.saved = false;
}

/* The ring session: SPLIT with the fake ring ops and paint on for the
 * proxy view; on_x, on_y a screen point on the model, off_x off it, both
 * where the proxy view is the top window; the model's edge 2 pixels right
 * of the on point. */
static struct {
	Wndo* p;  /* only while the session is open */
	int bx, by; /* its window's screen position */
	int on_x, on_y, off_x;
	int n[24];
	bool ok[16];
	int ring[8][2]; /* the first points of the ring at probe_ring_on */
	unsigned long sum[3][4]; /* direct, ref, index plane, class plane */
	int snaps;
	int probes;
} rs;

static bool ring_session(void)
{
	const AniModeViewService* svc;
	Wndo* p;
	int x, y;

	set_global_int("start_layout", SMODE_LAYOUT_SPLIT);
	set_global_int("start_scale", 2);
	body_begin = smode_begin(act);
	if (body_begin < Success || (p = proxyview()) == NULL || (svc = view_service()) == NULL ||
		svc->set_ops(ring_ops, &fake_ud) < Success || !point_on(p, &x, &y) ||
		wndo_at(x + 30, y) != p) {
		return false;
	}
	smode_drain();
	smode_set_paint(SMODE_VIEW_PROXY, true);
	rs.p = p;
	rs.bx = p->behind.x;
	rs.by = p->behind.y;
	rs.on_x = x;
	rs.on_y = y;
	rs.off_x = x + 30;
	fring.edge = x - p->behind.x - SMODE_DIVIDER_COLS + 2;
	fring.calls = 0;
	return true;
}

static unsigned long sum_bytes(const UBYTE* b, size_t n)
{
	unsigned long s = 0;
	size_t i;

	for (i = 0; i < n; i++) {
		s = s * 31u + b[i];
	}
	return s;
}

/* Checksums of what the ring must not write: direct, ref, and the
 * window's index and class planes. */
static void probe_ring_snapshot(void)
{
	uint32_t* direct;
	UBYTE* ref;
	UBYTE* row;
	Wndo* p = rs.p;
	unsigned long si = 0, sc = 0;
	int y, k = rs.snaps < 3 ? rs.snaps : 2;

	if (smode_view_buffers(SMODE_VIEW_PROXY, &direct, &ref) < Success ||
		(row = malloc((size_t)p->width)) == NULL) {
		return;
	}
	for (y = 0; y < p->height; y++) {
		pj_get_hseg(p, row, 0, (Coor)y, p->width);
		si = si * 7u + sum_bytes(row, (size_t)p->width);
		wndo_get_class_hseg(p, row, 0, (Coor)y, p->width);
		sc = sc * 7u + sum_bytes(row, (size_t)p->width);
	}
	free(row);
	rs.sum[k][0] = sum_bytes((const UBYTE*)direct, (size_t)p->width * p->height * 4);
	rs.sum[k][1] = sum_bytes(ref, (size_t)p->width * p->height);
	rs.sum[k][2] = si;
	rs.sum[k][3] = sc;
	rs.snaps++;
}

static void probe_ring_off_start(void)
{
	rs.n[0] = smode_view_ring(NULL, 0);
	probe_ring_snapshot();
}

/* Over the model: the ring, no sprite, and the screen shows it. */
static void probe_ring_on(void)
{
	int xy[2 * 64];
	uint32_t* direct;
	UBYTE* ref;
	GoldenFrame f;
	int n, i, shown = 0, wrong = 0;
	Wndo* p = rs.p;

	n = smode_view_ring(xy, 64);
	rs.n[1] = n;
	rs.ok[0] = !pj_present_cursor_sprite_visible();
	rs.n[2] = fring.x;
	rs.n[3] = fring.y;
	rs.n[4] = fring.view;
	for (i = 0; i < n && i < 8; i++) {
		rs.ring[i][0] = xy[2 * i];
		rs.ring[i][1] = xy[2 * i + 1];
	}
	probe_ring_snapshot();
	memset(&f, 0, sizeof(f));
	if (smode_view_buffers(SMODE_VIEW_PROXY, &direct, &ref) >= Success &&
		golden_capture_screen(&f) == 0) {
		for (i = 0; i < n && i < 64; i++) {
			int vx = xy[2 * i], vy = xy[2 * i + 1];

			if (!wndo_dot_visible(p, (Coor)vx, (Coor)vy)) {
				continue;
			}
			shown++;
			wrong += screen_rgb(&f, p->behind.x + vx, p->behind.y + vy) !=
					 pj_present_ring_contrast(direct[(size_t)vy * p->width + vx]);
		}
		golden_frame_free(&f);
	}
	rs.n[5] = shown;
	rs.n[6] = wrong;
}

/* Off the model: no ring, and the sprite is the screen's cursor. */
static void probe_ring_off(void)
{
	rs.n[7] = smode_view_ring(NULL, 0);
	rs.ok[1] = pj_present_cursor_sprite_visible() != 0;
	probe_ring_snapshot();
}

static void body_ring_track(PocoActivation* activation)
{
	int i;

	(void)activation;
	if (!ring_session()) {
		return;
	}
	add_step(rs.off_x, rs.on_y, 0, 0, SDL_KMOD_NONE, NULL);
	add_step(rs.off_x, rs.on_y, 0, 0, SDL_KMOD_NONE, probe_ring_off_start);
	add_step(rs.on_x, rs.on_y, 0, 0, SDL_KMOD_NONE, NULL);
	add_step(rs.on_x, rs.on_y, 0, 0, SDL_KMOD_NONE, probe_ring_on);
	add_step(rs.off_x, rs.on_y, 0, 0, SDL_KMOD_NONE, NULL);
	for (i = 0; i < 3; i++) {
		add_step(rs.off_x, rs.on_y, 0, 0, SDL_KMOD_NONE, NULL);
	}
	add_step(rs.off_x, rs.on_y, 0, 0, SDL_KMOD_NONE, probe_ring_off);
	run_loop(rs.off_x, rs.on_y);
}

static void run_ring_track(void)
{
	mu_check(begin());
	memset(&rs, 0, sizeof(rs));
	memset(&fring, 0, sizeof(fring));
	save_brush();
	run_view_script(body_ring_track);
	restore_brush();
	mu_assert_int_eq(Success, body_begin);
	mu_check(rs.p != NULL);
}

MU_TEST(ring_is_empty_off_the_model_and_cursor_sprite_shows)
{
	run_ring_track();
	mu_assert_int_eq(0, rs.n[0]);
	mu_assert_int_eq(0, rs.n[7]);
	mu_check(rs.ok[1]);
	/* the footprint was asked for there too, and came back empty */
	mu_check(fring.calls >= 2);
}

MU_TEST(ring_hides_the_cursor_sprite_where_it_is_drawn)
{
	int i, near = 0;

	run_ring_track();
	/* a 5 x 5 round brush, 2 pixels short of the edge: 3 columns of it */
	mu_check(rs.n[1] > 0);
	mu_check(rs.ok[0]);
	/* asked at the cursor, in the module's picture (right of the divider) */
	mu_assert_int_eq(SMODE_VIEW_PROXY, rs.n[4]);
	mu_assert_int_eq(rs.on_x - rs.bx - SMODE_DIVIDER_COLS, rs.n[2]);
	mu_assert_int_eq(rs.on_y - rs.by, rs.n[3]);
	/* and drawn round the cursor, in window coordinates */
	for (i = 0; i < rs.n[1] && i < 8; i++) {
		int dx = rs.ring[i][0] - (rs.on_x - rs.bx);
		int dy = rs.ring[i][1] - (rs.on_y - rs.by);

		near += dx >= -2 && dx <= 1 && dy >= -2 && dy <= 2;
	}
	mu_assert_int_eq(rs.n[1] < 8 ? rs.n[1] : 8, near);
}

MU_TEST(ring_pixels_are_composited_over_direct_and_write_no_plane)
{
	int k, j;

	run_ring_track();
	mu_check(rs.n[1] > 0);
	mu_check(rs.n[5] > 0);
	mu_assert_int_eq(0, rs.n[6]);
	mu_assert_int_eq(3, rs.snaps);
	/* before, with and after the ring: direct, ref and both planes alike */
	for (k = 1; k < 3; k++) {
		for (j = 0; j < 4; j++) {
			mu_check(rs.sum[k][j] == rs.sum[0][j]);
		}
	}
}

/* The brush changes under a still cursor: the ring follows. */
static void probe_brush_a(void)
{
	rs.n[0] = fring.bw;
	rs.n[1] = fring.set;
	rs.n[2] = smode_view_ring(NULL, 0);
	rs.n[3] = fring.calls;
	vs.circle_brush_size = 8; /* 9 x 9 */
	set_brush_type(CIRCLE_BRUSH);
}

static void probe_brush_b(void)
{
	rs.n[4] = fring.bw;
	rs.n[5] = fring.set;
	rs.n[6] = smode_view_ring(NULL, 0);
	rs.n[7] = fring.calls;
	vs.square_brush_size = 8;
	set_brush_type(SQUARE_BRUSH);
}

static void probe_brush_c(void)
{
	rs.n[8] = fring.bw;
	rs.n[9] = fring.set;
	rs.n[10] = smode_view_ring(NULL, 0);
	vs.use_brush = 0;
}

static void probe_brush_d(void)
{
	rs.n[11] = fring.bw;
	rs.n[12] = fring.bh;
	rs.n[13] = smode_view_ring(NULL, 0);
	rs.n[14] = fring.calls;
}

static void add_idle_steps(int x, int y, int n, void (*probe)(void))
{
	int i;

	for (i = 0; i < n; i++) {
		add_step(x, y, 0, 0, SDL_KMOD_NONE, i == n - 1 ? probe : NULL);
	}
}

static void body_ring_brush(PocoActivation* activation)
{
	(void)activation;
	if (!ring_session()) {
		return;
	}
	add_step(rs.on_x, rs.on_y, 0, 0, SDL_KMOD_NONE, NULL);
	add_idle_steps(rs.on_x, rs.on_y, 4, probe_brush_a);
	add_idle_steps(rs.on_x, rs.on_y, 8, probe_brush_b);
	add_idle_steps(rs.on_x, rs.on_y, 8, probe_brush_c);
	add_idle_steps(rs.on_x, rs.on_y, 8, probe_brush_d);
	add_idle_steps(rs.on_x, rs.on_y, 8, NULL);
	run_loop(rs.off_x, rs.on_y);
}

MU_TEST(ring_follows_brush_size_and_shape_changes)
{
	mu_check(begin());
	memset(&rs, 0, sizeof(rs));
	memset(&fring, 0, sizeof(fring));
	save_brush();
	run_view_script(body_ring_brush);
	restore_brush();
	mu_assert_int_eq(Success, body_begin);
	/* 5 x 5 circle */
	mu_assert_int_eq(5, rs.n[0]);
	mu_check(rs.n[2] > 0);
	/* 9 x 9 circle, without the cursor moving: asked again, a bigger ring */
	mu_assert_int_eq(9, rs.n[4]);
	mu_check(rs.n[7] > rs.n[3]);
	mu_check(rs.n[5] > rs.n[1]);
	mu_check(rs.n[6] > rs.n[2]);
	/* 9 x 9 square: more pixels than the circle */
	mu_assert_int_eq(9, rs.n[8]);
	mu_assert_int_eq(81, rs.n[9]);
	mu_check(rs.n[10] > rs.n[6]);
	/* brush off: one pixel */
	mu_assert_int_eq(1, rs.n[11]);
	mu_assert_int_eq(1, rs.n[12]);
	mu_assert_int_eq(1, rs.n[13]);
	/* and no asking while nothing changes */
	mu_check(rs.n[14] <= rs.n[7] + 3);
}

/* "Texel-Size Brush" (design 7.2, 7.2a): where the module reports p
 * screen pixels per texel, the ring is the footprint of the brush a stroke
 * begun there would use, size round((size + 1) p) - 1 clamped to 0 .. 31,
 * and the user's brush is left as it was. */

/* The width of the current brush type at size. */
static int brush_width_at(int size)
{
	int old = get_brush_size(), w;

	set_brush_size(size);
	w = vl.brush != NULL ? vl.brush->width : -1;
	set_brush_size(old);
	return w;
}

static void probe_ppt_step(int k, double next_ppt)
{
	rs.n[k] = fring.bw;
	rs.n[k + 1] = get_brush_size();
	rs.n[k + 2] = vl.brush != NULL ? vl.brush->width : -1;
	rs.n[k + 3] = smode_view_ring(NULL, 0);
	fring_ppt = next_ppt;
}

static void probe_ppt_a(void)
{
	rs.ring[0][0] = brush_width_at(4);
	rs.ring[1][0] = brush_width_at(9);
	rs.ring[2][0] = brush_width_at(2);
	rs.ring[3][0] = brush_width_at(SMODE_BRUSH_SIZE_MAX);
	probe_ppt_step(0, 2.0); /* off: the user's brush */
}

static void probe_ppt_b(void)
{
	probe_ppt_step(4, 0.5); /* 2: (4 + 1) x 2 - 1 = 9 */
}

static void probe_ppt_c(void)
{
	probe_ppt_step(8, 100.0); /* 0.5: round(2.5) - 1 = 2 */
}

static void probe_ppt_d(void)
{
	probe_ppt_step(12, 2.0); /* 100: clamped to 31 */
	vs.use_brush = 0;
}

static void probe_ppt_e(void)
{
	probe_ppt_step(16, 0.0); /* the brush off: one pixel */
	vs.use_brush = 1;
	rs.ok[0] = fring_ppt_calls > 0;
}

static void body_ring_ppt(PocoActivation* activation)
{
	(void)activation;
	if (!ring_session()) {
		return;
	}
	add_step(rs.on_x, rs.on_y, 0, 0, SDL_KMOD_NONE, NULL);
	add_idle_steps(rs.on_x, rs.on_y, 4, probe_ppt_a);
	add_idle_steps(rs.on_x, rs.on_y, 4, probe_ppt_b);
	add_idle_steps(rs.on_x, rs.on_y, 4, probe_ppt_c);
	add_idle_steps(rs.on_x, rs.on_y, 4, probe_ppt_d);
	add_idle_steps(rs.on_x, rs.on_y, 4, probe_ppt_e);
	run_loop(rs.off_x, rs.on_y);
}

MU_TEST(ring_scales_with_texel_size_brush)
{
	int k;

	mu_check(begin());
	memset(&rs, 0, sizeof(rs));
	memset(&fring, 0, sizeof(fring));
	fring_ppt = 0.0;
	fring_ppt_calls = 0;
	save_brush();
	ring_ops = &fake_ring_ppt_ops;
	run_view_script(body_ring_ppt);
	ring_ops = &fake_ring_ops;
	restore_brush();
	mu_assert_int_eq(Success, body_begin);
	mu_check(rs.ok[0]);
	/* asked of the 5 x 5 brush, 9 x 9 at 2 pixels a texel, 3 x 3 at 0.5,
	 * the largest at 100, one pixel with the brush off */
	mu_assert_int_eq(rs.ring[0][0], rs.n[0]);
	mu_assert_int_eq(rs.ring[1][0], rs.n[4]);
	mu_assert_int_eq(rs.ring[2][0], rs.n[8]);
	mu_assert_int_eq(rs.ring[3][0], rs.n[12]);
	mu_assert_int_eq(1, rs.n[16]);
	mu_check(rs.n[0] < rs.n[4] && rs.n[8] < rs.n[0] && rs.n[4] < rs.n[12]);
	/* a ring each time, bigger with the brush */
	mu_check(rs.n[3] > 0 && rs.n[7] > 0 && rs.n[11] > 0 && rs.n[15] > 0 && rs.n[19] > 0);
	/* the user's brush stays size 4, 5 across, throughout */
	for (k = 0; k < 20; k += 4) {
		mu_assert_int_eq(4, rs.n[k + 1]);
		mu_assert_int_eq(rs.ring[0][0], rs.n[k + 2]);
	}
}

/* A pen-down over the ring: gone for the drag (the script's mode_click
 * has the pen) and while a tool runs; back once the button is up. */
static void probe_nav_before(void)
{
	rs.n[0] = smode_view_ring(NULL, 0);
}

static void probe_nav_drag(void)
{
	rs.n[1] = smode_view_ring(NULL, 0);
	rs.n[2] = global_int("clicks");
}

static void probe_nav_after(void)
{
	rs.n[3] = smode_view_ring(NULL, 0);
	/* a tool running elsewhere: no ring either */
	smode_set_in_tool(true);
	smode_views_track_ring();
	rs.n[4] = smode_view_ring(NULL, 0);
	smode_set_in_tool(false);
	smode_views_track_ring();
	rs.n[5] = smode_view_ring(NULL, 0);
	/* nor with paint off for the proxy view */
	smode_set_paint(SMODE_VIEW_PROXY, false);
	smode_views_track_ring();
	rs.n[6] = smode_view_ring(NULL, 0);
	rs.ok[0] = pj_present_cursor_sprite_visible() != 0;
	smode_set_paint(SMODE_VIEW_PROXY, true);
	smode_views_track_ring();
	/* a drain that re-renders both views does not ask for the footprint:
	 * the ring is the presentation's, taken at the next track */
	rs.n[7] = fring.calls;
	smode_invalidate(SMODE_DIRTY_FRAME);
	smode_drain();
	rs.n[8] = fring.calls;
	smode_views_track_ring();
	rs.n[9] = fring.calls;
}

static void body_ring_nav(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (!ring_session()) {
		return;
	}
	x = rs.on_x;
	y = rs.on_y;
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
	add_idle_steps(x, y, 3, probe_nav_before);
	/* down, a drag with the button held, up */
	add_step(x, y, MBPEN, 0, SDL_KMOD_NONE, NULL);
	add_step(x - 1, y, MBPEN, 0, SDL_KMOD_NONE, NULL);
	add_step(x - 2, y, MBPEN, 0, SDL_KMOD_NONE, NULL);
	add_step(x - 3, y, MBPEN, 0, SDL_KMOD_NONE, probe_nav_drag);
	add_step(x - 3, y, 0, 0, SDL_KMOD_NONE, NULL);
	add_step(x - 2, y, 0, 0, SDL_KMOD_NONE, NULL);
	add_idle_steps(x - 2, y, 4, probe_nav_after);
	run_loop(x, y);
}

MU_TEST(ring_is_hidden_during_a_navigation_drag)
{
	mu_check(begin());
	memset(&rs, 0, sizeof(rs));
	memset(&fring, 0, sizeof(fring));
	save_brush();
	run_view_script(body_ring_nav);
	restore_brush();
	mu_assert_int_eq(Success, body_begin);
	mu_check(rs.n[0] > 0);
	mu_assert_int_eq(1, rs.n[2]); /* the pen-down went to mode_click */
	mu_assert_int_eq(0, rs.n[1]);
	mu_check(rs.n[3] > 0);
	mu_assert_int_eq(0, rs.n[4]);
	mu_check(rs.n[5] > 0);
	mu_assert_int_eq(0, rs.n[6]);
	mu_check(rs.ok[0]);
	mu_assert_int_eq(rs.n[7], rs.n[8]);
	mu_assert_int_eq(rs.n[7] + 1, rs.n[9]); /* the new picture: asked again */
}

/* Live refresh: the proxy view follows texels painted in the texture view
 * while the tool is still running, at most every SMODE_LIVE_REFRESH_MS. */
static void body_live_idle(PocoActivation* activation)
{
	long now;
	int i;

	(void)activation;
	if (!begin_layout_with_fake_ops(SMODE_LAYOUT_SPLIT, 2)) {
		return;
	}
	now = pj_clock_1000() + 1000;
	/* nothing changed: no tick renders, however late */
	px_seen.ok[0] = !smode_views_live_refresh(now);
	for (i = 0; i < 8; i++) {
		check_waitasks();
	}
	px_seen.n[0] = fake.render + fake.texture_changed + fake.frame_changed;
	/* nor does a drain with nothing for the views (an ink change) */
	smode_invalidate(SMODE_DIRTY_INK);
	smode_drain();
	px_seen.n[1] = fake.render;
	/* a texel painted: the next tick reports it and renders the proxy only */
	tool_dot(8, 8);
	smode_set_in_tool(true);
	px_seen.ok[1] = smode_views_live_refresh(now);
	px_seen.n[2] = fake.render_kind[SMODE_VIEW_PROXY];
	px_seen.n[3] = fake.render_kind[SMODE_VIEW_TEXTURE];
	px_seen.ok[2] = fake.order_n == 2 && fake.order[0] == 'T' && fake.order[1] == 'R';
	px_seen.r[0] = fake.rect;
	/* another texel within 33 ms: held back; at 33 ms: rendered */
	smode_set_in_tool(false);
	tool_dot(20, 12);
	smode_set_in_tool(true);
	px_seen.ok[3] = !smode_views_live_refresh(now + SMODE_LIVE_REFRESH_MS - 1);
	px_seen.n[4] = fake.render_kind[SMODE_VIEW_PROXY];
	px_seen.ok[4] = smode_views_live_refresh(now + SMODE_LIVE_REFRESH_MS);
	px_seen.n[5] = fake.render_kind[SMODE_VIEW_PROXY];
	px_seen.r[1] = fake.rect;
	/* nothing since: the next tick does nothing */
	px_seen.ok[5] = !smode_views_live_refresh(now + 10 * SMODE_LIVE_REFRESH_MS);
	smode_set_in_tool(false);
	/* the drain after the stroke: no texel is news to the module or the
	 * proxy, so only the texture view (its ref) is re-rendered */
	fake_reset();
	smode_invalidate(SMODE_DIRTY_PIXELS);
	smode_drain();
	px_seen.n[6] = fake.texture_changed;
	px_seen.n[7] = fake.render_kind[SMODE_VIEW_TEXTURE];
	px_seen.n[8] = fake.render_kind[SMODE_VIEW_PROXY];
	/* a frame change re-renders both */
	fake_reset();
	smode_invalidate(SMODE_DIRTY_FRAME);
	smode_drain();
	px_seen.n[9] = fake.render_kind[SMODE_VIEW_TEXTURE];
	px_seen.n[10] = fake.render_kind[SMODE_VIEW_PROXY];
}

MU_TEST(live_refresh_does_not_run_when_nothing_changed)
{
	mu_check(begin());
	memset(&px_seen, 0, sizeof(px_seen));
	fake_reset();
	run_view_script(body_live_idle);
	mu_assert_int_eq(Success, body_begin);
	mu_check(px_seen.ok[0]);
	mu_assert_int_eq(0, px_seen.n[0]);
	mu_assert_int_eq(0, px_seen.n[1]);
	mu_check(px_seen.ok[1]);
	mu_assert_int_eq(1, px_seen.n[2]);
	mu_assert_int_eq(0, px_seen.n[3]);
	mu_check(px_seen.ok[2]);
	mu_assert_int_eq(8, px_seen.r[0].x);
	mu_assert_int_eq(8, px_seen.r[0].y);
	mu_assert_int_eq(1, px_seen.r[0].width);
	mu_check(px_seen.ok[3]);
	mu_assert_int_eq(1, px_seen.n[4]);
	mu_check(px_seen.ok[4]);
	mu_assert_int_eq(2, px_seen.n[5]);
	mu_assert_int_eq(20, px_seen.r[1].x);
	mu_assert_int_eq(12, px_seen.r[1].y);
	mu_check(px_seen.ok[5]);
	mu_assert_int_eq(0, px_seen.n[6]);
	mu_assert_int_eq(1, px_seen.n[7]);
	mu_assert_int_eq(0, px_seen.n[8]);
	mu_assert_int_eq(1, px_seen.n[9]);
	mu_assert_int_eq(1, px_seen.n[10]);
}

/*----------------------------------------------------------------------------
 * objpaint.poe: the real module on the service
 *--------------------------------------------------------------------------*/

#ifdef OBJPAINT_POE

/* Loads the module, asks for the service from mode_enter, as objpaint's
 * script does: initialize runs at load, before any session exists. */
#define OBJPAINT_SCRIPT                                \
	"#pragma poco library \"objpaint.poe\"\n"          \
	"int start_layout, start_scale, version, probe, probe_null;\n" \
	"int attached = -1;\n"                             \
	"void mode_enter(void)\n{\n"                       \
	"\tModeSetLayout(start_layout);\n"                 \
	"\tModeSetTextureZoom(start_scale, 0, 0);\n"       \
	"\tattached = ObjViewAttach();\n"                  \
	"}\n"                                              \
	"void mode_menu(int id)\n{\n}\n"                   \
	"void main(void)\n{\n"                             \
	"\tversion = ObjModuleVersion();\n"                \
	"\tSetPixel(GetPicScreen(), 37, 3, 2);\n"          \
	"\tprobe = ObjProbePixel(GetPicScreen(), 3, 2);\n" \
	"\tprobe_null = ObjProbePixel(NULL, 0, 0);\n"      \
	"\tstart_layout = 1;\n"                            \
	"\tstart_scale = 2;\n"                             \
	"\tEnterMode(\"view\", 0);\n"                      \
	"}\n"

/* Copy the built module beside the fixture script, where the script's
 * #pragma poco library finds it. */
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

static Errcode run_objpaint_script(Session_body body)
{
	char path[1024];
	char mu[1024];
	char poe[1024];

	session_body = body;
	body_begin = Err_uninit;
	smode_set_runner(run_body, NULL);
	snprintf(path, sizeof(path), "%s/objpaint_view.poc", undo_fixture_dir());
	snprintf(mu, sizeof(mu), "%s/objpaint_view.mu", undo_fixture_dir());
	snprintf(poe, sizeof(poe), "%s/objpaint.poe", undo_fixture_dir());
	if (copy_file(OBJPAINT_POE, poe) < 0 || write_file(path, OBJPAINT_SCRIPT) < 0 ||
		write_file(mu, VIEW_MU) < 0) {
		return Err_create;
	}
	return qrun_pocofile(path, false);
}

static struct {
	int version, attached_at_main, attached, probe, probe_null, pencel_dot;
	bool ok[8];
	uint32_t px;
} op_seen;

static void body_objpaint(PocoActivation* activation)
{
	const AniModeViewOps* ops;
	uint32_t* direct;
	UBYTE* ref;
	Wndo* w;

	(void)activation;
	op_seen.version = global_int("version");
	op_seen.attached_at_main = global_int("attached");
	op_seen.probe = global_int("probe");
	op_seen.probe_null = global_int("probe_null");
	op_seen.pencel_dot = (int)pj_get_dot(vb.pencel, 3, 2);
	op_seen.ok[0] = smode_view_ops() == NULL;
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	op_seen.attached = global_int("attached");
	ops = smode_view_ops();
	op_seen.ok[1] = ops != NULL;
	op_seen.ok[2] = ops != NULL && ops->render != NULL && ops->render_index != NULL &&
					ops->stroke_begin != NULL && ops->stroke_bake != NULL &&
					ops->pick_index != NULL && ops->brush_footprint != NULL &&
					ops->texture_changed != NULL && ops->frame_changed != NULL;
	/* the drain after set_ops renders through the module's (stub) render */
	smode_drain();
	if (smode_view_buffers(SMODE_VIEW_TEXTURE, &direct, &ref) >= Success) {
		w = texview();
		op_seen.px = direct[(size_t)(w->height / 2) * w->width + w->width / 2];
	}
	smode_end();
	op_seen.ok[3] = smode_view_ops() == NULL;
}

MU_TEST(objpaint_registers_view_ops_when_the_service_exists)
{
	/* also objpaint_reads_a_pixel_of_a_screen_argument: main probes the
	 * pencel, a Screen the headless runtime cannot give it */
	mu_check(begin());
	memset(&op_seen, 0, sizeof(op_seen));
	run_objpaint_script(body_objpaint);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(12, op_seen.version);
	mu_assert_int_eq(37, op_seen.pencel_dot);
	mu_assert_int_eq(37, op_seen.probe);
	mu_assert_int_eq(-1, op_seen.probe_null);
	mu_assert_int_eq(-1, op_seen.attached_at_main); /* nothing asked before the session */
	mu_check(op_seen.ok[0]);
	mu_assert_int_eq(1, op_seen.attached);
	mu_check(op_seen.ok[1]);
	mu_check(op_seen.ok[2]);
	mu_check(op_seen.px == SMODE_SURROUND_RGB);
	mu_check(op_seen.ok[3]);
	mu_check(view_service() == NULL);
}

#endif /* OBJPAINT_POE */

/*----------------------------------------------------------------------------
 * modedemo in its texture view
 *--------------------------------------------------------------------------*/

/* modedemo.mu's View items, and its keys. */
#define DEMO_TEXTURE_VIEW 201
#define DEMO_NO_VIEW 202
#define DEMO_FIT_KEY 'f'
#define UNDO_KEY '\b'

static int copy_resource(const char* name)
{
	char from[1024];
	char to[1024];
	char buf[4096];
	size_t n;
	FILE* fin;
	FILE* fout;

	snprintf(from, sizeof(from), "%s/%s", MODEDEMO_DIR, name);
	snprintf(to, sizeof(to), "%s/%s", undo_fixture_dir(), name);
	if ((fin = fopen(from, "rb")) == NULL) {
		return -1;
	}
	if ((fout = fopen(to, "wb")) == NULL) {
		fclose(fin);
		return -1;
	}
	while ((n = fread(buf, 1, sizeof(buf), fin)) > 0) {
		fwrite(buf, 1, n, fout);
	}
	fclose(fin);
	fclose(fout);
	return 0;
}

/* The abort key is not polled during the callbacks: an abort poll would
 * take a step meant for the menu loop or for mode_click's own polling. */
static int never_abort(void* data)
{
	(void)data;
	return 0;
}

/* Run modedemo as the Poco menu runs a script; body runs its session. */
static Errcode run_modedemo(Session_body body)
{
	char path[1024];

	if (copy_resource("modedemo.poc") < 0 || copy_resource("modedemo.mu") < 0) {
		return Err_create;
	}
	session_body = body;
	body_begin = Err_uninit;
	smode_set_runner(run_body, NULL);
	smode_set_abort_check(never_abort, NULL);
	snprintf(path, sizeof(path), "%s/modedemo.poc", undo_fixture_dir());
	return qrun_pocofile(path, false);
}

/* Open modedemo's session, pick View > Texture View and show the picture
 * at scale from its top left. */
static Errcode begin_demo_view(int scale)
{
	if ((body_begin = smode_begin(act)) < Success) {
		return body_begin;
	}
	if ((body_begin = smode_dispatch_menu(DEMO_TEXTURE_VIEW)) < Success) {
		return body_begin;
	}
	if (texview() == NULL || smode_layout() != SMODE_LAYOUT_TEXTURE) {
		return body_begin = Err_not_found;
	}
	return body_begin = smode_set_texture_zoom(scale, 0, 0);
}

/* The tools and inks the steps switch to, in order, from probe_pick. */
typedef struct {
	SHORT tool;
	int ink;
	Pixel colour;
} Pick;

static Pick picks[8];
static int pick_count;
static int pick_ix;

static void add_pick(SHORT tool, int ink, Pixel colour)
{
	if (pick_count < (int)Array_els(picks)) {
		picks[pick_count].tool = tool;
		picks[pick_count].ink = ink;
		picks[pick_count].colour = colour;
		++pick_count;
	}
}

/* The cursor drawn on screen is the tool's: it comes off before the
 * tool changes, as when a menu is used to change it. */
static void probe_pick(void)
{
	Pentool* pt;
	bool was_on;

	if (pick_ix >= pick_count) {
		return;
	}
	pt = id_find_option(ptool_list, picks[pick_ix].tool);
	if (pt != NULL) {
		was_on = hide_mouse();
		vl.ptool = pt;
		if (was_on) {
			show_mouse();
		}
	}
	id_set_curink(picks[pick_ix].ink);
	vs.ccolor = picks[pick_ix].colour;
	++pick_ix;
}

/* Plain painting settings: a one-pixel pen, filled shapes, no grid or
 * mask; and the first pick. */
static void demo_paint_setup(void)
{
	saved_ptool = vl.ptool;
	pick_ix = 0;
	probe_pick();
	vs.fillp = 1;
	vs.use_brush = 0;
	vs.use_grid = 0;
	vs.use_mask = 0;
	vs.make_mask = 0;
	vs.multi = 0;
	set_render_clip(NULL);
}

/* Over texel tx, ty, the next pick's tool, ink and colour. */
static void add_pick_step(int tx, int ty)
{
	int x, y;

	texel_point(tx, ty, 0, &x, &y);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_pick);
}

/* Click at texel a and again at texel b: how Line, Box and Circle take
 * their two points. */
static void add_two_point_tool(int ax, int ay, int bx, int by)
{
	int x0, y0, x1, y1;

	texel_point(ax, ay, 0, &x0, &y0);
	texel_point(bx, by, 0, &x1, &y1);
	add_step(x0, y0, 0, 0, SDL_KMOD_NONE, NULL);
	add_click(x0, y0, SDL_KMOD_NONE);
	add_step(x1, y1, 0, 0, SDL_KMOD_NONE, NULL);
	add_click(x1, y1, SDL_KMOD_NONE);
}

/* One click at texel t. */
static void add_one_point_tool(int tx, int ty)
{
	int x, y;

	texel_point(tx, ty, 0, &x, &y);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
	add_click(x, y, SDL_KMOD_NONE);
}

/* A pen-down drag through screen points pts[0..n-1], then up.  probe (when
 * not NULL) runs on the poll before the last point, the stroke in
 * progress. */
static void add_drag(const int* pts, int n, SDL_Keymod mod, void (*probe)(void))
{
	int i;

	add_step(pts[0], pts[1], 0, 0, mod, NULL);
	for (i = 0; i < n; i++) {
		add_step(pts[2 * i], pts[2 * i + 1], MBPEN, 0, mod, i == n - 1 ? probe : NULL);
	}
	add_step(pts[2 * (n - 1)], pts[2 * (n - 1) + 1], 0, 0, mod, NULL);
	add_step(pts[2 * (n - 1)], pts[2 * (n - 1) + 1], 0, 0, SDL_KMOD_NONE, NULL);
}

static Pixel pencel_px(int x, int y)
{
	return (Pixel)pj_get_dot(vb.pencel, (SHORT)x, (SHORT)y);
}

/* The view's pixel at the top left of texel tx, ty's fat pixel. */
static Pixel view_px(int tx, int ty)
{
	Rectangle* box = zoom_box_rect_for_test();

	return (Pixel)pj_get_dot(texview(), (SHORT)(box->x + (tx - vl.zrect.x) * vs.zoomscale),
							 (SHORT)(box->y + (ty - vl.zrect.y) * vs.zoomscale));
}

#define PEN_W UNDO_FIXTURE_WIDTH
#define PEN_H UNDO_FIXTURE_HEIGHT

static Pixel pre_px[PEN_W * PEN_H];

static bool snap_pencel(Pixel* buf)
{
	int x, y;

	if (vb.pencel->width != PEN_W || vb.pencel->height != PEN_H) {
		return false;
	}
	for (y = 0; y < PEN_H; y++) {
		for (x = 0; x < PEN_W; x++) {
			buf[y * PEN_W + x] = pencel_px(x, y);
		}
	}
	return true;
}

static void put_pencel(const Pixel* buf)
{
	int x, y;

	for (y = 0; y < PEN_H; y++) {
		for (x = 0; x < PEN_W; x++) {
			pj_put_dot(vb.pencel, buf[y * PEN_W + x], x, y);
		}
	}
	dirty_frame = 1;
}

static void dump_png(const char* name)
{
	const char* dir = getenv("MODEDEMO_PNG_DIR");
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

static struct {
	bool ok[16];
	int n[16];
	unsigned long sum[8];
	int sums;
	Pixel px[16];
	Pixel vpx[16];
	int vpxs;
} demo;

/* The frame's checksum, the cursor off: a brush cursor over the picture
 * is drawn into the pencel. */
static void probe_sum(void)
{
	bool was_on = hide_mouse();

	if (demo.sums < (int)Array_els(demo.sum)) {
		demo.sum[demo.sums++] = undo_fixture_checksum();
	}
	if (was_on) {
		show_mouse();
	}
}

/*-------------------------------------------------- tools through the view */

/* The view's pixels for the texels each tool painted, while the view is up. */
static void probe_tools_view(void)
{
	demo.vpx[0] = view_px(15, 5);  /* line */
	demo.vpx[1] = view_px(35, 15); /* box, then filled */
	demo.vpx[2] = view_px(52, 30); /* circle */
	demo.vpxs = 3;
}

static void body_tools(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_demo_view(2) < Success) {
		return;
	}
	demo_paint_setup();
	snap_pencel(pre_px);
	/* picks: line, box, circle, fill */
	add_two_point_tool(5, 5, 25, 5);
	add_pick_step(1, 1);
	add_two_point_tool(30, 10, 40, 20);
	add_pick_step(1, 1);
	add_two_point_tool(52, 30, 58, 30);
	add_pick_step(1, 1);
	add_one_point_tool(35, 15);
	texel_point(1, 1, 0, &x, &y);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_tools_view);
	run_loop(x, y);
	demo.ok[0] = pick_ix == pick_count;
}

MU_TEST(modedemo_line_box_circle_fill_paint_through_the_texture_view)
{
	int x;

	mu_check(begin());
	memset(&demo, 0, sizeof(demo));
	pick_count = 0;
	add_pick(LINE_PTOOL, opq_INKID, 0x41);
	add_pick(BOX_PTOOL, opq_INKID, 0x42);
	add_pick(CIRCLE_PTOOL, opq_INKID, 0x43);
	add_pick(FILL_PTOOL, opq_INKID, 0x44);
	run_modedemo(body_tools);
	mu_assert_int_eq(Success, body_begin);
	mu_check(demo.ok[0]);
	/* the line, from texel 5 to 25 on row 5 */
	for (x = 5; x <= 25; x++) {
		mu_assert_int_eq(0x41, pencel_px(x, 5));
	}
	mu_assert_int_eq(pre_px[4 * PEN_W + 15], pencel_px(15, 4));
	/* the box, filled with 0x42, then filled over with 0x44 */
	mu_assert_int_eq(0x44, pencel_px(30, 10));
	mu_assert_int_eq(0x44, pencel_px(40, 20));
	mu_assert_int_eq(0x44, pencel_px(35, 15));
	mu_assert_int_eq(pre_px[21 * PEN_W + 41], pencel_px(41, 21));
	/* the circle about texel 52, 30 */
	mu_assert_int_eq(0x43, pencel_px(52, 30));
	mu_assert_int_eq(0x43, pencel_px(55, 30));
	mu_assert_int_eq(pre_px[30 * PEN_W + 63], pencel_px(63, 30));
	/* and the view showed each */
	mu_assert_int_eq(3, demo.vpxs);
	mu_assert_int_eq(0x41, demo.vpx[0]);
	mu_assert_int_eq(0x44, demo.vpx[1]);
	mu_assert_int_eq(0x43, demo.vpx[2]);
}

/*------------------------------------------------------ strokes and undo */

static void probe_dump_scale4(void)
{
	demo.n[0] = vs.zoomscale;
	dump_png("modedemo_view_scale4");
}

static void probe_dump_scale1(void)
{
	demo.n[1] = vs.zoomscale;
	dump_png("modedemo_view_scale1");
}

/* Screen point of texel tx, ty at scale 1 with the picture centred in the
 * view (where F puts it). */
static void fitted_point(int tx, int ty, int* x, int* y)
{
	Wndo* w = texview();

	*x = w->behind.x + (w->width - PEN_W) / 2 + tx;
	*y = w->behind.y + (w->height - PEN_H) / 2 + ty;
}

static void body_strokes(PocoActivation* activation)
{
	int pts[8];
	int i, x, y;

	(void)activation;
	if (begin_demo_view(4) < Success) {
		return;
	}
	demo_paint_setup();
	probe_sum(); /* 0: before */
	/* a stroke at scale 4 along row 10 */
	for (i = 0; i < 4; i++) {
		texel_point(10 + 4 * i, 10, 1, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 4, SDL_KMOD_NONE, probe_dump_scale4);
	add_step(pts[6], pts[7], 0, 0, SDL_KMOD_NONE, probe_sum); /* 1: one stroke */
	/* F: scale 1, centred; then a stroke along row 30 */
	add_key(pts[6], pts[7], DEMO_FIT_KEY);
	for (i = 0; i < 4; i++) {
		fitted_point(10 + 5 * i, 30, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 4, SDL_KMOD_NONE, probe_dump_scale1);
	add_step(pts[6], pts[7], 0, 0, SDL_KMOD_NONE, probe_sum); /* 2: two strokes */
	/* undo once, then again */
	add_key(pts[6], pts[7], UNDO_KEY);
	add_step(pts[6], pts[7], 0, 0, SDL_KMOD_NONE, probe_sum); /* 3 */
	add_key(pts[6], pts[7], UNDO_KEY);
	add_step(pts[6], pts[7], 0, 0, SDL_KMOD_NONE, probe_sum); /* 4 */
	x = pts[6];
	y = pts[7];
	run_loop(x, y);
}

MU_TEST(modedemo_draw_stroke_through_the_view_is_one_undo_step)
{
	VFUNC saved_undoit = vl.undoit;

	mu_check(begin());
	memset(&demo, 0, sizeof(demo));
	pick_count = 0;
	add_pick(DRAW_PTOOL, opq_INKID, 0x47);
	/* the Home screen's undo, as main() installs it */
	vl.undoit = stack_undo;
	run_modedemo(body_strokes);
	vl.undoit = saved_undoit;
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(5, demo.sums);
	mu_assert_int_eq(4, demo.n[0]); /* the first stroke ran at scale 4 */
	mu_assert_int_eq(1, demo.n[1]); /* F, then the second at scale 1 */
	mu_check(demo.sum[1] != demo.sum[0]);
	mu_check(demo.sum[2] != demo.sum[1]);
	mu_check(demo.sum[3] == demo.sum[1]); /* one undo takes one stroke back */
	mu_check(demo.sum[4] == demo.sum[0]);
}

/*------------------------------------------------------------ glass, smear */

static Rectangle glass_rect;
static Pixel glass_view[PEN_W * PEN_H];

static void body_glass(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_demo_view(2) < Success) {
		return;
	}
	demo_paint_setup();
	snap_pencel(pre_px);
	glass_rect.x = 8;
	glass_rect.y = 6;
	glass_rect.width = 20;
	glass_rect.height = 12;
	add_two_point_tool(glass_rect.x, glass_rect.y, glass_rect.x + glass_rect.width - 1,
					   glass_rect.y + glass_rect.height - 1);
	texel_point(1, 1, 0, &x, &y);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
	run_loop(x, y);
	demo.ok[0] = pick_ix == 1;
	snap_pencel(glass_view);
	/* The same box through box_apply on the same picture. */
	put_pencel(pre_px);
	save_undo();
	box_apply(&glass_rect);
	demo.sum[0] = undo_fixture_checksum();
	put_pencel(glass_view);
	demo.sum[1] = undo_fixture_checksum();
}

static void body_smear(PocoActivation* activation)
{
	int pts[10];
	int i;

	(void)activation;
	if (begin_demo_view(2) < Success) {
		return;
	}
	demo_paint_setup();
	snap_pencel(pre_px);
	for (i = 0; i < 5; i++) {
		texel_point(10 + 4 * i, 20, 0, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 5, SDL_KMOD_NONE, NULL);
	run_loop(pts[8], pts[9]);
}

MU_TEST(modedemo_glass_and_smear_inks_paint_through_the_view)
{
	int x, y, changed, matched, dx;

	/* Glass, which reads the pixel underneath: the box through the view
	 * is the box box_apply makes. */
	mu_check(begin());
	memset(&demo, 0, sizeof(demo));
	pick_count = 0;
	add_pick(BOX_PTOOL, tsp_INKID, 0x30);
	run_modedemo(body_glass);
	mu_assert_int_eq(Success, body_begin);
	mu_check(demo.ok[0]);
	changed = 0;
	for (y = glass_rect.y; y < glass_rect.y + glass_rect.height; y++) {
		for (x = glass_rect.x; x < glass_rect.x + glass_rect.width; x++) {
			changed += glass_view[y * PEN_W + x] != pre_px[y * PEN_W + x];
		}
	}
	mu_check(changed > glass_rect.width * glass_rect.height / 2);
	mu_assert_int_eq(pre_px[5 * PEN_W + 8], glass_view[5 * PEN_W + 8]); /* outside */
	mu_check(demo.sum[0] == demo.sum[1]);
	test_teardown();

	/* Smear, which reads its neighbours: a stroke along row 20 changes
	 * pixels on that row only, each to a pixel of the row before the
	 * stroke a few texels along. */
	test_setup();
	mu_check(begin());
	memset(&demo, 0, sizeof(demo));
	pick_count = 0;
	add_pick(DRAW_PTOOL, smea_INKID, 0x30);
	run_modedemo(body_smear);
	mu_assert_int_eq(Success, body_begin);
	changed = 0;
	matched = 0;
	for (y = 0; y < PEN_H; y++) {
		for (x = 0; x < PEN_W; x++) {
			Pixel now = pencel_px(x, y);

			if (now == pre_px[y * PEN_W + x]) {
				continue;
			}
			++changed;
			mu_assert_int_eq(20, y);
			for (dx = -4; dx <= 4; dx++) {
				if (x + dx >= 0 && x + dx < PEN_W && now == pre_px[y * PEN_W + x + dx]) {
					++matched;
					break;
				}
			}
		}
	}
	mu_check(changed > 4);
	mu_assert_int_eq(changed, matched);
}

/*------------------------------------------------------------- mask, grid */

static void body_mask_grid(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_demo_view(2) < Success) {
		return;
	}
	demo_paint_setup();
	/* the mask protects texels 32-35, 8-11 */
	if (alloc_the_mask() < Success) {
		return;
	}
	pj_clear_rast(mask_rast);
	pj_set_rect(mask_rast, 1, 32, 8, 4, 4);
	vs.use_mask = 1;
	snap_pencel(pre_px);
	add_two_point_tool(30, 6, 40, 14);
	texel_point(1, 1, 0, &x, &y);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
	run_loop(x, y);
	vs.use_mask = 0;
	demo.ok[0] = pick_ix == 1;
}

static void probe_grid_on(void)
{
	vl.grid.x = 0;
	vl.grid.y = 0;
	vl.grid.width = 8;
	vl.grid.height = 8;
	vs.use_grid = 1;
}

static void body_grid(PocoActivation* activation)
{
	int x0, y0, x1, y1;

	(void)activation;
	if (begin_demo_view(2) < Success) {
		return;
	}
	demo_paint_setup();
	snap_pencel(pre_px);
	/* off-grid clicks at 9, 22 and 30, 21 snap to 8, 24 and 32, 24 */
	texel_point(9, 22, 0, &x0, &y0);
	texel_point(30, 21, 0, &x1, &y1);
	add_step(x0, y0, 0, 0, SDL_KMOD_NONE, probe_grid_on);
	add_click(x0, y0, SDL_KMOD_NONE);
	add_step(x1, y1, 0, 0, SDL_KMOD_NONE, NULL);
	add_click(x1, y1, SDL_KMOD_NONE);
	run_loop(x1, y1);
	vs.use_grid = 0;
}

MU_TEST(modedemo_mask_and_grid_apply_in_the_view)
{
	int x, y;

	/* The mask: a box over it leaves the protected texels as they were. */
	mu_check(begin());
	memset(&demo, 0, sizeof(demo));
	pick_count = 0;
	add_pick(BOX_PTOOL, opq_INKID, 0x45);
	run_modedemo(body_mask_grid);
	mu_assert_int_eq(Success, body_begin);
	mu_check(demo.ok[0]);
	for (y = 6; y <= 14; y++) {
		for (x = 30; x <= 40; x++) {
			if (x >= 32 && x < 36 && y >= 8 && y < 12) {
				mu_assert_int_eq(pre_px[y * PEN_W + x], pencel_px(x, y));
			} else {
				mu_assert_int_eq(0x45, pencel_px(x, y));
			}
		}
	}
	test_teardown();

	/* The grid: the line's ends snap to it. */
	test_setup();
	mu_check(begin());
	memset(&demo, 0, sizeof(demo));
	pick_count = 0;
	add_pick(LINE_PTOOL, opq_INKID, 0x46);
	run_modedemo(body_grid);
	mu_assert_int_eq(Success, body_begin);
	for (x = 8; x <= 32; x++) {
		mu_assert_int_eq(0x46, pencel_px(x, 24));
	}
	mu_assert_int_eq(pre_px[24 * PEN_W + 7], pencel_px(7, 24));
	mu_assert_int_eq(pre_px[24 * PEN_W + 33], pencel_px(33, 24));
	mu_assert_int_eq(pre_px[22 * PEN_W + 9], pencel_px(9, 22));
}

/*------------------------------------------------------------ pan and zoom */

/* Where the host keeps a source along one axis: past the picture's edges
 * as far as leaves one pixel in view (pixel 0 at the centring origin when
 * the picture is smaller than the view). */
static int kept_source(int src, int size, int view_size, int scale)
{
	int o = size * scale < view_size ? (view_size - size * scale) / 2 : 0;
	int lo = 1 - (view_size - o + scale - 1) / scale;

	if (src > size - 1) {
		src = size - 1;
	}
	return src < lo ? lo : src;
}

static struct {
	int scale[4], sx[4], sy[4];
	bool shows[4]; /* the texture's top left fat pixel in the view is its first texel shown */
	int n;
} nav;

static void probe_nav(void)
{
	Rectangle* box = zoom_box_rect_for_test();
	int i = nav.n;

	if (i >= (int)Array_els(nav.scale)) {
		return;
	}
	smode_texture_zoom(&nav.scale[i], &nav.sx[i], &nav.sy[i]);
	nav.shows[i] = pj_get_dot(texview(), box->x, box->y) ==
					   pj_get_dot(vb.pencel, vl.zrect.x, vl.zrect.y) &&
				   pj_get_dot(texview(), box->x + vs.zoomscale * 3 + vs.zoomscale - 1, box->y) ==
					   pj_get_dot(vb.pencel, (SHORT)(vl.zrect.x + 3), vl.zrect.y);
	nav.n++;
}

static int nav_vw, nav_vh;
static int pan_x0, pan_y0;

static void body_nav(PocoActivation* activation)
{
	int x, y, pts[6];

	(void)activation;
	memset(&nav, 0, sizeof(nav));
	if (begin_demo_view(16) < Success) {
		return;
	}
	demo_paint_setup();
	nav_vw = texview()->width;
	nav_vh = texview()->height;
	smode_set_texture_zoom(16, 20, 15);
	smode_texture_zoom(&nav.scale[3], &pan_x0, &pan_y0);
	x = texview()->behind.x + nav_vw / 2;
	y = texview()->behind.y + nav_vh / 2;
	/* Alt+Shift drag 80 right, 48 up: the picture follows, 5 and 3 texels */
	pts[0] = x;
	pts[1] = y;
	pts[2] = x + 40;
	pts[3] = y - 20;
	pts[4] = x + 80;
	pts[5] = y - 48;
	add_drag(pts, 3, SDL_KMOD_LALT | SDL_KMOD_LSHIFT, NULL);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_nav); /* 0 */
	/* Alt+Ctrl drag 70 left: two steps out, 16 to 8 */
	pts[0] = x;
	pts[1] = y;
	pts[2] = x - 40;
	pts[3] = y;
	pts[4] = x - 70;
	pts[5] = y + 10;
	add_drag(pts, 3, SDL_KMOD_LALT | SDL_KMOD_LCTRL, NULL);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_nav); /* 1 */
	/* and 300 left: all the way out to 1 */
	pts[2] = x - 150;
	pts[4] = x - 300;
	pts[5] = y;
	add_drag(pts, 3, SDL_KMOD_LALT | SDL_KMOD_LCTRL, NULL);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_nav); /* 2 */
	run_loop(x, y);
	demo.n[0] = global_int("refreshes");
}

MU_TEST(modedemo_pan_and_zoom_callbacks_change_what_the_view_shows)
{
	int pw = UNDO_FIXTURE_WIDTH;
	int ph = UNDO_FIXTURE_HEIGHT;
	int mid_x, mid_y, sx, sy;

	mu_check(begin());
	memset(&demo, 0, sizeof(demo));
	pick_count = 0;
	add_pick(DRAW_PTOOL, opq_INKID, 0x48);
	use_probe_tool(); /* a pen tool would run on a plain pen-down */
	run_modedemo(body_nav);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(3, nav.n);
	mu_assert_int_eq(0, tool.calls); /* Alt drags never paint */
	mu_assert_int_eq(16, nav.scale[3]);

	/* the pan: the texture followed the cursor by 1/16 texel per pixel */
	mu_assert_int_eq(16, nav.scale[0]);
	mu_assert_int_eq(kept_source(pan_x0 - 80 / 16, pw, nav_vw, 16), nav.sx[0]);
	mu_assert_int_eq(kept_source(pan_y0 + 48 / 16, ph, nav_vh, 16), nav.sy[0]);
	mu_check(nav.sx[0] != pan_x0 || nav.sy[0] != pan_y0);
	mu_check(nav.shows[0]);

	/* the zoom out to 8 kept the texel at the view's centre there */
	mid_x = nav.sx[0] + min_int(pw, nav_vw / 16) / 2;
	mid_y = nav.sy[0] + min_int(ph, nav_vh / 16) / 2;
	sx = kept_source(mid_x - nav_vw / 8 / 2, pw, nav_vw, 8);
	sy = kept_source(mid_y - nav_vh / 8 / 2, ph, nav_vh, 8);
	mu_assert_int_eq(8, nav.scale[1]);
	mu_assert_int_eq(sx, nav.sx[1]);
	mu_assert_int_eq(sy, nav.sy[1]);
	mu_check(nav.shows[1]);

	/* and on out to 1, where it stops */
	mu_assert_int_eq(1, nav.scale[2]);
	mu_check(nav.shows[2]);
}

static void body_fit(PocoActivation* activation)
{
	Rectangle* box;
	Wndo* w;
	bool used = false;

	(void)activation;
	if (begin_demo_view(8) < Success) {
		return;
	}
	w = texview();
	smode_set_texture_zoom(8, 30, 20);
	smode_texture_zoom(&nav.scale[0], &nav.sx[0], &nav.sy[0]);
	demo.ok[0] = smode_dispatch_key(DEMO_FIT_KEY, 0, &used) >= Success && used;
	smode_texture_zoom(&nav.scale[1], &nav.sx[1], &nav.sy[1]);
	box = zoom_box_rect_for_test();
	demo.n[0] = box->x;
	demo.n[1] = box->y;
	demo.n[2] = box->width;
	demo.n[3] = box->height;
	demo.n[4] = w->width;
	demo.n[5] = w->height;
	demo.ok[1] = pj_get_dot(w, box->x, box->y) == pj_get_dot(vb.pencel, 0, 0);
	/* View > No View: the view goes; F is still the mode's key */
	smode_dispatch_menu(DEMO_NO_VIEW);
	demo.ok[2] = texview() == NULL && smode_layout() == SMODE_LAYOUT_NONE;
	used = false;
	demo.ok[3] = smode_dispatch_key('F', 0, &used) >= Success && used;
	demo.ok[4] = smode_active() && !smode_closing();
}

MU_TEST(modedemo_f_key_returns_to_scale_1_centred)
{
	mu_check(begin());
	memset(&demo, 0, sizeof(demo));
	memset(&nav, 0, sizeof(nav));
	run_modedemo(body_fit);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(8, nav.scale[0]);
	mu_check(nav.sx[0] > 0 || nav.sy[0] > 0);
	mu_check(demo.ok[0]);
	mu_assert_int_eq(1, nav.scale[1]);
	mu_assert_int_eq(0, nav.sx[1]);
	mu_assert_int_eq(0, nav.sy[1]);
	/* the whole picture, centred in the view */
	mu_assert_int_eq(UNDO_FIXTURE_WIDTH, demo.n[2]);
	mu_assert_int_eq(UNDO_FIXTURE_HEIGHT, demo.n[3]);
	mu_assert_int_eq((demo.n[4] - UNDO_FIXTURE_WIDTH) / 2, demo.n[0]);
	mu_assert_int_eq((demo.n[5] - UNDO_FIXTURE_HEIGHT) / 2, demo.n[1]);
	mu_check(demo.ok[1]);
	mu_check(demo.ok[2]);
	mu_check(demo.ok[3]);
	mu_check(demo.ok[4]);
}


/*----------------------------------------------------------------------------
 * The abort key during a callback
 *
 * Owner decision abort-poll-design: in a callback that has run 450 ms only
 * Escape is checked (and confirmed); any other key or click the check
 * reads is dropped.  What was typed is dropped too before a failure is
 * reported and after mode_exit.  All of these use the session's default
 * abort check; only the confirm box is answered by the test.
 *--------------------------------------------------------------------------*/

extern bool po_set_abortable(bool abort);

static struct {
	int confirms;
	bool answer;
	bool ok[8];
	bool in_cb_at_next_step; /* the step after the key was read inside the callback */
	int lastkey, spin_done, xkeys, clicks, exits, sessions, restarted;
	bool report_key;  /* the failure report's first poll saw 'x' */
	bool report_pen;  /* ... a pen-down */
	bool later_key;   /* a poll after the callback saw 'x' */
	int menu;         /* the menu item a body dispatches */
} ab;

static bool fake_confirm(void)
{
	ab.confirms++;
	return ab.answer;
}

static bool confirm_yes(void)
{
	ab.confirms++;
	return true;
}

static bool confirm_no(void)
{
	ab.confirms++;
	return false;
}

static void probe_in_callback(void)
{
	ab.in_cb_at_next_step = smode_in_callback();
}

static void add_idle(int x, int y, int n)
{
	while (n-- > 0) {
		add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
	}
}

/* Is the next poll a hit of 'x' (or, pen, a pen-down)? */
static bool next_poll_sees_x(void)
{
	return check_input(KEYHIT) && JSTHIT(KEYHIT) && (UBYTE)icb.inkey == 'x';
}

static void body_slow_callback(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	texel_point(5, 3, 1, &x, &y);
	add_step(x, y, 0, 'x', SDL_KMOD_NONE, NULL);
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_in_callback);
	install_driver(x, y);
	smode_dispatch_menu(8); /* runs 700 ms: the abort poll reads the 'x' */
	ab.spin_done = global_int("spin_done");
	ab.ok[0] = smode_active() && !smode_closing();
	smode_menu_loop();
	remove_driver();
	ab.xkeys = global_int("xkeys");
}

MU_TEST(a_key_during_a_slow_callback_is_dropped_not_an_abort)
{
	mu_check(begin());
	memset(&ab, 0, sizeof(ab));
	ab.in_cb_at_next_step = true;
	run_view_script(body_slow_callback);
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(1, ab.spin_done); /* the callback was not cancelled */
	mu_check(ab.ok[0]);
	mu_check(!ab.in_cb_at_next_step); /* no abort box polled inside it */
	mu_assert_int_eq(0, ab.xkeys);     /* and the mode never got the key */
}

MU_TEST(abort_poll_takes_only_escape_and_drops_other_input)
{
	bool was;

	mu_check(begin());
	memset(&ab, 0, sizeof(ab));
	was = po_set_abortable(true);
	add_step(40, 40, 0, 0, SDL_KMOD_NONE, NULL);     /* poll: nothing */
	add_step(40, 40, 0, 'x', SDL_KMOD_NONE, NULL);   /* poll: a key */
	add_step(40, 40, 0, 0, SDL_KMOD_NONE, NULL);     /* check_input */
	add_step(41, 40, MBPEN, 0, SDL_KMOD_NONE, NULL); /* poll: pen down */
	add_step(41, 40, 0, 0, SDL_KMOD_NONE, NULL);     /* poll: pen up */
	add_step(41, 40, 0, 0, SDL_KMOD_NONE, NULL);     /* check_input */
	add_step(42, 40, MBRIGHT, 0, SDL_KMOD_NONE, NULL);
	add_step(42, 40, 0, 0, SDL_KMOD_NONE, NULL);
	add_step(42, 40, 0, 0, SDL_KMOD_NONE, NULL);
	add_step(42, 40, 0, ESCKEY, SDL_KMOD_NONE, NULL);
	add_step(42, 40, 0, 0, SDL_KMOD_NONE, NULL);
	add_step(42, 40, 0, ESCKEY, SDL_KMOD_NONE, NULL);
	install_driver(40, 40);
	ab.answer = true;

	mu_check(!smode_poll_abort_key(fake_confirm));
	/* a key: not taken, and gone */
	mu_check(!smode_poll_abort_key(fake_confirm));
	mu_check(!check_input(KEYHIT));
	/* a click and a right click: the same */
	mu_check(!smode_poll_abort_key(fake_confirm));
	mu_check(!smode_poll_abort_key(fake_confirm));
	mu_check(!check_input(MBPEN | MBRIGHT));
	mu_check(!smode_poll_abort_key(fake_confirm));
	mu_check(!smode_poll_abort_key(fake_confirm));
	mu_check(!check_input(MBPEN | MBRIGHT));
	mu_assert_int_eq(0, ab.confirms);
	/* Escape: taken and confirmed; the next poll does not see it */
	mu_check(smode_poll_abort_key(fake_confirm));
	mu_assert_int_eq(1, ab.confirms);
	mu_check(!check_input(KEYHIT));
	/* the user says no: no cancel */
	ab.answer = false;
	mu_check(!smode_poll_abort_key(fake_confirm));
	mu_assert_int_eq(2, ab.confirms);
	/* SetAbort(FALSE): no poll at all */
	po_set_abortable(false);
	mu_check(!smode_poll_abort_key(fake_confirm));
	mu_assert_int_eq(2, ab.confirms);
	po_set_abortable(was);
}

/* Escape late in a slow (or endless) callback, after nothing or a key. */
static void body_escape_late(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	texel_point(5, 3, 1, &x, &y);
	/* polls at about 450 and 900 ms: nothing (or 'x'), then Escape */
	add_step(x, y, 0, (USHORT)(ab.lastkey > 0 ? ab.lastkey : 0), SDL_KMOD_NONE, NULL);
	add_step(x, y, 0, ESCKEY, SDL_KMOD_NONE, NULL);
	set_global_int("spin_ms", 1500);
	install_driver(x, y);
	smode_dispatch_menu(ab.lastkey == -1 ? 10 : 8);
	ab.ok[1] = step_ix == 2; /* both polls happened */
	ab.ok[2] = smode_active() && !smode_closing();
	ab.spin_done = global_int("spin_done");
	smode_menu_loop();
	remove_driver();
	ab.xkeys = global_int("xkeys");
}

static void run_escape_late(int first_key)
{
	memset(&ab, 0, sizeof(ab));
	ab.lastkey = first_key;
	smode_set_abort_confirm(confirm_yes);
	run_view_script(body_escape_late);
}

MU_TEST(escape_after_an_empty_poll_cancels_a_slow_callback)
{
	mu_check(begin());
	run_escape_late(0);
	mu_assert_int_eq(Success, body_begin);
	mu_check(ab.ok[1]);
	mu_assert_int_eq(1, ab.confirms);
	mu_assert_int_eq(0, ab.spin_done); /* cancelled before its 1.5 s were up */
	mu_check(ab.ok[2]);                /* and the mode went on */
	mu_assert_int_eq(0, ab.xkeys);
}

MU_TEST(escape_after_a_key_cancels_and_the_key_is_dropped)
{
	mu_check(begin());
	run_escape_late('x');
	mu_assert_int_eq(Success, body_begin);
	mu_check(ab.ok[1]);
	mu_assert_int_eq(1, ab.confirms);
	mu_assert_int_eq(0, ab.spin_done);
	mu_check(ab.ok[2]);
	mu_assert_int_eq(0, ab.xkeys);
}

/* A callback that never returns on its own; ctest's TIMEOUT fails it if
 * Escape stops being polled. */
MU_TEST(an_endless_callback_is_cancelled_by_escape)
{
	mu_check(begin());
	run_escape_late(-1);
	mu_assert_int_eq(Success, body_begin);
	mu_check(ab.ok[1]);
	mu_assert_int_eq(1, ab.confirms);
	mu_check(ab.ok[2]);
}

/* Escape answered No: the callback runs to its end; the keys around the
 * Escape are dropped all the same. */
static void body_escape_no(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	texel_point(5, 3, 1, &x, &y);
	add_step(x, y, 0, 'x', SDL_KMOD_NONE, NULL);    /* 450 ms */
	add_step(x, y, 0, ESCKEY, SDL_KMOD_NONE, NULL); /* 900 ms */
	add_step(x, y, 0, 'x', SDL_KMOD_NONE, NULL);    /* 1350 ms */
	set_global_int("spin_ms", 1500);
	install_driver(x, y);
	smode_dispatch_menu(8);
	ab.spin_done = global_int("spin_done");
	ab.ok[0] = step_ix == 3;
	ab.ok[1] = smode_active() && !smode_closing();
	smode_menu_loop();
	remove_driver();
	ab.xkeys = global_int("xkeys");
}

MU_TEST(escape_answered_no_lets_the_callback_finish)
{
	mu_check(begin());
	memset(&ab, 0, sizeof(ab));
	smode_set_abort_confirm(confirm_no);
	run_view_script(body_escape_no);
	mu_assert_int_eq(Success, body_begin);
	mu_check(ab.ok[0]);
	mu_assert_int_eq(1, ab.confirms);
	mu_assert_int_eq(1, ab.spin_done);
	mu_check(ab.ok[1]);
	mu_assert_int_eq(0, ab.xkeys);
}

/* A failing callback: what its first report poll sees. */
static Errcode report_probe(int status, void* data)
{
	(void)status;
	(void)data;
	ab.report_key = check_input(KEYHIT | MBPEN) && JSTHIT(KEYHIT) && (UBYTE)icb.inkey == 'x';
	ab.report_pen = JSTHIT(MBPEN) != 0;
	return Err_reported;
}

static void body_fail(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	texel_point(5, 3, 1, &x, &y);
	if (ab.menu == 'x') {
		add_step(x, y, 0, 'x', SDL_KMOD_NONE, NULL);    /* 450 ms */
	} else {
		add_step(x, y, MBPEN, 0, SDL_KMOD_NONE, NULL);  /* 450 ms: down */
	}
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);          /* 900 ms (up) */
	add_idle(x, y, 8);
	set_global_int("spin_ms", 1100);
	smode_set_reporter(report_probe, NULL);
	install_driver(x, y);
	smode_dispatch_menu(11);
	ab.ok[0] = smode_closing();
	smode_menu_loop();
	ab.xkeys = global_int("xkeys");
	ab.clicks = global_int("clicks");
}

static void run_fail(int what)
{
	memset(&ab, 0, sizeof(ab));
	ab.menu = what;
	use_probe_tool();
	run_view_script(body_fail);
	ab.later_key = next_poll_sees_x();
	remove_driver();
}

MU_TEST(a_failing_callbacks_key_reaches_neither_the_error_report_nor_anything_after)
{
	mu_check(begin());
	run_fail('x');
	mu_assert_int_eq(Success, body_begin);
	mu_check(ab.ok[0]); /* it failed: the session closes */
	mu_check(!ab.report_key);
	mu_assert_int_eq(0, ab.xkeys);
	mu_check(!ab.later_key);
}

MU_TEST(a_click_during_a_failing_callback_reaches_nothing)
{
	mu_check(begin());
	run_fail(MBPEN);
	mu_assert_int_eq(Success, body_begin);
	mu_check(ab.ok[0]);
	mu_check(!ab.report_pen);
	mu_assert_int_eq(0, tool.calls);
	mu_assert_int_eq(0, ab.clicks);
}

/* 'x' typed during mode_exit: read by its abort poll (a slow mode_exit) or
 * still unread when it returns (a quick one). */
static void body_exit(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	texel_point(5, 3, 1, &x, &y);
	add_step(x, y, 0, 'x', SDL_KMOD_NONE, NULL);
	add_idle(x, y, 4);
	set_global_int("exit_spin", ab.menu);
	install_driver(x, y);
	smode_end();
	ab.exits = global_int("exits");
	ab.xkeys = global_int("xkeys");
}

MU_TEST(a_key_during_mode_exit_does_not_outlive_the_session)
{
	int slow;

	for (slow = 0; slow < 2; slow++) {
		if (slow) {
			test_teardown();
			test_setup();
		}
		mu_check(begin());
		memset(&ab, 0, sizeof(ab));
		ab.menu = slow;
		run_view_script(body_exit);
		ab.later_key = next_poll_sees_x();
		remove_driver();
		mu_assert_int_eq(Success, body_begin);
		mu_assert_int_eq(1, ab.exits);
		mu_assert_int_eq(0, ab.xkeys);
		mu_check(!ab.later_key);
	}
}

/* ExitMode or ModeRestart after 'x' was typed in the callback: neither
 * Home nor the restarted main's session gets it. */
static void body_leave(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	ab.sessions++;
	if (ab.sessions == 2) {
		ab.restarted = global_int("restarted");
		ab.later_key = next_poll_sees_x();
		return; /* not begun: the run ends */
	}
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	texel_point(5, 3, 1, &x, &y);
	add_step(x, y, 0, 'x', SDL_KMOD_NONE, NULL);
	add_idle(x, y, 4);
	set_global_int("spin_ms", 700);
	install_driver(x, y);
	smode_dispatch_menu(ab.menu);
	ab.ok[0] = smode_closing();
	smode_menu_loop();
	ab.xkeys = global_int("xkeys");
}

MU_TEST(a_key_before_exitmode_or_moderestart_reaches_no_later_reader)
{
	/* ExitMode: back at Home */
	mu_check(begin());
	memset(&ab, 0, sizeof(ab));
	ab.menu = 13;
	run_view_script(body_leave);
	ab.later_key = next_poll_sees_x();
	remove_driver();
	mu_assert_int_eq(1, ab.sessions);
	mu_check(ab.ok[0]);
	mu_assert_int_eq(0, ab.xkeys);
	mu_check(!ab.later_key);
	test_teardown();
	test_setup();

	/* ModeRestart: main(2, ...) runs and enters the mode again */
	mu_check(begin());
	memset(&ab, 0, sizeof(ab));
	ab.menu = 12;
	run_view_script(body_leave);
	remove_driver();
	mu_assert_int_eq(2, ab.sessions);
	mu_assert_int_eq(1, ab.restarted);
	mu_check(ab.ok[0]);
	mu_assert_int_eq(0, ab.xkeys);
	mu_check(!ab.later_key);
}

/* A pen-down made while a callback changes the view would land on another
 * texel if anything kept it; nothing does. */
static void body_rezoom(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	texel_point(5, 3, 1, &x, &y);
	add_step(x, y, MBPEN, 0, SDL_KMOD_NONE, NULL); /* 450 ms: down */
	add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);     /* 900 ms: up */
	set_global_int("spin_ms", 1000);
	install_driver(x, y);
	smode_dispatch_menu(14);
	ab.ok[0] = vs.zoomscale == 8;
	smode_menu_loop();
	remove_driver();
	ab.clicks = global_int("clicks");
}

MU_TEST(a_pen_down_during_a_callback_that_rezooms_does_not_paint)
{
	mu_check(begin());
	memset(&ab, 0, sizeof(ab));
	use_probe_tool();
	run_view_script(body_rezoom);
	mu_assert_int_eq(Success, body_begin);
	mu_check(ab.ok[0]);
	mu_assert_int_eq(0, tool.calls);
	mu_assert_int_eq(0, ab.clicks);
}

/* poco_activation_run_main asks the cancel callback too: a restarted
 * main(argc, argv) that never returns (ModeRestart("spin")) is cancelled
 * by Escape and Yes. */
static void body_restart_endless(PocoActivation* activation)
{
	int x, y;

	(void)activation;
	ab.sessions++;
	if (ab.sessions > 1) {
		return;
	}
	if (begin_texture_session(2) < Success || texview() == NULL) {
		return;
	}
	texel_point(5, 3, 1, &x, &y);
	add_idle(x, y, 1);                              /* smode_end's discard */
	add_step(x, y, 0, ESCKEY, SDL_KMOD_NONE, NULL); /* main's abort poll */
	add_idle(x, y, 2);
	add_step(x, y, 0, 'y', SDL_KMOD_NONE, NULL);    /* Yes */
	add_idle(x, y, 1);
	add_step(x, y, 0, 'y', SDL_KMOD_NONE, NULL);
	set_global_int("spin_ms", 0);
	install_driver(x, y);
	smode_dispatch_menu(15);
	ab.ok[0] = smode_closing();
}

MU_TEST(a_restarted_main_that_never_returns_is_cancelled_by_escape)
{
	Errcode err;

	mu_check(begin());
	memset(&ab, 0, sizeof(ab));
	err = run_view_script(body_restart_endless);
	ab.ok[1] = step_ix >= 4; /* the Escape and a Yes were read */
	remove_driver();
	mu_assert_int_eq(Success, body_begin);
	mu_check(ab.ok[0]);
	mu_check(ab.ok[1]);
	mu_assert_int_eq(1, ab.sessions); /* main never got to EnterMode */
	mu_check(err < Success);
}

#ifdef OBJPAINT_POE

/*----------------------------------------------------------------------------
 * objpaint.poe draws the texture view: the frame through its palette and
 * the model's UV wires; paint in progress shows over the wires
 *--------------------------------------------------------------------------*/

/* A unit quad over UVs 0..1 of one blank texture the pencel's size: the
 * wires are the texture's edges and its diagonal. */
#define WIRE_OBJ                           \
	"v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n" \
	"vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"     \
	"f 1/1 2/2 3/3\nf 1/1 3/3 4/4\n"

#define WIRE_SCRIPT                              \
	"#pragma poco library \"objpaint.poe\"\n"    \
	"int start_layout, start_scale, tw, th;\n"   \
	"int loaded = -99, attached = -1;\n"         \
	"void mode_enter(void)\n{\n"                 \
	"\tModeSetLayout(start_layout);\n"           \
	"\tModeSetTextureZoom(start_scale, 0, 0);\n" \
	"\tattached = ObjViewAttach();\n"            \
	"}\n"                                        \
	"void mode_menu(int id)\n{\n}\n"             \
	"void main(void)\n{\n"                       \
	"\tloaded = ObjLoad(\"%s\");\n"              \
	"\tif (loaded >= 0)\n"                       \
	"\t\tloaded = ObjTextureAddBlank(%d, %d);\n" \
	"\tObjTexturePlanSizes(&tw, &th);\n"         \
	"\tstart_layout = 1;\n"                      \
	"\tstart_scale = 4;\n"                       \
	"\tEnterMode(\"view\", 0);\n"                \
	"}\n"

#define WIRE_RGB 0xDCDCDCu
#define DOT_RGB 0xFF0000u

static struct {
	int loaded, attached, tw, th;
	int wires, mismatches;
	Pixel before, painted;
	uint32_t at_start, during, after, inside_after, direct_during;
	uint32_t paint_pal, paint_rgb;
} wire_seen;

/* The presented colour of the texture view's pixel vx, vy. */
static uint32_t presented(int vx, int vy)
{
	Wndo* w = texview();
	GoldenFrame f;
	uint32_t c = 0xFFFFFFFFu;
	size_t i;

	memset(&f, 0, sizeof(f));
	if (golden_capture_screen(&f) == 0) {
		i = (size_t)(w->behind.y + vy) * (size_t)f.width + (size_t)(w->behind.x + vx);
		c = ((uint32_t)f.rgb[3 * i] << 16) | ((uint32_t)f.rgb[3 * i + 1] << 8) | f.rgb[3 * i + 2];
		golden_frame_free(&f);
	}
	return c;
}

static uint32_t pencel_rgb(Pixel i)
{
	const Rgb3* c = &vb.pencel->cmap->ctab[i];

	return ((uint32_t)c->r << 16) | ((uint32_t)c->g << 8) | (uint32_t)c->b;
}

static uint32_t direct_at(int vx, int vy)
{
	uint32_t* direct;
	UBYTE* ref;

	if (smode_view_buffers(SMODE_VIEW_TEXTURE, &direct, &ref) < Success) {
		return 0xFFFFFFFFu;
	}
	return direct[(size_t)vy * texview()->width + vx];
}

/* The wire pixel watched: the quad's left edge (u = 0) on texel row 10,
 * and an inside pixel of texel (2, 12).  The stroke runs diagonally from
 * texel (0, 10), so the cursor's crosshair, at the pen, covers neither. */
#define WATCH_ROW 10

static void watch_points(int* wx, int* wy, int* ix, int* iy)
{
	Rectangle* box = zoom_box_rect_for_test();

	*wx = box->x;
	*wy = box->y + WATCH_ROW * 4 + 1;
	*ix = box->x + 2 * 4 + 1;
	*iy = box->y + (WATCH_ROW + 2) * 4 + 1;
}

static void probe_wire_during(void)
{
	int wx, wy, ix, iy;

	watch_points(&wx, &wy, &ix, &iy);
	wire_seen.during = presented(wx, wy);
	wire_seen.direct_during = direct_at(wx, wy);
	wire_seen.paint_pal = pj_present_table()[wire_seen.painted] & 0xFFFFFFu;
	dump_png("objpaint_wire_stroke");
}

static void probe_wire_after(void)
{
	int wx, wy, ix, iy;

	watch_points(&wx, &wy, &ix, &iy);
	wire_seen.after = presented(wx, wy);
	wire_seen.inside_after = presented(ix, iy);
	wire_seen.paint_rgb = pencel_rgb(wire_seen.painted);
	dump_png("objpaint_wire_after");
}

static void body_wire(PocoActivation* activation)
{
	Rectangle* box;
	uint32_t* direct;
	UBYTE* ref;
	Wndo* w;
	int pts[8];
	int i, x, y, wx, wy, ix, iy;

	(void)activation;
	wire_seen.loaded = global_int("loaded");
	wire_seen.tw = global_int("tw");
	wire_seen.th = global_int("th");
	if (begin_texture_session(4) < Success || (w = texview()) == NULL) {
		return;
	}
	wire_seen.attached = global_int("attached");
	/* the drain after set_ops reads the pencel and renders */
	smode_drain();
	if (smode_view_buffers(SMODE_VIEW_TEXTURE, &direct, &ref) < Success) {
		return;
	}
	box = zoom_box_rect_for_test();
	for (y = box->y; y < box->y + box->height; y++) {
		for (x = box->x; x < box->x + box->width; x++) {
			int tx = vl.zrect.x + (x - box->x) / 4, ty = vl.zrect.y + (y - box->y) / 4;
			uint32_t c = direct[(size_t)y * w->width + x];

			if (c == WIRE_RGB || c == DOT_RGB) {
				wire_seen.wires++;
			} else if (c != pencel_rgb((Pixel)pj_get_dot(vb.pencel, tx, ty))) {
				wire_seen.mismatches++;
			}
		}
	}
	watch_points(&wx, &wy, &ix, &iy);
	wire_seen.at_start = presented(wx, wy);
	dump_png("objpaint_wire_scale4");

	/* a Draw stroke from texel (0, 10) down to the right, off the wire */
	demo_paint_setup();
	wire_seen.before = (Pixel)pj_get_dot(vb.pencel, 0, WATCH_ROW);
	wire_seen.painted = picks[0].colour;
	for (i = 0; i < 4; i++) {
		texel_point(4 * i, WATCH_ROW + 4 * i, 1, &pts[2 * i], &pts[2 * i + 1]);
	}
	add_drag(pts, 4, SDL_KMOD_NONE, probe_wire_during);
	/* the pen moves away, up: the tool returns and the drain re-renders */
	texel_point(40, 40, 1, &x, &y);
	for (i = 0; i < 3; i++) {
		add_step(x, y, 0, 0, SDL_KMOD_NONE, NULL);
	}
	add_step(x, y, 0, 0, SDL_KMOD_NONE, probe_wire_after);
	run_loop(x, y);
}

static Errcode run_wire_script(void)
{
	static char script[4096];
	char obj[1024];
	char path[1024];
	char mu[1024];
	char poe[1024];

	session_body = body_wire;
	body_begin = Err_uninit;
	smode_set_runner(run_body, NULL);
	smode_set_abort_check(never_abort, NULL);
	snprintf(obj, sizeof(obj), "%s/wire.obj", undo_fixture_dir());
	snprintf(path, sizeof(path), "%s/objpaint_wire.poc", undo_fixture_dir());
	snprintf(mu, sizeof(mu), "%s/objpaint_wire.mu", undo_fixture_dir());
	snprintf(poe, sizeof(poe), "%s/objpaint.poe", undo_fixture_dir());
	snprintf(script, sizeof(script), WIRE_SCRIPT, obj, PEN_W, PEN_H);
	if (copy_file(OBJPAINT_POE, poe) < 0 || write_file(obj, WIRE_OBJ) < 0 ||
		write_file(path, script) < 0 || write_file(mu, VIEW_MU) < 0) {
		return Err_create;
	}
	return qrun_pocofile(path, false);
}

MU_TEST(painting_in_the_2d_view_shows_over_wires_and_wires_return_after)
{
	mu_check(begin());
	memset(&wire_seen, 0, sizeof(wire_seen));
	memset(&demo, 0, sizeof(demo));
	pick_count = 0;
	add_pick(DRAW_PTOOL, opq_INKID, 0x41);
	run_wire_script();
	mu_assert_int_eq(Success, body_begin);
	mu_assert_int_eq(Success, wire_seen.loaded);
	mu_assert_int_eq(PEN_W, wire_seen.tw);
	mu_assert_int_eq(PEN_H, wire_seen.th);
	mu_assert_int_eq(1, wire_seen.attached);
	/* texture_view_picture_equals_palette_lookup_of_the_frame, in a
	 * session: every pixel of the box is its texel's colour or overlay */
	mu_check(wire_seen.wires > 0);
	mu_assert_int_eq(0, wire_seen.mismatches);
	mu_check(wire_seen.at_start == WIRE_RGB);
	mu_check(wire_seen.before != wire_seen.painted);
	mu_check(wire_seen.paint_pal != WIRE_RGB);
	/* during the stroke the picture still has the wire, but the painted
	 * pixel shows through the palette over it */
	mu_check(wire_seen.direct_during == WIRE_RGB);
	mu_check(wire_seen.during == wire_seen.paint_pal);
	/* after it the wire is back, over the painted texel's new colour */
	mu_check(wire_seen.after == WIRE_RGB);
	mu_check(wire_seen.inside_after == wire_seen.paint_rgb);
	mu_assert_int_eq((int)wire_seen.painted, (int)pj_get_dot(vb.pencel, 0, WATCH_ROW));
}

#endif /* OBJPAINT_POE */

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
	MU_RUN_TEST(split_layout_puts_texture_left_proxy_right_with_divider_columns);
	MU_RUN_TEST(module_render_rect_excludes_the_divider);
	MU_RUN_TEST(idle_proxy_view_presents_only_direct);
	MU_RUN_TEST(pen_down_in_proxy_view_reaches_mode_click);
	MU_RUN_TEST(live_refresh_does_not_run_when_nothing_changed);
	MU_RUN_TEST(ring_is_empty_off_the_model_and_cursor_sprite_shows);
	MU_RUN_TEST(ring_hides_the_cursor_sprite_where_it_is_drawn);
	MU_RUN_TEST(ring_pixels_are_composited_over_direct_and_write_no_plane);
	MU_RUN_TEST(ring_follows_brush_size_and_shape_changes);
	MU_RUN_TEST(ring_scales_with_texel_size_brush);
	MU_RUN_TEST(ring_is_hidden_during_a_navigation_drag);
#ifdef OBJPAINT_POE
	MU_RUN_TEST(objpaint_registers_view_ops_when_the_service_exists);
#endif
	MU_RUN_TEST(modedemo_line_box_circle_fill_paint_through_the_texture_view);
	MU_RUN_TEST(modedemo_draw_stroke_through_the_view_is_one_undo_step);
	MU_RUN_TEST(modedemo_glass_and_smear_inks_paint_through_the_view);
	MU_RUN_TEST(modedemo_mask_and_grid_apply_in_the_view);
	MU_RUN_TEST(modedemo_pan_and_zoom_callbacks_change_what_the_view_shows);
	MU_RUN_TEST(modedemo_f_key_returns_to_scale_1_centred);
	MU_RUN_TEST(a_key_during_a_slow_callback_is_dropped_not_an_abort);
	MU_RUN_TEST(abort_poll_takes_only_escape_and_drops_other_input);
	MU_RUN_TEST(escape_after_an_empty_poll_cancels_a_slow_callback);
	MU_RUN_TEST(escape_after_a_key_cancels_and_the_key_is_dropped);
	MU_RUN_TEST(an_endless_callback_is_cancelled_by_escape);
	MU_RUN_TEST(escape_answered_no_lets_the_callback_finish);
	MU_RUN_TEST(a_failing_callbacks_key_reaches_neither_the_error_report_nor_anything_after);
	MU_RUN_TEST(a_click_during_a_failing_callback_reaches_nothing);
	MU_RUN_TEST(a_key_during_mode_exit_does_not_outlive_the_session);
	MU_RUN_TEST(a_key_before_exitmode_or_moderestart_reaches_no_later_reader);
	MU_RUN_TEST(a_pen_down_during_a_callback_that_rezooms_does_not_paint);
	MU_RUN_TEST(a_restarted_main_that_never_returns_is_cancelled_by_escape);
#ifdef OBJPAINT_POE
	MU_RUN_TEST(painting_in_the_2d_view_shows_over_wires_and_wires_return_after);
#endif
}

int main(void)
{
	MU_RUN_SUITE(smode_view_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
