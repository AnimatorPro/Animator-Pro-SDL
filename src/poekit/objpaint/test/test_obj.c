/* test_obj.c - the OBJ and MTL parsers, the texture set and the island map.
 *
 * Fixtures are written by the tests into OBJPAINT_TEST_DIR (under the build
 * tree), so line endings, file-name case and spaces are exactly what each
 * test says on every platform. */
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

#include "op_file.h"
#include "op_model.h"

#ifndef OBJPAINT_TEST_DIR
#define OBJPAINT_TEST_DIR "objpaint_test_files"
#endif

int test_obj_run(void);

static OpModel model;

/* Full path of a fixture; four rotating buffers so a test can hold several. */
static const char* at(const char* rel)
{
	static char buf[4][1024];
	static int next;
	char* b = buf[next];

	next = (next + 1) % 4;
	snprintf(b, sizeof(buf[0]), "%s/%s", OBJPAINT_TEST_DIR, rel);
	return b;
}

static void make_dir(const char* rel)
{
	make_dir_raw(OBJPAINT_TEST_DIR);
	make_dir_raw(at(rel));
}

static void put(const char* rel, const char* text)
{
	make_dir_raw(OBJPAINT_TEST_DIR);
	op_file_write(at(rel), text, strlen(text));
}

static void obj_setup(void)
{
	op_model_init(&model);
	make_dir_raw(OBJPAINT_TEST_DIR);
}

static void obj_teardown(void)
{
	op_model_free(&model);
}

static Errcode load_text(const char* rel, const char* text)
{
	return op_model_load_text(&model, at(rel), text, strlen(text));
}

/* The warning containing needle, or NULL. */
static const char* find_warning(const char* needle)
{
	int i;

	for (i = 0; i < op_model_warning_count(&model); i++) {
		if (strstr(op_model_warning(&model, i), needle) != NULL) {
			return op_model_warning(&model, i);
		}
	}
	return NULL;
}

static int warnings_containing(const char* needle)
{
	int i;
	int n = 0;

	for (i = 0; i < op_model_warning_count(&model); i++) {
		n += strstr(op_model_warning(&model, i), needle) != NULL;
	}
	return n;
}

static bool tri_is(const OpTri* t, uint32_t a, uint32_t b, uint32_t c)
{
	return t->v[0] == a && t->v[1] == b && t->v[2] == c;
}

static const char cube_obj[] =
	"# a unit cube, one UV square per face\n"
	"v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
	"v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
	"vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
	"vn 0 0 1\n"
	"s off\n"
	"f 5/1 6/2 7/3 8/4\n"
	"f 2/1 1/2 4/3 3/4\n"
	"f 1/1 5/2 8/3 4/4\n"
	"f 6/1 2/2 3/3 7/4\n"
	"f 8/1 7/2 3/3 4/4\n"
	"f 1/1 2/2 6/3 5/4\n";

/*----------------------------------------------------------------------------
 * OBJ
 *--------------------------------------------------------------------------*/

MU_TEST(obj_cube_with_uvs_parses_to_12_triangles)
{
	uint32_t i;

	put("cube.obj", cube_obj);
	mu_assert_int_eq(Success, op_model_load(&model, at("cube.obj")));
	mu_assert_int_eq(OP_LOAD_OK, model.load_error);
	mu_assert_int_eq(12, (int)model.tri_count);
	mu_assert_int_eq(8, (int)model.pos_count);
	mu_assert_int_eq(4, (int)model.uv_count);
	mu_assert_int_eq(1, model.part_count);
	mu_assert_string_eq("cube", model.parts[0].name);
	mu_assert_int_eq(12, (int)model.parts[0].tri_count);
	mu_assert_int_eq(1, model.material_count);
	mu_assert_int_eq(0, model.texture_count);
	mu_assert_int_eq(0, op_model_warning_count(&model));
	for (i = 0; i < model.tri_count; i++) {
		const OpTri* t = &model.tris[i];
		OpVec3 n = t->normal;

		mu_check(t->t[0] != OP_NO_UV && t->t[1] != OP_NO_UV && t->t[2] != OP_NO_UV);
		/* geometric normals of a cube are unit axis vectors */
		mu_check(fabs(op_v3_dot(n, n) - 1.0) < 1e-5);
		mu_check(fabs(n.x) + fabs(n.y) + fabs(n.z) < 1.0001f);
	}
	/* the first face (+z) faces +z */
	mu_check(model.tris[0].normal.z > 0.99f);
	mu_check(model.bmin.x == -1.0f && model.bmin.y == -1.0f && model.bmin.z == -1.0f);
	mu_check(model.bmax.x == 1.0f && model.bmax.y == 1.0f && model.bmax.z == 1.0f);
	mu_check(model.parts[0].bmax.z == 1.0f && model.materials[0].bmin.x == -1.0f);
	/* every face shares the 4 UVs: one UV island */
	mu_assert_int_eq(1, model.island_count);
}

