/* test_input_events.c - what the input layer does with the system's quit
 * request, and how its timed waits wait. */

#define INPUT_INTERNALS
#include "minunit.h"

#include <SDL3/SDL.h>

#include "errcodes.h"
#include "idr_sdl.h"
#include "idriver.h"
#include "input.h"
#include "jimk.h"
#include "pj_sdl.h"
#include "present.h"
#include "undo_fixture.h"
#include "vpsubs.h"

static void test_setup(void)
{
}

static void use_fake_clock(bool on);

static void test_teardown(void)
{
	use_fake_clock(false);
	pj_clear_quit();
	undo_fixture_cleanup();
}

/* ---- a stand-in input driver ---- */

/* Answers each poll with Escape and a right click when 'cancelling', else
 * with nothing, or with key_at_key once the fake clock reaches key_at. */
static int polls;
static bool cancelling;
static USHORT key_at_key;
static long key_at = -1;
static long fake_ms;

static Errcode stub_input(Idriver* idr)
{
	polls++;
	idr->key_code = 0;
	if (cancelling) {
		idr->key_code = ESCKEY;
		idr->buttons ^= MBRIGHT;
	} else if (key_at >= 0 && fake_ms >= key_at) {
		idr->key_code = key_at_key;
		key_at = -1;
	}
	return Success;
}
static Idr_library stub_lib = {NULL, NULL, stub_input, NULL};
static Idriver stub_idr;
static Idriver* saved_idr;

static void install_stub(void)
{
	saved_idr = icb.idriver;
	stub_idr = *saved_idr;
	stub_idr.lib = &stub_lib;
	stub_idr.does_keys = 1;
	stub_idr.buttons = 0;
	polls = 0;
	cancelling = false;
	key_at = -1;
	icb.idriver = &stub_idr;
}

static void remove_stub(void)
{
	icb.idriver = saved_idr;
	icb.state = icb.hitstate = 0;
	icb.inkey = 0;
	cancelling = false;
	key_at = -1;
}

/* ---- the system's quit request (SIGTERM, SIGINT, the close button) ---- */

/* SDL's quit event, read by the SDL input driver, leaves a quit pending
 * and wakes the waiting loop with QUITKEY. */
MU_TEST(sdl_quit_event_leaves_a_quit_pending)
{
	SDL_Event ev;
	Idriver* idr;

	mu_check(undo_fixture_init(1) >= 0);
	idr = (Idriver*)icb.idriver;
	pj_clear_quit();
	SDL_zero(ev);
	ev.type = SDL_EVENT_QUIT;
	mu_check(SDL_PushEvent(&ev));
	mu_check((*idr->lib->input)(idr) >= Success);
	mu_check(pj_quit_pending());
	mu_assert_int_eq(QUITKEY, idr->key_code);
	/* the key reaches the loop as a key hit */
	mu_check(SDL_PushEvent(&ev));
	icb.waithit = KEYHIT;
	mu_check(_poll_input(0));
	icb.waithit = 0;
	mu_assert_int_eq(QUITKEY, (USHORT)icb.inkey);
}

/* Home answers a pending quit with the usual Quit question (cancelled
 * here, so Animator goes on), and the request is then spent. */
MU_TEST(home_asks_the_quit_question_for_a_pending_quit)
{
	mu_check(undo_fixture_init(1) >= 0);
	pj_request_quit();
	install_stub();
	cancelling = true;
	mu_check(home_dokeys());
	remove_stub();
	mu_check(polls > 0); /* the question was up, and was cancelled */
	mu_check(!pj_quit_pending());
}

/* Without a quit pending, Home's keys do nothing for no input. */
MU_TEST(home_does_not_ask_without_a_quit)
{
	mu_check(undo_fixture_init(1) >= 0);
	install_stub();
	icb.state = icb.hitstate = 0;
	home_dokeys();
	remove_stub();
	mu_assert_int_eq(0, polls);
}

