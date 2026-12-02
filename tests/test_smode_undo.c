/* test_smode_undo.c - a script mode's undo policies.  MODE_UNDO_SESSION
 * makes the whole visit one undo step, dropped if nothing changed;
 * MODE_UNDO_LIVE leaves the Home screen's undo in place, so each tool stroke
 * and each ModeUndoStep() is a step of its own, the undo and redo keys work
 * inside the session, and the entry a run took after a history barrier is
 * dropped as the session opens. */

#include "minunit.h"

#include <stdio.h>
#include <string.h>

#include <poco/poco.h>

#include "input.h"
#include "jimk.h"
#include "pentools.h"
#include "qpoco.h"
#include "redo.h"
#include "smode.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"

#define FIXTURE_FRAMES 2

static void* quiet_token;
static bool quiet;
static VFUNC saved_undoit;
static VFUNC saved_redoit;

static void test_setup(void)
{
	/* The Home screen's undo handlers, as main() installs them. */
	saved_undoit = vl.undoit;
	saved_redoit = vl.redoit;
	vl.undoit = stack_undo;
	vl.redoit = (VFUNC)do_auto_redo;
}

static void test_teardown(void)
{
	smode_set_runner(NULL, NULL);
	vl.undoit = saved_undoit;
	vl.redoit = saved_redoit;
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

/* The script "undo.poc" and its companion .mu, whose "Pull undo" has
 * items 101-104. */
static int write_mode_script(const char* text)
{
	char path[1024];
	char mu[1024];

	fixture_path(path, sizeof(path), "undo.poc");
	fixture_path(mu, sizeof(mu), "undo.mu");
	if (write_file(path, text) < 0) {
		return -1;
	}
	return write_file(mu, "Pull undo\n{\n\"Mode\",100\n\t{\n\t\"One\",101\n\t\"Two\",102\n"
						  "\t\"Three\",103\n\t\"Four\",104\n\t}\n}\n");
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

/* The mode's callbacks.  Menu 101 and 103 draw without asking for an undo
 * step, 102 asks for one with ModeUndoStep() first, 104 does nothing, 105
 * and 106 are ModeUndo() and ModeRedo().
 * mode_refresh keeps the dirty bits it was handed. */
#define MODE_CALLBACKS                                      \
	"int step_result = 1;\n"                                \
	"int refreshed;\n"                                      \
	"int outside_result = 1;\n"                             \
	"void mode_enter(void)\n{\n}\n"                         \
	"void mode_refresh(int dirty)\n{\n"                     \
	"\trefreshed |= dirty;\n}\n"                            \
	"void mode_menu(int id)\n{\n"                           \
	"\tif (id == 104)\n\t\treturn;\n"                       \
	"\tif (id == 105) {\n\t\tModeUndo();\n\t\treturn;\n\t}\n"   \
	"\tif (id == 106) {\n\t\tModeRedo();\n\t\treturn;\n\t}\n"   \
	"\tif (id == 102)\n\t\tstep_result = ModeUndoStep();\n" \
	"\tSetColor(id - 90);\n"                                \
	"\tBox(2 + id - 101, 2, 20, 10);\n}\n"

/* Run a mode script whose main does main_body and then asks for a mode with
 * undo policy flags; body drives the session. */
static Errcode run_mode(const char* main_body, int flags, Session_body body)
{
	char path[1024];
	char text[4096];

	snprintf(text, sizeof(text),
			 MODE_CALLBACKS "void main(void)\n{\n"
							"\t%s\n"
							"\tEnterMode(\"undo\", %d);\n}\n",
			 main_body, flags);
	if (write_mode_script(text) < 0) {
		return Err_create;
	}
	session_body = body;
	sessions = 0;
	smode_set_runner(run_body, NULL);
	fixture_path(path, sizeof(path), "undo.poc");
	return qrun_pocofile(path, false);
}

static int global_int(PocoActivation* activation, const char* name)
{
	PocoCallbackValue value = poco_activation_get_global(activation, name);

	return value.kind == POCO_CALLBACK_VALUE_INT ? value.value.int_value : -999;
}

static void set_global_int(PocoActivation* activation, const char* name, int v)
{
	PocoCallbackValue value = {0};

	value.kind = POCO_CALLBACK_VALUE_INT;
	value.value.int_value = v;
	poco_activation_set_global(activation, name, value);
}

/* One freehand stroke, as a pen tool makes it on the Home screen. */
static void stroke(int seed)
{
	start_line_undo();
	undo_fixture_draw_pattern(seed);
	end_line_undo();
}

/* Run the session's key handler on key, with Shift held if shift. */
static bool press_key(SHORT key, bool shift)
{
	bool used;
	USHORT ostate = icb.state;

	if (shift) {
		icb.state |= KBLSHIFT;
	}
	icb.hitstate |= KEYHIT;
	icb.inkey = key;
	used = smode_keys();
	icb.hitstate &= ~KEYHIT;
	icb.inkey = 0;
	icb.state = ostate;
	return used;
}

static struct {
	Errcode begin;
	Errcode end;
	Errcode dispatch[4];
	uint64_t count[6];
	uint64_t redo[4];
	unsigned long sum[6];
	int value[4];
	bool flag[6];
} seen;

/*----------------------------------------------------------------------------
 * MODE_UNDO_SESSION
 *--------------------------------------------------------------------------*/

static void body_session_draws(PocoActivation* activation)
{
	seen.count[0] = undo_stack_count();
	seen.sum[0] = undo_fixture_checksum();
	seen.begin = smode_begin(activation);
	seen.flag[0] = vl.undoit == NULL && vl.redoit == NULL;
	seen.dispatch[0] = smode_dispatch_menu(101);
	seen.dispatch[1] = smode_dispatch_menu(103);
	seen.dispatch[2] = smode_dispatch_menu(102); /* ModeUndoStep: no extra step */
	seen.sum[1] = undo_fixture_checksum();
	seen.count[1] = undo_stack_count();
	seen.end = smode_end();
	seen.flag[1] = vl.undoit == stack_undo && vl.redoit == (VFUNC)do_auto_redo;
	seen.count[2] = undo_stack_count();
	seen.sum[2] = undo_fixture_checksum();
	undo_perform();
	seen.sum[3] = undo_fixture_checksum();
	redo_perform();
	seen.sum[4] = undo_fixture_checksum();
}

MU_TEST(session_policy_whole_visit_is_one_undo_step)
{
	memset(&seen, 0, sizeof(seen));
	mu_check(begin());
	mu_check(run_mode("", 0, body_session_draws) >= Success);
	mu_check(sessions == 1);
	mu_check(seen.begin == Success);
	mu_check(seen.flag[0]);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.dispatch[1] == Success);
	mu_check(seen.dispatch[2] == Success);
	mu_check(seen.sum[1] != seen.sum[0]);
	mu_check(seen.end == Success);
	mu_check(seen.flag[1]);
	/* Three menu picks that drew: one step, for the whole visit. */
	mu_check(seen.count[2] == seen.count[0] + 1);
	mu_check(seen.sum[2] == seen.sum[1]);
	mu_check(seen.sum[3] == seen.sum[0]);
	mu_check(seen.sum[4] == seen.sum[1]);
}

static void body_session_unchanged(PocoActivation* activation)
{
	/* Something to redo, made before the session opens. */
	stroke(7);
	undo_perform();
	seen.count[0] = undo_stack_count();
	seen.redo[0] = redo_stack_count();
	seen.sum[0] = undo_fixture_checksum();
	seen.begin = smode_begin(activation);
	seen.dispatch[0] = smode_dispatch_menu(104);
	seen.end = smode_end();
	seen.count[1] = undo_stack_count();
	seen.redo[1] = redo_stack_count();
	seen.sum[1] = undo_fixture_checksum();
}

MU_TEST(session_policy_unchanged_visit_leaves_history_and_redo_alone)
{
	memset(&seen, 0, sizeof(seen));
	mu_check(begin());
	mu_check(run_mode("", 0, body_session_unchanged) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.end == Success);
	mu_check(seen.redo[0] == 1);
	mu_check(seen.count[1] == seen.count[0]);
	mu_check(seen.redo[1] == seen.redo[0]);
	mu_check(seen.sum[1] == seen.sum[0]);
}

/*----------------------------------------------------------------------------
 * MODE_UNDO_LIVE
 *--------------------------------------------------------------------------*/

static void body_live_strokes(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.flag[0] = vl.undoit == stack_undo && vl.redoit == (VFUNC)do_auto_redo;
	seen.flag[1] = !undo_global_suspended();
	seen.count[0] = undo_stack_count();
	seen.sum[0] = undo_fixture_checksum();
	stroke(11);
	stroke(12);
	stroke(13);
	seen.count[1] = undo_stack_count();
	undo_perform();
	undo_perform();
	undo_perform();
	seen.sum[1] = undo_fixture_checksum();
	seen.end = smode_end();
}

MU_TEST(live_policy_n_tool_strokes_are_n_undo_steps)
{
	memset(&seen, 0, sizeof(seen));
	mu_check(begin());
	mu_check(run_mode("", 1, body_live_strokes) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.flag[0]);
	mu_check(seen.flag[1]);
	mu_check(seen.count[1] == seen.count[0] + 3);
	mu_check(seen.sum[1] == seen.sum[0]);
	mu_check(seen.end == Success);
}

static void body_live_undo_key(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.sum[0] = undo_fixture_checksum();
	stroke(21);
	seen.sum[1] = undo_fixture_checksum();
	set_global_int(activation, "refreshed", 0);
	seen.flag[0] = press_key('\b', false);
	seen.sum[2] = undo_fixture_checksum();
	seen.value[0] = global_int(activation, "refreshed");
	seen.redo[0] = redo_stack_count();
	set_global_int(activation, "refreshed", 0);
	seen.flag[1] = press_key('R', true); /* Shift+R: Redo */
	seen.sum[3] = undo_fixture_checksum();
	seen.value[1] = global_int(activation, "refreshed");
	seen.redo[1] = redo_stack_count();
	seen.flag[2] = smode_active();
	seen.end = smode_end();
}

MU_TEST(live_policy_undo_key_restores_the_frame_and_sets_dirty_pixels)
{
	const unsigned want = SMODE_DIRTY_PIXELS | SMODE_DIRTY_CMAP;

	memset(&seen, 0, sizeof(seen));
	mu_check(begin());
	mu_check(run_mode("", 1, body_live_undo_key) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.sum[1] != seen.sum[0]);
	mu_check(seen.flag[0]);
	mu_check(seen.sum[2] == seen.sum[0]);
	mu_check(((unsigned)seen.value[0] & want) == want);
	mu_check(seen.redo[0] == 1);
	mu_check(seen.flag[1]);
	mu_check(seen.sum[3] == seen.sum[1]);
	mu_check(((unsigned)seen.value[1] & want) == want);
	mu_check(seen.redo[1] == 0);
	mu_check(seen.flag[2]);
	mu_check(seen.end == Success);
}

static void body_live_undo_menu(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.sum[0] = undo_fixture_checksum();
	stroke(31);
	seen.sum[1] = undo_fixture_checksum();
	set_global_int(activation, "refreshed", 0);
	seen.dispatch[0] = smode_dispatch_menu(105); /* ModeUndo() */
	seen.sum[2] = undo_fixture_checksum();
	seen.value[0] = global_int(activation, "refreshed");
	seen.redo[0] = redo_stack_count();
	set_global_int(activation, "refreshed", 0);
	seen.dispatch[1] = smode_dispatch_menu(106); /* ModeRedo() */
	seen.sum[3] = undo_fixture_checksum();
	seen.value[1] = global_int(activation, "refreshed");
	seen.redo[1] = redo_stack_count();
	seen.flag[0] = smode_active();
	seen.end = smode_end();
}

/* A mode's own Undo and Redo (menu items, buttons) do what the keys do. */
MU_TEST(live_policy_modeundo_and_moderedo_from_a_callback_act_as_the_keys)
{
	const unsigned want = SMODE_DIRTY_PIXELS | SMODE_DIRTY_CMAP;

	memset(&seen, 0, sizeof(seen));
	mu_check(begin());
	mu_check(run_mode("", 1, body_live_undo_menu) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.sum[1] != seen.sum[0]);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.sum[2] == seen.sum[0]);
	mu_check(((unsigned)seen.value[0] & want) == want);
	mu_check(seen.redo[0] == 1);
	mu_check(seen.dispatch[1] == Success);
	mu_check(seen.sum[3] == seen.sum[1]);
	mu_check(((unsigned)seen.value[1] & want) == want);
	mu_check(seen.redo[1] == 0);
	mu_check(seen.flag[0]);
	mu_check(seen.end == Success);
}

