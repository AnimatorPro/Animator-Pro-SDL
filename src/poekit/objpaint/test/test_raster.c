/* test_raster.c - the 3D view's rasterizer (op_raster.c): coverage and the
 * fill rule, depth, near clipping, perspective and affine texture mapping,
 * alpha discard, per-texture palettes, the item and texel buffers against
 * the picture, back-face culling, the background gradient, and the corner
 * cases a camera can produce (degenerate, huge and NaN coordinates, empty
 * and one-pixel views); then the wireframe and vertex dots over it, the
 * active part's highlight, picking and isolate (op_view.c).
 *
 * Goldens are 64 x 48 files in test/golden/ (OBJPAINT_GOLDEN_DIR): the
 * picture, item and texel buffers, compared byte for byte.  With
 * OBJPAINT_GOLDEN_UPDATE=1 in the environment they are rewritten instead.
 * A mismatch leaves the render as a PPM beside the test files.
 *
 * Every matrix here has entries that are exact in binary or are float
 * literals, so no libm rounding reaches a golden. */
#include "minunit.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir_raw(p) _mkdir(p)
#else
#include <sys/stat.h>
#define make_dir_raw(p) mkdir(p, 0777)
#endif

#include "op_model.h"
#include "op_raster.h"
#include "op_view.h"
#include "smode.h"

#ifndef OBJPAINT_TEST_DIR
#define OBJPAINT_TEST_DIR "objpaint_test_files"
#endif
#ifndef OBJPAINT_GOLDEN_DIR
#define OBJPAINT_GOLDEN_DIR "golden"
#endif

int test_raster_run(void);

#define DIR_ OBJPAINT_TEST_DIR "/raster"

/* The view: VW x VH with two guard columns and a guard row. */
#define VW 64
#define VH 48
#define VP (VW + 2)
#define GUARD 0xdeadbeefu
static uint32_t px[VP * (VH + 1)];
static AniModeDirect out;

static OpModel model;
static OpRaster ras;
static OpRasterOpts opts;

static void set_view(int w, int h)
{
	int i;

	for (i = 0; i < VP * (VH + 1); i++) {
		px[i] = GUARD;
	}
	out.pixels = px;
	out.pitch = VP;
	out.width = w;
	out.height = h;
}

static void raster_setup(void)
{
	make_dir_raw(OBJPAINT_TEST_DIR);
	make_dir_raw(DIR_);
	op_model_init(&model);
	op_raster_init(&ras);
	op_raster_default_opts(&opts);
	set_view(VW, VH);
}

static void raster_teardown(void)
{
	op_raster_free(&ras);
	op_model_free(&model);
}

/* No write outside the view: the guard columns and row are intact. */
static bool guards_intact(void)
{
	int x, y;

	for (y = 0; y < VH + 1; y++) {
		for (x = 0; x < VP; x++) {
			if ((y >= out.height || x >= out.width) && px[y * VP + x] != GUARD) {
				return false;
			}
		}
	}
	return true;
}

static uint32_t pix(int x, int y)
{
	return px[y * VP + x];
}

static uint32_t item_at(int x, int y)
{
	return ras.item[y * ras.w + x];
}

static int texel_x(int x, int y)
{
	return ras.texel[(y * ras.w + x) * 2];
}

static int texel_y(int x, int y)
{
	return ras.texel[(y * ras.w + x) * 2 + 1];
}

/*----------------------------------------------------------------------------
 * Models built in memory
 *--------------------------------------------------------------------------*/

#define MAXV 64
static struct {
	OpVec3 pos[MAXV];
	OpUv uv[MAXV];
	OpTri tri[MAXV];
	int np, nu, nt;
	int part; /* of the triangles mb_tri adds */
} mb;

static void mb_begin(void)
{
	memset(&mb, 0, sizeof(mb));
}

static uint32_t mb_pos(float x, float y, float z)
{
	mb.pos[mb.np] = op_v3(x, y, z);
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
	t->part = (uint16_t)mb.part;
	t->island = ta == OP_NO_UV ? OP_NO_ISLAND : 0;
}

/* A quad a b c d (counter-clockwise seen from the front) with UVs over all
 * of 0..1: a = (0, 0), b = (1, 0), c = (1, 1), d = (0, 1). */
static void mb_quad(OpVec3 a, OpVec3 b, OpVec3 c, OpVec3 d, int material)
{
	uint32_t pa = mb_pos(a.x, a.y, a.z), pb = mb_pos(b.x, b.y, b.z);
	uint32_t pc = mb_pos(c.x, c.y, c.z), pd = mb_pos(d.x, d.y, d.z);
	uint32_t ua = mb_uv(0, 0), ub = mb_uv(1, 0), uc = mb_uv(1, 1), ud = mb_uv(0, 1);

	mb_tri(pa, pb, pc, ua, ub, uc, material);
	mb_tri(pa, pc, pd, ua, uc, ud, material);
}

/* The texture's index at texel (x, y): a checker of two ranges of
 * indices, 1 .. 100 and 129 .. 228, never 0. */
static uint8_t tex_index(int tex, int x, int y)
{
	return (uint8_t)(1 + ((x ^ y) & 1) * 128 + (x * 5 + y * 11 + tex * 3) % 100);
}

/* Palette of texture tex: distinct per index and per texture. */
static uint32_t tex_rgb(int tex, int i)
{
	if (tex == 0) {
		return ((uint32_t)i << 16) | ((uint32_t)(255 - i) << 8) | 0x40u;
	}
	return ((uint32_t)(255 - i) << 16) | 0x2000u | (uint32_t)i;
}

/* Copy the built geometry into model with textures textures of tw x th and
 * materials materials; material k maps texture k % textures in Kd (none
 * with textures == 0). */
static void mb_finish(int materials, int textures, int tw, int th)
{
	int i, x, y;

	op_model_free(&model);
	model.pos = (OpVec3*)malloc(sizeof(OpVec3) * MAXV);
	model.uv = (OpUv*)malloc(sizeof(OpUv) * MAXV);
	model.tris = (OpTri*)malloc(sizeof(OpTri) * MAXV);
	memcpy(model.pos, mb.pos, sizeof(mb.pos));
	memcpy(model.uv, mb.uv, sizeof(mb.uv));
	memcpy(model.tris, mb.tri, sizeof(mb.tri));
	model.pos_count = (uint32_t)mb.np;
	model.uv_count = (uint32_t)mb.nu;
	model.tri_count = (uint32_t)mb.nt;
	for (i = 0; i < mb.nt; i++) {
		if (mb.tri[i].part >= model.part_count) {
			model.part_count = (uint16_t)(mb.tri[i].part + 1);
		}
	}
	model.parts = (OpPart*)calloc((size_t)model.part_count + 1, sizeof(OpPart));
	model.material_count = (uint16_t)materials;
	model.materials = (OpMaterial*)calloc((size_t)materials, sizeof(OpMaterial));
	for (i = 0; i < materials; i++) {
		int s;

		for (s = 0; s < OP_SLOT_COUNT; s++) {
			model.materials[i].texture[s] = -1;
		}
		model.materials[i].kd[0] = 1.0f;
		model.materials[i].kd[1] = 0.5f;
		model.materials[i].kd[2] = 0.0f;
		if (textures > 0) {
			model.materials[i].texture[OP_SLOT_KD] = (int16_t)(i % textures);
		}
	}
	model.texture_count = (uint16_t)textures;
	model.textures = textures > 0 ? (OpTexture*)calloc((size_t)textures, sizeof(OpTexture)) : NULL;
	model.tex_w = tw;
	model.tex_h = th;
	for (i = 0; i < textures; i++) {
		OpTexture* t = &model.textures[i];
		int k;

		t->pixels = (uint8_t*)malloc((size_t)tw * (size_t)th);
		for (y = 0; y < th; y++) {
			for (x = 0; x < tw; x++) {
				t->pixels[y * tw + x] = tex_index(i, x, y);
			}
		}
		for (k = 0; k < 256; k++) {
			t->rgb[k] = tex_rgb(i, k);
		}
	}
}

/* Render the model with only triangle tri in it. */
static Errcode render_one(const float* mvp, uint32_t tri)
{
	OpModel one = model;

	one.tris = &model.tris[tri];
	one.tri_count = 1;
	return op_raster_render(&ras, &one, mvp, &out, &opts);
}

/*----------------------------------------------------------------------------
 * Matrices (column-major, element [col * 4 + row])
 *--------------------------------------------------------------------------*/

static void mat_identity(float* m)
{
	int i;

	for (i = 0; i < 16; i++) {
		m[i] = (i % 5) == 0 ? 1.0f : 0.0f;
	}
}

static void mat_mul(float* r, const float* a, const float* b)
{
	float t[16];
	int c, row, k;

	for (c = 0; c < 4; c++) {
		for (row = 0; row < 4; row++) {
			float s = 0.0f;

			for (k = 0; k < 4; k++) {
				s += a[k * 4 + row] * b[c * 4 + k];
			}
			t[c * 4 + row] = s;
		}
	}
	memcpy(r, t, sizeof(t));
}

/* OpenGL perspective with focal length f (cot of half the vertical field),
 * aspect w / h, near n and far fa. */
