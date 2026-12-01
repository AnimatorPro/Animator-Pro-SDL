/* test_export.c - export: where each texture is written, the MTL rewrite
 * (op_export.c) and the file layer's replace-by-rename (op_file.c).
 *
 * Fixtures are written by the tests under OBJPAINT_TEST_DIR/export, one
 * directory per test, emptied first so a test can list what it left. */
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define make_dir_raw(p) _mkdir(p)
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#define make_dir_raw(p) mkdir(p, 0777)
#endif

#include "op_file.h"
#include "op_fixture.h"
#include "op_model.h"
#include "op_module.h"

#ifndef OBJPAINT_TEST_DIR
#define OBJPAINT_TEST_DIR "objpaint_test_files"
#endif

int test_export_run(void);

#define DIR_ OBJPAINT_TEST_DIR "/export"

static OpModel model;
static char case_dir[512]; /* this test's directory */

/* Full path of a file in this test's directory; rotating buffers. */
static const char* at(const char* rel)
{
	static char buf[8][1024];
	static int next;
	char* b = buf[next];

	next = (next + 1) % 8;
	snprintf(b, sizeof(buf[0]), "%s/%s", case_dir, rel);
	return b;
}

/*----------------------------------------------------------------------------
 * Directories
 *--------------------------------------------------------------------------*/

/* Names in dir (not "." or ".."), sorted, joined by '|'. */
static void list_dir(const char* dir, char* out, size_t size)
{
	char names[64][256];
	int n = 0, i, j;

	out[0] = '\0';
#ifdef _WIN32
	{
		char pattern[1024];
		struct _finddata_t fd;
		intptr_t h;

		snprintf(pattern, sizeof(pattern), "%s/*", dir);
		h = _findfirst(pattern, &fd);
		if (h == -1) {
			return;
		}
		do {
			if (strcmp(fd.name, ".") != 0 && strcmp(fd.name, "..") != 0 && n < 64) {
				snprintf(names[n++], sizeof(names[0]), "%s", fd.name);
			}
		} while (_findnext(h, &fd) == 0);
		_findclose(h);
	}
#else
	{
		DIR* d = opendir(dir);
		struct dirent* e;

		if (d == NULL) {
			return;
		}
		while ((e = readdir(d)) != NULL) {
			if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0 && n < 64) {
				snprintf(names[n++], sizeof(names[0]), "%s", e->d_name);
			}
		}
		closedir(d);
	}
#endif
	for (i = 1; i < n; i++) {
		for (j = i; j > 0 && strcmp(names[j - 1], names[j]) > 0; j--) {
			char t[256];

			memcpy(t, names[j], sizeof(t));
			memcpy(names[j], names[j - 1], sizeof(t));
			memcpy(names[j - 1], t, sizeof(t));
		}
	}
	for (i = 0; i < n; i++) {
		if (i > 0) {
			strncat(out, "|", size - strlen(out) - 1);
		}
		strncat(out, names[i], size - strlen(out) - 1);
	}
}

/* Delete the files directly in dir and the directories under it, one level
 * deep (all the tests make). */
static void empty_dir(const char* dir, int depth)
{
	char names[4096];
	char* p;
	char* next;

	list_dir(dir, names, sizeof(names));
	for (p = names; *p != '\0'; p = next) {
		char path[1024];
		char* bar = strchr(p, '|');

		next = bar != NULL ? bar + 1 : p + strlen(p);
		if (bar != NULL) {
			*bar = '\0';
		}
		snprintf(path, sizeof(path), "%s/%s", dir, p);
		if (op_dir_exists(path)) {
			if (depth > 0) {
#ifndef _WIN32
				chmod(path, 0777);
#endif
				empty_dir(path, depth - 1);
#ifdef _WIN32
				_rmdir(path);
#else
				rmdir(path);
#endif
			}
		} else {
			remove(path);
		}
	}
}

/* Start a test in a fresh, empty directory DIR_/name. */
static void fresh(const char* name)
{
	make_dir_raw(OBJPAINT_TEST_DIR);
	make_dir_raw(DIR_);
	snprintf(case_dir, sizeof(case_dir), "%s/%s", DIR_, name);
	make_dir_raw(case_dir);
	empty_dir(case_dir, 2);
}

