/* test_view.c - the texture view's picture (op_view.c): the active texture
 * through its own colours at the view's zoom and pan, the surround, the UV
 * wires and vertex dots; and, through the module's ops on a fake view
 * service, the shadow copies kept from real frames (Rcel bytemaps) as the
 * host reports pencel and frame changes. */
#include "minunit.h"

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

#include "cmap.h"
#include "op_fixture.h"
#include "op_model.h"
#include "op_module.h"
#include "op_view.h"
#include "rastcall.h"
#include "rcel.h"
#include "smode.h"

#ifndef OBJPAINT_TEST_DIR
#define OBJPAINT_TEST_DIR "objpaint_test_files"
#endif

int test_view_run(void);

#define DIR_ OBJPAINT_TEST_DIR "/view"

static const char* at(const char* rel)
{
	static char buf[4][1024];
	static int next;
	char* b = buf[next];

	next = (next + 1) % 4;
	snprintf(b, sizeof(buf[0]), "%s/%s", DIR_, rel);
	return b;
}

static OpModel model;
static OpView view;

/* The view's picture: VW x VH, pitch VP, with a guard column. */
#define VW 48
#define VH 40
#define VP (VW + 1)
#define GUARD 0xdeadbeefu
static uint32_t px[VP * VH];
static AniModeDirect out;

static void clear_px(void)
{
	int i;

	for (i = 0; i < VP * VH; i++) {
		px[i] = GUARD;
	}
	out.pixels = px;
	out.pitch = VP;
	out.width = VW;
	out.height = VH;
}

static uint32_t pix(int x, int y)
{
	return px[y * VP + x];
}

static AniModeTexXform xform(int scale, int src_x, int src_y, int box_x, int box_y, int box_w,
							 int box_h)
{
	AniModeTexXform tx;

	tx.scale = scale;
	tx.src_x = src_x;
	tx.src_y = src_y;
	tx.box_x = box_x;
	tx.box_y = box_y;
	tx.box_w = box_w;
	tx.box_h = box_h;
	tx.tex_w = model.tex_w;
	tx.tex_h = model.tex_h;
	return tx;
}

static void view_setup(void)
{
	make_dir_raw(OBJPAINT_TEST_DIR);
	make_dir_raw(DIR_);
	op_model_init(&model);
	op_view_init(&view);
	clear_px();
}

static void view_teardown(void)
{
	op_model_free(&model);
}

/* Texel (x, y) of a pattern texture: a distinct index per texel. */
static uint8_t pattern(int x, int y)
{
	return (uint8_t)((x * 7 + y * 13) & 0xff);
}

/* Palette entry i of the pattern: distinct colours, none the wire's, dot's
 * or surround's. */
static uint32_t pattern_rgb(int i)
{
	return ((uint32_t)i << 16) | ((uint32_t)(255 - i) << 8) | (uint32_t)((i * 3) & 0xff) |
		   0x010000u;
}

/* Fill texture ix's shadow with the pattern (shifted by shift) and its
 * palette. */
static void fill_texture(int ix, int shift)
{
	uint8_t pal[256][3];
	uint8_t* p;
	int x, y, i;

	p = (uint8_t*)malloc((size_t)model.tex_w * (size_t)model.tex_h);
	for (y = 0; y < model.tex_h; y++) {
		for (x = 0; x < model.tex_w; x++) {
			p[y * model.tex_w + x] = (uint8_t)(pattern(x, y) + shift);
		}
	}
	for (i = 0; i < 256; i++) {
		uint32_t c = pattern_rgb(i);

		pal[i][0] = (uint8_t)(c >> 16);
		pal[i][1] = (uint8_t)(c >> 8);
		pal[i][2] = (uint8_t)c;
	}
	op_model_sync_texture(&model, ix, p, model.tex_w, model.tex_h, (const uint8_t (*)[3])pal);
	free(p);
}

/* tri.obj: triangle A with UVs (0.25, 0.75) (0.75, 0.75) (0.25, 0.25), which
 * on a 16 x 16 texture are texels (4, 4) (12, 4) (4, 12); triangle B, with
 * no map, at the bottom right.  A's map_Kd is a 16 x 16 TGA. */
static void tri_model(void)
{
	op_fixture_tga(at("t.tga"), 16, 16);
	op_fixture_text(at("tri.obj"),
					"mtllib tri.mtl\n"
					"v 0 0 0\nv 1 0 0\nv 0 1 0\n"
					"vt 0.25 0.75\nvt 0.75 0.75\nvt 0.25 0.25\n"
					"vt 0.8125 0.0625\nvt 0.9375 0.0625\nvt 0.9375 0.1875\n"
					"usemtl A\nf 1/1 2/2 3/3\n"
					"usemtl B\nf 1/4 2/5 3/6\n");
	op_fixture_text(at("tri.mtl"), "newmtl A\nmap_Kd t.tga\nnewmtl B\nKd 0 1 0\n");
	op_model_load(&model, at("tri.obj"));
	op_model_probe_textures(&model);
	op_model_settle_texture_size(&model);
	fill_texture(0, 0);
	view.active = 0;
}

/* The texture's colour at texel x, y of texture ix. */
static uint32_t texel_rgb(int ix, int x, int y)
{
	const OpTexture* t = &model.textures[ix];

	return t->rgb[t->pixels[y * model.tex_w + x]];
}

/*----------------------------------------------------------------------------
 * Unit
 *--------------------------------------------------------------------------*/

MU_TEST(texture_view_pan_and_zoom_follow_the_transform)
{
	AniModeTexXform tx;
	int x, y, n_tex = 0;

	tri_model();
	mu_assert_int_eq(16, model.tex_w);
	view.wire = false;

	/* scale 3 from texel (2, 1), the box at (5, 4) of 36 x 33 */
	tx = xform(3, 2, 1, 5, 4, 36, 33);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			if (x >= 5 && x < 41 && y >= 4 && y < 37) {
				int texx = 2 + (x - 5) / 3, texy = 1 + (y - 4) / 3;

				mu_check(pix(x, y) == texel_rgb(0, texx, texy));
				n_tex++;
			} else {
				mu_check(pix(x, y) == OP_SURROUND_RGB);
			}
		}
		mu_check(px[y * VP + VW] == GUARD);
	}
	mu_assert_int_eq(36 * 33, n_tex);

	/* scale 1, the whole texture centred */
	clear_px();
	tx = xform(1, 0, 0, 16, 12, 16, 16);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(16, 12) == texel_rgb(0, 0, 0));
	mu_check(pix(31, 27) == texel_rgb(0, 15, 15));
	mu_check(pix(20, 13) == texel_rgb(0, 4, 1));
	mu_check(pix(15, 12) == OP_SURROUND_RGB);
	mu_check(pix(32, 27) == OP_SURROUND_RGB);
	mu_check(pix(16, 28) == OP_SURROUND_RGB);

	/* panned to the far edge at scale 4: texels past the texture are the
	 * surround even inside the box */
	clear_px();
	tx = xform(4, 6, 8, 0, 0, VW, VH);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(0, 0) == texel_rgb(0, 6, 8));
	mu_check(pix(39, 31) == texel_rgb(0, 15, 15));
	mu_check(pix(40, 0) == OP_SURROUND_RGB);
	mu_check(pix(0, 32) == OP_SURROUND_RGB);

	/* with no active texture the whole view is the surround */
	clear_px();
	view.active = -1;
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(0, 0) == OP_SURROUND_RGB && pix(20, 20) == OP_SURROUND_RGB);
	/* nor does a bad transform write outside the picture */
	clear_px();
	view.active = 0;
	tx = xform(2, 0, 0, -10, -10, VW + 50, VH + 50);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	for (y = 0; y < VH; y++) {
		mu_check(px[y * VP + VW] == GUARD);
	}
	tx.scale = 0;
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(0, 0) == OP_SURROUND_RGB);
}

