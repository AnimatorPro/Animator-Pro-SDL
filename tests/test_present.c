/* test_present.c - the presentation loop (src/rastlib/present.c).
 *
 * The unit tests call pj_present_compose() on synthetic buffers.  The
 * fixture tests boot the application core on the SDL dummy driver and check
 * that palette changes reach the table and that golden captures are still
 * the screen through its palette.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "minunit.h"

#include "cmap.h"
#include "jimk.h"
#include "present.h"
#include "rastcall.h"
#include "rcel.h"
#include "tagrast.h"
#include "wndo.h"

#include "golden_frame.h"
#include "undo_fixture.h"

#define W 37
#define H 11
#define IPITCH 41 /* index and class rows are padded */
#define OPITCH 45 /* output rows are padded */
#define PAD 0xDEADBEEFu

static uint8_t index_buf[H * IPITCH];
static uint8_t class_buf[H * IPITCH];
static uint32_t out_buf[H * OPITCH];
static uint8_t pal[256 * 3];
static uint32_t ui[256];

static uint32_t argb(const uint8_t* rgb)
{
	return 0xFF000000u | ((uint32_t)rgb[0] << 16) | ((uint32_t)rgb[1] << 8) | rgb[2];
}

static void make_palette(int seed)
{
	int i;

	for (i = 0; i < 256; i++) {
		pal[3 * i + 0] = (uint8_t)(i * 3 + seed);
		pal[3 * i + 1] = (uint8_t)(255 - i + seed * 5);
		pal[3 * i + 2] = (uint8_t)(i * 7 + 1 + seed * 11);
	}
}

static void make_ui_table(void)
{
	int i;

	for (i = 0; i < 256; i++) {
		/* Top byte set on purpose: it must be ignored. */
		ui[i] = 0x12000000u | ((uint32_t)(255 - i) << 16) | ((uint32_t)(i ^ 0x5A) << 8) |
				(uint32_t)(i * 13 & 0xFF);
	}
}

/* Indices cover all 256 values; padding bytes are distinct garbage. */
static void make_index_plane(void)
{
	int x, y;

	for (y = 0; y < H; y++) {
		for (x = 0; x < IPITCH; x++) {
			index_buf[y * IPITCH + x] = (uint8_t)(x < W ? (x * 5 + y * 23) & 0xFF : 0x77);
			class_buf[y * IPITCH + x] = (uint8_t)(x < W ? ((x + y) & 1) : 0x55);
		}
	}
}

static void clear_out(void)
{
	int i;

	for (i = 0; i < H * OPITCH; i++) {
		out_buf[i] = PAD;
	}
}

static int padding_untouched(void)
{
	int x, y;

	for (y = 0; y < H; y++) {
		for (x = W; x < OPITCH; x++) {
			if (out_buf[y * OPITCH + x] != PAD) {
				return 0;
			}
		}
	}
	return 1;
}

/* Number of pixels that are not the palette colour of their index. */
static int palette_mismatches(void)
{
	int x, y, bad = 0;

	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			uint8_t ix = index_buf[y * IPITCH + x];

			if (out_buf[y * OPITCH + x] != argb(&pal[3 * ix])) {
				bad++;
			}
		}
	}
	return bad;
}

static void compose(const uint8_t* cls)
{
	clear_out();
	pj_present_compose(out_buf, OPITCH, W, H, index_buf, IPITCH, cls, IPITCH);
}

static void unit_setup(void)
{
	pj_present_set_ui_table(NULL);
	pj_present_set_cursor_sprite(NULL, 0, 0, 0, 0, 0, 0, 0);
	make_palette(0);
	pj_present_set_palette(0, 256, pal);
	make_index_plane();
}

static void unit_teardown(void)
{
	pj_present_set_ui_table(NULL);
	pj_present_set_cursor_sprite(NULL, 0, 0, 0, 0, 0, 0, 0);
}

