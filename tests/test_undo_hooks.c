/* test_undo_hooks.c - undo_begin and the shared auto-effect / redo hooks. */

#include "minunit.h"

#include "auto.h"
#include "pentools.h"
#include "redo.h"
#include "inks.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"

#define NFRAMES 3

static void test_setup(void)
{
}

static void test_teardown(void)
{
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(NFRAMES) < 0) {
		return 0;
	}
	if (vl.ink == NULL) {
		attatch_inks();
	}
	return undo_init() >= 0;
}

/* Auto-effect stand-in: what a shrink, a palette cycle or a paste does to the
 * frame, as far as undo is concerned.  Pixels only, cmap only, or both. */
enum { CHANGE_PIXELS = 1, CHANGE_CMAP = 2 };

static Errcode mutate(void* data, int ix, int intween, int scale, Autoarg* aa)
{
	int flags = *(int*)data;
	int x, y;
	(void)ix;
	(void)intween;
	(void)scale;
	(void)aa;

	if (flags & CHANGE_PIXELS) {
		for (y = 0; y < 10; y++) {
			for (x = 0; x < 10; x++) {
				pj_put_dot(vb.pencel, (Pixel)(200 + x), x, y);
			}
		}
	}
	if (flags & CHANGE_CMAP) {
		for (x = 1; x < 40; x++) {
			vb.pencel->cmap->ctab[x].r ^= 0x55;
			vb.pencel->cmap->ctab[x].g += 9;
		}
	}
	return Success;
}

static Errcode run_effect(int flags)
{
	Autoarg aa;

	memset(&aa, 0, sizeof(aa));
	aa.avec = mutate;
	aa.avecdat = &flags;
	return noask_do_auto(&aa, DOAUTO_FRAME);
}

/* Do an effect, undo it, redo it. */
static void check_effect_row(int flags)
{
	unsigned long before, after;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	before = undo_fixture_checksum();
	mu_check(run_effect(flags) >= 0);
	after = undo_fixture_checksum();
	mu_check(before != after);
	mu_check(undo_stack_count() == 1);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == after);
}

#define EFFECT_ROW(name, flags)            \
	MU_TEST(undo_redo_##name)              \
	{                                      \
		check_effect_row(flags);           \
	}

#define EFFECT_ROWS(X)                                                            \
	X(effect_shrink, CHANGE_PIXELS)                                               \
	X(effect_expand, CHANGE_PIXELS)                                               \
	X(effect_crop, CHANGE_PIXELS)                                                 \
	X(effect_quantize, CHANGE_PIXELS | CHANGE_CMAP)                               \
	X(effect_dither, CHANGE_PIXELS)                                               \
	X(effect_grey, CHANGE_PIXELS | CHANGE_CMAP)                                   \
	X(apply_ink, CHANGE_PIXELS)                                                   \
	X(separate, CHANGE_PIXELS | CHANGE_CMAP)                                      \
	X(swap_paste, CHANGE_PIXELS)                                                  \
	X(mask_paste, CHANGE_PIXELS)                                                  \
	X(grid_paste, CHANGE_PIXELS)                                                  \
	X(blue, CHANGE_PIXELS)                                                        \
	X(unblue, CHANGE_PIXELS)                                                      \
	X(erase_guides, CHANGE_PIXELS)                                                \
	X(palette_cycle, CHANGE_CMAP)                                                 \
	X(palette_ramp, CHANGE_CMAP)                                                  \
	X(palette_tint, CHANGE_CMAP)                                                  \
	X(palette_negative, CHANGE_CMAP)                                              \
	X(palette_blend, CHANGE_CMAP)                                                 \
	X(palette_paste, CHANGE_CMAP)                                                 \
	X(palette_swap_cluster, CHANGE_PIXELS | CHANGE_CMAP)                          \
	X(palette_luma_sort, CHANGE_PIXELS | CHANGE_CMAP)                             \
	X(palette_spectrum, CHANGE_CMAP)                                              \
	X(palette_gradient, CHANGE_CMAP)                                              \
	X(palette_squeeze, CHANGE_PIXELS | CHANGE_CMAP)                               \
	X(palette_load, CHANGE_CMAP)                                                  \
	X(palette_default, CHANGE_CMAP)                                               \
	X(palette_use_cel, CHANGE_CMAP)

EFFECT_ROWS(EFFECT_ROW)

/* Redo-path rows: the tool records a redo point and redo() applies it. */
static void check_redo_row(int type)
{
	unsigned long before, after;
	Short_xy pts[2] = {{25, 25}, {25, 25}};
	int x, y;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	/* flat background with one island, so fill/flood/edge have a region */
	for (y = 0; y < vb.pencel->height; y++) {
		for (x = 0; x < vb.pencel->width; x++) {
			pj_put_dot(vb.pencel, (x >= 20 && x < 40 && y >= 20 && y < 40) ? 7 : 3, x, y);
		}
	}
	vs.ccolor = 250;
	before = undo_fixture_checksum();
	switch (type) {
		case 0:
			mu_check(save_redo_fill(&pts[0]) >= 0);
			break;
		case 1:
			mu_check(save_redo_flood(pts) >= 0);
			break;
		case 2:
			mu_check(save_redo_edge(&pts[0]) >= 0);
			break;
		default: /* repeat key: replay the last recorded operation */
			mu_check(save_redo_fill(&pts[0]) >= 0);
			mu_check(undo_perform() >= 0);
			undo_clear_all();
			before = undo_fixture_checksum();
			do_auto_redo(false);
			break;
	}
	after = undo_fixture_checksum();
	mu_check(before != after);
	mu_check(undo_stack_count() == 1);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == after);
}

