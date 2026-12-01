/* test_paint.c - 3D painting, the module's side (op_paint.c): the index
 * image a stroke paints on and the paint mask of a stroke.
 *
 * Models are built in memory and rendered by the real rasterizer, mostly
 * through a "pixel" projection where model (x, y, 0) lands on pixel (x, y),
 * rows from the top, at w = 1; the glancing tests use a parallel
 * projection of a quad turned by a known angle from the view ray. */
#include "minunit.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "op_model.h"
#include "op_paint.h"
#include "op_raster.h"
#include "op_view.h"
#include "rastcall.h"
#include "smode.h"

int test_paint_run(void);

#define VW 48
#define VH 40
#define FILL 7

static uint32_t px[VW * VH];
static AniModeDirect out;
static OpModel model;
static OpRaster ras;
static OpRasterOpts opts;
static OpView view;
static float mvp[16];

/* The index image's target: an Rcel bytemap of the view's size. */
static Rcel target;
static UBYTE target_pixels[VW * VH];

/* The paint mask: a one-bit Bitmap of the view's size. */
static Bitmap mask;
static UBYTE mask_bits[Bitmap_bpr(VW) * VH];

/*----------------------------------------------------------------------------
 * Models built in memory
 *--------------------------------------------------------------------------*/

#define MAXV 64
static struct {
	OpVec3 pos[MAXV];
	OpUv uv[MAXV];
	OpTri tri[MAXV];
	int np, nu, nt;
} mb;

static void mb_begin(void)
{
	memset(&mb, 0, sizeof(mb));
}

static uint32_t mb_pos(OpVec3 p)
{
	mb.pos[mb.np] = p;
	return (uint32_t)mb.np++;
}

static uint32_t mb_uv(float u, float v)
{
	mb.uv[mb.nu].u = u;
	mb.uv[mb.nu].v = v;
	return (uint32_t)mb.nu++;
}

static void mb_tri(uint32_t a, uint32_t b, uint32_t c, uint32_t ta, uint32_t tb, uint32_t tc,
				   int material)
{
	OpTri* t = &mb.tri[mb.nt++];

	t->v[0] = a;
	t->v[1] = b;
	t->v[2] = c;
	t->t[0] = ta;
	t->t[1] = tb;
	t->t[2] = tc;
	t->material = (uint16_t)material;
	t->island = ta == OP_NO_UV ? OP_NO_ISLAND : 0;
	t->normal = op_v3_normalize(
		op_v3_cross(op_v3_sub(mb.pos[b], mb.pos[a]), op_v3_sub(mb.pos[c], mb.pos[a])));
}

/* A quad a b c d with UVs over 0..1 (or none). */
static void mb_quad(OpVec3 a, OpVec3 b, OpVec3 c, OpVec3 d, int material, bool uvs)
{
	uint32_t pa = mb_pos(a), pb = mb_pos(b), pc = mb_pos(c), pd = mb_pos(d);
	uint32_t ua = OP_NO_UV, ub = OP_NO_UV, uc = OP_NO_UV, ud = OP_NO_UV;

	if (uvs) {
		ua = mb_uv(0, 0);
		ub = mb_uv(1, 0);
		uc = mb_uv(1, 1);
		ud = mb_uv(0, 1);
	}
	mb_tri(pa, pb, pc, ua, ub, uc, material);
	mb_tri(pa, pc, pd, ua, uc, ud, material);
}

/* Pixels x0 .. x1-1, y0 .. y1-1 under the pixel projection, front-facing
 * (counter-clockwise with y up). */
static void quad_px(int x0, int y0, int x1, int y1, int material, bool uvs)
{
	mb_quad(op_v3((float)x0, (float)y1, 0), op_v3((float)x1, (float)y1, 0),
			op_v3((float)x1, (float)y0, 0), op_v3((float)x0, (float)y0, 0), material, uvs);
}

/* The same pixels, wound the other way: a back face. */
static void quad_px_back(int x0, int y0, int x1, int y1, int material)
{
	mb_quad(op_v3((float)x0, (float)y1, 0), op_v3((float)x0, (float)y0, 0),
			op_v3((float)x1, (float)y0, 0), op_v3((float)x1, (float)y1, 0), material, true);
}

static uint8_t tex_index(int tex, int x, int y)
{
	return (uint8_t)(1 + ((x ^ y) & 1) * 128 + (x * 5 + y * 11 + tex * 3) % 100);
}

