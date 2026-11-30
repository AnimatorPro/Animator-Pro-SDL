/* test_undo_new_ops.c - Swap Trade, Next blue and Poco runs create undo steps. */

#include "minunit.h"

#include <SDL3/SDL_timer.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>

#include "alt.h"
#include "auto.h"
#include "blue.h"
#include "flicel.h"
#include "flx.h"
#include "gfx.h"
#include "jfile.h"
#include "jimk.h"
#include "flipath.h"
#include "inks.h"
#include "mask.h"
#include "rcel.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"
#ifdef WITH_POCO
#include "qpoco.h"
#endif

#define NFRAMES 3

static void* quiet_token;

static void test_setup(void)
{
}

static void test_teardown(void)
{
	undo_fixture_errors_to_stderr(false, quiet_token);
	quiet_token = NULL;
	free_alt();
	free_the_cel();
	pj_delete(cel_name);
	pj_delete(cel_fli_name);
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(NFRAMES) < 0) {
		return 0;
	}
	quiet_token = undo_fixture_errors_to_stderr(true, NULL); /* errors must not wait for a click */
	if (vl.ink == NULL) {
		attatch_inks();
	}
	return undo_init() >= 0;
}

MU_TEST(undo_redo_swap_trade)
{
	unsigned long before, after;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	grab_alt();
	mu_check(vl.alt_cel != NULL);
	undo_clear_all(); /* grab_alt is itself undoable */
	undo_fixture_draw_pattern(2);
	before = undo_fixture_checksum();

	swap_alt();
	after = undo_fixture_checksum();
	mu_check(after != before);
	mu_check(undo_stack_count() == 1);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == after);
}

MU_TEST(undo_redo_next_blue)
{
	unsigned long before1, after1;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	undo_fixture_seek(1);
	undo_fixture_draw_pattern(5);
	before1 = undo_fixture_checksum();
	undo_fixture_seek(0);
	undo_fixture_draw_pattern(3); /* edit on frame 0 that carries forward */
	vs.inks[1] = 7;

	qnext_blue();
	mu_check(undo_fixture_frame() == 1);
	after1 = undo_fixture_checksum();
	mu_check(after1 != before1);
	mu_check(undo_stack_count() == 1);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_frame() == 1);
	mu_check(undo_fixture_checksum() == before1);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == after1);
}

extern char dirty_frame, dirty_file;

/* Frames 0-2 get distinct patterns; frame 0 then gets a stroke in the blue
 * ink and one in another colour, taken as their own undo step and left
 * unsaved, as a pen stroke is.  Returns the checksums of frame 0 without
 * and with the strokes and of frame 1. */
static int next_blue_scene(unsigned long* clean0, unsigned long* with_stroke, unsigned long* f1)
{
	int x;

	if (!begin()) {
		return 0;
	}
	for (x = 0; x < NFRAMES; x++) {
		undo_fixture_seek(x);
		undo_fixture_draw_pattern(20 + x);
	}
	undo_fixture_seek(1);
	*f1 = undo_fixture_checksum();
	undo_fixture_seek(0);
	*clean0 = undo_fixture_checksum();
	undo_clear_all();

	if (undo_begin(UNDO_FRAME) < Success) {
		return 0;
	}
	for (x = 5; x < 30; x++) {
		pj_put_dot(vb.pencel, vs.inks[1], x, 7);
		pj_put_dot(vb.pencel, (Pixel)(vs.inks[1] + 1), x, 11); /* carried to frame 1 */
	}
	dirty_frame = 1;
	dirty_file = 1;
	*with_stroke = undo_fixture_checksum();
	return *with_stroke != *clean0;
}

/* Next Blue strips the unsaved blue stroke from frame 0 and carries the
 * other stroke to frame 1 in blue.  Undoing it puts the blue stroke back on
 * frame 0 and frame 1's own image back. */
MU_TEST(undo_redo_next_blue_restores_originating_frame_strokes)
{
	unsigned long clean0, with_stroke, f1, after1;

	mu_check(next_blue_scene(&clean0, &with_stroke, &f1));
	qnext_blue();
	mu_check(undo_fixture_frame() == 1);
	after1 = undo_fixture_checksum();
	mu_check(after1 != f1);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_frame() == 1);
	mu_check(undo_fixture_checksum() == f1);
	undo_fixture_seek(0);
	mu_check(undo_fixture_checksum() == with_stroke);

	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_frame() == 1);
	mu_check(undo_fixture_checksum() == after1);
	undo_fixture_seek(0);
	mu_check(undo_fixture_checksum() != with_stroke); /* blue stroke stripped again */
	mu_check(undo_fixture_checksum() != clean0);      /* the other stroke kept */
}

/* One Next Blue is one entry: one Undo takes back both frames, the next
 * Undo takes back the stroke. */
MU_TEST(next_blue_is_one_step)
{
	unsigned long clean0, with_stroke, f1;
	uint64_t n;

	mu_check(next_blue_scene(&clean0, &with_stroke, &f1));
	n = undo_stack_count();
	qnext_blue();
	mu_check(undo_stack_count() == n + 1);
	mu_check(redo_stack_count() == 0);

	mu_check(undo_perform() >= 0);
	mu_check(undo_stack_count() == n);
	mu_check(undo_fixture_checksum() == f1);
	undo_fixture_seek(0);
	mu_check(undo_fixture_checksum() == with_stroke);
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_frame() == 0);
	mu_check(undo_fixture_checksum() == clean0);
}

