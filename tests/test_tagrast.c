/* test_tagrast.c - the tagged bytemap raster type (src/rastlib/tagrast.c).
 *
 * The footprint test runs every index-writing library entry on a tagged
 * raster whose indices are all BG (a value no write produces) and whose
 * classes are all PIC, under a UI scope.  Afterwards a pixel must be UI
 * class exactly where its index changed.  Calls go through the clipped
 * pj_* entry points where there are any, and many touch the raster edges.
 */

#define _DARWIN_C_SOURCE /* MAP_ANON (tests/ is built on Apple only) */
#include "minunit.h"

#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "rastcall.h"
#include "rastlib.h"
#include "tagrast.h"

#define W 20
#define H 12
#define BG 0xEE
#define TCOLOR 5

static Bytemap tag;    /* the raster under test */
static Bytemap tag2;   /* a second tagged raster */
static Bytemap plain;  /* a plain bytemap */
static Bitmap bits;    /* a raster that is neither */
static Bytemap tag_lg; /* a tagged raster larger than tag */

static Rasthdr spec_of(int w, int h)
{
	Rasthdr spec;

	memset(&spec, 0, sizeof(spec));
	spec.width = (USHORT)w;
	spec.height = (USHORT)h;
	spec.pdepth = 8;
	spec.aspect_dx = 1;
	spec.aspect_dy = 1;
	return spec;
}

static UBYTE* idx(Bytemap* b)
{
	return b->bm.bp[0];
}

static UBYTE* cls(Bytemap* b)
{
	return pj_tagrast_class_plane((Raster*)b);
}

/* A source pattern that never produces BG and never 0, and is TCOLOR at
 * every third pixel. */
static UBYTE pattern(int x, int y)
{
	if ((x + y) % 3 == 0) {
		return TCOLOR;
	}
	return (UBYTE)(((x * 7 + y * 13) % 200) + 10);
}

static void fill_pattern(Bytemap* b)
{
	int x, y;

	for (y = 0; y < b->height; y++) {
		for (x = 0; x < b->width; x++) {
			idx(b)[y * b->bm.bpr + x] = pattern(x, y);
		}
	}
}

static void test_setup(void)
{
	Rasthdr spec = spec_of(W, H);
	Rasthdr lg = spec_of(W + 6, H + 4);
	Rasthdr bspec = spec_of(W, H);
	int y;

	bspec.pdepth = 1; /* a bitmap gets one plane per bit of depth */

	mu_check(pj_open_tagged_bytemap(&spec, &tag) >= Success);
	mu_check(pj_open_tagged_bytemap(&spec, &tag2) >= Success);
	mu_check(pj_open_tagged_bytemap(&lg, &tag_lg) >= Success);
	mu_check(pj_open_bytemap(&spec, &plain) >= Success);
	mu_check(pj_open_bitmap(&bspec, &bits) >= Success);

	memset(idx(&tag), BG, tag.bm.psize);
	memset(cls(&tag), PJ_CLASS_PIC, tag.bm.psize);

	fill_pattern(&tag2);
	memset(cls(&tag2), PJ_CLASS_UI, tag2.bm.psize);
	fill_pattern(&tag_lg);
	memset(cls(&tag_lg), PJ_CLASS_UI, tag_lg.bm.psize);
	fill_pattern(&plain);
	for (y = 0; y < H; y++) {
		memset(bits.bm.bp[0] + y * bits.bm.bpr, y & 1 ? 0xA5 : 0x3C, bits.bm.bpr);
	}
}

static void test_teardown(void)
{
	while (pj_class_current() != PJ_CLASS_PIC) {
		pj_class_pop();
	}
	pj_close_raster(&tag);
	pj_close_raster(&tag2);
	pj_close_raster(&tag_lg);
	pj_close_raster(&plain);
	pj_close_raster(&bits);
}

/*--------------------------------------------------------------*/
/* Footprint table.                                             */
/*--------------------------------------------------------------*/

static UBYTE mask_bits[H][4]; /* 32 bits per row */