/* ---- timed waits: the fake clock moves only when a wait waits ---- */

/* A loop that reads the clock without waiting still sees time pass, a
 * millisecond per thousand reads, so a spinning wait ends (and fails). */
static long clock_reads;
static int waits;

static long fake_clock(void)
{
	if (++clock_reads % 1000 == 0) {
		fake_ms++;
	}
	return fake_ms;
}

static void fake_wait(int millis)
{
	waits++;
	fake_ms += millis;
}

static void use_fake_clock(bool on)
{
	if (on) {
		fake_ms = 1000;
		clock_reads = 0;
		waits = 0;
		pj_sdl_set_clock_hook(fake_clock);
		pj_set_input_wait_hook(fake_wait);
		pj_sdl_set_delay_hook(fake_wait);
	} else {
		pj_sdl_set_clock_hook(NULL);
		pj_set_input_wait_hook(NULL);
		pj_sdl_set_delay_hook(NULL);
		pj_sdl_set_present_interval(-1);
		pj_sdl_set_present_hook(NULL, NULL);
	}
}

MU_TEST(wait_millis_sleeps_rather_than_spins)
{
	mu_check(undo_fixture_init(1) >= 0);
	use_fake_clock(true);
	wait_millis(100);
	use_fake_clock(false);
	mu_check(fake_ms >= 1100);
	mu_check(waits >= 100 / 15);
	mu_check(waits <= 20);
	mu_check(clock_reads < 200);
}

MU_TEST(timed_wait_input_waits_out_its_timeout_without_spinning)
{
	Errcode err;

	mu_check(undo_fixture_init(1) >= 0);
	install_stub();
	use_fake_clock(true);
	err = timed_wait_input(KEYHIT, 200);
	use_fake_clock(false);
	remove_stub();
	mu_assert_int_eq(Err_timeout, err);
	mu_check(fake_ms >= 1200);
	mu_check(polls <= 60);
	mu_check(clock_reads < 300);
}

MU_TEST(timed_wait_input_returns_when_the_input_comes)
{
	Errcode err;

	mu_check(undo_fixture_init(1) >= 0);
	install_stub();
	use_fake_clock(true);
	key_at = 1050;
	key_at_key = 'a';
	err = timed_wait_input(KEYHIT, 200);
	use_fake_clock(false);
	remove_stub();
	mu_assert_int_eq(Success, err);
	mu_check(fake_ms >= 1050);
	mu_check(fake_ms < 1100);
}

MU_TEST(wait_til_waits_until_the_time_without_spinning)
{
	Errcode err;

	mu_check(undo_fixture_init(1) >= 0);
	install_stub();
	use_fake_clock(true);
	err = wait_til(1120);
	use_fake_clock(false);
	remove_stub();
	mu_assert_int_eq(Err_timeout, err);
	mu_check(fake_ms >= 1120);
	mu_check(polls <= 40);
	mu_check(clock_reads < 200);
}

/* A wait of n fields takes n fields' time (they no longer wait for a
 * vertical blank), polling a few times a field at most. */
MU_TEST(vsync_wait_input_fields_take_their_time)
{
	Errcode err;

	mu_check(undo_fixture_init(1) >= 0);
	install_stub();
	use_fake_clock(true);
	err = vsync_wait_input(KEYHIT, 10);
	use_fake_clock(false);
	remove_stub();
	mu_assert_int_eq(Err_timeout, err);
	mu_check(fake_ms >= 1000 + 10 * 15);
	mu_check(polls <= 40);
	mu_check(clock_reads < 300);
}

MU_TEST(vsync_wait_input_returns_when_the_input_comes)
{
	Errcode err;

	mu_check(undo_fixture_init(1) >= 0);
	install_stub();
	use_fake_clock(true);
	key_at = 1040;
	key_at_key = 'a';
	err = vsync_wait_input(KEYHIT, 10);
	use_fake_clock(false);
	remove_stub();
	mu_assert_int_eq(Success, err);
	mu_check(fake_ms >= 1040);
	mu_check(fake_ms < 1000 + 10 * 15);
}