#ifdef WITH_POCO
static const char* script =
	"void main(void)\n"
	"{\n"
	"	Dot(3, 3);\n"
	"	Edge(5);\n"
	"	PicDirtied();\n"
	"	Dot(10, 10);\n"
	"	Clear();\n"
	"	Dot(20, 20);\n"
	"}\n";

MU_TEST(undo_redo_poco_run)
{
	unsigned long before, after;
	char path[1024];
	FILE* f;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	before = undo_fixture_checksum();

	snprintf(path, sizeof(path), "%s/run.poc", undo_fixture_dir());
	f = fopen(path, "w");
	mu_check(f != NULL);
	fputs(script, f);
	fclose(f);

	mu_check(qrun_poco(path, false) >= 0);
	after = undo_fixture_checksum();
	mu_check(after != before);
	mu_check(undo_stack_count() == 1);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
	mu_check(undo_available() == false);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == after);
}

static const char* swap_script =
	"void main(void)\n"
	"{\n"
	"	Dot(3, 3);\n"
	"	SwapTrade();\n"
	"	Dot(10, 10);\n"
	"}\n";

MU_TEST(undo_redo_poco_run_swap_trade)
{
	unsigned long before, after;
	char path[1024];
	FILE* f;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	grab_alt();
	mu_check(vl.alt_cel != NULL);
	undo_clear_all();
	undo_fixture_draw_pattern(2);
	before = undo_fixture_checksum();

	snprintf(path, sizeof(path), "%s/swap.poc", undo_fixture_dir());
	f = fopen(path, "w");
	mu_check(f != NULL);
	fputs(swap_script, f);
	fclose(f);

	mu_check(qrun_poco(path, false) >= 0);
	after = undo_fixture_checksum();
	mu_check(after != before);
	mu_check(undo_stack_count() == 1);

	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
	mu_check(redo_perform() >= 0);
	mu_check(undo_fixture_checksum() == after);
}

/* ---- whole-script undo: every kind of change a script can make ---- */

#define MAXF 16

typedef struct {
	int frames;
	int frame_ix;
	long speed;
	bool alt;
	bool mask;
	bool make_mask;
	unsigned long cel; /* cel image and position, 0 = no cel */
	int cel_frames;    /* frames in the cel's image file, 0 = no cel */
	unsigned long cel_fsum[MAXF];
	unsigned long sum[MAXF];
} World;

static unsigned long cel_sig(void)
{
	unsigned long sum = 5381;
	Pixel row[1024];
	Rcel* rc;
	Fcelpos pos;
	const unsigned char* p = (const unsigned char*)&pos;
	int x, y;

	if (thecel == NULL) {
		return 0;
	}
	rc = thecel->rc;
	for (y = 0; y < rc->height; y++) {
		pj_get_hseg(rc, row, 0, y, rc->width);
		for (x = 0; x < rc->width; x++) {
			sum = sum * 33 + row[x];
		}
	}
	get_fcelpos(thecel, &pos);
	for (x = 0; x < (int)sizeof(pos); x++) {
		sum = sum * 33 + p[x];
	}
	return sum | 1;
}

/* Install a w x h cel filled around 'color' (not undoable). */
static int make_cel(int w, int h, Pixel color)
{
	Rcel* rc = NULL;
	int x, y;

	if (valloc_ramcel(&rc, w, h) < 0) {
		return 0;
	}
	pj_cmap_copy(vb.pencel->cmap, rc->cmap);
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			pj_put_dot(rc, (Pixel)(color + ((x + y) & 3)), x, y);
		}
	}
	rc->x = 10;
	rc->y = 12;
	free_the_cel();
	if (make1_flicel(cel_name, cel_fli_name, &thecel, rc) < 0) {
		return 0;
	}
	return thecel != NULL;
}

static void snap(World* w)
{
	int i;
	int here = undo_fixture_frame();

	memset(w, 0, sizeof(*w));
	w->frames = undo_fixture_frame_count();
	w->frame_ix = here;
	w->speed = flix.hdr.speed;
	w->alt = vl.alt_cel != NULL;
	w->mask = mask_rast != NULL;
	w->make_mask = vs.make_mask;
	w->cel = cel_sig();
	if (thecel != NULL && thecel->cpath != NULL) {
		w->cel_frames = undo_fixture_flic_frames(thecel->cpath->path, w->cel_fsum, MAXF);
	}
	for (i = 0; i < w->frames && i < MAXF; i++) {
		undo_fixture_seek(i);
		w->sum[i] = undo_fixture_checksum();
	}
	undo_fixture_seek(here);
}

static bool same(const World* a, const World* b)
{
	return a->frames == b->frames && a->frame_ix == b->frame_ix && a->speed == b->speed &&
		   a->alt == b->alt && a->mask == b->mask && a->make_mask == b->make_mask &&
		   a->cel == b->cel && a->cel_frames == b->cel_frames &&
		   memcmp(a->cel_fsum, b->cel_fsum, sizeof(a->cel_fsum)) == 0 &&
		   memcmp(a->sum, b->sum, sizeof(a->sum)) == 0;
}

