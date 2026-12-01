/* test_quant.c - from a decoded texture to a frame's indexed pixels: the
 * common size, the bottom-left crop, the palette (as is, exact, or median
 * cut), the alpha key at index 0 and the ordered dither.
 *
 * The images are built in memory as op_image_decode leaves them, so these
 * tests need no files. */
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "op_image.h"
#include "op_model.h"

int test_quant_run(void);

static OpImage img;
static OpIndexed out;
static char msg[OP_IMAGE_MSG_SIZE];

static void quant_setup(void)
{
	op_image_init(&img);
	op_indexed_init(&out);
	msg[0] = '\0';
}

static void quant_teardown(void)
{
	op_image_free(&img);
	op_indexed_free(&out);
}

/* A w x h truecolour image, all pixels transparent black. */
static void make_rgba(int w, int h)
{
	op_image_free(&img);
	img.w = w;
	img.h = h;
	img.indexed = false;
	img.pixels = (uint8_t*)calloc((size_t)w * (size_t)h * 4, 1);
}

static void set_rgba(int x, int y, int r, int g, int b, int a)
{
	uint8_t* p = img.pixels + ((size_t)y * (size_t)img.w + (size_t)x) * 4;

	p[0] = (uint8_t)r;
	p[1] = (uint8_t)g;
	p[2] = (uint8_t)b;
	p[3] = (uint8_t)a;
}

static const uint8_t* rgba_at(int x, int y)
{
	return img.pixels + ((size_t)y * (size_t)img.w + (size_t)x) * 4;
}

/* A w x h indexed image with a palette of n entries, entry i = (i, 255-i,
 * i/2), every pixel index 0. */
static void make_indexed(int w, int h, int n)
{
	int i;

	op_image_free(&img);
	img.w = w;
	img.h = h;
	img.indexed = true;
	img.pixels = (uint8_t*)calloc((size_t)w * (size_t)h, 1);
	img.pal_count = n;
	for (i = 0; i < n; i++) {
		img.pal[i][0] = (uint8_t)i;
		img.pal[i][1] = (uint8_t)(255 - i);
		img.pal[i][2] = (uint8_t)(i / 2);
	}
	img.format = OP_IMG_PNG;
}

static int out_px(int x, int y)
{
	return out.pixels[(size_t)y * (size_t)out.w + (size_t)x];
}

/* Index of colour (r, g, b) in out's palette among entries [from, colors),
 * -1 if absent. */
static int pal_find(int from, int r, int g, int b)
{
	int i;

	for (i = from; i < out.colors; i++) {
		if (out.pal[i][0] == r && out.pal[i][1] == g && out.pal[i][2] == b) {
			return i;
		}
	}
	return -1;
}

static void check_rgb_table(void)
{
	int i;

	for (i = 0; i < 256; i++) {
		uint32_t want = ((uint32_t)out.pal[i][0] << 16) | ((uint32_t)out.pal[i][1] << 8) |
						(uint32_t)out.pal[i][2];
		if (out.rgb[i] != want) {
			mu_fail("rgb[] does not match pal[]");
		}
	}
}

/*----------------------------------------------------------------------------
 * Size and crop
 *--------------------------------------------------------------------------*/

MU_TEST(plan_sizes_takes_min_width_and_min_height_independently)
{
	static const int ws[3] = {256, 512, 256};
	static const int hs[3] = {256, 256, 512};
	int w = -1, h = -1;
	OpModel m;
	int i;

	mu_assert_int_eq(2, op_plan_sizes(ws, hs, 3, &w, &h));
	mu_assert_int_eq(256, w);
	mu_assert_int_eq(256, h);

	/* Only the two non-square ones are cropped; one each way. */
	{
		static const int ws2[2] = {512, 256};
		static const int hs2[2] = {256, 512};

		mu_assert_int_eq(2, op_plan_sizes(ws2, hs2, 2, &w, &h));
		mu_assert_int_eq(256, w);
		mu_assert_int_eq(256, h);
	}
	/* One texture, or all the same size: nothing is cropped. */
	mu_assert_int_eq(0, op_plan_sizes(ws, hs, 1, &w, &h));
	mu_assert_int_eq(256, w);
	mu_assert_int_eq(256, h);
	/* None, or none with a known size: 0 x 0, nothing cropped. */
	mu_assert_int_eq(0, op_plan_sizes(ws, hs, 0, &w, &h));
	mu_assert_int_eq(0, w);
	mu_assert_int_eq(0, h);
	{
		static const int wz[2] = {0, 64};
		static const int hz[2] = {64, 0};

		mu_assert_int_eq(0, op_plan_sizes(wz, hz, 2, &w, &h));
		mu_assert_int_eq(0, w);
		mu_assert_int_eq(0, h);
	}

	/* The same through a model's textures (orig_w / orig_h). */
	op_model_init(&m);
	m.textures = (OpTexture*)calloc(3, sizeof(OpTexture));
	mu_check(m.textures != NULL);
	m.texture_count = 3;
	for (i = 0; i < 3; i++) {
		m.textures[i].orig_w = (uint16_t)ws[i];
		m.textures[i].orig_h = (uint16_t)hs[i];
	}
	w = h = -1;
	mu_assert_int_eq(2, op_model_plan_texture_sizes(&m, &w, &h));
	mu_assert_int_eq(256, w);
	mu_assert_int_eq(256, h);
	op_model_free(&m);
}

