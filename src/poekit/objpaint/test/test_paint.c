/* test_paint.c - 3D painting, the module's side (op_paint.c): the index
 * image a stroke paints on, the paint mask of a stroke and the bake of a
 * stroke into the texture.
 *
 * Models are built in memory and rendered by the real rasterizer, mostly
 * through a "pixel" projection where model (x, y, 0) lands on pixel (x, y),
 * rows from the top, at w = 1; the glancing tests use a parallel
 * projection of a quad turned by a known angle from the view ray, and the
 * bake tests a perspective one of a quad tilted by an angle with exact
 * sine and cosine. */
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

/* Materials 0 and 1 map textures 0 and 1 in Kd (tw x th); material 2 has
 * no texture (flat Kd (1, 0.5, 0)). */
static void mb_finish_tex(int tw, int th)
{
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

static void mb_finish(void)
{
	mb_finish_tex(8, 8);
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
	op_view_free(&view);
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

/* The colour pick answers what the index image holds on every model
 * pixel, and none on the background. */
MU_TEST(pick_index_is_the_index_image_on_the_model_and_none_off_it)
{
	int x, y, n = 0;

	three_quads();
	op_paint_render_index(&view, &model, &target, FILL);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			int want = item_at(x, y) != 0 ? index_at(x, y) : -1;

			mu_assert_int_eq(want, op_paint_pick_index(&view, &model, x, y));
			n += want >= 0;
		}
	}
	mu_assert_int_eq(3 * 12 * 26, n);
	mu_assert_int_eq(-1, op_paint_pick_index(&view, &model, -1, 5));
	mu_assert_int_eq(-1, op_paint_pick_index(&view, &model, VW, 5));
}

/* Texel-size brush: pixels per texel from the footprint, only with the
 * option on and only on the active texture. */
MU_TEST(pixels_per_texel_is_the_footprint_scale_on_the_active_texture)
{
	/* a 12 x 26 quad, 8 x 8 texels; the planes are set up in float */
	double want = sqrt((12.0 / 8.0) * (26.0 / 8.0));

	three_quads();
	mu_check(op_paint_pixels_per_texel(&view, &model, 8, 10) == 0.0); /* off */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_TEXEL_BRUSH, 1.0));
	mu_check(fabs(op_paint_pixels_per_texel(&view, &model, 8, 10) - want) < 1e-6);
	mu_check(fabs(op_paint_pixels_per_texel(&view, &model, 3, 28) - want) < 1e-6);
	mu_check(op_paint_pixels_per_texel(&view, &model, 24, 10) == 0.0); /* texture 1 */
	mu_check(op_paint_pixels_per_texel(&view, &model, 40, 10) == 0.0); /* flat */
	mu_check(op_paint_pixels_per_texel(&view, &model, 0, 0) == 0.0);   /* background */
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

/*----------------------------------------------------------------------------
 * The bake
 *--------------------------------------------------------------------------*/

#define TMAX 64
#define PAINT_A 250 /* indices no fixture texture holds (tex_index < 230) */
#define PAINT_B 251

static Rcel frame; /* the active texture's frame: the real pencel */
static UBYTE frame_pixels[TMAX * TMAX];
static Bitmap umask; /* the user's texture-space mask */
static UBYTE umask_bits[Bitmap_bpr(TMAX) * TMAX];
static Rcel before, after;
static UBYTE before_pixels[VW * VH], after_pixels[VW * VH];
static uint8_t tex_was[TMAX * TMAX]; /* texture 0 at the stroke's start */

static void bytemap(Rcel* r, UBYTE* pixels, int w, int h)
{
	memset(r, 0, sizeof(*r));
	r->width = (USHORT)w;
	r->height = (USHORT)h;
	r->pdepth = 8;
	r->aspect_dx = r->aspect_dy = 1;
	pj_build_bytemap((Rasthdr*)r, (Raster*)r, pixels);
}

/* A quad a b c d with UVs u0 .. u1, v0 .. v1 (a at u0 v0, c at u1 v1). */
static void mb_quad_uv(OpVec3 a, OpVec3 b, OpVec3 c, OpVec3 d, float u0, float v0, float u1,
					   float v1, int material)
{
	uint32_t pa = mb_pos(a), pb = mb_pos(b), pc = mb_pos(c), pd = mb_pos(d);
	uint32_t ua = mb_uv(u0, v0), ub = mb_uv(u1, v0), uc = mb_uv(u1, v1), ud = mb_uv(u0, v1);

	mb_tri(pa, pb, pc, ua, ub, uc, material);
	mb_tri(pa, pc, pd, ua, uc, ud, material);
}

/* Under the pixel projection: x0 .. x1, y0 .. y1 (fractions allowed),
 * front-facing, v0 at the bottom row. */
static void quad_pxf(float x0, float y0, float x1, float y1, float u0, float v0, float u1,
					 float v1, int material)
{
	mb_quad_uv(op_v3(x0, y1, 0), op_v3(x1, y1, 0), op_v3(x1, y0, 0), op_v3(x0, y0, 0), u0, v0, u1,
			   v1, material);
}

/* Perspective: clip x, y = model x, y over 16, z 0, w = 1 + z / 32. */
static void mat_perspective(void)
{
	memset(mvp, 0, sizeof(mvp));
	mvp[0] = 1.0f / 16.0f;
	mvp[5] = 1.0f / 16.0f;
	mvp[11] = 1.0f / 32.0f;
	mvp[15] = 1.0f;
}

/* Under mat_perspective: model x cx - hw .. cx + hw by 2 hh, tilted back
 * about x by the angle whose cosine is 0.8 and sine 0.6 (3-4-5: no libm),
 * the bottom edge nearest. */
static void quad_tilted(float cx, float hw, float hh, float u0, float v0, float u1, float v1,
						int material)
{
	float y = hh * 0.8f, z = hh * 0.6f;

	mb_quad_uv(op_v3(cx - hw, -y, -z), op_v3(cx + hw, -y, -z), op_v3(cx + hw, y, z),
			   op_v3(cx - hw, y, z), u0, v0, u1, v1, material);
}

/* Where model point p lands on the view, in pixels (rows from the top). */
static void project(OpVec3 p, double* sx, double* sy)
{
	double c[4];
	int r;

	for (r = 0; r < 4; r++) {
		c[r] = (double)mvp[r] * p.x + (double)mvp[4 + r] * p.y + (double)mvp[8 + r] * p.z +
			   (double)mvp[12 + r];
	}
	*sx = (c[0] / c[3] + 1.0) * 0.5 * VW;
	*sy = (1.0 - c[1] / c[3]) * 0.5 * VH;
}

/* Where the centre of texel (tx, ty) of quad q (its first triangle is
 * tris[2 q], built by mb_quad_uv) lands on the view. */
static void texel_on_view(int q, int tx, int ty, double* sx, double* sy)
{
	const OpTri* t = &model.tris[2 * q];
	OpVec3 a = model.pos[t->v[0]], b = model.pos[t->v[1]], c = model.pos[t->v[2]];
	OpUv ua = model.uv[t->t[0]], uc = model.uv[t->t[2]];
	double u = ((double)tx + 0.5) / model.tex_w, v = 1.0 - ((double)ty + 0.5) / model.tex_h;
	double s = (u - ua.u) / ((double)uc.u - ua.u), r = (v - ua.v) / ((double)uc.v - ua.v);
	OpVec3 p;

	/* a b c d is a rectangle: d = a + (c - b) */
	p.x = (float)(a.x + s * ((double)b.x - a.x) + r * ((double)c.x - b.x));
	p.y = (float)(a.y + s * ((double)b.y - a.y) + r * ((double)c.y - b.y));
	p.z = (float)(a.z + s * ((double)b.z - a.z) + r * ((double)c.z - b.z));
	project(p, sx, sy);
}

static void restore_texture(void)
{
	int tw = model.tex_w, th = model.tex_h, x, y;

	memcpy(model.textures[0].pixels, tex_was, (size_t)tw * (size_t)th);
	for (y = 0; y < th; y++) {
		for (x = 0; x < tw; x++) {
			pj_put_dot((Raster*)&frame, tex_was[y * tw + x], x, y);
		}
	}
}

/* The model built with tw x th textures, its islands labelled and mapped,
 * texture 0 the frame, rendered, and the frame loaded from its shadow
 * copy; the user's mask clear. */
static void bake_model(int tw, int th)
{
	Rasthdr spec;

	mb_finish_tex(tw, th);
	mu_assert_int_eq(Success, op_model_label_islands(&model));
	mu_assert_int_eq(Success, op_model_build_island_map(&model, tw, th));
	activate(0);
	render();
	bytemap(&frame, frame_pixels, tw, th);
	memcpy(tex_was, model.textures[0].pixels, (size_t)tw * (size_t)th);
	restore_texture();
	memset(&spec, 0, sizeof(spec));
	spec.width = (USHORT)tw;
	spec.height = (USHORT)th;
	spec.pdepth = 1;
	spec.aspect_dx = spec.aspect_dy = 1;
	memset(&umask, 0, sizeof(umask));
	pj_build_bitmap(&spec, (Raster*)&umask, umask_bits);
	memset(umask_bits, 0, sizeof(umask_bits));
}

/* A pen-down at (x, y): the paint mask, and before and after both the
 * index image. */
static void begin(int x, int y)
{
	clear_mask();
	mu_check(op_paint_stroke_begin(&view, &model, x, y, &mask));
	bytemap(&before, before_pixels, VW, VH);
	bytemap(&after, after_pixels, VW, VH);
	op_paint_render_index(&view, &model, &before, FILL);
	memcpy(after_pixels, before_pixels, sizeof(after_pixels));
}