MU_TEST(obj_all_four_face_index_forms_and_negative_indices)
{
	static const char text[] = "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
							   "vt 0 0\nvt 1 0\nvt 1 1\n"
							   "vn 0 0 1\n"
							   "f 1/1 2/2 3/3\n"          /* v/vt */
							   "f 1/1/1 2/2/1 3/3/1\n"    /* v/vt/vn */
							   "f -4/-3/-1 -3/-2/-1 -2/-1/-1\n" /* negatives */
							   "f 1 2 4\n"                /* v */
							   "f 1//1 3//1 4//1\n"       /* v//vn */
							   "f 0/1 2/2 3/3\n"          /* 0 is no index */
							   "f 1/1 2/2 9/3\n"          /* past the end */
							   "f -5/1 2/2 3/3\n"         /* before the start */
							   "f 1/4 2/2 3/3\n"          /* vt past the end */
							   "f 1//2 2//1 3//1\n"       /* vn past the end */
							   "f 1/1 2/x 3/3\n"          /* not a number */
							   "f 1 2\n"                  /* too few corners */
							   "f 99999999999999 1 2\n";  /* does not fit */
	const OpTri* t;

	mu_assert_int_eq(Success, load_text("forms.obj", text));
	mu_assert_int_eq(5, (int)model.tri_count);
	t = &model.tris[0];
	mu_check(tri_is(t, 0, 1, 2) && t->t[0] == 0 && t->t[1] == 1 && t->t[2] == 2);
	t = &model.tris[1];
	mu_check(tri_is(t, 0, 1, 2) && t->t[0] == 0 && t->t[2] == 2);
	t = &model.tris[2];
	mu_check(tri_is(t, 0, 1, 2) && t->t[0] == 0 && t->t[1] == 1 && t->t[2] == 2);
	t = &model.tris[3];
	mu_check(tri_is(t, 0, 1, 3) && t->t[0] == OP_NO_UV);
	t = &model.tris[4];
	mu_check(tri_is(t, 0, 2, 3) && t->t[0] == OP_NO_UV && t->t[2] == OP_NO_UV);
	mu_check(find_warning("8 faces could not be read") != NULL);
	mu_check(find_warning("2 faces have no UVs") != NULL);
}

MU_TEST(obj_quads_and_ngons_are_fan_triangulated)
{
	static const char text[] = "v 0 0 0\nv 1 0 0\nv 2 1 0\nv 1 2 0\nv 0 1 0\n"
							   "vt 0 0\nvt 1 0\nvt 1 1\nvt 0.5 1\nvt 0 1\n"
							   "f 1/1 2/2 3/3 4/4\n"
							   "f 1/1 2/2 3/3 4/4 5/5\n";

	mu_assert_int_eq(Success, load_text("ngon.obj", text));
	mu_assert_int_eq(2 + 3, (int)model.tri_count);
	mu_check(tri_is(&model.tris[0], 0, 1, 2));
	mu_check(tri_is(&model.tris[1], 0, 2, 3));
	mu_check(tri_is(&model.tris[2], 0, 1, 2));
	mu_check(tri_is(&model.tris[3], 0, 2, 3));
	mu_check(tri_is(&model.tris[4], 0, 3, 4));
	mu_check(model.tris[4].t[0] == 0 && model.tris[4].t[1] == 3 && model.tris[4].t[2] == 4);
}

static const char tri_vs[] = "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\n";

MU_TEST(obj_parts_follow_o_then_g_then_single)
{
	char text[1024];

	/* o present: parts at o only, g ignored; an o with no faces is dropped */
	snprintf(text, sizeof(text),
			 "%s"
			 "o Body\ng a\nf 1/1 2/2 3/3\ng b\nf 1/1 2/2 3/3\n"
			 "o Empty\n"
			 "o Head Piece\nf 1/1 2/2 3/3\n",
			 tri_vs);
	mu_assert_int_eq(Success, load_text("parts.obj", text));
	mu_assert_int_eq(2, model.part_count);
	mu_assert_string_eq("Body", model.parts[0].name);
	mu_assert_int_eq(0, (int)model.parts[0].first_tri);
	mu_assert_int_eq(2, (int)model.parts[0].tri_count);
	mu_assert_string_eq("Head Piece", model.parts[1].name);
	mu_assert_int_eq(2, (int)model.parts[1].first_tri);
	mu_assert_int_eq(1, (int)model.parts[1].tri_count);
	mu_check(model.tris[2].part == 1);

	/* no o: parts at each g, faces before the first one get the file's name */
	snprintf(text, sizeof(text),
			 "%s"
			 "f 1/1 2/2 3/3\ng left\nf 1/1 2/2 3/3\ng right\nf 1/1 2/2 3/3\nf 1/1 2/2 3/3\n"
			 "g\n",
			 tri_vs);
	mu_assert_int_eq(Success, load_text("groups.obj", text));
	mu_assert_int_eq(3, model.part_count);
	mu_assert_string_eq("groups", model.parts[0].name);
	mu_assert_string_eq("left", model.parts[1].name);
	mu_assert_string_eq("right", model.parts[2].name);
	mu_assert_int_eq(2, (int)model.parts[2].tri_count);
	mu_check(model.tris[3].part == 2);

	/* neither: one part */
	snprintf(text, sizeof(text), "%sf 1/1 2/2 3/3\nf 3/3 2/2 1/1\n", tri_vs);
	mu_assert_int_eq(Success, load_text("single.obj", text));
	mu_assert_int_eq(1, model.part_count);
	mu_assert_string_eq("single", model.parts[0].name);
	mu_assert_int_eq(2, (int)model.parts[0].tri_count);
}