static void sub_dir(const char* rel)
{
	make_dir_raw(at(rel));
}

static void put(const char* rel, const char* text)
{
	mu_check(op_fixture_text(at(rel), text) == 0);
}

/* The whole of a file, malloc'd ("" when it cannot be read). */
static char* slurp(const char* path)
{
	char* data;
	size_t size;

	if (op_file_read(path, (size_t)1 << 20, &data, &size) < Success) {
		data = (char*)calloc(1, 1);
	}
	return data;
}

static void setup(void)
{
	op_model_init(&model);
	op_file_fault_write = 0;
}

static void teardown(void)
{
	op_model_free(&model);
	op_file_fault_write = 0;
}

/* An OBJ quad, two triangles with materials A and B, naming mtl (or no
 * mtllib for NULL). */
static void put_obj(const char* rel, const char* mtl)
{
	char text[1024];

	snprintf(text, sizeof(text),
			 "%s%s%s"
			 "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
			 "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
			 "usemtl A\nf 1/1 2/2 3/3\n"
			 "usemtl B\nf 1/1 3/3 4/4\n",
			 mtl != NULL ? "mtllib " : "", mtl != NULL ? mtl : "", mtl != NULL ? "\n" : "");
	put(rel, text);
}

static Errcode load(const char* rel)
{
	Errcode err = op_model_load(&model, at(rel));

	if (err >= Success) {
		err = op_model_probe_textures(&model);
	}
	return err;
}

/* The texture whose file name is base, -1 if none. */
static int texture_named(const char* base)
{
	int i;

	for (i = 0; i < model.texture_count; i++) {
		if (model.textures[i].path != NULL &&
			strcmp(op_path_base(model.textures[i].path), base) == 0) {
			return i;
		}
	}
	return -1;
}

static Errcode set_export(const char* base, const char* path)
{
	int ix = texture_named(base);

	return ix < 0 ? Err_not_found : op_model_set_export_path(&model, ix, path);
}

/*----------------------------------------------------------------------------
 * The MTL rewrite
 *--------------------------------------------------------------------------*/

#define REWRITE_MTL                                                                    \
	"# made by hand\n"                                                                 \
	"newmtl A\n"                                                                       \
	"Kd 1 0 0\n"                                                                       \
	"map_Kd a.tga\n"                                                                   \
	"newmtl B\n"                                                                       \
	"map_Kd b.bmp\n"                                                                   \
	"map_d b.bmp\n"

MU_TEST(mtl_rewrite_changes_only_file_name_tokens)
{
	char* got;

	fresh("tokens");
	mu_check(op_fixture_tga(at("a.tga"), 4, 4) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 4, 4) == 0);
	put_obj("m.obj", "m.mtl");
	put("m.mtl", REWRITE_MTL);
	mu_assert_int_eq(Success, load("m.obj"));
	mu_assert_int_eq(2, model.texture_count);

	/* a.tga was written as PNG; b.bmp over itself */
	mu_assert_int_eq(Success, set_export("a.tga", at("a.png")));
	mu_assert_int_eq(Success, set_export("b.bmp", at("b.bmp")));
	mu_assert_int_eq(1, op_mtl_rewrite(&model, ""));
	got = slurp(at("m.mtl"));
	mu_assert_string_eq("# made by hand\n"
						"newmtl A\n"
						"Kd 1 0 0\n"
						"map_Kd a.png\n"
						"newmtl B\n"
						"map_Kd b.bmp\n"
						"map_d b.bmp\n",
						got);
	free(got);

	/* the model now names what is on disk */
	mu_check(texture_named("a.png") >= 0);
	mu_check(texture_named("a.tga") < 0);
	mu_check(model.textures[texture_named("a.png")].export_path == NULL);

	/* nothing changed: nothing written, the bytes stay */
	mu_assert_int_eq(0, op_mtl_rewrite(&model, ""));

	/* and a second export finds the tokens where the first one left them */
	mu_assert_int_eq(Success, set_export("a.png", at("a.bmp")));
	mu_assert_int_eq(Success, set_export("b.bmp", at("b.gif")));
	mu_assert_int_eq(1, op_mtl_rewrite(&model, ""));
	got = slurp(at("m.mtl"));
	mu_assert_string_eq("# made by hand\n"
						"newmtl A\n"
						"Kd 1 0 0\n"
						"map_Kd a.bmp\n"
						"newmtl B\n"
						"map_Kd b.gif\n"
						"map_d b.gif\n",
						got);
	free(got);
}