/* The pixel shows the model and the stroke may paint it. */
static bool open_px(int x, int y)
{
	return x >= 0 && y >= 0 && x < VW && y < VH && item_at(x, y) != 0 && !masked(x, y);
}

static void paint(int x, int y, int ix)
{
	pj_put_dot((Raster*)&after, (Pixel)ix, x, y);
}

static int painted(int x, int y)
{
	return (int)pj_get_dot((Raster*)&after, x, y);
}

/* Paint every open pixel of quad q (its triangles 2 q, 2 q + 1). */
static int paint_quad(int q, int ix)
{
	int x, y, n = 0;

	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			uint32_t it = item_at(x, y);

			if (open_px(x, y) && (it - 1) / 2 == (uint32_t)q) {
				paint(x, y, ix);
				n++;
			}
		}
	}
	return n;
}

static int bake_with(unsigned flags, Bitmap* um)
{
	Rectangle r;

	r.x = 0;
	r.y = 0;
	r.width = VW;
	r.height = VH;
	return op_paint_stroke_bake(&view, &model, &before, &after, &r, &frame, um, flags);
}

static int bake(void)
{
	return bake_with(0, NULL);
}

static int tex_at(int x, int y)
{
	return model.textures[0].pixels[y * model.tex_w + x];
}

static bool texel_changed(int x, int y)
{
	return tex_at(x, y) != tex_was[y * model.tex_w + x];
}

/* The texel pixel (x, y) sampled in the last render. */
static void sampled(int x, int y, int* tx, int* ty)
{
	*tx = ras.texel[(y * VW + x) * 2];
	*ty = ras.texel[(y * VW + x) * 2 + 1];
}

/* The texel painted pixel (x, y) of quad 0 shows holds ix, or its centre
 * lands on a pixel of the face the stroke did not paint, which has the
 * say over it (texel centres decide; a pixel shows the texel it samples
 * only where nothing else decides). */
static bool shows_or_centre_unpainted(int x, int y, int ix)
{
	int tx, ty, cx, cy;
	double X, Y;

	sampled(x, y, &tx, &ty);
	if (model.textures[0].pixels[ty * model.tex_w + tx] == ix) {
		return true;
	}
	texel_on_view(0, tx, ty, &X, &Y);
	cx = (int)floor(X);
	cy = (int)floor(Y);
	return cx >= 0 && cy >= 0 && cx < VW && cy < VH && item_at(cx, cy) != 0 &&
		   (int)pj_get_dot((Raster*)&after, cx, cy) != ix;
}

static int changed_count(void)
{
	int x, y, n = 0;

	for (y = 0; y < model.tex_h; y++) {
		for (x = 0; x < model.tex_w; x++) {
			n += texel_changed(x, y);
		}
	}
	return n;
}

/* Painting all of a face that maps the whole texture writes every texel,
 * magnified, minified and in between, under the pixel projection and a
 * perspective one; and every texel a painted pixel sampled. */
MU_TEST(bake_painting_every_pixel_of_a_face_writes_every_texel_of_it)
{
	static const struct {
		bool persp;
		float x0, y0, x1, y1; /* pixels, or for persp: hw, hh */
		int tw;
	} cases[] = {
		{false, 8, 4, 40, 36, 8},   /* 4 pixels a texel */
		{false, 8, 8, 24, 24, 64},  /* 4 texels a pixel */
		{false, 10, 10, 30, 30, 32}, /* 1.6 texels a pixel */
		{false, 4.25f, 3.5f, 43.75f, 37.125f, 16},
		{true, 10, 14, 0, 0, 8},
		{true, 10, 14, 0, 0, 16},
		{true, 10, 14, 0, 0, 64},
	};
	size_t c;
	int pad;

	for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
		for (pad = 0; pad <= 1; pad++) {
			int x, y, tw = cases[c].tw, n;

			mb_begin();
			if (cases[c].persp) {
				mat_perspective();
				quad_tilted(0, cases[c].x0, cases[c].y0, 0, 0, 1, 1, 0);
			} else {
				mat_pixels();
				quad_pxf(cases[c].x0, cases[c].y0, cases[c].x1, cases[c].y1, 0, 0, 1, 1, 0);
			}
			bake_model(tw, tw);
			mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_SEAM_PADDING, pad));
			if (cases[c].persp) {
				begin(VW / 2, VH / 2);
			} else {
				begin((int)(cases[c].x0 + cases[c].x1) / 2, (int)(cases[c].y0 + cases[c].y1) / 2);
			}
			n = paint_quad(0, PAINT_A);
			mu_check(n > 100);
			mu_check(bake() > 0);
			/* every texel a painted pixel sampled */
			for (y = 0; y < VH; y++) {
				for (x = 0; x < VW; x++) {
					int tx, ty;

					if (painted(x, y) == PAINT_A) {
						sampled(x, y, &tx, &ty);
						mu_assert_int_eq(PAINT_A, tex_at(tx, ty));
					}
				}
			}
			/* every texel whose centre a painted pixel covers */
			for (y = 0; y < tw; y++) {
				for (x = 0; x < tw; x++) {
					double sx, sy;
					int px, py;

					texel_on_view(0, x, y, &sx, &sy);
					px = (int)floor(sx);
					py = (int)floor(sy);
					if (sx - px > 0.05 && sx - px < 0.95 && sy - py > 0.05 && sy - py < 0.95 &&
						open_px(px, py)) {
						mu_assert_int_eq(PAINT_A, tex_at(x, y));
					}
				}
			}
			/* and so, where the face is no smaller than the texture or
			 * lies on whole pixels, all of it */
			if (cases[c].persp ? tw <= 16 : cases[c].x0 == floor(cases[c].x0)) {
				mu_assert_int_eq(tw * tw, changed_count());
			}
		}
	}
}

/* Texel-space distance from (x, y) to the rectangle x0 .. x1, y0 .. y1. */
static double rect_dist(double x, double y, double x0, double y0, double x1, double y1)
{
	double dx = x < x0 ? x0 - x : (x > x1 ? x - x1 : 0.0);
	double dy = y < y0 ? y0 - y : (y > y1 ? y - y1 : 0.0);

	return sqrt(dx * dx + dy * dy);
}

/* A texel holding ix was written by quad q (UVs u0 .. u1, v0 .. v1): it is
 * q's island's in the map, or no triangle's and within pad of q's UVs. */
static bool in_island_or_padding(int x, int y, int q, const float uv[4], int pad)
{
	int at = op_model_island_at(&model, x, y);
	int own = model.tris[2 * q].island + 1;
	double x0 = uv[0] * model.tex_w, x1 = uv[2] * model.tex_w;
	double y0 = (1.0 - uv[3]) * model.tex_h, y1 = (1.0 - uv[1]) * model.tex_h;

	if (at == own) {
		return true;
	}
	return at == 0 && rect_dist(x + 0.5, y + 0.5, x0, y0, x1, y1) <= (double)pad + 1e-9;
}

/* Two faces side by side on the view (a 3D seam) whose UV islands lie
 * apart in one texture, 2.5 texels between them: whatever pixels of them
 * are painted, every texel written lies in the painter's island or, if no
 * triangle covers it, within the padding of its UVs. */
MU_TEST(bake_writes_nothing_outside_the_island_plus_padding)
{
	static const float ua[4] = {2.5f / 32, 3.25f / 32, 13.25f / 32, 28.5f / 32};
	static const float ub[4] = {15.75f / 32, 3.25f / 32, 29.5f / 32, 28.5f / 32};
	static const int sizes[2] = {32, 64};
	int si, pad, pattern;
	uint32_t seed = 12345u;

	for (si = 0; si < 2; si++) {
		for (pad = 0; pad <= OP_SEAM_PADDING_MAX; pad++) {
			for (pattern = 0; pattern < 3; pattern++) {
				int x, y, tw = sizes[si], seen_pad = 0;

				mb_begin();
				mat_perspective();
				quad_tilted(-5, 5, 14, ua[0], ua[1], ua[2], ua[3], 0);
				quad_tilted(5, 5, 14, ub[0], ub[1], ub[2], ub[3], 0);
				bake_model(tw, tw);
				mu_check(model.tris[0].island != model.tris[2].island);
				mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_SEAM_PADDING, pad));
				begin(VW / 2 - 4, VH / 2);
				/* 0: all of A; 1: all of both; 2: about a third of each */
				for (y = 0; y < VH; y++) {
					for (x = 0; x < VW; x++) {
						uint32_t it = item_at(x, y);

						if (!open_px(x, y)) {
							continue;
						}
						seed = seed * 1103515245u + 12345u;
						if (pattern == 2 && (seed >> 16) % 3 != 0) {
							continue;
						}
						if (it <= 2) {
							paint(x, y, PAINT_A);
						} else if (pattern != 0) {
							paint(x, y, PAINT_B);
						}
					}
				}
				mu_check(bake() > 0);
				for (y = 0; y < tw; y++) {
					for (x = 0; x < tw; x++) {
						int ix = tex_at(x, y);

						if (ix == PAINT_A) {
							mu_check(in_island_or_padding(x, y, 0, ua, pad));
						} else if (ix == PAINT_B) {
							mu_check(in_island_or_padding(x, y, 1, ub, pad));
						} else {
							mu_assert_int_eq(tex_was[y * tw + x], ix);
						}
						seen_pad += ix == PAINT_A && op_model_island_at(&model, x, y) == 0;
					}
				}
				/* the padding is used where the footprints reach past the
				 * UVs: when minified */
				if (pad > 0 && pattern == 0 && tw == 64) {
					mu_check(seen_pad > 0);
				}
				if (pad == 0) {
					mu_assert_int_eq(0, seen_pad);
				}
			}
		}
	}
}