MU_TEST(crop_keeps_bottom_left_marker_and_drops_top_row_marker)
{
	int x, y;

	/* 6 x 5: grey, a red marker in the bottom-left corner, a blue one in
	 * the top row and a green one in the right column. */
	make_rgba(6, 5);
	for (y = 0; y < 5; y++) {
		for (x = 0; x < 6; x++) {
			set_rgba(x, y, 100 + x, 100 + y, 100, 255);
		}
	}
	set_rgba(0, 4, 255, 0, 0, 255);
	set_rgba(1, 0, 0, 0, 255, 255);
	set_rgba(5, 2, 0, 255, 0, 255);

	mu_assert_int_eq(Success, op_image_crop(&img, 4, 3));
	mu_assert_int_eq(4, img.w);
	mu_assert_int_eq(3, img.h);
	/* Kept: columns 0..3, rows 2..4 of the original. */
	mu_check(memcmp(rgba_at(0, 2), "\xff\x00\x00\xff", 4) == 0);
	for (y = 0; y < 3; y++) {
		for (x = 0; x < 4; x++) {
			const uint8_t* p = rgba_at(x, y);

			if (x == 0 && y == 2) {
				continue;
			}
			mu_assert_int_eq(100 + x, p[0]);
			mu_assert_int_eq(100 + y + 2, p[1]);
			mu_assert_int_eq(100, p[2]);
		}
	}

	/* Indexed, the same rule; the palette is untouched. */
	make_indexed(3, 3, 4);
	img.pixels[0 * 3 + 0] = 3; /* top row marker */
	img.pixels[2 * 3 + 0] = 2; /* bottom-left marker */
	img.pixels[1 * 3 + 2] = 1; /* right column */
	mu_assert_int_eq(Success, op_image_crop(&img, 2, 2));
	mu_assert_int_eq(2, img.w);
	mu_assert_int_eq(2, img.h);
	mu_assert_int_eq(0, img.pixels[0]);
	mu_assert_int_eq(0, img.pixels[1]);
	mu_assert_int_eq(2, img.pixels[2]);
	mu_assert_int_eq(0, img.pixels[3]);
	mu_assert_int_eq(4, img.pal_count);

	/* The same size: unchanged.  Larger than the image, or empty: refused. */
	mu_assert_int_eq(Success, op_image_crop(&img, 2, 2));
	mu_assert_int_eq(Err_bad_input, op_image_crop(&img, 3, 2));
	mu_assert_int_eq(Err_bad_input, op_image_crop(&img, 2, 0));
	mu_assert_int_eq(2, img.w);
	mu_assert_int_eq(2, img.h);
}