MU_TEST(obj_without_any_uvs_is_refused)
{
	static const char text[] = "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nf 1 2 3\nf 1//1 2//1 3//1\n";

	mu_check(load_text("nouv.obj", text) < Success);
	mu_assert_int_eq(OP_LOAD_NO_UVS, model.load_error);
	mu_assert_string_eq("This model has no UVs.", op_load_error_text(model.load_error));
	mu_assert_int_eq(0, (int)model.tri_count);
	mu_check(model.tris == NULL && model.parts == NULL);

	/* and no faces at all is refused too */
	mu_check(load_text("empty.obj", "") < Success);
	mu_assert_int_eq(OP_LOAD_NO_FACES, model.load_error);
}

MU_TEST(obj_with_partial_uvs_warns_with_the_count)
{
	char text[1024];
	uint32_t i;
	int without = 0;

	snprintf(text, sizeof(text),
			 "%sv 1 1 0\n"
			 "f 1/1 2/2 3/3\nf 1 2 3\nf 1/1 2 3/3\nf 2/2 3/3 1/1 4/1\nf 1 2 4 3\n",
			 tri_vs);
	mu_assert_int_eq(Success, load_text("partial.obj", text));
	mu_assert_int_eq(3, (int)model.faces_without_uv);
	mu_check(find_warning("3 faces have no UVs.") != NULL);
	mu_assert_int_eq(1 + 1 + 1 + 2 + 2, (int)model.tri_count);
	for (i = 0; i < model.tri_count; i++) {
		if (model.tris[i].t[0] == OP_NO_UV) {
			mu_check(model.tris[i].t[1] == OP_NO_UV && model.tris[i].t[2] == OP_NO_UV);
			mu_check(model.tris[i].island == OP_NO_ISLAND);
			without++;
		}
	}
	mu_assert_int_eq(1 + 1 + 2, without);
}

MU_TEST(obj_crlf_lf_and_cr_line_endings_read_the_same)
{
	static const char lf[] = "o A\nv 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\n"
							 "f 1/1 2/2 3/3\n";
	static const char crlf[] = "o A\r\nv 0 0 0\r\nv 1 0 0\r\nv 0 1 0\r\nvt 0 0\r\nvt 1 0\r\n"
							   "vt 0 1\r\nf 1/1 2/2 3/3\r\n";
	static const char cr[] = "o A\rv 0 0 0\rv 1 0 0\rv 0 1 0\rvt 0 0\rvt 1 0\rvt 0 1\r"
							 "f 1/1 2/2 3/3";
	const char* texts[3];
	int i;

	texts[0] = lf;
	texts[1] = crlf;
	texts[2] = cr;
	for (i = 0; i < 3; i++) {
		put("endings.obj", texts[i]);
		mu_assert_int_eq(Success, op_model_load(&model, at("endings.obj")));
		mu_assert_int_eq(1, (int)model.tri_count);
		mu_assert_string_eq("A", model.parts[0].name);
		mu_check(model.pos[1].x == 1.0f && model.uv[2].v == 1.0f);
		mu_assert_int_eq(0, op_model_warning_count(&model));
	}
}