MU_TEST(uv_wire_edges_land_on_scaled_uv_coordinates)
{
	AniModeTexXform tx;
	int i;

	tri_model();
	/* scale 2 from texel 0, 0: the corners at view (8, 8) (24, 8) (8, 24) */
	tx = xform(2, 0, 0, 0, 0, 32, 32);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	for (i = 8; i <= 24; i++) {
		mu_check(pix(i, 8) == OP_WIRE_RGB); /* v = 0.75 */
		mu_check(pix(8, i) == OP_WIRE_RGB); /* u = 0.25 */
	}
	mu_check(pix(16, 16) == OP_WIRE_RGB); /* the diagonal */
	mu_check(pix(12, 20) == OP_WIRE_RGB);
	mu_check(pix(25, 8) == texel_rgb(0, 12, 4));
	mu_check(pix(8, 25) == texel_rgb(0, 4, 12));
	mu_check(pix(7, 12) == texel_rgb(0, 3, 6));
	mu_check(pix(12, 12) == texel_rgb(0, 6, 6)); /* inside */
	mu_check(pix(9, 9) == texel_rgb(0, 4, 4));
	/* B does not use the texture: no wire at its corner, texel (13, 15) */
	mu_check(pix(26, 30) == texel_rgb(0, 13, 15));
	mu_check(pix(28, 30) == texel_rgb(0, 14, 15));

	/* panned by (2, 1) texels and placed at (5, 3): moved by the same */
	clear_px();
	tx = xform(2, 2, 1, 5, 3, 28, 30);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	for (i = 0; i <= 16; i++) {
		mu_check(pix(9 + i, 9) == OP_WIRE_RGB);
		mu_check(pix(9, 9 + i) == OP_WIRE_RGB);
	}
	mu_check(pix(10, 10) == texel_rgb(0, 4, 4));

	/* the wire colour is an option */
	clear_px();
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_WIRE_RGB, (double)0x123456));
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(9, 9) == 0x123456u);
	mu_check(pix(13, 9) == 0x123456u);
}

/* The UV wire of the active part's triangles is in the highlight colour;
 * of any other part's, in the wire colour. */
MU_TEST(uv_wire_of_the_active_part_uses_the_highlight_colour)
{
	AniModeTexXform tx;

	tri_model();
	tx = xform(2, 0, 0, 0, 0, 32, 32);
	mu_check(op_view_set_active_part(&view, &model, OBJ_PART_MATERIAL, 0));
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(16, 16) == OP_ACTIVE_WIRE_RGB);
	mu_check(pix(8, 12) == OP_ACTIVE_WIRE_RGB);
	mu_check(op_view_set_active_part(&view, &model, OBJ_PART_GROUP, 0));
	clear_px();
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(16, 16) == OP_ACTIVE_WIRE_RGB);
	/* B is active: A's wire is the normal one */
	mu_check(op_view_set_active_part(&view, &model, OBJ_PART_MATERIAL, 1));
	clear_px();
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(16, 16) == OP_WIRE_RGB);
	mu_check(pix(8, 12) == OP_WIRE_RGB);
	/* dots stay the dot colour */
	mu_check(op_view_set_active_part(&view, &model, OBJ_PART_MATERIAL, 0));
	clear_px();
	tx = xform(4, 0, 0, 0, 0, 48, 40);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(16, 16) == OP_DOT_RGB);
	mu_check(pix(24, 16) == OP_ACTIVE_WIRE_RGB);
}

MU_TEST(vertex_dots_appear_only_at_zoom_4_and_above)
{
	AniModeTexXform tx;
	int dx, dy, dots = 0, s;

	tri_model();
	/* scale 2, 3: wires but no dots */
	for (s = 2; s <= 3; s++) {
		clear_px();
		tx = xform(s, 0, 0, 0, 0, VW, VH);
		op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
		mu_check(pix(4 * s, 4 * s) == OP_WIRE_RGB);
		for (dy = 0; dy < VH; dy++) {
			for (dx = 0; dx < VW; dx++) {
				dots += pix(dx, dy) == OP_DOT_RGB;
			}
		}
	}
	mu_assert_int_eq(0, dots);

	/* scale 4: a 3 x 3 dot centred on each corner, (16, 16) (48, 16) clipped
	 * away, (16, 48) out of view; corner (16, 16) */
	clear_px();
	tx = xform(4, 0, 0, 0, 0, VW, VH);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	for (dy = -1; dy <= 1; dy++) {
		for (dx = -1; dx <= 1; dx++) {
			mu_check(pix(16 + dx, 16 + dy) == OP_DOT_RGB);
		}
	}
	mu_check(pix(14, 16) != OP_DOT_RGB);
	mu_check(pix(16, 18) != OP_DOT_RGB);
	mu_check(pix(18, 16) == OP_WIRE_RGB);
	mu_check(pix(19, 19) == texel_rgb(0, 4, 4));
	/* panned so (12, 4) is in view at (16, 16), and a new dot colour */
	clear_px();
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_DOT_RGB, (double)0x00ff00));
	tx = xform(4, 8, 0, 0, 0, VW, VH);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(16, 16) == 0x00ff00u);
	mu_check(pix(15, 17) == 0x00ff00u);
	mu_check(pix(15, 15) == 0x00ff00u);
	/* scale 16: still 3 x 3 */
	clear_px();
	tx = xform(16, 3, 3, 0, 0, VW, VH);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(16, 16) == 0x00ff00u);
	mu_check(pix(18, 18) != 0x00ff00u);
}

MU_TEST(render_clean_draws_no_wire_or_dots)
{
	AniModeTexXform tx;
	int x, y;

	tri_model();
	tx = xform(4, 0, 0, 0, 0, VW, VH);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, SMODE_RENDER_CLEAN);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			mu_check(pix(x, y) == texel_rgb(0, x / 4, y / 4));
		}
	}
	/* the wire option off does the same */
	clear_px();
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_WIRE, 0.0));
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			mu_check(pix(x, y) == texel_rgb(0, x / 4, y / 4));
		}
	}
	/* and back on */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_WIRE, 1.0));
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(16, 16) == OP_DOT_RGB);
	mu_check(pix(24, 16) == OP_WIRE_RGB);
}

