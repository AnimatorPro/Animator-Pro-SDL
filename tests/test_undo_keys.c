/* test_undo_keys.c - Home key bindings and Undo/Redo/Repeat button state. */

#define INPUT_INTERNALS
#include "minunit.h"

#include "idriver.h"
#include "input.h"
#include "jimk.h"
#include "menus.h"
#include "redo.h"
#include "softmenu.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"

static void test_setup(void)
{
}

static void test_teardown(void)
{
	vl.undoit = NULL;
	vl.redoit = NULL;
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(3) < 0) {
		return 0;
	}
	vl.undoit = stack_undo;
	vl.redoit = NULL;
	return undo_init() >= 0;
}

static int hits;
static void bump(void)
{
	hits++;
}

/* Run the Home key handler on key with the given modifier bits held. */
static bool press_home_key(SHORT key, ULONG mods)
{
	bool used;

	icb.hitstate |= KEYHIT;
	icb.state |= mods;
	icb.inkey = key;
	used = home_dokeys();
	icb.state &= ~mods;
	icb.hitstate &= ~KEYHIT;
	return used;
}

/* Starts with one undone step, so Redo is available, and Repeat counted. */
static int begin_with_redo(void)
{
	if (!begin()) {
		return 0;
	}
	undo_fixture_draw_pattern(1);
	if (undo_begin(UNDO_FRAME) < 0 || undo_perform() < 0) {
		return 0;
	}
	vl.redoit = bump;
	hits = 0;
	return redo_available();
}

MU_TEST(home_key_r_runs_repeat)
{
	mu_check(home_key_action('r') == menu_doredo);
	mu_check(begin_with_redo());
	mu_check(press_home_key('r', 0));
	mu_check(hits == 1);
	mu_check(redo_available());
}

MU_TEST(home_key_shift_r_runs_redo)
{
	mu_check(home_key_action('R') == menu_doredo_undo);
	mu_check(begin_with_redo());
	mu_check(press_home_key('R', KBLSHIFT));
	mu_check(hits == 0);
	mu_check(!redo_available());
	mu_check(undo_available());
}

MU_TEST(caps_lock_r_still_runs_repeat)
{
	mu_check(begin_with_redo());
	mu_check(press_home_key('R', KBCAPLOCK));
	mu_check(hits == 1);
	mu_check(redo_available());
	/* Shift with Caps Lock types 'r' but is still Shift+R */
	mu_check(press_home_key('r', KBCAPLOCK | KBRSHIFT));
	mu_check(hits == 1);
	mu_check(!redo_available());
}

/* Macro playback with no live input device to poll for an abort. */
static Errcode stub_input(Idriver* idr)
{
	(void)idr;
	return Success;
}
static Idr_library stub_idr_lib = {NULL, NULL, stub_input, NULL};
static Idriver stub_idr = {.lib = &stub_idr_lib};

/* Record one key press as a macro, play it back, and feed the replayed
 * input to the Home key handler. */
static bool replay_home_key(SHORT key, ULONG mods)
{
	Idriver* oidr = icb.idriver;
	bool used = false;

	icb.idriver = &stub_idr;
	qstart_macro();
	if (icb.macro_mode == MAKE_MACRO) {
		icb.state = KEYHIT | mods;
		icb.ostate = 0;
		icb.inkey = key;
		put_macro(true);
		close_macro();
		icb.state = 0;
		icb.inkey = 0;
		quse_macro();
		if (icb.macro_mode == USE_MACRO && get_macro_input() >= Success) {
			icb.hitstate = icb.state & KEYHIT;
			used = icb.inkey == key && home_dokeys();
		}
	}
	close_macro();
	icb.idriver = oidr;
	icb.state = icb.hitstate = 0;
	icb.inkey = 0;
	return used;
}

MU_TEST(macro_with_r_key_replays_repeat)
{
	mu_check(begin_with_redo());
	mu_check(replay_home_key('r', 0));
	mu_check(hits == 1);
	mu_check(redo_available());
	/* a recorded Shift+R replays as Redo */
	mu_check(replay_home_key('R', KBLSHIFT));
	mu_check(hits == 1);
	mu_check(!redo_available());
}

/* Home table letters as typed on a keyboard: Caps Lock or Shift give the
 * uppercase character; only the Shift modifier may pick a different entry. */
#ifdef WITH_POCO
static const char home_letters[] = "xbgmlnqudok";
#else
static const char home_letters[] = "xbgmlnqdok"; /* no 'u': Use Poco */
#endif

MU_TEST(home_keys_work_with_caps_lock)
{
	const char* c;

	for (c = home_letters; *c; ++c) {
		mu_check(home_key_action(*c) != NULL);
		mu_check(home_key_pressed(*c - 'a' + 'A', false) == home_key_action(*c));
	}
	/* through the Home key handler: Caps Lock + k toggles key color */
	{
		bool zc = vs.zero_clear;

		icb.hitstate |= KEYHIT;
		icb.state |= KBCAPLOCK;
		icb.inkey = 'K';
		mu_check(home_dokeys());
		mu_check(vs.zero_clear != zc);
		icb.inkey = 'k';
		mu_check(home_dokeys());
		mu_check(vs.zero_clear == zc);
		icb.state &= ~KBCAPLOCK;
		icb.hitstate &= ~KEYHIT;
	}
}

MU_TEST(home_keys_work_with_shift)
{
	const char* c;

	for (c = home_letters; *c; ++c) {
		mu_check(home_key_pressed(*c - 'a' + 'A', true) == home_key_action(*c));
	}
	{
		bool zc = vs.zero_clear;

		icb.hitstate |= KEYHIT;
		icb.state |= KBLSHIFT;
		icb.inkey = 'K';
		mu_check(home_dokeys());
		mu_check(vs.zero_clear != zc);
		icb.state &= ~KBLSHIFT;
		icb.state |= KBRSHIFT;
		mu_check(home_dokeys());
		mu_check(vs.zero_clear == zc);
		icb.state &= ~KBRSHIFT;
		icb.hitstate &= ~KEYHIT;
	}
}