static void mat_persp(float* m, float f, float aspect, float n, float fa)
{
	memset(m, 0, sizeof(float) * 16);
	m[0] = f / aspect;
	m[5] = f;
	m[10] = (fa + n) / (n - fa);
	m[11] = -1.0f;
	m[14] = 2.0f * fa * n / (n - fa);
}

/* Rotation about x (axis 0) or z (axis 2) by the angle with cosine c and
 * sine s. */
static void mat_rot(float* m, int axis, float c, float s)
{
	mat_identity(m);
	if (axis == 0) {
		m[5] = c;
		m[6] = s;
		m[9] = -s;
		m[10] = c;
	} else {
		m[0] = c;
		m[1] = s;
		m[4] = -s;
		m[5] = c;
	}
}

static void mat_translate(float* m, float x, float y, float z)
{
	mat_identity(m);
	m[12] = x;
	m[13] = y;
	m[14] = z;
}

/* A view where model (x, y, 0) is pixel (x, y) with rows from the top:
 * x_clip = 2x / VW - 1, y_clip = 1 - 2y / VH, z_clip = 0 and w = 1 - z / 2.
 * So z = 0 is drawn at w = 1, and z = 1 at w = 1/2, nearer and twice the
 * size about the view's centre. */
static void mat_pixels(float* m)
{
	mat_identity(m);
	m[0] = 2.0f / VW;
	m[12] = -1.0f;
	m[5] = -2.0f / VH;
	m[13] = 1.0f;
	m[10] = 0.0f;
	m[11] = -0.5f;
}

/* A camera at distance dist looking at the origin: z-up world turned by
 * (cz, sz) about z, then tilted by (cx, sx) about x, then perspective. */
static void mat_camera(float* mvp, float cz, float sz, float cx, float sx, float dist)
{
	float p[16], rz[16], rx[16], t[16];

	mat_persp(p, 2.0f, (float)VW / (float)VH, 0.25f, 50.0f);
	mat_rot(rz, 2, cz, sz);
	mat_rot(rx, 0, cx, sx);
	mat_translate(t, 0.0f, 0.0f, -dist);
	mat_mul(mvp, p, t);
	mat_mul(mvp, mvp, rx);
	mat_mul(mvp, mvp, rz);
}

/*----------------------------------------------------------------------------
 * Goldens
 *--------------------------------------------------------------------------*/

static void put32(unsigned char* b, uint32_t v)
{
	b[0] = (unsigned char)v;
	b[1] = (unsigned char)(v >> 8);
	b[2] = (unsigned char)(v >> 16);
	b[3] = (unsigned char)(v >> 24);
}

/* The render as golden bytes: "OPRASTER1\n", width and height (32 bits
 * little-endian), then per pixel R G B, item (32 bits) and texel x, y (16
 * bits each), little-endian.  Returns the size; *data is malloc'd. */
static size_t golden_bytes(unsigned char** data)
{
	size_t n = 10 + 8 + (size_t)out.width * (size_t)out.height * 11;
	unsigned char* b = (unsigned char*)malloc(n);
	unsigned char* p = b;
	int x, y;

	memcpy(p, "OPRASTER1\n", 10);
	p += 10;
	put32(p, (uint32_t)out.width);
	put32(p + 4, (uint32_t)out.height);
	p += 8;
	for (y = 0; y < out.height; y++) {
		for (x = 0; x < out.width; x++) {
			uint32_t c = pix(x, y);

			p[0] = (unsigned char)(c >> 16);
			p[1] = (unsigned char)(c >> 8);
			p[2] = (unsigned char)c;
			put32(p + 3, item_at(x, y));
			p[7] = (unsigned char)texel_x(x, y);
			p[8] = (unsigned char)(texel_x(x, y) >> 8);
			p[9] = (unsigned char)texel_y(x, y);
			p[10] = (unsigned char)(texel_y(x, y) >> 8);
			p += 11;
		}
	}
	*data = b;
	return n;
}

static void write_ppm(const char* name)
{
	char path[1024];
	FILE* f;
	int x, y;

	snprintf(path, sizeof(path), "%s/%s.ppm", DIR_, name);
	f = fopen(path, "wb");
	if (f == NULL) {
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", out.width, out.height);
	for (y = 0; y < out.height; y++) {
		for (x = 0; x < out.width; x++) {
			uint32_t c = pix(x, y);

			fputc((int)((c >> 16) & 0xff), f);
			fputc((int)((c >> 8) & 0xff), f);
			fputc((int)(c & 0xff), f);
		}
	}
	fclose(f);
}

/* 0 when the render equals golden/<name>.rgo byte for byte. */
static int golden_check(const char* name)
{
	char path[1024];
	unsigned char* data;
	unsigned char* want;
	size_t n = golden_bytes(&data), got;
	const char* update = getenv("OBJPAINT_GOLDEN_UPDATE");
	FILE* f;
	int result = 1;

	snprintf(path, sizeof(path), "%s/%s.rgo", OBJPAINT_GOLDEN_DIR, name);
	if (update != NULL && strcmp(update, "1") == 0) {
		f = fopen(path, "wb");
		result = (f == NULL || fwrite(data, 1, n, f) != n) ? 1 : 0;
		if (f != NULL && fclose(f) != 0) {
			result = 1;
		}
		free(data);
		write_ppm(name);
		return result;
	}
	want = (unsigned char*)malloc(n + 1);
	f = fopen(path, "rb");
	if (f == NULL) {
		fprintf(stderr, "golden %s: missing\n", path);
	} else {
		got = fread(want, 1, n + 1, f);
		fclose(f);
		if (got != n) {
			fprintf(stderr, "golden %s: %lu bytes, render has %lu\n", path, (unsigned long)got,
					(unsigned long)n);
		} else if (memcmp(want, data, n) != 0) {
			size_t i = 0;

			while (want[i] == data[i]) {
				i++;
			}
			fprintf(stderr, "golden %s: differs at pixel %ld\n", path,
					i < 18 ? -1l : (long)((i - 18) / 11));
		} else {
			result = 0;
		}
	}
	if (result != 0) {
		write_ppm(name);
	}
	free(want);
	free(data);
	return result;
}

/*----------------------------------------------------------------------------
 * Fixtures
 *--------------------------------------------------------------------------*/

/* A cube of side 2 about the origin, a quad per face, outward and
 * counter-clockwise; faces alternate between two materials whose Kd
 * textures (8 x 8) have different palettes. */
static void cube_model(void)
{
	const OpVec3 p[8] = {
		{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
		{-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1},
	};

	mb_begin();
	mb_quad(p[0], p[3], p[2], p[1], 0); /* bottom, z = -1 */
	mb_quad(p[4], p[5], p[6], p[7], 1); /* top */
	mb_quad(p[0], p[1], p[5], p[4], 0); /* y = -1 */
	mb_quad(p[1], p[2], p[6], p[5], 1); /* x = 1 */
	mb_quad(p[2], p[3], p[7], p[6], 0); /* y = 1 */
	mb_quad(p[3], p[0], p[4], p[7], 1); /* x = -1 */
	mb_finish(2, 2, 8, 8);
}

/* The colour a model pixel must have: rgb[shadow[texel]] of its
 * triangle's texture. */
static bool pixel_agrees(int x, int y)
{
	uint32_t it = item_at(x, y);
	const OpTri* t;
	const OpTexture* tex;
	int k, tx = texel_x(x, y), ty = texel_y(x, y);

	if (it == 0) {
		return pix(x, y) == op_raster_gradient(opts.grad_top, opts.grad_bottom, y, out.height) &&
			   tx == OP_RASTER_NO_TEXEL && ty == OP_RASTER_NO_TEXEL &&
			   ras.depth[y * ras.w + x] == 0.0f;
	}
	if (it > model.tri_count) {
		return false;
	}
	t = &model.tris[it - 1];
	k = model.materials[t->material].texture[OP_SLOT_KD];
	tex = &model.textures[k];
	if (tx >= model.tex_w || ty >= model.tex_h || !(ras.depth[y * ras.w + x] > 0.0f)) {
		return false;
	}
	return pix(x, y) == tex->rgb[tex->pixels[ty * model.tex_w + tx]];
}

/*----------------------------------------------------------------------------
 * Tests
 *--------------------------------------------------------------------------*/

/* A fan of triangles around a sub-pixel centre with corners on and off
 * pixel centres, and a square with corners on pixel centres split along
 * its diagonal: rendered one by one, no pixel is covered twice, and the
 * union is exactly what the whole model covers. */
MU_TEST(raster_two_triangles_sharing_an_edge_cover_each_pixel_exactly_once)
{
	static const float ring[8][2] = {
		{50.5f, 24.0f}, {44.0625f, 8.5f}, {31.5f, 3.25f}, {15.8125f, 9.0f},
		{10.5f, 24.5f}, {17.0f, 40.4375f}, {32.0f, 45.5f}, {47.75f, 39.0f},
	};
	static unsigned char count[VW * VH];
	float mvp[16];
	uint32_t c, i;
	int x, y, total = 0, whole = 0, k;

	mat_pixels(mvp);
	mb_begin();
	c = mb_pos(31.3125f, 22.6875f, 0.0f);
	for (k = 0; k < 8; k++) {
		mb_pos(ring[k][0], ring[k][1], 0.0f);
	}
	for (k = 0; k < 8; k++) {
		/* clockwise in model space is counter-clockwise on the screen:
		 * mat_pixels flips y */
		mb_tri(c, 1 + (uint32_t)((k + 1) % 8), 1 + (uint32_t)k, OP_NO_UV, OP_NO_UV, OP_NO_UV, 0);
	}
	/* the square (52.5, 2.5) .. (60.5, 10.5), corners and edges on pixel
	 * centres */
	{
		uint32_t a = mb_pos(52.5f, 2.5f, 0.0f), b = mb_pos(60.5f, 2.5f, 0.0f);
		uint32_t d = mb_pos(60.5f, 10.5f, 0.0f), e = mb_pos(52.5f, 10.5f, 0.0f);

		mb_tri(a, e, d, OP_NO_UV, OP_NO_UV, OP_NO_UV, 0);
		mb_tri(a, d, b, OP_NO_UV, OP_NO_UV, OP_NO_UV, 0);
	}
	mb_finish(1, 0, 0, 0);
	opts.flags |= OP_RASTER_BACKFACES;

	memset(count, 0, sizeof(count));
	for (i = 0; i < model.tri_count; i++) {
		mu_assert_int_eq(Success, render_one(mvp, i));
		for (y = 0; y < VH; y++) {
			for (x = 0; x < VW; x++) {
				if (item_at(x, y) != 0) {
					count[y * VW + x]++;
					total++;
				}
			}
		}
	}
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			mu_check(count[y * VW + x] <= 1);
			mu_check((item_at(x, y) != 0) == (count[y * VW + x] == 1));
			whole += item_at(x, y) != 0;
		}
	}
	mu_assert_int_eq(total, whole);
	/* the square covers columns 52 .. 59 and rows 2 .. 9 */
	k = 0;
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			if (item_at(x, y) == 9 || item_at(x, y) == 10) {
				mu_check(x >= 52 && x < 60 && y >= 2 && y < 10);
				k++;
			}
		}
	}
	mu_assert_int_eq(64, k);
	mu_check(guards_intact());
}