/* Texels holding PAINT_A are 8-connected, and hold the texel under each
 * painted pixel unless that texel's centre is on an unpainted pixel. */
static void check_connected_line(int npx)
{
	static uint8_t seen[TMAX * TMAX];
	static int stack[TMAX * TMAX * 2];
	int tw = model.tex_w, th = model.tex_h, x, y, sp = 0, reached = 0, total = changed_count();
	int sx = -1, sy = -1;

	mu_check(npx > 0 && total > 0);
	memset(seen, 0, sizeof(seen));
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			int tx, ty;

			if (painted(x, y) == PAINT_A && open_px(x, y)) {
				sampled(x, y, &tx, &ty);
				mu_check(shows_or_centre_unpainted(x, y, PAINT_A));
				if (tex_at(tx, ty) == PAINT_A) {
					sx = tx;
					sy = ty;
				}
			}
		}
	}
	stack[sp++] = sx;
	stack[sp++] = sy;
	seen[sy * tw + sx] = 1;
	while (sp > 0) {
		int cy = stack[--sp], cx = stack[--sp], dx, dy;

		reached++;
		for (dy = -1; dy <= 1; dy++) {
			for (dx = -1; dx <= 1; dx++) {
				int nx = cx + dx, ny = cy + dy;

				if (nx < 0 || ny < 0 || nx >= tw || ny >= th || seen[ny * tw + nx] ||
					tex_at(nx, ny) != PAINT_A) {
					continue;
				}
				seen[ny * tw + nx] = 1;
				stack[sp++] = nx;
				stack[sp++] = ny;
			}
		}
	}
	mu_assert_int_eq(total, reached);
}

/* A one-pixel line across a magnified face, at several slopes, on a
 * perspective view and a flat one: a connected line of texels. */
MU_TEST(bake_magnified_one_pixel_line_is_a_connected_texel_line)
{
	static const int lines[][4] = {
		{4, 20, 44, 20}, {24, 2, 24, 38}, {6, 4, 40, 36}, {4, 30, 44, 16}, {10, 34, 30, 3},
	};
	int persp, l;

	for (persp = 0; persp < 2; persp++) {
		for (l = 0; l < (int)(sizeof(lines) / sizeof(lines[0])); l++) {
			int x0 = lines[l][0], y0 = lines[l][1], x1 = lines[l][2], y1 = lines[l][3];
			int steps = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0), i, n = 0;

			mb_begin();
			if (persp) {
				mat_perspective();
				quad_tilted(0, 10, 14, 0, 0, 1, 1, 0);
			} else {
				mat_pixels();
				quad_pxf(4.25f, 2.25f, 43.75f, 37.5f, 0, 0, 1, 1, 0);
			}
			bake_model(8, 8);
			begin(VW / 2, VH / 2);
			for (i = 0; i <= steps; i++) {
				int x = x0 + (int)floor((double)(x1 - x0) * i / steps + 0.5);
				int y = y0 + (int)floor((double)(y1 - y0) * i / steps + 0.5);

				if (open_px(x, y)) {
					paint(x, y, PAINT_A);
					n++;
				}
			}
			bake();
			check_connected_line(n);
		}
	}
}

/* One pixel of a minified face writes the texels under it: exactly the 4
 * x 4 its square covers on whole pixels; under perspective, every texel
 * whose centre lands well inside the pixel, and none but the one it sampled
 * whose centre lands further outside it than half a texel (the texels its
 * midlines cross overlap it, their centres outside by up to that). */
MU_TEST(bake_minified_pixel_writes_all_texels_under_it)
{
	static const int pxs[][2] = {{8, 8}, {23, 23}, {15, 16}, {16, 15}, {12, 19}, {20, 10}, {8, 23}};
	static const int ppx[][2] = {{24, 20}, {16, 12}, {30, 33}, {24, 37}, {14, 30}};
	int i, x, y;

	mb_begin();
	mat_pixels();
	quad_pxf(8, 8, 24, 24, 0, 0, 1, 1, 0);
	bake_model(64, 64);
	for (i = 0; i < (int)(sizeof(pxs) / sizeof(pxs[0])); i++) {
		int px = pxs[i][0], py = pxs[i][1];

		restore_texture();
		begin(px, py);
		paint(px, py, PAINT_A);
		mu_assert_int_eq(16, bake());
		for (y = 0; y < 64; y++) {
			for (x = 0; x < 64; x++) {
				bool under = x / 4 == px - 8 && y / 4 == py - 8;

				mu_check(texel_changed(x, y) == under);
			}
		}
	}

	mb_begin();
	mat_perspective();
	quad_tilted(0, 10, 14, 0, 0, 1, 1, 0);
	bake_model(64, 64);
	for (i = 0; i < (int)(sizeof(ppx) / sizeof(ppx[0])); i++) {
		int px = ppx[i][0], py = ppx[i][1], tx, ty, n = 0;

		mu_check(item_at(px, py) != 0);
		restore_texture();
		begin(px, py);
		paint(px, py, PAINT_A);
		mu_check(bake() > 1);
		sampled(px, py, &tx, &ty);
		for (y = 0; y < 64; y++) {
			for (x = 0; x < 64; x++) {
				double sx, sy;

				double nx, ny, half;

				texel_on_view(0, x, y, &sx, &sy);
				/* half the texel's size on the view, from its neighbours */
				texel_on_view(0, x + 1, y + 1, &nx, &ny);
				half = 0.5 * fmax(fabs(nx - sx), fabs(ny - sy)) + 0.1;
				if (sx > px + 0.1 && sx < px + 0.9 && sy > py + 0.1 && sy < py + 0.9) {
					mu_check(texel_changed(x, y));
					n++;
				} else if (sx < px - half || sx > px + 1 + half || sy < py - half ||
						   sy > py + 1 + half) {
					mu_check(!texel_changed(x, y) || (x == tx && y == ty));
				}
			}
		}
		mu_check(n >= 1);
	}
}

/* A pixel the stroke's paint mask protects is not baked, though after
 * differs there: a back face of the same texture, the background, and a
 * mask bit the module set itself. */
MU_TEST(bake_skips_pixels_whose_mask_bit_is_set)
{
	int x, y;

	mb_begin();
	mat_pixels();
	quad_pxf(2, 4, 20, 30, 0, 0, 0.5f, 1, 0);
	/* the back face maps u 0.625 .. 1 of the same texture */
	mb_quad_uv(op_v3(24, 30, 0), op_v3(24, 4, 0), op_v3(44, 4, 0), op_v3(44, 30, 0), 0.625f, 0,
			   1, 1, 0);
	opts.flags |= OP_RASTER_BACKFACES;
	bake_model(8, 8);
	mu_check(item_at(30, 10) != 0);
	begin(5, 10);
	mu_check(masked(30, 10) && masked(1, 1) && !masked(5, 10));
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			paint(x, y, PAINT_A);
		}
	}
	mu_check(bake() > 0);
	for (y = 0; y < 8; y++) {
		for (x = 0; x < 8; x++) {
			mu_check(texel_changed(x, y) == (x < 4));
		}
	}
	/* the bake reads the mask stroke_begin kept, not the render: a bit
	 * set there protects an open pixel */
	restore_texture();
	begin(5, 10);
	mu_check(view.stroke_mask != NULL && view.stroke_mask_w == VW);
	view.stroke_mask[10 * VW + 5] = 1;
	paint(5, 10, PAINT_A);
	mu_assert_int_eq(0, bake());
	mu_assert_int_eq(0, changed_count());
	paint(6, 10, PAINT_A);
	mu_check(bake() > 0);
	/* a refused pen-down leaves no stroke to bake */
	restore_texture();
	clear_mask();
	mu_check(!op_paint_stroke_begin(&view, &model, 30, 10, &mask));
	mu_assert_int_eq(0, bake());
	mu_assert_int_eq(0, changed_count());
}

/* Island A takes texels 4 .. 27 across (6 pixels at 4 texels a pixel,
 * its right edge 0.4375 pixel short of the next pixel boundary, so its
 * last pixel's footprint reaches 1.75 texels past its UVs); island B
 * starts at texel b0. */
static void seam_faces(int b0)
{
	mb_begin();
	mat_pixels();
	quad_pxf(10.5625f, 8, 16.5625f, 32, 4.0f / 64, 8.0f / 64, 28.0f / 64, 56.0f / 64, 0);
	quad_pxf(16.5625f, 8, 22.5625f, 32, (float)b0 / 64, 8.0f / 64, (float)(b0 + 24) / 64,
			 56.0f / 64, 0);
	bake_model(64, 64);
	mu_check(model.tris[0].island != model.tris[2].island);
}

