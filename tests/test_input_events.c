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
#include "undo_fixture.h"

static void test_setup(void)
{
}

static void test_teardown(void)
{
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

MU_TEST_SUITE(input_events_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(sdl_quit_event_leaves_a_quit_pending);
	MU_RUN_TEST(home_asks_the_quit_question_for_a_pending_quit);
	MU_RUN_TEST(home_does_not_ask_without_a_quit);
}

int main(void)
{
	MU_RUN_SUITE(input_events_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