/* Two overlapping triangles at different depths in perspective: the nearer
 * one is in front whichever is drawn first, and the depth buffer holds its
 * 1/w. */
MU_TEST(raster_nearer_triangle_wins_regardless_of_draw_order)
{
	float mvp[16];
	int order, both = 0;

	mat_persp(mvp, 2.0f, (float)VW / (float)VH, 0.5f, 20.0f);
	for (order = 0; order < 2; order++) {
		uint32_t near_item;
		int x, y, seen_far = 0;

		mb_begin();
		if (order == 0) {
			mb_pos(-2, -2, -6), mb_pos(2, -2, -6), mb_pos(0, 2, -6);       /* far */
			mb_pos(-1, -1.5f, -3), mb_pos(1, -1.5f, -3), mb_pos(0, 1, -3); /* near */
			near_item = 2;
		} else {
			mb_pos(-1, -1.5f, -3), mb_pos(1, -1.5f, -3), mb_pos(0, 1, -3);
			mb_pos(-2, -2, -6), mb_pos(2, -2, -6), mb_pos(0, 2, -6);
			near_item = 1;
		}
		mb_tri(0, 1, 2, OP_NO_UV, OP_NO_UV, OP_NO_UV, 0);
		mb_tri(3, 4, 5, OP_NO_UV, OP_NO_UV, OP_NO_UV, 0);
		mb_finish(1, 0, 0, 0);
		mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
		/* the centre is inside both */
		mu_assert_int_eq((int)near_item, (int)item_at(VW / 2, VH / 2));
		mu_check(fabs(ras.depth[(VH / 2) * VW + VW / 2] - 1.0 / 3.0) < 1e-4);
		for (y = 0; y < VH; y++) {
			for (x = 0; x < VW; x++) {
				uint32_t it = item_at(x, y);

				if (it != 0 && it != near_item) {
					seen_far++;
					mu_check(fabs(ras.depth[y * VW + x] - 1.0 / 6.0) < 1e-4);
				}
			}
		}
		mu_check(seen_far > 0);
		both++;
	}
	mu_assert_int_eq(2, both);
}

/* A floor quad running from in front of the camera to far behind it,
 * through the near plane: clipped, nothing behind the eye drawn, and the
 * picture equals the golden. */
MU_TEST(raster_near_plane_clip_matches_golden)
{
	float mvp[16], p[16], t[16];
	int x, y, rows_with_model = 0;

	mb_begin();
	mb_quad(op_v3(-3, -1, 4), op_v3(3, -1, 4), op_v3(3, -1, -12), op_v3(-3, -1, -12), 0);
	mb_finish(1, 1, 8, 8);
	mat_persp(p, 2.0f, (float)VW / (float)VH, 0.5f, 30.0f);
	mat_translate(t, 0.3f, 0.07f, 0.11f);
	mat_mul(mvp, p, t);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	/* the floor fills the bottom of the view up to its horizon */
	for (y = 0; y < VH; y++) {
		int n = 0;

		for (x = 0; x < VW; x++) {
			mu_check(pixel_agrees(x, y));
			n += item_at(x, y) != 0;
		}
		if (y >= VH - 4) {
			mu_assert_int_eq(VW, n);
		}
		rows_with_model += n > 0;
	}
	mu_check(rows_with_model > 10 && rows_with_model < VH);
	mu_check(op_raster_plane(&ras, 0) != NULL);
	mu_assert_int_eq(0, golden_check("raster_near_clip"));
	mu_check(guards_intact());
}

/* The camera space quad used by the mapping tests: tilted away to the
 * upper right, UVs over 0..1 on a 16 x 16 texture.  Returns its corner o
 * and edges e1 (along u) and e2 (along v). */
static void tilted_quad(OpVec3* o, OpVec3* e1, OpVec3* e2)
{
	*o = op_v3(-1.5f, -1.25f, -2.0f);
	*e1 = op_v3(3.0f, 0.5f, -4.0f);
	*e2 = op_v3(0.25f, 2.5f, -1.5f);
	mb_begin();
	mb_quad(*o, op_v3(o->x + e1->x, o->y + e1->y, o->z + e1->z),
			op_v3(o->x + e1->x + e2->x, o->y + e1->y + e2->y, o->z + e1->z + e2->z),
			op_v3(o->x + e2->x, o->y + e2->y, o->z + e2->z), 0);
	mb_finish(1, 1, 16, 16);
}

/* det of the columns a, b, c */
static double det3(const double* a, const double* b, const double* c)
{
	return a[0] * (b[1] * c[2] - b[2] * c[1]) - b[0] * (a[1] * c[2] - a[2] * c[1]) +
		   c[0] * (a[1] * b[2] - a[2] * b[1]);
}

/* Every pixel of the tilted quad shows the texel its centre's ray hits on
 * the quad (s, t by Cramer's rule), except pixels whose exact position is
 * within 1/1000 texel of a texel edge, where either neighbour is right. */
MU_TEST(raster_perspective_per_pixel_matches_analytic_reference)
{
	const double f = 2.0, aspect = (double)VW / (double)VH;
	float mvp[16];
	OpVec3 o, e1, e2;
	int x, y, covered = 0, checked = 0;

	tilted_quad(&o, &e1, &e2);
	mat_persp(mvp, (float)f, (float)aspect, 0.5f, 20.0f);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			double X = 2.0 * (x + 0.5) / VW - 1.0, Y = 1.0 - 2.0 * (y + 0.5) / VH;
			double d[3], a[3], b[3], r[3], den, s, t, fx, fy;

			if (item_at(x, y) == 0) {
				continue;
			}
			covered++;
			mu_check(pixel_agrees(x, y));
			/* o + s e1 + t e2 = l d  ->  s e1 + t e2 - l d = -o */
			d[0] = X * aspect / f;
			d[1] = Y / f;
			d[2] = -1.0;
			a[0] = e1.x, a[1] = e1.y, a[2] = e1.z;
			b[0] = e2.x, b[1] = e2.y, b[2] = e2.z;
			r[0] = -o.x, r[1] = -o.y, r[2] = -o.z;
			{
				double nd[3];

				nd[0] = -d[0], nd[1] = -d[1], nd[2] = -d[2];
				den = det3(a, b, nd);
				s = det3(r, b, nd) / den;
				t = det3(a, r, nd) / den;
			}
			fx = s * 16.0;
			fy = (1.0 - t) * 16.0;
			if (fabs(fx - floor(fx + 0.5)) < 1e-3 || fabs(fy - floor(fy + 0.5)) < 1e-3) {
				continue;
			}
			mu_assert_int_eq((int)floor(fx) & 15, texel_x(x, y));
			mu_assert_int_eq((int)floor(fy) & 15, texel_y(x, y));
			checked++;
		}
	}
	mu_check(covered > 400);
	mu_check(checked > covered * 9 / 10);
}

/* The same quad mapped affinely: same coverage, but many pixels sample
 * another texel than the perspective mapping. */