/* Palettes: texture 0's and texture 1's differ everywhere. */
static uint32_t tex_rgb(int tex, int i)
{
	if (tex == 0) {
		return ((uint32_t)i << 16) | ((uint32_t)(255 - i) << 8) | 0x40u;
	}
	return ((uint32_t)((i * 37) & 255) << 16) | ((uint32_t)((i * 91 + 13) & 255) << 8) |
		   (uint32_t)((i * 53 + 7) & 255);
}

/* Materials 0 and 1 map textures 0 and 1 in Kd (8 x 8); material 2 has no
 * texture (flat Kd (1, 0.5, 0)). */
static void mb_finish(void)
{
	const int tw = 8, th = 8;
	int i, x, y, k;

	op_model_free(&model);
	op_model_init(&model);
	model.pos = (OpVec3*)malloc(sizeof(OpVec3) * MAXV);
	model.uv = (OpUv*)malloc(sizeof(OpUv) * MAXV);
	model.tris = (OpTri*)malloc(sizeof(OpTri) * MAXV);
	memcpy(model.pos, mb.pos, sizeof(mb.pos));
	memcpy(model.uv, mb.uv, sizeof(mb.uv));
	memcpy(model.tris, mb.tri, sizeof(mb.tri));
	model.pos_count = (uint32_t)mb.np;
	model.uv_count = (uint32_t)mb.nu;
	model.tri_count = (uint32_t)mb.nt;
	model.part_count = 1;
	model.parts = (OpPart*)calloc(1, sizeof(OpPart));
	model.material_count = 3;
	model.materials = (OpMaterial*)calloc(3, sizeof(OpMaterial));
	for (i = 0; i < 3; i++) {
		int s;

		for (s = 0; s < OP_SLOT_COUNT; s++) {
			model.materials[i].texture[s] = -1;
		}
		model.materials[i].kd[0] = 1.0f;
		model.materials[i].kd[1] = 0.5f;
		model.materials[i].kd[2] = 0.0f;
		if (i < 2) {
			model.materials[i].texture[OP_SLOT_KD] = (int16_t)i;
		}
	}
	model.texture_count = 2;
	model.textures = (OpTexture*)calloc(2, sizeof(OpTexture));
	model.tex_w = tw;
	model.tex_h = th;
	for (i = 0; i < 2; i++) {
		OpTexture* t = &model.textures[i];

		t->orig_w = (uint16_t)tw;
		t->orig_h = (uint16_t)th;
		t->pixels = (uint8_t*)malloc((size_t)tw * (size_t)th);
		for (y = 0; y < th; y++) {
			for (x = 0; x < tw; x++) {
				t->pixels[y * tw + x] = tex_index(i, x, y);
			}
		}
		for (k = 0; k < 256; k++) {
			t->rgb[k] = tex_rgb(i, k);
			t->pal[k][0] = (uint8_t)(t->rgb[k] >> 16);
			t->pal[k][1] = (uint8_t)(t->rgb[k] >> 8);
			t->pal[k][2] = (uint8_t)t->rgb[k];
		}
	}
}

/* Texture 0 becomes the active frame, as the host reports it: its colour
 * map is texture 0's palette. */
static void activate(int ix)
{
	Cmap cmap;
	int k;

	memset(&cmap, 0, sizeof(cmap));
	cmap.num_colors = 256;
	for (k = 0; k < 256; k++) {
		cmap.ctab[k].r = model.textures[ix].pal[k][0];
		cmap.ctab[k].g = model.textures[ix].pal[k][1];
		cmap.ctab[k].b = model.textures[ix].pal[k][2];
	}
	op_view_frame_changed(&view, &model, ix, &cmap);
}

/*----------------------------------------------------------------------------
 * Projections and the render
 *--------------------------------------------------------------------------*/

static void mat_pixels(void)
{
	memset(mvp, 0, sizeof(mvp));
	mvp[0] = 2.0f / VW;
	mvp[12] = -1.0f;
	mvp[5] = -2.0f / VH;
	mvp[13] = 1.0f;
	mvp[15] = 1.0f;
}

/* Parallel: model (x, y, z) to NDC (x / 16, y / 16), y up. */
static void mat_parallel(void)
{
	memset(mvp, 0, sizeof(mvp));
	mvp[0] = 1.0f / 16.0f;
	mvp[5] = 1.0f / 16.0f;
	mvp[15] = 1.0f;
}

