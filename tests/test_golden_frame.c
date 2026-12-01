/* test_golden_frame.c - golden-frame capture, compare, update and PNG dump. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "minunit.h"

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "cmap.h"
#include "jimk.h"
#include "rastcall.h"
#include "rcel.h"
#include "wndo.h"

#include "golden_frame.h"
#include "undo_fixture.h"

#ifdef _MSC_VER
#define setenv(name, value, overwrite) _putenv_s(name, value)
#define unsetenv(name) _putenv_s(name, "")
#endif

static void test_setup(void)
{
	mu_check(undo_fixture_init(1) >= 0);
	golden_set_dir(undo_fixture_dir());
	unsetenv("GOLDEN_UPDATE");
}

static void test_teardown(void)
{
	unsetenv("GOLDEN_UPDATE");
	golden_set_dir(NULL);
	undo_fixture_cleanup();
}

/* A small synthetic frame with a pattern that differs at every pixel. */
static bool make_frame(GoldenFrame* f, int w, int h, int seed)
{
	int i;

	if (!golden_frame_alloc(f, w, h)) {
		return false;
	}
	for (i = 0; i < w * h * 3; i++) {
		f->rgb[i] = (unsigned char)((i * 7 + seed * 31) & 0xFF);
	}
	return true;
}

static bool file_exists(const char* path)
{
	FILE* fp = fopen(path, "rb");

	if (fp == NULL) {
		return false;
	}
	fclose(fp);
	return true;
}

MU_TEST(golden_frame_round_trips_through_file)
{
	GoldenFrame f, back;
	char path[1024];

	mu_check(make_frame(&f, 13, 7, 1));
	snprintf(path, sizeof(path), "%s/rt.gfr", undo_fixture_dir());
	mu_check(golden_write(&f, path) == 0);

	memset(&back, 0, sizeof(back));
	mu_check(golden_read(&back, path) == 0);
	mu_check(back.width == 13);
	mu_check(back.height == 7);
	mu_check(memcmp(back.rgb, f.rgb, 13 * 7 * 3) == 0);

	/* golden_compare finds the same file by name. */
	mu_check(golden_compare(&f, "rt") == 0);

	golden_frame_free(&back);
	golden_frame_free(&f);
}

MU_TEST(golden_compare_names_first_differing_pixel)
{
	GoldenFrame f;
	GoldenDiff d;
	unsigned char* p;

	mu_check(make_frame(&f, 10, 6, 2));
	setenv("GOLDEN_UPDATE", "1", 1);
	mu_check(golden_compare(&f, "diff") == 0);
	unsetenv("GOLDEN_UPDATE");

	/* Change two pixels; the first in raster order must be reported. */
	p = f.rgb + (4 * 10 + 7) * 3;
	p[0] ^= 0xFF;
	p[2] ^= 0x01;
	f.rgb[(5 * 10 + 1) * 3 + 1] ^= 0x80;

	mu_check(golden_compare_ex(&f, "diff", &d) != 0);
	mu_check(d.size_mismatch == false);
	mu_check(d.x == 7);
	mu_check(d.y == 4);
	mu_check(d.actual[0] == p[0]);
	mu_check(d.actual[1] == p[1]);
	mu_check(d.actual[2] == p[2]);
	mu_check(d.expected[0] == (unsigned char)(p[0] ^ 0xFF));
	mu_check(d.expected[1] == p[1]);
	mu_check(d.expected[2] == (unsigned char)(p[2] ^ 0x01));

	/* The printing wrapper fails the same way. */
	mu_check(golden_compare(&f, "diff") != 0);

	/* A frame of another size is a mismatch too. */
	golden_frame_free(&f);
	mu_check(make_frame(&f, 9, 6, 2));
	mu_check(golden_compare_ex(&f, "diff", &d) != 0);
	mu_check(d.size_mismatch == true);

	/* A missing golden file is a failure, not a pass. */
	mu_check(golden_compare(&f, "no_such_golden") != 0);

	golden_frame_free(&f);
}