#define CRLF_MTL                                                                       \
	"# exported by Tool 1.0\r\n"                                                       \
	"\r\n"                                                                             \
	"newmtl A\r\n"                                                                     \
	"\tNs 96.07\r\n"                                                                   \
	"illum 2\r\n"                                                                      \
	"Kd 0.8 0.8 0.8\r\n"                                                               \
	"map_Kd -s 1 1 1 -bm 0.5 -clamp on  a.tga   \r\n"                                  \
	"# map_Kd a.tga in a comment stays\r\n"                                            \
	"refl -type sphere a.tga\r\n"                                                      \
	"newmtl B\r\n"                                                                     \
	"MAP_KD b.bmp\r\n"                                                                 \
	"bump -bm 1 b.bmp\r\n"                                                             \
	"weird_statement 1 2 3"

MU_TEST(mtl_rewrite_preserves_comments_options_unknown_lines_and_crlf)
{
	char* got;

	fresh("crlf");
	mu_check(op_fixture_tga(at("a.tga"), 4, 4) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 4, 4) == 0);
	put_obj("m.obj", "m.mtl");
	put("m.mtl", CRLF_MTL);
	mu_assert_int_eq(Success, load("m.obj"));
	mu_assert_int_eq(Success, set_export("a.tga", at("a.png")));
	mu_assert_int_eq(Success, set_export("b.bmp", at("b-2.pcx")));
	mu_assert_int_eq(1, op_mtl_rewrite(&model, ""));
	got = slurp(at("m.mtl"));
	mu_assert_string_eq("# exported by Tool 1.0\r\n"
						"\r\n"
						"newmtl A\r\n"
						"\tNs 96.07\r\n"
						"illum 2\r\n"
						"Kd 0.8 0.8 0.8\r\n"
						"map_Kd -s 1 1 1 -bm 0.5 -clamp on  a.png   \r\n"
						"# map_Kd a.tga in a comment stays\r\n"
						"refl -type sphere a.tga\r\n"
						"newmtl B\r\n"
						"MAP_KD b-2.pcx\r\n"
						"bump -bm 1 b-2.pcx\r\n"
						"weird_statement 1 2 3",
						got);
	free(got);
}

MU_TEST(mtl_rewrite_writes_relative_forward_slash_paths)
{
	char* got;
	char expect[2048];
	char* elsewhere;

	fresh("relative");
	sub_dir("tex");
	sub_dir("tex/out");
	sub_dir("other");
	sub_dir("dest");
	mu_check(op_fixture_tga(at("tex/a.tga"), 4, 4) == 0);
	mu_check(op_fixture_bmp(at("other/b.bmp"), 4, 4) == 0);
	put_obj("m.obj", "m.mtl");
	put("m.mtl", "newmtl A\nmap_Kd tex\\a.tga\nnewmtl B\nmap_Kd other\\b.bmp\n");
	mu_assert_int_eq(Success, load("m.obj"));
	mu_assert_int_eq(2, model.texture_count);

	/* under the MTL's directory: relative, '/'; outside it: the full path */
	elsewhere = op_path_normalize(DIR_ "/relative-elsewhere.png");
	mu_assert_int_eq(Success, set_export("a.tga", at("tex/out/a.png")));
	mu_assert_int_eq(Success, set_export("b.bmp", elsewhere));
	mu_assert_int_eq(1, op_mtl_rewrite(&model, ""));
	got = slurp(at("m.mtl"));
	snprintf(expect, sizeof(expect), "newmtl A\nmap_Kd tex/out/a.png\nnewmtl B\nmap_Kd %s\n",
			 elsewhere);
	mu_assert_string_eq(expect, got);
	mu_check(strchr(got, '\\') == NULL);
	free(got);

	/* to another directory: maps not exported are renamed relative to it */
	mu_assert_int_eq(Success, set_export("a.png", at("dest/sub a.png")));
	mu_check(op_mtl_rewrite(&model, at("dest")) >= 1);
	got = slurp(at("dest/m.mtl"));
	snprintf(expect, sizeof(expect), "newmtl A\nmap_Kd sub a.png\nnewmtl B\nmap_Kd %s\n",
			 elsewhere);
	mu_assert_string_eq(expect, got);
	free(got);
	free(elsewhere);
}