MU_TEST(raster_affine_mode_differs_from_perspective_on_a_tilted_quad)
{
	static uint32_t items[VW * VH];
	static uint16_t texels[VW * VH * 2];
	float mvp[16];
	OpVec3 o, e1, e2;
	int i, covered = 0, differ = 0;

	tilted_quad(&o, &e1, &e2);
	mat_persp(mvp, 2.0f, (float)VW / (float)VH, 0.5f, 20.0f);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	memcpy(items, ras.item, sizeof(items));
	memcpy(texels, ras.texel, sizeof(texels));
	opts.flags |= OP_RASTER_AFFINE;
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	for (i = 0; i < VW * VH; i++) {
		mu_assert_int_eq((int)items[i], (int)ras.item[i]);
		if (items[i] != 0) {
			covered++;
			differ += texels[i * 2] != ras.texel[i * 2] || texels[i * 2 + 1] != ras.texel[i * 2 + 1];
			mu_check(pixel_agrees(i % VW, i / VW));
		}
	}
	mu_check(covered > 400);
	mu_check(differ > covered / 10);
}

/* A quad whose texture has index 0 in its left half, over a quad behind
 * it: with alpha off index 0 is drawn like any other; with alpha on those
 * pixels show what is behind, and keep its item and texel. */
MU_TEST(raster_index_0_is_discarded_only_when_alpha_is_on)
{
	float mvp[16];
	int x, y, zero_drawn = 0, behind = 0;

	mat_pixels(mvp);
	mb_begin();
	/* back, z = 0, on pixels (8, 8) .. (56, 40); front, z = 1, drawn twice
	 * the size about (32, 24), on pixels (16, 12) .. (48, 36) */
	mb_quad(op_v3(8, 40, 0), op_v3(56, 40, 0), op_v3(56, 8, 0), op_v3(8, 8, 0), 0);
	mb_quad(op_v3(24, 30, 1), op_v3(40, 30, 1), op_v3(40, 18, 1), op_v3(24, 18, 1), 1);
	mb_finish(2, 2, 4, 4);
	opts.flags |= OP_RASTER_BACKFACES;
	for (y = 0; y < 4; y++) {
		model.textures[1].pixels[y * 4 + 0] = 0;
		model.textures[1].pixels[y * 4 + 1] = 0;
	}
	model.textures[1].rgb[0] = 0x00FF00u;

	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	for (y = 12; y < 36; y++) {
		for (x = 16; x < 48; x++) {
			uint32_t it = item_at(x, y);

			mu_check(it == 3 || it == 4);
			mu_check(pixel_agrees(x, y));
			zero_drawn += pix(x, y) == 0x00FF00u;
		}
	}
	mu_check(zero_drawn >= 16 * 24);

	model.textures[1].alpha = true;
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	for (y = 12; y < 36; y++) {
		for (x = 16; x < 48; x++) {
			uint32_t it = item_at(x, y);

			mu_check(pixel_agrees(x, y));
			mu_check(pix(x, y) != 0x00FF00u);
			if (x < 32) {
				mu_check(it == 1 || it == 2);
				behind++;
			} else {
				mu_check(it == 3 || it == 4);
			}
		}
	}
	mu_assert_int_eq(16 * 24, behind);
	/* alpha on the back texture discards nothing: it has no index 0 */
	model.textures[0].alpha = true;
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_check(item_at(10, 10) == 1 || item_at(10, 10) == 2);
}

/* Two quads side by side, one per texture, the textures' palettes unlike:
 * every pixel is exact in its own texture's colours. */
MU_TEST(raster_two_textures_with_different_palettes_are_both_exact)
{
	float mvp[16];
	int x, y, seen[2] = {0, 0}, i;

	mat_pixels(mvp);
	mb_begin();
	mb_quad(op_v3(2, 44, 0), op_v3(30, 44, 0), op_v3(30, 4, 0), op_v3(2, 4, 0), 0);
	mb_quad(op_v3(34, 44, 0), op_v3(62, 44, 0), op_v3(62, 4, 0), op_v3(34, 4, 0), 1);
	mb_finish(2, 2, 8, 8);
	opts.flags |= OP_RASTER_BACKFACES;
	/* the same indices in both, so only the palette tells them apart */
	memcpy(model.textures[1].pixels, model.textures[0].pixels, 64);
	for (i = 0; i < 256; i++) {
		mu_check(model.textures[0].rgb[i] != model.textures[1].rgb[i]);
	}
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			uint32_t it = item_at(x, y);

			mu_check(pixel_agrees(x, y));
			if (it != 0) {
				int tex = model.materials[model.tris[it - 1].material].texture[OP_SLOT_KD];
				uint8_t ix = model.textures[tex].pixels[texel_y(x, y) * 8 + texel_x(x, y)];

				mu_assert_int_eq((int)tex_rgb(tex, ix), (int)pix(x, y));
				seen[tex]++;
			}
		}
	}
	mu_check(seen[0] > 28 * 38 && seen[1] > 28 * 38);
}

/* The cube from three cameras: wherever the item buffer is non-zero the
 * picture is rgb[shadow[texel]] of that triangle's texture, the texel is in
 * the texture and the depth positive; elsewhere the gradient, no texel and
 * depth 0. */
MU_TEST(raster_item_and_texel_buffers_agree_with_direct)
{
	static const float cam[3][5] = {
		{0.8f, 0.6f, 0.6f, -0.8f, 6.0f},
		{-0.6f, 0.8f, 0.28f, -0.96f, 4.5f},
		{0.0f, -1.0f, -0.6f, -0.8f, 3.0f},
	};
	int k;

	cube_model();
	for (k = 0; k < 3; k++) {
		float mvp[16];
		int x, y, n = 0;

		mat_camera(mvp, cam[k][0], cam[k][1], cam[k][2], cam[k][3], cam[k][4]);
		mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
		for (y = 0; y < VH; y++) {
			for (x = 0; x < VW; x++) {
				mu_check(pixel_agrees(x, y));
				n += item_at(x, y) != 0;
			}
		}
		mu_check(n > 200);
		mu_check(guards_intact());
	}
}

/* A front-facing and a back-facing triangle side by side: with back faces
 * culled only the first is drawn; with them shown both are.  Both renders
 * equal their goldens. */
MU_TEST(raster_backface_cull_toggle)
{
	float mvp[16];
	int x, y, n[2][3];
	int pass;

	mat_pixels(mvp);
	mb_begin();
	mb_pos(4, 40, 0), mb_pos(28, 40, 0), mb_pos(16, 6, 0);  /* counter-clockwise */
	mb_pos(36, 40, 0), mb_pos(48, 6, 0), mb_pos(60, 40, 0); /* clockwise */
	mb_uv(0, 0), mb_uv(1, 0), mb_uv(0.5f, 1);
	mb_tri(0, 1, 2, 0, 1, 2, 0);
	mb_tri(3, 4, 5, 0, 2, 1, 0);
	mb_finish(1, 1, 8, 8);
	for (pass = 0; pass < 2; pass++) {
		if (pass == 1) {
			opts.flags |= OP_RASTER_BACKFACES;
		}
		mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
		memset(n[pass], 0, sizeof(n[pass]));
		for (y = 0; y < VH; y++) {
			for (x = 0; x < VW; x++) {
				mu_check(pixel_agrees(x, y));
				n[pass][item_at(x, y)]++;
			}
		}
		mu_assert_int_eq(0, golden_check(pass == 0 ? "raster_backface_culled"
												   : "raster_backface_shown"));
	}
	mu_check(n[0][1] > 100);
	mu_assert_int_eq(0, n[0][2]);
	mu_check(op_raster_plane(&ras, 1) != NULL);
	mu_assert_int_eq(n[0][1], n[1][1]);
	mu_check(n[1][2] > 100);
}

/* With nothing drawn the view is the gradient: row 0 the top colour, the
 * last row the bottom one, every channel of every row within rounding of
 * the straight line between them and monotonic. */
MU_TEST(raster_gradient_background_rows_interpolate_between_the_two_ends)
{
	float mvp[16];
	int x, y, h, ch;

	mat_identity(mvp);
	mu_assert_int_eq(0x87CEEB, (int)opts.grad_top);
	mu_assert_int_eq(0x0047AB, (int)opts.grad_bottom);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(0x87CEEB, (int)pix(0, 0));
	mu_assert_int_eq(0x0047AB, (int)pix(VW - 1, VH - 1));
	for (y = 0; y < VH; y++) {
		uint32_t c = pix(0, y);

		for (x = 0; x < VW; x++) {
			mu_assert_int_eq((int)c, (int)pix(x, y));
			mu_assert_int_eq(0, (int)item_at(x, y));
		}
		for (ch = 0; ch < 3; ch++) {
			int sh = 16 - ch * 8;
			double t0 = (opts.grad_top >> sh) & 0xff, b0 = (opts.grad_bottom >> sh) & 0xff;
			double want = t0 + (b0 - t0) * y / (VH - 1);
			int got = (int)((c >> sh) & 0xff);

			mu_check(fabs(got - want) <= 0.5 + 1e-9);
			if (y > 0) {
				int prev = (int)((pix(0, y - 1) >> sh) & 0xff);

				mu_check(b0 >= t0 ? got >= prev : got <= prev);
			}
		}
	}
	/* other ends, other heights */
	opts.grad_top = 0x000000u;
	opts.grad_bottom = 0xFF80FFu;
	for (h = 1; h <= 4; h++) {
		set_view(3, h);
		mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
		mu_assert_int_eq(0, (int)pix(2, 0));
		if (h > 1) {
			mu_assert_int_eq(0xFF80FF, (int)pix(2, h - 1));
		}
		mu_check(guards_intact());
	}
	mu_assert_int_eq(0x808080, (int)op_raster_gradient(0, 0xFFFFFF, 1, 3));
	mu_assert_int_eq(0x123456, (int)op_raster_gradient(0x123456, 0xFFFFFF, 0, 1));
}