static void body_session_undo_menu(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	smode_dispatch_menu(101);
	seen.sum[0] = undo_fixture_checksum();
	seen.dispatch[0] = smode_dispatch_menu(105);
	seen.sum[1] = undo_fixture_checksum();
	seen.end = smode_end();
}

/* Under MODE_UNDO_SESSION the visit is one step: ModeUndo does nothing. */
MU_TEST(session_policy_modeundo_does_nothing)
{
	memset(&seen, 0, sizeof(seen));
	mu_check(begin());
	mu_check(run_mode("", 0, body_session_undo_menu) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.sum[1] == seen.sum[0]);
	mu_check(seen.end == Success);
}

static void body_counts_at_begin(PocoActivation* activation)
{
	seen.count[0] = undo_stack_count();
	seen.begin = smode_begin(activation);
	seen.count[1] = undo_stack_count();
	seen.flag[0] = undo_available();
	seen.end = smode_end();
	seen.count[2] = undo_stack_count();
}

MU_TEST(live_policy_drops_the_post_barrier_run_entry_at_session_begin)
{
	memset(&seen, 0, sizeof(seen));
	mu_check(begin());
	stroke(31);
	mu_check(undo_stack_count() == 1);
	/* Reset is a history barrier: the stroke's step and the run's own entry
	 * go, and the run takes a fresh one holding the blank flic. */
	mu_check(run_mode("Reset();", 1, body_counts_at_begin) >= Success);
	mu_check(sessions == 1);
	mu_check(seen.count[0] == 1);
	mu_check(seen.begin == Success);
	mu_check(seen.count[1] == 0);
	mu_check(!seen.flag[0]);
	mu_check(seen.end == Success);
	mu_check(seen.count[2] == 0);

	/* The session policy keeps it: the visit sits on top of the run. */
	memset(&seen, 0, sizeof(seen));
	mu_check(run_mode("Reset();", 0, body_counts_at_begin) >= Success);
	mu_check(seen.count[0] == 1);
	mu_check(seen.begin == Success);
	mu_check(seen.count[1] >= 1);
	mu_check(seen.end == Success);
	mu_check(seen.count[2] == 1);
}