MU_TEST(obj_malformed_input_and_missing_files_never_crash)
{
	static const char text[] = "v 1e999 0 0\n"     /* out of float range */
							   "v 1 2\n"           /* too few */
							   "v nan inf 1\n"     /* not numbers */
							   "vt\n"              /* nothing */
							   "vt 0.5 0.5\nvt 1 0\nvt 0 1\n"
							   "f 1/1 2/2 3/3 # a comment\n"
							   "f\n"
							   "usemtl\n"
							   "mtllib\n"
							   "o\n"
							   "curv 0 1 1 2\n"
							   "\x01\x02\xff\xfe garbage \x7f\n"
							   "f 1/1/ 2/2/ 3/3/\n"
							   "f 1/-99999999999/1 2 3\n"
							   "#\n\n\n";
	char* big;
	size_t i;
	unsigned seed = 12345u;

	mu_assert_int_eq(Success, load_text("bad.obj", text));
	mu_assert_int_eq(3, (int)model.pos_count); /* malformed v lines still count */
	mu_assert_int_eq(4, (int)model.uv_count);
	mu_assert_int_eq(1, (int)model.tri_count);
	mu_check(model.pos[0].x == 0.0f);
	mu_check(find_warning("4 vertex lines could not be read") != NULL);
	mu_check(find_warning("faces could not be read") != NULL);

	/* a model that cannot be opened */
	mu_check(op_model_load(&model, at("no such file.obj")) == Err_no_file);
	mu_assert_int_eq(OP_LOAD_NOT_FOUND, model.load_error);
	mu_check(op_model_load(&model, NULL) == Err_no_file);
	mu_check(op_model_load(&model, OBJPAINT_TEST_DIR) == Err_no_file); /* a directory */

	/* not NUL-terminated: the parser must stop at size */
	mu_assert_int_eq(Success, op_model_load_text(&model, at("cut.obj"),
												 "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\n"
												 "f 1/1 2/1 3/1\nf 1/1 2/1 3/19999",
												 strlen("v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\n"
														"f 1/1 2/1 3/1\nf 1/1 2/1 3/1")));
	mu_assert_int_eq(2, (int)model.tri_count);

	/* pseudo-random statements: whatever comes back, nothing crashes */
	big = (char*)malloc(65536);
	mu_check(big != NULL);
	for (i = 0; i < 200; i++) {
		static const char* const pieces[] = {
			"v ",  "vt ",    "f ",     "o ", "g ",       "usemtl ", "mtllib ", "1",  "-1", "/",
			"//",  "0",      " ",      "\n", "\r\n",     "\r",      "2147483648", ".", "e9", "#",
			"-3/", "4/-2/1", "1e-50 ", "\t", "99999999", "-",       "x",       "+",  "\0", "vn 0 0 1\n"};
		size_t len = 0;

		while (len < 60000) {
			const char* piece;
			size_t n;

			seed = seed * 1103515245u + 12345u;
			piece = pieces[(seed >> 16) % (sizeof(pieces) / sizeof(pieces[0]))];
			n = piece[0] == '\0' ? 1 : strlen(piece);
			memcpy(big + len, piece, n);
			len += n;
		}
		op_model_load_text(&model, at("fuzz.obj"), big, len);
		mu_check(model.load_error != OP_LOAD_OK || model.tri_count > 0);
		if (model.load_error == OP_LOAD_OK) {
			uint32_t k;

			for (k = 0; k < model.tri_count; k++) {
				const OpTri* t = &model.tris[k];

				mu_check(t->v[0] < model.pos_count && t->v[1] < model.pos_count &&
						 t->v[2] < model.pos_count);
				mu_check(t->t[0] == OP_NO_UV || t->t[0] < model.uv_count);
				mu_check(t->part < model.part_count && t->material < model.material_count);
			}
			mu_assert_int_eq(Success, op_model_build_island_map(&model, 16, 16));
		}
		mu_check(op_model_warning_count(&model) <= OP_MAX_WARNINGS);
	}
	free(big);
}

MU_TEST(warnings_are_capped_with_a_last_line_saying_so)
{
	char text[16384];
	size_t len;
	int i;

	len = (size_t)snprintf(text, sizeof(text), "%sf 1/1 2/2 3/3\n", tri_vs);
	for (i = 0; i < 100; i++) {
		len += (size_t)snprintf(text + len, sizeof(text) - len, "mtllib missing%d.mtl\n", i);
	}
	mu_assert_int_eq(Success, load_text("manywarn.obj", text));
	mu_assert_int_eq(OP_MAX_WARNINGS, op_model_warning_count(&model));
	mu_check(strstr(op_model_warning(&model, OP_MAX_WARNINGS - 1), "more warnings") != NULL);
	mu_check(op_model_warning(&model, OP_MAX_WARNINGS) == NULL);
	mu_check(op_model_warning(&model, -1) == NULL);
}

/*----------------------------------------------------------------------------
 * MTL
 *--------------------------------------------------------------------------*/

/* The bytes a map reference spans in its MTL. */
static bool map_token_is(const OpMaterial* mat, int slot, const char* mtl_text, const char* want)
{
	const OpMapRef* r = &mat->map[slot];

	return r->file != NULL && strlen(want) == r->len && memcmp(mtl_text + r->at, want, r->len) == 0 &&
		   strcmp(r->file, want) == 0;
}