/* The textured cube from a fixed camera, 64 x 48: equals the golden. */
MU_TEST(raster_cube_matches_golden)
{
	float mvp[16];
	int x, y;

	cube_model();
	mat_camera(mvp, 0.8f, 0.6f, 0.6f, -0.8f, 5.0f);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			mu_check(pixel_agrees(x, y));
		}
	}
	mu_assert_int_eq(0, golden_check("raster_cube"));
	mu_check(guards_intact());
}

/* The plane kept for each drawn triangle gives back, at a pixel's centre,
 * the texel the pixel recorded. */
MU_TEST(raster_keeps_triangle_planes_for_the_bake)
{
	float mvp[16];
	int x, y, n = 0;

	cube_model();
	mat_camera(mvp, 0.8f, 0.6f, 0.6f, -0.8f, 5.0f);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			const OpRasterPlane* p;
			double iw, u, v;

			if (item_at(x, y) == 0) {
				continue;
			}
			p = op_raster_plane(&ras, item_at(x, y) - 1);
			mu_check(p != NULL && p->valid);
			iw = op_plane_at(&p->inv_w, x, y);
			u = op_plane_at(&p->u_w, x, y) * (1.0 / iw);
			v = op_plane_at(&p->v_w, x, y) * (1.0 / iw);
			mu_assert_int_eq((int)floor(u) & 7, texel_x(x, y));
			mu_assert_int_eq((int)floor(v) & 7, texel_y(x, y));
			mu_check(fabs(iw - ras.depth[y * VW + x]) < 1e-5);
			n++;
		}
	}
	mu_check(n > 200);
	/* back faces were culled: they have no plane */
	n = 0;
	for (x = 0; x < (int)model.tri_count; x++) {
		n += op_raster_plane(&ras, (uint32_t)x) == NULL;
	}
	mu_check(n >= 4 && n <= 8);
	mu_check(op_raster_plane(&ras, model.tri_count) == NULL);
}

/* Flat faces: a material without a texture is its Kd colour, a face
 * without UVs is grey, a texture with no shadow copy yet is flat Kd, and
 * the shown slot falls back to Kd. */
MU_TEST(raster_flat_faces_show_kd_or_grey)
{
	float mvp[16];

	mat_pixels(mvp);
	mb_begin();
	mb_quad(op_v3(0, 24, 0), op_v3(32, 24, 0), op_v3(32, 0, 0), op_v3(0, 0, 0), 0);
	mb_quad(op_v3(32, 24, 0), op_v3(64, 24, 0), op_v3(64, 0, 0), op_v3(32, 0, 0), 1);
	mb_quad(op_v3(0, 48, 0), op_v3(32, 48, 0), op_v3(32, 24, 0), op_v3(0, 24, 0), 2);
	mb_quad(op_v3(32, 48, 0), op_v3(64, 48, 0), op_v3(64, 24, 0), op_v3(32, 24, 0), 1);
	mb_finish(3, 2, 4, 4);
	opts.flags |= OP_RASTER_BACKFACES;
	model.materials[1].texture[OP_SLOT_KD] = -1; /* flat Kd */
	model.materials[2].texture[OP_SLOT_KS] = 1;  /* a specular map */
	model.tris[6].t[0] = model.tris[6].t[1] = model.tris[6].t[2] = OP_NO_UV;
	model.tris[7].t[0] = model.tris[7].t[1] = model.tris[7].t[2] = OP_NO_UV;
	opts.slot = OP_SLOT_KS;
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	/* material 0 has no Ks: its Kd texture 0 */
	mu_assert_int_eq((int)tex_rgb(0, tex_index(0, texel_x(5, 5), texel_y(5, 5))),
					 (int)pix(5, 5));
	/* material 1: flat Kd (1, 0.5, 0) */
	mu_assert_int_eq(0xFF8000, (int)pix(40, 5));
	mu_assert_int_eq(OP_RASTER_NO_TEXEL, texel_x(40, 5));
	mu_check(item_at(40, 5) == 3 || item_at(40, 5) == 4);
	/* material 2 shows its specular map, texture 1 */
	mu_assert_int_eq((int)tex_rgb(1, tex_index(1, texel_x(5, 40), texel_y(5, 40))),
					 (int)pix(5, 40));
	/* no UVs: grey */
	mu_assert_int_eq(0x808080, (int)pix(40, 40));
	mu_assert_int_eq(OP_RASTER_NO_TEXEL, texel_y(40, 40));
	/* texture 0 without a shadow copy: material 0 goes flat */
	free(model.textures[0].pixels);
	model.textures[0].pixels = NULL;
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(0xFF8000, (int)pix(5, 5));
	mu_check(guards_intact());
}

/* Degenerate triangles, NaN and infinite coordinates, a triangle wholly
 * behind the eye, one through the eye, vertices enormously far off to the
 * side and bad indices are all skipped or drawn without a write outside
 * the view; the sound triangle among them is still drawn. */
MU_TEST(raster_survives_degenerate_nan_and_huge_coordinates)
{
	float mvp[16];
	const float qnan = (float)NAN, pinf = (float)INFINITY;
	int x, y, n = 0;

	mat_persp(mvp, 2.0f, (float)VW / (float)VH, 0.5f, 20.0f);
	mb_begin();
	mb_pos(-1, -1, -4), mb_pos(1, -1, -4), mb_pos(0, 1, -4); /* 0: sound */
	mb_pos(0, 0, -4), mb_pos(0, 0, -4), mb_pos(1, 1, -4);    /* 1: two corners equal */
	mb_pos(0, 0, -4), mb_pos(1, 1, -4), mb_pos(2, 2, -4);    /* 2: collinear */
	mb_pos(qnan, 0, -4), mb_pos(1, 0, -4), mb_pos(0, 1, -4);  /* 3: NaN */
	mb_pos(pinf, 0, -4), mb_pos(1, 0, -4), mb_pos(0, 1, -4);  /* 4: inf */
	mb_pos(-1, -1, 4), mb_pos(1, -1, 4), mb_pos(0, 1, 4);    /* 5: behind */
	mb_pos(-1, 0, 1), mb_pos(1, 0, 1), mb_pos(0, 0, -1);     /* 6: edge-on through the eye */
	mb_pos(-3e30f, -1, -3), mb_pos(3e30f, -1, -3), mb_pos(0, 3e30f, -3); /* 7: huge */
	mb_pos(-1, -1, -1e-30f), mb_pos(1, -1, -1e-30f), mb_pos(0, 1, -3);   /* 8: on the eye plane */
	mb_pos(-1e7f, -1e7f, 1e7f), mb_pos(1e7f, -1e7f, 1e7f), mb_pos(0, 1e7f, -1e7f); /* 9 */
	for (x = 0; x < 10; x++) {
		uint32_t b = (uint32_t)(x * 3);

		mb_tri(b, b + 1, b + 2, OP_NO_UV, OP_NO_UV, OP_NO_UV, 0);
	}
	mb_tri(0, 1, 1000, OP_NO_UV, OP_NO_UV, OP_NO_UV, 0); /* bad index */
	mb_tri(0, 1, 2, OP_NO_UV, OP_NO_UV, OP_NO_UV, 7);    /* bad material: grey */
	mb_finish(1, 0, 0, 0);
	model.tris[0].t[0] = 5000; /* a bad uv index: no UVs */

	for (y = 0; y < 2; y++) {
		opts.flags = y == 0 ? 0u : OP_RASTER_BACKFACES;
		mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
		mu_check(guards_intact());
		for (x = 0; x < VW * VH; x++) {
			mu_check(ras.item[x] <= model.tri_count);
			mu_check(ras.item[x] != 2 && ras.item[x] != 3 && ras.item[x] != 4 && ras.item[x] != 5 &&
					 ras.item[x] != 6 && ras.item[x] != 7 && ras.item[x] != 11);
			mu_check(ras.depth[x] >= 0.0f && ras.depth[x] == ras.depth[x]);
		}
	}
	/* the sound one, alone */
	mu_assert_int_eq(Success, render_one(mvp, 0));
	for (x = 0; x < VW * VH; x++) {
		n += ras.item[x] == 1;
	}
	mu_check(n > 50);
	/* a matrix of NaNs draws only the background */
	for (x = 0; x < 16; x++) {
		mvp[x] = qnan;
	}
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	for (x = 0; x < VW * VH; x++) {
		mu_assert_int_eq(0, (int)ras.item[x]);
	}
	mu_check(guards_intact());
}

/* Huge vertices that are clipped to the guard band still meet their
 * neighbours: a quad far larger than the view, split in two, covers every
 * pixel exactly once. */
