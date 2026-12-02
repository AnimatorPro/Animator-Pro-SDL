/* test_frames.c - textures into frames: the texture set's sizes and its
 * shadow copies (op_texture.c), and the model and texture builtins called
 * through the module's binding table on real rasters (Rcel bytemaps), as the
 * host would call them with a frame of the flic. */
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
#include "rastcall.h"
#include "rcel.h"

#ifndef OBJPAINT_TEST_DIR
#define OBJPAINT_TEST_DIR "objpaint_test_files"
#endif

int test_frames_run(void);

#define DIR_ OBJPAINT_TEST_DIR "/frames"

static OpModel model;

/* Full path of a fixture; four rotating buffers. */
static const char* at(const char* rel)
{
	static char buf[4][1024];
	static int next;
	char* b = buf[next];

	next = (next + 1) % 4;
	snprintf(b, sizeof(buf[0]), "%s/%s", DIR_, rel);
	return b;
}

/*----------------------------------------------------------------------------
 * The builtins, by name
 *--------------------------------------------------------------------------*/

static PocoNativeFunction binding(const char* fn)
{
	const PocoModuleDescriptor* desc = poco_module_get();
	size_t i;
	size_t n = strlen(fn);

	for (i = 0; i < desc->library->binding_count; i++) {
		const char* p = strstr(desc->library->bindings[i].prototype, fn);
		if (p != NULL && p[n] == '(' &&
			(p == desc->library->bindings[i].prototype || p[-1] == ' ')) {
			return desc->library->bindings[i].function;
		}
	}
	return NULL;
}

typedef int (*FnS)(char*);
typedef void (*FnV)(void);
typedef int (*FnI)(void);
typedef int (*FnIi)(int);
typedef int (*FnIBufN)(int, char*, int);
typedef int (*FnKIBufN)(int, int, char*, int);
typedef int (*FnInfo)(int, char*, int, int*, int*, int*);
typedef int (*FnPPI)(int*, int*);
typedef int (*FnII)(int, int);
typedef int (*FnImport)(int, void*, int*, int);
typedef int (*FnSync)(int, void*);
typedef void (*FnSetAlpha)(int, int);

#define CALL(type, name) ((type)binding(name))

/* Every builtin these tests call is in the binding table. */
static bool have_builtins(void)
{
	static const char* const names[] = {
		"ObjLoad",
		"ObjFree",
		"ObjWarningCount",
		"ObjWarning",
		"ObjPartCount",
		"ObjPartName",
		"ObjTextureCount",
		"ObjTextureInfo",
		"ObjTexturePlanSizes",
		"ObjTextureIsCropped",
		"ObjTextureAddFile",
		"ObjTextureAddBlank",
		"ObjTextureImport",
		"ObjTextureSync",
		"ObjTextureGetAlpha",
		"ObjTextureSetAlpha",
	};
	size_t i;

	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (binding(names[i]) == NULL) {
			return false;
		}
	}
	return true;
}

static int obj_load(const char* path)
{
	return CALL(FnS, "ObjLoad")((char*)path);
}

/*----------------------------------------------------------------------------
 * A frame: an Rcel bytemap with its own colour map
 *--------------------------------------------------------------------------*/

static Rcel frame;
static Cmap frame_cmap;
static UBYTE* frame_pixels;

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

static void frames_setup(void)
{
	make_dir_raw(OBJPAINT_TEST_DIR);
	make_dir_raw(DIR_);
	op_model_init(&model);
	frame_pixels = NULL;
}

static void frames_teardown(void)
{
	op_model_free(&model);
	if (have_builtins()) {
		CALL(FnV, "ObjFree")();
	}
	free(frame_pixels);
	frame_pixels = NULL;
}

/* quad.obj with a.tga (aw x ah) for A and b.bmp (bw x bh) for B. */
static void two_textures(int aw, int ah, int bw, int bh)
{
	op_fixture_tga(at("a.tga"), aw, ah);
	op_fixture_bmp(at("b.bmp"), bw, bh);
	op_fixture_model(DIR_, "a.tga", "b.bmp");
}

/*----------------------------------------------------------------------------
 * Unit: op_texture.c
 *--------------------------------------------------------------------------*/