MU_TEST(mtl_rewrite_in_place_creates_no_backup_file)
{
	char before[4096];
	char after[4096];

	fresh("nobackup");
	mu_check(op_fixture_tga(at("a.tga"), 4, 4) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 4, 4) == 0);
	mu_check(op_fixture_tga(at("a.png"), 4, 4) == 0); /* stands for the exported file */
	put_obj("m.obj", "m.mtl");
	put("m.mtl", REWRITE_MTL);
	mu_assert_int_eq(Success, load("m.obj"));
	list_dir(case_dir, before, sizeof(before));
	mu_assert_int_eq(Success, set_export("a.tga", at("a.png")));
	mu_assert_int_eq(1, op_mtl_rewrite(&model, ""));
	list_dir(case_dir, after, sizeof(after));
	/* the same names: no .bak, no temporary file left */
	mu_assert_string_eq(before, after);
	mu_assert_string_eq("a.png|a.tga|b.bmp|m.mtl|m.obj", after);
}

MU_TEST(mtl_is_created_for_a_model_that_had_none)
{
	char* got;
	char targets_before[64];

	fresh("nomtl");
	mu_check(op_fixture_bmp(at("t.bmp"), 4, 4) == 0);
	put_obj("model.obj", NULL);
	mu_assert_int_eq(Success, load("model.obj"));
	mu_assert_int_eq(0, model.texture_count);
	mu_assert_int_eq(Success, op_model_add_texture(&model, at("t.bmp"), 0, 0, NULL, 0));
	mu_assert_int_eq(Success, set_export("t.bmp", at("t.png")));
	{
		char* list = NULL;

		mu_assert_int_eq(1, op_mtl_targets(&model, "", &list));
		snprintf(targets_before, sizeof(targets_before), "%s", op_path_base(list));
		free(list);
	}
	mu_assert_string_eq("model.mtl", targets_before);
	mu_assert_int_eq(1, op_mtl_rewrite(&model, ""));
	got = slurp(at("model.mtl"));
	mu_assert_string_eq("newmtl A\nmap_Kd t.png\nnewmtl B\nmap_Kd t.png\n", got);
	free(got);
	/* the OBJ is not edited */
	got = slurp(at("model.obj"));
	mu_check(strstr(got, "mtllib") == NULL);
	free(got);

	/* the new MTL is the model's now: a later export rewrites it in place */
	mu_assert_int_eq(1, model.mtl_count);
	mu_assert_int_eq(Success, set_export("t.png", at("t.gif")));
	mu_assert_int_eq(1, op_mtl_rewrite(&model, ""));
	got = slurp(at("model.mtl"));
	mu_assert_string_eq("newmtl A\nmap_Kd t.gif\nnewmtl B\nmap_Kd t.gif\n", got);
	free(got);
}

/*----------------------------------------------------------------------------
 * Safety: failures leave the files as they were
 *--------------------------------------------------------------------------*/

MU_TEST(file_write_that_fails_part_way_leaves_the_original_and_no_temporary)
{
	char big[100000];
	char* got;
	char names[1024];

	fresh("diskfull");
	put("f.txt", "original");
	memset(big, 'x', sizeof(big));
	op_file_fault_write = 1;
	mu_assert_int_eq(Err_no_space, op_file_write(at("f.txt"), big, sizeof(big)));
	got = slurp(at("f.txt"));
	mu_assert_string_eq("original", got);
	free(got);
	list_dir(case_dir, names, sizeof(names));
	mu_assert_string_eq("f.txt", names);

	/* the fault was one-shot */
	mu_assert_int_eq(Success, op_file_write(at("f.txt"), "new", 3));
	got = slurp(at("f.txt"));
	mu_assert_string_eq("new", got);
	free(got);
}

