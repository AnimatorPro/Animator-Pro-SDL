/* test_smode_fullloop.c - modedemo, the script mode demo in
 * src/resource/modedemo.poc, end to end.  One test drives the real menu
 * loop: a macro is recorded once (open the mode, pick Demo > Checked, press
 * the mode's key, Demo > Quit) and played back through do_menuloop.  The
 * others call the session's dispatch functions.
 *
 * With MODEDEMO_PNG_DIR set in the environment the marker test writes
 * modedemo_default.png and modedemo_black.png there, the session's screen
 * under the picture's palette and under an all-black one, and
 * modedemo_pull.png, the Demo pull-down open with Checked on. */

#define INPUT_INTERNALS

#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <poco/poco.h>

#include "cmap.h"
#include "golden_frame.h"
#include "idriver.h"
#include "input.h"
#include "jimk.h"
#include "menus.h"
#include "smode.h"
#include "softmenu.h"
#include "tagrast.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"
#include "wndo.h"
#include "zoom.h"
#include "qpoco.h"

#ifndef MODEDEMO_DIR
#error MODEDEMO_DIR must name src/resource
#endif

#define FIXTURE_FRAMES 3

/* modedemo.mu's items and buttons. */
#define ITEM_CHECKED 101
#define ITEM_DISABLED 102
#define ITEM_ASK 103
#define ITEM_FAIL 104
#define ITEM_RESTART 105
#define ITEM_GUARDED 106
#define ITEM_QUIT 107
#define BUTTON_TOGGLE 1
#define BUTTON_PUSH 2

static void* quiet_token;
static bool quiet;

static void remove_driver(void);

static void test_setup(void)
{
}

static void test_teardown(void)
{
	remove_driver();
	close_macro();
	smode_set_runner(NULL, NULL);
	if (quiet) {
		undo_fixture_errors_to_stderr(false, quiet_token);
		quiet_token = NULL;
		quiet = false;
	}
	undo_cleanup();
	undo_fixture_cleanup();
}

/* Error boxes go to stderr while quiet; a requester needs the input screen,
 * so tests that open one stay loud. */
static int begin(bool be_quiet)
{
	if (undo_fixture_init(FIXTURE_FRAMES) < 0) {
		return 0;
	}
	if (be_quiet) {
		quiet_token = undo_fixture_errors_to_stderr(true, NULL);
		quiet = true;
	}
	if (undo_init() < 0) {
		return 0;
	}
	undo_clear_all();
	return 1;
}

static void fixture_path(char* buf, size_t size, const char* name)
{
	snprintf(buf, size, "%s/%s", undo_fixture_dir(), name);
}

/* Copy src/resource/<name> into the test's directory. */
static int copy_resource(const char* name)
{
	char from[1024];
	char to[1024];
	char buf[4096];
	size_t n;
	FILE* in;
	FILE* out;

	snprintf(from, sizeof(from), "%s/%s", MODEDEMO_DIR, name);
	fixture_path(to, sizeof(to), name);
	if ((in = fopen(from, "rb")) == NULL) {
		return -1;
	}
	if ((out = fopen(to, "wb")) == NULL) {
		fclose(in);
		return -1;
	}
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		fwrite(buf, 1, n, out);
	}
	fclose(in);
	fclose(out);
	return 0;
}

/*----------------------------------------------------------------------------
 * Running modedemo
 *--------------------------------------------------------------------------*/

typedef void (*Session_body)(PocoActivation* activation, int session);

static Session_body session_body;
static int sessions;

static Errcode run_body(PocoActivation* activation, void* data)
{
	(void)data;
	session_body(activation, sessions++);
	return Success;
}

/* When not NULL, the panel title and the greeting (the first status text)
 * run_modedemo gives the copied .mu. */
static const char* title_override;
static const char* hello_override;