MU_TEST(material_without_active_slot_texture_is_reported_untextured)
{
	op_fixture_tga(at("a.tga"), 4, 4);
	op_fixture_tga(at("s.tga"), 4, 4);
	op_fixture_text(at("bad.tga"), "this is not an image");
	op_fixture_text(at("four.obj"),
					"mtllib four.mtl\n"
					"v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\n"
					"usemtl A\nf 1/1 2/2 3/3\n"
					"usemtl B\nf 1/1 2/2 3/3\n"
					"usemtl C\nf 1/1 2/2 3/3\n"
					"usemtl D\nf 1/1 2/2 3/3\n");
	op_fixture_text(at("four.mtl"),
					"newmtl A\nmap_Kd a.tga\n"
					"newmtl B\nmap_Ks s.tga\n"
					"newmtl C\nmap_Kd missing.tga\n"
					"newmtl D\nmap_Kd bad.tga\nmap_Ks s.tga\n");
	mu_assert_int_eq(Success, op_model_load(&model, at("four.obj")));
	mu_assert_int_eq(3, model.texture_count); /* a, s, bad */
	mu_assert_int_eq(Success, op_model_probe_textures(&model));
	/* bad.tga is dropped; s moves down to 1 */
	mu_assert_int_eq(2, model.texture_count);
	mu_check(strstr(model.textures[1].path, "s.tga") != NULL);
	mu_assert_int_eq(4, model.textures[1].orig_w);
	mu_assert_int_eq(0, op_model_material_texture(&model, 0, OP_SLOT_KD));
	mu_assert_int_eq(-1, op_model_material_texture(&model, 1, OP_SLOT_KD)); /* only Ks */
	mu_assert_int_eq(1, op_model_material_texture(&model, 1, OP_SLOT_KS));
	mu_assert_int_eq(-1, op_model_material_texture(&model, 2, OP_SLOT_KD)); /* missing */
	mu_assert_int_eq(-1, op_model_material_texture(&model, 3, OP_SLOT_KD)); /* unreadable */
	mu_assert_int_eq(1, op_model_material_texture(&model, 3, OP_SLOT_KS));
	mu_assert_int_eq(-1, op_model_material_texture(&model, 4, OP_SLOT_KD));
	mu_assert_int_eq(-1, op_model_material_texture(&model, 0, OP_SLOT_COUNT));
	{
		int i, said = 0;

		for (i = 0; i < op_model_warning_count(&model); i++) {
			const char* w = op_model_warning(&model, i);

			said += strstr(w, "Texture cannot be read") != NULL && strstr(w, "bad.tga") != NULL;
		}
		mu_assert_int_eq(1, said);
	}
}

MU_TEST(island_map_is_built_at_the_cropped_size)
{
	two_textures(16, 8, 8, 12); /* target 8 x 8 */
	mu_assert_int_eq(Success, op_model_load(&model, at("quad.obj")));
	mu_assert_int_eq(Success, op_model_probe_textures(&model));
	mu_check(model.island_map == NULL);
	mu_assert_int_eq(16, model.textures[0].orig_w);
	mu_assert_int_eq(12, model.textures[1].orig_h);
	mu_assert_int_eq(Success, op_model_settle_texture_size(&model));
	mu_check(model.island_map != NULL);
	mu_assert_int_eq(8, model.tex_w);
	mu_assert_int_eq(8, model.tex_h);
	/* the quad's UVs cover the whole texture: every texel is in an island */
	mu_check(op_model_island_at(&model, 0, 0) > 0);
	mu_check(op_model_island_at(&model, 7, 7) > 0);
	mu_assert_int_eq(0, op_model_island_at(&model, 8, 0));
	mu_check(op_model_texture_is_cropped(&model, 0));
	mu_check(op_model_texture_is_cropped(&model, 1));
	/* settled once: a second call keeps the same map */
	{
		uint16_t* map = model.island_map;

		mu_assert_int_eq(Success, op_model_settle_texture_size(&model));
		mu_check(map == model.island_map);
	}
}