MU_TEST(view_options_have_the_design_defaults_and_refuse_bad_values)
{
	AniModeTexXform tx;

	mu_check(op_view_get_option(&view, OBJ_OPT_WIRE) == 1.0);
	mu_check(op_view_get_option(&view, OBJ_OPT_WIRE_RGB) == (double)0xDCDCDC);
	mu_check(op_view_get_option(&view, OBJ_OPT_DOT_RGB) == (double)0xFF0000);
	mu_check(op_view_get_option(&view, OBJ_OPT_SURROUND_RGB) == (double)SMODE_SURROUND_RGB);
	mu_check(op_view_get_option(&view, 99) == -1.0);
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, 99, 1.0));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_DOT_RGB, -1.0));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_DOT_RGB, 16777216.0));
	mu_check(op_view_get_option(&view, OBJ_OPT_DOT_RGB) == (double)0xFF0000);
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_SURROUND_RGB, (double)0x0a0b0c));
	mu_check(op_view_get_option(&view, OBJ_OPT_SURROUND_RGB) == (double)0x0a0b0c);
	tri_model();
	tx = xform(1, 0, 0, 0, 0, 16, 16);
	op_view_render(&view, &model, SMODE_VIEW_TEXTURE, &out, &tx, 0);
	mu_check(pix(20, 20) == 0x0a0b0cu);
	/* the proxy view with no raster is the surround */
	clear_px();
	op_view_render(&view, &model, SMODE_VIEW_PROXY, &out, NULL, 0);
	mu_check(pix(0, 0) == 0x0a0b0cu && pix(VW - 1, VH - 1) == 0x0a0b0cu);
	mu_check(px[VW] == GUARD);
}

/*----------------------------------------------------------------------------
 * The brush ring's footprint, on a hand-made render: tri 0 sampled the
 * active texture 0, tri 1 texture 1 (another material), tri 2 is flat.
 * The three triangles are one front face with UVs, and the glancing test
 * is off: the render has no projection to cast view rays from.  The
 * footprint against the paint mask of real renders is in test_paint.c.
 *--------------------------------------------------------------------------*/

#define FW 40
#define FH 30
static OpRaster foot_r;
static uint32_t foot_item[FW * FH];
static uint16_t foot_texel[FW * FH * 2];
static OpRasterPlane foot_planes[3];

/* Every pixel tri 0; x >= split shows item (0 for the background). */
static void foot_render(int split, uint32_t item)
{
	int x, y;

	memset(&foot_r, 0, sizeof(foot_r));
	foot_r.w = FW;
	foot_r.h = FH;
	foot_r.item = foot_item;
	foot_r.texel = foot_texel;
	foot_r.planes = foot_planes;
	foot_r.plane_count = 3;
	memset(foot_planes, 0, sizeof(foot_planes));
	foot_planes[0].valid = foot_planes[1].valid = foot_planes[2].valid = true;
	foot_planes[0].texture = 0;
	foot_planes[1].texture = 1;
	foot_planes[2].texture = -1;
	for (y = 0; y < FH; y++) {
		for (x = 0; x < FW; x++) {
			size_t i = (size_t)y * FW + (size_t)x;

			foot_item[i] = x >= split ? item : 1u;
			foot_texel[i * 2] = foot_texel[i * 2 + 1] =
				(uint16_t)(foot_item[i] == 0 || foot_item[i] == 3 ? OP_RASTER_NO_TEXEL : 1);
		}
	}
	op_model_free(&model);
	op_model_init(&model);
	model.pos = (OpVec3*)calloc(3, sizeof(OpVec3));
	model.uv = (OpUv*)calloc(3, sizeof(OpUv));
	model.tris = (OpTri*)calloc(3, sizeof(OpTri));
	if (model.pos != NULL && model.uv != NULL && model.tris != NULL) {
		model.pos[1].x = 1.0f;
		model.pos[2].y = 1.0f;
		model.pos_count = model.uv_count = 3;
		model.tri_count = 3;
		for (x = 0; x < 3; x++) {
			model.tris[x].v[0] = model.tris[x].t[0] = 0;
			model.tris[x].v[1] = model.tris[x].t[1] = 1;
			model.tris[x].v[2] = model.tris[x].t[2] = 2;
			model.tris[x].material = (uint16_t)x;
		}
	}
	model.textures = (OpTexture*)calloc(2, sizeof(OpTexture));
	model.texture_count = model.textures != NULL ? 2 : 0;
	foot_planes[0].front = foot_planes[1].front = foot_planes[2].front = true;
	view.raster = &foot_r;
	view.active = 0;
	view.glancing_cutoff = 90.0;
}

/* A round brush of radius 4: 9 x 9, centre (4, 4). */
#define RB 9
static uint8_t round_brush[RB * RB];

static void make_round_brush(void)
{
	int x, y;

	for (y = 0; y < RB; y++) {
		for (x = 0; x < RB; x++) {
			round_brush[y * RB + x] = (uint8_t)((x - 4) * (x - 4) + (y - 4) * (y - 4) <= 16);
		}
	}
}

static bool foot_has(const Short_xy* p, int n, int x, int y)
{
	int i;

	for (i = 0; i < n; i++) {
		if (p[i].x == x && p[i].y == y) {
			return true;
		}
	}
	return false;
}

MU_TEST(ring_outline_of_a_round_brush_fully_on_the_model_is_a_closed_loop)
{
	Short_xy p[RB * RB + 1];
	bool reached[RB * RB + 1];
	int stack[RB * RB + 1];
	int n, i, j, top, nreach, outline = 0;

	make_round_brush();
	foot_render(FW, 0);
	n = op_view_brush_footprint(&view, &model, 20, 15, round_brush, RB, RB, 4, 4, p, RB * RB + 1);
	/* the outline: brush pixels with a 4-neighbour outside the disc */
	for (i = 0; i < RB * RB; i++) {
		int x = i % RB, y = i / RB;
		bool in = round_brush[i] != 0;
		bool edge = in && (x == 0 || !round_brush[i - 1] || x == RB - 1 || !round_brush[i + 1] ||
						   y == 0 || !round_brush[i - RB] || y == RB - 1 || !round_brush[i + RB]);

		if (edge) {
			outline++;
			mu_check(foot_has(p, n, 16 + x, 11 + y));
		}
	}
	mu_check(outline > 8);
	/* plus the centre dot, last */
	mu_assert_int_eq(outline + 1, n);
	mu_check(p[n - 1].x == 20 && p[n - 1].y == 15);
	/* the outline is one closed loop: each pixel has two 8-neighbours on
	 * it, and all of it is 8-connected */
	for (i = 0; i < outline; i++) {
		int nb = 0;

		for (j = 0; j < outline; j++) {
			int dx = p[i].x - p[j].x, dy = p[i].y - p[j].y;

			nb += j != i && dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1;
		}
		mu_check(nb >= 2);
	}
	memset(reached, 0, sizeof(reached));
	reached[0] = true;
	stack[0] = 0;
	top = 1;
	nreach = 1;
	while (top > 0) {
		i = stack[--top];
		for (j = 0; j < outline; j++) {
			int dx = p[i].x - p[j].x, dy = p[i].y - p[j].y;

			if (!reached[j] && dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1) {
				reached[j] = true;
				stack[top++] = j;
				nreach++;
			}
		}
	}
	mu_assert_int_eq(outline, nreach);
	/* off the model: no ring */
	foot_render(0, 0);
	mu_assert_int_eq(0, op_view_brush_footprint(&view, &model, 20, 15, round_brush, RB, RB, 4, 4,
												p, RB * RB + 1));
}

/* Brush centred one pixel left of the edge at x = 20: the set is clipped
 * there; its new edge runs down column 19, and the centre dot stays. */