MU_TEST(mtl_maps_per_slot_and_kd_colour)
{
	static const char mtl[] = "# slots\r\n"
							  "newmtl Skin\r\n"
							  "Ka 0 0 0\r\n"
							  "Kd 0.25 0.5 1\r\n"
							  "map_Kd -o 0.5 0.5 -s 2 2 1 -bm 0.3 kd.png\r\n"
							  "map_Ks ks.png\r\n"
							  "map_Ke ke.png  \r\n"
							  "map_Ns -clamp on ns.png\r\n"
							  "map_d d.png\r\n"
							  "bump -bm 1 bump.png\r\n"
							  "newmtl Grey\r\n"
							  "Kd 0.5\r\n"
							  "map_Bump bump.png\r\n";
	char text[1024];
	const OpMaterial* skin;
	const OpMaterial* grey;
	static const char* const files[] = {"kd.png", "ks.png", "ke.png", "ns.png", "d.png",
										"bump.png"};
	int s;

	make_dir("slots");
	for (s = 0; s < OP_SLOT_COUNT; s++) {
		char rel[64];

		snprintf(rel, sizeof(rel), "slots/%s", files[s]);
		put(rel, "x");
	}
	put("slots/slots.mtl", mtl);
	snprintf(text, sizeof(text), "mtllib slots.mtl\n%susemtl Skin\nf 1/1 2/2 3/3\nusemtl Grey\n"
								 "f 1/1 2/2 3/3\n",
			 tri_vs);
	put("slots/slots.obj", text);
	mu_assert_int_eq(Success, op_model_load(&model, at("slots/slots.obj")));
	mu_assert_int_eq(2, model.material_count);
	mu_assert_int_eq(1, model.mtl_count);
	skin = &model.materials[0];
	grey = &model.materials[1];
	mu_assert_string_eq("Skin", skin->name);
	mu_check(skin->defined && grey->defined);
	mu_check(skin->kd[0] == 0.25f && skin->kd[1] == 0.5f && skin->kd[2] == 1.0f);
	mu_check(grey->kd[0] == 0.5f && grey->kd[1] == 0.5f && grey->kd[2] == 0.5f);
	for (s = 0; s < OP_SLOT_COUNT; s++) {
		mu_check(skin->texture[s] == s);
		mu_check(map_token_is(skin, s, mtl, files[s]));
		mu_check(model.textures[s].slot == s);
		mu_check(strstr(model.textures[s].path, files[s]) != NULL);
	}
	mu_assert_int_eq(OP_SLOT_COUNT, model.texture_count);
	mu_check(grey->texture[OP_SLOT_KD] == -1 && grey->texture[OP_SLOT_BUMP] == OP_SLOT_BUMP);
	/* options are skipped with one warning for the whole load */
	mu_assert_int_eq(1, warnings_containing("Options on map statements are ignored"));
	mu_assert_int_eq(1, op_model_warning_count(&model));
}

MU_TEST(mtl_paths_with_spaces_backslashes_and_wrong_case_resolve)
{
	static const char mtl[] = "newmtl Wood\n"
							  "map_Kd Tex Dir\\wood GRAIN.PNG\n"
							  "newmtl Abs\n"
							  "map_Kd C:\\Users\\someone\\Desktop\\Metal.png\n"
							  "newmtl Up\n"
							  "map_Kd ../shared/./up.png\n";
	char text[1024];
	char found[256];
	const OpMaterial* wood;

	make_dir("paths");
	make_dir("paths/model");
	make_dir("paths/model/Tex Dir");
	make_dir("paths/shared");
	put("paths/model/Tex Dir/Wood Grain.png", "x");
	put("paths/model/metal.png", "x");
	put("paths/shared/up.png", "x");
	put("paths/model/My Materials.mtl", mtl);
	snprintf(text, sizeof(text), "mtllib My Materials.mtl\n%s"
								 "usemtl Wood\nf 1/1 2/2 3/3\nusemtl Abs\nf 1/1 2/2 3/3\n"
								 "usemtl Up\nf 1/1 2/2 3/3\n",
			 tri_vs);
	put("paths/model/model.obj", text);
	mu_assert_int_eq(Success, op_model_load(&model, at("paths/model/model.obj")));
	mu_assert_int_eq(0, op_model_warning_count(&model));
	mu_assert_int_eq(3, model.texture_count);
	wood = &model.materials[0];
	mu_assert_string_eq("Tex Dir\\wood GRAIN.PNG", wood->map[OP_SLOT_KD].file);
	mu_check(op_file_exists(model.textures[0].path));
	mu_check(strchr(model.textures[0].path, '\\') == NULL);
	mu_check(op_file_exists(model.textures[1].path)); /* by its file name beside the MTL */
	mu_check(op_file_exists(model.textures[2].path));
	mu_check(strstr(model.textures[2].path, "shared/up.png") != NULL);
	mu_check(strstr(model.textures[2].path, "./") == NULL);

	/* the directory scan itself, which case-sensitive file systems rely on */
	mu_check(op_dir_find_ci(at("paths/model/Tex Dir"), "WOOD grain.png", found, sizeof(found)));
	mu_assert_string_eq("Wood Grain.png", found);
	mu_check(!op_dir_find_ci(at("paths/model/Tex Dir"), "oak.png", found, sizeof(found)));
	mu_check(!op_dir_find_ci(at("paths/nowhere"), "x", found, sizeof(found)));
}