MU_TEST(mtl_rewrite_on_a_full_disk_changes_neither_file_nor_model)
{
	char* got;

	fresh("diskfull_mtl");
	mu_check(op_fixture_tga(at("a.tga"), 4, 4) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 4, 4) == 0);
	put_obj("m.obj", "m.mtl");
	put("m.mtl", REWRITE_MTL);
	mu_assert_int_eq(Success, load("m.obj"));
	mu_assert_int_eq(Success, set_export("a.tga", at("a.png")));
	op_file_fault_write = 1;
	mu_assert_int_eq(Err_no_space, op_mtl_rewrite(&model, ""));
	got = slurp(at("m.mtl"));
	mu_assert_string_eq(REWRITE_MTL, got);
	free(got);
	/* the model still names the old file; the export can be retried */
	mu_check(texture_named("a.tga") >= 0);
	mu_assert_int_eq(1, op_mtl_rewrite(&model, ""));
	mu_check(texture_named("a.png") >= 0);
}

MU_TEST(mtl_rewrite_into_an_unwritable_directory_fails_cleanly)
{
#ifdef _WIN32
	/* no portable read-only directory on Windows; the POSIX runs cover it */
#else
	char* got;
	char names[1024];
	FILE* probe;

	fresh("readonly");
	mu_check(op_fixture_tga(at("a.tga"), 4, 4) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 4, 4) == 0);
	put_obj("m.obj", "m.mtl");
	put("m.mtl", REWRITE_MTL);
	mu_assert_int_eq(Success, load("m.obj"));
	mu_assert_int_eq(Success, set_export("a.tga", at("a.png")));
	chmod(case_dir, 0555);
	probe = fopen(at("probe"), "wb");
	if (probe != NULL) { /* running as root: permissions do not bind */
		fclose(probe);
		remove(at("probe"));
		chmod(case_dir, 0777);
		return;
	}
	mu_assert_int_eq(Err_access, op_mtl_rewrite(&model, ""));
	chmod(case_dir, 0777);
	got = slurp(at("m.mtl"));
	mu_assert_string_eq(REWRITE_MTL, got);
	free(got);
	list_dir(case_dir, names, sizeof(names));
	mu_assert_string_eq("a.tga|b.bmp|m.mtl|m.obj", names);
	mu_check(texture_named("a.tga") >= 0);

	/* a directory that does not exist */
	mu_assert_int_eq(Err_no_path, op_file_write(at("missing/x.mtl"), "x", 1));
#endif
}

MU_TEST(mtl_rewrite_refuses_an_mtl_changed_since_it_was_read)
{
	char* got;

	fresh("changed");
	mu_check(op_fixture_tga(at("a.tga"), 4, 4) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 4, 4) == 0);
	put_obj("m.obj", "m.mtl");
	put("m.mtl", REWRITE_MTL);
	mu_assert_int_eq(Success, load("m.obj"));
	put("m.mtl", "# edited elsewhere\n" REWRITE_MTL);
	mu_assert_int_eq(Success, set_export("a.tga", at("a.png")));
	mu_assert_int_eq(Err_data, op_mtl_rewrite(&model, ""));
	got = slurp(at("m.mtl"));
	mu_assert_string_eq("# edited elsewhere\n" REWRITE_MTL, got);
	free(got);
}

/* Directory and file names with spaces and non-ASCII letters (UTF-8). */
#define SPACED "sp ace \xc3\xbc"     /* "sp ace ü" */
#define TEXNAME "t\xc3\xabx ture.tga" /* "tëx ture.tga" */
#define PNGNAME "t\xc3\xabx ture.png"