static void check_clipped_at_20(void)
{
	Short_xy p[RB * RB + 1];
	int n, i, col19 = 0;

	n = op_view_brush_footprint(&view, &model, 19, 15, round_brush, RB, RB, 4, 4, p, RB * RB + 1);
	mu_check(n > 0);
	for (i = 0; i < n; i++) {
		mu_check(p[i].x < 20);
		col19 += p[i].x == 19;
	}
	/* rows 11..19 of the disc reach column 19; each is a clipped edge */
	mu_assert_int_eq(9, col19);
	mu_check(foot_has(p, n, 19, 15));
}

MU_TEST(ring_is_clipped_at_the_silhouette)
{
	make_round_brush();
	foot_render(20, 0);
	check_clipped_at_20();
	/* a brush wholly on the background has no ring */
	{
		Short_xy p[RB * RB + 1];

		mu_assert_int_eq(0, op_view_brush_footprint(&view, &model, 30, 15, round_brush, RB, RB, 4,
													4, p, RB * RB + 1));
		/* nor does a render with no active texture */
		view.active = -1;
		mu_assert_int_eq(0, op_view_brush_footprint(&view, &model, 10, 15, round_brush, RB, RB, 4,
													4, p, RB * RB + 1));
		/* the capacity is kept */
		view.active = 0;
		mu_assert_int_eq(5, op_view_brush_footprint(&view, &model, 10, 15, round_brush, RB, RB, 4,
													4, p, 5));
	}
}

MU_TEST(ring_excludes_pixels_of_another_material)
{
	make_round_brush();
	/* textured by another texture */
	foot_render(20, 2);
	check_clipped_at_20();
	/* a flat face (no texture, no texel) */
	foot_render(20, 3);
	check_clipped_at_20();
	/* that other texture becomes the active one: now only its side */
	{
		Short_xy p[RB * RB + 1];
		int n, i;

		foot_render(20, 2);
		view.active = 1;
		n = op_view_brush_footprint(&view, &model, 20, 15, round_brush, RB, RB, 4, 4, p,
									RB * RB + 1);
		mu_check(n > 0);
		for (i = 0; i < n; i++) {
			mu_check(p[i].x >= 20);
		}
		mu_check(foot_has(p, n, 20, 15));
		/* centred on the old side, a stroke would be refused: no ring */
		mu_assert_int_eq(0, op_view_brush_footprint(&view, &model, 19, 15, round_brush, RB, RB, 4,
													4, p, RB * RB + 1));
	}
}

/* ObjPick's OBJ_PICK_TEXTURE: the texture of the face under the pixel,
 * which is the frame a refused pen-down offers to switch to. */
MU_TEST(pick_texture_kind_is_the_texture_a_face_was_drawn_with)
{
	foot_render(20, 2);
	mu_assert_int_eq(0, op_view_pick(&view, &model, 10, 15, OBJ_PICK_TEXTURE));
	mu_assert_int_eq(1, op_view_pick(&view, &model, 30, 15, OBJ_PICK_TEXTURE));
	foot_render(20, 3); /* flat */
	mu_assert_int_eq(-1, op_view_pick(&view, &model, 30, 15, OBJ_PICK_TEXTURE));
	foot_render(20, 0); /* background */
	mu_assert_int_eq(-1, op_view_pick(&view, &model, 30, 15, OBJ_PICK_TEXTURE));
	mu_assert_int_eq(-1, op_view_pick(&view, &model, FW, 15, OBJ_PICK_TEXTURE));
	mu_assert_int_eq(-1, op_view_pick(&view, &model, 10, 15, OBJ_PICK_TEXTURE + 1));
}

/*----------------------------------------------------------------------------
 * Integration: the module's ops on a fake service, with real frames
 *--------------------------------------------------------------------------*/

static const AniModeViewOps* svc_ops;
static void* svc_ud;

static Errcode fake_set_ops(const AniModeViewOps* ops, void* ud)
{
	svc_ops = ops;
	svc_ud = ud;
	return Success;
}

static void fake_get_view_rect(int v, Rectangle* r)
{
	(void)v;
	memset(r, 0, sizeof(*r));
}

static const AniModeViewService fake_service = {SMODE_VIEW_SERVICE_ABI, fake_set_ops,
												fake_get_view_rect};

static const void* fake_get_service(const PocoModuleHost* host, const char* name, uint32_t abi)
{
	(void)host;
	return strcmp(name, SMODE_VIEW_SERVICE_NAME) == 0 && abi == SMODE_VIEW_SERVICE_ABI
			   ? &fake_service
			   : NULL;
}

static PocoModuleHost fake_host = {POCO_MODULE_HOST_ABI_VERSION, NULL, NULL, fake_get_service};
static const PocoModuleDescriptor* desc;
static void* module_data;

static PocoNativeFunction binding(const char* fn)
{
	size_t i, n = strlen(fn);

	for (i = 0; i < desc->library->binding_count; i++) {
		const char* p = strstr(desc->library->bindings[i].prototype, fn);

		if (p != NULL && p[n] == '(' && p[-1] == ' ') {
			return desc->library->bindings[i].function;
		}
	}
	return NULL;
}

typedef int (*FnS)(char*);
typedef int (*FnI)(void);
typedef int (*FnPPI)(int*, int*);
typedef int (*FnImport)(int, void*, int*, int);
typedef void (*FnSetOpt)(int, double);
typedef double (*FnGetOpt)(int);
typedef void (*FnIII)(int, int, int);
typedef void (*FnII)(int, int);
typedef int (*FnPick)(int, int, int, int);

#define CALL(type, name) ((type)binding(name))

/* Two frames as the host would have them: the pencel and its colour map. */
static Rcel frame;
static Cmap frame_cmap;
static UBYTE* frame_pixels;
static int tw, th;

static void frame_open(int w, int h)
{
	free(frame_pixels);
	frame_pixels = (UBYTE*)calloc((size_t)w * (size_t)h, 1);
	memset(&frame, 0, sizeof(frame));
	frame.width = (USHORT)w;
	frame.height = (USHORT)h;
	frame.pdepth = 8;
	frame.aspect_dx = frame.aspect_dy = 1;
	pj_build_bytemap((Rasthdr*)&frame, (Raster*)&frame, frame_pixels);
	memset(&frame_cmap, 0, sizeof(frame_cmap));
	frame_cmap.num_colors = 256;
	frame.cmap = &frame_cmap;
}

static void cmap_from(const int* cmap768)
{
	int i;

	for (i = 0; i < 256; i++) {
		frame_cmap.ctab[i].r = (UBYTE)cmap768[i * 3];
		frame_cmap.ctab[i].g = (UBYTE)cmap768[i * 3 + 1];
		frame_cmap.ctab[i].b = (UBYTE)cmap768[i * 3 + 2];
	}
}

static uint32_t cmap_rgb(int i)
{
	return ((uint32_t)frame_cmap.ctab[i].r << 16) | ((uint32_t)frame_cmap.ctab[i].g << 8) |
		   (uint32_t)frame_cmap.ctab[i].b;
}

static Rectangle rect(int x, int y, int w, int h)
{
	Rectangle r;

	r.x = (SHORT)x;
	r.y = (SHORT)y;
	r.width = (USHORT)w;
	r.height = (USHORT)h;
	return r;
}