MU_TEST(settle_without_a_known_size_and_bad_indices)
{
	OpIndexed out;
	uint8_t px[4] = {0};
	uint8_t pal[256][3];

	op_indexed_init(&out);
	memset(pal, 0, sizeof(pal));
	op_fixture_model(DIR_, NULL, NULL);
	mu_assert_int_eq(Success, op_model_load(&model, at("quad.obj")));
	mu_assert_int_eq(Success, op_model_probe_textures(&model));
	mu_assert_int_eq(0, model.texture_count);
	mu_assert_int_eq(Err_not_found, op_model_settle_texture_size(&model));
	mu_check(!op_model_texture_is_cropped(&model, 0));
	mu_assert_int_eq(Err_range, op_model_import_texture(&model, 0, 0, &out, NULL, 0));
	mu_assert_int_eq(Err_range, op_model_sync_texture(&model, 0, px, 2, 2, pal));
	mu_assert_int_eq(Err_range, op_model_add_texture(&model, NULL, 0, 4, NULL, 0));
	mu_assert_int_eq(Err_range,
					 op_model_add_texture(&model, NULL, 4, OP_MAX_TEX_SIDE + 1, NULL, 0));
	mu_assert_int_eq(Success, op_model_add_texture(&model, NULL, 2, 2, NULL, 0));
	mu_assert_int_eq(Err_wrong_res, op_model_sync_texture(&model, 0, px, 2, 1, pal));
	mu_assert_int_eq(Err_bad_input, op_model_sync_texture(&model, 0, NULL, 2, 2, pal));
	mu_assert_int_eq(Success, op_model_sync_texture(&model, 0, px, 2, 2, pal));
	op_indexed_free(&out);
}

/*----------------------------------------------------------------------------
 * Integration: the builtins on real rasters
 *--------------------------------------------------------------------------*/