MU_TEST(crop_happens_before_quantize_so_palette_has_only_kept_colours)
{
	int x, y;

	/* 4 x 4 of four colours; the top row alone holds a fifth, magenta. */
	make_rgba(4, 4);
	for (y = 0; y < 4; y++) {
		for (x = 0; x < 4; x++) {
			set_rgba(x, y, x * 60, 10, 20, 255);
		}
	}
	set_rgba(2, 0, 255, 0, 255, 255);

	mu_assert_int_eq(Success, op_image_import(&img, 4, 3, 0, &out, msg, sizeof msg));
	mu_assert_int_eq(4, out.w);
	mu_assert_int_eq(3, out.h);
	mu_assert_int_eq(4, out.colors);
	mu_assert_int_eq(-1, pal_find(0, 255, 0, 255));
	for (x = 0; x < 4; x++) {
		mu_check(pal_find(0, x * 60, 10, 20) >= 0);
	}
	/* The rest of the palette is black. */
	for (x = 4; x < 256; x++) {
		mu_check(out.pal[x][0] == 0 && out.pal[x][1] == 0 && out.pal[x][2] == 0);
	}
	/* No crop asked for: the magenta stays. */
	make_rgba(4, 4);
	set_rgba(2, 0, 255, 0, 255, 255);
	mu_assert_int_eq(Success, op_image_import(&img, 4, 4, 0, &out, msg, sizeof msg));
	mu_check(pal_find(0, 255, 0, 255) >= 0);
	/* A target larger than the image is refused, not padded. */
	mu_assert_int_eq(Err_bad_input, op_image_import(&img, 5, 4, 0, &out, msg, sizeof msg));
	mu_check(out.pixels == NULL);
}

/*----------------------------------------------------------------------------
 * Palettes
 *--------------------------------------------------------------------------*/

MU_TEST(truecolour_with_at_most_256_colours_is_lossless)
{
	int x, y;

	/* 32 x 8 = 256 distinct colours, laid out so the order of first
	 * appearance is not the order of their values. */
	make_rgba(32, 8);
	for (y = 0; y < 8; y++) {
		for (x = 0; x < 32; x++) {
			int k = y * 32 + x;
			int v = (k * 97) & 255;

			set_rgba(x, y, v, 255 - v, (v * 7) & 255, 200 + (k & 7));
		}
	}
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_assert_int_eq(256, out.colors);
	mu_check(!out.quantized);
	for (y = 0; y < 8; y++) {
		for (x = 0; x < 32; x++) {
			const uint8_t* p = rgba_at(x, y);
			int ix = out_px(x, y);

			/* first appearance order: pixel k is the k-th colour */
			mu_assert_int_eq(y * 32 + x, ix);
			mu_assert_int_eq(p[0], out.pal[ix][0]);
			mu_assert_int_eq(p[1], out.pal[ix][1]);
			mu_assert_int_eq(p[2], out.pal[ix][2]);
		}
	}
	check_rgb_table();

	/* Repeats keep their first index. */
	make_rgba(3, 1);
	set_rgba(0, 0, 9, 8, 7, 255);
	set_rgba(1, 0, 1, 2, 3, 255);
	set_rgba(2, 0, 9, 8, 7, 255);
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_assert_int_eq(2, out.colors);
	mu_assert_int_eq(0, out_px(0, 0));
	mu_assert_int_eq(1, out_px(1, 0));
	mu_assert_int_eq(0, out_px(2, 0));
	mu_assert_int_eq(0x090807, (int)out.rgb[0]);
	mu_assert_int_eq(0x010203, (int)out.rgb[1]);
}

MU_TEST(truecolour_with_more_colours_quantizes_to_256_within_error_bound)
{
	int x, y;
	double sum_err = 0;
	int max_err = 0;
	int used[256];
	int n_used = 0;

	/* 128 x 128 of r = 2x, g = 2y, b = x + y: 16384 distinct colours. */
	make_rgba(128, 128);
	for (y = 0; y < 128; y++) {
		for (x = 0; x < 128; x++) {
			set_rgba(x, y, 2 * x, 2 * y, x + y, 255);
		}
	}
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_check(out.quantized);
	mu_check(out.colors <= 256);
	mu_check(out.colors > 200);
	memset(used, 0, sizeof used);
	for (y = 0; y < 128; y++) {
		for (x = 0; x < 128; x++) {
			const uint8_t* p = rgba_at(x, y);
			int ix = out_px(x, y);
			int c;

			mu_check(ix < out.colors);
			if (!used[ix]) {
				used[ix] = 1;
				n_used++;
			}
			for (c = 0; c < 3; c++) {
				int e = abs((int)p[c] - (int)out.pal[ix][c]);

				sum_err += e;
				if (e > max_err) {
					max_err = e;
				}
			}
		}
	}
	/* 256 colours over a 256 x 256 plane: cells about 16 wide. */
	sum_err /= 128.0 * 128.0 * 3.0;
	if (sum_err > 4.0 || max_err > 16) {
		char buf[128];

		snprintf(buf, sizeof buf, "mean error %.2f, max %d", sum_err, max_err);
		mu_fail(buf);
	}
	mu_check(n_used > 200);
	check_rgb_table();

	/* The same input gives the same output. */
	{
		OpIndexed again;
		op_indexed_init(&again);
		mu_assert_int_eq(Success, op_image_quantize(&img, 0, &again, msg, sizeof msg));
		mu_check(memcmp(again.pixels, out.pixels, 128 * 128) == 0);
		mu_check(memcmp(again.pal, out.pal, sizeof out.pal) == 0);
		op_indexed_free(&again);
	}

	/* 257 colours: one over the limit, still quantized to at most 256. */
	make_rgba(257, 1);
	for (x = 0; x < 257; x++) {
		set_rgba(x, 0, x & 255, x >> 8, 0, 255);
	}
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_check(out.quantized);
	mu_check(out.colors <= 256);
}

