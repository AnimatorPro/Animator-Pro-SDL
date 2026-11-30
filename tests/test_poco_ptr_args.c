/* test_poco_ptr_args.c - Poco host functions taking pointer arguments.
 *
 * The FFI hands a host function a plain C pointer for every Poco pointer
 * argument.  These scripts call each such host function through the real
 * bindings and check what comes back, so a host function that reads its
 * argument as anything other than a plain pointer fails or crashes here. */

#include "minunit.h"

#include <stdio.h>
#include <string.h>

#include "flicel.h"
#include "inks.h"
#include "jfile.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "qpoco.h"

#define NFRAMES 4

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

static void fixture_path(char* buf, size_t size, const char* name)
{
	snprintf(buf, size, "%s/%s", undo_fixture_dir(), name);
}

/* Run a whole script.  A failed check inside it calls exit() with a negative
 * code, which makes the run fail.  (The run reports Err_reported rather than
 * the code itself; the distinct codes are there for whoever debugs the
 * script.) */
static Errcode run_script(const char* text)
{
	char path[1024];
	FILE* f;

	fixture_path(path, sizeof(path), "args.poc");
	if ((f = fopen(path, "w")) == NULL) {
		return Err_create;
	}
	fputs(text, f);
	fclose(f);
	return qrun_pocofile(path, false);
}

#define expect_ok(expr)                                                     \
	do {                                                                    \
		Errcode err_ = (expr);                                              \
		if (err_ < Success) {                                               \
			fprintf(stderr, "%s: script failed with %d\n", __func__, err_); \
		}                                                                   \
		mu_check(err_ >= Success);                                          \
	} while (0)

/* ---- CelWhere ---- */

MU_TEST(cel_where_reports_position_and_angle)
{
	mu_check(begin());
	expect_ok(
		run_script("void main(void)\n"
				   "{\n"
				   "int x = -1, y = -1;\n"
				   "double a = -1.0;\n"
				   "if (CelGet(10, 10, 20, 20) < 0) exit(-1001);\n"
				   "CelMoveTo(40, 50);\n"
				   "CelTurnTo(90.0);\n"
				   "if (CelWhere(&x, &y, &a) != 0) exit(-1002);\n"
				   "if (x != 40 || y != 50) exit(-1003);\n"
				   "if (a < 89.0 || a > 91.0) exit(-1004);\n"
				   "CelRelease();\n"
				   "}\n"));
}

/* ---- GetSplineTCB ---- */

MU_TEST(get_spline_tcb_fills_all_three)
{
	mu_check(begin());
	expect_ok(
		run_script("void main(void)\n"
				   "{\n"
				   "int t = 99, c = 99, b = 99;\n"
				   "SetSplineTCB(5, -3, 2);\n"
				   "GetSplineTCB(&t, &c, &b);\n"
				   "if (t != 5 || c != -3 || b != 2) exit(-1101);\n"
				   "}\n"));
}

/* ---- Tween ---- */

MU_TEST(tween_round_trips_polys_links_and_files)
{
	char text[4096];
	char twe[1024];

	mu_check(begin());
	fixture_path(twe, sizeof(twe), "args.twe");
	snprintf(text, sizeof(text),
			 "int same(int n, int *a, int *b)\n"
			 "{\n"
			 "int i;\n"
			 "for (i = 0; i < n; i++) if (a[i] != b[i]) return 0;\n"
			 "return 1;\n"
			 "}\n"
			 "void main(void)\n"
			 "{\n"
			 "int sx[4] = {10, 50, 50, 10};\n"
			 "int sy[4] = {10, 10, 50, 50};\n"
			 "int ex[3] = {100, 140, 120};\n"
			 "int ey[3] = {100, 100, 140};\n"
			 "int ls[1] = {0};\n"
			 "int le[1] = {0};\n"
			 "int n = -1;\n"
			 "int *gx, *gy;\n"
			 "char *name = \"%s\";\n"
			 "TweenClear();\n"
			 "if (TweenSetStart(4, sx, sy) != 0) exit(-1201);\n"
			 "if (TweenSetEnd(3, ex, ey) != 0) exit(-1202);\n"
			 "if (TweenGetStart(&n, &gx, &gy) != 0) exit(-1203);\n"
			 "if (n != 4 || !same(4, gx, sx) || !same(4, gy, sy)) exit(-1204);\n"
			 "free(gx); free(gy);\n"
			 "n = -1;\n"
			 "if (TweenGetEnd(&n, &gx, &gy) != 0) exit(-1205);\n"
			 "if (n != 3 || !same(3, gx, ex) || !same(3, gy, ey)) exit(-1206);\n"
			 "free(gx); free(gy);\n"
			 "if (TweenSetLinks(1, ls, le) != 0) exit(-1207);\n"
			 "n = -1;\n"
			 "if (TweenGetLinks(&n, &gx, &gy) != 0) exit(-1208);\n"
			 "if (n != 1) exit(-1209);\n"
			 "free(gx); free(gy);\n"
			 "n = -1;\n"
			 "if (TweenMakePoly(0.0, &n, &gx, &gy) != 0) exit(-1210);\n"
			 "if (n < 4) exit(-1211);\n"
			 "free(gx); free(gy);\n"
			 "if (TweenSave(name) != 0) exit(-1212);\n"
			 "TweenClear();\n"
			 "if (TweenExists()) exit(-1213);\n"
			 "if (TweenLoad(name) != 0) exit(-1214);\n"
			 "n = -1;\n"
			 "if (TweenGetStart(&n, &gx, &gy) != 0) exit(-1215);\n"
			 "if (n != 4 || !same(4, gx, sx) || !same(4, gy, sy)) exit(-1216);\n"
			 "free(gx); free(gy);\n"
			 "TweenClear();\n"
			 "}\n",
			 twe);
	expect_ok(run_script(text));
}