MU_TEST(raster_huge_triangles_clipped_to_the_guard_band_stay_watertight)
{
	float mvp[16];
	int i, k;

	mat_persp(mvp, 2.0f, (float)VW / (float)VH, 0.5f, 20.0f);
	mb_begin();
	/* the diagonal 0-2 crosses the view near its centre */
	mb_pos(-1e6f, -1.1e6f, -3), mb_pos(1.3e6f, -1e6f, -3.5f), mb_pos(1e6f, 1.1e6f + 0.75f, -3.5f),
		mb_pos(-1.2e6f, 8e5f, -2.5f);
	mb_tri(0, 1, 2, OP_NO_UV, OP_NO_UV, OP_NO_UV, 0);
	mb_tri(0, 2, 3, OP_NO_UV, OP_NO_UV, OP_NO_UV, 0);
	mb_finish(1, 0, 0, 0);
	for (k = 0; k < 2; k++) {
		static unsigned char count[VW * VH];
		int covered = 0;

		memset(count, 0, sizeof(count));
		for (i = 0; i < 2; i++) {
			int j;

			mu_assert_int_eq(Success, render_one(mvp, (uint32_t)i));
			for (j = 0; j < VW * VH; j++) {
				count[j] += ras.item[j] != 0;
			}
		}
		for (i = 0; i < VW * VH; i++) {
			mu_check(count[i] <= 1);
			covered += count[i];
		}
		mu_assert_int_eq(VW * VH, covered);
		mu_check(guards_intact());
		/* and through the near plane: two corners behind the eye, the
		 * middle of the quad still in front of it */
		model.pos[0].z = 1.0f;
		model.pos[3].z = 0.5f;
	}
}

/* An empty view renders nothing and succeeds; a 1 x 1 view samples its
 * one pixel centre; a side beyond the limit is refused. */
MU_TEST(raster_handles_zero_and_one_pixel_views)
{
	float mvp[16];

	mat_pixels(mvp);
	mb_begin();
	mb_quad(op_v3(0, 48, 0), op_v3(64, 48, 0), op_v3(64, 0, 0), op_v3(0, 0, 0), 0);
	mb_finish(1, 1, 4, 4);
	opts.flags |= OP_RASTER_BACKFACES;
	set_view(0, 0);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_check(guards_intact());
	set_view(0, 5);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_check(guards_intact());
	set_view(1, 1);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_check(ras.w == 1 && ras.h == 1);
	mu_check(ras.item[0] == 1 || ras.item[0] == 2);
	mu_check(pixel_agrees(0, 0));
	mu_check(guards_intact());
	/* the pixel centre is (0.5, 0.5) of the 1 x 1 view: NDC (0, 0) */
	{
		float one[16];

		mat_identity(one);
		mb_begin();
		mb_pos(-0.25f, -0.25f, 0), mb_pos(0.25f, -0.25f, 0), mb_pos(0, 0.25f, 0);
		mb_tri(0, 1, 2, OP_NO_UV, OP_NO_UV, OP_NO_UV, 0);
		mb_finish(1, 0, 0, 0);
		mu_assert_int_eq(Success, op_raster_render(&ras, &model, one, &out, &opts));
		mu_assert_int_eq(1, (int)ras.item[0]);
		mu_assert_int_eq(0x808080, (int)px[0]);
	}
	set_view(VW, VH);
	out.width = OP_RASTER_MAX_SIDE + 1;
	out.height = 1;
	mu_assert_int_eq(Err_range, op_raster_render(&ras, &model, mvp, &out, &opts));
	set_view(VW, VH);
	out.pitch = VW - 1;
	mu_assert_int_eq(Err_bad_input, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_check(px[0] == GUARD);
}

/*----------------------------------------------------------------------------
 * Wireframe, vertex dots, parts, picking and isolate
 *--------------------------------------------------------------------------*/

#define HI_RGB 0x00FF00u /* an active colour no texture here shows */

static OpView view;

/* The pixel of model point (x, y, z) through mvp, as the rasterizer
 * projects it. */
static void project(const float* mvp, float x, float y, float z, int* px_, int* py_)
{
	double c[4];
	int row;

	for (row = 0; row < 4; row++) {
		c[row] = (double)mvp[row] * x + (double)mvp[4 + row] * y + (double)mvp[8 + row] * z +
				 (double)mvp[12 + row];
	}
	*px_ = (int)floor((c[0] / c[3] + 1.0) * (0.5 * (double)out.width));
	*py_ = (int)floor((1.0 - c[1] / c[3]) * (0.5 * (double)out.height));
}

/* A camera on +z looking down at the xy plane from 5 units. */
static void mat_front(float* mvp)
{
	mat_camera(mvp, 1.0f, 0.0f, 1.0f, 0.0f, 5.0f);
}

/* A small quad at z = 0.5 (part 0, material 0) in front of a larger one at
 * z = -0.5 (part 1, material 1) whose right and bottom edges and one
 * corner pass behind it. */
static void two_layer_model(void)
{
	mb_begin();
	mb.part = 0;
	mb_quad(op_v3(-0.5f, -0.5f, 0.5f), op_v3(0.5f, -0.5f, 0.5f), op_v3(0.5f, 0.5f, 0.5f),
			op_v3(-0.5f, 0.5f, 0.5f), 0);
	mb.part = 1;
	mb_quad(op_v3(-1.2f, -0.3f, -0.5f), op_v3(0.2f, -0.3f, -0.5f), op_v3(0.2f, 1.2f, -0.5f),
			op_v3(-1.2f, 1.2f, -0.5f), 1);
	mb_finish(2, 2, 8, 8);
}

/* Two quads side by side in the xy plane sharing the edge x = 0 (and its
 * positions): the left one part 0 with material 1, the right one part 1
 * with material 0. */
static void side_by_side_model(void)
{
	uint32_t p[6], u[4];
	int i;

	mb_begin();
	for (i = 0; i < 6; i++) {
		p[i] = mb_pos((float)(i % 3 - 1), i < 3 ? -1.0f : 1.0f, 0.0f);
	}
	u[0] = mb_uv(0, 0);
	u[1] = mb_uv(1, 0);
	u[2] = mb_uv(1, 1);
	u[3] = mb_uv(0, 1);
	mb.part = 0;
	mb_tri(p[0], p[1], p[4], u[0], u[1], u[2], 1);
	mb_tri(p[0], p[4], p[3], u[0], u[2], u[3], 1);
	mb.part = 1;
	mb_tri(p[1], p[2], p[5], u[0], u[1], u[2], 0);
	mb_tri(p[1], p[5], p[4], u[0], u[2], u[3], 0);
	mb_finish(2, 2, 8, 8);
}

/* The cube of cube_model with its corners shared between faces, as an OBJ
 * has them. */
static void shared_cube_model(void)
{
	static const int face[6][5] = {
		{0, 3, 2, 1, 0}, {4, 5, 6, 7, 1}, {0, 1, 5, 4, 0},
		{1, 2, 6, 5, 1}, {2, 3, 7, 6, 0}, {3, 0, 4, 7, 1},
	};
	int i;

	mb_begin();
	for (i = 0; i < 8; i++) {
		mb_pos((i == 1 || i == 2 || i == 5 || i == 6) ? 1.0f : -1.0f,
			   (i == 2 || i == 3 || i == 6 || i == 7) ? 1.0f : -1.0f, i >= 4 ? 1.0f : -1.0f);
	}
	mb_uv(0, 0);
	mb_uv(1, 0);
	mb_uv(1, 1);
	mb_uv(0, 1);
	for (i = 0; i < 6; i++) {
		const int* f = face[i];

		mb_tri((uint32_t)f[0], (uint32_t)f[1], (uint32_t)f[2], 0, 1, 2, f[4]);
		mb_tri((uint32_t)f[0], (uint32_t)f[2], (uint32_t)f[3], 0, 2, 3, f[4]);
	}
	mb_finish(2, 2, 8, 8);
}

static bool is_chrome(uint32_t c, const OpWireOpts* w)
{
	return c == w->wire_rgb || c == w->active_rgb || c == w->dot_rgb;
}

/* A quad's two triangles share their diagonal: 5 edges and 4 dots.  A third
 * triangle on that diagonal (an edge of three triangles) adds two edges and
 * a vertex; turned to face away, nothing. */
MU_TEST(wire_draws_each_shared_edge_once)
{
	float mvp[16];
	OpWireOpts w;
	uint32_t a, c, e;

	mat_front(mvp);
	op_raster_default_wire(&w);
	mb_begin();
	mb_quad(op_v3(-1, -1, 0), op_v3(1, -1, 0), op_v3(1, 1, 0), op_v3(-1, 1, 0), 0);
	mb_finish(1, 1, 8, 8);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	mu_assert_int_eq(5, (int)ras.wire_edges);
	mu_assert_int_eq(4, (int)ras.wire_dots);
	mu_assert_int_eq(5, (int)model.edge_count);

	/* a, c are the diagonal's ends (positions 0 and 2) */
	a = 0;
	c = 2;
	e = mb_pos(1.5f, 0.0f, 0.5f);
	mb_tri(a, e, c, 0, 1, 2, 0);
	mb_finish(1, 1, 8, 8);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	mu_assert_int_eq(7, (int)ras.wire_edges);
	mu_assert_int_eq(5, (int)ras.wire_dots);

	mb.nt--;
	mb_tri(c, e, a, 0, 1, 2, 0);
	mb_finish(1, 1, 8, 8);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	mu_assert_int_eq(5, (int)ras.wire_edges);
	mu_assert_int_eq(4, (int)ras.wire_dots);
	mu_assert_int_eq(7, (int)model.edge_count);
	mu_check(guards_intact());
}

/* The far quad's wire (in a colour of its own) shows around the near quad
 * and on no pixel the near quad covers; picture, items and texels equal
 * the golden.  The textured cube's hidden edges are not drawn either. */
MU_TEST(wire_is_hidden_behind_nearer_surfaces)
{
	float mvp[16];
	OpWireOpts w;
	int x, y, shown = 0;

	two_layer_model();
	mat_front(mvp);
	op_raster_default_wire(&w);
	w.dots = false;
	w.active_rgb = HI_RGB;
	w.part_kind = OP_PART_GROUP;
	w.part_ix = 1;
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			if (pix(x, y) == HI_RGB) {
				uint32_t it = item_at(x, y);

				mu_check(it == 0 || model.tris[it - 1].part == 1);
				shown++;
			}
		}
	}
	mu_check(shown > 20);
	mu_assert_int_eq(0, golden_check("wire_hidden"));

	shared_cube_model();
	mat_camera(mvp, 0.8f, 0.6f, 0.6f, -0.8f, 5.0f);
	op_raster_default_wire(&w);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	/* three faces seen: 3 x 5 edges, 3 of them shared; 7 corners */
	mu_assert_int_eq(12, (int)ras.wire_edges);
	mu_assert_int_eq(7, (int)ras.wire_dots);
	mu_assert_int_eq(0, golden_check("wire_cube"));
	mu_check(guards_intact());
}