MU_TEST(mtl_missing_file_leaves_materials_untextured)
{
	char text[1024];
	int s;

	make_dir("nomtl");
	snprintf(text, sizeof(text), "mtllib gone.mtl\n%susemtl Paint\nf 1/1 2/2 3/3\n", tri_vs);
	put("nomtl/nomtl.obj", text);
	mu_assert_int_eq(Success, op_model_load(&model, at("nomtl/nomtl.obj")));
	mu_assert_int_eq(OP_LOAD_OK, model.load_error);
	mu_check(find_warning("Material file not found: gone.mtl") != NULL);
	mu_assert_int_eq(1, model.material_count);
	mu_assert_string_eq("Paint", model.materials[0].name);
	mu_check(!model.materials[0].defined);
	for (s = 0; s < OP_SLOT_COUNT; s++) {
		mu_check(model.materials[0].texture[s] == -1);
	}
	mu_assert_int_eq(0, model.texture_count);
	/* no "not defined" noise when there is no MTL at all */
	mu_check(find_warning("not defined") == NULL);

	/* a map whose file is missing leaves that slot untextured */
	put("nomtl/half.mtl", "newmtl Paint\nmap_Kd here.png\nmap_Ks gone.png\nnewmtl Other\n");
	put("nomtl/here.png", "x");
	snprintf(text, sizeof(text),
			 "mtllib half.mtl\n%susemtl Paint\nf 1/1 2/2 3/3\nusemtl Ghost\nf 1/1 2/2 3/3\n",
			 tri_vs);
	put("nomtl/half.obj", text);
	mu_assert_int_eq(Success, op_model_load(&model, at("nomtl/half.obj")));
	mu_check(find_warning("Texture not found: gone.png") != NULL);
	mu_check(find_warning("Material not defined: Ghost") != NULL);
	mu_check(model.materials[0].texture[OP_SLOT_KD] == 0);
	mu_check(model.materials[0].texture[OP_SLOT_KS] == -1);
	mu_assert_int_eq(1, model.texture_count);
	mu_assert_int_eq(3, model.material_count); /* Paint, Other, then Ghost */
	mu_assert_string_eq("Ghost", model.materials[2].name);
}

MU_TEST(texture_set_is_deduplicated_in_mtl_then_slot_order)
{
	static const char mtl[] = "newmtl A\nmap_Ks b.png\nmap_Kd a.png\n"
							  "newmtl Unused\nmap_Kd z.png\n"
							  "newmtl B\nmap_bump c.png\nmap_Kd b.png\nmap_Ks ./a.png\n";
	char text[1024];
	const OpMaterial* a;
	const OpMaterial* b;

	make_dir("set");
	put("set/a.png", "x");
	put("set/b.png", "x");
	put("set/c.png", "x");
	put("set/z.png", "x");
	put("set/set.mtl", mtl);
	/* faces use B before A: the order is the MTL's, not the faces' */
	snprintf(text, sizeof(text),
			 "mtllib set.mtl\n%susemtl B\nf 1/1 2/2 3/3\nusemtl A\nf 1/1 2/2 3/3\n", tri_vs);
	put("set/set.obj", text);
	mu_assert_int_eq(Success, op_model_load(&model, at("set/set.obj")));
	mu_assert_int_eq(3, model.material_count);
	mu_assert_string_eq("A", model.materials[0].name);
	mu_assert_string_eq("B", model.materials[2].name);
	mu_assert_int_eq(3, model.texture_count);
	mu_check(strstr(model.textures[0].path, "a.png") != NULL); /* A's Kd */
	mu_check(strstr(model.textures[1].path, "b.png") != NULL); /* A's Ks */
	mu_check(strstr(model.textures[2].path, "c.png") != NULL); /* B's bump */
	mu_check(model.textures[0].slot == OP_SLOT_KD && model.textures[1].slot == OP_SLOT_KS &&
			 model.textures[2].slot == OP_SLOT_BUMP);
	a = &model.materials[0];
	b = &model.materials[2];
	mu_check(a->texture[OP_SLOT_KD] == 0 && a->texture[OP_SLOT_KS] == 1);
	mu_check(b->texture[OP_SLOT_KD] == 1 && b->texture[OP_SLOT_KS] == 0 &&
			 b->texture[OP_SLOT_BUMP] == 2);
	/* no face uses Unused, so its map is no frame */
	mu_check(model.materials[1].texture[OP_SLOT_KD] == -1);
	mu_check(model.tris[0].material == 2 && model.tris[1].material == 0);
}