MU_TEST(indexed_source_passes_through_index_exact)
{
	int x, y;

	/* A palette with repeated colours: through RGB the indices would merge. */
	make_indexed(16, 16, 200);
	img.pal[7][0] = img.pal[3][0];
	img.pal[7][1] = img.pal[3][1];
	img.pal[7][2] = img.pal[3][2];
	for (y = 0; y < 16; y++) {
		for (x = 0; x < 16; x++) {
			img.pixels[y * 16 + x] = (uint8_t)((x * 16 + y) % 256);
		}
	}
	/* An index past pal_count is kept too. */
	img.pixels[5] = 250;
	{
		uint8_t want[256];
		memcpy(want, img.pixels, 256);

		mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
		mu_check(memcmp(want, out.pixels, 256) == 0);
	}
	mu_check(!out.quantized);
	mu_assert_int_eq(-1, out.swapped_from);
	mu_assert_int_eq(200, out.colors);
	mu_check(memcmp(out.pal, img.pal, sizeof out.pal) == 0);
	check_rgb_table();
	mu_assert_string_eq("", msg);

	/* With a transparent entry but alpha off: still exact. */
	img.pal_alpha[9] = 0;
	img.transparent_index = 9;
	img.has_alpha = true;
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_check(memcmp(img.pixels, out.pixels, 256) == 0);
	mu_assert_int_eq(-1, out.swapped_from);
}

MU_TEST(alpha_below_128_maps_to_index_0_and_leaves_255_colours)
{
	int x, y;
	int seen0 = 0;

	/* 300 opaque colours plus transparent pixels in various colours. */
	make_rgba(20, 16);
	for (y = 0; y < 16; y++) {
		for (x = 0; x < 20; x++) {
			int k = y * 20 + x;

			set_rgba(x, y, k & 255, (k >> 8) * 100, 50, 255);
		}
	}
	set_rgba(0, 0, 10, 20, 30, 0);
	set_rgba(1, 0, 200, 20, 30, 127);
	set_rgba(2, 0, 200, 20, 30, 128); /* opaque enough */
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_ALPHA, &out, msg, sizeof msg));
	mu_check(out.quantized);
	mu_check(out.colors <= 256);
	mu_assert_int_eq(0, out_px(0, 0));
	mu_assert_int_eq(0, out_px(1, 0));
	for (y = 0; y < 16; y++) {
		for (x = 0; x < 20; x++) {
			if (out_px(x, y) == 0) {
				seen0++;
			}
		}
	}
	mu_assert_int_eq(2, seen0);

	/* Exactly 255 opaque colours fit losslessly beside index 0. */
	make_rgba(256, 1);
	for (x = 0; x < 255; x++) {
		set_rgba(x, 0, x, 1, 2, 255);
	}
	set_rgba(255, 0, 7, 7, 7, 3);
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_ALPHA, &out, msg, sizeof msg));
	mu_check(!out.quantized);
	mu_assert_int_eq(256, out.colors);
	for (x = 0; x < 255; x++) {
		mu_assert_int_eq(x + 1, out_px(x, 0));
		mu_assert_int_eq(x, out.pal[x + 1][0]);
	}
	mu_assert_int_eq(0, out_px(255, 0));

	/* 256 opaque colours with alpha on: one too many, so quantized; index
	 * 0 is never given to an opaque pixel. */
	make_rgba(256, 1);
	for (x = 0; x < 256; x++) {
		set_rgba(x, 0, x, 1, 2, 255);
	}
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_ALPHA, &out, msg, sizeof msg));
	mu_check(out.quantized);
	for (x = 0; x < 256; x++) {
		mu_check(out_px(x, 0) != 0);
	}
	/* Alpha off: the same pixels' alpha is ignored and all 256 fit. */
	set_rgba(4, 0, 4, 1, 2, 0);
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_check(!out.quantized);
	mu_assert_int_eq(256, out.colors);
	mu_assert_int_eq(4, out_px(4, 0));
}