static int run_script(const char* body)
{
	char path[1024];
	FILE* f;

	snprintf(path, sizeof(path), "%s/real.poc", undo_fixture_dir());
	f = fopen(path, "w");
	if (f == NULL) {
		return -1;
	}
	fprintf(f, "void main(void)\n{\n%s\n}\n", body);
	fclose(f);
	return qrun_poco(path, false);
}

/* Prepare 3 distinct frames, run 'body' as a script, then check the one-step
 * undo/redo round trip over the whole flic state.  'prep' (if any) runs
 * first, with its undo history dropped. */
static void whole_run(void (*prep)(void), const char* body, bool expect_change)
{
	World before, after, back, again;
	int i;

	mu_check(begin());
	for (i = 0; i < NFRAMES; i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(i + 1);
	}
	undo_fixture_seek(1);
	flix.hdr.speed = 40;
	if (prep != NULL) {
		prep();
	}
	undo_clear_all();
	snap(&before);

	mu_check(run_script(body) >= 0);
	snap(&after);
	mu_check(!same(&before, &after) == expect_change);
	mu_check(undo_stack_count() == 1);

	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&before, &back));
	mu_check(undo_stack_count() == 0);
	mu_check(redo_stack_count() == 1);

	mu_check(redo_perform() >= 0);
	snap(&again);
	mu_check(same(&after, &again));
	mu_check(undo_stack_count() == 1);

	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&before, &back));
}

static void prep_alt(void)
{
	grab_alt();
}

MU_TEST(undo_redo_run_insert_frames)
{
	whole_run(NULL, "InsertFrames(2);\nDot(3, 3);", true);
}

MU_TEST(undo_redo_run_delete_frames)
{
	whole_run(NULL, "DeleteFrames(1);", true);
}

MU_TEST(undo_redo_run_set_frame_count)
{
	whole_run(NULL, "SetFrameCount(6);", true);
}

MU_TEST(undo_redo_run_set_speed)
{
	whole_run(NULL, "SetSpeed(60);", true);
}

MU_TEST(undo_redo_run_new_flic)
{
	whole_run(NULL, "NewFlic();", true);
}

MU_TEST(undo_redo_run_set_frame_then_draw)
{
	whole_run(NULL, "SetFrame(2);\nDot(5, 5);\nSetFrame(0);\nDot(8, 8);", true);
}

MU_TEST(undo_redo_run_grab_alt)
{
	whole_run(NULL, "SwapClip();", true);
}

MU_TEST(undo_redo_run_free_alt)
{
	whole_run(prep_alt, "SwapRelease();", true);
}

MU_TEST(undo_redo_run_mask_op)
{
	whole_run(NULL, "SetMaskCreate(TRUE);\nDot(4, 4);", true);
}

MU_TEST(undo_redo_run_mixed)
{
	whole_run(prep_alt, "SetSpeed(70);\nInsertFrames(1);\nSetFrame(3);\nDot(9, 9);\nSwapRelease();\nSetMaskCreate(TRUE);", true);
}
static void prep_cel(void)
{
	make_cel(20, 16, 40);
}

MU_TEST(undo_redo_run_cel_get_from_none)
{
	whole_run(NULL, "CelGet(0, 0, 20, 20);", true);
}

MU_TEST(undo_redo_run_cel_release)
{
	whole_run(prep_cel, "CelRelease();", true);
}

MU_TEST(undo_redo_run_cel_get_replaces)
{
	whole_run(prep_cel, "CelGet(30, 30, 20, 20);", true);
}

MU_TEST(undo_redo_run_cel_clip)
{
	whole_run(prep_cel, "Dot(12, 14);\nCelClip();", true);
}

MU_TEST(undo_redo_run_cel_move)
{
	whole_run(prep_cel, "CelMove(5, 6);", true);
}

/* Drawing straight into the cel's raster is captured by the redo side too. */
MU_TEST(undo_redo_run_cel_screen_draw)
{
	whole_run(prep_cel, "SetPixel(GetCelScreen(), 250, 1, 1);\nSetPixel(GetCelScreen(), 251, 2, 2);", true);
}

/* An animated cel (Get with Time Select over every frame) made from the
 * frames whole_run drew; its image is THECEL.FLC. */
static void prep_anim_cel(void)
{
	Rectangle r;

	r.x = 4;
	r.y = 5;
	r.width = 24;
	r.height = 18;
	vs.multi = 1;
	vs.time_mode = DOAUTO_ALL;
	free_the_cel();
	cel_from_rect(&r, true);
	vs.multi = 0;
	mu_check(thecel != NULL && thecel->flif.hdr.frame_count == NFRAMES);
}

/* The same cel saved to a file and loaded back: read in place from the
 * user's file rather than from THECEL.FLC. */