/*----------------------------------------------------------------------------
 * Islands
 *--------------------------------------------------------------------------*/

MU_TEST(island_map_labels_two_islands_and_leaves_gaps_zero)
{
	/* Two UV squares, each two triangles sharing a diagonal.  The left one
	 * uses duplicated vt lines for the shared corners, which still join. */
	static const char text[] = "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
							   "vt 0 0\nvt 0.25 0\nvt 0.25 0.25\nvt 0 0.25\n"
							   "vt 0 0\nvt 0.25 0.25\n"
							   "vt 0.5 0.5\nvt 1 0.5\nvt 1 1\nvt 0.5 1\n"
							   "f 1/1 2/2 3/3\nf 1/5 3/6 4/4\n"
							   "f 1/7 2/8 3/9\nf 1/7 3/9 4/10\n";
	int x, y;
	int counts[3] = {0, 0, 0};

	mu_assert_int_eq(Success, load_text("islands.obj", text));
	mu_assert_int_eq(2, model.island_count);
	mu_check(model.tris[0].island == 0 && model.tris[1].island == 0);
	mu_check(model.tris[2].island == 1 && model.tris[3].island == 1);
	mu_check(model.island_map == NULL);
	mu_assert_int_eq(Success, op_model_build_island_map(&model, 8, 8));
	mu_check(model.tex_w == 8 && model.tex_h == 8);
	for (y = 0; y < 8; y++) {
		for (x = 0; x < 8; x++) {
			int id = op_model_island_at(&model, x, y);

			mu_check(id >= 0 && id <= 2);
			counts[id]++;
			/* island 1: u 0..0.25, v 0..0.25 -> columns 0-1, rows 6-7 */
			mu_assert_int_eq((x < 2 && y >= 6) ? 1 : (x >= 4 && y < 4) ? 2 : 0, id);
		}
	}
	mu_assert_int_eq(4, counts[1]);
	mu_assert_int_eq(16, counts[2]);
	mu_assert_int_eq(64 - 20, counts[0]);
	mu_assert_int_eq(0, op_model_island_at(&model, 8, 0));
	mu_assert_int_eq(0, op_model_island_at(&model, -1, 0));
	mu_check(op_model_build_island_map(&model, 0, 8) == Err_range);
	mu_check(op_model_build_island_map(&model, 8, OP_MAX_TEX_SIDE + 1) == Err_range);
}

MU_TEST(island_map_is_conservative_for_a_diagonal_edge)
{
	/* One triangle (0,0) (1,0) (0,1) in UV at 4x4: texels on the diagonal are
	 * covered in part, so they are in; the three beyond it are not. */
	static const char text[] = "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\n"
							   "f 1/1 2/2 3/3\n";
	int x, y;

	mu_assert_int_eq(Success, load_text("diag.obj", text));
	mu_assert_int_eq(Success, op_model_build_island_map(&model, 4, 4));
	for (y = 0; y < 4; y++) {
		for (x = 0; x < 4; x++) {
			/* texel row y is v in [1 - (y+1)/4, 1 - y/4]; u + v < 1 inside */
			mu_assert_int_eq(x <= y ? 1 : 0, op_model_island_at(&model, x, y));
		}
	}
}

