/* test_smode_session.c - the interactive Poco run path keeps the activation
 * alive for a script mode: EnterMode() is honoured after main returns, the
 * script's library state survives into the session, ModeRestart() runs main
 * again, and a script that never calls EnterMode() runs as it always has. */

#include "minunit.h"

#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include <poco/poco.h>

#include "smode.h"
#include "timesels.h"
#include "tween.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "qpoco.h"

#define MAX_SESSIONS 4

/* The two callbacks every script mode has to define. */
#define MODE_CALLBACKS              \
	"void mode_enter(void)\n{\n}\n" \
	"void mode_menu(int id)\n{\n}\n"

typedef struct {
	int sessions;
	bool active[MAX_SESSIONS];
	char name[MAX_SESSIONS][SMODE_NAME_SIZE];
	unsigned flags[MAX_SESSIONS];
	int call_result[MAX_SESSIONS]; /* result of 'call', or -1 */
	int restarted[MAX_SESSIONS];   /* the script global 'restarted', or -1 */
	const char* call;              /* named function to call, or NULL */
	const char* call_first_only;   /* named function for the first session */
} Probe;

static Probe probe;
static void* quiet_token;

static Errcode probe_session(PocoActivation* activation, void* data)
{
	Probe* p = data;
	int ix = p->sessions++;
	const char* call;
	PocoCallbackValue value;

	if (ix >= MAX_SESSIONS) {
		return Err_too_big;
	}
	if (smode_begin(activation) < Success) {
		return Err_reported;
	}
	p->active[ix] = smode_active();
	strncpy(p->name[ix], smode_request_name(), SMODE_NAME_SIZE - 1);
	p->flags[ix] = smode_request_flags();
	value = poco_activation_get_global(activation, "restarted");
	p->restarted[ix] = value.kind == POCO_CALLBACK_VALUE_INT ? value.value.int_value : -1;
	p->call_result[ix] = -1;
	call = (ix == 0 && p->call_first_only != NULL) ? p->call_first_only : p->call;
	if (call != NULL) {
		PocoCall* pc = NULL;
		PocoCallbackValue result = {0};

		if (poco_call_begin(activation, call, &pc) == POCO_STATUS_OK &&
			poco_call_invoke(pc, &result) == POCO_STATUS_OK) {
			p->call_result[ix] =
				result.kind == POCO_CALLBACK_VALUE_INT ? result.value.int_value : 0;
		}
		poco_call_end(pc);
	}
	return smode_end();
}

static void test_setup(void)
{
	memset(&probe, 0, sizeof(probe));
	smode_set_runner(probe_session, &probe);
}

static void test_teardown(void)
{
	smode_set_runner(NULL, NULL);
	smode_set_abort_check(NULL, NULL);
	undo_fixture_errors_to_stderr(false, quiet_token);
	quiet_token = NULL;
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(2) < 0) {
		return 0;
	}
	quiet_token = undo_fixture_errors_to_stderr(true, NULL);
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

/* Write the companion .mu a mode needs (a one-item "Pull <mode>") next to
 * the script at path, for the mode the script's EnterMode() names. */
static int write_companion_mu(const char* path, const char* text)
{
	static const char marker[] = "EnterMode(\"";
	const char* start = strstr(text, marker);
	const char* end;
	char mu[1024];
	char body[256];
	char* dot;

	if (start == NULL) {
		return 0;
	}
	start += strlen(marker);
	if ((end = strchr(start, '"')) == NULL || end == start || end - start >= 64) {
		return 0;
	}
	snprintf(mu, sizeof(mu), "%s", path);
	if ((dot = strrchr(mu, '.')) != NULL) {
		*dot = '\0';
	}
	strncat(mu, ".mu", sizeof(mu) - strlen(mu) - 1);
	snprintf(body, sizeof(body), "Pull %.*s\n{\n\"Mode\",100\n\t{\n\t\"Item\",101\n\t}\n}\n",
			 (int)(end - start), start);
	return write_file(mu, body);
}

static Errcode run_script(const char* name, const char* text)
{
	char path[1024];

	fixture_path(path, sizeof(path), name);
	if (write_file(path, text) < 0 || write_companion_mu(path, text) < 0) {
		return Err_create;
	}
	return qrun_pocofile(path, false);
}

MU_TEST(script_without_entermode_runs_and_cleans_up_as_before)
{
	char out[1024];
	char text[2048];

	mu_check(begin());
	fixture_path(out, sizeof(out), "left_open.txt");
	/* The file is never closed by the script: library cleanup at the end of
	 * the run is what closes (and flushes) it. */
	snprintf(text, sizeof(text),
			 "void main(void)\n{\n"
			 "\tFILE *f = fopen(\"%s\", \"w\");\n"
			 "\tchar *buf = malloc(64);\n"
			 "\tfprintf(f, \"written\");\n"
			 "}\n",
			 out);
	mu_check(run_script("plain.poc", text) >= Success);
	mu_check(file_holds(out, "written"));
	mu_check(probe.sessions == 0);
	mu_check(!smode_active());
	mu_check(!smode_requested());
}

