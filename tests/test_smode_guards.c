/* test_smode_guards.c - while a script mode's session is open the builtins
 * that would restructure the flic, run another program or open an editor
 * of their own are refused, the host's editors stay shut, and the frame
 * builtins and the palette and tool requesters still work. */

#define INPUT_INTERNALS

#include "minunit.h"

#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include <poco/poco.h>

#include "a3d.h"
#include "celmenu.h"
#include "cmap.h"
#include "idriver.h"
#include "input.h"
#include "jimk.h"
#include "menus.h"
#include "options.h"
#include "palmenu.h"
#include "smode.h"
#include "timemenu.h"
#include "title.h"
#include "tween.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "qpoco.h"

#define FIXTURE_FRAMES 3

static void* quiet_token;
static bool quiet;

static void remove_driver(void);

static void test_setup(void)
{
}

static void test_teardown(void)
{
	remove_driver();
	smode_set_runner(NULL, NULL);
	if (quiet) {
		undo_fixture_errors_to_stderr(false, quiet_token);
		quiet_token = NULL;
		quiet = false;
	}
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(FIXTURE_FRAMES) < 0) {
		return 0;
	}
	if (!quiet) {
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

static bool file_holds(const char* path, const char* text)
{
	char buf[256];
	size_t n;
	FILE* f = fopen(path, "r");

	if (f == NULL) {
		return false;
	}
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';
	return strcmp(buf, text) == 0;
}

/* A script and the companion .mu its mode needs: "Pull <mode>" with
 * items 101-103. */
static int write_mode_script(const char* name, const char* mode, const char* text)
{
	char path[1024];
	char mu[1024];
	char body[512];
	char* dot;

	fixture_path(path, sizeof(path), name);
	if (write_file(path, text) < 0) {
		return -1;
	}
	snprintf(mu, sizeof(mu), "%s", path);
	if ((dot = strrchr(mu, '.')) != NULL) {
		*dot = '\0';
	}
	strncat(mu, ".mu", sizeof(mu) - strlen(mu) - 1);
	snprintf(
		body, sizeof(body),
		"Pull %s\n{\n\"Mode\",100\n\t{\n\t\"One\",101\n\t\"Two\",102\n\t\"Three\",103\n\t}\n}\n",
		mode);
	return write_file(mu, body);
}

static Errcode run_script(const char* name)
{
	char path[1024];

	fixture_path(path, sizeof(path), name);
	return qrun_pocofile(path, false);
}

typedef void (*Session_body)(PocoActivation* activation);

static Session_body session_body;
static int sessions;

static Errcode run_body(PocoActivation* activation, void* data)
{
	(void)data;
	++sessions;
	if (session_body != NULL) {
		session_body(activation);
	}
	return Success;
}

static Errcode run_session_script(const char* name, const char* mode, const char* text,
								  Session_body body)
{
	if (write_mode_script(name, mode, text) < 0) {
		return Err_create;
	}
	session_body = body;
	sessions = 0;
	smode_set_runner(run_body, NULL);
	return run_script(name);
}

static int global_int(PocoActivation* activation, const char* name)
{
	PocoCallbackValue value = poco_activation_get_global(activation, name);

	return value.kind == POCO_CALLBACK_VALUE_INT ? value.value.int_value : -999;
}

/*----------------------------------------------------------------------------
 * An input driver that asks every loop it finds to close: Escape on every
 * other poll, and the open menu group closed after a few polls.  It counts
 * the polls: none means nothing waited for input.
 *--------------------------------------------------------------------------*/

typedef void (*Poll_probe)(void);

static LONG drv_pos[3], drv_min[3], drv_max[3], drv_clipmax[3];
static UBYTE drv_flags[3];
static Idriver close_drv;
static Idriver* saved_drv;
static LONG saved_p[2], saved_q[2];
static bool driver_installed;
static void* saved_input_screen;
static int polls;
static Poll_probe poll_probe;

static Errcode close_input(Idriver* idr)
{
	Mugroup* group;

	++polls;
	if (poll_probe != NULL) {
		poll_probe();
	}
	idr->buttons = 0;
	idr->key_code = (polls & 1) ? ESCKEY : 0;
	if (polls > 4 && vb.screen != NULL && (group = curr_group(vb.screen)) != NULL) {
		close_group_code(group, Err_abort);
	}
	return Success;
}

static Idr_library close_lib = {NULL, NULL, close_input, NULL};

static void install_driver(void)
{
	int i;

	memset(&close_drv, 0, sizeof(close_drv));
	close_drv.lib = &close_lib;
	close_drv.channel_count = 2;
	close_drv.does_keys = 1;
	close_drv.pos = drv_pos;
	close_drv.min = drv_min;
	close_drv.max = drv_max;
	close_drv.clipmax = drv_clipmax;
	close_drv.flags = drv_flags;
	for (i = 0; i < 2; i++) {
		drv_min[i] = 0;
		drv_max[i] = drv_clipmax[i] = 4000;
		drv_pos[i] = 2;
		saved_p[i] = icb.p[i];
		saved_q[i] = icb.q[i];
		icb.p[i] = icb.q[i] = 1;
	}
	saved_drv = icb.idriver;
	icb.idriver = &close_drv;
	/* Menus read input through the input screen the quiet fixture took
	 * away; give it back while the driver answers them. */
	saved_input_screen = icb.input_screen;
	if (quiet && quiet_token != NULL) {
		icb.input_screen = quiet_token;
	}
	driver_installed = true;
	poll_probe = NULL;
	polls = 0;
}

static void remove_driver(void)
{
	int i;

	if (!driver_installed) {
		return;
	}
	icb.idriver = saved_drv;
	icb.input_screen = saved_input_screen;
	for (i = 0; i < 2; i++) {
		icb.p[i] = saved_p[i];
		icb.q[i] = saved_q[i];
	}
	driver_installed = false;
	poll_probe = NULL;
}

/*----------------------------------------------------------------------------
 * The guarded builtins
 *--------------------------------------------------------------------------*/

typedef struct {
	const char* name;   /* as po_smode_forbidden reports it */
	const char* call;   /* a statement calling it; flic is a path, w and h the size */
	bool waits;         /* outside, it waits for input (closed by the driver) */
	const char* inside; /* the call to refuse, if not the same */
} Guarded;

/* Every builtin the audit (nodes/n-03-04.audit.md) guards. */
static const Guarded guarded[] = {
	{"PocoChainTo", "PocoChainTo(NULL);", false, NULL},
	{"system", "system(\"\");", false, NULL},
	{"NewFlic", "NewFlic();", false, NULL},
	{"Reset", "Reset();", false, NULL},
	{"ResizeReset", "ResizeReset(w, h);", false, NULL},
	{"LoadFlic", "SaveFlic(flic);\n\tLoadFlic(flic);", false, "LoadFlic(flic);"},
	{"SaveFlic", "SaveFlic(flic);", false, NULL},
	{"SetFrameCount", "SetFrameCount(5);", false, NULL},
	{"InsertFrames", "InsertFrames(1);", false, NULL},
	{"DeleteFrames", "DeleteFrames(1);", false, NULL},
	{"PlayFlic", "PlayFlic(1);", false, NULL},
	{"OverTime", "OverTime(effect, NULL);", true, NULL},
	{"OverAll", "OverAll(effect, NULL);", false, NULL},
	{"OverSegment", "OverSegment(effect, NULL);", false, NULL},
	{"TitleEdit", "TitleEdit();", true, NULL},
	{"TitleRender", "TitleRender();", false, NULL},
	{"OptToSegment", "OptToSegment(0, 1);", false, NULL},
	{"OptToAll", "OptToAll();", false, NULL},
	{"SetMultiFrame", "SetMultiFrame(1);\n\tSetMultiFrame(0);", false, "SetMultiFrame(1);"},
};

static const char* inside_call(const Guarded* g)
{
	return g->inside != NULL ? g->inside : g->call;
}

static struct {
	Errcode begin;
	Errcode dispatch;
	Errcode end;
	bool active_after;
	int outside_after;
	int inside_before;
	int inside_after;
	int forbidden_before;
	int forbidden_after;
	char forbidden_name[64];
	int frames_before, frames_after;
	int width_before, width_after;
	int height_before, height_after;
} row;

static void body_guarded(PocoActivation* activation)
{
	row.begin = smode_begin(activation);
	row.outside_after = global_int(activation, "outside_after");
	row.frames_before = undo_fixture_frame_count();
	row.width_before = vb.pencel->width;
	row.height_before = vb.pencel->height;
	row.forbidden_before = smode_forbidden_count();
	row.dispatch = smode_dispatch_menu(101);
	row.forbidden_after = smode_forbidden_count();
	strncpy(row.forbidden_name, smode_forbidden_last(), sizeof(row.forbidden_name) - 1);
	row.active_after = smode_active();
	row.inside_before = global_int(activation, "inside_before");
	row.inside_after = global_int(activation, "inside_after");
	row.frames_after = undo_fixture_frame_count();
	row.width_after = vb.pencel->width;
	row.height_after = vb.pencel->height;
	row.end = smode_end();
}

MU_TEST(each_structural_builtin_fails_inside_a_session_and_works_outside)
{
	char flic[1024];
	char text[4096];
	char failed[1024] = "";
	size_t i;
	int forbidden_before_main;
	Errcode run;

	for (i = 0; i < Array_els(guarded); ++i) {
		const Guarded* g = &guarded[i];

		mu_check(begin());
		memset(&row, 0, sizeof(row));
		fixture_path(flic, sizeof(flic), "guard.flc");
		snprintf(text, sizeof(text),
				 "int outside_after, inside_before, inside_after;\n"
				 "char flic[] = \"%s\";\n"
				 "ErrCode effect(double time, void *data)\n{\n\treturn 0;\n}\n"
				 "void mode_enter(void)\n{\n}\n"
				 "void mode_menu(int id)\n{\n"
				 "\tint w, h;\n"
				 "\tGetSize(&w, &h);\n"
				 "\tinside_before = 1;\n"
				 "\t%s\n"
				 "\tinside_after = 1;\n}\n"
				 "void main(void)\n{\n"
				 "\tint w, h;\n"
				 "\tGetSize(&w, &h);\n"
				 "\t%s\n"
				 "\toutside_after = 1;\n"
				 "\tEnterMode(\"guard\", 0);\n}\n",
				 flic, inside_call(g), g->call);
		if (g->waits) {
			install_driver();
		}
		forbidden_before_main = smode_forbidden_count();
		run = run_session_script("guard.poc", "guard", text, body_guarded);
		remove_driver();

		/* Outside: main ran the builtin and went on to EnterMode. */
		if (run < Success || sessions != 1 || row.begin != Success || row.outside_after != 1 ||
			row.forbidden_before != forbidden_before_main) {
			fprintf(stderr, "%s: not allowed outside a session (run %d, sessions %d)\n", g->name,
					(int)run, sessions);
			strncat(failed, g->name, sizeof(failed) - strlen(failed) - 2);
			strcat(failed, " ");
			continue;
		}
		/* Inside: refused once, by name, the callback stopped (as an abort,
		 * so the session went on) and nothing about the flic changed. */
		if (row.dispatch != Err_abort || row.forbidden_after != row.forbidden_before + 1 ||
			strcmp(row.forbidden_name, g->name) != 0 || !row.active_after ||
			row.inside_before != 1 || row.inside_after != 0 ||
			row.frames_after != row.frames_before || row.width_after != row.width_before ||
			row.height_after != row.height_before || row.end != Success) {
			fprintf(stderr, "%s: not refused inside a session (dispatch %d, reports %d)\n", g->name,
					(int)row.dispatch, row.forbidden_after - row.forbidden_before);
			strncat(failed, g->name, sizeof(failed) - strlen(failed) - 2);
			strcat(failed, " ");
		}
	}
	if (failed[0] != '\0') {
		fprintf(stderr, "guards failing: %s\n", failed);
	}
	mu_check(failed[0] == '\0');
}

MU_TEST(chainto_after_entermode_request_is_refused)
{
	char next[1024];
	char marker[1024];
	char text[2048];
	int before;

	mu_check(begin());
	fixture_path(marker, sizeof(marker), "chained.txt");
	fixture_path(next, sizeof(next), "next.poc");
	snprintf(text, sizeof(text),
			 "void main(void)\n{\n"
			 "\tFILE *f = fopen(\"%s\", \"w\");\n"
			 "\tfprintf(f, \"ran\");\n"
			 "\tfclose(f);\n"
			 "}\n",
			 marker);
	mu_check(write_file(next, text) == 0);

	before = smode_forbidden_count();
	snprintf(text, sizeof(text),
			 "void mode_enter(void)\n{\n}\n"
			 "void mode_menu(int id)\n{\n}\n"
			 "void main(void)\n{\n"
			 "\tEnterMode(\"chain\", 0);\n"
			 "\tPocoChainTo(\"%s\");\n"
			 "}\n",
			 next);
	run_session_script("chain.poc", "chain", text, NULL);
	mu_check(!file_holds(marker, "ran"));
	mu_check(smode_forbidden_count() == before + 1);
	mu_check(strcmp(smode_forbidden_last(), "PocoChainTo") == 0);
	mu_check(sessions == 0); /* main stopped there */
	mu_check(!smode_active());
	mu_check(!smode_requested());

	/* system() is refused the same way. */
	before = smode_forbidden_count();
	run_session_script("sys.poc", "sys",
					   "void mode_enter(void)\n{\n}\n"
					   "void mode_menu(int id)\n{\n}\n"
					   "void main(void)\n{\n"
					   "\tEnterMode(\"sys\", 0);\n"
					   "\tsystem(\"\");\n"
					   "}\n",
					   NULL);
	mu_check(smode_forbidden_count() == before + 1);
	mu_check(strcmp(smode_forbidden_last(), "system") == 0);
	mu_check(sessions == 0);

	/* Without a request the chain still runs. */
	snprintf(text, sizeof(text), "void main(void)\n{\n\tPocoChainTo(\"%s\");\n}\n", next);
	mu_check(write_file(marker, "") == 0);
	mu_check(write_mode_script("plain.poc", "plain", text) == 0);
	mu_check(run_script("plain.poc") >= Success);
	mu_check(file_holds(marker, "ran"));
}

static struct {
	Errcode begin;
	Errcode dispatch[3];
	int frame[3];
	int dirty[3];
	int refreshes[3];
	int reports;
} frames;

static void body_frames(PocoActivation* activation)
{
	int before = smode_forbidden_count();
	int i;

	int refreshes;

	frames.begin = smode_begin(activation);
	undo_fixture_seek(0);
	refreshes = global_int(activation, "refreshes");
	for (i = 0; i < 3; ++i) {
		frames.dispatch[i] = smode_dispatch_menu(101 + i);
		frames.frame[i] = undo_fixture_frame();
		frames.dirty[i] = global_int(activation, "last_dirty");
		/* mode_refresh calls made for this event */
		frames.refreshes[i] = global_int(activation, "refreshes") - refreshes;
		refreshes += frames.refreshes[i];
	}
	frames.reports = smode_forbidden_count() - before;
	smode_end();
}

MU_TEST(setframe_inside_a_session_is_allowed_and_sets_dirty_frame)
{
	mu_check(begin());
	memset(&frames, 0, sizeof(frames));
	mu_check(run_session_script("frames.poc", "frames",
								"int last_dirty, refreshes;\n"
								"void mode_enter(void)\n{\n}\n"
								"void mode_menu(int id)\n{\n"
								"\tif (id == 101)\n\t\tSetFrame(2);\n"
								"\tif (id == 102)\n\t\tBackFrame();\n"
								"\tif (id == 103)\n\t\tNextFrame();\n}\n"
								"void mode_refresh(int dirty)\n{\n"
								"\trefreshes = refreshes + 1;\n"
								"\tlast_dirty = dirty;\n}\n"
								"void main(void)\n{\n\tEnterMode(\"frames\", 0);\n}\n",
								body_frames) >= Success);
	mu_check(sessions == 1);
	mu_check(frames.begin == Success);
	mu_check(frames.reports == 0);

	mu_check(frames.dispatch[0] == Success);
	mu_check(frames.frame[0] == 2);
	mu_check((frames.dirty[0] & SMODE_DIRTY_FRAME) != 0);
	mu_check(frames.refreshes[0] == 1);

	mu_check(frames.dispatch[1] == Success);
	mu_check(frames.frame[1] == 1);
	mu_check((frames.dirty[1] & SMODE_DIRTY_FRAME) != 0);
	mu_check(frames.refreshes[1] == 1);

	mu_check(frames.dispatch[2] == Success);
	mu_check(frames.frame[2] == 2);
	mu_check((frames.dirty[2] & SMODE_DIRTY_FRAME) != 0);
	mu_check(frames.refreshes[2] == 1);
}

/*----------------------------------------------------------------------------
 * Host editors and requesters
 *--------------------------------------------------------------------------*/

#define EDITORS 5

static struct {
	Errcode begin;
	int polls[EDITORS];
	bool open_after[EDITORS];
	bool active_after[EDITORS];
	void* undoit_after[EDITORS];
	void* undoit_before;
} editors;

static void body_editors(PocoActivation* activation)
{
	int i;

	editors.begin = smode_begin(activation);
	editors.undoit_before = (void*)vl.undoit;
	install_driver();
	for (i = 0; i < EDITORS; ++i) {
		polls = 0;
		switch (i) {
			case 0:
				tween_menu(true);
				editors.open_after[i] = MENU_ISOPEN(&twe_menu);
				break;
			case 1:
				go_ado();
				editors.open_after[i] = MENU_ISOPEN(&a3d_menu);
				break;
			case 2:
				go_cel_menu();
				editors.open_after[i] = MENU_ISOPEN(&cel_menu);
				break;
			case 3:
				do_time_menu();
				editors.open_after[i] = MENU_ISOPEN(&tmu_menu);
				break;
			case 4:
				do_title_menu();
				editors.open_after[i] = false;
				break;
		}
		editors.polls[i] = polls;
		editors.active_after[i] = smode_active();
		editors.undoit_after[i] = (void*)vl.undoit;
	}
	remove_driver();
	smode_end();
}

MU_TEST(builtin_editors_return_immediately_while_a_session_is_open)
{
	static const char* names[EDITORS] = {"Tween", "Optics", "Anim Cel", "Frames", "Titles"};
	int i;

	mu_check(begin());
	memset(&editors, 0, sizeof(editors));
	mu_check(run_session_script("editors.poc", "editors",
								"void mode_enter(void)\n{\n}\n"
								"void mode_menu(int id)\n{\n}\n"
								"void main(void)\n{\n\tEnterMode(\"editors\", 0);\n}\n",
								body_editors) >= Success);
	mu_check(editors.begin == Success);
	for (i = 0; i < EDITORS; ++i) {
		if (editors.polls[i] != 0) {
			fprintf(stderr, "%s opened inside a session (%d polls)\n", names[i], editors.polls[i]);
		}
		mu_check(editors.polls[i] == 0);
		mu_check(!editors.open_after[i]);
		mu_check(editors.active_after[i]);
		mu_check(editors.undoit_after[i] == editors.undoit_before);
	}
}

static Menuhdr* watched_menu;
static bool watched_open;

static void watch_menu(void)
{
	if (watched_menu != NULL && MENU_ISOPEN(watched_menu)) {
		watched_open = true;
	}
}

#define REQUESTERS 3

static struct {
	Errcode begin;
	int polls[REQUESTERS];
	bool seen_open[REQUESTERS];
	bool open_after[REQUESTERS];
	bool active_after[REQUESTERS];
} requesters;

static void body_requesters(PocoActivation* activation)
{
	int i;

	requesters.begin = smode_begin(activation);
	install_driver();
	poll_probe = watch_menu;
	for (i = 0; i < REQUESTERS; ++i) {
		polls = 0;
		watched_open = false;
		watched_menu = (i == 0) ? &palette_menu : &options_menu;
		switch (i) {
			case 0:
				palette();
				break;
			case 1:
				qtools();
				break;
			case 2:
				qinks();
				break;
		}
		requesters.polls[i] = polls;
		requesters.seen_open[i] = watched_open;
		requesters.open_after[i] = MENU_ISOPEN(watched_menu);
		requesters.active_after[i] = smode_active();
	}
	watched_menu = NULL;
	remove_driver();
	smode_end();
}

MU_TEST(palette_and_tools_requesters_still_open_in_a_session)
{
	int i;

	mu_check(begin());
	memset(&requesters, 0, sizeof(requesters));
	mu_check(run_session_script("reqs.poc", "reqs",
								"void mode_enter(void)\n{\n}\n"
								"void mode_menu(int id)\n{\n}\n"
								"void main(void)\n{\n\tEnterMode(\"reqs\", 0);\n}\n",
								body_requesters) >= Success);
	mu_check(requesters.begin == Success);
	for (i = 0; i < REQUESTERS; ++i) {
		mu_check(requesters.polls[i] > 0);
		mu_check(requesters.seen_open[i]);
		mu_check(!requesters.open_after[i]);
		mu_check(requesters.active_after[i]);
	}
}

static struct {
	Errcode begin;
	Errcode nested;
	bool active_after;
	bool nested_ran;
	char marker[1024];
	char nested_path[1024];
} nested;

static void body_nested(PocoActivation* activation)
{
	nested.begin = smode_begin(activation);
	nested.nested = qrun_pocofile(nested.nested_path, false);
	nested.nested_ran = file_holds(nested.marker, "ran");
	nested.active_after = smode_active();
	smode_end();
}

MU_TEST(nested_qrun_poco_is_refused_in_a_session)
{
	char text[2048];

	mu_check(begin());
	memset(&nested, 0, sizeof(nested));
	fixture_path(nested.marker, sizeof(nested.marker), "nested.txt");
	fixture_path(nested.nested_path, sizeof(nested.nested_path), "nested.poc");
	snprintf(text, sizeof(text),
			 "void main(void)\n{\n"
			 "\tFILE *f = fopen(\"%s\", \"w\");\n"
			 "\tfprintf(f, \"ran\");\n"
			 "\tfclose(f);\n"
			 "}\n",
			 nested.marker);
	mu_check(write_file(nested.nested_path, text) == 0);
	mu_check(run_session_script("outer.poc", "outer",
								"void mode_enter(void)\n{\n}\n"
								"void mode_menu(int id)\n{\n}\n"
								"void main(void)\n{\n\tEnterMode(\"outer\", 0);\n}\n",
								body_nested) >= Success);
	mu_check(nested.begin == Success);
	mu_check(nested.nested < Success);
	mu_check(!nested.nested_ran);
	mu_check(nested.active_after);

	/* Outside a session the same script runs. */
	mu_check(qrun_pocofile(nested.nested_path, false) >= Success);
	mu_check(file_holds(nested.marker, "ran"));
}

/* Error boxes give Animator's text (src/pjhigh/errtext.c), not libpoco's
 * standalone fallback, which this binary links unless vpcore asks for the
 * host's up front.  The box comes from a script's Qerror: a call from the
 * test's own object to get_errtext or softerr would pull in the host's by
 * itself and hide the difference. */
MU_TEST(error_text_is_animators_not_libpocos)
{
	char script[1024];
	char capture[1024];
	char text[1024];
	size_t n = 0;
	FILE* f;
	int saved;

	mu_check(begin()); /* error boxes print to stderr */
	fixture_path(script, sizeof(script), "errtext.poc");
	fixture_path(capture, sizeof(capture), "errtext.txt");
	if ((f = fopen(script, "w")) != NULL) {
		/* -11 is Err_bad_magic to Animator; -12, Err_abort, says nothing. */
		fputs("void main(void)\n{\n\tQerror(-11, \"probe\");\n\tQerror(-12, \"silent\");\n}\n", f);
		fclose(f);
	}
	fflush(stderr);
	saved = dup(2);
	mu_check(saved >= 0 && freopen(capture, "w", stderr) != NULL);
	qrun_pocofile(script, false);
	fflush(stderr);
	dup2(saved, 2);
	close(saved);
	if ((f = fopen(capture, "r")) != NULL) {
		n = fread(text, 1, sizeof(text) - 1, f);
		fclose(f);
	}
	text[n] = '\0';
	fputs(text, stderr);
	mu_check(strstr(text, "File is not correct type") != NULL);
	mu_check(strstr(text, "probe") != NULL);
	mu_check(strstr(text, "silent") == NULL);
	mu_check(strstr(text, "Error code") == NULL);
}

MU_TEST_SUITE(smode_guards_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(each_structural_builtin_fails_inside_a_session_and_works_outside);
	MU_RUN_TEST(chainto_after_entermode_request_is_refused);
	MU_RUN_TEST(setframe_inside_a_session_is_allowed_and_sets_dirty_frame);
	MU_RUN_TEST(builtin_editors_return_immediately_while_a_session_is_open);
	MU_RUN_TEST(palette_and_tools_requesters_still_open_in_a_session);
	MU_RUN_TEST(nested_qrun_poco_is_refused_in_a_session);
	MU_RUN_TEST(error_text_is_animators_not_libpocos);
}

int main(void)
{
	MU_RUN_SUITE(smode_guards_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