static void ops_setup(void)
{
	make_dir_raw(OBJPAINT_TEST_DIR);
	make_dir_raw(DIR_);
	svc_ops = NULL;
	svc_ud = NULL;
	frame_pixels = NULL;
	desc = poco_module_get();
	desc->initialize(&fake_host, &module_data);
	clear_px();
}

static void ops_teardown(void)
{
	desc->cleanup(module_data);
	free(frame_pixels);
	frame_pixels = NULL;
}

/* quad.obj with A on a.tga and B on b.bmp, both w x h, loaded and attached;
 * the frame holds texture ix as imported. */
static bool quad_session(int w, int h, int ix)
{
	int cmap[768];

	op_fixture_tga(at("a.tga"), w, h);
	op_fixture_bmp(at("b.bmp"), w, h);
	op_fixture_model(DIR_, "a.tga", "b.bmp");
	if (CALL(FnS, "ObjLoad")((char*)at("quad.obj")) < Success) {
		return false;
	}
	CALL(FnPPI, "ObjTexturePlanSizes")(&tw, &th);
	frame_open(tw, th);
	if (CALL(FnImport, "ObjTextureImport")(ix, &frame, cmap, 0) < Success) {
		return false;
	}
	cmap_from(cmap);
	return CALL(FnI, "ObjViewAttach")() == 1 && svc_ops != NULL;
}

/* What the host's drain does after set_ops or a frame change. */
static void drain_full(int frame_ix)
{
	Rectangle r = rect(0, 0, tw, th);

	svc_ops->texture_changed(svc_ud, &frame, &r);
	svc_ops->frame_changed(svc_ud, frame_ix, &frame_cmap);
}

static void render_at(int scale, unsigned flags)
{
	AniModeTexXform tx;
	int bw = tw * scale < VW ? tw * scale : VW;
	int bh = th * scale < VH ? th * scale : VH;

	memset(&tx, 0, sizeof(tx));
	tx.scale = scale;
	tx.box_x = (VW - bw) / 2;
	tx.box_y = (VH - bh) / 2;
	tx.box_w = bw;
	tx.box_h = bh;
	tx.tex_w = tw;
	tx.tex_h = th;
	svc_ops->render(svc_ud, SMODE_VIEW_TEXTURE, SMODE_VIEW_TEXTURE, &out, &tx, flags);
}

/* Each view pixel at scale 1 equals the frame's palette entry for its
 * texel. */
static bool picture_is_frame(void)
{
	int x, y, bx = (VW - tw) / 2, by = (VH - th) / 2;

	for (y = 0; y < th; y++) {
		for (x = 0; x < tw; x++) {
			if (pix(bx + x, by + y) != cmap_rgb((int)pj_get_dot((Raster*)&frame, x, y))) {
				return false;
			}
		}
	}
	return pix(bx - 1, by) == OP_SURROUND_RGB && pix(bx, by + th) == OP_SURROUND_RGB;
}

MU_TEST(texture_view_picture_equals_palette_lookup_of_the_frame)
{
	int x, y;

	mu_check(quad_session(12, 10, 0));
	drain_full(0);
	render_at(1, SMODE_RENDER_CLEAN);
	mu_check(picture_is_frame());

	/* ObjSetOption(OBJ_OPT_WIRE, 0) through the builtin: no overlay */
	mu_check(binding("ObjSetOption") != NULL && binding("ObjGetOption") != NULL);
	CALL(FnSetOpt, "ObjSetOption")(OBJ_OPT_WIRE, 0.0);
	mu_check(CALL(FnGetOpt, "ObjGetOption")(OBJ_OPT_WIRE) == 0.0);
	clear_px();
	render_at(1, 0);
	mu_check(picture_is_frame());
	/* with it on, wires lie on the texture: A's right edge (u = 1) */
	CALL(FnSetOpt, "ObjSetOption")(OBJ_OPT_WIRE, 1.0);
	mu_check(CALL(FnGetOpt, "ObjGetOption")(OBJ_OPT_WIRE) == 1.0);
	clear_px();
	render_at(1, 0);
	mu_check(pix((VW - tw) / 2 + tw - 1, (VH - th) / 2 + 5) == OP_WIRE_RGB);

	/* a palette edit: frame_changed with the same frame rebuilds the colours */
	frame_cmap.ctab[pj_get_dot((Raster*)&frame, 3, 2)].r ^= 0x80;
	svc_ops->frame_changed(svc_ud, 0, &frame_cmap);
	clear_px();
	render_at(1, SMODE_RENDER_CLEAN);
	mu_check(picture_is_frame());

	/* the shadow copy is the frame */
	for (y = 0; y < th; y++) {
		for (x = 0; x < tw; x++) {
			mu_assert_int_eq((int)pj_get_dot((Raster*)&frame, x, y),
							 op_module_model()->textures[0].pixels[y * tw + x]);
		}
	}
}

MU_TEST(texture_changed_rect_updates_only_that_part_of_the_shadow)
{
	const OpTexture* t;
	Rectangle r;
	int x, y, v;

	mu_check(quad_session(12, 10, 0));
	drain_full(0);
	/* an index the frame does not use yet */
	for (v = 255; v > 0; v--) {
		bool used = false;

		for (y = 0; y < th; y++) {
			for (x = 0; x < tw; x++) {
				used = used || (int)pj_get_dot((Raster*)&frame, x, y) == v;
			}
		}
		if (!used) {
			break;
		}
	}
	/* paint it everywhere, but report only 3, 2 .. 6, 5 */
	for (y = 0; y < th; y++) {
		for (x = 0; x < tw; x++) {
			pj_put_dot((Raster*)&frame, (Pixel)v, x, y);
		}
	}
	r = rect(3, 2, 4, 4);
	svc_ops->texture_changed(svc_ud, &frame, &r);
	render_at(1, SMODE_RENDER_CLEAN);
	t = &op_module_model()->textures[0];
	for (y = 0; y < th; y++) {
		for (x = 0; x < tw; x++) {
			bool in = x >= 3 && x < 7 && y >= 2 && y < 6;

			mu_check(in == (t->pixels[y * tw + x] == v));
		}
	}
	mu_check(pix((VW - tw) / 2 + 3, (VH - th) / 2 + 2) == cmap_rgb(v));
	/* two reports before one render are both read (their bounding
	 * rectangle); a rect past the frame is clipped to it */
	r = rect(0, 0, 1, 1);
	svc_ops->texture_changed(svc_ud, &frame, &r);
	r = rect(tw - 2, th - 2, 50, 50);
	svc_ops->texture_changed(svc_ud, &frame, &r);
	render_at(1, SMODE_RENDER_CLEAN);
	mu_assert_int_eq(v, t->pixels[0]);
	mu_assert_int_eq(v, t->pixels[(th - 1) * tw + tw - 1]);
	mu_assert_int_eq(v, t->pixels[(th - 2) * tw + tw - 2]);
	/* and the picture is then the frame where it was read */
	mu_check(pix((VW - tw) / 2, (VH - th) / 2) == cmap_rgb(v));
}