MU_TEST(model_builtins_report_parts_materials_and_warnings)
{
	char buf[256];
	int count, i, found = 0;

	mu_check(have_builtins());

	op_fixture_tga(at("a.tga"), 4, 4);
	op_fixture_model(DIR_, "a.tga", "gone.bmp");
	mu_assert_int_eq(Success, obj_load(at("quad.obj")));
	mu_assert_int_eq(1, CALL(FnIi, "ObjPartCount")(0)); /* OBJ_PART_GROUP: "quad" */
	mu_assert_int_eq(2, CALL(FnIi, "ObjPartCount")(1)); /* OBJ_PART_MATERIAL */
	mu_assert_int_eq(Success, CALL(FnKIBufN, "ObjPartName")(0, 0, buf, sizeof(buf)));
	mu_check(strcmp(buf, "quad") == 0);
	mu_assert_int_eq(Success, CALL(FnKIBufN, "ObjPartName")(1, 1, buf, sizeof(buf)));
	mu_check(strcmp(buf, "B") == 0);
	mu_assert_int_eq(Success, CALL(FnKIBufN, "ObjPartName")(1, 0, buf, 2));
	mu_check(strcmp(buf, "A") == 0);
	mu_assert_int_eq(Err_range, CALL(FnKIBufN, "ObjPartName")(1, 2, buf, sizeof(buf)));
	mu_assert_int_eq(Err_range, CALL(FnKIBufN, "ObjPartName")(2, 0, buf, sizeof(buf)));
	mu_assert_int_eq(-1, CALL(FnIi, "ObjPartCount")(7));
	count = CALL(FnI, "ObjWarningCount")();
	mu_check(count >= 1);
	for (i = 0; i < count; i++) {
		mu_assert_int_eq(Success, CALL(FnIBufN, "ObjWarning")(i, buf, sizeof(buf)));
		found += strstr(buf, "gone.bmp") != NULL;
	}
	mu_assert_int_eq(1, found);
	mu_assert_int_eq(Err_range, CALL(FnIBufN, "ObjWarning")(count, buf, sizeof(buf)));
	/* truncated to the buffer, always terminated */
	mu_assert_int_eq(Success, CALL(FnIBufN, "ObjWarning")(0, buf, 5));
	mu_assert_int_eq(4, (int)strlen(buf));
	mu_assert_int_eq(Err_bad_input, CALL(FnIBufN, "ObjWarning")(0, buf, 0));
	mu_assert_int_eq(1, CALL(FnI, "ObjTextureCount")());

	/* refused loads: the error and nothing loaded */
	mu_assert_int_eq(Err_no_file, obj_load(at("nothing.obj")));
	mu_assert_int_eq(0, CALL(FnI, "ObjTextureCount")());
	mu_assert_int_eq(0, CALL(FnIi, "ObjPartCount")(1));
	op_fixture_text(at("nouv.obj"), "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
	mu_assert_int_eq(Err_wrong_type, obj_load(at("nouv.obj")));
	mu_assert_int_eq(Err_bad_input, obj_load(NULL));

	/* ObjFree empties it */
	mu_assert_int_eq(Success, obj_load(at("quad.obj")));
	CALL(FnV, "ObjFree")();
	mu_assert_int_eq(0, CALL(FnI, "ObjTextureCount")());
	mu_assert_int_eq(0, CALL(FnI, "ObjWarningCount")());
}

MU_TEST(cropped_textures_are_flagged_and_keep_original_size_in_info)
{
	char path[1024];
	int slot = -1, w = 0, h = 0;

	mu_check(have_builtins());

	two_textures(10, 6, 6, 6); /* a is cropped to 6 x 6, b is not */
	mu_assert_int_eq(Success, obj_load(at("quad.obj")));
	mu_assert_int_eq(2, CALL(FnI, "ObjTextureCount")());
	mu_assert_int_eq(1, CALL(FnPPI, "ObjTexturePlanSizes")(&w, &h));
	mu_assert_int_eq(6, w);
	mu_assert_int_eq(6, h);
	mu_assert_int_eq(1, CALL(FnIi, "ObjTextureIsCropped")(0));
	mu_assert_int_eq(0, CALL(FnIi, "ObjTextureIsCropped")(1));
	mu_assert_int_eq(0, CALL(FnIi, "ObjTextureIsCropped")(2));
	mu_assert_int_eq(Success, CALL(FnInfo, "ObjTextureInfo")(0, path, sizeof(path), &slot, &w, &h));
	mu_check(strstr(path, "frames/a.tga") != NULL);
	mu_assert_int_eq(OP_SLOT_KD, slot);
	mu_assert_int_eq(10, w); /* the size on disk */
	mu_assert_int_eq(6, h);
	mu_assert_int_eq(Success, CALL(FnInfo, "ObjTextureInfo")(1, path, sizeof(path), &slot, &w, &h));
	mu_check(strstr(path, "frames/b.bmp") != NULL);
	mu_assert_int_eq(6, w);
	mu_assert_int_eq(Err_range,
					 CALL(FnInfo, "ObjTextureInfo")(2, path, sizeof(path), &slot, &w, &h));
	/* the island map is built at the cropped size once the plan is made */
	mu_assert_int_eq(6, op_module_model()->tex_w);
	mu_check(op_module_model()->island_map != NULL);
}

/* The frame, the palette handed back and the shadow copy all say the same,
 * and the palette is the texture's own colours. */
MU_TEST(import_writes_pixels_palette_and_shadow_copy_that_agree)
{
	int cmap[768];
	int w, h, x, y, i;
	const OpModel* m;

	mu_check(have_builtins());

	two_textures(8, 7, 6, 9); /* target 6 x 7: a loses 2 columns, b its 2 top rows */
	mu_assert_int_eq(Success, obj_load(at("quad.obj")));
	mu_assert_int_eq(2, CALL(FnPPI, "ObjTexturePlanSizes")(&w, &h));
	mu_assert_int_eq(6, w);
	mu_assert_int_eq(7, h);

	/* a frame of another size is refused before anything changes */
	frame_open(8, 7);
	mu_assert_int_eq(Err_wrong_res, CALL(FnImport, "ObjTextureImport")(0, &frame, cmap, 0));
	mu_check(op_module_model()->textures[0].pixels == NULL);
	mu_assert_int_eq(Err_bad_input, CALL(FnImport, "ObjTextureImport")(0, NULL, cmap, 0));

	frame_open(w, h);
	for (i = 0; i < 768; i++) {
		cmap[i] = -1;
	}
	mu_assert_int_eq(Success, CALL(FnImport, "ObjTextureImport")(0, &frame, cmap, 0));
	m = op_module_model();
	mu_check(m->textures[0].pixels != NULL);
	mu_check(!m->textures[0].alpha);
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			int ix = (int)pj_get_dot((Raster*)&frame, x, y);
			unsigned long want = op_fixture_tga_rgb(x, y); /* a is only cropped on the right */
			unsigned long got = ((unsigned long)cmap[ix * 3] << 16) |
								((unsigned long)cmap[ix * 3 + 1] << 8) |
								(unsigned long)cmap[ix * 3 + 2];

			mu_assert_int_eq(ix, m->textures[0].pixels[y * w + x]);
			mu_check(got == want);
			mu_check(m->textures[0].rgb[ix] == want);
		}
	}
	for (i = 0; i < 256; i++) {
		mu_assert_int_eq(m->textures[0].pal[i][0], cmap[i * 3]);
		mu_assert_int_eq(m->textures[0].pal[i][1], cmap[i * 3 + 1]);
		mu_assert_int_eq(m->textures[0].pal[i][2], cmap[i * 3 + 2]);
	}

	/* b is indexed: indices and palette exactly as in the file, rows from
	 * the bottom kept */
	mu_assert_int_eq(Success, CALL(FnImport, "ObjTextureImport")(1, &frame, cmap, 0));
	m = op_module_model();
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			int ix = (int)pj_get_dot((Raster*)&frame, x, y);

			mu_assert_int_eq(op_fixture_bmp_index(x, y + 2), ix);
			mu_assert_int_eq(ix, m->textures[1].pixels[y * w + x]);
		}
	}
	for (i = 0; i < 16; i++) {
		unsigned long c = op_fixture_bmp_pal(i);

		mu_assert_int_eq((int)(c >> 16), cmap[i * 3]);
		mu_assert_int_eq((int)((c >> 8) & 0xff), cmap[i * 3 + 1]);
		mu_assert_int_eq((int)(c & 0xff), cmap[i * 3 + 2]);
		mu_check(m->textures[1].rgb[i] == c);
	}
	/* texture 0's shadow is untouched by texture 1's import */
	mu_check(m->textures[0].rgb[m->textures[0].pixels[0]] == op_fixture_tga_rgb(0, 0));

	/* alpha: asked for, keyed and remembered; the flag can be changed */
	mu_assert_int_eq(0, CALL(FnIi, "ObjTextureGetAlpha")(0));
	mu_assert_int_eq(Success, CALL(FnImport, "ObjTextureImport")(0, &frame, cmap, OP_IMPORT_ALPHA));
	mu_assert_int_eq(1, CALL(FnIi, "ObjTextureGetAlpha")(0));
	mu_assert_int_eq(0, cmap[0] + cmap[1] + cmap[2]); /* index 0 is the key, black */
	CALL(FnSetAlpha, "ObjTextureSetAlpha")(0, 0);
	mu_assert_int_eq(0, CALL(FnIi, "ObjTextureGetAlpha")(0));
	CALL(FnSetAlpha, "ObjTextureSetAlpha")(9, 1); /* out of range: nothing */
	mu_assert_int_eq(0, CALL(FnIi, "ObjTextureGetAlpha")(9));

	/* a texture file that went away since loading: the error, and a warning
	 * the script can show */
	remove(at("a.tga"));
	i = CALL(FnI, "ObjWarningCount")();
	mu_check(CALL(FnImport, "ObjTextureImport")(0, &frame, cmap, 0) < Success);
	mu_assert_int_eq(i + 1, CALL(FnI, "ObjWarningCount")());
	mu_assert_int_eq(Err_range, CALL(FnImport, "ObjTextureImport")(2, &frame, cmap, 0));
}