MU_TEST(mtl_rewrite_to_another_directory_with_spaces_and_non_ascii_names)
{
	char* got;
	char* orig_mtl;
	char* orig_obj;
	char names[1024];
	char* list = NULL;

	fresh("spaces");
	sub_dir(SPACED);
	sub_dir("out \xc3\xa9");
	mu_check(op_fixture_tga(at(SPACED "/" TEXNAME), 4, 4) == 0);
	mu_check(op_fixture_bmp(at(SPACED "/b.bmp"), 4, 4) == 0);
	put_obj(SPACED "/m o.obj", "m o.mtl");
	put(SPACED "/m o.mtl", "newmtl A\nmap_Kd " TEXNAME "\nnewmtl B\nmap_Kd b.bmp\n");
	orig_mtl = slurp(at(SPACED "/m o.mtl"));
	orig_obj = slurp(at(SPACED "/m o.obj"));
	mu_assert_int_eq(Success, load(SPACED "/m o.obj"));
	mu_assert_int_eq(2, model.texture_count);
	mu_assert_int_eq(Success, set_export(TEXNAME, at("out \xc3\xa9/" PNGNAME)));
	mu_assert_int_eq(Success, set_export("b.bmp", at("out \xc3\xa9/b.bmp")));

	/* the MTL and the OBJ go there; the confirmation lists both */
	mu_assert_int_eq(2, op_mtl_targets(&model, at("out \xc3\xa9"), &list));
	mu_check(strstr(list, "out \xc3\xa9/m o.mtl") != NULL);
	mu_check(strstr(list, "out \xc3\xa9/m o.obj") != NULL);
	free(list);
	mu_assert_int_eq(2, op_mtl_rewrite(&model, at("out \xc3\xa9")));
	got = slurp(at("out \xc3\xa9/m o.mtl"));
	mu_assert_string_eq("newmtl A\nmap_Kd " PNGNAME "\nnewmtl B\nmap_Kd b.bmp\n", got);
	free(got);
	got = slurp(at("out \xc3\xa9/m o.obj"));
	mu_assert_string_eq(orig_obj, got);
	free(got);
	list_dir(at("out \xc3\xa9"), names, sizeof(names));
	mu_assert_string_eq("m o.mtl|m o.obj", names); /* textures are the host's to write */

	/* the originals are untouched */
	got = slurp(at(SPACED "/m o.mtl"));
	mu_assert_string_eq(orig_mtl, got);
	free(got);
	got = slurp(at(SPACED "/m o.obj"));
	mu_assert_string_eq(orig_obj, got);
	free(got);
	free(orig_mtl);
	free(orig_obj);

	/* and the model now is the copy */
	mu_check(strstr(model.obj_path, "out \xc3\xa9/m o.obj") != NULL);
	mu_check(strstr(model.mtl_paths[0], "out \xc3\xa9/m o.mtl") != NULL);
}

/*----------------------------------------------------------------------------
 * Export names
 *--------------------------------------------------------------------------*/

static const char* name_of(int ix, const char* dir)
{
	static char buf[4][1024];
	static int next;
	char* b = buf[next];
	char* out = NULL;

	next = (next + 1) % 4;
	if (op_model_export_name(&model, ix, dir, &out) < Success) {
		return "(error)";
	}
	snprintf(b, sizeof(buf[0]), "%s", out);
	free(out);
	return b;
}