/*--------------------------------------------------------------*/
/* Unit tests on synthetic buffers.                             */
/*--------------------------------------------------------------*/

MU_TEST(present_without_class_plane_matches_cmap_lookup)
{
	compose(NULL);
	mu_check(palette_mismatches() == 0);
	mu_check(padding_untouched());

	/* A partial palette update changes only its range. */
	pal[3 * 40 + 0] = 1;
	pal[3 * 40 + 1] = 2;
	pal[3 * 40 + 2] = 3;
	pal[3 * 41 + 0] = 4;
	pal[3 * 41 + 1] = 5;
	pal[3 * 41 + 2] = 6;
	pj_present_set_palette(40, 2, &pal[3 * 40]);
	compose(NULL);
	mu_check(palette_mismatches() == 0);
	mu_check(padding_untouched());
}

MU_TEST(present_picks_table_by_class)
{
	int x, y, bad = 0;

	make_ui_table();
	pj_present_set_ui_table(ui);
	compose(class_buf);
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			uint8_t ix = index_buf[y * IPITCH + x];
			uint32_t want = class_buf[y * IPITCH + x] == PJ_CLASS_UI
								? (0xFF000000u | (ui[ix] & 0xFFFFFFu))
								: argb(&pal[3 * ix]);

			if (out_buf[y * OPITCH + x] != want) {
				bad++;
			}
		}
	}
	mu_check(bad == 0);
	mu_check(padding_untouched());
}

MU_TEST(present_ui_table_mirrors_palette_until_set)
{
	const uint32_t* t = pj_present_table();
	int i, same = 1;

	/* No UI table: UI pixels show the palette. */
	compose(class_buf);
	mu_check(palette_mismatches() == 0);
	for (i = 0; i < 256; i++) {
		same &= t[256 + i] == t[i];
	}
	mu_check(same);

	/* The mirror follows palette changes. */
	make_palette(3);
	pj_present_set_palette(0, 256, pal);
	compose(class_buf);
	mu_check(palette_mismatches() == 0);

	/* Once set, the UI table no longer follows the palette... */
	make_ui_table();
	pj_present_set_ui_table(ui);
	make_palette(9);
	pj_present_set_palette(0, 256, pal);
	same = 1;
	for (i = 0; i < 256; i++) {
		same &= t[256 + i] == (0xFF000000u | (ui[i] & 0xFFFFFFu));
		same &= t[i] == argb(&pal[3 * i]);
	}
	mu_check(same);

	/* ...until it is cleared again. */
	pj_present_set_ui_table(NULL);
	compose(class_buf);
	mu_check(palette_mismatches() == 0);
}

static int layer_calls;
static Pj_present_frame layer_frame;

static void counting_layer(const Pj_present_frame* f, void* data)
{
	(void)data;
	layer_calls++;
	layer_frame = *f;
}

static void painting_layer(const Pj_present_frame* f, void* data)
{
	f->out[0] = *(const uint32_t*)data;
}