MU_TEST(bake_seam_padding_never_enters_another_island)
{
	int pad, x, y;

	/* the option: 1 texel by default, whole numbers 0 .. 4 */
	mu_check(op_view_get_option(&view, OBJ_OPT_SEAM_PADDING) == 1.0);
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_SEAM_PADDING, 5.0));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_SEAM_PADDING, -1.0));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_SEAM_PADDING, 1.5));
	mu_check(op_view_get_option(&view, OBJ_OPT_SEAM_PADDING) == 1.0);

	/* two empty texel columns (28, 29) between the islands: padding p
	 * writes those whose centre is within p of A's edge */
	for (pad = 0; pad <= 2; pad++) {
		seam_faces(30);
		mu_assert_int_eq(0, op_model_island_at(&model, 28, 20));
		mu_assert_int_eq(0, op_model_island_at(&model, 29, 20));
		mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_SEAM_PADDING, pad));
		begin(12, 20);
		paint_quad(0, PAINT_A);
		mu_check(bake() > 0);
		for (y = 12; y < 52; y++) {
			mu_assert_int_eq(PAINT_A, tex_at(27, y));
			mu_check(texel_changed(28, y) == (pad >= 1));
			mu_check(texel_changed(29, y) == (pad >= 2));
			mu_check(!texel_changed(30, y));
		}
	}
	/* one empty column; B's first is inside A's last footprint and within
	 * the largest padding of A's edge, and stays B's */
	seam_faces(29);
	mu_check(op_model_island_at(&model, 29, 20) == model.tris[2].island + 1);
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_SEAM_PADDING, OP_SEAM_PADDING_MAX));
	begin(12, 20);
	paint_quad(0, PAINT_A);
	mu_check(bake() > 0);
	for (y = 0; y < 64; y++) {
		for (x = 0; x < 64; x++) {
			if (op_model_island_at(&model, x, y) == model.tris[2].island + 1) {
				mu_check(!texel_changed(x, y));
			}
		}
	}
	for (y = 12; y < 52; y++) {
		mu_check(texel_changed(28, y));
	}
	/* painting B too writes B's own */
	restore_texture();
	begin(12, 20);
	paint_quad(0, PAINT_A);
	paint_quad(1, PAINT_B);
	mu_check(bake() > 0);
	/* B's first two columns lie under A's last pixel on the view.  A's
	 * paint never enters them; B's first pixel's midline reaches its own
	 * column 30, not 29 */
	for (y = 12; y < 52; y++) {
		mu_assert_int_eq(PAINT_A, tex_at(28, y));
		mu_check(!texel_changed(29, y));
		mu_check(!texel_changed(30, y) || tex_at(30, y) == PAINT_B);
		mu_assert_int_eq(PAINT_B, tex_at(31, y));
	}
}

static bool umask_bit(int x, int y)
{
	return (umask_bits[y * umask.bm.bpr + (x >> 3)] & (0x80 >> (x & 7))) != 0;
}

static void set_umask_bit(int x, int y)
{
	umask_bits[y * umask.bm.bpr + (x >> 3)] |= (UBYTE)(0x80 >> (x & 7));
}

MU_TEST(bake_honours_user_texture_mask_and_create_mask)
{
	int x, y;

	mb_begin();
	mat_pixels();
	quad_pxf(8, 4, 40, 36, 0, 0, 1, 1, 0);
	bake_model(8, 8);
	/* Use Mask: the bits set are kept */
	for (y = 0; y < 8; y++) {
		set_umask_bit(y, y);
		set_umask_bit(7 - y, 2);
	}
	begin(20, 20);
	paint_quad(0, PAINT_A);
	mu_assert_int_eq(64 - 15, bake_with(SMODE_BAKE_USE_MASK, &umask));
	for (y = 0; y < 8; y++) {
		for (x = 0; x < 8; x++) {
			mu_check(texel_changed(x, y) == !(x == y || y == 2));
		}
	}
	/* Create Mask: every texel written sets its bit */
	restore_texture();
	memset(umask_bits, 0, sizeof(umask_bits));
	begin(20, 20);
	paint(20, 20, PAINT_A); /* texel (3, 4) */
	paint(9, 5, PAINT_A);   /* texel (0, 0) */
	mu_assert_int_eq(2, bake_with(SMODE_BAKE_MAKE_MASK, &umask));
	for (y = 0; y < 8; y++) {
		for (x = 0; x < 8; x++) {
			bool w = (x == 3 && y == 4) || (x == 0 && y == 0);

			mu_check(texel_changed(x, y) == w);
			mu_check(umask_bit(x, y) == w);
		}
	}
	/* both: a protected texel stays and gets no new bit; the others are
	 * written and marked */
	restore_texture();
	memset(umask_bits, 0, sizeof(umask_bits));
	set_umask_bit(3, 4);
	begin(20, 20);
	paint(20, 20, PAINT_A);
	paint(36, 32, PAINT_A); /* texel (7, 7) */
	mu_assert_int_eq(1, bake_with(SMODE_BAKE_USE_MASK | SMODE_BAKE_MAKE_MASK, &umask));
	mu_check(!texel_changed(3, 4) && texel_changed(7, 7));
	mu_check(umask_bit(3, 4) && umask_bit(7, 7) && !umask_bit(0, 0));
	/* no mask given, or no flags: the mask plays no part */
	restore_texture();
	begin(20, 20);
	paint(20, 20, PAINT_A);
	mu_assert_int_eq(1, bake_with(SMODE_BAKE_USE_MASK, NULL));
	restore_texture();
	begin(20, 20);
	paint(20, 20, PAINT_A);
	mu_assert_int_eq(1, bake_with(0, &umask));
}

/* Paint a band across the face and a column down it, bake, render again:
 * every painted pixel now shows the painted index, but where the texel it
 * shows has its centre on a pixel left unpainted (the stroke's edge). */
static void check_repaint_shows(void)
{
	int x, y, n = 0;

	begin(VW / 2, VH / 2);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			if (open_px(x, y) && ((y >= 14 && y < 18) || (x >= 22 && x < 25))) {
				paint(x, y, PAINT_A);
				n++;
			}
		}
	}
	mu_check(n > 0);
	mu_check(bake() > 0);
	render();
	op_paint_render_index(&view, &model, &target, FILL);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			if (painted(x, y) == PAINT_A && index_at(x, y) != PAINT_A) {
				mu_check(shows_or_centre_unpainted(x, y, PAINT_A));
			}
		}
	}
}

/* Paint a fixed scatter of pixels of a minified face; the texels it
 * writes, as a bitmap of the texture. */
static void scatter_bake(uint8_t* written)
{
	int x, y;

	begin(16, 16);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			if (open_px(x, y) && (x * 7 + y * 3) % 5 == 0) {
				paint(x, y, PAINT_A);
			}
		}
	}
	mu_check(bake() > 0);
	for (y = 0; y < model.tex_h; y++) {
		for (x = 0; x < model.tex_w; x++) {
			written[y * model.tex_w + x] = (uint8_t)texel_changed(x, y);
		}
	}
}

MU_TEST(bake_wraps_uvs_outside_0_1)
{
	static const float uvs[][4] = {
		{0.75f, 0, 1.75f, 1},          /* across the right edge */
		{-1.25f, -0.5f, -0.25f, 0.5f}, /* negative, across the top and bottom */
		{0, 0, 2, 2},                  /* twice over */
		{-0.5f, 0.25f, 0.5f, 3.25f},
	};
	/* whole textures away from 0 .. 1 */
	static const float shifts[][2] = {{1, -2}, {-3, 5}, {7, 1}};
	static uint8_t base[TMAX * TMAX], moved[TMAX * TMAX];
	int i, persp, x, y;

	/* magnified: every painted pixel shows its new index after the
	 * re-render */
	for (persp = 0; persp < 2; persp++) {
		for (i = 0; i < (int)(sizeof(uvs) / sizeof(uvs[0])); i++) {
			mb_begin();
			if (persp) {
				mat_perspective();
				quad_tilted(0, 10, 14, uvs[i][0], uvs[i][1], uvs[i][2], uvs[i][3], 0);
			} else {
				mat_pixels();
				quad_pxf(8, 4, 40, 36, uvs[i][0], uvs[i][1], uvs[i][2], uvs[i][3], 0);
			}
			bake_model(8, 8);
			check_repaint_shows();
		}
	}
	/* minified, so the footprints decide: the same texels, wherever the
	 * UVs lie */
	for (persp = 0; persp < 2; persp++) {
		for (i = -1; i < (int)(sizeof(shifts) / sizeof(shifts[0])); i++) {
			float su = i < 0 ? 0.0f : shifts[i][0], sv = i < 0 ? 0.0f : shifts[i][1];

			mb_begin();
			if (persp) {
				mat_perspective();
				quad_tilted(0, 10, 14, su, sv, su + 1, sv + 1, 0);
			} else {
				mat_pixels();
				quad_pxf(8, 8, 24, 24, su, sv, su + 1, sv + 1, 0);
			}
			bake_model(64, 64);
			scatter_bake(i < 0 ? base : moved);
			if (i >= 0) {
				mu_check(memcmp(base, moved, 64 * 64) == 0);
			}
		}
	}
	/* painting across the texture's edge writes both sides of it: rows
	 * 12 .. 15 are texel row 2 (v is flipped: rows 4 .. 36 are v 1 .. 0),
	 * and the band crosses u = 1 at x = 16 */
	mb_begin();
	mat_pixels();
	quad_pxf(8, 4, 40, 36, 0.75f, 0, 1.75f, 1, 0);
	bake_model(8, 8);
	begin(20, 13);
	for (y = 12; y < 16; y++) {
		for (x = 8; x < 40; x++) {
			paint(x, y, PAINT_A);
		}
	}
	mu_assert_int_eq(8, bake());
	for (y = 0; y < 8; y++) {
		for (x = 0; x < 8; x++) {
			mu_check(texel_changed(x, y) == (y == 2));
		}
	}
}

MU_TEST(bake_updates_pencel_and_shadow_copy_identically)
{
	int x, y, pass;

	for (pass = 0; pass < 2; pass++) {
		int n;

		mb_begin();
		if (pass == 0) {
			mat_pixels();
			quad_pxf(5.5f, 3.25f, 41, 33.75f, -0.25f, 0, 0.75f, 1, 0);
		} else {
			mat_perspective();
			quad_tilted(0, 10, 14, 0, 0, 1, 1, 0);
		}
		bake_model(32, 32);
		begin(VW / 2, VH / 2);
		for (y = 10; y < 24; y++) {
			for (x = 10; x < 30; x++) {
				if (open_px(x, y)) {
					paint(x, y, (x + y) % 2 ? PAINT_A : PAINT_B);
				}
			}
		}
		n = bake();
		mu_check(n > 0);
		mu_check(n >= changed_count());
		for (y = 0; y < 32; y++) {
			for (x = 0; x < 32; x++) {
				mu_assert_int_eq(tex_at(x, y), (int)pj_get_dot((Raster*)&frame, x, y));
			}
		}
		/* one index: one change per texel written */
		restore_texture();
		begin(VW / 2, VH / 2);
		paint_quad(0, PAINT_A);
		n = bake();
		mu_assert_int_eq(changed_count(), n);
		for (y = 0; y < 32; y++) {
			for (x = 0; x < 32; x++) {
				mu_assert_int_eq(tex_at(x, y), (int)pj_get_dot((Raster*)&frame, x, y));
			}
		}
	}
}