MU_TEST(entermode_request_is_seen_by_the_host_after_main_returns)
{
	mu_check(begin());
	mu_check(run_script("request.poc", "int restarted;\n" MODE_CALLBACKS "void main(void)\n{\n"
									   "\tif (InMode()) return;\n"
									   "\tEnterMode(\"demo\", 1);\n"
									   "}\n") >= Success);
	mu_check(probe.sessions == 1);
	mu_check(probe.active[0]);
	mu_check(strcmp(probe.name[0], "demo") == 0);
	mu_check(probe.flags[0] == 1);
	/* The request is consumed with the session. */
	mu_check(!smode_active());
	mu_check(!smode_requested());
}

MU_TEST(entermode_rejects_a_bad_request)
{
	mu_check(begin());
	mu_check(run_script("bad.poc",
						"void main(void)\n{\n"
						"\tif (EnterMode(\"\", 0) >= 0) return;\n"
						"\tif (EnterMode(\"m\", 0x100) >= 0) return;\n"
						"}\n") >= Success);
	mu_check(probe.sessions == 0);
}

MU_TEST(entermode_in_a_failed_main_starts_no_session)
{
	mu_check(begin());
	mu_check(run_script("fails.poc",
						"void main(void)\n{\n"
						"\tint *p = NULL;\n"
						"\tEnterMode(\"demo\", 0);\n"
						"\t*p = 1;\n"
						"}\n") < Success);
	mu_check(probe.sessions == 0);
	mu_check(!smode_active());
	mu_check(!smode_requested());
}

MU_TEST(script_malloc_from_main_is_alive_when_the_session_starts)
{
	mu_check(begin());
	probe.call = "check";
	mu_check(run_script("alive.poc", "char *buf;\n" MODE_CALLBACKS "int check(void)\n{\n"
									 "\tif (buf == NULL || strcmp(buf, \"kept\") != 0) return 0;\n"
									 "\tstrcpy(buf, \"used\");\n"
									 "\tif (strcmp(buf, \"used\") != 0) return 0;\n"
									 "\treturn 7;\n"
									 "}\n"
									 "void main(void)\n{\n"
									 "\tbuf = malloc(32);\n"
									 "\tstrcpy(buf, \"kept\");\n"
									 "\tEnterMode(\"alive\", 0);\n"
									 "}\n") >= Success);
	mu_check(probe.sessions == 1);
	mu_check(probe.call_result[0] == 7);
}

MU_TEST(mode_restart_runs_main_again_with_argv1)
{
	mu_check(begin());
	probe.call_first_only = "again";
	mu_check(run_script("restart.poc", "int restarted;\n" MODE_CALLBACKS "int again(void)\n{\n"
									   "\tModeRestart(\"second\");\n"
									   "\treturn 1;\n"
									   "}\n"
									   "int main(int argc, char **argv)\n{\n"
									   "\tif (argc == 2 && strcmp(argv[1], \"second\") == 0)\n"
									   "\t\trestarted = 1;\n"
									   "\telse if (argc == 1)\n"
									   "\t\trestarted = 0;\n"
									   "\telse\n"
									   "\t\trestarted = 9;\n"
									   "\tEnterMode(\"restart\", 0);\n"
									   "\treturn 0;\n"
									   "}\n") >= Success);
	mu_check(probe.sessions == 2);
	mu_check(probe.call_result[0] == 1);
	mu_check(probe.restarted[0] == 0);
	mu_check(probe.restarted[1] == 1);
	mu_check(!smode_active());
	mu_check(!smode_requested());
}

MU_TEST(chain_after_a_session_is_ignored_and_reported)
{
	char marker[1024];
	char next[1024];
	char text[2048];
	int ignored = smode_chains_ignored();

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
	snprintf(text, sizeof(text),
			 MODE_CALLBACKS
			 "void main(void)\n{\n"
			 "\tPocoChainTo(\"%s\");\n"
			 "\tEnterMode(\"chain\", 0);\n"
			 "}\n",
			 next);
	mu_check(run_script("chain.poc", text) >= Success);
	mu_check(probe.sessions == 1);
	mu_check(!file_holds(marker, "ran"));
	mu_check(smode_chains_ignored() == ignored + 1);

	/* Without a session the chain still runs. */
	snprintf(text, sizeof(text),
			 "void main(void)\n{\n"
			 "\tPocoChainTo(\"%s\");\n"
			 "}\n",
			 next);
	mu_check(run_script("chain2.poc", text) >= Success);
	mu_check(file_holds(marker, "ran"));
	mu_check(smode_chains_ignored() == ignored + 1);
}

/* Sessions driven by hand: the runner opens the session with smode_begin,
 * sends it events with smode_dispatch_*, and closes it with smode_end,
 * reading the script's globals between steps. */

typedef void (*Session_body)(PocoActivation* activation);

static Session_body session_body;