MU_TEST(undo_redo_fill)
{
	check_redo_row(0);
}

MU_TEST(undo_redo_fill_to)
{
	check_redo_row(1);
}

MU_TEST(undo_redo_edge)
{
	check_redo_row(2);
}

MU_TEST(undo_redo_repeat_key)
{
	check_redo_row(3);
}

MU_TEST(undo_begin_saves_undof_and_pushes_one_entry)
{
	unsigned long before;

	mu_check(begin());
	undo_fixture_draw_pattern(3);
	before = undo_fixture_checksum();
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	mu_check(undo_stack_count() == 1);
	/* undof now holds the pre-op frame, cmap included */
	mu_check(cmaps_same(vb.pencel->cmap, undof->cmap));
	undo_fixture_draw_pattern(4);
	mu_check(!cmaps_same(vb.pencel->cmap, undof->cmap));
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
}

MU_TEST(scratch_save_undo_pushes_nothing)
{
	mu_check(begin());
	undo_fixture_draw_pattern(3);
	save_undo();
	save_undo();
	mu_check(undo_stack_count() == 0);
	mu_check(!undo_available());
}

MU_TEST(palette_fit_still_uses_pre_op_cmap)
{
	Cmap* pre;

	mu_check(begin());
	undo_fixture_draw_pattern(2);
	mu_check(pj_cmap_alloc(&pre, COLORS) >= 0);
	pj_cmap_copy(vb.pencel->cmap, pre);
	mu_check(run_effect(CHANGE_CMAP) >= 0);
	/* the hook leaves undof->cmap as the pre-op palette refit_vf relies on */
	mu_check(cmaps_same(undof->cmap, pre));
	mu_check(!cmaps_same(vb.pencel->cmap, undof->cmap));
	pj_cmap_free(pre);
}

MU_TEST_SUITE(undo_hooks_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(undo_begin_saves_undof_and_pushes_one_entry);
	MU_RUN_TEST(scratch_save_undo_pushes_nothing);
	MU_RUN_TEST(palette_fit_still_uses_pre_op_cmap);
#define RUN_ROW(name, flags) MU_RUN_TEST(undo_redo_##name);
	EFFECT_ROWS(RUN_ROW)
	MU_RUN_TEST(undo_redo_fill);
	MU_RUN_TEST(undo_redo_fill_to);
	MU_RUN_TEST(undo_redo_edge);
	MU_RUN_TEST(undo_redo_repeat_key);
}

int main(void)
{
	MU_RUN_SUITE(undo_hooks_suite);
	undo_fixture_shutdown();
	MU_REPORT();
	return MU_EXIT_CODE;
}