MU_TEST(caps_lock_r_acts_as_unshifted_r)
{
	mu_check(home_key_pressed('R', false) == home_key_action('r'));
	mu_check(home_key_pressed('r', false) == home_key_action('r'));
}

MU_TEST(shifted_r_decided_by_shift_modifier_not_caps_lock)
{
	/* Shift alone gives 'R'; Shift with Caps Lock gives 'r' */
	mu_check(home_key_pressed('R', true) == home_key_action('R'));
	mu_check(home_key_pressed('r', true) == home_key_action('R'));
	mu_check(home_key_pressed('R', true) != home_key_pressed('R', false));
	mu_check(home_key_action('R') != NULL);
}

MU_TEST(hit_undo_key_matches_backspace)
{
	icb.hitstate |= KEYHIT;
	icb.inkey = '\b';
	mu_check(hit_undo_key());
	icb.hitstate &= ~KEYHIT;
	icb.inkey = '\b';
	mu_check(!hit_undo_key());
}

MU_TEST(hit_undo_key_ignores_f1)
{
	icb.hitstate |= KEYHIT;
	icb.inkey = FKEY1;
	mu_check(!hit_undo_key());
	icb.hitstate &= ~KEYHIT;
}

MU_TEST(home_shift_r_not_eaten_by_redo_button)
{
	mu_check(begin_with_redo());
	icb.hitstate |= KEYHIT;
	icb.inkey = 'R';
	/* the panel's buttons must not claim Shift+R ... */
	mu_check(button_keyhit(&quick_menu, quick_menu.mbs, NULL) == 0);
	mu_check(redo_available());
	icb.hitstate &= ~KEYHIT;
	/* ... so it reaches the Home keys, which run Redo */
	mu_check(press_home_key('R', KBLSHIFT));
	mu_check(hits == 0);
	mu_check(!redo_available());
}

MU_TEST(panel_undo_buttons_follow_stack)
{
	bool u, r;

	mu_check(begin());
	undo_redo_redraw_buttons();
	mu_check(palet2_undo_button_disabled());
	options_buttons_disabled(&u, &r);
	mu_check(u && r);
	undo_fixture_draw_pattern(1);
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	mu_check(!palet2_undo_button_disabled());
	options_buttons_disabled(&u, &r);
	mu_check(!u && r);
	mu_check(undo_perform() >= 0);
	options_buttons_disabled(&u, &r);
	mu_check(u && !r);
}

MU_TEST(other_key_tables_still_case_insensitive)
{
	static Keyequiv tab[] = {{"a", bump, KE_NOHIDE, 'r'}};

	hits = 0;
	icb.hitstate |= KEYHIT;
	mu_check(do_keyequiv('R', tab, 1));
	mu_check(do_keyequiv('r', tab, 1));
	mu_check(hits == 2);
	icb.hitstate &= ~KEYHIT;
}

MU_TEST(undo_button_disabled_iff_no_undo)
{
	mu_check(begin());
	mu_check(!undo_button_enabled());
	undo_fixture_draw_pattern(1);
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	mu_check(undo_button_enabled());
	mu_check(undo_perform() >= 0);
	mu_check(!undo_button_enabled());
}

MU_TEST(redo_button_disabled_iff_no_redo)
{
	mu_check(begin());
	mu_check(!redo_button_enabled());
	undo_fixture_draw_pattern(1);
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	mu_check(!redo_button_enabled());
	mu_check(undo_perform() >= 0);
	mu_check(redo_button_enabled());
	vl.undoit = NULL; /* modal override disables it */
	mu_check(!redo_button_enabled());
	vl.undoit = stack_undo;
	mu_check(redo_perform() >= 0);
	mu_check(!redo_button_enabled());
}

MU_TEST(repeat_button_disabled_iff_no_repeat)
{
	mu_check(begin());
	vl.redoit = NULL;
	mu_check(!repeat_button_enabled());
	vl.redoit = bump;
	mu_check(repeat_button_enabled());
}

MU_TEST_SUITE(undo_keys_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(home_key_r_runs_repeat);
	MU_RUN_TEST(home_key_shift_r_runs_redo);
	MU_RUN_TEST(caps_lock_r_still_runs_repeat);
	MU_RUN_TEST(macro_with_r_key_replays_repeat);
	MU_RUN_TEST(home_keys_work_with_caps_lock);
	MU_RUN_TEST(home_keys_work_with_shift);
	MU_RUN_TEST(caps_lock_r_acts_as_unshifted_r);
	MU_RUN_TEST(shifted_r_decided_by_shift_modifier_not_caps_lock);
	MU_RUN_TEST(hit_undo_key_matches_backspace);
	MU_RUN_TEST(hit_undo_key_ignores_f1);
	MU_RUN_TEST(home_shift_r_not_eaten_by_redo_button);
	MU_RUN_TEST(panel_undo_buttons_follow_stack);
	MU_RUN_TEST(other_key_tables_still_case_insensitive);
	MU_RUN_TEST(undo_button_disabled_iff_no_undo);
	MU_RUN_TEST(redo_button_disabled_iff_no_redo);
	MU_RUN_TEST(repeat_button_disabled_iff_no_repeat);
}

int main(void)
{
	MU_RUN_SUITE(undo_keys_suite);
	undo_fixture_shutdown();
	MU_REPORT();
	return MU_EXIT_CODE;
}