static void prep_loaded_anim_cel(void)
{
	char path[PATH_MAX];
	size_t n;

	prep_anim_cel();
	snprintf(path, sizeof(path), "%s/anim.cel", undo_fixture_dir());
	mu_check(save_the_cel(path) >= 0);
	mu_check(load_the_cel(path) >= 0);
	mu_check(thecel != NULL && thecel->flif.hdr.frame_count == NFRAMES);
	n = strlen(thecel->cpath->path);
	mu_check(n >= 8 && strcmp(thecel->cpath->path + n - 8, "anim.cel") == 0);
}

/* A run that never touches the cel: undo and redo keep every cel frame
 * (World compares the cel's image file frame by frame). */
MU_TEST(undo_redo_run_keeps_animated_cel)
{
	whole_run(prep_anim_cel, "Dot(3, 3);", true);
}

/* Drawing into the shown frame of an animated cel: undo brings back the
 * frame as it was, redo the drawn one, and the other frames stay. */
MU_TEST(undo_redo_run_draw_into_animated_cel)
{
	whole_run(prep_anim_cel, "SetPixel(GetCelScreen(), 250, 1, 1);\nSetPixel(GetCelScreen(), 251, 2, 2);", true);
}

MU_TEST(undo_redo_run_draw_into_loaded_animated_cel)
{
	whole_run(prep_loaded_anim_cel, "SetPixel(GetCelScreen(), 250, 1, 1);\nSetPixel(GetCelScreen(), 251, 2, 2);",
			  true);
}

/* The pre-run snapshot itself leaves THECEL.FLC and THECEL.TMP alone. */
MU_TEST(poco_pre_run_capture_leaves_cel_files_alone)
{
	unsigned long flc, info, sums[MAXF], now[MAXF];
	int i;

	mu_check(begin());
	for (i = 0; i < NFRAMES; i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(i + 1);
	}
	undo_fixture_seek(0);
	prep_anim_cel();
	undo_clear_all();
	mu_check(save_fcel_temp(thecel) >= 0);
	flc = undo_fixture_file_sum(cel_fli_name);
	info = undo_fixture_file_sum(cel_name);
	memset(sums, 0, sizeof(sums));
	mu_assert_int_eq(NFRAMES, undo_fixture_flic_frames(cel_fli_name, sums, MAXF));
	mu_check(sums[0] != sums[1] && sums[1] != sums[2]);

	/* what qrun_poco records first */
	mu_check(undo_begin_aux(UNDO_TIME_SEGMENT, UNDO_AUX_ALT | UNDO_AUX_MASK | UNDO_AUX_CEL) >= 0);
	mu_check(undo_fixture_file_sum(cel_fli_name) == flc);
	mu_check(undo_fixture_file_sum(cel_name) == info);
	mu_assert_int_eq(NFRAMES, thecel->flif.hdr.frame_count);

	/* and a real run */
	undo_clear_all();
	mu_check(run_script("Dot(3, 3);") >= 0);
	mu_check(undo_stack_count() == 1);
	mu_check(undo_fixture_file_sum(cel_fli_name) == flc);
	mu_check(undo_fixture_file_sum(cel_name) == info);
	mu_assert_int_eq(NFRAMES, thecel->flif.hdr.frame_count);
	memset(now, 0, sizeof(now));
	mu_assert_int_eq(NFRAMES, undo_fixture_flic_frames(cel_fli_name, now, MAXF));
	mu_check(memcmp(now, sums, sizeof(now)) == 0);
}

MU_TEST(undo_redo_run_cel_get_then_release)
{
	/* the cel comes and goes; the Dot is the observable change */
	whole_run(NULL, "CelGet(0, 0, 20, 20);\nCelRelease();\nDot(3, 3);", true);
}

MU_TEST(undo_redo_run_no_cel_then_get_keeps_position)
{
	World after, again;

	whole_run(NULL, "CelGet(0, 0, 20, 20);\nCelMove(3, 4);", true);
	/* whole_run ends undone; redo and compare with a fresh run's result */
	mu_check(redo_perform() >= 0);
	snap(&after);
	mu_check(undo_perform() >= 0);
	mu_check(thecel == NULL);
	mu_check(redo_perform() >= 0);
	snap(&again);
	mu_check(same(&after, &again));
	mu_check(thecel != NULL);
}

/* A position is recorded only when there was one: with no cel at the start
 * the CELPOS bit stays clear and a cel made later is not moved to the corner. */
MU_TEST(undo_redo_aux_celpos_none_keeps_cel_position)
{
	unsigned long sig;

	mu_check(begin());
	mu_check(undo_begin_aux(UNDO_TIME_SEGMENT, UNDO_AUX_CELPOS) >= 0);
	mu_check(make_cel(20, 16, 40));
	sig = cel_sig();
	mu_check(undo_perform() >= 0);
	mu_check(thecel != NULL);
	mu_check(cel_sig() == sig);
}

static int run_source(const char* src)
{
	char path[1024];
	FILE* f;

	snprintf(path, sizeof(path), "%s/src.poc", undo_fixture_dir());
	f = fopen(path, "w");
	if (f == NULL) {
		return -1;
	}
	fputs(src, f);
	fclose(f);
	return qrun_poco(path, false);
}