static void make_mask(void)
{
	int y, i;

	for (y = 0; y < H; y++) {
		for (i = 0; i < 4; i++) {
			mask_bits[y][i] = (UBYTE)(0x96 ^ (y * 0x11) ^ (i * 0x5A));
		}
	}
}

static void op_put_dot(Raster* r)
{
	pj_put_dot(r, 1, 0, 0);
	pj_put_dot(r, 2, W - 1, H - 1);
	pj_put_dot(r, 3, W, 3);  /* clipped away */
	pj_put_dot(r, 3, -1, 3); /* clipped away */
	pj__put_dot(r, 4, 5, 5);
}

static void op_cput_dot(Raster* r)
{
	CPUT_DOT(r, 1, W - 1, 0);
	CPUT_DOT(r, 1, 0, H);
	CPUT_DOT(r, 1, 3, 4);
}

static void op_put_hseg(Raster* r)
{
	Pixel buf[W];
	int i;

	for (i = 0; i < W; i++) {
		buf[i] = (Pixel)(i + 1);
	}
	pj_put_hseg(r, buf, W - 6, 2, 10);
	pj_put_hseg(r, buf, -4, 7, 9);
}

static void op_put_vseg(Raster* r)
{
	Pixel buf[H];
	int i;

	for (i = 0; i < H; i++) {
		buf[i] = (Pixel)(i + 1);
	}
	pj_put_vseg(r, buf, 3, H - 4, 8);
	pj_put_vseg(r, buf, W - 1, -2, 5);
}

static void op_put_rectpix(Raster* r)
{
	Pixel buf[5 * 4];
	int i;

	for (i = 0; i < 5 * 4; i++) {
		buf[i] = (Pixel)(i + 1);
	}
	_pj_put_rectpix(r, buf, W - 5, H - 4, 5, 4);
}

static void op_set_hline(Raster* r)
{
	pj_set_hline(r, 9, W - 3, 0, 8);
	pj_set_hline(r, 9, -2, H - 1, 5);
}

static void op_set_vline(Raster* r)
{
	pj_set_vline(r, 9, 0, -3, 6);
	pj_set_vline(r, 9, W - 1, H - 2, 6);
}

static void op_set_rect(Raster* r)
{
	pj_set_rect(r, 9, -3, -2, 6, 5);
	pj_set_rect(r, 8, W - 2, H - 3, 9, 9);
}

static void op_set_rast(Raster* r)
{
	pj_set_rast(r, 9);
}

static void op_xor_rect(Raster* r)
{
	pj_xor_rect(r, 0x0F, W - 4, -1, 7, 4);
}

static void op_mask1blit(Raster* r)
{
	pj_mask1blit(&mask_bits[0][0], 4, 1, 0, r, -2, 3, 14, H, 7);
	pj_mask1blit(&mask_bits[0][0], 4, 3, 2, r, W - 8, 0, 12, 4, 8);
}

static void op_mask2blit(Raster* r)
{
	pj_mask2blit(&mask_bits[0][0], 4, 0, 0, r, W - 6, H - 3, 10, 6, 7, 8);
}

static void op_unbrun_rect(Raster* r)
{
	/* Two lines of 6: a run of 4 and 2 literals each. */
	static const BYTE data[] = {0, 4, 9, -2, 7, 8, 0, 4, 10, -2, 11, 12};

	pj_unbrun_rect(r, (void*)data, 1, W - 6, H - 2, 6, 2);
}

static void op_unlccomp_rect(Raster* r)
{
	/* Skip 1 line; 2 lines.  Line 1: skip 1, 2 literals, skip 2, run of 3.
	 * Line 2: skip 0, run of 1. */
	static union {
		SHORT s[16];
		UBYTE b[32];
	} u;

	static const UBYTE ops[] = {2, 1, 2, 3, 4, 2, (UBYTE)-3, 6, 1, 0, (UBYTE)-1, 9};

	u.s[0] = 1;
	u.s[1] = 2;
	memcpy(u.b + 4, ops, sizeof(ops));
	pj_unlccomp_rect(r, u.b, 1, 2, 0, 10, 4);
}