/* ---- Optics ---- */

/* The shipped header, so the layout tested is the one scripts use. */
#define OPTICS_STRUCTS "#include <optics.h>\n"

MU_TEST(optics_pos_and_path_round_trip)
{
	mu_check(begin());
	expect_ok(
		run_script(OPTICS_STRUCTS
				   "void main(void)\n"
				   "{\n"
				   "OptPos p, q;\n"
				   "int px[3] = {5, 60, 30};\n"
				   "int py[3] = {5, 5, 70};\n"
				   "int *gx, *gy;\n"
				   "int n;\n"
				   "OptClearState();\n"
				   "OptGetPos(&p);\n"
				   "p.move.x = 12.0; p.move.y = -7.0; p.move.z = 3.0;\n"
				   "p.xp = 3; p.xq = 4;\n"
				   "OptSetPos(&p);\n"
				   "q.move.x = 0.0; q.xp = 0; q.xq = 0;\n"
				   "OptGetPos(&q);\n"
				   "if (q.move.x != 12.0 || q.move.y != -7.0 || q.move.z != 3.0) exit(-1301);\n"
				   "if (q.xp != 3 || q.xq != 4) exit(-1302);\n"
				   "OptSetPath(3, px, py);\n"
				   "n = OptGetPath(&gx, &gy);\n"
				   "if (n != 3) exit(-1303);\n"
				   "if (gx[0] != 5 || gx[1] != 60 || gx[2] != 30) exit(-1304);\n"
				   "if (gy[0] != 5 || gy[1] != 5 || gy[2] != 70) exit(-1305);\n"
				   "OptFreePath(&gx, &gy);\n"
				   "if (gx != NULL || gy != NULL) exit(-1306);\n"
				   "OptClearPath();\n"
				   "}\n"));
}

MU_TEST(optics_state_round_trip)
{
	mu_check(begin());
	expect_ok(
		run_script(OPTICS_STRUCTS
				   "void main(void)\n"
				   "{\n"
				   "OptState s, t;\n"
				   "OptPos p;\n"
				   "int px[3] = {5, 60, 30};\n"
				   "int py[3] = {5, 5, 70};\n"
				   "OptClearState();\n"
				   "OptGetPos(&p);\n"
				   "p.move.x = 21.0;\n"
				   "OptSetPos(&p);\n"
				   "OptSetPath(3, px, py);\n"
				   "OptGetState(&s);\n"
				   "if (s.path_count != 3 || s.xpath == NULL || s.ypath == NULL) exit(-1401);\n"
				   "if (s.xpath[1] != 60 || s.ypath[2] != 70) exit(-1402);\n"
				   "if (s.pos_count < 1 || s.pos == NULL) exit(-1403);\n"
				   "if (s.pos[0].move.x != 21.0) exit(-1404);\n"
				   "OptClearState();\n"
				   "OptSetState(&s);\n"
				   "OptGetState(&t);\n"
				   "if (t.path_count != 3 || t.xpath[1] != 60) exit(-1405);\n"
				   "if (t.pos_count != s.pos_count || t.pos[0].move.x != 21.0) exit(-1406);\n"
				   "OptFreeState(&s);\n"
				   "if (s.pos != NULL || s.xpath != NULL || s.path_count != 0) exit(-1407);\n"
				   "OptFreeState(&t);\n"
				   "OptClearPath();\n"
				   "}\n"));
}

/* ---- system() ---- */

MU_TEST(system_returns_unimplemented)
{
	mu_check(begin());
	expect_ok(
		run_script("void main(void)\n"
				   "{\n"
				   "if (system(\"echo\") != -8) exit(-1501);\n"
				   "}\n"));
}

/* ---- FlicPlayUntil userdata ----
 * The callback gets the userdata pointer back unchanged, with the bounds of
 * the object the script passed in. */