MU_TEST(sync_refills_shadow_from_a_painted_frame)
{
	int cmap[768];
	int w, h, x, y, i;
	const OpModel* m;

	mu_check(have_builtins());

	two_textures(6, 6, 6, 6);
	mu_assert_int_eq(Success, obj_load(at("quad.obj")));
	mu_assert_int_eq(0, CALL(FnPPI, "ObjTexturePlanSizes")(&w, &h));
	frame_open(w, h);
	mu_assert_int_eq(Success, CALL(FnImport, "ObjTextureImport")(1, &frame, cmap, 0));
	for (i = 0; i < 256; i++) {
		frame_cmap.ctab[i].r = (UBYTE)cmap[i * 3];
		frame_cmap.ctab[i].g = (UBYTE)cmap[i * 3 + 1];
		frame_cmap.ctab[i].b = (UBYTE)cmap[i * 3 + 2];
	}
	/* paint: a stroke of index 200 and a new colour for it */
	for (x = 0; x < w; x++) {
		pj_put_dot((Raster*)&frame, 200, x, 2);
	}
	frame_cmap.ctab[200].r = 1;
	frame_cmap.ctab[200].g = 2;
	frame_cmap.ctab[200].b = 3;
	m = op_module_model();
	mu_check(m->textures[1].pixels[2 * w] != 200);
	mu_assert_int_eq(Success, CALL(FnSync, "ObjTextureSync")(1, &frame));
	m = op_module_model();
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			mu_assert_int_eq((int)pj_get_dot((Raster*)&frame, x, y),
							 m->textures[1].pixels[y * w + x]);
		}
	}
	mu_assert_int_eq(200, m->textures[1].pixels[2 * w + 3]);
	mu_check(m->textures[1].rgb[200] == 0x010203u);
	mu_assert_int_eq(3, m->textures[1].pal[200][2]);

	/* resume: a texture never imported in this run is filled by sync alone */
	mu_check(m->textures[0].pixels == NULL);
	mu_assert_int_eq(Success, CALL(FnSync, "ObjTextureSync")(0, &frame));
	mu_check(op_module_model()->textures[0].pixels != NULL);
	mu_assert_int_eq(200, op_module_model()->textures[0].pixels[2 * w]);

	frame_open(w + 1, h);
	mu_assert_int_eq(Err_wrong_res, CALL(FnSync, "ObjTextureSync")(0, &frame));
	mu_assert_int_eq(Err_bad_input, CALL(FnSync, "ObjTextureSync")(0, NULL));
	frame.cmap = NULL;
	mu_assert_int_eq(Err_bad_input, CALL(FnSync, "ObjTextureSync")(0, &frame));
	frame.cmap = &frame_cmap;
	mu_assert_int_eq(Err_range, CALL(FnSync, "ObjTextureSync")(5, &frame));
}