static void op_unss2_rect(Raster* r)
{
	/* 2 lines.  Line 0: last-pixel dot 0x11, then skip 2 and 2 literal
	 * words.  Then skip 1 line.  Line 2: skip 0 and a run of 2 words. */
	static union {
		SHORT s[16];
		UBYTE b[32];
	} u;

	UBYTE* p;

	memset(&u, 0, sizeof(u));
	u.s[0] = 2;
	u.s[1] = (SHORT)0x8011;
	u.s[2] = 1;
	p = u.b + 6;
	*p++ = 2;
	*p++ = 2;
	*p++ = 21;
	*p++ = 22;
	*p++ = 23;
	*p++ = 24;
	u.s[6] = -1; /* skip one line */
	u.s[7] = 1;
	p = u.b + 16;
	*p++ = 0;
	*p++ = (UBYTE)-2;
	*p++ = 7;
	*p++ = 8;
	pj_unss2_rect(r, u.b, 1, 4, 3, 12, 4);
}

static void op_blit_tagged(Raster* r)
{
	pj_blitrect((Raster*)&tag2, 0, 0, r, W - 5, -2, 9, 6);
}

static void op_blit_plain(Raster* r)
{
	pj_blitrect((Raster*)&plain, 2, 1, r, -3, H - 4, 8, 9);
}

static void op_blit_other(Raster* r)
{
	pj_blitrect((Raster*)&bits, 0, 0, r, 4, 4, 7, 5);
}

static void op_blit_self(Raster* r)
{
	pj_set_rect(r, 3, 0, 0, 4, 3);
	pj_blitrect(r, 0, 0, r, W - 4, H - 3, 6, 6);
}

static void op_swap_tagged(Raster* r)
{
	pj_swaprect(r, -2, 3, (Raster*)&tag2, 0, 0, 7, 4);
}

static void op_swap_plain(Raster* r)
{
	pj_swaprect((Raster*)&plain, 1, 1, r, W - 3, H - 3, 6, 6);
}

static void op_swap_other(Raster* r)
{
	pj_swaprect(r, 2, 2, (Raster*)&bits, 0, 0, 9, 3);
}

static void op_tblit_tagged(Raster* r)
{
	pj_tblitrect((Raster*)&tag2, 0, 0, r, W - 7, -1, 10, 6, TCOLOR);
}

static void op_tblit_plain(Raster* r)
{
	pj_tblitrect((Raster*)&plain, 0, 0, r, -2, 4, 9, H, TCOLOR);
}

static void op_tblit_other(Raster* r)
{
	pj_tblitrect((Raster*)&bits, 0, 0, r, 3, 2, 9, 5, 0);
}

static void op_zoom_tagged(Raster* r)
{
	pj_zoomblit((Raster*)&tag2, 1, 1, r, W - 7, H - 5, 7, 5, 2, 3);
}

static void op_zoom_plain(Raster* r)
{
	pj_zoomblit((Raster*)&plain, 0, 0, r, 0, 0, 5, 4, 3, 2);
}

static void op_zoom_other(Raster* r)
{
	pj_zoomblit((Raster*)&bits, 0, 0, r, 2, 6, 8, 6, 2, 2);
}

static void op_xor_rast_tagged(Raster* r)
{
	pj_xor_rast((Raster*)&tag2, r);
}

static void op_xor_rast_plain(Raster* r)
{
	pj_xor_rast((Raster*)&plain, r);
}

static const struct footprint_case {
	const char* name;
	void (*op)(Raster* r);
} footprint_cases[] = {
	{"put_dot", op_put_dot},
	{"cput_dot", op_cput_dot},
	{"put_hseg", op_put_hseg},
	{"put_vseg", op_put_vseg},
	{"put_rectpix", op_put_rectpix},
	{"set_hline", op_set_hline},
	{"set_vline", op_set_vline},
	{"set_rect", op_set_rect},
	{"set_rast", op_set_rast},
	{"xor_rect", op_xor_rect},
	{"mask1blit", op_mask1blit},
	{"mask2blit", op_mask2blit},
	{"unbrun_rect", op_unbrun_rect},
	{"unlccomp_rect", op_unlccomp_rect},
	{"unss2_rect", op_unss2_rect},
	{"blitrect tagged->tagged", op_blit_tagged},
	{"blitrect plain->tagged", op_blit_plain},
	{"blitrect bitmap->tagged", op_blit_other},
	{"blitrect tagged->itself", op_blit_self},
	{"swaprect tagged<->tagged", op_swap_tagged},
	{"swaprect plain<->tagged", op_swap_plain},
	{"swaprect tagged<->bitmap", op_swap_other},
	{"tblitrect tagged->tagged", op_tblit_tagged},
	{"tblitrect plain->tagged", op_tblit_plain},
	{"tblitrect bitmap->tagged", op_tblit_other},
	{"zoomblit tagged->tagged", op_zoom_tagged},
	{"zoomblit plain->tagged", op_zoom_plain},
	{"zoomblit bitmap->tagged", op_zoom_other},
	{"xor_rast tagged->tagged", op_xor_rast_tagged},
	{"xor_rast plain->tagged", op_xor_rast_plain},
};

