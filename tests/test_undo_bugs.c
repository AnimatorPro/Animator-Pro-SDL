/* test_undo_bugs.c - regression tests for bugs adjacent to undo. */

#define INPUT_INTERNALS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "minunit.h"

#include "errcodes.h"
#include "fli.h"
#include "flicel.h"
#include "flx.h"
#include "idriver.h"
#include "inkdot.h"
#include "inks.h"
#include "input.h"
#include "mask.h"
#include "memory.h"
#include "palmenu.h"
#include "pentools.h"
#include "pjassert.h"
#include "poly.h"
#include "qpoco.h"
#include "rcel.h"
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

/* ---- reads of variables a path never set (-Wsometimes-uninitialized) ---- */

/* Crystal ink at the left edge: the missing left neighbour counts as the
 * centre pixel again.  cry_dot added the other neighbours to an unset sum. */
MU_TEST(crystal_ink_at_the_left_edge_sums_only_real_neighbours)
{
	int x, y;
	Pixel want;

	mu_check(undo_fixture_init(2) >= 0);
	for (y = 0; y < undof->height; y++) {
		for (x = 0; x < undof->width; x++) {
			pj_put_dot(undof, (Pixel)(x * 3 + y * 5 + 1), x, y);
		}
	}
	y = 10;
	want = (Pixel)(pj_get_dot(undof, 1, y) + pj_get_dot(undof, 0, y - 1) +
				   pj_get_dot(undof, 0, y + 1) + pj_get_dot(undof, 0, y));
	mu_assert_int_eq(want, cry_dot(NULL, 0, y));
	/* and inside, where all four neighbours exist */
	want = (Pixel)(pj_get_dot(undof, 4, y) + pj_get_dot(undof, 6, y) + pj_get_dot(undof, 5, y - 1) +
				   pj_get_dot(undof, 5, y + 1));
	mu_assert_int_eq(want, cry_dot(NULL, 5, y));
}

/* A cel whose fli cannot be created: make1_flicel reports the error, leaves
 * no cel, and the rcel is still the caller's.  It used to clear a field
 * through a Flicel pointer it never set. */
MU_TEST(make1_flicel_that_cannot_create_its_fli_leaves_the_rcel_to_the_caller)
{
	char tempname[1024];
	Flicel* fc = (Flicel*)&fc; /* not NULL, so clearing it is seen */
	Rcel* rc = NULL;
	void* token;
	Errcode err;

	mu_check(undo_fixture_init(2) >= 0);
	mu_check(alloc_pencel(&rc) >= Success);
	snprintf(tempname, sizeof(tempname), "%s/celinfo.tmp", undo_fixture_dir());
	token = undo_fixture_errors_to_stderr(true, NULL);
	err = make1_flicel(tempname, "/no/such/dir/for/animator/cel.flc", &fc, rc);
	undo_fixture_errors_to_stderr(false, token);
	mu_check(err < Success);
	mu_check(fc == NULL);
	/* still a whole rcel, freed here once */
	mu_assert_int_eq(vb.pencel->width, rc->width);
	pj_rcel_free(rc);
}

/* Playing with no flic open plays nothing and succeeds; the result was
 * unset on that path. */
MU_TEST(vp_playit_with_no_flic_open_returns_success)
{
	void* xf;
	Errcode err;

	mu_check(undo_fixture_init(2) >= 0);
	xf = flix.xf;
	flix.xf = NULL;
	err = vp_playit(3);
	flix.xf = xf;
	mu_assert_int_eq(Success, err);
}

/* An input driver that answers every poll with Escape and a right click:
 * any requester it meets is cancelled. */
static int escape_polls;
static Errcode escape_input(Idriver* idr)
{
	escape_polls++;
	idr->key_code = ESCKEY;
	idr->buttons ^= MBRIGHT;
	return Success;
}
static Idr_library escape_lib = {NULL, NULL, escape_input, NULL};