MU_TEST(export_names_keep_writable_formats_else_png_and_never_collide)
{
	int a_tga, a_png, b, c;

	fresh("names");
	sub_dir("sub");
	sub_dir("dest");
	mu_check(op_fixture_tga(at("a.tga"), 4, 4) == 0);
	mu_check(op_fixture_tga(at("a.png"), 4, 4) == 0);
	mu_check(op_fixture_bmp(at("B.BMP"), 4, 4) == 0);
	mu_check(op_fixture_bmp(at("sub/b.bmp"), 4, 4) == 0);
	put_obj("m.obj", "m.mtl");
	put("m.mtl", "newmtl A\nmap_Kd a.tga\nmap_Ks a.png\nmap_Ke B.BMP\n"
				 "newmtl B\nmap_Kd sub/b.bmp\n");
	mu_assert_int_eq(Success, load("m.obj"));
	mu_assert_int_eq(4, model.texture_count);
	a_tga = texture_named("a.tga");
	a_png = texture_named("a.png");
	b = texture_named("B.BMP");
	c = texture_named("b.bmp");

	/* in place: a.png keeps its own name, so a.tga's PNG goes beside it */
	mu_assert_string_eq(at("a.png"), name_of(a_png, ""));
	mu_assert_string_eq(at("a-2.png"), name_of(a_tga, ""));
	mu_assert_string_eq(at("B.BMP"), name_of(b, NULL));
	mu_assert_string_eq(at("sub/b.bmp"), name_of(c, ""));

	/* into one directory: B.BMP and sub/b.bmp meet, ignoring case */
	mu_assert_string_eq(at("dest/a.png"), name_of(a_png, at("dest")));
	mu_assert_string_eq(at("dest/a-2.png"), name_of(a_tga, at("dest")));
	mu_assert_string_eq(at("dest/B.BMP"), name_of(b, at("dest")));
	mu_assert_string_eq(at("dest/b-2.bmp"), name_of(c, at("dest")));

	/* a numbered name that exists on disk is skipped */
	mu_check(op_fixture_tga(at("dest/b-2.bmp"), 4, 4) == 0);
	mu_assert_string_eq(at("dest/b-3.bmp"), name_of(c, at("dest")));

	mu_assert_int_eq(Err_range, op_model_export_name(&model, 4, "", NULL));
}

MU_TEST(export_name_of_a_blank_texture_follows_the_obj)
{
	fresh("blank");
	put_obj("my model.obj", NULL);
	mu_assert_int_eq(Success, load("my model.obj"));
	mu_assert_int_eq(Success, op_model_add_texture(&model, NULL, 8, 8, NULL, 0));
	mu_assert_string_eq(at("my model.png"), name_of(0, ""));
}

/*----------------------------------------------------------------------------
 * Through the binding table
 *--------------------------------------------------------------------------*/

static PocoNativeFunction binding(const char* fn)
{
	const PocoModuleDescriptor* desc = poco_module_get();
	size_t i;
	size_t n = strlen(fn);

	for (i = 0; i < desc->library->binding_count; i++) {
		const char* p = strstr(desc->library->bindings[i].prototype, fn);

		if (p != NULL && p[n] == '(' && (p == desc->library->bindings[i].prototype || p[-1] == ' ')) {
			return desc->library->bindings[i].function;
		}
	}
	return NULL;
}

typedef int (*LoadFn)(char* path);
typedef int (*SetExportFn)(int ix, char* path);
typedef int (*RewriteFn)(char* dest);
typedef int (*NameFn)(int ix, char* dir, char* buf, int size);
typedef int (*TargetsFn)(char* dest, char* buf, int size);
typedef int (*ReplaceFn)(char* from, char* to);
typedef int (*PathFn)(char* path);
typedef int (*VersionFn)(void);