/* Replace the line starting 'key "' in the copied modedemo.mu. */
static int override_line(const char* key, const char* value)
{
	char path[1024];
	char text[8192];
	char out[8192];
	const char* line;
	const char* end;
	size_t n;
	FILE* f;

	fixture_path(path, sizeof(path), "modedemo.mu");
	if ((f = fopen(path, "rb")) == NULL) {
		return -1;
	}
	n = fread(text, 1, sizeof(text) - 1, f);
	fclose(f);
	text[n] = '\0';
	snprintf(out, sizeof(out), "\n%s \"", key);
	if ((line = strstr(text, out)) == NULL || (end = strchr(line + 1, '\n')) == NULL) {
		return -1;
	}
	snprintf(out, sizeof(out), "%.*s\n%s \"%s\"%s", (int)(line - text), text, key, value, end);
	if ((f = fopen(path, "wb")) == NULL) {
		return -1;
	}
	fputs(out, f);
	fclose(f);
	return 0;
}

/* Run modedemo as the Poco menu runs a script; each session it opens is
 * handed to body. */
static Errcode run_modedemo(Session_body body)
{
	char path[1024];

	if (copy_resource("modedemo.poc") < 0 || copy_resource("modedemo.mu") < 0) {
		return Err_create;
	}
	if (title_override != NULL && override_line("title", title_override) < 0) {
		return Err_create;
	}
	if (hello_override != NULL && override_line("hello", hello_override) < 0) {
		return Err_create;
	}
	sessions = 0;
	session_body = body;
	smode_set_runner(body != NULL ? run_body : NULL, NULL);
	fixture_path(path, sizeof(path), "modedemo.poc");
	return qrun_pocofile(path, false);
}

static int global_int(PocoActivation* activation, const char* name)
{
	PocoCallbackValue value = poco_activation_get_global(activation, name);

	return value.kind == POCO_CALLBACK_VALUE_INT ? value.value.int_value : -999;
}

static Pull* find_item(Menuhdr* pull, SHORT id)
{
	Pull* p;
	Pull* ip;

	if (pull == NULL) {
		return NULL;
	}
	for (p = pull->mbs; p != NULL; p = p->next) {
		if (p->id == id) {
			return p;
		}
		for (ip = p->children->children; ip != NULL; ip = ip->next) {
			if (ip->id == id) {
				return ip;
			}
		}
	}
	return NULL;
}

static struct {
	Errcode begin;
	Errcode loop;
	Errcode end;
	Errcode dispatch[4];
	bool active[4];
	bool closing[4];
	int value[16];
	bool flag[16];
} seen;

static void reset_seen(void)
{
	memset(&seen, 0, sizeof(seen));
}

/*----------------------------------------------------------------------------
 * Input drivers
 *--------------------------------------------------------------------------*/

/* A key driver: plays a string of keys, one per input poll that is ready
 * for one, with idle polls in between.  When gate is not NULL a key waits
 * until gate() is true.  probe (when not NULL) runs on the first poll, and
 * last_probe just before the last key goes out. */
static LONG drv_pos[3], drv_min[3], drv_max[3], drv_clipmax[3];
static UBYTE drv_flags[3];
static Idriver key_drv;
static Idriver* saved_drv;
static LONG saved_p[2], saved_q[2];
static bool driver_installed;

static const char* keys_left;
static int idle_left;
static bool (*key_gate)(void);
static void (*key_probe)(void);
static void (*last_probe)(void);
static int live_polls;         /* polls answered by the driver, not the macro */
static int live_session_polls; /* of those, while the session was open and running */

#define IDLE_POLLS 3

static Errcode key_input(Idriver* idr)
{
	void (*probe)(void) = key_probe;

	idr->buttons = 0;
	idr->key_code = 0;
	if (probe != NULL) {
		key_probe = NULL;
		probe();
	}
	if (keys_left == NULL || *keys_left == '\0') {
		return Success;
	}
	if (key_gate != NULL && !key_gate()) {
		return Success;
	}
	if (idle_left > 0) {
		--idle_left;
		return Success;
	}
	if (keys_left[1] == '\0' && last_probe != NULL) {
		probe = last_probe;
		last_probe = NULL;
		probe();
	}
	idr->key_code = (USHORT)(unsigned char)*keys_left++;
	idle_left = IDLE_POLLS;
	return Success;
}

/* Playback: the macro supplies the input.  The driver is only asked when
 * the macro has run out (it counts those polls) or, every so often, by the
 * macro's own abort check.  A session still running without its macro is
 * sent Escape, so a broken replay ends instead of hanging. */