/* An aborted range inside a run must not pop the run's own entry. */
MU_TEST(aborted_range_in_poco_run_keeps_run_entry)
{
	unsigned long before;

	mu_check(begin());
	undo_fixture_draw_pattern(1);
	undo_clear_all();
	before = undo_fixture_checksum();
	vs.start_seg = 0;
	vs.stop_seg = NFRAMES - 1;
	run_source(
		"ErrCode f(double t, void *d)\n"
		"{\n"
		"	if (t > 0.3)\n"
		"		return -12;\n"
		"	Dot(8, 8);\n"
		"	return 0;\n"
		"}\n"
		"void main(void)\n"
		"{\n"
		"	Dot(5, 5);\n"
		"	OverSegment(f, NULL);\n"
		"}\n");
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= 0);
	mu_check(undo_fixture_checksum() == before);
}

/* ---- cel snapshots do not depend on the user's cel file ---- */

/* Does the cel read its image from a file whose name ends in 'name'? */
static bool cel_path_ends(const char* name)
{
	size_t n, k = strlen(name);

	if (thecel == NULL || thecel->cpath == NULL) {
		return false;
	}
	n = strlen(thecel->cpath->path);
	return n >= k && strcmp(thecel->cpath->path + n - k, name) == 0;
}

/* The path a loaded cel reads from. */
static void loaded_cel_path(char* path, size_t size)
{
	snprintf(path, size, "%s", thecel->cpath->path);
}

/* Overwrite every undo-directory file named prefix*suffix with junk. */
static int damage_named(const char* prefix, const char* suffix)
{
	char dir[PATH_MAX];
	char path[PATH_MAX * 2];
	char** names;
	int i, entries;
	int count = 0;

	snprintf(dir, sizeof(dir), "%s/undo", undo_fixture_dir());
	if ((entries = undo_fixture_dir_names(dir, &names)) < 0) {
		return 0;
	}
	for (i = 0; i < entries; i++) {
		const char* name = names[i];
		size_t n = strlen(name), sl = strlen(suffix);
		FILE* f;

		if (strncmp(name, prefix, strlen(prefix)) != 0 || n < sl || strcmp(name + n - sl, suffix) != 0) {
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s", dir, name);
		f = fopen(path, "wb");
		if (f != NULL) {
			fputs("junk standing in for a saved cel", f);
			fclose(f);
			count++;
		}
	}
	undo_fixture_free_names(names, entries);
	return count;
}

/* Prepare the frames, load anim.cel, and record one older undoable step
 * (a drawing on frame 1) under the run to come. */
static void loaded_cel_with_older_step(World* before_older)
{
	int i;

	mu_check(begin());
	for (i = 0; i < NFRAMES; i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(i + 1);
	}
	undo_fixture_seek(1);
	flix.hdr.speed = 40;
	prep_loaded_anim_cel();
	undo_clear_all();
	snap(before_older);
	mu_check(undo_begin(UNDO_FRAME) >= 0);
	undo_fixture_draw_pattern(9);
	mu_check(undo_stack_count() == 1);
}

/* Run a script, Cel Save the cel to 'save_to' (NULL = the file it was loaded
 * from, in place), then Undo / Redo / Undo / older Undo. */
static void run_then_cel_save(const char* body, bool in_place)
{
	World older, before, after, back, again;
	char path[PATH_MAX];
	char save_to[PATH_MAX];
	unsigned long user_after_save;

	loaded_cel_with_older_step(&older);
	loaded_cel_path(path, sizeof(path));
	snap(&before);
	mu_check(run_script(body) >= 0);
	snap(&after);
	mu_check(undo_stack_count() == 2);

	SDL_Delay(2000); /* the file's Fli_id carries the time */
	if (in_place) {
		snprintf(save_to, sizeof(save_to), "%s", path);
	} else {
		snprintf(save_to, sizeof(save_to), "%s/anim.cel", undo_fixture_dir());
	}
	mu_check(save_the_cel(save_to) >= Success);
	user_after_save = undo_fixture_file_sum(save_to);

	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&before, &back));
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);
	mu_check(undo_fixture_file_sum(save_to) == user_after_save); /* never writes the user's file */
	mu_check(cel_path_ends("THECEL.FLC")); /* the user's file changed: keep the copy */

	mu_check(redo_perform() >= 0);
	snap(&again);
	mu_check(same(&after, &again));
	mu_check(undo_stack_count() == 2);

	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&before, &back));
	mu_check(undo_perform() >= 0); /* the older step is still reachable */
	snap(&back);
	mu_check(same(&older, &back));
	mu_check(undo_stack_count() == 0);
}

/* Repro A: a run replaces the cel; the new cel is saved over the file the old
 * one was loaded from; Undo brings the old cel back. */
MU_TEST(undo_cel_save_over_loaded_file_repro_a)
{
	run_then_cel_save("CelGet(0, 0, 20, 20);\nDot(3, 3);", false);
}

/* Repro B: the loaded cel is saved in place (rewriting its own file). */
MU_TEST(undo_cel_save_in_place_repro_b)
{
	run_then_cel_save("Dot(3, 3);", true);
}