MU_TEST(tagrast_every_write_entry_tags_exactly_its_footprint)
{
	size_t i;
	int x, y;
	char msg[160];

	make_mask();
	for (i = 0; i < sizeof(footprint_cases) / sizeof(footprint_cases[0]); i++) {
		const struct footprint_case* c = &footprint_cases[i];
		int changed = 0, bad = 0;

		test_teardown();
		test_setup();
		pj_class_push(PJ_CLASS_UI);
		c->op((Raster*)&tag);
		pj_class_pop();

		for (y = 0; y < H; y++) {
			for (x = 0; x < W; x++) {
				int ch = idx(&tag)[y * W + x] != BG;
				int ui = cls(&tag)[y * W + x] == PJ_CLASS_UI;

				changed += ch;
				if (ch != ui && bad++ == 0) {
					snprintf(msg, sizeof(msg), "%s: pixel (%d,%d) index %s but class %s", c->name,
							 x, y, ch ? "written" : "untouched", ui ? "UI" : "PIC");
				}
			}
		}
		if (changed == 0) {
			snprintf(msg, sizeof(msg), "%s: wrote nothing", c->name);
			bad = 1;
		}
		mu_assert(bad == 0, msg);
	}
}

/*--------------------------------------------------------------*/
/* Masked and keyed writes.                                     */
/*--------------------------------------------------------------*/

MU_TEST(tagrast_masked_blits_tag_only_written_pixels)
{
	int x, y;

	make_mask();

	/* mask1blit: only the on bits are UI. */
	pj_class_push(PJ_CLASS_UI);
	pj_mask1blit(&mask_bits[0][0], 4, 0, 0, (Raster*)&tag, 0, 0, W, H, 7);
	pj_class_pop();
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			int on = (mask_bits[y][x >> 3] & (0x80 >> (x & 7))) != 0;

			mu_assert_int_eq(on ? PJ_CLASS_UI : PJ_CLASS_PIC, cls(&tag)[y * W + x]);
			mu_assert_int_eq(on ? 7 : BG, idx(&tag)[y * W + x]);
		}
	}

	/* tblitrect from a tagged source with mixed classes: where the source
	 * is not the key the class comes from the source; elsewhere the
	 * destination keeps its class. */
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			cls(&tag2)[y * W + x] = (UBYTE)((x / 4) & 1);
		}
	}
	memset(cls(&tag), PJ_CLASS_UI, tag.bm.psize);
	pj_class_push(PJ_CLASS_PIC);
	pj_tblitrect((Raster*)&tag2, 0, 0, (Raster*)&tag, 0, 0, W, H, TCOLOR);
	pj_class_pop();
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			int key = pattern(x, y) == TCOLOR;

			mu_assert_int_eq(key ? PJ_CLASS_UI : (x / 4) & 1, cls(&tag)[y * W + x]);
		}
	}
}

/*--------------------------------------------------------------*/
/* Classes travel between tagged rasters.                       */
/*--------------------------------------------------------------*/

/* tag2's classes: UI on the left half, PIC on the right. */
static void split_classes(Bytemap* b)
{
	int x, y;

	for (y = 0; y < b->height; y++) {
		for (x = 0; x < b->width; x++) {
			cls(b)[y * b->bm.bpr + x] = x < b->width / 2 ? PJ_CLASS_UI : PJ_CLASS_PIC;
		}
	}
}