/* Run fn with every requester it shows cancelled. */
static void run_cancelling(void (*fn)(void))
{
	Idriver* oidr = icb.idriver;
	Idriver idr = *oidr;

	idr.lib = &escape_lib;
	idr.does_keys = 1;
	idr.buttons = 0;
	escape_polls = 0;
	icb.idriver = &idr;
	fn();
	icb.idriver = oidr;
	icb.state = icb.hitstate = 0;
	icb.inkey = 0;
}

/* Palette > Squeeze, cancelled at the "how many colours" prompt: nothing
 * changes.  do_cpack went on to report an unset error code. */
MU_TEST(squeeze_cancelled_at_the_prompt_changes_nothing)
{
	unsigned long sum;

	mu_check(undo_fixture_init(2) >= 0);
	undo_fixture_draw_pattern(3);
	sum = undo_fixture_checksum();
	run_cancelling(cpack);
	mu_check(escape_polls > 0); /* the prompt was shown and cancelled */
	mu_check(undo_fixture_checksum() == sum);
}

#ifdef WITH_POCO
/* Qscroll with no button texts shows the stock buttons; it read the info
 * button's text through an unset pointer. */
static Errcode qscroll_result;
static void run_qscroll_script(void)
{
	char path[1024];
	FILE* f;

	snprintf(path, sizeof(path), "%s/qscroll.poc", undo_fixture_dir());
	f = fopen(path, "w");
	if (f == NULL) {
		qscroll_result = Err_create;
		return;
	}
	fputs("void main(void)\n"
		  "{\n"
		  "\tchar *items[2] = {\"one\", \"two\"};\n"
		  "\tint choice;\n"
		  "\tint pos = 0;\n"
		  "\tif (Qscroll(&choice, items, 2, &pos, NULL, \"pick\") < 0 && choice == -1)\n"
		  "\t\tSetFrameCount(4);\n"
		  "}\n",
		  f);
	fclose(f);
	qscroll_result = qrun_pocofile(path, false);
}

MU_TEST(qscroll_without_button_texts_is_cancelled_cleanly)
{
	unsigned long before = pj_assert_failures;

	mu_check(undo_fixture_init(2) >= 0);
	run_cancelling(run_qscroll_script);
	mu_assert_int_eq(Success, qscroll_result);
	mu_check(escape_polls > 0);
	/* cancelled: Qscroll reported it, chose nothing, and the script went on */
	mu_assert_int_eq((int)before, (int)pj_assert_failures);
	mu_assert_int_eq(4, undo_fixture_frame_count());
}
#endif /* WITH_POCO */

/* pj_malloc's blocks are aligned for any type, as malloc's are: the size
 * word in front of each made them 4-byte aligned, so every struct with a
 * pointer in it was misaligned (UBSan's alignment check aborted at boot,
 * in smu_init_classes). */
MU_TEST(pj_malloc_blocks_are_aligned_for_any_type)
{
	void* p;
	size_t size;

	for (size = 1; size <= 64; size++) {
		p = pj_malloc(size);
		mu_check(p != NULL && ((uintptr_t)p % 16) == 0);
		pj_free(p);
		p = pj_zalloc(size);
		mu_check(p != NULL && ((uintptr_t)p % 16) == 0);
		pj_free(p);
	}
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
	MU_RUN_TEST(crystal_ink_at_the_left_edge_sums_only_real_neighbours);
	MU_RUN_TEST(make1_flicel_that_cannot_create_its_fli_leaves_the_rcel_to_the_caller);
	MU_RUN_TEST(vp_playit_with_no_flic_open_returns_success);
	MU_RUN_TEST(squeeze_cancelled_at_the_prompt_changes_nothing);
#ifdef WITH_POCO
	MU_RUN_TEST(qscroll_without_button_texts_is_cancelled_cleanly);
#endif
	MU_RUN_TEST(pj_malloc_blocks_are_aligned_for_any_type);
}

int main(void)
{
	MU_RUN_SUITE(undo_bugs_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