MU_TEST(indexed_transparent_entry_is_swapped_to_0_with_a_warning)
{
	int i;

	make_indexed(4, 2, 16);
	for (i = 0; i < 8; i++) {
		img.pixels[i] = (uint8_t)i;
	}
	img.pal_alpha[5] = 0;
	img.pal_alpha[6] = 100; /* a second transparent entry */
	img.transparent_index = 5;
	img.has_alpha = true;

	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_ALPHA, &out, msg, sizeof msg));
	mu_assert_int_eq(5, out.swapped_from);
	mu_check(strstr(msg, "5") != NULL && strstr(msg, "0") != NULL);
	/* Entries 0 and 5 trade places, and so do their pixels. */
	mu_assert_int_eq(5, out.pal[0][0]);
	mu_assert_int_eq(0, out.pal[5][0]);
	mu_assert_int_eq(255, out.pal[5][1]);
	mu_assert_int_eq(5, out_px(0, 0)); /* was index 0 */
	mu_assert_int_eq(0, out_px(1, 1)); /* was index 5 */
	/* The other transparent entry's pixels go to 0 as well. */
	mu_assert_int_eq(0, out_px(2, 1)); /* was 6 */
	/* Everything else as it was. */
	mu_assert_int_eq(1, out_px(1, 0));
	mu_assert_int_eq(4, out_px(0, 1));
	mu_assert_int_eq(7, out_px(3, 1));
	mu_check(!out.quantized);
	mu_assert_int_eq(16, out.colors);
	check_rgb_table();

	/* Already at 0: nothing swapped, no warning. */
	img.pal_alpha[5] = 255;
	img.pal_alpha[6] = 255;
	img.pal_alpha[0] = 0;
	img.transparent_index = 0;
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_ALPHA, &out, msg, sizeof msg));
	mu_assert_int_eq(-1, out.swapped_from);
	mu_assert_string_eq("", msg);
	for (i = 0; i < 8; i++) {
		mu_assert_int_eq(i, out.pixels[i]);
	}

	/* A transparent entry past the palette's colours still swaps safely. */
	make_indexed(2, 1, 4);
	img.pixels[0] = 200;
	img.pixels[1] = 1;
	img.pal_alpha[200] = 0;
	img.transparent_index = 200;
	img.has_alpha = true;
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_ALPHA, &out, msg, sizeof msg));
	mu_assert_int_eq(200, out.swapped_from);
	mu_assert_int_eq(0, out_px(0, 0));
	mu_assert_int_eq(1, out_px(1, 0));
	mu_check(out.colors >= 201);
}