MU_TEST(frame_changed_switches_active_texture_and_rebuilds_rgb)
{
	int cmap[768];
	const OpModel* m;
	uint8_t before0;
	int x, y, bx, by;

	mu_check(quad_session(12, 10, 0));
	drain_full(0);
	m = op_module_model();
	before0 = m->textures[0].pixels[0];
	/* the host seeks to frame 1: the pencel now holds texture 1 (imported
	 * here as the script did once) with its own palette, recoloured */
	mu_assert_int_eq(Success, CALL(FnImport, "ObjTextureImport")(1, &frame, cmap, 0));
	cmap_from(cmap);
	frame_cmap.ctab[3].g = 0x77;
	pj_put_dot((Raster*)&frame, 3, 0, 0);
	pj_put_dot((Raster*)&frame, 3, 1, 0);
	drain_full(1); /* texture_changed (full) comes first, then frame_changed */
	m = op_module_model();
	mu_assert_int_eq(before0, m->textures[0].pixels[0]); /* texture 0 untouched */
	for (y = 0; y < th; y++) {
		for (x = 0; x < tw; x++) {
			mu_assert_int_eq((int)pj_get_dot((Raster*)&frame, x, y),
							 m->textures[1].pixels[y * tw + x]);
		}
	}
	mu_check(m->textures[1].rgb[3] == cmap_rgb(3));
	mu_assert_int_eq(0x77, m->textures[1].pal[3][1]);
	render_at(1, SMODE_RENDER_CLEAN);
	mu_check(picture_is_frame());

	/* the wires are B's now: its left edge (u = 0) and not A's right one */
	clear_px();
	render_at(1, 0);
	bx = (VW - tw) / 2;
	by = (VH - th) / 2;
	mu_check(pix(bx, by + th / 2) == OP_WIRE_RGB);
	mu_check(pix(bx + tw - 1, by + th / 2) != OP_WIRE_RGB);

	/* back to frame 0: A's right edge */
	frame_open(tw, th);
	mu_assert_int_eq(Success, CALL(FnImport, "ObjTextureImport")(0, &frame, cmap, 0));
	cmap_from(cmap);
	drain_full(0);
	clear_px();
	render_at(1, 0);
	mu_check(pix(bx + tw - 1, by + th / 2) == OP_WIRE_RGB);
	mu_check(pix(bx, by + th / 2) != OP_WIRE_RGB);

	/* a frame past the textures: no texture, the surround */
	svc_ops->frame_changed(svc_ud, 5, &frame_cmap);
	clear_px();
	render_at(1, 0);
	mu_check(pix(bx + 1, by + 1) == OP_SURROUND_RGB);
}

MU_TEST(view_state_string_round_trips_and_skips_unknown_words)
{
	char buf[OP_STATE_SIZE];
	OpView other;

	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_WIRE, 0.0));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_WIRE_RGB, (double)0x123456));
	mu_assert_int_eq(Success, op_view_get_state(&view, buf, sizeof(buf)));
	mu_assert_string_eq(
		"wire=0 wire_rgb=123456 dot_rgb=ff0000 surround_rgb=000000 backfaces=0 "
		"affine=0 grad_top=87ceeb grad_bottom=0047ab up_y=0 isolate=0 "
		"active_wire_rgb=ffffff paint_backfaces=0 glancing=80 seam_padding=1 limit=0 "
		"limit_angle=45 limit_dist=2 limit_connected=-1 texel_brush=0",
		buf);
	op_view_init(&other);
	mu_assert_int_eq(Success, op_view_set_state(&other, buf));
	mu_check(op_view_get_option(&other, OBJ_OPT_WIRE) == 0.0);
	mu_check(op_view_get_option(&other, OBJ_OPT_WIRE_RGB) == (double)0x123456);
	/* words of a later version are skipped */
	mu_assert_int_eq(Success, op_view_set_state(&other, "camera=1,2,3 wire=1"));
	mu_check(op_view_get_option(&other, OBJ_OPT_WIRE) == 1.0);
	/* a bad value changes nothing */
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&other, "wire=0 dot_rgb=zz"));
	mu_check(op_view_get_option(&other, OBJ_OPT_WIRE) == 1.0);
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&other, "wire=2"));
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&other, "surround_rgb=1000000"));
	mu_assert_int_eq(Err_too_big, op_view_get_state(&view, buf, 10));
}

/* The 3D view's options: back faces culled, perspective mapping and the
 * design's gradient by default; set, read back, kept in the state string,
 * and handed to the rasterizer with the active texture's slot. */
MU_TEST(view_3d_options_have_defaults_and_feed_the_rasterizer)
{
	char buf[OP_STATE_SIZE];
	OpRasterOpts o;
	OpView other;

	mu_check(op_view_get_option(&view, OBJ_OPT_BACKFACES) == 0.0);
	mu_check(op_view_get_option(&view, OBJ_OPT_AFFINE) == 0.0);
	mu_check(op_view_get_option(&view, OBJ_OPT_GRAD_TOP_RGB) == (double)0x87CEEB);
	mu_check(op_view_get_option(&view, OBJ_OPT_GRAD_BOTTOM_RGB) == (double)0x0047AB);
	tri_model();
	op_view_raster_opts(&view, &model, &o);
	mu_assert_int_eq(0, (int)o.flags);
	mu_assert_int_eq(OP_SLOT_KD, o.slot);
	mu_assert_int_eq(0x87CEEB, (int)o.grad_top);
	mu_assert_int_eq(0x0047AB, (int)o.grad_bottom);

	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_BACKFACES, 1.0));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_AFFINE, 1.0));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_GRAD_TOP_RGB, (double)0x010203));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_GRAD_BOTTOM_RGB, (double)0xA0B0C0));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_GRAD_TOP_RGB, -1.0));
	model.textures[0].slot = OP_SLOT_KS;
	op_view_raster_opts(&view, &model, &o);
	mu_assert_int_eq((int)(OP_RASTER_BACKFACES | OP_RASTER_AFFINE), (int)o.flags);
	mu_assert_int_eq(OP_SLOT_KS, o.slot);
	mu_assert_int_eq(0x010203, (int)o.grad_top);
	mu_assert_int_eq(0xA0B0C0, (int)o.grad_bottom);

	mu_assert_int_eq(Success, op_view_get_state(&view, buf, sizeof(buf)));
	op_view_init(&other);
	mu_assert_int_eq(Success, op_view_set_state(&other, buf));
	mu_check(op_view_get_option(&other, OBJ_OPT_BACKFACES) == 1.0);
	mu_check(op_view_get_option(&other, OBJ_OPT_AFFINE) == 1.0);
	mu_check(op_view_get_option(&other, OBJ_OPT_GRAD_TOP_RGB) == (double)0x010203);
	mu_check(op_view_get_option(&other, OBJ_OPT_GRAD_BOTTOM_RGB) == (double)0xA0B0C0);
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&other, "affine=2"));

	/* isolate and the active wire colour round-trip too */
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_ISOLATE, 1.0));
	mu_assert_int_eq(Success, op_view_set_option(&view, OBJ_OPT_ACTIVE_WIRE_RGB, (double)0xFFEE00));
	mu_assert_int_eq(Err_bad_input, op_view_set_option(&view, OBJ_OPT_ACTIVE_WIRE_RGB, -2.0));
	mu_assert_int_eq(Success, op_view_get_state(&view, buf, sizeof(buf)));
	op_view_init(&other);
	mu_assert_int_eq(Success, op_view_set_state(&other, buf));
	mu_check(op_view_get_option(&other, OBJ_OPT_ISOLATE) == 1.0);
	mu_check(op_view_get_option(&other, OBJ_OPT_ACTIVE_WIRE_RGB) == (double)0xFFEE00);
	mu_assert_int_eq(Err_bad_input, op_view_set_state(&other, "isolate=3"));
}