MU_TEST(bake_unchanged_pixels_write_nothing_and_return_zero)
{
	Rectangle r;
	Rcel small;
	static UBYTE small_pixels[4 * 4];
	int x, y;

	mb_begin();
	mat_pixels();
	quad_pxf(8, 4, 40, 36, 0, 0, 1, 1, 0);
	bake_model(8, 8);
	/* after is before */
	begin(20, 20);
	mu_assert_int_eq(0, bake());
	/* painted with the index already there */
	for (y = 4; y < 36; y++) {
		for (x = 8; x < 40; x++) {
			paint(x, y, (int)pj_get_dot((Raster*)&before, x, y));
		}
	}
	mu_assert_int_eq(0, bake());
	/* changes only on the background */
	paint(2, 2, PAINT_A);
	paint(45, 38, PAINT_A);
	mu_assert_int_eq(0, bake());
	/* a change outside rect, or an empty rect */
	paint(20, 20, PAINT_A);
	r.x = 0;
	r.y = 0;
	r.width = 20;
	r.height = VH;
	mu_assert_int_eq(0, op_paint_stroke_bake(&view, &model, &before, &after, &r, &frame, NULL, 0));
	r.x = 20;
	r.y = 20;
	r.width = 0;
	r.height = 1;
	mu_assert_int_eq(0, op_paint_stroke_bake(&view, &model, &before, &after, &r, &frame, NULL, 0));
	/* a texture of another size, or none */
	bytemap(&small, small_pixels, 4, 4);
	r.width = 1;
	mu_assert_int_eq(0, op_paint_stroke_bake(&view, &model, &before, &after, &r, &small, NULL, 0));
	mu_assert_int_eq(0, op_paint_stroke_bake(&view, &model, &before, &after, &r, NULL, NULL, 0));
	mu_assert_int_eq(0, changed_count());
	/* the one rect that holds it bakes it */
	mu_assert_int_eq(1, op_paint_stroke_bake(&view, &model, &before, &after, &r, &frame, NULL, 0));
	mu_assert_int_eq(1, changed_count());
}

/*----------------------------------------------------------------------------
 * Limit modes
 *--------------------------------------------------------------------------*/

/* The position p, shared with an earlier one at the same place. */
static uint32_t mb_pos_shared(OpVec3 p)
{
	int i;

	for (i = 0; i < mb.np; i++) {
		if (mb.pos[i].x == p.x && mb.pos[i].y == p.y && mb.pos[i].z == p.z) {
			return (uint32_t)i;
		}
	}
	return mb_pos(p);
}

/* A quad a b c d over UVs 0..1 whose corners are shared with earlier
 * quads at the same places, so the two meet across an edge. */
static void mb_quad_shared(OpVec3 a, OpVec3 b, OpVec3 c, OpVec3 d, int material)
{
	uint32_t pa = mb_pos_shared(a), pb = mb_pos_shared(b), pc = mb_pos_shared(c),
			 pd = mb_pos_shared(d);
	uint32_t ua = mb_uv(0, 0), ub = mb_uv(1, 0), uc = mb_uv(1, 1), ud = mb_uv(0, 1);

	mb_tri(pa, pb, pc, ua, ub, uc, material);
	mb_tri(pa, pc, pd, ua, uc, ud, material);
}

/* Under the pixel projection, pixels x0 .. x1-1, y0 .. y1-1 at depth z
 * (model z; the projection ignores it), front-facing. */
static void quad_pxz(int x0, int y0, int x1, int y1, float z, bool shared)
{
	OpVec3 a = op_v3((float)x0, (float)y1, z), b = op_v3((float)x1, (float)y1, z);
	OpVec3 c = op_v3((float)x1, (float)y0, z), d = op_v3((float)x0, (float)y0, z);

	if (shared) {
		mb_quad_shared(a, b, c, d, 0);
	} else {
		mb_quad(a, b, c, d, 0, true);
	}
}

/* The last quad built: its part and UV island. */
static void mb_quad_is(int part, int island)
{
	mb.tri[mb.nt - 1].part = mb.tri[mb.nt - 2].part = (uint16_t)part;
	mb.tri[mb.nt - 1].island = mb.tri[mb.nt - 2].island = (uint16_t)island;
}

/* The model's box from its positions, and parts enough for its
 * triangles. */
static void model_bounds_and_parts(int parts)
{
	uint32_t i;

	model.bmin = model.bmax = model.pos[0];
	for (i = 1; i < model.pos_count; i++) {
		OpVec3 p = model.pos[i];

		model.bmin =
			op_v3(fminf(model.bmin.x, p.x), fminf(model.bmin.y, p.y), fminf(model.bmin.z, p.z));
		model.bmax =
			op_v3(fmaxf(model.bmax.x, p.x), fmaxf(model.bmax.y, p.y), fmaxf(model.bmax.z, p.z));
	}
	free(model.parts);
	model.parts = (OpPart*)calloc((size_t)parts, sizeof(OpPart));
	model.part_count = (uint16_t)parts;
}

/* The count of open pixels. */
static int open_count(void)
{
	int x, y, n = 0;

	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			n += !masked(x, y);
		}
	}
	return n;
}

/* The pixel is open iff it shows one of quads (their triangles 2 q and
 * 2 q + 1) in the bit set quads. */
static bool open_on_quads(unsigned quads)
{
	int x, y;

	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			uint32_t it = item_at(x, y);
			bool want = it != 0 && (quads & (1u << ((it - 1) / 2))) != 0;

			if (masked(x, y) == want) {
				return false;
			}
		}
	}
	return true;
}

static bool begin_at(int x, int y)
{
	clear_mask();
	return op_paint_stroke_begin(&view, &model, x, y, &mask);
}

/* Quads in a row, apart: every test of n-07-02 applies, nothing else. */
MU_TEST(limit_off_leaves_the_mask_as_n_07_02_built_it)
{
	int x, y;

	mu_check(op_view_get_option(&view, OBJ_OPT_LIMIT_MODE) == (double)OP_LIMIT_OFF);
	mb_begin();
	quad_pxz(2, 4, 10, 30, 0.0f, false);
	mb_quad_is(0, 0);
	quad_pxz(12, 4, 22, 30, -20.0f, false); /* another part, island, depth */
	mb_quad_is(1, 1);
	quad_px(24, 4, 34, 30, 1, true); /* another texture */
	quad_px_back(36, 4, 46, 30, 0);  /* a back face */
	mb_finish();
	model_bounds_and_parts(2);
	activate(0);
	opts.flags |= OP_RASTER_BACKFACES;
	render();
	/* Off, with connected forced on too: the flood only follows a limit */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 1.0));
	mu_check(begin_at(5, 10));
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			bool open = y >= 4 && y < 30 && ((x >= 2 && x < 10) || (x >= 12 && x < 22));

			mu_check(masked(x, y) == !open);
			mu_check(view.stroke_mask[y * VW + x] == (uint8_t)!open);
		}
	}
	mu_check(view.hit.valid && view.hit.tri == item_at(5, 10) - 1);
}

/* Q0 part 0 material 0 island 0 (pen-down), Q1 another part, Q2 another
 * material (of the same texture), Q3 another island. */
MU_TEST(limit_part_material_and_island_protect_everything_else)
{
	mb_begin();
	quad_px(2, 4, 10, 30, 0, true);
	mb_quad_is(0, 0);
	quad_px(12, 4, 22, 30, 0, true);
	mb_quad_is(1, 0);
	quad_px(24, 4, 34, 30, 2, true);
	mb_quad_is(0, 0);
	quad_px(36, 4, 46, 30, 0, true);
	mb_quad_is(0, 1);
	mb_finish();
	model_bounds_and_parts(2);
	model.materials[2].texture[OP_SLOT_KD] = 0;
	activate(0);
	render();
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(15u));

	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_PART));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u | 4u | 8u));
	/* from the other part, only it */
	mu_check(begin_at(15, 10));
	mu_check(open_on_quads(2u));

	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_MATERIAL));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u | 2u | 8u));
	mu_check(begin_at(30, 10));
	mu_check(open_on_quads(4u));

	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_ISLAND));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u | 2u | 4u));
	mu_check(begin_at(40, 10));
	mu_check(open_on_quads(8u));
	/* none of them floods unless asked: connected is on for cone and plane */
	mu_check(op_view_get_option(&view, OBJ_OPT_LIMIT_CONNECTED) == -1.0);
}

/* A cube of side 2 about the origin with shared corners, a quad per face
 * (outward, counter-clockwise), turned by Ry (cos 4/5, sin 3/5) then Rx
 * (cos 12/13, sin 5/13) and seen in parallel, 10 pixels a unit.  The faces
 * -x, +y and +z face the view, at 56, 67 and 42 degrees from the ray. */
static const double cube_r[3][3] = {
	{4.0 / 5.0, 0.0, 3.0 / 5.0},
	{(5.0 / 13.0) * (3.0 / 5.0), 12.0 / 13.0, -(5.0 / 13.0) * (4.0 / 5.0)},
	{-(12.0 / 13.0) * (3.0 / 5.0), 5.0 / 13.0, (12.0 / 13.0) * (4.0 / 5.0)},
};