static Errcode run_body(PocoActivation* activation, void* data)
{
	(void)data;
	session_body(activation);
	return Success;
}

static Errcode run_session_script(const char* name, const char* text, Session_body body)
{
	session_body = body;
	smode_set_runner(run_body, NULL);
	return run_script(name, text);
}

static int global_int(PocoActivation* activation, const char* name)
{
	PocoCallbackValue value = poco_activation_get_global(activation, name);

	return value.kind == POCO_CALLBACK_VALUE_INT ? value.value.int_value : -999;
}

/* What each body found, checked once the run is over. */
static struct {
	Errcode begin;
	Errcode second_begin;
	Errcode refused_while_editor_open;
	Errcode dispatch[4];
	Errcode end;
	bool active[4];
	bool closing[4];
	int value[8];
	unsigned short frame;
	void* seek_in_session;
	BYTE multi_in_session;
	BYTE zoom_in_session;
} seen;

static int abort_after; /* abort check: cancel on this call (0 = never) */
static int abort_calls;

static int abort_check(void* data)
{
	(void)data;
	if (abort_after <= 0) {
		return 0;
	}
	return ++abort_calls >= abort_after;
}

static void reset_seen(void)
{
	memset(&seen, 0, sizeof(seen));
	abort_after = 0;
	abort_calls = 0;
	smode_set_abort_check(abort_check, NULL);
}

static void body_begin_end(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.active[0] = smode_active();
	seen.value[0] = global_int(activation, "entered");
	seen.end = smode_end();
}

MU_TEST(session_refuses_missing_required_callback_and_names_it)
{
	mu_check(begin());
	reset_seen();
	run_session_script("nomenu.poc",
					   "int entered;\n"
					   "void mode_enter(void)\n{\n\tentered = 1;\n}\n"
					   "void main(void)\n{\n\tEnterMode(\"nomenu\", 0);\n}\n",
					   body_begin_end);
	mu_check(seen.begin < Success);
	mu_check(!seen.active[0]);
	mu_check(seen.value[0] == 0); /* mode_enter never ran */
	mu_check(strstr(smode_last_error(), "mode_menu") != NULL);
	mu_check(strstr(smode_last_error(), "void mode_menu(int id)") != NULL);
	mu_check(!smode_active());

	reset_seen();
	run_session_script("noenter.poc",
					   "int entered;\n"
					   "void mode_menu(int id)\n{\n}\n"
					   "void main(void)\n{\n\tEnterMode(\"noenter\", 0);\n}\n",
					   body_begin_end);
	mu_check(seen.begin < Success);
	mu_check(!seen.active[0]);
	mu_check(strstr(smode_last_error(), "void mode_enter(void)") != NULL);
}

MU_TEST(session_refuses_wrong_callback_signature_and_names_it)
{
	mu_check(begin());
	reset_seen();
	run_session_script("badmenu.poc",
					   "int entered;\n"
					   "void mode_enter(void)\n{\n\tentered = 1;\n}\n"
					   "void mode_menu(char *id)\n{\n}\n"
					   "void main(void)\n{\n\tEnterMode(\"badmenu\", 0);\n}\n",
					   body_begin_end);
	mu_check(seen.begin < Success);
	mu_check(!seen.active[0]);
	mu_check(seen.value[0] == 0);
	mu_check(strstr(smode_last_error(), "void mode_menu(int id)") != NULL);

	/* An optional callback is checked too. */
	reset_seen();
	run_session_script("badkey.poc",
					   "int entered;\n" MODE_CALLBACKS
					   "int mode_key(int key)\n{\n\treturn 0;\n}\n"
					   "void main(void)\n{\n\tEnterMode(\"badkey\", 0);\n}\n",
					   body_begin_end);
	mu_check(seen.begin < Success);
	mu_check(!seen.active[0]);
	mu_check(strstr(smode_last_error(), "Boolean mode_key(int key, int mods)") != NULL);

	/* A wrong return type is a wrong shape. */
	reset_seen();
	run_session_script("badexit.poc",
					   "int entered;\n" MODE_CALLBACKS
					   "int mode_exit(void)\n{\n\treturn 0;\n}\n"
					   "void main(void)\n{\n\tEnterMode(\"badexit\", 0);\n}\n",
					   body_begin_end);
	mu_check(seen.begin < Success);
	mu_check(strstr(smode_last_error(), "void mode_exit(void)") != NULL);
}

/* Counts the lifecycle callbacks and keeps the last menu id and dirty mask. */
#define COUNTING_MODE                                               \
	"int enters, exits, menus, last_menu, refreshes, last_dirty;\n" \
	"void mode_enter(void)\n{\n\tenters = enters + 1;\n}\n"         \
	"void mode_exit(void)\n{\n\texits = exits + 1;\n}\n"            \
	"void mode_refresh(int dirty)\n{\n"                             \
	"\trefreshes = refreshes + 1;\n\tlast_dirty = dirty;\n}\n"      \
	"void main(void)\n{\n\tEnterMode(\"count\", 0);\n}\n"