MU_TEST(present_empty_view_and_sprite_slots_change_nothing)
{
	static const uint8_t sprite[2 * 3] = {0, 7, 0, 9, 0, 11};
	uint32_t paint = 0xFF010203u;
	int dummy;

	/* Nothing registered. */
	compose(class_buf);
	mu_check(palette_mismatches() == 0);
	mu_check(padding_untouched());

	/* A layer that is added and removed again is not run. */
	layer_calls = 0;
	mu_check(pj_present_add_view_layer(counting_layer, &dummy) == 0);
	pj_present_remove_view_layer(counting_layer, &dummy);
	compose(class_buf);
	mu_check(layer_calls == 0);
	mu_check(palette_mismatches() == 0);

	/* A hidden sprite, and a sprite with no image, draw nothing. */
	pj_present_set_cursor_sprite(sprite, 3, 2, 0, 0, 4, 4, 0);
	compose(class_buf);
	mu_check(palette_mismatches() == 0);
	pj_present_set_cursor_sprite(NULL, 3, 2, 0, 0, 4, 4, 1);
	compose(class_buf);
	mu_check(palette_mismatches() == 0);

	/* The slots are live: a registered layer runs on the frame after the
	 * lookup, and a visible sprite draws its non-zero pixels through the UI
	 * table, clipped, at (x, y) minus the hot spot. */
	mu_check(pj_present_add_view_layer(counting_layer, &dummy) == 0);
	mu_check(pj_present_add_view_layer(painting_layer, &paint) == 0);
	layer_calls = 0;
	compose(class_buf);
	mu_check(layer_calls == 1);
	mu_check(layer_frame.out == out_buf && layer_frame.w == W && layer_frame.h == H);
	mu_check(layer_frame.cls == class_buf && layer_frame.table == pj_present_table());
	mu_check(out_buf[0] == paint);
	pj_present_remove_view_layer(painting_layer, &paint);
	pj_present_remove_view_layer(counting_layer, &dummy);

	make_ui_table();
	pj_present_set_ui_table(ui);
	pj_present_set_cursor_sprite(sprite, 3, 2, 1, 1, W - 1, 1, 1);
	compose(NULL);
	mu_check(out_buf[0 * OPITCH + W - 1] == (0xFF000000u | (ui[7] & 0xFFFFFFu)));
	mu_check(out_buf[1 * OPITCH + W - 2] == (0xFF000000u | (ui[9] & 0xFFFFFFu)));
	mu_check(out_buf[1 * OPITCH + W - 1] == argb(&pal[3 * index_buf[1 * IPITCH + W - 1]]));
	mu_check(out_buf[0 * OPITCH + W - 2] == argb(&pal[3 * index_buf[0 * IPITCH + W - 2]]));
	mu_check(padding_untouched());
}

MU_TEST(present_table_is_64_byte_aligned_and_not_rebuilt_per_frame)
{
	const uint32_t* t = pj_present_table();
	unsigned long before;
	int i;

	mu_check(((uintptr_t)t & 63u) == 0);

	before = pj_present_table_rebuilds();
	for (i = 0; i < 5; i++) {
		compose(class_buf);
		compose(NULL);
	}
	mu_check(pj_present_table_rebuilds() == before);
	mu_check(pj_present_table() == t);

	/* A palette change and a UI-table change each rebuild once. */
	pj_present_set_palette(0, 1, pal);
	mu_check(pj_present_table_rebuilds() == before + 1);
	make_ui_table();
	pj_present_set_ui_table(ui);
	mu_check(pj_present_table_rebuilds() == before + 2);
	mu_check(pj_present_table() == t);
}

/* Not a check: prints the cost of one 1920x1080 present, for the record. */
MU_TEST(present_cost_at_1920x1080_is_reported)
{
	enum { CW = 1920, CH = 1080, N = 30 };
	uint8_t* ix = (uint8_t*)malloc((size_t)CW * CH);
	uint8_t* cl = (uint8_t*)malloc((size_t)CW * CH);
	uint32_t* out = (uint32_t*)malloc((size_t)CW * CH * sizeof(uint32_t));
	clock_t t0, t1;
	size_t i;
	int n;

	mu_check(ix != NULL && cl != NULL && out != NULL);
	if (ix != NULL && cl != NULL && out != NULL) {
		for (i = 0; i < (size_t)CW * CH; i++) {
			ix[i] = (uint8_t)(i * 31 >> 3);
			cl[i] = (uint8_t)((i >> 9) & 1);
		}
		t0 = clock();
		for (n = 0; n < N; n++) {
			pj_present_compose(out, CW, CW, CH, ix, CW, cl, CW);
		}
		t1 = clock();
		printf("present 1920x1080 with class plane: %.2f ms\n",
			   (double)(t1 - t0) * 1000.0 / CLOCKS_PER_SEC / N);
		mu_check(out[0] == pj_present_table()[ix[0]]);
	}
	free(ix);
	free(cl);
	free(out);
}

