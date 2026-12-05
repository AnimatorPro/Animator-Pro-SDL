/* test_objpaint_smoke.c - objpaint_smoke.poc in the headless Animator
 * fixture: the real objpaint.poe loads a model with two textures and the
 * script turns them into the flic's frames before any session, as
 * objpaint.poc's main does (ResizeReset, SetFrameCount, ObjTextureImport per
 * frame, then ObjTextureSync per frame as on a resume).
 *
 * The script checks what it can see and writes its count of failures; this
 * test then reads the flic itself: frame count and size, each frame's pixels
 * and palette against the texture files (cropped to 6 x 7, keeping the
 * bottom-left).  That syncing leaves the frames alone the script checks. */
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmap.h"
#include "flx.h"
#include "op_fixture.h"
#include "qpoco.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"

#define TEX_W 6
#define TEX_H 7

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

static int copy_file(const char* from, const char* to, const char* prefix)
{
	char buf[8192];
	size_t n;
	int err = 0;
	FILE* in = fopen(from, "rb");
	FILE* out;

	if (in == NULL) {
		return -1;
	}
	out = fopen(to, "wb");
	if (out == NULL) {
		fclose(in);
		return -1;
	}
	if (prefix != NULL) {
		fputs(prefix, out);
	}
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		if (fwrite(buf, 1, n, out) != n) {
			err = -1;
			break;
		}
	}
	if (ferror(in)) {
		err = -1;
	}
	fclose(in);
	if (fclose(out) != 0) {
		err = -1;
	}
	return err;
}

/* The fixture's files and the script, with SMOKE_DIR naming where they are. */
static int stage(char* script, size_t size)
{
	const char* dir = undo_fixture_dir();
	char path[1024];
	char define[1200];

	snprintf(path, sizeof(path), "%s/a.tga", dir);
	if (op_fixture_tga(path, 8, 7) < 0) {
		return -1;
	}
	snprintf(path, sizeof(path), "%s/b.bmp", dir);
	if (op_fixture_bmp(path, 6, 9) < 0) {
		return -1;
	}
	if (op_fixture_model(dir, "a.tga", "b.bmp") < 0) {
		return -1;
	}
	snprintf(path, sizeof(path), "%s/objpaint.poe", dir);
	if (copy_file(OBJPAINT_POE, path, NULL) < 0) {
		return -1;
	}
	snprintf(define, sizeof(define), "#define SMOKE_DIR \"%s\"\n", dir);
	snprintf(script, size, "%s/objpaint_smoke.poc", dir);
	return copy_file(OBJPAINT_SMOKE_POC, script, define);
}

/* The script's report: its failure count, -1 if it wrote none. */
static int script_errors(char* report, size_t size)
{
	char path[1024];
	FILE* f;
	size_t n;
	const char* p;
	int errors = -1;

	snprintf(path, sizeof(path), "%s/smoke.out", undo_fixture_dir());
	report[0] = '\0';
	f = fopen(path, "r");
	if (f == NULL) {
		return -1;
	}
	n = fread(report, 1, size - 1, f);
	report[n] = '\0';
	fclose(f);
	p = strstr(report, "errors ");
	if (p != NULL) {
		errors = atoi(p + 7);
	}
	return errors;
}

static unsigned long cmap_rgb(const Cmap* cmap, int ix)
{
	return ((unsigned long)cmap->ctab[ix].r << 16) | ((unsigned long)cmap->ctab[ix].g << 8) |
		   (unsigned long)cmap->ctab[ix].b;
}

MU_TEST(objpaint_smoke_loads_imports_and_checks_frames)
{
	char script[1024];
	char report[4096];
	unsigned long sums[2];
	int x, y, bad_a = 0, bad_b = 0, bad_pal = 0, errors;

	mu_check(undo_fixture_init(3) >= Success);
	quiet_token = undo_fixture_errors_to_stderr(true, NULL);
	mu_check(undo_init() >= Success);
	mu_check(stage(script, sizeof(script)) == 0);

	mu_assert_int_eq(Success, qrun_pocofile(script, false));
	errors = script_errors(report, sizeof(report));
	if (errors != 0) {
		fprintf(stderr, "objpaint_smoke.poc:\n%s\n", report);
	}
	mu_assert_int_eq(0, errors);

	/* the flic: two frames of the texture size */
	mu_assert_int_eq(2, flix.hdr.frame_count);
	mu_assert_int_eq(TEX_W, vb.pencel->width);
	mu_assert_int_eq(TEX_H, vb.pencel->height);

	/* frame 0 is a.tga less its two right-hand columns, colour for colour */
	undo_fixture_seek(0);
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			int ix = (int)pj_get_dot(vb.pencel, x, y);

			bad_a += cmap_rgb(vb.pencel->cmap, ix) != op_fixture_tga_rgb(x, y);
		}
	}
	sums[0] = undo_fixture_checksum();
	/* frame 1 is b.bmp less its two top rows, index for index */
	undo_fixture_seek(1);
	for (y = 0; y < TEX_H; y++) {
		for (x = 0; x < TEX_W; x++) {
			bad_b += (int)pj_get_dot(vb.pencel, x, y) != op_fixture_bmp_index(x, y + 2);
		}
	}
	for (x = 0; x < 16; x++) {
		bad_pal += cmap_rgb(vb.pencel->cmap, x) != op_fixture_bmp_pal(x);
	}
	sums[1] = undo_fixture_checksum();
	mu_assert_int_eq(0, bad_a);
	mu_assert_int_eq(0, bad_b);
	mu_assert_int_eq(0, bad_pal);
	mu_check(sums[0] != sums[1]);
}

MU_TEST_SUITE(objpaint_smoke_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(objpaint_smoke_loads_imports_and_checks_frames);
}

int main(void)
{
	MU_RUN_SUITE(objpaint_smoke_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