static Errcode playback_input(Idriver* idr)
{
	idr->buttons = 0;
	idr->key_code = 0;
	if ((icb.macro_mode | MACRO_OK) == USE_MACRO) {
		return Success;
	}
	++live_polls;
	if (smode_active() && !smode_closing()) {
		++live_session_polls;
		if (!smode_in_callback() && (live_session_polls & 1) != 0) {
			idr->key_code = ESCKEY;
		}
	}
	return Success;
}

static Idr_library key_lib = {NULL, NULL, key_input, NULL};
static Idr_library playback_lib = {NULL, NULL, playback_input, NULL};

static void install_driver(Idr_library* lib, const char* keys)
{
	int i;

	remove_driver();
	memset(&key_drv, 0, sizeof(key_drv));
	key_drv.lib = lib;
	key_drv.channel_count = 2;
	key_drv.does_keys = 1;
	key_drv.pos = drv_pos;
	key_drv.min = drv_min;
	key_drv.max = drv_max;
	key_drv.clipmax = drv_clipmax;
	key_drv.flags = drv_flags;
	for (i = 0; i < 2; i++) {
		drv_min[i] = 0;
		drv_max[i] = drv_clipmax[i] = 4000;
		saved_p[i] = icb.p[i];
		saved_q[i] = icb.q[i];
		icb.p[i] = icb.q[i] = 1;
	}
	/* Over the picture, away from the menu bar and the panel. */
	drv_pos[0] = PENWNDO->x + PENWNDO->width / 2;
	drv_pos[1] = PENWNDO->y + PENWNDO->height / 2;
	saved_drv = icb.idriver;
	icb.idriver = &key_drv;
	keys_left = keys;
	idle_left = IDLE_POLLS;
	live_polls = 0;
	live_session_polls = 0;
	driver_installed = true;
}

static void remove_driver(void)
{
	int i;

	keys_left = NULL;
	key_gate = NULL;
	key_probe = NULL;
	last_probe = NULL;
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

/* Keys go to the session's menu loop, not to a callback's abort check. */
static bool session_idle(void)
{
	return smode_active() && !smode_in_callback() && !smode_closing();
}

/* A requester (Qmenu's) is up. */
static bool requester_up(void)
{
	Mugroup* group = vb.screen != NULL ? curr_group(vb.screen) : NULL;

	return group != NULL && (group->flags & MUG_REQUESTOR) != 0;
}

/*----------------------------------------------------------------------------
 * The full loop, from a macro
 *--------------------------------------------------------------------------*/

/* What a session through the real loop leaves behind. */
static void body_loop(PocoActivation* activation, int session)
{
	Pull* item;

	(void)session;
	seen.begin = smode_begin(activation);
	seen.loop = smode_menu_loop();
	seen.closing[0] = smode_closing();
	seen.active[0] = smode_active();
	seen.value[0] = global_int(activation, "checked");
	seen.value[1] = global_int(activation, "keys");
	seen.value[2] = global_int(activation, "refreshes");
	seen.value[3] = global_int(activation, "asked");
	/* The pull-down's states were applied when it last opened (for Quit). */
	item = find_item(smode_pull(), ITEM_CHECKED);
	seen.flag[0] = item != NULL && ((char*)item->data)[0] == '*';
	item = find_item(smode_pull(), ITEM_DISABLED);
	seen.flag[1] = item != NULL && (item->flags & PULL_DISABLED) != 0;
	seen.end = smode_end();
	seen.active[1] = smode_active();
}

/* Demo pull ('d'), Checked ('c'), the mode's key ('x'), Demo pull, Quit. */
static const char loop_keys[] = "dcxdq";

static void check_loop_result(void)
{
	mu_check(seen.begin == Success);
	mu_check(seen.loop == Success);
	mu_check(seen.closing[0]); /* Quit asked for the session to close */
	mu_check(seen.active[0]);
	mu_check(seen.value[0] == 1); /* Checked went on */
	mu_check(seen.value[1] == 1); /* the key reached mode_key once */
	mu_check(seen.value[2] >= 2); /* mode_refresh after each event */
	mu_check(seen.value[3] == 0); /* nothing else was picked */
	mu_check(seen.flag[0]);
	mu_check(seen.flag[1]);
	mu_check(seen.end == Success);
	mu_check(!seen.active[1]);
}

MU_TEST(modedemo_macro_opens_selects_keys_and_quits_through_do_menuloop)
{
	mu_check(begin(false));

	/* Record: the keys typed into the running mode. */
	reset_seen();
	install_driver(&key_lib, loop_keys);
	key_gate = session_idle;
	qstart_macro();
	mu_check(icb.macro_mode == MAKE_MACRO);
	mu_check(run_modedemo(body_loop) >= Success);
	mu_check(keys_left != NULL && *keys_left == '\0');
	close_macro();
	remove_driver();
	mu_check(sessions == 1);
	check_loop_result();

	/* Play it back: every input of the session comes from the macro. */
	reset_seen();
	install_driver(&playback_lib, NULL);
	quse_macro();
	mu_check(icb.macro_mode == USE_MACRO);
	mu_check(run_modedemo(body_loop) >= Success);
	close_macro();
	remove_driver();
	mu_check(sessions == 1);
	mu_check(live_session_polls == 0);
	check_loop_result();
	mu_check(!smode_active());
}

/*----------------------------------------------------------------------------
 * Items, through dispatch
 *--------------------------------------------------------------------------*/

static void body_fail(PocoActivation* activation, int session)
{
	(void)session;
	seen.begin = smode_begin(activation);
	seen.dispatch[0] = smode_dispatch_menu(ITEM_FAIL);
	seen.closing[0] = smode_closing();
	seen.active[0] = smode_active();
	seen.dispatch[1] = smode_dispatch_menu(ITEM_CHECKED); /* closing: ignored */
	seen.value[0] = global_int(activation, "checked");
	seen.end = smode_end();
	seen.active[1] = smode_active();
}

MU_TEST(modedemo_fail_item_reports_and_closes_the_session)
{
	mu_check(begin(true));
	reset_seen();
	run_modedemo(body_fail);
	mu_check(sessions == 1);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] < Success);
	mu_check(seen.dispatch[0] != Err_abort);
	mu_check(seen.closing[0]);
	mu_check(seen.active[0]);
	mu_check(seen.dispatch[1] == Success);
	mu_check(seen.value[0] == 0);
	mu_check(seen.end == Err_reported); /* reported by the run path */
	mu_check(!seen.active[1]);
}