MU_TEST(model_without_maps_takes_one_file_for_every_material)
{
	char path[1024];
	int cmap[768];
	int slot, w, h;
	const OpModel* m;

	mu_check(have_builtins());

	op_fixture_model(DIR_, NULL, NULL);
	op_fixture_tga(at("picked.tga"), 5, 3);
	mu_assert_int_eq(Success, obj_load(at("quad.obj")));
	mu_assert_int_eq(0, CALL(FnI, "ObjTextureCount")());
	mu_assert_int_eq(0, CALL(FnPPI, "ObjTexturePlanSizes")(&w, &h));
	mu_assert_int_eq(0, w);
	mu_assert_int_eq(0, h);
	mu_check(CALL(FnS, "ObjTextureAddFile")((char*)at("nothing.tga")) < Success);
	mu_assert_int_eq(0, CALL(FnI, "ObjTextureCount")());
	mu_assert_int_eq(Success, CALL(FnS, "ObjTextureAddFile")((char*)at("picked.tga")));
	mu_assert_int_eq(1, CALL(FnI, "ObjTextureCount")());
	m = op_module_model();
	mu_assert_int_eq(0, op_model_material_texture(m, 0, OP_SLOT_KD));
	mu_assert_int_eq(0, op_model_material_texture(m, 1, OP_SLOT_KD));
	mu_assert_int_eq(-1, op_model_material_texture(m, 0, OP_SLOT_KS));
	mu_assert_int_eq(Success, CALL(FnInfo, "ObjTextureInfo")(0, path, sizeof(path), &slot, &w, &h));
	mu_check(strstr(path, "picked.tga") != NULL);
	mu_assert_int_eq(OP_SLOT_KD, slot);
	mu_assert_int_eq(5, w);
	mu_assert_int_eq(3, h);
	/* only for a model with no textures */
	mu_assert_int_eq(Err_extant, CALL(FnS, "ObjTextureAddFile")((char*)at("picked.tga")));
	mu_assert_int_eq(Err_extant, CALL(FnII, "ObjTextureAddBlank")(4, 4));
	mu_assert_int_eq(0, CALL(FnPPI, "ObjTexturePlanSizes")(&w, &h));
	mu_assert_int_eq(5, w);
	mu_assert_int_eq(3, h);
	frame_open(w, h);
	mu_assert_int_eq(Success, CALL(FnImport, "ObjTextureImport")(0, &frame, cmap, 0));
	mu_assert_int_eq(op_module_model()->textures[0].pixels[4],
					 (int)pj_get_dot((Raster*)&frame, 4, 0));
	/* with nothing loaded there is nothing to add to */
	CALL(FnV, "ObjFree")();
	mu_assert_int_eq(Err_bad_input, CALL(FnS, "ObjTextureAddFile")((char*)at("picked.tga")));
}