MU_TEST(live_policy_keeps_the_run_entry_when_no_barrier_was_crossed)
{
	memset(&seen, 0, sizeof(seen));
	mu_check(begin());
	stroke(41);
	mu_check(undo_stack_count() == 1);
	mu_check(run_mode("", 1, body_counts_at_begin) >= Success);
	mu_check(seen.count[0] == 2);
	mu_check(seen.begin == Success);
	mu_check(seen.count[1] == 2);
	mu_check(seen.end == Success);
	mu_check(seen.count[2] == 2);
}

/*----------------------------------------------------------------------------
 * ModeUndoStep
 *--------------------------------------------------------------------------*/

static void body_undo_step(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.count[0] = undo_stack_count();
	seen.sum[0] = undo_fixture_checksum();
	/* Draws inside the run: no step of its own. */
	seen.dispatch[0] = smode_dispatch_menu(101);
	seen.count[1] = undo_stack_count();
	seen.sum[1] = undo_fixture_checksum();
	/* ModeUndoStep, then draws: one step. */
	seen.dispatch[1] = smode_dispatch_menu(102);
	seen.value[0] = global_int(activation, "step_result");
	seen.count[2] = undo_stack_count();
	seen.sum[2] = undo_fixture_checksum();
	undo_perform();
	seen.sum[3] = undo_fixture_checksum();
	seen.flag[0] = smode_in_callback();
	seen.end = smode_end();
}