/* ObjSetActivePart and ObjPick through the builtins on the 3D view's last
 * render: the two triangles of the quad are materials A and B of the one
 * group; the background picks -1; a new model clears the active part. */
MU_TEST(obj_pick_and_set_active_part_builtins)
{
	OpView* v = op_module_view();
	FnPick pick = CALL(FnPick, "ObjPick");
	int l, r, cx = VW / 2, cy = VH / 2;

	mu_check(quad_session(4, 4, 0));
	drain_full(0);
	mu_check(pick != NULL);
	mu_assert_int_eq(-1, pick(SMODE_VIEW_PROXY, cx, cy, OBJ_PART_GROUP));
	CALL(FnIII, "ObjFrame")(SMODE_VIEW_PROXY, OBJ_PART_GROUP, -1);
	svc_ops->render(svc_ud, SMODE_VIEW_PROXY, SMODE_VIEW_PROXY, &out, NULL, 0);
	mu_assert_int_eq(0, pick(SMODE_VIEW_PROXY, cx - 6, cy, OBJ_PART_GROUP));
	mu_assert_int_eq(0, pick(SMODE_VIEW_PROXY, cx + 6, cy, OBJ_PART_GROUP));
	l = pick(SMODE_VIEW_PROXY, cx - 6, cy, OBJ_PART_MATERIAL);
	r = pick(SMODE_VIEW_PROXY, cx + 6, cy, OBJ_PART_MATERIAL);
	mu_check((l == 0 && r == 1) || (l == 1 && r == 0));
	mu_assert_int_eq(-1, pick(SMODE_VIEW_PROXY, 0, 0, OBJ_PART_GROUP));
	mu_assert_int_eq(-1, pick(SMODE_VIEW_TEXTURE, cx - 6, cy, OBJ_PART_GROUP));
	mu_assert_int_eq(-1, pick(SMODE_VIEW_PROXY, cx - 6, cy, 9));

	CALL(FnII, "ObjSetActivePart")(OBJ_PART_MATERIAL, 1);
	mu_assert_int_eq(OBJ_PART_MATERIAL, v->part_kind);
	mu_assert_int_eq(1, v->part_ix);
	CALL(FnII, "ObjSetActivePart")(OBJ_PART_MATERIAL, 2);
	mu_assert_int_eq(-1, v->part_ix);
	CALL(FnII, "ObjSetActivePart")(OBJ_PART_GROUP, 0);
	mu_assert_int_eq(0, v->part_ix);
	CALL(FnS, "ObjLoad")((char*)at("quad.obj"));
	mu_assert_int_eq(-1, v->part_ix);
}

/* The brush_footprint op on the real module: the quad's last 3D render,
 * after ObjFrame; texture 0 is material A's, so a one-pixel brush rings
 * only on A's triangle; the texture view has none. */
MU_TEST(brush_footprint_op_reads_the_proxy_views_last_render)
{
	static const UBYTE dot = 1;
	Short_xy p[4];
	int cx = VW / 2, cy = VH / 2, l, r;

	mu_check(quad_session(4, 4, 0));
	drain_full(0);
	CALL(FnIII, "ObjFrame")(SMODE_VIEW_PROXY, OBJ_PART_GROUP, -1);
	svc_ops->render(svc_ud, SMODE_VIEW_PROXY, SMODE_VIEW_PROXY, &out, NULL, 0);
	l = svc_ops->brush_footprint(svc_ud, SMODE_VIEW_PROXY, cx - 6, cy, &dot, 1, 1, 0, 0, p, 4);
	r = svc_ops->brush_footprint(svc_ud, SMODE_VIEW_PROXY, cx + 6, cy, &dot, 1, 1, 0, 0, p, 4);
	mu_check((l == 1) != (r == 1));
	mu_check(l + r == 1);
	mu_check(p[0].y == cy);
	mu_assert_int_eq(0, svc_ops->brush_footprint(svc_ud, SMODE_VIEW_PROXY, 0, 0, &dot, 1, 1, 0, 0,
												 p, 4));
	mu_assert_int_eq(0, svc_ops->brush_footprint(svc_ud, SMODE_VIEW_TEXTURE, cx - 6, cy, &dot, 1,
												 1, 0, 0, p, 4));
}

/* The 3D painting ops on the fixture quad: A (texture 0, the frame) on one
 * triangle, B on the other. */
MU_TEST(paint_ops_give_the_proxy_views_index_image_and_stroke_mask)
{
	static UBYTE ipix[VW * VH];
	static UBYTE mbits[Bitmap_bpr(VW) * VH];
	Rcel img;
	Bitmap mk;
	Rasthdr spec;
	const OpRaster* r;
	int x, y, ax = -1, ay = -1, bx = -1, by = -1, far = 0;

	mu_check(quad_session(4, 4, 0));
	drain_full(0);
	CALL(FnIII, "ObjFrame")(SMODE_VIEW_PROXY, OBJ_PART_GROUP, -1);
	svc_ops->render(svc_ud, SMODE_VIEW_PROXY, SMODE_VIEW_PROXY, &out, NULL, SMODE_RENDER_CLEAN);
	r = op_module_view()->raster;
	mu_check(r != NULL && r->w == VW && r->h == VH);

	memset(&img, 0, sizeof(img));
	img.width = VW;
	img.height = VH;
	img.pdepth = 8;
	img.aspect_dx = img.aspect_dy = 1;
	pj_build_bytemap((Rasthdr*)&img, (Raster*)&img, ipix);
	svc_ops->render_index(svc_ud, SMODE_VIEW_PROXY, &img, 9);
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			size_t i = (size_t)y * VW + (size_t)x;
			int dx, dy, near = 0;

			if (r->item[i] == 1) {
				/* A's pixels hold the frame's texel, exactly */
				mu_assert_int_eq((int)pj_get_dot((Raster*)&frame, r->texel[i * 2],
												 r->texel[i * 2 + 1]),
								 (int)pj_get_dot((Raster*)&img, x, y));
				ax = x;
				ay = y;
			} else if (r->item[i] == 2) {
				bx = x;
				by = y;
			}
			for (dy = -4; dy <= 4; dy++) {
				for (dx = -4; dx <= 4; dx++) {
					near |= x + dx >= 0 && x + dx < VW && y + dy >= 0 && y + dy < VH &&
							r->item[(size_t)(y + dy) * VW + (size_t)(x + dx)] != 0;
				}
			}
			if (!near) {
				mu_assert_int_eq(9, (int)pj_get_dot((Raster*)&img, x, y));
				far++;
			}
		}
	}
	mu_check(ax >= 0 && bx >= 0 && far > 0);

	memset(&spec, 0, sizeof(spec));
	spec.width = VW;
	spec.height = VH;
	spec.pdepth = 1;
	spec.aspect_dx = spec.aspect_dy = 1;
	memset(&mk, 0, sizeof(mk));
	pj_build_bitmap(&spec, (Raster*)&mk, mbits);
	memset(mbits, 0, sizeof(mbits));
	mu_check(svc_ops->stroke_begin(svc_ud, ax, ay, &mk));
	mu_check(pj_get_dot((Raster*)&mk, ax, ay) == 0);
	mu_check(pj_get_dot((Raster*)&mk, bx, by) != 0);
	memset(mbits, 0, sizeof(mbits));
	mu_check(!svc_ops->stroke_begin(svc_ud, bx, by, &mk));
	/* the texture view has no index image */
	svc_ops->render_index(svc_ud, SMODE_VIEW_TEXTURE, &img, 5);
	mu_assert_int_eq(5, (int)pj_get_dot((Raster*)&img, ax, ay));
}