MU_TEST(blank_texture_of_requested_size_is_assigned_to_every_material)
{
	char path[64];
	int cmap[768];
	int slot, w, h, x, y;
	const OpModel* m;

	mu_check(have_builtins());

	op_fixture_model(DIR_, NULL, NULL);
	mu_assert_int_eq(Success, obj_load(at("quad.obj")));
	mu_assert_int_eq(Err_range, CALL(FnII, "ObjTextureAddBlank")(0, 16));
	mu_assert_int_eq(Err_range, CALL(FnII, "ObjTextureAddBlank")(16, -1));
	mu_assert_int_eq(0, CALL(FnI, "ObjTextureCount")());
	mu_assert_int_eq(Success, CALL(FnII, "ObjTextureAddBlank")(12, 5));
	mu_assert_int_eq(1, CALL(FnI, "ObjTextureCount")());
	m = op_module_model();
	mu_assert_int_eq(0, op_model_material_texture(m, 0, OP_SLOT_KD));
	mu_assert_int_eq(0, op_model_material_texture(m, 1, OP_SLOT_KD));
	strcpy(path, "x");
	mu_assert_int_eq(Success, CALL(FnInfo, "ObjTextureInfo")(0, path, sizeof(path), &slot, &w, &h));
	mu_check(path[0] == '\0');
	mu_assert_int_eq(12, w);
	mu_assert_int_eq(5, h);
	mu_assert_int_eq(0, CALL(FnIi, "ObjTextureIsCropped")(0));
	mu_assert_int_eq(0, CALL(FnPPI, "ObjTexturePlanSizes")(&w, &h));
	mu_assert_int_eq(12, w);
	mu_assert_int_eq(5, h);
	frame_open(w, h);
	mu_assert_int_eq(Success, CALL(FnImport, "ObjTextureImport")(0, &frame, cmap, 0));
	m = op_module_model();
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			mu_assert_int_eq(OP_BLANK_FILL, (int)pj_get_dot((Raster*)&frame, x, y));
			mu_assert_int_eq(OP_BLANK_FILL, m->textures[0].pixels[y * w + x]);
		}
	}
	/* black */
	mu_assert_int_eq(0, cmap[OP_BLANK_FILL * 3]);
	mu_assert_int_eq(0, cmap[OP_BLANK_FILL * 3 + 1]);
	mu_assert_int_eq(0, cmap[OP_BLANK_FILL * 3 + 2]);
	mu_assert_int_eq(0, cmap[0] + cmap[1] + cmap[2]);
	mu_check(m->textures[0].rgb[OP_BLANK_FILL] == 0x000000u);
	mu_check(m->textures[0].rgb[255] == 0xffffffu); /* top of the grey ramp */
	mu_check(m->island_map != NULL && m->tex_w == 12 && m->tex_h == 5);
}

MU_TEST_SUITE(frames_suite)
{
	MU_SUITE_CONFIGURE(&frames_setup, &frames_teardown);
	MU_RUN_TEST(material_without_active_slot_texture_is_reported_untextured);
	MU_RUN_TEST(island_map_is_built_at_the_cropped_size);
	MU_RUN_TEST(settle_without_a_known_size_and_bad_indices);
	MU_RUN_TEST(model_builtins_report_parts_materials_and_warnings);
	MU_RUN_TEST(cropped_textures_are_flagged_and_keep_original_size_in_info);
	MU_RUN_TEST(import_writes_pixels_palette_and_shadow_copy_that_agree);
	MU_RUN_TEST(sync_refills_shadow_from_a_painted_frame);
	MU_RUN_TEST(model_without_maps_takes_one_file_for_every_material);
	MU_RUN_TEST(blank_texture_of_requested_size_is_assigned_to_every_material);
}

int test_frames_run(void)
{
	MU_RUN_SUITE(frames_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
