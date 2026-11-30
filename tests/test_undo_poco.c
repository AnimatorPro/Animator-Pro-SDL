/* test_undo_poco.c - Poco runs as undo steps: barriers inside a run,
 * chained programs, the editor's lookup run and tween trails. */

#include "minunit.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "flicel.h"
#include "flx.h"
#include "inks.h"
#include "jfile.h"
#include "mask.h"
#include "poly.h"
#include "tween.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "vpsubs.h"
#include "qpoco.h"

#define NFRAMES 4
#define MAXF 16

static void* quiet_token;

static void test_setup(void)
{
}

static void test_teardown(void)
{
	undo_fixture_errors_to_stderr(false, quiet_token);
	quiet_token = NULL;
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	int i;

	if (undo_fixture_init(NFRAMES) < 0) {
		return 0;
	}
	quiet_token = undo_fixture_errors_to_stderr(true, NULL);
	if (vl.ink == NULL) {
		attatch_inks();
	}
	vs.make_mask = vs.use_mask = 0;
	vs.multi = 0;
	if (undo_init() < 0) {
		return 0;
	}
	for (i = 0; i < NFRAMES; i++) {
		undo_fixture_seek(i);
		undo_fixture_draw_pattern(10 + i);
	}
	undo_fixture_seek(1);
	undo_clear_all();
	return 1;
}

typedef struct {
	int frames;
	int w, h;
	long speed;
	unsigned long sum[MAXF];
} Scene;

static void snap(Scene* s)
{
	int i, here = vs.frame_ix;

	memset(s, 0, sizeof(*s));
	s->frames = flix.hdr.frame_count;
	s->w = vb.pencel->width;
	s->h = vb.pencel->height;
	s->speed = flix.hdr.speed;
	for (i = 0; i < s->frames && i < MAXF; i++) {
		undo_fixture_seek(i);
		s->sum[i] = undo_fixture_checksum();
	}
	undo_fixture_seek(here);
}

static bool same(const Scene* a, const Scene* b)
{
	return memcmp(a, b, sizeof(*a)) == 0;
}

static void script_path(char* buf, size_t size, const char* name)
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

/* Run 'body' as main() of a script. */
static Errcode run_body(const char* body)
{
	char path[1024];
	char text[4096];

	script_path(path, sizeof(path), "run.poc");
	snprintf(text, sizeof(text), "void main(void)\n{\n%s\n}\n", body);
	if (write_file(path, text) < 0) {
		return Err_create;
	}
	return qrun_pocofile(path, false);
}

/* ---- history barriers inside a run ---- */

/* 'barrier' alone gives the state the fresh entry must hold; then the whole
 * of 'body' (which does the barrier and more work after it) is run on a
 * fresh history: one Undo must go back to the post-barrier state and one
 * Redo forward again. */
static void barrier_row(const char* barrier, const char* body)
{
	Scene post_barrier, after, now;

	mu_check(begin());
	mu_check(run_body(barrier) >= Success);
	snap(&post_barrier);
	test_teardown();

	mu_check(begin());
	mu_check(run_body(body) >= Success);
	snap(&after);
	mu_check(!same(&after, &post_barrier));
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= Success);
	snap(&now);
	mu_check(same(&now, &post_barrier));
	mu_check(redo_perform() >= Success);
	snap(&now);
	mu_check(same(&now, &after));
}

MU_TEST(poco_reset_mid_run_then_work_is_undoable)
{
	barrier_row("Box(2, 2, 20, 20);\nReset();",
				"Box(2, 2, 20, 20);\nReset();\nSetFrameCount(5);\nSetFrame(2);\nBox(4, 4, 20, 20);");
}

MU_TEST(poco_resizereset_mid_run_then_work_is_undoable)
{
	barrier_row("ResizeReset(80, 60);", "ResizeReset(80, 60);\nBox(4, 4, 20, 20);\nSetFrameCount(3);");
}

MU_TEST(poco_loadflic_mid_run_then_work_is_undoable)
{
	char flc[1024];
	char body[2048];
	Scene before, after, now;

	mu_check(begin());
	script_path(flc, sizeof(flc), "saved.flc");
	snap(&before);
	snprintf(body, sizeof(body),
			 "SaveFlic(\"%s\");\nClear();\nLoadFlic(\"%s\");\nSetFrame(2);\nBox(4, 4, 20, 20);\n"
			 "SetFrameCount(6);",
			 flc, flc);
	mu_check(run_body(body) >= Success);
	snap(&after);
	mu_check(after.frames == 6);
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= Success);
	snap(&now);
	mu_check(same(&now, &before)); /* the flic as loaded */
	mu_check(redo_perform() >= Success);
	snap(&now);
	mu_check(same(&now, &after));
}

MU_TEST(poco_loadflic_missing_file_keeps_pre_run_entry)
{
	char flc[1024];
	char body[2048];
	Scene before, now;

	mu_check(begin());
	undo_begin(UNDO_FRAME);
	undo_fixture_draw_pattern(77);
	snap(&before);
	script_path(flc, sizeof(flc), "nonexist.flc");
	snprintf(body, sizeof(body), "Box(4, 4, 20, 20);\nLoadFlic(\"%s\");", flc);
	run_body(body);
	mu_check(undo_stack_count() == 2);
	mu_check(undo_perform() >= Success);
	snap(&now);
	mu_check(same(&now, &before));
	mu_check(undo_stack_count() == 1);
}