MU_TEST(modeundostep_makes_one_step_for_a_callback_that_draws)
{
	memset(&seen, 0, sizeof(seen));
	mu_check(begin());
	mu_check(run_mode("", 1, body_undo_step) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.count[1] == seen.count[0]);
	mu_check(seen.sum[1] != seen.sum[0]);
	mu_check(seen.dispatch[1] == Success);
	mu_check(seen.value[0] == Success);
	mu_check(seen.count[2] == seen.count[0] + 1);
	mu_check(seen.sum[2] != seen.sum[1]);
	mu_check(seen.sum[3] == seen.sum[1]);
	mu_check(!seen.flag[0]);
	mu_check(seen.end == Success);
}

static void body_outside(PocoActivation* activation)
{
	seen.value[0] = global_int(activation, "outside_result");
	seen.count[0] = undo_stack_count();
	seen.begin = smode_begin(activation);
	seen.end = smode_end();
}

MU_TEST(modeundostep_outside_a_session_is_an_error)
{
	memset(&seen, 0, sizeof(seen));
	mu_check(begin());
	/* From the host, with no session. */
	mu_check(smode_undo_step() < Success);
	mu_check(undo_stack_count() == 0);
	/* From main, before the session opens: an error the script sees, and
	 * no step. */
	mu_check(run_mode("outside_result = ModeUndoStep();", 1, body_outside) >= Success);
	mu_check(sessions == 1);
	mu_check(seen.value[0] < Success);
	mu_check(seen.count[0] == 1);
	mu_check(seen.begin == Success);
	mu_check(seen.end == Success);
	/* After the session: still an error. */
	mu_check(smode_undo_step() < Success);
}