MU_TEST(uv_outside_0_1_wraps_and_v_is_flipped)
{
	static const char text[] = "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
							   "vt 1 0\nvt 1.5 0\nvt 1 0.5\n"
							   "vt -1 -1\nvt -0.75 -1\nvt -1 -0.75\n"
							   "f 1/1 2/2 3/3\nf 1/4 2/5 3/6\n";
	int tx, ty;

	/* the mapping itself */
	op_uv_texel(0.0f, 0.0f, 8, 8, &tx, &ty);
	mu_check(tx == 0 && ty == 0); /* v = 0 is the bottom: row 8 wraps to 0 */
	op_uv_texel(0.0f, 0.01f, 8, 8, &tx, &ty);
	mu_check(tx == 0 && ty == 7);
	op_uv_texel(0.0f, 0.99f, 8, 8, &tx, &ty);
	mu_check(ty == 0);
	op_uv_texel(1.25f, 0.5f, 8, 8, &tx, &ty);
	mu_check(tx == 2 && ty == 4);
	op_uv_texel(-0.25f, 1.5f, 8, 8, &tx, &ty);
	mu_check(tx == 6 && ty == 4);
	op_uv_texel(1e30f, -1e30f, 8, 8, &tx, &ty);
	mu_check(tx >= 0 && tx < 8 && ty >= 0 && ty < 8);

	mu_assert_int_eq(Success, load_text("wrap.obj", text));
	mu_assert_int_eq(2, model.island_count);
	mu_assert_int_eq(Success, op_model_build_island_map(&model, 8, 8));
	/* u 1..1.5 -> columns 0-3; v 0..0.5 -> the bottom rows 4-7 */
	mu_check(op_model_island_at(&model, 0, 7) == 1);
	mu_check(op_model_island_at(&model, 3, 7) == 1);
	mu_check(op_model_island_at(&model, 0, 4) == 1);
	mu_check(op_model_island_at(&model, 3, 4) == 0); /* beyond the hypotenuse */
	mu_check(op_model_island_at(&model, 0, 3) == 0);
	mu_check(op_model_island_at(&model, 4, 7) == 0);
	mu_check(op_model_island_at(&model, 3, 3) == 0);
	/* u -1..-0.75 -> columns 0-1, v -1..-0.75 -> rows 6-7, under the first
	 * triangle, which wins */
	mu_check(op_model_island_at(&model, 0, 6) == 1);
}

/*----------------------------------------------------------------------------
 * Helpers
 *--------------------------------------------------------------------------*/

MU_TEST(paths_normalise_and_join)
{
	char* s;

	s = op_path_normalize("a\\b\\..\\c/./d//e");
	mu_assert_string_eq("a/c/d/e", s);
	free(s);
	s = op_path_normalize("../../x/../y");
	mu_assert_string_eq("../../y", s);
	free(s);
	s = op_path_normalize("/../a");
	mu_assert_string_eq("/a", s);
	free(s);
	s = op_path_normalize("C:\\a\\..\\b");
	mu_assert_string_eq("C:/b", s);
	free(s);
	s = op_path_join("dir/sub", "../tex.png");
	mu_assert_string_eq("dir/tex.png", s);
	free(s);
	s = op_path_join("dir", "/abs/tex.png");
	mu_assert_string_eq("/abs/tex.png", s);
	free(s);
	s = op_path_dir("file.obj");
	mu_assert_string_eq(".", s);
	free(s);
	s = op_path_dir("/file.obj");
	mu_assert_string_eq("/", s);
	free(s);
	s = op_path_dir("a/b\\c.obj");
	mu_assert_string_eq("a/b", s);
	free(s);
	mu_assert_string_eq("c.obj", op_path_base("a/b\\c.obj"));
	mu_check(op_path_is_absolute("C:\\x") && op_path_is_absolute("/x") &&
			 !op_path_is_absolute("x/y") && !op_path_is_absolute("C:x"));
	mu_check(op_path_resolve(at(""), "") == NULL);
}

MU_TEST_SUITE(obj_suite)
{
	MU_SUITE_CONFIGURE(&obj_setup, &obj_teardown);
	MU_RUN_TEST(obj_cube_with_uvs_parses_to_12_triangles);
	MU_RUN_TEST(obj_all_four_face_index_forms_and_negative_indices);
	MU_RUN_TEST(obj_quads_and_ngons_are_fan_triangulated);
	MU_RUN_TEST(obj_parts_follow_o_then_g_then_single);
	MU_RUN_TEST(obj_without_any_uvs_is_refused);
	MU_RUN_TEST(obj_with_partial_uvs_warns_with_the_count);
	MU_RUN_TEST(obj_crlf_lf_and_cr_line_endings_read_the_same);
	MU_RUN_TEST(obj_malformed_input_and_missing_files_never_crash);
	MU_RUN_TEST(warnings_are_capped_with_a_last_line_saying_so);
	MU_RUN_TEST(mtl_maps_per_slot_and_kd_colour);
	MU_RUN_TEST(mtl_paths_with_spaces_backslashes_and_wrong_case_resolve);
	MU_RUN_TEST(mtl_missing_file_leaves_materials_untextured);
	MU_RUN_TEST(texture_set_is_deduplicated_in_mtl_then_slot_order);
	MU_RUN_TEST(island_map_labels_two_islands_and_leaves_gaps_zero);
	MU_RUN_TEST(island_map_is_conservative_for_a_diagonal_edge);
	MU_RUN_TEST(uv_outside_0_1_wraps_and_v_is_flipped);
	MU_RUN_TEST(paths_normalise_and_join);
}

/* Runs the suite and reports; the number of failures. */
int test_obj_run(void)
{
	MU_RUN_SUITE(obj_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