MU_TEST(flic_play_until_passes_userdata)
{
	char text[4096];
	char flc[1024];

	mu_check(begin());
	fixture_path(flc, sizeof(flc), "args.flc");
	snprintf(text, sizeof(text),
			 "int calls = 0;\n"
			 "int gdata[2] = {1234, 5678};\n"
			 "int seen(Flic *f, void *data, long loop, long frame, long frames)\n"
			 "{\n"
			 "if (data != (void *)gdata) exit(-1601);\n"
			 "calls++;\n"
			 "return 0;\n"
			 "}\n"
			 "void main(void)\n"
			 "{\n"
			 "Flic *f;\n"
			 "if (SaveFlic(\"%s\") < 0) exit(-1602);\n"
			 "if ((f = FlicOpen(\"%s\")) == NULL) exit(-1603);\n"
			 "FlicPlayUntil(f, seen, gdata);\n"
			 "FlicClose(f);\n"
			 "if (calls != 1) exit(-1604);\n"
			 "}\n",
			 flc, flc);
	expect_ok(run_script(text));
}

/* Builds a script that saves the fixture flic, plays it once through
 * FlicPlayUntil with `callback` and `userdata`, then runs `after`. */
static Errcode run_play_until(const char* globals, const char* callback, const char* userdata,
							  const char* after)
{
	char text[4096];
	char flc[1024];

	fixture_path(flc, sizeof(flc), "until.flc");
	snprintf(text, sizeof(text),
			 "int calls = 0;\n"
			 "%s\n"
			 "int seen(Flic *f, void *data, long loop, long frame, long frames)\n"
			 "{\n"
			 "%s\n"
			 "calls++;\n"
			 "return 0;\n"
			 "}\n"
			 "void main(void)\n"
			 "{\n"
			 "Flic *f;\n"
			 "if (SaveFlic(\"%s\") < 0) exit(-1702);\n"
			 "if ((f = FlicOpen(\"%s\")) == NULL) exit(-1703);\n"
			 "FlicPlayUntil(f, seen, %s);\n"
			 "FlicClose(f);\n"
			 "if (calls != 1) exit(-1704);\n"
			 "%s\n"
			 "}\n",
			 globals, callback, flc, flc, userdata, after);
	return run_script(text);
}

MU_TEST(flic_play_until_userdata_keeps_bounds)
{
	mu_check(begin());
	/* A global array and a struct on main's stack: both must arrive with
	 * their own bounds so the callback can read and write through them. */
	expect_ok(run_play_until("int gdata[3] = {11, 22, 33};",
							 "int *p = data;\n"
							 "if (p[0] != 11 || p[2] != 33) exit(-1711);\n"
							 "p[1] = p[0] + p[2];\n",
							 "gdata", "if (gdata[1] != 44) exit(-1712);"));
	expect_ok(run_play_until("typedef struct { int a; double b; char tag[4]; } Ud;\n"
							 "Ud gud;",
							 "Ud *u = data;\n"
							 "if (u->a != 7 || u->tag[3] != 'z') exit(-1713);\n"
							 "u->b = 2.5; u->tag[0] = 'q';\n",
							 "(gud.a = 7, gud.tag[3] = 'z', &gud)",
							 "if (gud.b != 2.5 || gud.tag[0] != 'q') exit(-1714);"));
}

MU_TEST(flic_play_until_userdata_out_of_bounds_is_caught)
{
	mu_check(begin());
	/* The in-bounds read first proves the pointer is usable, so the failure
	 * that follows comes from the read one element past the end. */
	mu_check(run_play_until("int gdata[2] = {1, 2};\nint got = 0;",
							"int *p = data;\n"
							"if (p[1] != 2) exit(-1721);\n"
							"got = p[2];\n",
							"gdata", "") < Success);
}

MU_TEST(flic_play_until_null_userdata)
{
	mu_check(begin());
	expect_ok(run_play_until("", "if (data != NULL) exit(-1731);", "NULL", ""));
}

MU_TEST_SUITE(poco_ptr_args_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(cel_where_reports_position_and_angle);
	MU_RUN_TEST(get_spline_tcb_fills_all_three);
	MU_RUN_TEST(tween_round_trips_polys_links_and_files);
	MU_RUN_TEST(optics_pos_and_path_round_trip);
	MU_RUN_TEST(optics_state_round_trip);
	MU_RUN_TEST(system_returns_unimplemented);
	MU_RUN_TEST(flic_play_until_passes_userdata);
	MU_RUN_TEST(flic_play_until_userdata_keeps_bounds);
	MU_RUN_TEST(flic_play_until_userdata_out_of_bounds_is_caught);
	MU_RUN_TEST(flic_play_until_null_userdata);
}

int main(void)
{
	MU_RUN_SUITE(poco_ptr_args_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