/*----------------------------------------------------------------------------
 * Live steps outlive the session
 *--------------------------------------------------------------------------*/

static void body_live_steps(PocoActivation* activation)
{
	seen.sum[0] = undo_fixture_checksum();
	seen.begin = smode_begin(activation);
	stroke(51);
	seen.sum[1] = undo_fixture_checksum();
	seen.dispatch[0] = smode_dispatch_menu(102);
	seen.sum[2] = undo_fixture_checksum();
	seen.end = smode_end();
}

MU_TEST(steps_made_in_a_live_session_can_be_undone_from_home_afterwards)
{
	memset(&seen, 0, sizeof(seen));
	mu_check(begin());
	mu_check(run_mode("", 1, body_live_steps) >= Success);
	mu_check(seen.begin == Success);
	mu_check(seen.dispatch[0] == Success);
	mu_check(seen.end == Success);
	mu_check(!smode_active());
	mu_check(seen.sum[1] != seen.sum[0]);
	mu_check(seen.sum[2] != seen.sum[1]);
	mu_check(undo_fixture_checksum() == seen.sum[2]);
	/* Home's Undo key, twice: the callback's step, then the stroke. */
	menu_doundo();
	mu_check(undo_fixture_checksum() == seen.sum[1]);
	menu_doundo();
	mu_check(undo_fixture_checksum() == seen.sum[0]);
	menu_doredo_undo();
	mu_check(undo_fixture_checksum() == seen.sum[1]);
}

MU_TEST_SUITE(smode_undo_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(session_policy_whole_visit_is_one_undo_step);
	MU_RUN_TEST(session_policy_unchanged_visit_leaves_history_and_redo_alone);
	MU_RUN_TEST(live_policy_n_tool_strokes_are_n_undo_steps);
	MU_RUN_TEST(live_policy_undo_key_restores_the_frame_and_sets_dirty_pixels);
	MU_RUN_TEST(live_policy_modeundo_and_moderedo_from_a_callback_act_as_the_keys);
	MU_RUN_TEST(session_policy_modeundo_does_nothing);
	MU_RUN_TEST(live_policy_drops_the_post_barrier_run_entry_at_session_begin);
	MU_RUN_TEST(live_policy_keeps_the_run_entry_when_no_barrier_was_crossed);
	MU_RUN_TEST(modeundostep_makes_one_step_for_a_callback_that_draws);
	MU_RUN_TEST(modeundostep_outside_a_session_is_an_error);
	MU_RUN_TEST(steps_made_in_a_live_session_can_be_undone_from_home_afterwards);
}

int main(void)
{
	MU_RUN_SUITE(smode_undo_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