MU_TEST(export_builtins_write_through_the_binding_table)
{
	const PocoModuleDescriptor* desc = poco_module_get();
	void* data = NULL;
	char buf[1024];
	char small[8];
	char* got;
	LoadFn obj_load;
	SetExportFn set_export_path;
	RewriteFn rewrite;
	NameFn export_name;
	TargetsFn targets;
	ReplaceFn replace;
	PathFn remove_fn, exists;

	fresh("builtins");
	mu_check(op_fixture_tga(at("a.tga"), 4, 4) == 0);
	mu_check(op_fixture_bmp(at("b.bmp"), 4, 4) == 0);
	put_obj("m.obj", "m.mtl");
	put("m.mtl", REWRITE_MTL);

	desc->initialize(NULL, &data);
	mu_assert_int_eq(11, ((VersionFn)binding("ObjModuleVersion"))());
	obj_load = (LoadFn)binding("ObjLoad");
	set_export_path = (SetExportFn)binding("ObjTextureSetExportPath");
	rewrite = (RewriteFn)binding("ObjMtlRewrite");
	export_name = (NameFn)binding("ObjTextureExportName");
	targets = (TargetsFn)binding("ObjMtlTargets");
	replace = (ReplaceFn)binding("ObjFileReplace");
	remove_fn = (PathFn)binding("ObjFileRemove");
	exists = (PathFn)binding("ObjFileExists");
	mu_check(obj_load != NULL && set_export_path != NULL && rewrite != NULL &&
			 export_name != NULL && targets != NULL && replace != NULL && remove_fn != NULL &&
			 exists != NULL);
	if (obj_load == NULL || set_export_path == NULL || rewrite == NULL || export_name == NULL ||
		targets == NULL || replace == NULL || remove_fn == NULL || exists == NULL) {
		desc->cleanup(data);
		return;
	}
	mu_assert_int_eq(Success, obj_load((char*)at("m.obj")));

	mu_assert_int_eq(Success, export_name(0, "", buf, (int)sizeof(buf)));
	mu_assert_string_eq(at("a.png"), buf);
	/* a path is never cut short */
	mu_assert_int_eq(Err_too_big, export_name(0, "", small, (int)sizeof(small)));
	mu_assert_string_eq("", small);
	mu_assert_int_eq(Err_range, export_name(9, "", buf, (int)sizeof(buf)));

	/* written to a temporary name, then put in place */
	put("a.png.objpaint-tmp", "png bytes");
	mu_assert_int_eq(1, exists((char*)at("a.png.objpaint-tmp")));
	mu_assert_int_eq(Success, replace((char*)at("a.png.objpaint-tmp"), (char*)at("a.png")));
	mu_assert_int_eq(0, exists((char*)at("a.png.objpaint-tmp")));
	mu_assert_int_eq(1, exists((char*)at("a.png")));
	mu_assert_int_eq(Success, set_export_path(0, (char*)at("a.png")));
	mu_assert_int_eq(Err_range, set_export_path(5, (char*)at("a.png")));
	/* "" forgets an export path; set it again */
	mu_assert_int_eq(Success, set_export_path(0, ""));
	mu_check(op_module_model()->textures[0].export_path == NULL);
	mu_assert_int_eq(Success, set_export_path(0, (char*)at("a.png")));

	mu_assert_int_eq(1, targets("", buf, (int)sizeof(buf)));
	mu_assert_string_eq(at("m.mtl"), buf);
	mu_assert_int_eq(1, rewrite(""));
	got = slurp(at("m.mtl"));
	mu_check(strstr(got, "map_Kd a.png\n") != NULL);
	free(got);

	mu_assert_int_eq(Success, remove_fn((char*)at("a.png")));
	mu_assert_int_eq(0, exists((char*)at("a.png")));
	mu_assert_int_eq(Err_no_file, remove_fn((char*)at("a.png")));
	desc->cleanup(data);
}

MU_TEST_SUITE(export_suite)
{
	MU_SUITE_CONFIGURE(&setup, &teardown);
	MU_RUN_TEST(mtl_rewrite_changes_only_file_name_tokens);
	MU_RUN_TEST(mtl_rewrite_preserves_comments_options_unknown_lines_and_crlf);
	MU_RUN_TEST(mtl_rewrite_writes_relative_forward_slash_paths);
	MU_RUN_TEST(mtl_rewrite_in_place_creates_no_backup_file);
	MU_RUN_TEST(mtl_is_created_for_a_model_that_had_none);
	MU_RUN_TEST(file_write_that_fails_part_way_leaves_the_original_and_no_temporary);
	MU_RUN_TEST(mtl_rewrite_on_a_full_disk_changes_neither_file_nor_model);
	MU_RUN_TEST(mtl_rewrite_into_an_unwritable_directory_fails_cleanly);
	MU_RUN_TEST(mtl_rewrite_refuses_an_mtl_changed_since_it_was_read);
	MU_RUN_TEST(mtl_rewrite_to_another_directory_with_spaces_and_non_ascii_names);
	MU_RUN_TEST(export_names_keep_writable_formats_else_png_and_never_collide);
	MU_RUN_TEST(export_name_of_a_blank_texture_follows_the_obj);
	MU_RUN_TEST(export_builtins_write_through_the_binding_table);
}

/* Runs the suite and reports; the number of failures. */
int test_export_run(void)
{
	MU_RUN_SUITE(export_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