static void render(void)
{
	out.pixels = px;
	out.pitch = VW;
	out.width = VW;
	out.height = VH;
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
}

static uint32_t item_at(int x, int y)
{
	return ras.item[y * VW + x];
}

static int index_at(int x, int y)
{
	return (int)pj_get_dot((Raster*)&target, x, y);
}

static bool masked(int x, int y)
{
	return (mask.bm.bp[0][y * mask.bm.bpr + (x >> 3)] & (0x80 >> (x & 7))) != 0;
}

static void clear_mask(void)
{
	memset(mask_bits, 0, sizeof(mask_bits));
}

/* The texel index pixel (x, y) shows, from its texture. */
static int shown_index(int x, int y)
{
	const OpTri* t = &model.tris[item_at(x, y) - 1];
	int tex = model.materials[t->material].texture[OP_SLOT_KD];
	int tx = ras.texel[(y * VW + x) * 2], ty = ras.texel[(y * VW + x) * 2 + 1];

	return model.textures[tex].pixels[ty * model.tex_w + tx];
}

/* Brute force: the active palette's closest entry to rgb. */
static int closest(uint32_t rgb)
{
	const OpTexture* a = &model.textures[view.active];
	long best = -1;
	int k, bi = 0;

	for (k = 0; k < 256; k++) {
		long dr = (long)a->pal[k][0] - (long)((rgb >> 16) & 255);
		long dg = (long)a->pal[k][1] - (long)((rgb >> 8) & 255);
		long db = (long)a->pal[k][2] - (long)(rgb & 255);
		long d = dr * dr + dg * dg + db * db;

		if (best < 0 || d < best) {
			best = d;
			bi = k;
		}
	}
	return bi;
}

static void paint_setup(void)
{
	Rasthdr spec;

	op_model_init(&model);
	op_raster_init(&ras);
	op_raster_default_opts(&opts);
	op_view_init(&view);
	view.raster = &ras;
	mat_pixels();

	memset(&target, 0, sizeof(target));
	target.width = VW;
	target.height = VH;
	target.pdepth = 8;
	target.aspect_dx = target.aspect_dy = 1;
	pj_build_bytemap((Rasthdr*)&target, (Raster*)&target, target_pixels);

	memset(&spec, 0, sizeof(spec));
	spec.width = VW;
	spec.height = VH;
	spec.pdepth = 1;
	spec.aspect_dx = spec.aspect_dy = 1;
	memset(&mask, 0, sizeof(mask));
	pj_build_bitmap(&spec, (Raster*)&mask, mask_bits);
	clear_mask();
}

static void paint_teardown(void)
{
	op_model_free(&model);
	op_raster_free(&ras);
}

/*----------------------------------------------------------------------------
 * The index image
 *--------------------------------------------------------------------------*/

/* Texture 0 on the left, texture 1 in the middle, flat on the right. */
static void three_quads(void)
{
	mb_begin();
	quad_px(2, 4, 14, 30, 0, true);
	quad_px(18, 4, 30, 30, 1, true);
	quad_px(34, 4, 46, 30, 2, true);
	mb_finish();
	activate(0);
	render();
}

MU_TEST(index_image_equals_shadow_texel_on_active_texture_pixels)
{
	int x, y, n = 0;

	three_quads();
	op_paint_render_index(&view, &model, &target, FILL);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			uint32_t it = item_at(x, y);

			if (it != 0 && model.tris[it - 1].material == 0) {
				mu_assert_int_eq(shown_index(x, y), index_at(x, y));
				n++;
			}
		}
	}
	mu_assert_int_eq(12 * 26, n);
	/* the shadow copy changes: the next index image follows it, with no
	 * new render */
	model.textures[0].pixels[0] ^= 0x55;
	model.textures[0].pixels[9] ^= 0x55;
	op_paint_render_index(&view, &model, &target, FILL);
	for (y = 4; y < 30; y++) {
		for (x = 2; x < 14; x++) {
			mu_assert_int_eq(shown_index(x, y), index_at(x, y));
		}
	}
}

MU_TEST(index_image_agrees_with_direct_through_the_active_palette)
{
	int x, y;

	three_quads();
	op_paint_render_index(&view, &model, &target, FILL);
	for (y = 4; y < 30; y++) {
		for (x = 2; x < 14; x++) {
			mu_check(model.textures[0].rgb[index_at(x, y)] == px[y * VW + x]);
		}
	}
}