/*--------------------------------------------------------------*/
/* Fixture tests: the application core on the SDL dummy driver. */
/*--------------------------------------------------------------*/

static void fixture_setup(void)
{
	mu_check(undo_fixture_init(1) >= 0);
}

static void fixture_teardown(void)
{
	undo_fixture_cleanup();
}

static void load_test_palette(Rcel* vis, int seed)
{
	int i;

	for (i = 0; i < COLORS; i++) {
		vis->cmap->ctab[i].r = (UBYTE)(i * 3 + seed);
		vis->cmap->ctab[i].g = (UBYTE)(255 - i);
		vis->cmap->ctab[i].b = (UBYTE)(i * 7 + 1 + seed);
	}
	pj_cmap_load(vis, vis->cmap);
}

MU_TEST(present_tables_rebuild_on_palette_change)
{
	Rcel* vis = vb.screen->viscel;
	const uint32_t* t = pj_present_table();
	unsigned long before;
	int i, same = 1;

	mu_check(vis != NULL);
	before = pj_present_table_rebuilds();
	load_test_palette(vis, 17);
	mu_check(pj_present_table_rebuilds() > before);
	/* Both halves follow the palette at once; the UI half keeps the menu
	 * colours at 251-255 and the current colour at 250. */
	for (i = 0; i < COLORS; i++) {
		const Rgb3* c = &vis->cmap->ctab[i];
		uint32_t want =
			0xFF000000u | ((uint32_t)c->r << 16) | ((uint32_t)c->g << 8) | (uint32_t)c->b;
		uint32_t want_ui;

		if (i >= FIRST_MUCOLOR) {
			c = &vb.screen->mc_ideals[i - FIRST_MUCOLOR];
		} else if (i == 250) {
			c = &vis->cmap->ctab[(Pixel)vs.ccolor];
		}
		want_ui = 0xFF000000u | ((uint32_t)c->r << 16) | ((uint32_t)c->g << 8) | (uint32_t)c->b;
		same &= t[i] == want;
		same &= t[256 + i] == want_ui;
	}
	mu_check(same);
}

MU_TEST(legacy_goldens_unchanged_by_present_loop)
{
	Rcel* vis = vb.screen->viscel;
	GoldenFrame f;
	int x, y, mismatches = 0;

	mu_check(vis != NULL);
	load_test_palette(vis, 5);
	for (y = 0; y < vis->height; y++) {
		for (x = 0; x < vis->width; x++) {
			pj_put_dot(vis, (Pixel)((x * 5 + y * 3) & 0xFF), x, y);
		}
	}

	/* The capture is the presented frame, which is the cmap lookup of the
	 * index plane the legacy goldens were taken with. */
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

MU_TEST_SUITE(present_unit_suite)
{
	MU_SUITE_CONFIGURE(&unit_setup, &unit_teardown);
	MU_RUN_TEST(present_without_class_plane_matches_cmap_lookup);
	MU_RUN_TEST(present_picks_table_by_class);
	MU_RUN_TEST(present_ui_table_mirrors_palette_until_set);
	MU_RUN_TEST(present_empty_view_and_sprite_slots_change_nothing);
	MU_RUN_TEST(present_table_is_64_byte_aligned_and_not_rebuilt_per_frame);
	MU_RUN_TEST(present_cost_at_1920x1080_is_reported);
}

MU_TEST_SUITE(present_fixture_suite)
{
	MU_SUITE_CONFIGURE(&fixture_setup, &fixture_teardown);
	MU_RUN_TEST(present_tables_rebuild_on_palette_change);
	MU_RUN_TEST(legacy_goldens_unchanged_by_present_loop);
}

int main(void)
{
	MU_RUN_SUITE(present_unit_suite);
	MU_RUN_SUITE(present_fixture_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