MU_TEST(golden_update_env_rewrites_instead_of_comparing)
{
	GoldenFrame a, b;
	char path[1024];

	mu_check(make_frame(&a, 8, 8, 3));
	mu_check(make_frame(&b, 8, 8, 4));
	snprintf(path, sizeof(path), "%s/upd.gfr", undo_fixture_dir());

	setenv("GOLDEN_UPDATE", "1", 1);
	mu_check(golden_compare(&a, "upd") == 0);
	mu_check(file_exists(path));
	/* With the variable set a different frame passes and replaces the file. */
	mu_check(golden_compare(&b, "upd") == 0);
	unsetenv("GOLDEN_UPDATE");

	mu_check(golden_compare(&b, "upd") == 0);
	mu_check(golden_compare(&a, "upd") != 0);

	/* GOLDEN_UPDATE=0 compares. */
	setenv("GOLDEN_UPDATE", "0", 1);
	mu_check(golden_compare(&a, "upd") != 0);
	unsetenv("GOLDEN_UPDATE");

	golden_frame_free(&a);
	golden_frame_free(&b);
}

MU_TEST(golden_capture_matches_cmap_lookup_of_index_plane)
{
	Rcel* vis = vb.screen->viscel;
	GoldenFrame f;
	int x, y, i;
	int mismatches = 0;

	mu_check(vis != NULL);
	for (i = 0; i < COLORS; i++) {
		vis->cmap->ctab[i].r = (UBYTE)(i * 3);
		vis->cmap->ctab[i].g = (UBYTE)(255 - i);
		vis->cmap->ctab[i].b = (UBYTE)(i * 7 + 1);
	}
	pj_cmap_load(vis, vis->cmap); /* what is presented is the loaded palette */
	for (y = 0; y < vis->height; y++) {
		for (x = 0; x < vis->width; x++) {
			pj_put_dot(vis, (Pixel)((x * 5 + y * 3) & 0xFF), x, y);
		}
	}

	memset(&f, 0, sizeof(f));
	mu_check(golden_capture_screen(&f) == 0);
	mu_check(f.width == vis->width);
	mu_check(f.height == vis->height);
	for (y = 0; y < f.height && mismatches == 0; y++) {
		for (x = 0; x < f.width; x++) {
			Pixel ix = pj_get_dot(vis, x, y);
			const Rgb3* c = &vis->cmap->ctab[ix];
			const unsigned char* p = f.rgb + ((size_t)y * f.width + x) * 3;

			if (p[0] != c->r || p[1] != c->g || p[2] != c->b) {
				mismatches++;
				break;
			}
		}
	}
	mu_check(mismatches == 0);

	golden_frame_free(&f);
}

MU_TEST(golden_dump_png_writes_a_decodable_file)
{
	GoldenFrame f;
	char path[1024];
	unsigned char* px;
	int w = 0, h = 0, n = 0;

	mu_check(make_frame(&f, 11, 5, 5));
	snprintf(path, sizeof(path), "%s/dump.png", undo_fixture_dir());
	mu_check(golden_dump_png(&f, path) == 0);

	px = stbi_load(path, &w, &h, &n, 3);
	mu_check(px != NULL);
	if (px != NULL) {
		mu_check(w == 11);
		mu_check(h == 5);
		mu_check(memcmp(px, f.rgb, 11 * 5 * 3) == 0);
		stbi_image_free(px);
	}
	golden_frame_free(&f);
}

MU_TEST_SUITE(golden_frame_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(golden_frame_round_trips_through_file);
	MU_RUN_TEST(golden_compare_names_first_differing_pixel);
	MU_RUN_TEST(golden_update_env_rewrites_instead_of_comparing);
	MU_RUN_TEST(golden_capture_matches_cmap_lookup_of_index_plane);
	MU_RUN_TEST(golden_dump_png_writes_a_decodable_file);
}

int main(void)
{
	MU_RUN_SUITE(golden_frame_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