static OpVec3 corner_at(OpVec3 c, OpVec3 u, OpVec3 v, int su, int sv)
{
	return op_v3(c.x + (float)su * u.x + (float)sv * v.x, c.y + (float)su * u.y + (float)sv * v.y,
				 c.z + (float)su * u.z + (float)sv * v.z);
}

/* The unit vector along axis (0 x, 1 y, 2 z) times f. */
static OpVec3 along(int axis, float f)
{
	return op_v3(axis == 0 ? f : 0.0f, axis == 1 ? f : 0.0f, axis == 2 ? f : 0.0f);
}

static void cube_face(int axis, int sign)
{
	/* u x v = the outward normal */
	OpVec3 c = along(axis, (float)sign);
	OpVec3 u = along(sign > 0 ? (axis + 1) % 3 : (axis + 2) % 3, 1.0f);
	OpVec3 v = along(sign > 0 ? (axis + 2) % 3 : (axis + 1) % 3, 1.0f);

	mb_quad_shared(corner_at(c, u, v, -1, -1), corner_at(c, u, v, 1, -1), corner_at(c, u, v, 1, 1),
				   corner_at(c, u, v, -1, 1), 0);
}

/* Faces in the order +x -x +y -y +z -z: quad q is face q. */
static void cube_scene(void)
{
	int k;

	mb_begin();
	for (k = 0; k < 6; k++) {
		cube_face(k / 2, k % 2 == 0 ? 1 : -1);
	}
	mb_finish();
	model_bounds_and_parts(1);
	activate(0);
	memset(mvp, 0, sizeof(mvp));
	for (k = 0; k < 3; k++) {
		mvp[k * 4 + 0] = (float)(cube_r[0][k] * 20.0 / VW);
		mvp[k * 4 + 1] = (float)(cube_r[1][k] * 20.0 / VH);
	}
	mvp[15] = 1.0f;
	render();
}

/* Where face q's centre lands. */
static void face_px(int q, int* x, int* y)
{
	double sx, sy;

	project(along(q / 2, q % 2 == 0 ? 1.0f : -1.0f), &sx, &sy);
	*x = (int)floor(sx);
	*y = (int)floor(sy);
	mu_assert_int_eq(q, (int)(item_at(*x, *y) - 1) / 2);
}

MU_TEST(limit_normal_cone_45_degrees_on_a_cube_paints_one_face)
{
	int x, y, fx, fy, n_all;

	cube_scene();
	face_px(4, &fx, &fy); /* +z */
	/* three faces show */
	mu_check(begin_at(fx, fy));
	mu_check(open_on_quads(2u | 4u | 16u));
	n_all = open_count();
	face_px(1, &x, &y);
	face_px(2, &x, &y);

	mu_check(op_view_get_option(&view, OBJ_OPT_LIMIT_ANGLE) == 45.0);
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_CONE));
	mu_check(begin_at(fx, fy));
	mu_check(open_on_quads(16u));
	mu_check(open_count() > 0 && open_count() < n_all);
	/* from the -x face, that face */
	face_px(1, &x, &y);
	mu_check(begin_at(x, y));
	mu_check(open_on_quads(2u));
	/* a cone past 90 degrees takes the neighbours too, connected or not */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_ANGLE, 100.0));
	mu_check(begin_at(fx, fy));
	mu_check(open_on_quads(2u | 4u | 16u));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 0.0));
	mu_check(begin_at(fx, fy));
	mu_check(open_on_quads(2u | 4u | 16u));
	/* 0 degrees: the face itself still */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_ANGLE, 0.0));
	mu_check(begin_at(fx, fy));
	mu_check(open_on_quads(16u));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_LIMIT_ANGLE, 180.5));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_LIMIT_ANGLE, -1.0));
	mu_check(op_view_get_option(&view, OBJ_OPT_LIMIT_ANGLE) == 0.0);
}

/* Q0 at z 0 (pen-down) and Q1, parallel, 10 behind: the box diagonal is
 * sqrt(42^2 + 26^2 + 10^2) = 50.4, so 2% is 1.008.  Q2 at 0.5 behind, apart
 * from Q0. */
MU_TEST(limit_plane_distance_excludes_a_parallel_face_behind)
{
	mb_begin();
	quad_pxz(2, 4, 20, 26, 0.0f, false);
	quad_pxz(24, 4, 44, 30, -10.0f, false);
	quad_pxz(2, 28, 20, 30, -0.5f, false);
	mb_finish();
	model_bounds_and_parts(1);
	activate(0);
	render();
	mu_check(op_view_get_option(&view, OBJ_OPT_LIMIT_DISTANCE) == 2.0);
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_PLANE));
	/* connected by default: only Q0 */
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u));
	/* not connected: Q2 is within the distance, Q1 still is not */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 0.0));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u | 4u));
	/* 0.5 / 50.4 is 0.99%: just under 0.98% leaves Q2 out */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_DISTANCE, 0.98));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_DISTANCE, 1.0));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u | 4u));
	/* 10 / 50.4 is 19.8% */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_DISTANCE, 19.7));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u | 4u));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_DISTANCE, 19.9));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u | 2u | 4u));
	/* from behind: the front is as far */
	mu_check(begin_at(30, 10));
	mu_check(open_on_quads(1u | 2u | 4u));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_DISTANCE, 2.0));
	mu_check(begin_at(30, 10));
	mu_check(open_on_quads(2u));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_LIMIT_DISTANCE, -0.5));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_LIMIT_DISTANCE, 100.5));
	mu_check(op_view_get_option(&view, OBJ_OPT_LIMIT_DISTANCE) == 2.0);
}

/* A strip Q0 | Q1 | Q2 | Q3 meeting across shared edges, Q1 of another
 * part; Q4 apart.  All face the view. */
MU_TEST(connected_only_excludes_a_passing_but_unreachable_surface)
{
	mb_begin();
	quad_pxz(2, 4, 12, 26, 0.0f, true);
	mb_quad_is(0, 0);
	quad_pxz(12, 4, 22, 26, 0.0f, true);
	mb_quad_is(1, 0);
	quad_pxz(22, 4, 32, 26, 0.0f, true);
	mb_quad_is(0, 0);
	quad_pxz(32, 4, 42, 26, 0.0f, true);
	mb_quad_is(0, 0);
	quad_pxz(2, 30, 42, 38, 0.0f, true);
	mb_quad_is(0, 0);
	mb_finish();
	model_bounds_and_parts(2);
	activate(0);
	render();

	/* Part, not connected: every part-0 quad */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_PART));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u | 4u | 8u | 16u));
	/* connected: Q2 and Q3 pass but only Q1 reaches them */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 1.0));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u));
	mu_check(begin_at(25, 10));
	mu_check(open_on_quads(4u | 8u));
	mu_check(begin_at(15, 10));
	mu_check(open_on_quads(2u));

	/* Cone, connected by default: the strip, not Q4 */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, -1.0));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_CONE));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u | 2u | 4u | 8u));
	mu_check(begin_at(5, 33));
	mu_check(open_on_quads(16u));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 0.0));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(31u));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 2.0));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 0.5));
	mu_check(op_view_get_option(&view, OBJ_OPT_LIMIT_CONNECTED) == 0.0);
}

/* Q0 | Q1 across the edge x = 12, and a fin of Q0's part on the same edge
 * leaning out over Q1, nearer the camera: three triangles on one edge.
 * Q1 is another part.  Connected Only floods from Q0 to the fin, and back,
 * though the fin is the edge's third triangle. */
MU_TEST(connected_only_floods_across_an_edge_of_three_triangles)
{
	mb_begin();
	quad_pxz(2, 4, 12, 26, 0.0f, true);
	mb_quad_is(0, 0);
	quad_pxz(12, 4, 22, 26, 0.0f, true);
	mb_quad_is(1, 0);
	mb_quad_shared(op_v3(12.0f, 26.0f, 0.0f), op_v3(22.0f, 26.0f, 10.0f),
				   op_v3(22.0f, 4.0f, 10.0f), op_v3(12.0f, 4.0f, 0.0f), 0);
	mb_quad_is(0, 0);
	mb_finish();
	model_bounds_and_parts(2);
	activate(0);
	/* a slight perspective in model z, so the nearer fin hides Q1 */
	mvp[11] = -0.002f;
	render();
	mvp[11] = 0.0f;
	mu_check(item_at(17, 15) == 5 || item_at(17, 15) == 6); /* triangle 4 or 5 + 1 */
	op_model_build_edges(&model);
	{
		/* the edge x = 12 has all three */
		uint32_t e = model.tri_edges[0 * 3 + 1];

		mu_check(e != UINT32_MAX);
		mu_assert_int_eq(3, (int)(model.edge_tri_first[e + 1] - model.edge_tri_first[e]));
	}

	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_PART));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 1.0));
	mu_check(begin_at(5, 10));
	mu_check(open_on_quads(1u | 4u));
	mu_check(begin_at(17, 15));
	mu_check(open_on_quads(1u | 4u));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, -1.0));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_OFF));
}