/* stroke_bake through the ops: the frame and the shadow copy take the
 * painted index, and the next index image shows it. */
MU_TEST(stroke_bake_op_writes_the_frame_and_the_next_render_shows_it)
{
	static UBYTE bpix[VW * VH], apix[VW * VH], mbits[Bitmap_bpr(VW) * VH];
	Rcel bimg, aimg;
	Bitmap mk;
	Rasthdr spec;
	Rectangle r1;
	const OpRaster* r;
	const OpModel* m;
	int x, y, ax = -1, ay = -1, bx = -1, by = -1, tx, ty, v;

	mu_check(quad_session(4, 4, 0));
	drain_full(0);
	CALL(FnIII, "ObjFrame")(SMODE_VIEW_PROXY, OBJ_PART_GROUP, -1);
	svc_ops->render(svc_ud, SMODE_VIEW_PROXY, SMODE_VIEW_PROXY, &out, NULL, SMODE_RENDER_CLEAN);
	r = op_module_view()->raster;
	m = op_module_model();
	for (y = 0; y < VH; y++) {
		for (x = 0; x < VW; x++) {
			uint32_t it = r->item[(size_t)y * VW + (size_t)x];

			if (it == 1 && ax < 0) {
				ax = x;
				ay = y;
			} else if (it == 2) {
				bx = x;
				by = y;
			}
		}
	}
	mu_check(ax >= 0 && bx >= 0);
	memset(&bimg, 0, sizeof(bimg));
	bimg.width = VW;
	bimg.height = VH;
	bimg.pdepth = 8;
	bimg.aspect_dx = bimg.aspect_dy = 1;
	aimg = bimg;
	pj_build_bytemap((Rasthdr*)&bimg, (Raster*)&bimg, bpix);
	pj_build_bytemap((Rasthdr*)&aimg, (Raster*)&aimg, apix);
	memset(&spec, 0, sizeof(spec));
	spec.width = VW;
	spec.height = VH;
	spec.pdepth = 1;
	spec.aspect_dx = spec.aspect_dy = 1;
	memset(&mk, 0, sizeof(mk));
	pj_build_bitmap(&spec, (Raster*)&mk, mbits);
	memset(mbits, 0, sizeof(mbits));

	svc_ops->render_index(svc_ud, SMODE_VIEW_PROXY, &bimg, 9);
	memcpy(apix, bpix, sizeof(apix));
	mu_check(svc_ops->stroke_begin(svc_ud, ax, ay, &mk));
	/* an index the frame does not hold */
	for (v = 255; v > 0; v--) {
		bool used = false;

		for (y = 0; y < th; y++) {
			for (x = 0; x < tw; x++) {
				used |= pj_get_dot((Raster*)&frame, x, y) == (Pixel)v;
			}
		}
		if (!used) {
			break;
		}
	}
	mu_check(v > 0);
	/* B is another texture's: protected, nothing baked */
	pj_put_dot((Raster*)&aimg, (Pixel)v, bx, by);
	r1 = rect(bx, by, 1, 1);
	mu_assert_int_eq(0, svc_ops->stroke_bake(svc_ud, &bimg, &aimg, &r1, &frame, NULL, 0));
	/* A's pixel bakes into the texel it shows */
	pj_put_dot((Raster*)&aimg, (Pixel)v, ax, ay);
	tx = r->texel[((size_t)ay * VW + (size_t)ax) * 2];
	ty = r->texel[((size_t)ay * VW + (size_t)ax) * 2 + 1];
	r1 = rect(ax, ay, 1, 1);
	mu_check(svc_ops->stroke_bake(svc_ud, &bimg, &aimg, &r1, &frame, NULL, 0) >= 1);
	mu_assert_int_eq(v, (int)pj_get_dot((Raster*)&frame, tx, ty));
	for (y = 0; y < th; y++) {
		for (x = 0; x < tw; x++) {
			mu_assert_int_eq((int)pj_get_dot((Raster*)&frame, x, y),
							 m->textures[0].pixels[y * tw + x]);
		}
	}
	svc_ops->render(svc_ud, SMODE_VIEW_PROXY, SMODE_VIEW_PROXY, &out, NULL, SMODE_RENDER_CLEAN);
	svc_ops->render_index(svc_ud, SMODE_VIEW_PROXY, &bimg, 9);
	mu_assert_int_eq(v, (int)pj_get_dot((Raster*)&bimg, ax, ay));
}

MU_TEST_SUITE(view_unit_suite)
{
	MU_SUITE_CONFIGURE(&view_setup, &view_teardown);
	MU_RUN_TEST(texture_view_pan_and_zoom_follow_the_transform);
	MU_RUN_TEST(uv_wire_edges_land_on_scaled_uv_coordinates);
	MU_RUN_TEST(uv_wire_of_the_active_part_uses_the_highlight_colour);
	MU_RUN_TEST(vertex_dots_appear_only_at_zoom_4_and_above);
	MU_RUN_TEST(render_clean_draws_no_wire_or_dots);
	MU_RUN_TEST(view_options_have_the_design_defaults_and_refuse_bad_values);
	MU_RUN_TEST(view_state_string_round_trips_and_skips_unknown_words);
	MU_RUN_TEST(view_3d_options_have_defaults_and_feed_the_rasterizer);
	MU_RUN_TEST(ring_outline_of_a_round_brush_fully_on_the_model_is_a_closed_loop);
	MU_RUN_TEST(ring_is_clipped_at_the_silhouette);
	MU_RUN_TEST(ring_excludes_pixels_of_another_material);
	MU_RUN_TEST(pick_texture_kind_is_the_texture_a_face_was_drawn_with);
}

MU_TEST_SUITE(view_ops_suite)
{
	MU_SUITE_CONFIGURE(&ops_setup, &ops_teardown);
	MU_RUN_TEST(texture_view_picture_equals_palette_lookup_of_the_frame);
	MU_RUN_TEST(texture_changed_rect_updates_only_that_part_of_the_shadow);
	MU_RUN_TEST(frame_changed_switches_active_texture_and_rebuilds_rgb);
	MU_RUN_TEST(obj_pick_and_set_active_part_builtins);
	MU_RUN_TEST(brush_footprint_op_reads_the_proxy_views_last_render);
	MU_RUN_TEST(paint_ops_give_the_proxy_views_index_image_and_stroke_mask);
	MU_RUN_TEST(stroke_bake_op_writes_the_frame_and_the_next_render_shows_it);
}

int test_view_run(void)
{
	MU_RUN_SUITE(view_unit_suite);
	MU_RUN_SUITE(view_ops_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