/* A plain UNDO_CEL entry (Load a.cel, Get, save the new cel over a.cel). */
MU_TEST(undo_cel_entry_after_new_cel_saved_over_loaded_file)
{
	World before, after, back;
	World older;
	char path[PATH_MAX];
	Rectangle r = {30, 30, 40, 40};

	loaded_cel_with_older_step(&older);
	loaded_cel_path(path, sizeof(path));
	snap(&before);
	mu_check(undo_push(UNDO_CEL) >= 0);
	cel_from_rect(&r, true);
	snap(&after);
	SDL_Delay(2000);
	mu_check(save_the_cel(path) >= Success);

	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&before, &back));
	mu_check(redo_perform() >= 0);
	snap(&back);
	mu_check(same(&after, &back));
	mu_check(undo_perform() >= 0);
	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&older, &back));
}

/* The user's file is deleted after the cel was snapshotted: the snapshot
 * never needed it, so Undo and Redo still bring the cel back. */
MU_TEST(undo_cel_survives_deleted_cel_file)
{
	World older, before, after, back;
	char path[PATH_MAX];
	Rectangle r = {30, 30, 40, 40};

	loaded_cel_with_older_step(&older);
	loaded_cel_path(path, sizeof(path));
	snap(&before);
	mu_check(undo_push(UNDO_CEL) >= 0);
	cel_from_rect(&r, true); /* the live cel no longer reads the file */
	snap(&after);
	mu_check(remove(path) == 0);

	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&before, &back));
	mu_check(redo_perform() >= 0);
	snap(&back);
	mu_check(same(&after, &back));
}

/* Count the lines the code under test writes to stderr (errors headless). */
static int stderr_mark(void)
{
	fflush(stderr);
	return dup(2);
}

static int stderr_lines_since(int saved, const char* file)
{
	FILE* f;
	int c, lines = 0;

	fflush(stderr);
	dup2(saved, 2);
	close(saved);
	f = fopen(file, "r");
	if (f == NULL) {
		return -1;
	}
	while ((c = fgetc(f)) != EOF) {
		lines += c == '\n';
	}
	fclose(f);
	return lines;
}

/* A damaged or missing file in the run's cel snapshot: the undo changes
 * nothing (frames, cel, alt, mask all as before) and reports once.  The run
 * is a Flic entry, so dropping it also drops the older Frame step, whose
 * frame numbers the run may have shifted. */
static void failed_undo_changes_nothing(bool delete_instead)
{
	World older, after, now;
	char errfile[PATH_MAX];
	int saved, lines;

	loaded_cel_with_older_step(&older);
	mu_check(run_script("Dot(3, 3);\nSetMaskCreate(TRUE);") >= 0);
	snap(&after);
	mu_check(undo_stack_count() == 2);
	if (delete_instead) {
		char dir[PATH_MAX];
		char path[PATH_MAX * 2];
		char** names;
		int i, entries;

		snprintf(dir, sizeof(dir), "%s/undo", undo_fixture_dir());
		entries = undo_fixture_dir_names(dir, &names);
		mu_check(entries >= 0);
		for (i = 0; i < entries; i++) {
			size_t n = strlen(names[i]);

			if (strncmp(names[i], "acel_", 5) == 0 && n > 4 && strcmp(names[i] + n - 4, ".flc") == 0) {
				snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
				remove(path);
			}
		}
		if (entries >= 0) {
			undo_fixture_free_names(names, entries);
		}
	} else {
		mu_check(damage_named("acel_", ".flc") == 1);
	}

	snprintf(errfile, sizeof(errfile), "%s/stderr.txt", undo_fixture_dir());
	saved = stderr_mark();
	mu_check(freopen(errfile, "w", stderr) != NULL);
	mu_check(undo_perform() < Success);
	lines = stderr_lines_since(saved, errfile);
	mu_assert_int_eq(2, lines); /* one report: the error text and the message */

	snap(&now);
	mu_check(same(&after, &now));
	mu_check(undo_stack_count() == 0);
	mu_check(redo_stack_count() == 0);
	(void)older;
}

MU_TEST(failed_undo_with_damaged_cel_file_changes_nothing)
{
	failed_undo_changes_nothing(false);
}

MU_TEST(failed_undo_with_missing_cel_file_changes_nothing)
{
	failed_undo_changes_nothing(true);
}

/* Redo that cannot restore: nothing changes, the undo stack is kept, only
 * that redo entry is dropped. */
MU_TEST(failed_redo_with_damaged_cel_file_changes_nothing)
{
	World older, before, now;
	char errfile[PATH_MAX];
	int saved;

	loaded_cel_with_older_step(&older);
	snap(&before);
	mu_check(run_script("Dot(3, 3);") >= 0);
	mu_check(undo_perform() >= 0);
	snap(&before);
	mu_check(redo_stack_count() == 1);
	mu_check(damage_named("acel_", ".flc") >= 1);

	snprintf(errfile, sizeof(errfile), "%s/stderr.txt", undo_fixture_dir());
	saved = stderr_mark();
	mu_check(freopen(errfile, "w", stderr) != NULL);
	mu_check(redo_perform() < Success);
	mu_check(stderr_lines_since(saved, errfile) >= 1);
	snap(&now);
	mu_check(same(&before, &now));
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 0);
	mu_check(undo_perform() >= 0);
	snap(&now);
	mu_check(same(&older, &now));
}