MU_TEST(limit_options_round_trip_through_the_state_string)
{
	char buf[OP_STATE_SIZE];
	const char* words;
	OpView w;

	mu_assert_int_eq(Success, op_view_get_state(&view, buf, sizeof(buf)));
	words = strstr(buf, " paint_backfaces=");
	mu_check(words != NULL);
	mu_assert_string_eq(
		" paint_backfaces=0 glancing=80 seam_padding=1 limit=0 limit_angle=45 "
		"limit_dist=2 limit_connected=-1 texel_brush=0",
		words);

	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_PAINT_BACKFACES, 1.0));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_GLANCING_CUTOFF, 33.3));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_SEAM_PADDING, 3.0));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_PLANE));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_ANGLE, 1.0 / 3.0));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_DISTANCE, 0.1));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 0.0));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_TEXEL_BRUSH, 1.0));
	mu_assert_int_eq(Success, op_view_get_state(&view, buf, sizeof(buf)));
	op_view_init(&w);
	mu_assert_int_eq(Success, op_view_set_state(&w, buf));
	mu_check(w.paint_backfaces);
	mu_check(op_view_get_option(&w, OBJ_OPT_GLANCING_CUTOFF) == 33.3);
	mu_check(op_view_get_option(&w, OBJ_OPT_SEAM_PADDING) == 3.0);
	mu_check(op_view_get_option(&w, OBJ_OPT_LIMIT_MODE) == (double)OP_LIMIT_PLANE);
	mu_check(op_view_get_option(&w, OBJ_OPT_LIMIT_ANGLE) == 1.0 / 3.0);
	mu_check(op_view_get_option(&w, OBJ_OPT_LIMIT_DISTANCE) == 0.1);
	mu_check(op_view_get_option(&w, OBJ_OPT_LIMIT_CONNECTED) == 0.0);
	mu_check(op_view_get_option(&w, OBJ_OPT_TEXEL_BRUSH) == 1.0);
	op_view_free(&w);

	/* an older state, without the words, keeps the defaults */
	op_view_init(&w);
	mu_assert_int_eq(Success, op_view_set_state(&w, "wire=0"));
	mu_check(op_view_get_option(&w, OBJ_OPT_LIMIT_MODE) == (double)OP_LIMIT_OFF);
	mu_check(op_view_get_option(&w, OBJ_OPT_LIMIT_ANGLE) == 45.0);
	mu_check(op_view_get_option(&w, OBJ_OPT_LIMIT_DISTANCE) == 2.0);
	mu_check(op_view_get_option(&w, OBJ_OPT_LIMIT_CONNECTED) == -1.0);
	/* a bad value changes nothing */
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "limit=1 limit=6"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "limit=1 limit_connected=2"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "limit=1 limit_angle=181"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "limit=1 limit_dist=-1"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "limit=1 limit_dist=nan"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "limit=1 glancing=91"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "limit=1 seam_padding=5"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "limit=1 paint_backfaces=2"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&w, "limit=-1"));
	mu_check(op_view_get_option(&w, OBJ_OPT_LIMIT_MODE) == (double)OP_LIMIT_OFF);
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&w, OBJ_OPT_LIMIT_MODE, 6.0));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&w, OBJ_OPT_LIMIT_MODE, 1.5));

	/* the longest paint values and camera words still fit */
	mu_assert_int_eq(Success, op_view_set_option(&w, OBJ_OPT_GLANCING_CUTOFF, 0.1 + 0.2));
	mu_assert_int_eq(Success, op_view_set_option(&w, OBJ_OPT_LIMIT_ANGLE, 0.1 + 0.2));
	mu_assert_int_eq(Success, op_view_set_option(&w, OBJ_OPT_LIMIT_DISTANCE, 0.1 + 0.2));
	mu_assert_int_eq(Success, op_view_set_option(&w, OBJ_OPT_LIMIT_CONNECTED, -1.0));
	w.camera.target[0] = w.camera.target[1] = w.camera.target[2] = -1.2345678901234567e-300;
	w.camera.distance = 1.2345678901234567e+300;
	w.camera.azimuth = w.camera.elevation = -1.2345678901234567e-300;
	w.camera.placed = true;
	mu_assert_int_eq(Success, op_view_get_state(&w, buf, sizeof(buf)));
	mu_check(strlen(buf) < 500);
	op_view_free(&w);
}

/*----------------------------------------------------------------------------
 * The brush ring (design 7.2a): the footprint is what a one-stamp stroke
 * begun at the cursor would paint
 *--------------------------------------------------------------------------*/

/* A round brush of radius 4 (9 x 9, centre 4, 4) and a 5 x 5 square. */
#define RING_RB 9
#define RING_SQ 5
static uint8_t ring_round[RING_RB * RING_RB];
static uint8_t ring_square[RING_SQ * RING_SQ];

static void ring_brushes(void)
{
	int x, y;

	for (y = 0; y < RING_RB; y++) {
		for (x = 0; x < RING_RB; x++) {
			ring_round[y * RING_RB + x] = (uint8_t)((x - 4) * (x - 4) + (y - 4) * (y - 4) <= 16);
		}
	}
	memset(ring_square, 1, sizeof(ring_square));
}

/* What the ring checks saw: positions tried, positions whose set was
 * neither empty nor the whole brush, the sum of the sets, and the
 * positions where the ring's set was short of the stroke's. */
static struct {
	int tried, partial, cells, short_of;
} ring_seen;

/* Connected Only floods through the triangles open inside the brush's box
 * only (design 7.2a), so where a triangle is reached only through others
 * outside the box the ring's set may be smaller than the stroke's.  With
 * this set a smaller set passes; it never may be larger. */
static bool ring_subset_ok;

/* At (x, y), op_paint_brush_set is brush b's pixels that a stroke begun at
 * (x, y) leaves open (none when it is refused), and the ring op gives, as
 * a set of points, that set's outline (set pixels with a 4-neighbour
 * outside the set) plus the centre pixel. */
static bool ring_is_stroke(int x, int y, const uint8_t* b, int bw, int bh, int cx, int cy)
{
	uint8_t set[RING_RB * RING_RB], ring[RING_RB * RING_RB];
	bool used[RING_RB * RING_RB];
	Short_xy p[RING_RB * RING_RB + 2];
	bool began = begin_at(x, y);
	int n, i, bx, by, count = 0, brush = 0, want = 0, got;
	bool centre_in = false, shorter = false;

	for (by = 0; by < bh; by++) {
		for (bx = 0; bx < bw; bx++) {
			int px0 = x - cx + bx, py0 = y - cy + by;
			bool in = px0 >= 0 && py0 >= 0 && px0 < VW && py0 < VH;

			set[by * bw + bx] = (uint8_t)(b[by * bw + bx] != 0 && began && in && !masked(px0, py0));
			count += set[by * bw + bx];
			brush += b[by * bw + bx] != 0;
		}
	}
	got = op_paint_brush_set(&view, &model, x, y, b, bw, bh, cx, cy, ring);
	ring_seen.tried++;
	ring_seen.partial += count > 0 && count < brush;
	ring_seen.cells += count;
	for (i = 0; i < bw * bh; i++) {
		if (ring[i] > set[i] || (ring[i] < set[i] && !ring_subset_ok)) {
			return false;
		}
		shorter |= ring[i] < set[i];
		got -= ring[i];
	}
	ring_seen.short_of += shorter;
	if (got != 0) {
		return false;
	}
	/* the ring op: the outline of that set */
	memset(used, 0, sizeof(used));
	count = 0;
	for (by = 0; by < bh; by++) {
		for (bx = 0; bx < bw; bx++) {
			const uint8_t* s = &ring[by * bw + bx];

			count += *s;
			if (*s && !(bx > 0 && s[-1] && bx < bw - 1 && s[1] && by > 0 && s[-bw] && by < bh - 1 &&
						s[bw])) {
				want++;
				centre_in |= bx == cx && by == cy;
			}
		}
	}
	if (count > 0 && !centre_in) {
		want++;
	}
	n = op_view_brush_footprint(&view, &model, x, y, b, bw, bh, cx, cy, p, RING_RB * RING_RB + 2);
	if (n != want) {
		return false;
	}
	for (i = 0; i < n; i++) {
		bool centre = p[i].x == x && p[i].y == y;

		bx = p[i].x - (x - cx);
		by = p[i].y - (y - cy);
		if (bx < 0 || by < 0 || bx >= bw || by >= bh) {
			return false;
		}
		if (used[by * bw + bx] || (!ring[by * bw + bx] && !centre)) {
			return false;
		}
		used[by * bw + bx] = true;
	}
	return true;
}

/* ring_is_stroke on a grid over the view, every 4 pixels with the round
 * brush and between them with the square one. */
static int ring_sweep(void)
{
	int x, y, bad = 0;

	for (y = 0; y < VH; y += 4) {
		for (x = 0; x < VW; x += 4) {
			bad += !ring_is_stroke(x, y, ring_round, RING_RB, RING_RB, 4, 4);
			bad += !ring_is_stroke(x + 2, y + 2, ring_square, RING_SQ, RING_SQ, 2, 2);
		}
	}
	return bad;
}

/* The strip of connected_only_excludes_a_passing_but_unreachable_surface:
 * Q0 | Q1 | Q2 | Q3 across shared edges, Q1 of part 1, and Q4 apart. */
static void strip_scene(void)
{
	mb_begin();
	quad_pxz(2, 4, 12, 26, 0.0f, true);
	mb_quad_is(0, 0);
	quad_pxz(12, 4, 22, 26, 0.0f, true);
	mb_quad_is(1, 0);
	quad_pxz(22, 4, 32, 26, 0.0f, true);
	mb_quad_is(0, 0);
	quad_pxz(32, 4, 42, 26, 0.0f, true);
	mb_quad_is(0, 1);
	quad_pxz(2, 30, 42, 38, 0.0f, true);
	mb_quad_is(0, 0);
	mb_finish();
	model_bounds_and_parts(2);
	activate(0);
	render();
}