static void body_enter_exit(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.value[0] = global_int(activation, "enters");
	seen.value[1] = global_int(activation, "exits");
	seen.dispatch[0] = smode_dispatch_menu(5);
	seen.dispatch[1] = smode_dispatch_button(1); /* no mode_button: nothing runs */
	seen.value[2] = global_int(activation, "menus");
	seen.value[3] = global_int(activation, "last_menu");
	seen.end = smode_end();
	seen.active[0] = smode_active();
	seen.value[4] = global_int(activation, "enters");
	seen.value[5] = global_int(activation, "exits");
	seen.dispatch[2] = smode_dispatch_menu(6); /* after the end: ignored */
	seen.value[6] = global_int(activation, "menus");
	seen.value[7] = global_int(activation, "refreshes");
}

MU_TEST(mode_enter_and_mode_exit_run_once_each)
{
	mu_check(begin());
	reset_seen();
	mu_check(run_session_script("count.poc",
								COUNTING_MODE "void mode_menu(int id)\n{\n"
											  "\tmenus = menus + 1;\n\tlast_menu = id;\n}\n",
								body_enter_exit) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.value[0] == 1);
	mu_check(seen.value[1] == 0);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.dispatch[1] == Success);
	mu_check(seen.value[2] == 1);
	mu_check(seen.value[3] == 5);
	mu_check(seen.end == Success);
	mu_check(!seen.active[0]);
	mu_check(seen.value[4] == 1);
	mu_check(seen.value[5] == 1);
	mu_check(seen.value[6] == 1);
	mu_check(seen.value[7] == 0); /* nothing was dirtied */
}

static void body_malloc(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.dispatch[0] = smode_dispatch_menu(1);
	seen.dispatch[1] = smode_dispatch_menu(2);
	seen.value[0] = global_int(activation, "ok");
	seen.end = smode_end();
}

MU_TEST(script_malloc_survives_across_callbacks)
{
	mu_check(begin());
	reset_seen();
	mu_check(run_session_script("heap.poc",
								"char *buf;\n"
								"int ok;\n"
								"void mode_enter(void)\n{\n"
								"\tbuf = malloc(16);\n\tstrcpy(buf, \"one\");\n}\n"
								"void mode_menu(int id)\n{\n"
								"\tif (id == 1 && strcmp(buf, \"one\") == 0)\n"
								"\t\tstrcpy(buf, \"two\");\n"
								"\tif (id == 2 && strcmp(buf, \"two\") == 0)\n"
								"\t\tok = 1;\n}\n"
								"void main(void)\n{\n\tEnterMode(\"heap\", 0);\n}\n",
								body_malloc) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.dispatch[1] == Success);
	mu_check(seen.value[0] == 1);
	mu_check(seen.end == Success);
}

static void body_error(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.dispatch[0] = smode_dispatch_menu(1);
	seen.closing[0] = smode_closing();
	seen.active[0] = smode_active();
	seen.dispatch[1] = smode_dispatch_menu(2); /* the session is closing */
	seen.value[0] = global_int(activation, "menus");
	seen.end = smode_end();
	seen.active[1] = smode_active();
	seen.value[1] = global_int(activation, "exits");
}

MU_TEST(error_in_a_callback_closes_the_session_without_mode_exit)
{
	mu_check(begin());
	reset_seen();
	run_session_script("fail.poc",
					   COUNTING_MODE
					   "void mode_menu(int id)\n{\n"
					   "\tint *p = NULL;\n"
					   "\tmenus = menus + 1;\n"
					   "\tif (id == 1)\n\t\t*p = 1;\n}\n",
					   body_error);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] < Success);
	mu_check(seen.dispatch[0] != Err_abort);
	mu_check(seen.closing[0]);
	mu_check(seen.active[0]);
	mu_check(seen.value[0] == 1); /* the second menu event never ran */
	mu_check(seen.end < Success);
	mu_check(!seen.active[1]);
	mu_check(seen.value[1] == 0); /* no mode_exit */
	mu_check(!smode_active());
}

static void body_abort(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	abort_after = 50;
	seen.dispatch[0] = smode_dispatch_menu(1);
	abort_after = 0;
	seen.active[0] = smode_active();
	seen.closing[0] = smode_closing();
	seen.value[0] = global_int(activation, "spins");
	seen.dispatch[1] = smode_dispatch_menu(2);
	seen.value[1] = global_int(activation, "menus");
	seen.end = smode_end();
	seen.value[2] = global_int(activation, "exits");
}

MU_TEST(abort_in_a_callback_cancels_it_and_keeps_the_session)
{
	mu_check(begin());
	reset_seen();
	mu_check(run_session_script("abort.poc",
								COUNTING_MODE "int spins;\n"
											  "void mode_menu(int id)\n{\n"
											  "\tif (id == 1) {\n"
											  "\t\tfor (;;)\n\t\t\tspins = spins + 1;\n"
											  "\t}\n"
											  "\tmenus = menus + 1;\n}\n",
								body_abort) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] == Err_abort);
	mu_check(seen.value[0] > 0); /* it was running */
	mu_check(seen.active[0]);
	mu_check(!seen.closing[0]);
	mu_check(seen.dispatch[1] == Success);
	mu_check(seen.value[1] == 1);
	mu_check(seen.end == Success);
	mu_check(seen.value[2] == 1);
}