MU_TEST(index_image_uses_closest_index_on_other_palette_pixels)
{
	const OpTexture* t1;
	int x, y, i;

	three_quads();
	t1 = &model.textures[1];
	/* to_active[] was rebuilt by frame_changed: texture 1's entries are
	 * the active palette's closest, texture 0's the identity */
	for (i = 0; i < 256; i++) {
		mu_assert_int_eq(closest(t1->rgb[i]), t1->to_active[i]);
		mu_assert_int_eq(i, model.textures[0].to_active[i]);
	}
	op_paint_render_index(&view, &model, &target, FILL);
	for (y = 4; y < 30; y++) {
		for (x = 18; x < 30; x++) {
			mu_assert_int_eq(closest(t1->rgb[shown_index(x, y)]), index_at(x, y));
		}
		for (x = 34; x < 46; x++) {
			mu_assert_int_eq(closest(0xFF8000u), index_at(x, y));
		}
	}
	/* a palette edit on the active frame rebuilds it */
	model.textures[0].pal[5][0] = model.textures[0].pal[5][1] = model.textures[0].pal[5][2] = 0;
	model.textures[1].pal[200][0] = model.textures[1].pal[200][1] =
		model.textures[1].pal[200][2] = 0;
	model.textures[1].rgb[200] = 0;
	activate(0);
	mu_assert_int_eq(5, model.textures[1].to_active[200]);
	/* the other frame active: texture 0 maps into texture 1's palette */
	activate(1);
	for (i = 0; i < 256; i++) {
		mu_assert_int_eq(i, model.textures[1].to_active[i]);
		mu_assert_int_eq(closest(model.textures[0].rgb[i]), model.textures[0].to_active[i]);
	}
}

MU_TEST(index_image_extends_edge_indices_four_pixels_then_fill)
{
	int x, y;

	mb_begin();
	quad_px(10, 10, 30, 30, 0, true);
	mb_finish();
	activate(0);
	render();
	op_paint_render_index(&view, &model, &target, FILL);
	mu_assert_int_eq(shown_index(29, 20), index_at(29, 20));
	mu_assert_int_eq(shown_index(29, 29), index_at(29, 29));
	/* along a row, out of the right edge (x = 29): 4 pixels, then fill */
	for (x = 30; x <= 33; x++) {
		mu_assert_int_eq(index_at(29, 20), index_at(x, 20));
	}
	mu_assert_int_eq(FILL, index_at(34, 20));
	/* and out of the left, top and bottom edges */
	mu_assert_int_eq(index_at(10, 15), index_at(6, 15));
	mu_assert_int_eq(FILL, index_at(5, 15));
	mu_assert_int_eq(index_at(17, 10), index_at(17, 6));
	mu_assert_int_eq(FILL, index_at(17, 5));
	mu_assert_int_eq(index_at(17, 29), index_at(17, 33));
	mu_assert_int_eq(FILL, index_at(17, 34));
	/* off a corner the distance is Euclidean: (31, 31) is 2.8 from
	 * (29, 29), (32, 32) 4.2 */
	mu_assert_int_eq(index_at(29, 29), index_at(31, 31));
	mu_assert_int_eq(index_at(29, 29), index_at(32, 31));
	mu_assert_int_eq(FILL, index_at(32, 32));
	/* every background pixel against a brute-force search: the nearest
	 * model pixel within 4, in the documented order on a tie */
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			int best = 17, bx = -1, by = -1, dy, dx;

			if (item_at(x, y) != 0) {
				continue;
			}
			{
				static const int order[9] = {0, -1, 1, -2, 2, -3, 3, -4, 4};
				int i, j;

				for (i = 0; i < 9; i++) {
					dy = order[i];
					for (j = 0; j < 9; j++) {
						int d;

						dx = order[j];
						d = dx * dx + dy * dy;
						if (y + dy < 0 || y + dy >= VH || x + dx < 0 || x + dx >= VW ||
							item_at(x + dx, y + dy) == 0) {
							continue;
						}
						/* the row's nearest (left first) is what counts */
						if (d < best) {
							best = d;
							bx = x + dx;
							by = y + dy;
						}
						break;
					}
				}
			}
			if (bx < 0) {
				mu_assert_int_eq(FILL, index_at(x, y));
			} else {
				mu_assert_int_eq(index_at(bx, by), index_at(x, y));
			}
		}
	}
	/* far background, and a view with no render, is fill */
	for (y = 0; y < 5; y++) {
		for (x = 0; x < VW; x++) {
			mu_assert_int_eq(FILL, index_at(x, y));
		}
	}
	view.raster = NULL;
	op_paint_render_index(&view, &model, &target, 3);
	mu_assert_int_eq(3, index_at(20, 20));
	view.raster = &ras;
	/* no active texture: no indices to give */
	view.active = -1;
	op_paint_render_index(&view, &model, &target, 3);
	mu_assert_int_eq(3, index_at(20, 20));
}