static void body_ask(PocoActivation* activation, int session)
{
	(void)session;
	seen.begin = smode_begin(activation);
	seen.dispatch[0] = smode_dispatch_menu(ITEM_ASK);
	seen.active[0] = smode_active();
	seen.closing[0] = smode_closing();
	seen.value[0] = global_int(activation, "asked");
	seen.value[1] = global_int(activation, "refreshes");
	seen.flag[0] = strstr(smode_panel_status(), "ask 2") != NULL;
	seen.end = smode_end();
}

MU_TEST(modedemo_ask_item_runs_a_qmenu_inside_a_callback)
{
	mu_check(begin(false));
	reset_seen();
	/* "2" picks the second colour once the Qmenu is up. */
	install_driver(&key_lib, "2");
	key_gate = requester_up;
	mu_check(run_modedemo(body_ask) >= Success);
	mu_check(keys_left != NULL && *keys_left == '\0');
	remove_driver();
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.active[0]);
	mu_check(!seen.closing[0]);
	mu_check(seen.value[0] == 2); /* Green */
	mu_check(seen.value[1] >= 1);
	mu_check(seen.flag[0]);
	mu_check(seen.end == Success);
}

static void body_restart(PocoActivation* activation, int session)
{
	if (session > 1) {
		return;
	}
	seen.begin = smode_begin(activation);
	seen.value[session] = global_int(activation, "restarted");
	if (session == 0) {
		seen.dispatch[0] = smode_dispatch_menu(ITEM_RESTART);
		seen.closing[0] = smode_closing();
	}
	seen.end = smode_end();
}

MU_TEST(modedemo_restart_item_reenters_with_argv1)
{
	mu_check(begin(true));
	reset_seen();
	mu_check(run_modedemo(body_restart) >= Success);
	mu_check(sessions == 2);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.closing[0]);
	mu_check(seen.value[0] == 0); /* first run: main(1, ...) */
	mu_check(seen.value[1] == 1); /* again: main(2, {script, "again"}) */
	mu_check(seen.end == Success);
	mu_check(!smode_active());
}