MU_TEST(tagrast_blit_between_tagged_rasters_carries_class)
{
	int x, y;

	split_classes(&tag2);

	/* Under either current class the destination takes the source's. */
	pj_class_push(PJ_CLASS_PIC);
	pj_blitrect((Raster*)&tag2, 0, 0, (Raster*)&tag, 0, 0, W, H);
	pj_class_pop();
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			mu_assert_int_eq(cls(&tag2)[y * W + x], cls(&tag)[y * W + x]);
			mu_assert_int_eq(idx(&tag2)[y * W + x], idx(&tag)[y * W + x]);
		}
	}

	memset(cls(&tag), PJ_CLASS_PIC, tag.bm.psize);
	pj_class_push(PJ_CLASS_UI);
	pj_blitrect((Raster*)&tag2, 0, 0, (Raster*)&tag, 0, 0, W, H);
	pj_class_pop();
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			mu_assert_int_eq(cls(&tag2)[y * W + x], cls(&tag)[y * W + x]);
		}
	}

	/* Offset and clipped. */
	memset(cls(&tag), PJ_CLASS_UI, tag.bm.psize);
	pj_blitrect((Raster*)&tag2, 4, 0, (Raster*)&tag, -2, 3, W, H);
	for (y = 3; y < H; y++) {
		for (x = 0; x < W - 6; x++) {
			mu_assert_int_eq(cls(&tag2)[(y - 3) * W + x + 6], cls(&tag)[y * W + x]);
		}
	}

	/* A zoom carries the class with each fat pixel. */
	memset(cls(&tag), PJ_CLASS_UI, tag.bm.psize);
	pj_zoomblit((Raster*)&tag2, 0, 0, (Raster*)&tag, 0, 0, W, H, 2, 2);
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			mu_assert_int_eq(cls(&tag2)[(y / 2) * W + x / 2], cls(&tag)[y * W + x]);
			mu_assert_int_eq(idx(&tag2)[(y / 2) * W + x / 2], idx(&tag)[y * W + x]);
		}
	}

	/* Rasters of different sizes. */
	split_classes(&tag_lg);
	pj_blitrect((Raster*)&tag_lg, 0, 0, (Raster*)&tag, 0, 0, W, H);
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			mu_assert_int_eq(cls(&tag_lg)[y * tag_lg.bm.bpr + x], cls(&tag)[y * W + x]);
		}
	}

	/* Tagged into plain: the indices arrive, nothing else is touched. */
	pj_blitrect((Raster*)&tag2, 0, 0, (Raster*)&plain, 0, 0, W, H);
	mu_check(memcmp(idx(&plain), idx(&tag2), tag2.bm.psize) == 0);
}

MU_TEST(tagrast_swaprect_swaps_both_planes)
{
	UBYTE i0[W * H], c0[W * H], i2[W * H], c2[W * H];
	int x, y;

	/* tag: indices x+y, classes UI on the top half. */
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			idx(&tag)[y * W + x] = (UBYTE)(x + y);
			cls(&tag)[y * W + x] = y < H / 2 ? PJ_CLASS_UI : PJ_CLASS_PIC;
		}
	}
	split_classes(&tag2);
	memcpy(i0, idx(&tag), sizeof(i0));
	memcpy(c0, cls(&tag), sizeof(c0));
	memcpy(i2, idx(&tag2), sizeof(i2));
	memcpy(c2, cls(&tag2), sizeof(c2));

	pj_class_push(PJ_CLASS_UI);
	pj_swaprect((Raster*)&tag, 0, 0, (Raster*)&tag2, 0, 0, W, H);
	pj_class_pop();
	mu_check(memcmp(idx(&tag), i2, sizeof(i2)) == 0);
	mu_check(memcmp(cls(&tag), c2, sizeof(c2)) == 0);
	mu_check(memcmp(idx(&tag2), i0, sizeof(i0)) == 0);
	mu_check(memcmp(cls(&tag2), c0, sizeof(c0)) == 0);

	/* Swapping back restores both rasters, as blit_behind relies on. */
	pj_swaprect((Raster*)&tag2, 0, 0, (Raster*)&tag, 0, 0, W, H);
	mu_check(memcmp(idx(&tag), i0, sizeof(i0)) == 0);
	mu_check(memcmp(cls(&tag), c0, sizeof(c0)) == 0);
	mu_check(memcmp(idx(&tag2), i2, sizeof(i2)) == 0);
	mu_check(memcmp(cls(&tag2), c2, sizeof(c2)) == 0);

	/* A part, offset, wider than the generic swap's line buffer would
	 * need for a raster this narrow. */
	pj_swaprect((Raster*)&tag, 2, 1, (Raster*)&tag2, 5, 4, 7, 3);
	for (y = 0; y < 3; y++) {
		for (x = 0; x < 7; x++) {
			mu_assert_int_eq(c2[(y + 4) * W + x + 5], cls(&tag)[(y + 1) * W + x + 2]);
			mu_assert_int_eq(c0[(y + 1) * W + x + 2], cls(&tag2)[(y + 4) * W + x + 5]);
		}
	}
}

