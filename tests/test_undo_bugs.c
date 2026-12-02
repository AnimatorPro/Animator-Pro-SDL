/* test_undo_bugs.c - regression tests for bugs adjacent to undo. */

#include <stdlib.h>
#include <string.h>

#include "minunit.h"

#include "errcodes.h"
#include "flx.h"
#include "inks.h"
#include "mask.h"
#include "memory.h"
#include "pentools.h"
#include "pjassert.h"
#include "poly.h"
#include "timemenu.h"
#include "undo_fixture.h"
#include "vpsubs.h"

static void test_setup(void)
{
}

static void test_teardown(void)
{
	undo_fixture_cleanup();
}

static unsigned long undof_checksum(void)
{
	Rcel* c = undof;
	unsigned long sum = 5381;
	Pixel row[1024];
	int x, y;
	const UBYTE* cm = (const UBYTE*)c->cmap->ctab;

	for (y = 0; y < c->height; y++) {
		pj_get_hseg(c, row, 0, y, c->width);
		for (x = 0; x < c->width; x++) {
			sum = sum * 33 + row[x];
		}
	}
	for (x = 0; x < COLORS * 3; x++) {
		sum = sum * 33 + cm[x];
	}
	return sum;
}

MU_TEST(mask_is_present_reports_pushed_mask_on_disk)
{
	mu_check(undo_fixture_init(2) >= 0);
	mu_check(!mask_is_present());
	mu_check(alloc_the_mask() >= Success);
	mu_check(mask_is_present());
	mu_check(push_most() >= Success);
	/* the mask now lives only on disk */
	mu_check(mask_rast == NULL);
	mu_check(mask_is_present());
	pop_most();
	mu_check(mask_rast != NULL);
	free_the_mask();
}

MU_TEST(set_first_frame_preserves_every_index_entry)
{
	int n, i, first;
	LONG sz;
	Flx* old;
	Flx* want;

	mu_check(undo_fixture_init(2) >= 0);
	sz = pj_fli_cel_cbuf_size(vb.pencel);
	n = (int)(sz / sizeof(Flx)) + 60; /* index larger than the cel buffer */
	undo_fixture_cleanup();
	mu_check(undo_fixture_init(n) >= 0);
	mu_check(undo_fixture_frame_count() == n);
	mu_check((LONG)flix.hdr.frames_in_table * (LONG)sizeof(Flx) > sz);

	/* make the last frames distinct so their index entries differ */
	for (i = n - 3; i < n; i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(i);
	}
	undo_fixture_seek(0);

	old = malloc(sizeof(Flx) * flix.hdr.frames_in_table);
	want = malloc(sizeof(Flx) * flix.hdr.frames_in_table);
	mu_check(old != NULL && want != NULL);
	memcpy(old, flix.idx, sizeof(Flx) * flix.hdr.frames_in_table);
	memcpy(want, old, sizeof(Flx) * flix.hdr.frames_in_table);

	first = 10;
	for (i = 1; i <= n; i++) {
		want[i] = old[((first + i - 1) % n) + 1];
	}
	mu_check(set_first_frame(first) >= Success);
	mu_check(memcmp(flix.idx + 1, want + 1, sizeof(Flx) * n) == 0);
	free(old);
	free(want);
}

MU_TEST(insert_frames_with_dirty_frame_keeps_undof_current)
{
	unsigned long sum;

	mu_check(undo_fixture_init(5) >= 0);
	undo_fixture_seek(2);
	undo_fixture_draw_pattern(7);
	sum = undo_fixture_checksum();
	mu_check(insert_after_current(2) >= Success);
	mu_check(undo_fixture_frame() == 2);
	mu_check(undo_fixture_frame_count() == 7);
	mu_check(undo_fixture_checksum() == sum);
	mu_check(undof_checksum() == sum);
}

MU_TEST(spread_frames_with_dirty_frame_keeps_undof_current)
{
	unsigned long sum;

	mu_check(undo_fixture_init(4) >= 0);
	undo_fixture_seek(2);
	undo_fixture_draw_pattern(9);
	sum = undo_fixture_checksum();
	spread_flx_frames(2);
	mu_check(undo_fixture_frame_count() == 8);
	mu_check(undof_checksum() == sum);
}

MU_TEST(set_frame_count_with_dirty_frame_keeps_undof_current)
{
	unsigned long sum;

	mu_check(undo_fixture_init(5) >= 0);
	undo_fixture_seek(2);
	undo_fixture_draw_pattern(11);
	sum = undo_fixture_checksum();
	mu_check(set_flx_length(8) >= Success);
	mu_check(undo_fixture_frame_count() == 8);
	mu_check(undo_fixture_frame() == 2);
	mu_check(undof_checksum() == sum);
}

/* Edge on a frame with an island: edge1 must report Success.  csd_edge1 left
 * its result unset on the success path, so an optimised build returned
 * whatever was in the register and redo/Poco saw the edge fail. */
MU_TEST(edge1_reports_success)
{
	int x, y;

	mu_check(undo_fixture_init(2) >= 0);
	if (vl.ink == NULL) {
		attatch_inks();
	}
	for (y = 0; y < vb.pencel->height; y++) {
		for (x = 0; x < vb.pencel->width; x++) {
			pj_put_dot(vb.pencel, (x >= 20 && x < 40 && y >= 20 && y < 40) ? 7 : 3, x, y);
		}
	}
	save_undo();
	vs.ccolor = 250;
	mu_assert_int_eq(Success, edge1(7));
}

/* A poly save that cannot open its file reports the error without closing a
 * file it never opened (that tripped xffclose's pj_assert). */
MU_TEST(save_poly_open_failure_closes_nothing)
{
	LLpoint pts[1];
	Poly poly;
	unsigned long before = pj_assert_failures;

	memset(pts, 0, sizeof(pts));
	pts[0].next = &pts[0];
	memset(&poly, 0, sizeof(poly));
	poly.pt_count = 1;
	poly.clipped_list = pts;
	mu_check(save_poly("/no/such/dir/for/animator/x.ply", &poly) < Success);
	mu_assert_int_eq((int)before, (int)pj_assert_failures);
}

/* The default build is optimised but keeps asserts: NDEBUG must not be set,
 * and a failing pj_assert must be counted and reported. */
MU_TEST(asserts_are_compiled_in)
{
	unsigned long before = pj_assert_failures;
	int zero = 0;

#ifdef NDEBUG
	mu_fail("NDEBUG is defined: asserts are compiled out");
#endif
	mu_check(!pj_assert(zero != 0));
	mu_check(pj_assert_failures == before + 1);
}

MU_TEST_SUITE(undo_bugs_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(mask_is_present_reports_pushed_mask_on_disk);
	MU_RUN_TEST(set_first_frame_preserves_every_index_entry);
	MU_RUN_TEST(insert_frames_with_dirty_frame_keeps_undof_current);
	MU_RUN_TEST(spread_frames_with_dirty_frame_keeps_undof_current);
	MU_RUN_TEST(set_frame_count_with_dirty_frame_keeps_undof_current);
	MU_RUN_TEST(edge1_reports_success);
	MU_RUN_TEST(save_poly_open_failure_closes_nothing);
	MU_RUN_TEST(asserts_are_compiled_in);
}

int main(void)
{
	MU_RUN_SUITE(undo_bugs_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