/* Undo of a run puts the loaded cel back reading the user's own file, which
 * has not changed, so Cel Save still knows where the cel came from. */
MU_TEST(undo_run_relinks_unchanged_loaded_cel_file)
{
	World older, before, after, back;
	char path[PATH_MAX];

	loaded_cel_with_older_step(&older);
	loaded_cel_path(path, sizeof(path));
	snap(&before);
	mu_check(run_script("CelGet(0, 0, 20, 20);\nDot(3, 3);") >= 0);
	snap(&after);
	mu_check(cel_path_ends("THECEL.FLC"));

	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&before, &back));
	mu_check(strcmp(thecel->cpath->path, path) == 0);
	mu_check(!pj_exists(cel_fli_name));
	mu_check(redo_perform() >= 0);
	snap(&back);
	mu_check(same(&after, &back));
	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&before, &back));
	mu_check(strcmp(thecel->cpath->path, path) == 0);
}

/* The live cel's file is deleted after a run: undo saves the current state
 * from the copy the run's entry already holds, so it works, says nothing, and
 * redo works too. */
MU_TEST(undo_run_after_loaded_cel_file_deleted)
{
	World older, before, after, back;
	char path[PATH_MAX];
	char errfile[PATH_MAX];
	int saved;

	loaded_cel_with_older_step(&older);
	loaded_cel_path(path, sizeof(path));
	snap(&before);
	mu_check(run_script("Dot(3, 3);") >= 0);
	snap(&after);
	mu_check(remove(path) == 0);

	snprintf(errfile, sizeof(errfile), "%s/stderr.txt", undo_fixture_dir());
	saved = stderr_mark();
	mu_check(freopen(errfile, "w", stderr) != NULL);
	mu_check(undo_perform() >= 0);
	mu_assert_int_eq(0, stderr_lines_since(saved, errfile));
	snap(&back);
	mu_check(same(&before, &back));
	mu_check(cel_path_ends("THECEL.FLC")); /* nothing left to link back to */
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 1);

	mu_check(redo_perform() >= 0);
	snap(&back);
	mu_check(same(&after, &back));
	mu_check(undo_perform() >= 0);
	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&older, &back));
}

/* Undo cannot save the current state (the live cel's file is gone and no
 * entry holds a copy of it): nothing changes, the entry stays, and the
 * message says what failed. */
MU_TEST(undo_keeps_entry_when_current_state_cannot_be_saved)
{
	World before, now;
	char path[PATH_MAX];
	char errfile[PATH_MAX];
	char line[256];
	bool said = false;
	Rectangle r = {30, 30, 40, 40};
	FILE* f;
	int saved;

	loaded_cel_with_older_step(&before);
	undo_clear_all();
	cel_from_rect(&r, true);
	undo_clear_all();
	snprintf(path, sizeof(path), "%s/anim.cel", undo_fixture_dir());
	mu_check(load_the_cel(path) >= 0); /* its entry holds the temp cel */
	mu_check(undo_stack_count() == 1);
	mu_check(remove(path) == 0);
	snap(&before);

	snprintf(errfile, sizeof(errfile), "%s/stderr.txt", undo_fixture_dir());
	saved = stderr_mark();
	mu_check(freopen(errfile, "w", stderr) != NULL);
	mu_check(undo_perform() < Success);
	mu_check(stderr_lines_since(saved, errfile) >= 1);
	f = fopen(errfile, "r");
	mu_check(f != NULL);
	while (f != NULL && fgets(line, sizeof(line), f) != NULL) {
		said = said || strstr(line, "current state could not be saved") != NULL;
		mu_check(strstr(line, "dropped") == NULL);
	}
	if (f != NULL) {
		fclose(f);
	}
	mu_check(said);
	snap(&now);
	mu_check(same(&before, &now));
	mu_check(undo_stack_count() == 1);
	mu_check(redo_stack_count() == 0);
}

/* Runs that leave the cel alone keep one copy of its image between them. */
MU_TEST(poco_runs_share_one_cel_image_copy)
{
	World older, before, back;
	char dir[PATH_MAX];
	char path[PATH_MAX * 2];
	struct stat sb;
	ino_t ino[4];
	int count = 0;
	char** names;
	int i, entries;

	loaded_cel_with_older_step(&older);
	snap(&before);
	mu_check(run_script("Dot(3, 3);") >= 0);
	mu_check(run_script("Dot(4, 4);") >= 0);
	mu_check(run_script("Dot(5, 5);") >= 0);

	snprintf(dir, sizeof(dir), "%s/undo", undo_fixture_dir());
	entries = undo_fixture_dir_names(dir, &names);
	mu_check(entries >= 0);
	for (i = 0; i < entries; i++) {
		size_t n = strlen(names[i]);

		if (strncmp(names[i], "acel_", 5) == 0 && n > 4 && strcmp(names[i] + n - 4, ".flc") == 0 &&
			count < 4) {
			snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
			mu_check(stat(path, &sb) == 0);
			ino[count++] = sb.st_ino;
		}
	}
	if (entries >= 0) {
		undo_fixture_free_names(names, entries);
	}
	mu_assert_int_eq(3, count);
#ifndef _WIN32
	mu_check(ino[0] == ino[1] && ino[1] == ino[2]);
#endif

	mu_check(undo_perform() >= 0);
	mu_check(undo_perform() >= 0);
	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&before, &back));
	mu_check(redo_perform() >= 0);
	mu_check(undo_perform() >= 0);
	mu_check(undo_perform() >= 0);
	snap(&back);
	mu_check(same(&older, &back));
}
#endif