/* A barrier in a run must not leave later runs taking extra entries. */
MU_TEST(poco_run_after_barrier_run_is_one_step)
{
	mu_check(begin());
	mu_check(run_body("Reset();") >= Success);
	undo_clear_all();
	mu_check(run_body("Box(4, 4, 20, 20);") >= Success);
	mu_check(undo_stack_count() == 1);
}

/* ---- PocoChainTo ---- */

/* prog a draws and chains to prog b, which draws and changes the length. */
static Errcode run_chain(const char* a_body)
{
	char a[1024], bpath[1024], text[4096];

	script_path(a, sizeof(a), "a.poc");
	script_path(bpath, sizeof(bpath), "b.poc");
	snprintf(text, sizeof(text), "void main(void)\n{\n%s\nPocoChainTo(\"%s\");\n}\n", a_body, bpath);
	if (write_file(a, text) < 0 ||
		write_file(bpath, "void main(void)\n{\nBox(20, 20, 9, 9);\nSetFrameCount(7);\n}\n") < 0) {
		return Err_create;
	}
	return qrun_pocofile(a, false);
}

MU_TEST(poco_chainto_sets_program_path)
{
	mu_check(begin());
	mu_check(run_chain("Box(1, 1, 9, 9);") >= Success);
	mu_check(flix.hdr.frame_count == 7); /* b ran */
}

MU_TEST(poco_chained_runs_make_one_undo_step)
{
	Scene before, after, now;

	mu_check(begin());
	undo_begin(UNDO_FRAME);
	undo_fixture_draw_pattern(77);
	snap(&before);
	mu_check(run_chain("Box(1, 1, 9, 9);") >= Success);
	snap(&after);
	mu_check(after.frames == 7);
	mu_check(undo_stack_count() == 2);
	mu_check(undo_perform() >= Success);
	snap(&now);
	mu_check(same(&now, &before));
	mu_check(redo_perform() >= Success);
	snap(&now);
	mu_check(same(&now, &after));
}

/* A barrier in the first program: the second program's work is one step. */
MU_TEST(poco_chain_after_barrier_is_one_step)
{
	mu_check(begin());
	mu_check(run_chain("Reset();") >= Success);
	mu_check(flix.hdr.frame_count == 7);
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= Success);
	mu_check(flix.hdr.frame_count != 7);
}

/* ---- the text editor's lookup run ---- */

MU_TEST(poco_lookup_run_is_one_step_and_undo_restores_all)
{
	char path[1024];
	Scene before, after, now;
	Errcode err;

	mu_check(begin());
	snap(&before);
	script_path(path, sizeof(path), "lookup.po");
	mu_check(write_file(path, "void main(void)\n{\nBox(1, 1, 9, 9);\nSetSpeed(333);\n"
							  "InsertFrames(2);\n}\n") == 0);
	undo_modal_enter();
	err = run_poco_stripped_environment(path);
	undo_modal_leave();
	mu_check(err >= Success);
	snap(&after);
	mu_check(after.frames == NFRAMES + 2);
	mu_check(after.speed == 333);
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= Success);
	snap(&now);
	mu_check(same(&now, &before));
	mu_check(redo_perform() >= Success);
	snap(&now);
	mu_check(same(&now, &after));
}

/* ---- TweenTrails ---- */

MU_TEST(poco_tween_trails_survive_undo_redo)
{
	Tween_state ts;
	Scene before, after, now;

	mu_check(begin());
	vs.ccolor = 250;
	vs.fillp = 1;
	init_tween_state(&ts);
	make_sp_wpoly(&ts.p0, 20, 20, 10, 0, 5, 0, 50);
	make_sp_wpoly(&ts.p1, 40, 30, 15, 0, 5, 0, 50);
	mu_check(save_tween(tween_name, &ts) >= Success);
	trash_tween_state(&ts);
	snap(&before);

	/* exit(-7) if TweenTrails reports anything but Success */
	mu_check(run_body("int e;\ne = TweenTrails(4);\nif (e != 0)\n\texit(-7);") >= Success);
	snap(&after);
	mu_check(!same(&after, &before)); /* the trails stayed after a seek */
	mu_check(undo_stack_count() == 1);
	mu_check(undo_perform() >= Success);
	snap(&now);
	mu_check(same(&now, &before));
	mu_check(redo_perform() >= Success);
	snap(&now);
	mu_check(same(&now, &after));
	pj_delete(tween_name);
}

MU_TEST_SUITE(undo_poco_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(poco_reset_mid_run_then_work_is_undoable);
	MU_RUN_TEST(poco_resizereset_mid_run_then_work_is_undoable);
	MU_RUN_TEST(poco_loadflic_mid_run_then_work_is_undoable);
	MU_RUN_TEST(poco_loadflic_missing_file_keeps_pre_run_entry);
	MU_RUN_TEST(poco_run_after_barrier_run_is_one_step);
	MU_RUN_TEST(poco_chainto_sets_program_path);
	MU_RUN_TEST(poco_chained_runs_make_one_undo_step);
	MU_RUN_TEST(poco_chain_after_barrier_is_one_step);
	MU_RUN_TEST(poco_lookup_run_is_one_step_and_undo_restores_all);
	MU_RUN_TEST(poco_tween_trails_survive_undo_redo);
}

int main(void)
{
	MU_RUN_SUITE(undo_poco_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