/* ---- presents keep to the display's refresh ---- */

#define MAX_PRESENTS 8
static int presents_seen;
static long present_at[MAX_PRESENTS];

static void count_present(void* data)
{
	(void)data;
	if (presents_seen < MAX_PRESENTS) {
		present_at[presents_seen] = fake_ms;
	}
	presents_seen++;
}

/* Something new to show at every sync, faster than the display: each sync
 * still presents (none is dropped), but a refresh interval apart; after a
 * pause the next present does not wait. */
MU_TEST(presents_are_held_to_the_refresh_interval)
{
	int i, waits_before;

	mu_check(undo_fixture_init(1) >= 0);
	use_fake_clock(true);
	pj_sdl_set_present_interval(15);
	presents_seen = 0;
	pj_sdl_set_present_hook(count_present, NULL);
	for (i = 0; i < 4; i++) {
		pj_present_invalidate();
		wait_sync();
	}
	mu_assert_int_eq(4, presents_seen);
	for (i = 1; i < 4; i++) {
		mu_check(present_at[i] - present_at[i - 1] >= 15);
	}
	mu_check(present_at[3] - present_at[0] < 3 * 15 + 3);
	fake_ms += 100;
	waits_before = waits;
	pj_present_invalidate();
	wait_sync();
	use_fake_clock(false);
	mu_assert_int_eq(5, presents_seen);
	mu_assert_int_eq(waits_before, waits);
}

/* Headless there is no display: presents are not held back. */
MU_TEST(headless_presents_have_no_interval)
{
	mu_check(undo_fixture_init(1) >= 0);
	pj_sdl_set_present_interval(-1);
	mu_assert_int_eq(0, pj_sdl_present_interval());
}

/* What the picture's colour 5 was in the table when the screen was
 * presented. */
static uint32_t presented_colour5;

static void note_colour5(void* data)
{
	(void)data;
	presented_colour5 = pj_present_table()[5] & 0xFFFFFFu;
	presents_seen++;
}

/* A new colour map shows in the frame that presents it, not a frame later:
 * a present in the old colours is the odd-coloured frame ani showed on
 * starting, when the restored picture was presented before its palette. */
MU_TEST(see_cmap_presents_the_new_colours)
{
	Rgb3* c;

	mu_check(undo_fixture_init(1) >= 0);
	presents_seen = 0;
	pj_sdl_set_present_hook(note_colour5, NULL);
	c = vb.screen->wndo.cmap->ctab + 5;
	c->r = 0x12;
	c->g = 0x34;
	c->b = 0x56;
	pj_present_invalidate();
	see_cmap();
	pj_sdl_set_present_hook(NULL, NULL);
	mu_assert_int_eq(1, presents_seen);
	mu_assert_int_eq(0x123456, (int)presented_colour5);
}

MU_TEST_SUITE(input_events_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(sdl_quit_event_leaves_a_quit_pending);
	MU_RUN_TEST(home_asks_the_quit_question_for_a_pending_quit);
	MU_RUN_TEST(home_does_not_ask_without_a_quit);
	MU_RUN_TEST(wait_millis_sleeps_rather_than_spins);
	MU_RUN_TEST(timed_wait_input_waits_out_its_timeout_without_spinning);
	MU_RUN_TEST(timed_wait_input_returns_when_the_input_comes);
	MU_RUN_TEST(wait_til_waits_until_the_time_without_spinning);
	MU_RUN_TEST(vsync_wait_input_fields_take_their_time);
	MU_RUN_TEST(vsync_wait_input_returns_when_the_input_comes);
	MU_RUN_TEST(presents_are_held_to_the_refresh_interval);
	MU_RUN_TEST(headless_presents_have_no_interval);
	MU_RUN_TEST(see_cmap_presents_the_new_colours);
}

int main(void)
{
	MU_RUN_SUITE(input_events_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