/* Dots are 3 x 3 in the dot colour on visible vertices; the far quad's
 * corner behind the near quad has none, the texture shows there. */
MU_TEST(vertex_dots_are_red_and_z_tested)
{
	float mvp[16];
	OpWireOpts w;
	int x, y, dx, dy;

	two_layer_model();
	mat_front(mvp);
	op_raster_default_wire(&w);
	mu_check(w.dots);
	mu_assert_int_eq(0xFF0000, (int)w.dot_rgb);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	/* the far quad's top-left corner, in the open */
	project(mvp, -1.2f, 1.2f, -0.5f, &x, &y);
	for (dy = -1; dy <= 1; dy++) {
		for (dx = -1; dx <= 1; dx++) {
			mu_assert_int_eq(0xFF0000, (int)pix(x + dx, y + dy));
		}
	}
	/* the near quad's corners */
	project(mvp, 0.5f, 0.5f, 0.5f, &x, &y);
	mu_assert_int_eq(0xFF0000, (int)pix(x, y));
	project(mvp, -0.5f, -0.5f, 0.5f, &x, &y);
	mu_assert_int_eq(0xFF0000, (int)pix(x, y));
	/* the far quad's bottom-right corner, behind the near quad */
	project(mvp, 0.2f, -0.3f, -0.5f, &x, &y);
	mu_check(item_at(x, y) >= 1 && item_at(x, y) <= 2);
	for (dy = -1; dy <= 1; dy++) {
		for (dx = -1; dx <= 1; dx++) {
			mu_check(pix(x + dx, y + dy) != 0xFF0000u);
		}
	}
	mu_check(pixel_agrees(x, y));
	mu_assert_int_eq(7, (int)ras.wire_dots); /* of 8 */
	mu_assert_int_eq(0, golden_check("wire_dots"));
	mu_check(guards_intact());
}

/* Drawing the wireframe writes only wire and dot pixels: depth, items and
 * texels are what the render left. */
MU_TEST(wire_never_changes_item_or_texel_buffers)
{
	float mvp[16];
	OpWireOpts w;
	size_t n = (size_t)VW * VH;
	float* depth = (float*)malloc(n * sizeof(float));
	uint32_t* item = (uint32_t*)malloc(n * sizeof(uint32_t));
	uint16_t* texel = (uint16_t*)malloc(n * 2 * sizeof(uint16_t));
	uint32_t* pic = (uint32_t*)malloc(sizeof(px));
	int x, y, changed = 0;

	shared_cube_model();
	mat_camera(mvp, 0.8f, 0.6f, 0.6f, -0.8f, 5.0f);
	op_raster_default_wire(&w);
	w.part_kind = OP_PART_MATERIAL;
	w.part_ix = 1;
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	memcpy(depth, ras.depth, n * sizeof(float));
	memcpy(item, ras.item, n * sizeof(uint32_t));
	memcpy(texel, ras.texel, n * 2 * sizeof(uint16_t));
	memcpy(pic, px, sizeof(px));
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	mu_check(memcmp(depth, ras.depth, n * sizeof(float)) == 0);
	mu_check(memcmp(item, ras.item, n * sizeof(uint32_t)) == 0);
	mu_check(memcmp(texel, ras.texel, n * 2 * sizeof(uint16_t)) == 0);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			if (pix(x, y) != pic[y * VP + x]) {
				mu_check(is_chrome(pix(x, y), &w));
				changed++;
			}
		}
	}
	mu_check(changed > 50);
	mu_check(guards_intact());
	free(depth);
	free(item);
	free(texel);
	free(pic);
}

/* With the right quad (part 1, material 0) active, its edges, the shared
 * one included, are in the highlight colour and the left quad's outer
 * edge in the wire colour; the active part follows the view's
 * ObjSetActivePart and its colour option. */
MU_TEST(active_part_edges_use_the_highlight_colour)
{
	float mvp[16];
	OpWireOpts w;
	int xl, xm, xr, y, y2, kind;

	side_by_side_model();
	mat_front(mvp);
	project(mvp, -1, 0, 0, &xl, &y);
	project(mvp, 0, 0, 0, &xm, &y2);
	project(mvp, 1, 0, 0, &xr, &y2);
	op_view_init(&view);
	mu_check(op_view_get_option(&view, OBJ_OPT_ACTIVE_WIRE_RGB) == (double)0xFFFFFF);
	for (kind = OBJ_PART_GROUP; kind <= OBJ_PART_MATERIAL; kind++) {
		mu_check(op_view_set_active_part(&view, &model, kind, kind == OBJ_PART_GROUP ? 1 : 0));
		op_view_wire_opts(&view, &w);
		mu_assert_int_eq(0xDCDCDC, (int)w.wire_rgb);
		mu_assert_int_eq(0xFFFFFF, (int)w.active_rgb);
		set_view(VW, VH);
		mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
		mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
		mu_assert_int_eq(0xDCDCDC, (int)pix(xl, y));
		mu_assert_int_eq(0xFFFFFF, (int)pix(xm, y));
		mu_assert_int_eq(0xFFFFFF, (int)pix(xr, y));
		mu_assert_int_eq(9, (int)ras.wire_edges);
	}
	/* the colour is an option; none active: all in the wire colour */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_ACTIVE_WIRE_RGB, (double)HI_RGB));
	op_view_wire_opts(&view, &w);
	mu_assert_int_eq((int)HI_RGB, (int)w.active_rgb);
	mu_check(op_view_set_active_part(&view, &model, OBJ_PART_GROUP, -1));
	mu_check(!op_view_set_active_part(&view, &model, OBJ_PART_GROUP, 2));
	mu_check(!op_view_set_active_part(&view, &model, 7, 0));
	op_view_wire_opts(&view, &w);
	mu_assert_int_eq(-1, w.part_ix);
	set_view(VW, VH);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	mu_assert_int_eq(0xDCDCDC, (int)pix(xm, y));
	mu_assert_int_eq(0xDCDCDC, (int)pix(xr, y));
}

/* The part under a pixel of the last render, by group and by material;
 * -1 on the background, outside the view, with an unknown kind and with
 * no render. */
MU_TEST(pick_returns_group_and_material_under_a_pixel_and_minus_one_on_background)
{
	float mvp[16];
	int xl, xr, y, y2;

	side_by_side_model();
	mat_front(mvp);
	project(mvp, -0.8f, -0.5f, 0, &xl, &y);
	project(mvp, 0.8f, -0.5f, 0, &xr, &y2);
	op_view_init(&view);
	mu_assert_int_eq(-1, op_view_pick(&view, &model, xl, y, OBJ_PART_GROUP));
	view.raster = &ras;
	mu_assert_int_eq(-1, op_view_pick(&view, &model, xl, y, OBJ_PART_GROUP));
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(0, op_view_pick(&view, &model, xl, y, OBJ_PART_GROUP));
	mu_assert_int_eq(1, op_view_pick(&view, &model, xr, y, OBJ_PART_GROUP));
	mu_assert_int_eq(1, op_view_pick(&view, &model, xl, y, OBJ_PART_MATERIAL));
	mu_assert_int_eq(0, op_view_pick(&view, &model, xr, y, OBJ_PART_MATERIAL));
	mu_assert_int_eq(-1, op_view_pick(&view, &model, xl, y, OBJ_PICK_TEXTURE + 1));
	mu_assert_int_eq(-1, op_view_pick(&view, &model, 0, 0, OBJ_PART_GROUP));
	mu_assert_int_eq(-1, op_view_pick(&view, &model, 0, 0, OBJ_PART_MATERIAL));
	mu_assert_int_eq(-1, op_view_pick(&view, &model, -1, y, OBJ_PART_GROUP));
	mu_assert_int_eq(-1, op_view_pick(&view, &model, VW, y, OBJ_PART_GROUP));
	mu_assert_int_eq(-1, op_view_pick(&view, &model, xl, VH, OBJ_PART_GROUP));
	/* wires are not in the item buffer: a pixel on one picks the surface */
	{
		OpWireOpts w;
		int xm, ym;

		project(mvp, 0, -0.5f, 0, &xm, &ym);
		op_raster_default_wire(&w);
		mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
		mu_assert_int_eq(0xDCDCDC, (int)pix(xm, ym));
		mu_check(op_view_pick(&view, &model, xm, ym, OBJ_PART_GROUP) >= 0);
	}
}