static void body_exitmode(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.dispatch[0] = smode_dispatch_menu(1);
	seen.closing[0] = smode_closing();
	seen.active[0] = smode_active();
	seen.value[0] = global_int(activation, "in_mode_after_exit");
	seen.dispatch[1] = smode_dispatch_menu(2);
	seen.value[1] = global_int(activation, "menus");
	seen.end = smode_end();
	seen.value[2] = global_int(activation, "exits");
	seen.value[3] = global_int(activation, "refreshes");
}

MU_TEST(exitmode_from_a_callback_closes_after_it_returns)
{
	mu_check(begin());
	reset_seen();
	mu_check(run_session_script("exitmode.poc",
								COUNTING_MODE "int in_mode_after_exit;\n"
											  "void mode_menu(int id)\n{\n"
											  "\tmenus = menus + 1;\n"
											  "\tExitMode(0);\n"
											  "\tModeInvalidate(1);\n"
											  "\tin_mode_after_exit = InMode();\n}\n",
								body_exitmode) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.value[0] == 1); /* the callback ran to its end */
	mu_check(seen.closing[0]);
	mu_check(seen.active[0]);
	mu_check(seen.value[1] == 1); /* no event after the exit */
	mu_check(seen.end == Success);
	mu_check(seen.value[2] == 1); /* mode_exit still runs */
	mu_check(seen.value[3] == 0); /* exit is drained before the refresh */
}

static void body_dirty(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.dispatch[0] = smode_dispatch_menu(1);
	seen.value[0] = global_int(activation, "refreshes");
	seen.value[1] = global_int(activation, "last_dirty");
	/* mode_refresh dirtied INK; that waits for the next turn */
	smode_drain();
	seen.value[2] = global_int(activation, "refreshes");
	seen.value[3] = global_int(activation, "last_dirty");
	smode_drain();
	seen.value[4] = global_int(activation, "refreshes");
	seen.end = smode_end();
}

MU_TEST(dirty_bits_set_during_a_callback_coalesce_into_one_mode_refresh)
{
	mu_check(begin());
	reset_seen();
	mu_check(run_session_script("dirty.poc",
								"int refreshes, last_dirty;\n"
								"void mode_enter(void)\n{\n}\n"
								"void mode_menu(int id)\n{\n"
								"\tModeInvalidate(1);\n"
								"\tModeInvalidate(4);\n"
								"\tModeInvalidate(1);\n}\n"
								"void mode_refresh(int dirty)\n{\n"
								"\trefreshes = refreshes + 1;\n"
								"\tlast_dirty = dirty;\n"
								"\tif (refreshes == 1)\n\t\tModeInvalidate(8);\n}\n"
								"void main(void)\n{\n\tEnterMode(\"dirty\", 0);\n}\n",
								body_dirty) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.value[0] == 1);
	mu_check(seen.value[1] == (SMODE_DIRTY_FRAME | SMODE_DIRTY_PIXELS));
	mu_check(seen.value[2] == 2);
	mu_check(seen.value[3] == SMODE_DIRTY_INK);
	mu_check(seen.value[4] == 2); /* nothing left */
	mu_check(seen.end == Success);
}

static void body_seek(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	flxtime_data.seek_frame(1, flxtime_data.data);
	seen.frame = (unsigned short)undo_fixture_frame();
	seen.value[0] = global_int(activation, "refreshes");
	seen.value[1] = global_int(activation, "last_dirty");
	flxtime_data.prev_frame(flxtime_data.data);
	seen.value[2] = global_int(activation, "refreshes");
	seen.value[3] = global_int(activation, "last_dirty");
	seen.value[4] = undo_fixture_frame();
	seen.end = smode_end();
}

MU_TEST(frame_seek_during_a_session_sets_dirty_frame_and_cmap)
{
	unsigned want = SMODE_DIRTY_FRAME | SMODE_DIRTY_CMAP;

	mu_check(begin());
	reset_seen();
	mu_check(run_session_script("seek.poc", COUNTING_MODE "void mode_menu(int id)\n{\n}\n",
								body_seek) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.frame == 1);
	mu_check(seen.value[0] == 1);
	mu_check(((unsigned)seen.value[1] & want) == want);
	mu_check(seen.value[2] == 2);
	mu_check(((unsigned)seen.value[3] & want) == want);
	mu_check(seen.value[4] == 0);
	mu_check(seen.end == Success);
}