/*----------------------------------------------------------------------------
 * The paint mask
 *--------------------------------------------------------------------------*/

MU_TEST(mask_protects_background_no_uv_and_other_texture_pixels)
{
	int x, y;

	mb_begin();
	quad_px(2, 4, 12, 30, 0, true);   /* active texture */
	quad_px(14, 4, 24, 30, 1, true);  /* another texture */
	quad_px(26, 4, 36, 30, 0, false); /* no UVs */
	quad_px(38, 4, 46, 30, 2, true);  /* flat: no texture */
	mb_finish();
	activate(0);
	render();
	mu_check(op_paint_stroke_begin(&view, &model, 5, 10, &mask));
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			bool on_active = x >= 2 && x < 12 && y >= 4 && y < 30;

			mu_check(masked(x, y) == !on_active);
		}
	}
}

MU_TEST(mask_protects_backfaces_unless_paint_backfaces)
{
	mu_check(op_view_get_option(&view, OBJ_OPT_PAINT_BACKFACES) == 0.0);
	mb_begin();
	quad_px(2, 4, 20, 30, 0, true);
	quad_px_back(24, 4, 44, 30, 0);
	mb_finish();
	activate(0);
	/* culled, the back face is not drawn: background */
	render();
	mu_assert_int_eq(0, (int)item_at(30, 10));
	opts.flags |= OP_RASTER_BACKFACES;
	render();
	mu_check(item_at(30, 10) != 0);
	mu_check(op_paint_stroke_begin(&view, &model, 5, 10, &mask));
	mu_check(!masked(5, 10) && masked(30, 10) && masked(43, 29));
	/* a pen-down on it is refused */
	clear_mask();
	mu_check(!op_paint_stroke_begin(&view, &model, 30, 10, &mask));
	/* Paint Backfaces on */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_PAINT_BACKFACES, 1.0));
	mu_check(op_view_get_option(&view, OBJ_OPT_PAINT_BACKFACES) == 1.0);
	clear_mask();
	mu_check(op_paint_stroke_begin(&view, &model, 30, 10, &mask));
	mu_check(!masked(5, 10) && !masked(30, 10) && !masked(43, 29) && masked(22, 10));
}

/* A quad facing the parallel view turned by deg about x: the angle between
 * its normal and the view ray is deg everywhere on it. */
static void turned_quad(double deg)
{
	double c = cos(deg * 3.14159265358979323846 / 180.0);
	double s = sin(deg * 3.14159265358979323846 / 180.0);
	float a = 12.0f, b = 60.0f;

	mb_begin();
	mb_quad(op_v3(-a, (float)(-b * c), (float)(-b * s)), op_v3(a, (float)(-b * c), (float)(-b * s)),
			op_v3(a, (float)(b * c), (float)(b * s)), op_v3(-a, (float)(b * c), (float)(b * s)), 0,
			true);
	mb_finish();
	activate(0);
	mat_parallel();
	render();
	mu_check(item_at(VW / 2, VH / 2) != 0);
	clear_mask();
}