/* A cloned snapshot is a separate file: writing the copy leaves the source
 * as it was (and the other way round). */
MU_TEST(clonefile_copies_are_independent)
{
	char a[PATH_MAX], b[PATH_MAX], buf[32];
	FILE* f;

	mu_check(begin());
	snprintf(a, sizeof(a), "%s/clone_a.bin", undo_fixture_dir());
	snprintf(b, sizeof(b), "%s/clone_b.bin", undo_fixture_dir());
	f = fopen(a, "wb");
	mu_check(f != NULL);
	fputs("original contents", f);
	fclose(f);
	mu_check(pj_clonefile(a, b) >= Success);
	f = fopen(b, "r+b");
	mu_check(f != NULL);
	fputs("CHANGED", f);
	fclose(f);
	f = fopen(a, "rb");
	mu_check(f != NULL);
	memset(buf, 0, sizeof(buf));
	mu_check(fread(buf, 1, sizeof(buf) - 1, f) > 0);
	fclose(f);
	mu_check(strcmp(buf, "original contents") == 0);
	remove(a);
	remove(b);
}

MU_TEST_SUITE(undo_new_ops_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(undo_redo_swap_trade);
	MU_RUN_TEST(undo_redo_next_blue);
	MU_RUN_TEST(undo_redo_next_blue_restores_originating_frame_strokes);
	MU_RUN_TEST(next_blue_is_one_step);
	MU_RUN_TEST(clonefile_copies_are_independent);
#ifdef WITH_POCO
	MU_RUN_TEST(undo_redo_poco_run);
	MU_RUN_TEST(undo_redo_poco_run_swap_trade);
	MU_RUN_TEST(undo_redo_run_insert_frames);
	MU_RUN_TEST(undo_redo_run_delete_frames);
	MU_RUN_TEST(undo_redo_run_set_frame_count);
	MU_RUN_TEST(undo_redo_run_set_speed);
	MU_RUN_TEST(undo_redo_run_new_flic);
	MU_RUN_TEST(undo_redo_run_set_frame_then_draw);
	MU_RUN_TEST(undo_redo_run_grab_alt);
	MU_RUN_TEST(undo_redo_run_free_alt);
	MU_RUN_TEST(undo_redo_run_mask_op);
	MU_RUN_TEST(undo_redo_run_mixed);
	MU_RUN_TEST(undo_redo_run_cel_get_from_none);
	MU_RUN_TEST(undo_redo_run_cel_release);
	MU_RUN_TEST(undo_redo_run_cel_get_replaces);
	MU_RUN_TEST(undo_redo_run_cel_clip);
	MU_RUN_TEST(undo_redo_run_cel_move);
	MU_RUN_TEST(undo_redo_run_cel_screen_draw);
	MU_RUN_TEST(undo_redo_run_cel_get_then_release);
	MU_RUN_TEST(undo_redo_run_keeps_animated_cel);
	MU_RUN_TEST(undo_redo_run_draw_into_animated_cel);
	MU_RUN_TEST(undo_redo_run_draw_into_loaded_animated_cel);
	MU_RUN_TEST(poco_pre_run_capture_leaves_cel_files_alone);
	MU_RUN_TEST(undo_redo_run_no_cel_then_get_keeps_position);
	MU_RUN_TEST(undo_redo_aux_celpos_none_keeps_cel_position);
	MU_RUN_TEST(aborted_range_in_poco_run_keeps_run_entry);
	MU_RUN_TEST(undo_cel_save_over_loaded_file_repro_a);
	MU_RUN_TEST(undo_cel_save_in_place_repro_b);
	MU_RUN_TEST(undo_cel_entry_after_new_cel_saved_over_loaded_file);
	MU_RUN_TEST(undo_cel_survives_deleted_cel_file);
	MU_RUN_TEST(failed_undo_with_damaged_cel_file_changes_nothing);
	MU_RUN_TEST(failed_undo_with_missing_cel_file_changes_nothing);
	MU_RUN_TEST(failed_redo_with_damaged_cel_file_changes_nothing);
	MU_RUN_TEST(undo_run_relinks_unchanged_loaded_cel_file);
	MU_RUN_TEST(undo_run_after_loaded_cel_file_deleted);
	MU_RUN_TEST(undo_keeps_entry_when_current_state_cannot_be_saved);
	MU_RUN_TEST(poco_runs_share_one_cel_image_copy);
#endif
}

int main(void)
{
	MU_RUN_SUITE(undo_new_ops_suite);
	undo_fixture_shutdown();
	MU_REPORT();
	return MU_EXIT_CODE;
}
