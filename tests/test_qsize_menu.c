/* test_qsize_menu.c - the width and height panel behind Qsize
 * (src/qsizemenu.c), driven through its real input loop with scripted mouse
 * clicks (script_input.h): the presets, Set Size, Cancel, the min .. max range,
 * and the flic format menu it is modelled on still working on its own. */

#include <stdio.h>
#include <string.h>

#include "minunit.h"

#include "errcodes.h"
#include "input.h"
#include "jimk.h"
#include "vpmenus.h"

#include "script_input.h"
#include "undo_fixture.h"

/* Centres of the panel's buttons, which sits at the top of the 320 x 200
 * screen (qsizemenu.c). */
#define SMALL_X 43
#define SMALL_Y 19
#define MEDIUM_X 43
#define MEDIUM_Y 32
#define LARGE_X 43
#define LARGE_Y 48
#define OK_X 143
#define OK_Y 48
#define CANCEL_X 258
#define CANCEL_Y 48

/* The flic format menu's Cancel. */
#define FLIC_CANCEL_X 276
#define FLIC_CANCEL_Y 48

/* A left click at x,y: move there, press, hold, release, rest. */
#define CLICK(x, y)                                                                         \
	{x, y, 0, NULL, 0}, {x, y, MBPEN, NULL, 0}, {x, y, MBPEN, NULL, 0}, {x, y, 0, NULL, 0}, \
		{x, y, 0, NULL, 0}

static Errcode run_menu(const Input_step* steps, int count, SHORT* w, SHORT* h, SHORT min,
						SHORT max)
{
	Errcode err;

	install_driver(160, 150, steps, count);
	err = go_qsize_menu(w, h, min, max, "Test size");
	remove_driver();
	return err;
}

MU_TEST(a_preset_chooses_its_size)
{
	static const Input_step steps[] = {CLICK(MEDIUM_X, MEDIUM_Y)};
	SHORT w = 100, h = 50;

	mu_check(undo_fixture_init_size(1, 320, 200) >= Success);
	mu_assert_int_eq(Success, run_menu(steps, Array_els(steps), &w, &h, 1, 4096));
	mu_assert_int_eq(512, w);
	mu_assert_int_eq(512, h);
}

MU_TEST(ok_keeps_the_starting_size)
{
	static const Input_step steps[] = {CLICK(OK_X, OK_Y)};
	SHORT w = 256, h = 128;

	mu_check(undo_fixture_init_size(1, 320, 200) >= Success);
	mu_assert_int_eq(Success, run_menu(steps, Array_els(steps), &w, &h, 1, 4096));
	mu_assert_int_eq(256, w);
	mu_assert_int_eq(128, h);
}

MU_TEST(cancel_leaves_the_size_alone)
{
	static const Input_step steps[] = {CLICK(CANCEL_X, CANCEL_Y)};
	SHORT w = 77, h = 33;

	mu_check(undo_fixture_init_size(1, 320, 200) >= Success);
	mu_check(run_menu(steps, Array_els(steps), &w, &h, 1, 4096) == Err_abort);
	mu_assert_int_eq(77, w);
	mu_assert_int_eq(33, h);
}

MU_TEST(the_size_is_held_to_min_and_max)
{
	/* 1024 and 512 are past max, so their clicks do nothing; 256 is not */
	static const Input_step big[] = {CLICK(LARGE_X, LARGE_Y), CLICK(MEDIUM_X, MEDIUM_Y),
									 CLICK(SMALL_X, SMALL_Y)};
	static const Input_step ok[] = {CLICK(OK_X, OK_Y)};
	SHORT w = 100, h = 50;

	mu_check(undo_fixture_init_size(1, 320, 200) >= Success);
	mu_assert_int_eq(Success, run_menu(big, Array_els(big), &w, &h, 1, 300));
	mu_assert_int_eq(256, w);
	mu_assert_int_eq(256, h);

	/* a starting size outside the range comes back inside it */
	w = 5000;
	h = 2;
	mu_assert_int_eq(Success, run_menu(ok, Array_els(ok), &w, &h, 8, 4096));
	mu_assert_int_eq(4096, w);
	mu_assert_int_eq(8, h);

	/* a range that is not one is refused without showing anything */
	mu_assert_int_eq(Err_parameter_range, go_qsize_menu(&w, &h, 0, 10, NULL));
	mu_assert_int_eq(Err_parameter_range, go_qsize_menu(&w, &h, 20, 10, NULL));
}

MU_TEST(the_flic_format_menu_still_works)
{
	static const Input_step steps[] = {CLICK(FLIC_CANCEL_X, FLIC_CANCEL_Y)};
	Rectangle r;

	mu_check(undo_fixture_init_size(1, 320, 200) >= Success);
	install_driver(160, 150, steps, Array_els(steps));
	mu_check(go_format_menu(&r) == Err_abort);
	remove_driver();
	mu_assert_int_eq(320, vb.pencel->width);
	mu_assert_int_eq(200, vb.pencel->height);
}

MU_TEST_SUITE(qsize_suite)
{
	MU_RUN_TEST(a_preset_chooses_its_size);
	MU_RUN_TEST(ok_keeps_the_starting_size);
	MU_RUN_TEST(cancel_leaves_the_size_alone);
	MU_RUN_TEST(the_size_is_held_to_min_and_max);
	MU_RUN_TEST(the_flic_format_menu_still_works);
}

int main(void)
{
	MU_RUN_SUITE(qsize_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