static void body_guarded(PocoActivation* activation, int session)
{
	(void)session;
	seen.begin = smode_begin(activation);
	seen.value[0] = smode_forbidden_count();
	seen.dispatch[0] = smode_dispatch_menu(ITEM_GUARDED);
	seen.value[1] = smode_forbidden_count();
	seen.flag[0] = strcmp(smode_forbidden_last(), "SetFrameCount") == 0;
	seen.value[2] = global_int(activation, "guarded");
	seen.value[3] = undo_fixture_frame_count();
	seen.flag[1] = strstr(smode_panel_status(), "refused") != NULL;
	seen.active[0] = smode_active();
	seen.closing[0] = smode_closing();
	/* The session goes on. */
	seen.dispatch[1] = smode_dispatch_menu(ITEM_CHECKED);
	seen.value[4] = global_int(activation, "checked");
	seen.end = smode_end();
}

MU_TEST(modedemo_guarded_item_is_refused_and_the_session_continues)
{
	mu_check(begin(true));
	reset_seen();
	mu_check(run_modedemo(body_guarded) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] == Err_abort); /* stopped as by the abort key */
	mu_check(seen.value[1] == seen.value[0] + 1);
	mu_check(seen.flag[0]);
	mu_check(seen.value[2] == 0); /* nothing after the refused call ran */
	mu_check(seen.value[3] == FIXTURE_FRAMES);
	mu_check(seen.flag[1]);
	mu_check(seen.active[0]);
	mu_check(!seen.closing[0]);
	mu_check(seen.dispatch[1] == Success);
	mu_check(seen.value[4] == 1);
	mu_check(seen.end == Success);
}

/*----------------------------------------------------------------------------
 * The marker
 *--------------------------------------------------------------------------*/

static Raster* scr(void)
{
	return (Raster*)vb.screen->viscel;
}

static UBYTE cls_at(int x, int y)
{
	const UBYTE* plane = pj_tagrast_class_plane(scr());

	return plane == NULL ? 0xff : plane[(size_t)y * scr()->hw.bm.bpr + x];
}

static UBYTE idx_at(int x, int y)
{
	return scr()->hw.bm.bp[0][(size_t)y * scr()->hw.bm.bpr + x];
}

static int marker_x, marker_y;