MU_TEST(mask_glancing_cutoff_at_80_degrees_and_off_at_90)
{
	mu_check(op_view_get_option(&view, OBJ_OPT_GLANCING_CUTOFF) == 80.0);
	turned_quad(60.0);
	mu_check(op_paint_stroke_begin(&view, &model, VW / 2, VH / 2, &mask));
	mu_check(!masked(VW / 2, VH / 2));
	turned_quad(79.0);
	mu_check(op_paint_stroke_begin(&view, &model, VW / 2, VH / 2, &mask));
	mu_check(!masked(VW / 2, VH / 2) && !masked(VW / 2 - 8, VH / 2 + 1));
	turned_quad(81.0);
	mu_check(!op_paint_stroke_begin(&view, &model, VW / 2, VH / 2, &mask));
	mu_check(masked(VW / 2, VH / 2) && masked(VW / 2 - 8, VH / 2 + 1));
	turned_quad(85.0);
	mu_check(!op_paint_stroke_begin(&view, &model, VW / 2, VH / 2, &mask));
	/* 90 turns the test off */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_GLANCING_CUTOFF, 90.0));
	clear_mask();
	mu_check(op_paint_stroke_begin(&view, &model, VW / 2, VH / 2, &mask));
	mu_check(!masked(VW / 2, VH / 2));
	turned_quad(89.5);
	mu_check(op_paint_stroke_begin(&view, &model, VW / 2, VH / 2, &mask));
	/* a lower cutoff */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_GLANCING_CUTOFF, 50.0));
	turned_quad(55.0);
	mu_check(!op_paint_stroke_begin(&view, &model, VW / 2, VH / 2, &mask));
	turned_quad(45.0);
	mu_check(op_paint_stroke_begin(&view, &model, VW / 2, VH / 2, &mask));
	/* outside 0 .. 90 is refused and changes nothing */
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_GLANCING_CUTOFF, 91.0));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_GLANCING_CUTOFF, -1.0));
	mu_check(op_view_get_option(&view, OBJ_OPT_GLANCING_CUTOFF) == 50.0);
}

MU_TEST(stroke_begin_returns_false_on_a_protected_pixel)
{
	mb_begin();
	quad_px(2, 4, 20, 30, 0, true);
	quad_px(24, 4, 44, 30, 1, true);
	mb_finish();
	activate(0);
	render();
	/* background, another texture, outside the view */
	mu_check(!op_paint_stroke_begin(&view, &model, 1, 1, &mask));
	mu_check(!view.hit.valid);
	clear_mask();
	mu_check(!op_paint_stroke_begin(&view, &model, 30, 10, &mask));
	clear_mask();
	mu_check(!op_paint_stroke_begin(&view, &model, -1, 10, &mask));
	clear_mask();
	mu_check(!op_paint_stroke_begin(&view, &model, 5, VH, &mask));
	/* no mask, no render, no active texture */
	mu_check(!op_paint_stroke_begin(&view, &model, 5, 10, NULL));
	view.raster = NULL;
	mu_check(!op_paint_stroke_begin(&view, &model, 5, 10, &mask));
	view.raster = &ras;
	view.active = -1;
	mu_check(!op_paint_stroke_begin(&view, &model, 5, 10, &mask));
	view.active = 0;
	/* paintable: the first touch is remembered */
	clear_mask();
	mu_check(op_paint_stroke_begin(&view, &model, 5, 10, &mask));
	mu_check(view.hit.valid && view.hit.x == 5 && view.hit.y == 10);
	mu_assert_int_eq((int)item_at(5, 10) - 1, (int)view.hit.tri);
	mu_check(fabs(view.hit.point[0] - 5.5) < 1e-4 && fabs(view.hit.point[1] - 10.5) < 1e-4 &&
			 fabs(view.hit.point[2]) < 1e-4);
	mu_check(fabs(view.hit.normal[2]) > 0.9999);
	/* a refused pen-down forgets it */
	clear_mask();
	mu_check(!op_paint_stroke_begin(&view, &model, 30, 10, &mask));
	mu_check(!view.hit.valid);
}

MU_TEST_SUITE(paint_suite)
{
	MU_SUITE_CONFIGURE(&paint_setup, &paint_teardown);
	MU_RUN_TEST(index_image_equals_shadow_texel_on_active_texture_pixels);
	MU_RUN_TEST(index_image_agrees_with_direct_through_the_active_palette);
	MU_RUN_TEST(index_image_uses_closest_index_on_other_palette_pixels);
	MU_RUN_TEST(index_image_extends_edge_indices_four_pixels_then_fill);
	MU_RUN_TEST(mask_protects_background_no_uv_and_other_texture_pixels);
	MU_RUN_TEST(mask_protects_backfaces_unless_paint_backfaces);
	MU_RUN_TEST(mask_glancing_cutoff_at_80_degrees_and_off_at_90);
	MU_RUN_TEST(stroke_begin_returns_false_on_a_protected_pixel);
}

int test_paint_run(void)
{
	MU_RUN_SUITE(paint_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