MU_TEST(ring_matches_the_stroke_mask_inside_the_brush_bounds)
{
	static const int modes[] = {OP_LIMIT_OFF,    OP_LIMIT_PART, OP_LIMIT_MATERIAL,
								OP_LIMIT_ISLAND, OP_LIMIT_CONE, OP_LIMIT_PLANE};
	size_t k;

	ring_brushes();
	memset(&ring_seen, 0, sizeof(ring_seen));
	/* another texture, a flat face, the background */
	three_quads();
	mu_assert_int_eq(0, ring_sweep());
	/* back faces, drawn, not painted and then painted */
	mb_begin();
	quad_px(2, 4, 20, 30, 0, true);
	quad_px_back(22, 4, 44, 30, 0);
	mb_finish();
	activate(0);
	opts.flags |= OP_RASTER_BACKFACES;
	render();
	mu_assert_int_eq(0, ring_sweep());
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_PAINT_BACKFACES, 1.0));
	mu_assert_int_eq(0, ring_sweep());
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_PAINT_BACKFACES, 0.0));
	opts.flags &= ~OP_RASTER_BACKFACES;
	/* every limit mode on the strip, connected by default and both ways */
	strip_scene();
	for (k = 0; k < sizeof(modes) / sizeof(modes[0]); k++) {
		mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, modes[k]));
		mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, -1.0));
		mu_assert_int_eq(0, ring_sweep());
		mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 1.0));
		mu_assert_int_eq(0, ring_sweep());
		mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 0.0));
		mu_assert_int_eq(0, ring_sweep());
	}
	mu_assert_int_eq(0, ring_seen.short_of);
	/* and on the cube, whose faces turn away at 42 .. 67 degrees: exact
	 * unless the flood is on */
	cube_scene();
	for (k = 0; k < sizeof(modes) / sizeof(modes[0]); k++) {
		mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, modes[k]));
		mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 0.0));
		mu_assert_int_eq(0, ring_sweep());
	}
	mu_assert_int_eq(0, ring_seen.short_of);
	ring_subset_ok = true;
	for (k = 0; k < sizeof(modes) / sizeof(modes[0]); k++) {
		mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, modes[k]));
		mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_CONNECTED, 1.0));
		mu_assert_int_eq(0, ring_sweep());
	}
	ring_subset_ok = false;
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_OFF));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_GLANCING_CUTOFF, 60.0));
	mu_assert_int_eq(0, ring_sweep());
	/* the sweeps reached edges, not only whole brushes and nothing, and the
	 * box-bound flood fell short only at a few positions */
	mu_check(ring_seen.tried > 1000);
	mu_check(ring_seen.partial > 200);
	mu_check(ring_seen.cells > 10000);
	mu_check(ring_seen.short_of * 20 < ring_seen.tried);
}

/* A pixel of quad qa (triangles 2 qa, 2 qa + 1) with a pixel of quad qb
 * at most d away in x and y and nothing but the two within 5 (the round
 * brush's reach); false if there is none. */
static bool pixel_near(int qa, int qb, int d, int* x, int* y)
{
	int px0, py0, dx, dy;

	for (py0 = 5; py0 < VH - 5; py0++) {
		for (px0 = 5; px0 < VW - 5; px0++) {
			uint32_t it = item_at(px0, py0);
			bool near_b = false, only = true;

			if (it == 0 || (int)(it - 1) / 2 != qa) {
				continue;
			}
			for (dy = -5; dy <= 5 && only; dy++) {
				for (dx = -5; dx <= 5 && only; dx++) {
					uint32_t iq = item_at(px0 + dx, py0 + dy);
					int q = iq == 0 ? -1 : (int)(iq - 1) / 2;

					only = q == qa || q == qb;
					near_b |= q == qb && abs(dx) <= d && abs(dy) <= d;
				}
			}
			if (only && near_b) {
				*x = px0;
				*y = py0;
				return true;
			}
		}
	}
	return false;
}

/* The quads the ring's points at (x, y) lie on, as bits; -1 for none. */
static int ring_quads(int x, int y)
{
	Short_xy p[RING_RB * RING_RB + 2];
	int n, i, bits = 0;

	ring_brushes();
	n = op_view_brush_footprint(&view, &model, x, y, ring_round, RING_RB, RING_RB, 4, 4, p,
								RING_RB * RING_RB + 2);
	if (n <= 0) {
		return -1;
	}
	for (i = 0; i < n; i++) {
		uint32_t it = item_at(p[i].x, p[i].y);

		bits |= it == 0 ? 1 << 16 : 1 << ((it - 1) / 2);
	}
	return bits;
}

MU_TEST(ring_stops_at_the_limit_mode_boundary)
{
	int x, y;

	/* Part: Q0 meets Q1, of another part, at x = 12 */
	strip_scene();
	mu_assert_int_eq(1 | 2, ring_quads(10, 10));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_PART));
	mu_assert_int_eq(1, ring_quads(10, 10));
	mu_assert_int_eq(2, ring_quads(13, 10));
	/* Island: Q2 meets Q3, of another island, at x = 32 */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_ISLAND));
	mu_assert_int_eq(4, ring_quads(30, 10));
	mu_assert_int_eq(8, ring_quads(33, 10));

	/* Normal Cone on the cube: +z (quad 4) next to +y (quad 2) */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_OFF));
	cube_scene();
	mu_check(pixel_near(4, 2, 2, &x, &y));
	mu_assert_int_eq(4 | 16, ring_quads(x, y));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_CONE));
	mu_assert_int_eq(16, ring_quads(x, y));
	/* a cone past 90 degrees reaches over the edge */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_MODE, OP_LIMIT_CONE));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_LIMIT_ANGLE, 100.0));
	mu_assert_int_eq(4 | 16, ring_quads(x, y));
}

MU_TEST(ring_respects_the_glancing_cutoff)
{
	int x, y;

	ring_brushes();
	/* a face at 85 degrees: no ring under the default 80 */
	turned_quad(85.0);
	mu_assert_int_eq(-1, ring_quads(VW / 2, VH / 2));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_GLANCING_CUTOFF, 90.0));
	mu_assert_int_eq(1, ring_quads(VW / 2, VH / 2));
	turned_quad(60.0);
	mu_assert_int_eq(1, ring_quads(VW / 2, VH / 2));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_GLANCING_CUTOFF, 55.0));
	mu_assert_int_eq(-1, ring_quads(VW / 2, VH / 2));
	/* the cube: +z at 42 degrees, +y at 67; a cutoff of 60 cuts the ring
	 * at their edge, from either side */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_GLANCING_CUTOFF, 80.0));
	cube_scene();
	mu_check(pixel_near(4, 2, 2, &x, &y));
	mu_assert_int_eq(4 | 16, ring_quads(x, y));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_GLANCING_CUTOFF, 60.0));
	mu_assert_int_eq(16, ring_quads(x, y));
	mu_check(pixel_near(2, 4, 2, &x, &y));
	mu_assert_int_eq(-1, ring_quads(x, y));
}

MU_TEST_SUITE(paint_suite)
{
	MU_SUITE_CONFIGURE(&paint_setup, &paint_teardown);
	MU_RUN_TEST(index_image_equals_shadow_texel_on_active_texture_pixels);
	MU_RUN_TEST(pick_index_is_the_index_image_on_the_model_and_none_off_it);
	MU_RUN_TEST(pixels_per_texel_is_the_footprint_scale_on_the_active_texture);
	MU_RUN_TEST(index_image_agrees_with_direct_through_the_active_palette);
	MU_RUN_TEST(index_image_uses_closest_index_on_other_palette_pixels);
	MU_RUN_TEST(index_image_extends_edge_indices_four_pixels_then_fill);
	MU_RUN_TEST(mask_protects_background_no_uv_and_other_texture_pixels);
	MU_RUN_TEST(mask_protects_backfaces_unless_paint_backfaces);
	MU_RUN_TEST(mask_glancing_cutoff_at_80_degrees_and_off_at_90);
	MU_RUN_TEST(stroke_begin_returns_false_on_a_protected_pixel);
	MU_RUN_TEST(bake_painting_every_pixel_of_a_face_writes_every_texel_of_it);
	MU_RUN_TEST(bake_writes_nothing_outside_the_island_plus_padding);
	MU_RUN_TEST(bake_magnified_one_pixel_line_is_a_connected_texel_line);
	MU_RUN_TEST(bake_minified_pixel_writes_all_texels_under_it);
	MU_RUN_TEST(bake_skips_pixels_whose_mask_bit_is_set);
	MU_RUN_TEST(bake_seam_padding_never_enters_another_island);
	MU_RUN_TEST(bake_honours_user_texture_mask_and_create_mask);
	MU_RUN_TEST(bake_wraps_uvs_outside_0_1);
	MU_RUN_TEST(bake_updates_pencel_and_shadow_copy_identically);
	MU_RUN_TEST(bake_unchanged_pixels_write_nothing_and_return_zero);
	MU_RUN_TEST(limit_off_leaves_the_mask_as_n_07_02_built_it);
	MU_RUN_TEST(limit_part_material_and_island_protect_everything_else);
	MU_RUN_TEST(limit_normal_cone_45_degrees_on_a_cube_paints_one_face);
	MU_RUN_TEST(limit_plane_distance_excludes_a_parallel_face_behind);
	MU_RUN_TEST(connected_only_excludes_a_passing_but_unreachable_surface);
	MU_RUN_TEST(connected_only_floods_across_an_edge_of_three_triangles);
	MU_RUN_TEST(limit_options_round_trip_through_the_state_string);
	MU_RUN_TEST(ring_matches_the_stroke_mask_inside_the_brush_bounds);
	MU_RUN_TEST(ring_stops_at_the_limit_mode_boundary);
	MU_RUN_TEST(ring_respects_the_glancing_cutoff);
}

int test_paint_run(void)
{
	MU_RUN_SUITE(paint_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