static void body_host_state(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.seek_in_session = (void*)flxtime_data.seek_frame;
	seen.multi_in_session = vs.multi;
	seen.zoom_in_session = vs.zoom_open;
	if (seen.value[7] == 3) {
		abort_after = 50; /* menu 3 spins: cancel it part way */
	}
	seen.dispatch[0] = smode_dispatch_menu(seen.value[7]);
	abort_after = 0;
	seen.end = smode_end();
}

static bool host_state_kept(const Minitime_data* oflx, struct pentool* optool, BYTE ozoom,
							SHORT ozoomscale)
{
	return memcmp(&flxtime_data, oflx, sizeof(*oflx)) == 0 && vl.ptool == optool &&
		   vs.zoom_open == ozoom && vs.zoomscale == ozoomscale && vs.multi == 1;
}

MU_TEST(host_state_is_identical_before_and_after_a_session)
{
	Minitime_data oflx;
	struct pentool* optool;
	BYTE ozoom;
	SHORT ozoomscale;
	BYTE omulti = vs.multi;
	int pass;
	const char* text = COUNTING_MODE
		"int spins;\n"
		"void mode_menu(int id)\n{\n"
		"\tint *p = NULL;\n"
		"\tif (id == 1)\n\t\t*p = 1;\n"
		"\tif (id == 3) {\n\t\tfor (;;)\n\t\t\tspins = spins + 1;\n\t}\n}\n";

	mu_check(begin());
	/* Zoom is closed here; test_smode_fullloop's
	 * session_closes_an_open_zoom_window_and_reopens_it_as_it_was opens it. */
	vs.multi = 1;
	oflx = flxtime_data;
	optool = vl.ptool;
	ozoom = vs.zoom_open;
	ozoomscale = vs.zoomscale;

	/* A session that closes normally, one killed by a callback error, and
	 * one whose callback is cancelled part way (the session goes on). */
	for (pass = 0; pass < 3; ++pass) {
		reset_seen();
		seen.value[7] = pass == 0 ? 2 : pass == 1 ? 1 : 3;
		run_session_script("state.poc", text, body_host_state);
		mu_check(seen.begin == Success);
		mu_check(seen.seek_in_session != (void*)oflx.seek_frame);
		mu_check(seen.multi_in_session == 0);
		mu_check(seen.zoom_in_session == 0);
		mu_check(pass == 1 ? seen.end < Success : seen.end == Success);
		mu_check(pass != 2 || seen.dispatch[0] == Err_abort);
		mu_check(host_state_kept(&oflx, optool, ozoom, ozoomscale));
	}
	vs.multi = omulti;
}

static void body_second(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.second_begin = smode_begin(activation);
	seen.active[0] = smode_active();
	seen.value[0] = global_int(activation, "enters");
	seen.end = smode_end();
	/* A built-in editor's panel being open refuses a session too. */
	twe_menu.node.next = &twe_menu.node;
	seen.refused_while_editor_open = smode_begin(activation);
	twe_menu.node.next = NULL;
	seen.active[1] = smode_active();
}

MU_TEST(second_session_is_refused_while_one_is_open)
{
	mu_check(begin());
	reset_seen();
	mu_check(run_session_script("second.poc", COUNTING_MODE "void mode_menu(int id)\n{\n}\n",
								body_second) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.second_begin == Err_in_use);
	mu_check(seen.active[0]);
	mu_check(seen.value[0] == 1); /* mode_enter ran once */
	mu_check(seen.end == Success);
	mu_check(seen.refused_while_editor_open < Success);
	mu_check(!seen.active[1]);
}

/* What the run reported (headless, error boxes print to stderr), and what it
 * left in the error file. */
static char reported[2048];
static char error_file[8192];

static void read_into(const char* path, char* buf, size_t size)
{
	size_t n = 0;
	FILE* f = fopen(path, "r");

	if (f != NULL) {
		n = fread(buf, 1, size - 1, f);
		fclose(f);
	}
	buf[n] = '\0';
}

static Errcode run_reporting(const char* name, const char* text, Session_body body)
{
	char capture[1024];
	char errpath[1024];
	Errcode err;
	int saved;

	fixture_path(capture, sizeof(capture), "stderr.txt");
	fixture_path(errpath, sizeof(errpath), "AATEMP.ERR");
	fflush(stderr);
	saved = dup(2);
	if (saved < 0 || freopen(capture, "w", stderr) == NULL) {
		return Err_create;
	}
	err = body != NULL ? run_session_script(name, text, body) : run_script(name, text);
	fflush(stderr);
	dup2(saved, 2);
	close(saved);
	read_into(capture, reported, sizeof(reported));
	read_into(errpath, error_file, sizeof(error_file));
	fputs(reported, stderr);
	return err;
}

/* A callback's run-time error names its reason, function, file and line in
 * the box the user sees, and the error file holds the stack trace. */
static void body_menu_once(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.dispatch[0] = smode_dispatch_menu(1);
	seen.end = smode_end();
}