MU_TEST(tagrast_plain_to_tagged_takes_current_class)
{
	int x, y;

	pj_class_push(PJ_CLASS_UI);
	pj_blitrect((Raster*)&plain, 0, 0, (Raster*)&tag, 0, 0, W, H);
	pj_class_pop();
	mu_check(memcmp(idx(&tag), idx(&plain), plain.bm.psize) == 0);
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			mu_assert_int_eq(PJ_CLASS_UI, cls(&tag)[y * W + x]);
		}
	}

	pj_class_push(PJ_CLASS_PIC);
	pj_blitrect((Raster*)&plain, 0, 0, (Raster*)&tag, 3, 2, 5, 4);
	pj_class_pop();
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			int in = x >= 3 && x < 8 && y >= 2 && y < 6;

			mu_assert_int_eq(in ? PJ_CLASS_PIC : PJ_CLASS_UI, cls(&tag)[y * W + x]);
		}
	}

	/* Through a raster of another type the same holds. */
	memset(cls(&tag), PJ_CLASS_PIC, tag.bm.psize);
	pj_class_push(PJ_CLASS_UI);
	pj_blitrect((Raster*)&bits, 0, 0, (Raster*)&tag, 0, 0, W, H);
	pj_class_pop();
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) {
			mu_assert_int_eq(PJ_CLASS_UI, cls(&tag)[y * W + x]);
		}
	}
}

/*--------------------------------------------------------------*/
/* Current class.                                               */
/*--------------------------------------------------------------*/

MU_TEST(tagrast_class_scope_stack_nests_and_restores)
{
	mu_assert_int_eq(PJ_CLASS_PIC, pj_class_current());
	pj_class_push(PJ_CLASS_UI);
	mu_assert_int_eq(PJ_CLASS_UI, pj_class_current());
	pj_class_push(PJ_CLASS_PIC);
	mu_assert_int_eq(PJ_CLASS_PIC, pj_class_current());
	pj_class_push(PJ_CLASS_UI);
	mu_assert_int_eq(PJ_CLASS_UI, pj_class_current());

	/* A write in the inner scope uses it. */
	pj_put_dot((Raster*)&tag, 1, 0, 0);
	mu_assert_int_eq(PJ_CLASS_UI, cls(&tag)[0]);

	pj_class_pop();
	mu_assert_int_eq(PJ_CLASS_PIC, pj_class_current());
	pj_put_dot((Raster*)&tag, 1, 0, 0);
	mu_assert_int_eq(PJ_CLASS_PIC, cls(&tag)[0]);

	pj_class_pop();
	mu_assert_int_eq(PJ_CLASS_UI, pj_class_current());
	pj_class_pop();
	mu_assert_int_eq(PJ_CLASS_PIC, pj_class_current());

	/* An unmatched pop leaves the default in place. */
	pj_class_pop();
	mu_assert_int_eq(PJ_CLASS_PIC, pj_class_current());
}