MU_TEST(dither_is_off_by_default_and_ordered_when_on)
{
	int bx, by, x, y;
	int blocks_mixed_off = 0, blocks_mixed_on = 0;
	double err_off = 0, err_on = 0;
	OpIndexed on;

	/* 64 x 64 blocks of 4 x 4, each one flat colour: 4096 colours. */
	make_rgba(256, 256);
	for (y = 0; y < 256; y++) {
		for (x = 0; x < 256; x++) {
			set_rgba(x, y, (x / 4) * 4, (y / 4) * 4, 128, 255);
		}
	}
	op_indexed_init(&on);
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_DITHER, &on, msg, sizeof msg));
	mu_check(out.quantized && on.quantized);
	/* The palette does not depend on the dither. */
	mu_check(memcmp(out.pal, on.pal, sizeof out.pal) == 0);

	for (by = 0; by < 64; by++) {
		for (bx = 0; bx < 64; bx++) {
			int first_off = out_px(bx * 4, by * 4);
			int first_on = on.pixels[(size_t)by * 4 * 256 + (size_t)bx * 4];
			int mixed_off = 0, mixed_on = 0;
			double m_off[3] = {0, 0, 0}, m_on[3] = {0, 0, 0};
			int c;

			for (y = 0; y < 4; y++) {
				for (x = 0; x < 4; x++) {
					int px = bx * 4 + x, py = by * 4 + y;
					int io = out_px(px, py);
					int in = on.pixels[(size_t)py * 256 + (size_t)px];

					mixed_off |= io != first_off;
					mixed_on |= in != first_on;
					for (c = 0; c < 3; c++) {
						m_off[c] += out.pal[io][c] / 16.0;
						m_on[c] += on.pal[in][c] / 16.0;
					}
				}
			}
			blocks_mixed_off += mixed_off;
			blocks_mixed_on += mixed_on;
			for (c = 0; c < 3; c++) {
				double want = rgba_at(bx * 4, by * 4)[c];

				err_off += m_off[c] > want ? m_off[c] - want : want - m_off[c];
				err_on += m_on[c] > want ? m_on[c] - want : want - m_on[c];
			}
		}
	}
	/* Off: a flat block is one index.  On: many blocks mix indices in the
	 * 4 x 4 pattern, and a block's average comes nearer its colour. */
	mu_assert_int_eq(0, blocks_mixed_off);
	mu_check(blocks_mixed_on > 64 * 64 / 4);
	mu_check(err_on < err_off);

	/* The pattern repeats every 4 pixels: two blocks of the same colour
	 * dither the same way. */
	for (y = 0; y < 4; y++) {
		for (x = 4; x < 8; x++) {
			set_rgba(x, y, 0, 0, 128, 255);
		}
	}
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_DITHER, &on, msg, sizeof msg));
	for (y = 0; y < 4; y++) {
		for (x = 0; x < 4; x++) {
			mu_assert_int_eq(on.pixels[y * 256 + x], on.pixels[y * 256 + x + 4]);
		}
	}
	/* Lossless and indexed images are never dithered. */
	make_rgba(4, 4);
	set_rgba(1, 1, 50, 60, 70, 255);
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_DITHER, &on, msg, sizeof msg));
	mu_check(!on.quantized);
	mu_assert_int_eq(2, on.colors);
	mu_assert_int_eq(1, on.pixels[5]);
	op_indexed_free(&on);
}

MU_TEST(no_palette_slot_is_reserved)
{
	int x;

	/* 256 distinct colours, alpha off: every slot holds one of them. */
	make_rgba(16, 16);
	for (x = 0; x < 256; x++) {
		set_rgba(x % 16, x / 16, x, x ^ 0x55, 255 - x, 255);
	}
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_check(!out.quantized);
	mu_assert_int_eq(256, out.colors);
	for (x = 0; x < 256; x++) {
		mu_assert_int_eq(x, out.pal[x][0]);
		mu_assert_int_eq(x ^ 0x55, out.pal[x][1]);
		mu_assert_int_eq(255 - x, out.pal[x][2]);
	}
	/* A 256-entry indexed palette is kept whole. */
	make_indexed(16, 16, 256);
	for (x = 0; x < 256; x++) {
		img.pixels[x] = (uint8_t)x;
	}
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_assert_int_eq(256, out.colors);
	mu_check(memcmp(out.pal, img.pal, sizeof out.pal) == 0);
	/* A quantized image may use all 256 entries. */
	make_rgba(64, 64);
	for (x = 0; x < 64 * 64; x++) {
		set_rgba(x % 64, x / 64, (x % 64) * 4, (x / 64) * 4, 0, 255);
	}
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_assert_int_eq(256, out.colors);
}

/*----------------------------------------------------------------------------
 * Degenerate and hostile inputs
 *--------------------------------------------------------------------------*/