/* The marker's middle is menu red, UI class. */
static bool marker_ok(void)
{
	int x = marker_x + 4;
	int y = marker_y + 4;

	return cls_at(x, y) == PJ_CLASS_UI && idx_at(x, y) == FIRST_MUCOLOR + MC_RED &&
		   cls_at(marker_x - 1, marker_y - 1) == PJ_CLASS_UI &&
		   idx_at(marker_x - 1, marker_y - 1) == FIRST_MUCOLOR + MC_BRIGHT;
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

static Rgb3 saved_ctab[COLORS];

static void use_palette(const Rgb3* ctab)
{
	memcpy(vb.pencel->cmap->ctab, ctab, COLORS * sizeof(Rgb3));
	if (vb.screen->wndo.cmap != vb.pencel->cmap) {
		pj_cmap_copy(vb.pencel->cmap, vb.screen->wndo.cmap);
	}
	see_cmap();
}

/* With the menu bar and panel up: the marker is still there, under the
 * picture's palette and under an all-black one. */
static void probe_marker(void)
{
	static Rgb3 black[COLORS];

	seen.flag[2] = marker_ok();
	dump_png("modedemo_default");
	memcpy(saved_ctab, vb.pencel->cmap->ctab, sizeof(saved_ctab));
	use_palette(black);
	seen.flag[3] = marker_ok();
	dump_png("modedemo_black");
	use_palette(saved_ctab);
}

/* The Demo pull-down is open, Checked on. */
static void probe_pull(void)
{
	Pull* item = find_item(smode_pull(), ITEM_CHECKED);

	seen.flag[5] = item != NULL && ((char*)item->data)[0] == '*';
	seen.flag[6] = marker_ok();
	dump_png("modedemo_pull");
}

static void body_marker(PocoActivation* activation, int session)
{
	(void)session;
	seen.begin = smode_begin(activation);
	marker_x = global_int(activation, "marker_x");
	marker_y = global_int(activation, "marker_y");
	seen.flag[0] = marker_x > 0 && marker_y > 0 && marker_x + 8 <= scr()->width;
	seen.flag[1] = seen.flag[0] && marker_ok();
	/* The physical screen is not the picture here: the marker is not in
	 * the frame. */
	seen.flag[4] = (void*)vb.pencel != (void*)vb.screen;
	key_probe = probe_marker;
	last_probe = probe_pull;
	seen.loop = smode_menu_loop();
	seen.value[0] = global_int(activation, "checked");
	seen.end = smode_end();
}

MU_TEST(modedemo_marker_is_ui_class_on_the_physical_screen)
{
	mu_check(begin(false));
	reset_seen();
	/* Once the probe has looked: Checked, then the Demo pull-down is opened
	 * again and looked at, and Quit. */
	install_driver(&key_lib, "dcdq");
	key_gate = session_idle;
	mu_check(run_modedemo(body_marker) >= Success);
	remove_driver();
	mu_check(seen.begin == Success);
	mu_check(seen.flag[4]);
	mu_check(seen.flag[0]);
	mu_check(seen.flag[1]);
	mu_check(seen.flag[2]);
	mu_check(seen.flag[3]);
	mu_check(seen.flag[5]);
	mu_check(seen.flag[6]);
	mu_check(seen.value[0] == 1);
	mu_check(seen.loop == Success);
	mu_check(seen.end == Success);
	mu_check(pj_class_current() == PJ_CLASS_PIC);
}

/*----------------------------------------------------------------------------
 * Escape
 *--------------------------------------------------------------------------*/

static void body_escape(PocoActivation* activation, int session)
{
	(void)session;
	seen.begin = smode_begin(activation);
	seen.loop = smode_menu_loop();
	seen.closing[0] = smode_closing();
	seen.end = smode_end();
	seen.active[0] = smode_active();
}

MU_TEST(escape_while_idle_closes_the_session_with_err_abort)
{
	static const char escape[] = {ESCKEY, '\0'};

	mu_check(begin(false)); /* the menu loop needs the input screen */
	reset_seen();
	install_driver(&key_lib, escape);
	key_gate = session_idle;
	run_modedemo(body_escape);
	mu_check(keys_left != NULL && *keys_left == '\0');
	remove_driver();
	mu_check(seen.begin == Success);
	mu_check(seen.loop == Err_abort);
	mu_check(seen.closing[0]);
	mu_check(seen.end == Err_abort);
	mu_check(!seen.active[0]);
}

/*----------------------------------------------------------------------------
 * The panel's title
 *--------------------------------------------------------------------------*/

static char title_seen[64];
static char status_seen[128];

static void probe_title(void)
{
	snprintf(title_seen, sizeof(title_seen), "%s", smode_panel_title_shown());
	snprintf(status_seen, sizeof(status_seen), "%s", smode_panel_status_shown());
}

static void body_title(PocoActivation* activation, int session)
{
	(void)session;
	seen.begin = smode_begin(activation);
	key_probe = probe_title;
	seen.loop = smode_menu_loop();
	seen.end = smode_end();
}

static void run_for_title(const char* title)
{
	title_seen[0] = '\0';
	status_seen[0] = '\0';
	title_override = title;
	install_driver(&key_lib, "dq");
	key_gate = session_idle;
	run_modedemo(body_title);
	remove_driver();
	title_override = NULL;
	hello_override = NULL;
}

/* The status line: modedemo's greeting shows in full; text too long for the
 * slot is cut short with "...". */
MU_TEST(panel_status_shows_modedemo_greeting_in_full_and_cuts_a_long_one_with_an_ellipsis)
{
	static const char longer[] =
		"A status line much longer than the slot after the buttons can hold at all";
	size_t n;

	mu_check(begin(false)); /* the menu loop needs the input screen */
	reset_seen();
	run_for_title(NULL);
	mu_check(seen.begin == Success);
	mu_check(strcmp(status_seen, "Try the Demo menu, buttons, X key") == 0);

	reset_seen();
	hello_override = longer;
	run_for_title(NULL);
	mu_check(seen.begin == Success);
	n = strlen(status_seen);
	mu_check(n > 3 && n < sizeof(longer) - 1);
	mu_check(strcmp(status_seen + n - 3, "...") == 0);
	mu_check(strncmp(status_seen, longer, n - 3) == 0);
}

MU_TEST(panel_title_shows_mode_demo_in_full_and_cuts_a_long_one_with_an_ellipsis)
{
	static const char longer[] = "A Much Longer Mode Title";
	size_t n;

	mu_check(begin(false)); /* the menu loop needs the input screen */
	reset_seen();
	run_for_title(NULL); /* modedemo.mu's own: "Mode Demo" */
	mu_check(seen.begin == Success);
	mu_check(strcmp(smode_panel_title(), "") == 0); /* freed with the session */
	mu_check(strcmp(title_seen, "Mode Demo") == 0);

	reset_seen();
	run_for_title(longer);
	mu_check(seen.begin == Success);
	n = strlen(title_seen);
	mu_check(n > 3 && n < sizeof(longer) - 1);
	mu_check(strcmp(title_seen + n - 3, "...") == 0);
	mu_check(strncmp(title_seen, longer, n - 3) == 0);
}

/*----------------------------------------------------------------------------
 * Zoom
 *--------------------------------------------------------------------------*/

typedef struct {
	BYTE open;
	SHORT scale;
	SHORT zwinw, zwinh, zwincentx, zwincenty, zcentx, zcenty;
	Rectangle zrect;
} Zoom_state;

static void zoom_state(Zoom_state* z)
{
	memset(z, 0, sizeof(*z));
	z->open = vs.zoom_open;
	z->scale = vs.zoomscale;
	z->zwinw = vs.zwinw;
	z->zwinh = vs.zwinh;
	z->zwincentx = vs.zwincentx;
	z->zwincenty = vs.zwincenty;
	z->zcentx = vs.zcentx;
	z->zcenty = vs.zcenty;
	z->zrect = vl.zrect;
}

static Zoom_state zoom_in_session;

static void body_zoom(PocoActivation* activation, int session)
{
	(void)session;
	seen.begin = smode_begin(activation);
	zoom_state(&zoom_in_session);
	seen.end = smode_end();
}

/* The zoom window open (as startup opens a saved one, not by set_zoom's
 * rubber band): a session closes it and puts it back as it was. */
MU_TEST(session_closes_an_open_zoom_window_and_reopens_it_as_it_was)
{
	Zoom_state before;
	Zoom_state after;

	mu_check(begin(false)); /* opening the zoom window needs the screen */
	reset_seen();
	vs.zoomscale = 4;
	vs.zcentx = vs.zcenty = 0x4000; /* scaled: the middle of the picture */
	vl.zwinw = 96;
	vl.zwinh = 64;
	vl.zwincent.x = 80;
	vl.zwincent.y = 60;
	vs.zoom_open = 1;
	init_zoom();
	zoom_state(&before);
	mu_check(before.open);
	mu_check(before.zrect.width > 0 && before.zrect.height > 0);

	run_modedemo(body_zoom);
	zoom_state(&after);
	mu_check(seen.begin == Success);
	mu_check(seen.end == Success);
	mu_check(!zoom_in_session.open);
	mu_check(memcmp(&before, &after, sizeof(before)) == 0);

	close_zwinmenu();
}

MU_TEST_SUITE(smode_fullloop_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(modedemo_macro_opens_selects_keys_and_quits_through_do_menuloop);
	MU_RUN_TEST(modedemo_fail_item_reports_and_closes_the_session);
	MU_RUN_TEST(modedemo_ask_item_runs_a_qmenu_inside_a_callback);
	MU_RUN_TEST(modedemo_restart_item_reenters_with_argv1);
	MU_RUN_TEST(modedemo_guarded_item_is_refused_and_the_session_continues);
	MU_RUN_TEST(modedemo_marker_is_ui_class_on_the_physical_screen);
	MU_RUN_TEST(escape_while_idle_closes_the_session_with_err_abort);
	MU_RUN_TEST(panel_title_shows_mode_demo_in_full_and_cuts_a_long_one_with_an_ellipsis);
	MU_RUN_TEST(session_closes_an_open_zoom_window_and_reopens_it_as_it_was);
	MU_RUN_TEST(panel_status_shows_modedemo_greeting_in_full_and_cuts_a_long_one_with_an_ellipsis);
}

int main(void)
{
	MU_RUN_SUITE(smode_fullloop_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