MU_TEST(tagrast_default_class_is_pic)
{
	int i;

	mu_assert_int_eq(PJ_CLASS_PIC, pj_class_current());

	/* A new tagged raster is all PIC, and a write outside any scope is PIC. */
	for (i = 0; i < W * H; i++) {
		cls(&tag2)[i] = 0xFF;
	}
	pj_close_raster(&tag2);
	{
		Rasthdr spec = spec_of(W, H);

		mu_check(pj_open_tagged_bytemap(&spec, &tag2) >= Success);
	}
	mu_check(tag2.type == RT_TAGGED_BYTEMAP);
	for (i = 0; i < W * H; i++) {
		mu_assert_int_eq(PJ_CLASS_PIC, cls(&tag2)[i]);
	}

	memset(cls(&tag), PJ_CLASS_UI, tag.bm.psize);
	pj_set_rect((Raster*)&tag, 3, 0, 0, W, H);
	for (i = 0; i < W * H; i++) {
		mu_assert_int_eq(PJ_CLASS_PIC, cls(&tag)[i]);
	}

	/* Rasters that are not tagged have no class plane. */
	mu_check(pj_tagrast_class_plane((Raster*)&plain) == NULL);
	mu_check(pj_tagrast_class_plane((Raster*)&bits) == NULL);
	mu_check(pj_tagrast_class_plane(NULL) == NULL);
}

/* A mask whose last byte is the last readable byte before a guard page:
 * expanding it must not read on (mask1line and mask2line read the byte
 * after a line that ended on a byte boundary, one past the bitmap). */
MU_TEST(mask_blits_read_no_byte_past_the_mask)
{
	enum { MW = 16, MH = 3, MBPR = MW / 8 };
	long page = sysconf(_SC_PAGESIZE);
	UBYTE* region;
	UBYTE* m;
	Raster* targets[2];
	int t, x, y;

	region = mmap(NULL, (size_t)page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
	mu_check(region != MAP_FAILED);
	if (region == MAP_FAILED) {
		return;
	}
	mu_check(mprotect(region + page, (size_t)page, PROT_NONE) == 0);
	m = region + page - MBPR * MH;
	for (y = 0; y < MH; y++) {
		m[y * MBPR] = 0x81;
		m[y * MBPR + 1] = (UBYTE)(0x01 << y);
	}
	targets[0] = (Raster*)&plain;
	targets[1] = (Raster*)&tag;
	for (t = 0; t < 2; t++) {
		pj_set_rect(targets[t], 1, 0, 0, W, H);
		pj_mask1blit(m, MBPR, 0, 0, targets[t], 0, 0, MW, MH, 7);
		for (y = 0; y < MH; y++) {
			for (x = 0; x < MW; x++) {
				int on = (m[y * MBPR + (x >> 3)] & (0x80 >> (x & 7))) != 0;

				mu_assert_int_eq(on ? 7 : 1, pj_get_dot(targets[t], x, y));
			}
		}
		pj_mask2blit(m, MBPR, 0, 0, targets[t], 0, 0, MW, MH, 8, 9);
		for (y = 0; y < MH; y++) {
			for (x = 0; x < MW; x++) {
				int on = (m[y * MBPR + (x >> 3)] & (0x80 >> (x & 7))) != 0;

				mu_assert_int_eq(on ? 8 : 9, pj_get_dot(targets[t], x, y));
			}
		}
	}
	munmap(region, (size_t)page * 2);
}

MU_TEST_SUITE(tagrast_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);

	MU_RUN_TEST(tagrast_every_write_entry_tags_exactly_its_footprint);
	MU_RUN_TEST(tagrast_masked_blits_tag_only_written_pixels);
	MU_RUN_TEST(tagrast_blit_between_tagged_rasters_carries_class);
	MU_RUN_TEST(tagrast_swaprect_swaps_both_planes);
	MU_RUN_TEST(tagrast_plain_to_tagged_takes_current_class);
	MU_RUN_TEST(tagrast_class_scope_stack_nests_and_restores);
	MU_RUN_TEST(tagrast_default_class_is_pic);
	MU_RUN_TEST(mask_blits_read_no_byte_past_the_mask);
}

int main(int argc, char* argv[])
{
	(void)argc;
	(void)argv;

	MU_RUN_SUITE(tagrast_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