MU_TEST(callback_runtime_error_reports_its_reason_file_and_line)
{
	mu_check(begin());
	reset_seen();
	mu_check(run_reporting("cbfail.poc",
						   "void mode_enter(void)\n{\n}\n"
						   "void mode_menu(int id)\n{\n"
						   "\tint *p = NULL;\n"
						   "\t*p = id;\n"
						   "}\n"
						   "void main(void)\n{\n"
						   "\tEnterMode(\"cbfail\", 0);\n"
						   "}\n",
						   body_menu_once) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] < Success);
	mu_check(strstr(reported, "Trying to use a NULL pointer (in mode_menu)") != NULL);
	mu_check(strstr(reported, "near line 7 of cbfail.poc") != NULL);
	mu_check(strstr(error_file, "Stack trace") != NULL);
	mu_check(strstr(error_file, "mode_menu(") != NULL);
	mu_check(strstr(reported, "Error code") == NULL);
}

/* main(int argc, char **argv) runs through poco_activation_run_main, not a
 * plain run: its errors report the same way. */
MU_TEST(argv_main_runtime_error_reports_its_reason_file_and_line)
{
	mu_check(begin());
	mu_check(run_reporting("argvfail.poc",
						   "int main(int argc, char **argv)\n{\n"
						   "\tint z = argc - 1;\n"
						   "\treturn 10 / z;\n"
						   "}\n",
						   NULL) < Success);
	mu_check(strstr(reported, "Attempt to divide by zero (in main)") != NULL);
	mu_check(strstr(reported, "near line 4 of argvfail.poc") != NULL);
	mu_check(strstr(error_file, "Stack trace") != NULL);
	mu_check(strstr(reported, "Error code") == NULL);
}

/* ModeRestart's main(2, {script, arg}) runs on a reset activation. */
MU_TEST(restarted_main_runtime_error_reports_its_reason_file_and_line)
{
	mu_check(begin());
	probe.call_first_only = "again";
	mu_check(run_reporting("restartfail.poc",
						   MODE_CALLBACKS "int again(void)\n{\n"
										  "\tModeRestart(\"second\");\n"
										  "\treturn 1;\n"
										  "}\n"
										  "int main(int argc, char **argv)\n{\n"
										  "\tint x;\n"
										  "\tint *p = &x;\n"
										  "\tif (argc == 2) { p = NULL; }\n"
										  "\t*p = 1;\n"
										  "\tEnterMode(\"restartfail\", 0);\n"
										  "\treturn 0;\n"
										  "}\n",
						   NULL) < Success);
	mu_check(probe.sessions == 1);
	mu_check(strstr(reported, "Trying to use a NULL pointer (in main)") != NULL);
	mu_check(strstr(reported, "near line 17 of restartfail.poc") != NULL);
	mu_check(strstr(error_file, "Stack trace") != NULL);
}

/* A deep stack's trace is kept whole in the error file. */
MU_TEST(runtime_error_keeps_a_deep_stack_trace_whole)
{
	mu_check(begin());
	mu_check(run_reporting("deepfail.poc",
						   "int deep(int n, int a, int b, int c)\n{\n"
						   "\tint *p = NULL;\n"
						   "\tif (n == 0) {\n\t\t*p = 1;\n\t\treturn 0;\n\t}\n"
						   "\treturn deep(n - 1, a, b, c);\n"
						   "}\n"
						   "void main(void)\n{\n"
						   "\tdeep(45, 1000000, 2000000, 3000000);\n"
						   "}\n",
						   NULL) < Success);
	mu_check(strlen(error_file) > 1500);
	mu_check(strstr(error_file, "deep(0, 1000000, 2000000, 3000000)") != NULL);
	mu_check(strstr(error_file, "deep(45, 1000000, 2000000, 3000000)") != NULL);
	mu_check(strstr(error_file, "main()") != NULL);
}

/* After ModeRestart the activation is reset, which drops the trace file a
 * plain run's options set; a callback error there still writes its trace to
 * the error file, the one the activation carries. */
static int restart_sessions;

static void body_restart_then_fail(PocoActivation* activation)
{
	int session = restart_sessions++;

	seen.begin = smode_begin(activation);
	seen.dispatch[session] = smode_dispatch_menu(session == 0 ? 5 : 1);
	seen.end = smode_end();
}

MU_TEST(callback_runtime_error_after_a_restart_writes_its_trace_to_the_error_file)
{
	mu_check(begin());
	reset_seen();
	restart_sessions = 0;
	mu_check(run_reporting("restartcb.poc",
						   "void mode_enter(void)\n{\n}\n"
						   "void mode_menu(int id)\n{\n"
						   "\tint *p = NULL;\n"
						   "\tif (id == 5) {\n\t\tModeRestart(\"again\");\n\t\treturn;\n\t}\n"
						   "\t*p = id;\n"
						   "}\n"
						   "void main(void)\n{\n"
						   "\tEnterMode(\"restartcb\", 0);\n"
						   "}\n",
						   body_restart_then_fail) >= Success);
	mu_check(restart_sessions == 2);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.dispatch[1] < Success);
	mu_check(strstr(reported, "Trying to use a NULL pointer (in mode_menu)") != NULL);
	mu_check(strstr(reported, "near line 11 of restartcb.poc") != NULL);
	mu_check(strstr(error_file, "Stack trace") != NULL);
	mu_check(strstr(error_file, "mode_menu(1)") != NULL);
}