/* Isolate with the left quad active: the right quad is not in the picture,
 * the item buffer or the wireframe, and cannot be picked; without an
 * active part, or with isolate off, both are drawn. */
MU_TEST(isolate_removes_other_parts_from_direct_and_item_buffer)
{
	float mvp[16];
	OpWireOpts w;
	int xl, xr, xe, y, y2, x, yy;

	side_by_side_model();
	mat_front(mvp);
	project(mvp, -0.8f, -0.5f, 0, &xl, &y);
	project(mvp, 0.8f, -0.5f, 0, &xr, &y2);
	project(mvp, 1, -0.5f, 0, &xe, &y2);
	op_view_init(&view);
	view.raster = &ras;
	mu_check(op_view_get_option(&view, OBJ_OPT_ISOLATE) == 0.0);
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_ISOLATE, 1.0));
	mu_check(op_view_get_option(&view, OBJ_OPT_ISOLATE) == 1.0);
	/* no active part: everything */
	op_view_raster_opts(&view, &model, &opts);
	mu_assert_int_eq(0, (int)(opts.flags & OP_RASTER_ISOLATE));

	mu_check(op_view_set_active_part(&view, &model, OBJ_PART_GROUP, 0));
	op_view_raster_opts(&view, &model, &opts);
	mu_check((opts.flags & OP_RASTER_ISOLATE) != 0);
	op_view_wire_opts(&view, &w);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	for (yy = 0; yy < VH; yy++) {
		for (x = 0; x < VW; x++) {
			uint32_t it = item_at(x, yy);

			mu_check(it == 0 || model.tris[it - 1].part == 0);
		}
	}
	mu_assert_int_eq(0, op_view_pick(&view, &model, xl, y, OBJ_PART_GROUP));
	mu_assert_int_eq(-1, op_view_pick(&view, &model, xr, y, OBJ_PART_GROUP));
	mu_assert_int_eq(0, (int)item_at(xr, y));
	mu_check(pix(xr, y) == op_raster_gradient(opts.grad_top, opts.grad_bottom, y, VH));
	mu_check(pix(xe, y) == op_raster_gradient(opts.grad_top, opts.grad_bottom, y, VH));
	mu_assert_int_eq(5, (int)ras.wire_edges);

	/* isolate by material: the left quad is material 1 */
	mu_check(op_view_set_active_part(&view, &model, OBJ_PART_MATERIAL, 0));
	op_view_raster_opts(&view, &model, &opts);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(-1, op_view_pick(&view, &model, xl, y, OBJ_PART_MATERIAL));
	mu_assert_int_eq(0, op_view_pick(&view, &model, xr, y, OBJ_PART_MATERIAL));

	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_ISOLATE, 0.0));
	op_view_raster_opts(&view, &model, &opts);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(0, op_view_pick(&view, &model, xl, y, OBJ_PART_GROUP));
	mu_assert_int_eq(1, op_view_pick(&view, &model, xr, y, OBJ_PART_GROUP));
}

/* Edges through the near plane are cut at it, ends far off the view are
 * clipped to it, and NaN or huge corners draw nothing: no write leaves
 * the view.  Before any render, or after the model changed, nothing is
 * drawn. */
MU_TEST(wire_survives_near_clip_and_huge_coordinates)
{
	float mvp[16];
	OpWireOpts w;
	uint32_t a, b, c;

	mat_front(mvp);
	op_raster_default_wire(&w);
	mb_begin();
	mb_finish(1, 1, 8, 8);
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	mu_assert_int_eq(0, (int)ras.wire_edges);
	mb_begin();
	/* a floor from in front of the eye (z = 5) to behind it */
	mb_quad(op_v3(-1, -1, -1), op_v3(-1, -1, 9), op_v3(1, -1, 9), op_v3(1, -1, -1), 0);
	/* huge and NaN corners */
	a = mb_pos(-1e30f, 0, 0);
	b = mb_pos(1e30f, 0.5f, 0);
	c = mb_pos(0, 1e30f, 0);
	mb_tri(a, b, c, 0, 1, 2, 0);
	a = mb_pos(NAN, 0, 0);
	mb_tri(a, b, c, 0, 1, 2, 0);
	mb_finish(1, 1, 8, 8);
	mu_assert_int_eq(Success, op_raster_render(&ras, &model, mvp, &out, &opts));
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	mu_check(ras.wire_edges >= 3);
	mu_check(guards_intact());
	/* a model that is not the one rendered: nothing */
	mb.nt--;
	mb_finish(1, 1, 8, 8);
	mu_assert_int_eq(Success, op_raster_wire(&ras, &model, &out, &w));
	mu_assert_int_eq(0, (int)ras.wire_edges);
	mu_assert_int_eq(Err_bad_input, op_raster_wire(&ras, &model, &out, NULL));
}

/* The proxy view through op_view_render: rendered clean, the picture is the
 * one with the wire option off; not clean, it has wires and dots, which
 * are the only pixels that differ. */
MU_TEST(render_clean_has_no_wire_or_dots_in_direct)
{
	OpSphere scene;
	OpWireOpts w;
	uint32_t* clean = (uint32_t*)malloc(sizeof(px));
	uint32_t* bare = (uint32_t*)malloc(sizeof(px));
	int x, y, chrome = 0, dots = 0;

	shared_cube_model();
	op_view_init(&view);
	view.raster = &ras;
	op_view_scene_sphere(&view, &model, &scene);
	mu_check(op_camera_frame(&view.camera, &scene, scene.r, VW, VH));
	op_view_wire_opts(&view, &w);

	op_view_render(&view, &model, SMODE_VIEW_PROXY, &out, NULL, SMODE_RENDER_CLEAN);
	memcpy(clean, px, sizeof(px));
	mu_assert_int_eq(0, (int)ras.wire_edges);
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_WIRE, 0.0));
	op_view_render(&view, &model, SMODE_VIEW_PROXY, &out, NULL, 0);
	memcpy(bare, px, sizeof(px));
	mu_check(memcmp(clean, bare, sizeof(px)) == 0);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			mu_check(!is_chrome(pix(x, y), &w));
		}
	}
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_WIRE, 1.0));
	op_view_render(&view, &model, SMODE_VIEW_PROXY, &out, NULL, 0);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			if (pix(x, y) != bare[y * VP + x]) {
				mu_check(is_chrome(pix(x, y), &w));
				chrome++;
				dots += pix(x, y) == w.dot_rgb;
			}
		}
	}
	mu_check(chrome > 50);
	mu_check(dots >= 9);
	mu_check(guards_intact());
	free(clean);
	free(bare);
}

MU_TEST_SUITE(raster_suite)
{
	MU_SUITE_CONFIGURE(&raster_setup, &raster_teardown);
	MU_RUN_TEST(raster_two_triangles_sharing_an_edge_cover_each_pixel_exactly_once);
	MU_RUN_TEST(raster_nearer_triangle_wins_regardless_of_draw_order);
	MU_RUN_TEST(raster_near_plane_clip_matches_golden);
	MU_RUN_TEST(raster_perspective_per_pixel_matches_analytic_reference);
	MU_RUN_TEST(raster_affine_mode_differs_from_perspective_on_a_tilted_quad);
	MU_RUN_TEST(raster_index_0_is_discarded_only_when_alpha_is_on);
	MU_RUN_TEST(raster_two_textures_with_different_palettes_are_both_exact);
	MU_RUN_TEST(raster_item_and_texel_buffers_agree_with_direct);
	MU_RUN_TEST(raster_backface_cull_toggle);
	MU_RUN_TEST(raster_gradient_background_rows_interpolate_between_the_two_ends);
	MU_RUN_TEST(raster_cube_matches_golden);
	MU_RUN_TEST(raster_keeps_triangle_planes_for_the_bake);
	MU_RUN_TEST(raster_flat_faces_show_kd_or_grey);
	MU_RUN_TEST(raster_survives_degenerate_nan_and_huge_coordinates);
	MU_RUN_TEST(raster_huge_triangles_clipped_to_the_guard_band_stay_watertight);
	MU_RUN_TEST(raster_handles_zero_and_one_pixel_views);
	MU_RUN_TEST(wire_draws_each_shared_edge_once);
	MU_RUN_TEST(wire_is_hidden_behind_nearer_surfaces);
	MU_RUN_TEST(vertex_dots_are_red_and_z_tested);
	MU_RUN_TEST(wire_never_changes_item_or_texel_buffers);
	MU_RUN_TEST(active_part_edges_use_the_highlight_colour);
	MU_RUN_TEST(pick_returns_group_and_material_under_a_pixel_and_minus_one_on_background);
	MU_RUN_TEST(isolate_removes_other_parts_from_direct_and_item_buffer);
	MU_RUN_TEST(render_clean_has_no_wire_or_dots_in_direct);
	MU_RUN_TEST(wire_survives_near_clip_and_huge_coordinates);
}

int test_raster_run(void)
{
	MU_RUN_SUITE(raster_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