MU_TEST(quantize_degenerate_inputs)
{
	int x;

	/* 1 x 1, opaque. */
	make_rgba(1, 1);
	set_rgba(0, 0, 1, 2, 3, 255);
	mu_assert_int_eq(Success, op_image_import(&img, 1, 1, OP_IMPORT_DITHER, &out, msg, sizeof msg));
	mu_assert_int_eq(1, out.colors);
	mu_assert_int_eq(0, out.pixels[0]);
	mu_assert_int_eq(0x010203, (int)out.rgb[0]);
	/* 1 x 1 with alpha on: the colour goes to 1. */
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_ALPHA, &out, msg, sizeof msg));
	mu_assert_int_eq(2, out.colors);
	mu_assert_int_eq(1, out.pixels[0]);
	mu_assert_int_eq(0x010203, (int)out.rgb[1]);

	/* Fully transparent with alpha on: every pixel 0, no colours beside it. */
	make_rgba(5, 3);
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_ALPHA | OP_IMPORT_DITHER, &out, msg,
												sizeof msg));
	mu_assert_int_eq(1, out.colors);
	for (x = 0; x < 15; x++) {
		mu_assert_int_eq(0, out.pixels[x]);
	}
	mu_check(!out.quantized);

	/* One colour everywhere. */
	make_rgba(7, 9);
	for (x = 0; x < 63; x++) {
		set_rgba(x % 7, x / 7, 40, 50, 60, 255);
	}
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_assert_int_eq(1, out.colors);
	for (x = 0; x < 63; x++) {
		mu_assert_int_eq(0, out.pixels[x]);
	}

	/* An indexed image with an empty palette. */
	make_indexed(2, 2, 0);
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_ALPHA, &out, msg, sizeof msg));
	mu_assert_int_eq(0, out.colors);
	mu_assert_int_eq(0, out.pixels[3]);

	/* 512 colours that fall in just two 5-6-5 cells. */
	make_rgba(8, 64);
	for (x = 0; x < 512; x++) {
		set_rgba(x % 8, x / 8, x & 7, (x >> 3) & 3, x >> 5, 255);
	}
	mu_assert_int_eq(Success, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_check(out.quantized);
	mu_assert_int_eq(2, out.colors);
	for (x = 0; x < 512; x++) {
		mu_check(out.pixels[x] < out.colors);
	}

	/* No image, or a size beyond the limits: refused, nothing touched. */
	op_image_free(&img);
	mu_assert_int_eq(Err_bad_input, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_check(out.pixels == NULL);
	mu_assert_int_eq(Err_bad_input, op_image_crop(&img, 1, 1));
	img.w = OP_IMAGE_MAX_SIDE;
	img.h = OP_IMAGE_MAX_SIDE;
	img.pixels = (uint8_t*)malloc(4);
	mu_assert_int_eq(Err_too_big, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	mu_assert_int_eq(Err_too_big, op_image_crop(&img, 1, 1));
	img.w = 0x7fffffff;
	img.h = 0x7fffffff;
	mu_assert_int_eq(Err_too_big, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	img.w = -1;
	img.h = 4;
	mu_assert_int_eq(Err_bad_input, op_image_quantize(&img, 0, &out, msg, sizeof msg));
	img.w = img.h = 0;
	/* msg may be NULL. */
	make_indexed(2, 1, 8);
	img.pal_alpha[3] = 0;
	img.transparent_index = 3;
	mu_assert_int_eq(Success, op_image_quantize(&img, OP_IMPORT_ALPHA, &out, NULL, 0));
	mu_assert_int_eq(3, out.swapped_from);
}

MU_TEST_SUITE(quant_suite)
{
	MU_SUITE_CONFIGURE(&quant_setup, &quant_teardown);
	MU_RUN_TEST(plan_sizes_takes_min_width_and_min_height_independently);
	MU_RUN_TEST(crop_keeps_bottom_left_marker_and_drops_top_row_marker);
	MU_RUN_TEST(crop_happens_before_quantize_so_palette_has_only_kept_colours);
	MU_RUN_TEST(truecolour_with_at_most_256_colours_is_lossless);
	MU_RUN_TEST(truecolour_with_more_colours_quantizes_to_256_within_error_bound);
	MU_RUN_TEST(indexed_source_passes_through_index_exact);
	MU_RUN_TEST(alpha_below_128_maps_to_index_0_and_leaves_255_colours);
	MU_RUN_TEST(indexed_transparent_entry_is_swapped_to_0_with_a_warning);
	MU_RUN_TEST(dither_is_off_by_default_and_ordered_when_on);
	MU_RUN_TEST(no_palette_slot_is_reserved);
	MU_RUN_TEST(quantize_degenerate_inputs);
}

/* Runs the suite and reports; the number of failures. */
int test_quant_run(void)
{
	MU_RUN_SUITE(quant_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