/* A plain void main goes through poco_activation_run with run options. */
MU_TEST(plain_main_runtime_error_reports_its_reason_file_and_line)
{
	mu_check(begin());
	mu_check(run_reporting("plainfail.poc",
						   "void main(void)\n{\n"
						   "\tint *p = NULL;\n"
						   "\t*p = 1;\n"
						   "}\n",
						   NULL) < Success);
	mu_check(strstr(reported, "Trying to use a NULL pointer (in main)") != NULL);
	mu_check(strstr(reported, "near line 4 of plainfail.poc") != NULL);
	mu_check(strstr(error_file, "Stack trace") != NULL);
}

/* src/resource/mode.h names the host's flag and dirty-bit values. */
MU_TEST(mode_h_names_the_hosts_flags_and_dirty_bits)
{
	char out[1024];
	char text[2048];
	char want[256];

	mu_check(begin());
	fixture_path(out, sizeof(out), "mode_h.txt");
	snprintf(text, sizeof(text),
			 "#include <mode.h>\n"
			 "void main(void)\n{\n"
			 "\tFILE *f = fopen(\"%s\", \"w\");\n"
			 "\tfprintf(f, \"%%d %%d %%d %%d %%d %%d %%d %%d %%d\",\n"
			 "\t\tMODE_UNDO_SESSION, MODE_UNDO_LIVE, MODE_DIRTY_FRAME,\n"
			 "\t\tMODE_DIRTY_CMAP, MODE_DIRTY_PIXELS, MODE_DIRTY_INK,\n"
			 "\t\tMODE_DIRTY_LAYOUT, MODE_DIRTY_OVERLAY, MODE_DIRTY_ALL);\n"
			 "\tfclose(f);\n"
			 "}\n",
			 out);
	mu_check(run_script("mode_h.poc", text) >= Success);
	snprintf(want, sizeof(want), "%d %d %d %d %d %d %d %d %d", SMODE_UNDO_SESSION, SMODE_UNDO_LIVE,
			 SMODE_DIRTY_FRAME, SMODE_DIRTY_CMAP, SMODE_DIRTY_PIXELS, SMODE_DIRTY_INK,
			 SMODE_DIRTY_LAYOUT, SMODE_DIRTY_OVERLAY, SMODE_DIRTY_ALL);
	mu_check(file_holds(out, want));
}

MU_TEST_SUITE(smode_session_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(script_without_entermode_runs_and_cleans_up_as_before);
	MU_RUN_TEST(entermode_request_is_seen_by_the_host_after_main_returns);
	MU_RUN_TEST(entermode_rejects_a_bad_request);
	MU_RUN_TEST(entermode_in_a_failed_main_starts_no_session);
	MU_RUN_TEST(script_malloc_from_main_is_alive_when_the_session_starts);
	MU_RUN_TEST(mode_restart_runs_main_again_with_argv1);
	MU_RUN_TEST(chain_after_a_session_is_ignored_and_reported);
	MU_RUN_TEST(session_refuses_missing_required_callback_and_names_it);
	MU_RUN_TEST(session_refuses_wrong_callback_signature_and_names_it);
	MU_RUN_TEST(mode_enter_and_mode_exit_run_once_each);
	MU_RUN_TEST(script_malloc_survives_across_callbacks);
	MU_RUN_TEST(error_in_a_callback_closes_the_session_without_mode_exit);
	MU_RUN_TEST(abort_in_a_callback_cancels_it_and_keeps_the_session);
	MU_RUN_TEST(exitmode_from_a_callback_closes_after_it_returns);
	MU_RUN_TEST(dirty_bits_set_during_a_callback_coalesce_into_one_mode_refresh);
	MU_RUN_TEST(frame_seek_during_a_session_sets_dirty_frame_and_cmap);
	MU_RUN_TEST(host_state_is_identical_before_and_after_a_session);
	MU_RUN_TEST(second_session_is_refused_while_one_is_open);
	MU_RUN_TEST(callback_runtime_error_reports_its_reason_file_and_line);
	MU_RUN_TEST(argv_main_runtime_error_reports_its_reason_file_and_line);
	MU_RUN_TEST(restarted_main_runtime_error_reports_its_reason_file_and_line);
	MU_RUN_TEST(plain_main_runtime_error_reports_its_reason_file_and_line);
	MU_RUN_TEST(callback_runtime_error_after_a_restart_writes_its_trace_to_the_error_file);
	MU_RUN_TEST(runtime_error_keeps_a_deep_stack_trace_whole);
	MU_RUN_TEST(mode_h_names_the_hosts_flags_and_dirty_bits);
}

int main(void)
{
	MU_RUN_SUITE(smode_session_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
