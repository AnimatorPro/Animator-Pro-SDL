/* test_shelf_list.c - the Media Shelf model listing folders (shelf.h), on
 * the shelf_fixture tree and on scratch folders made per test.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <SDL3/SDL_filesystem.h>

#define FLI_1_0 /* Fhead_1_0, to write an old .fli header */

#include "minunit.h"

#include "errcodes.h"
#include "fli.h"
#include "jimk.h"
#include "shelf.h"
#include "vmagics.h"

#include "shelf_fixture.h"
#include "undo_fixture.h"

static Shelf shelf;
static char scratch[PATH_SIZE];

static void test_setup(void)
{
	shelf_init(&shelf);
	scratch[0] = '\0';
}

static void test_teardown(void)
{
#ifndef _WIN32
	if (scratch[0] != '\0') {
		chmod(scratch, 0755); /* in case a test left it unreadable */
	}
#endif
	shelf_free(&shelf);
	shelf_fixture_remove();
	undo_fixture_cleanup();
}

/*--------------------------------------------------------------*/
/* Helpers.                                                     */
/*--------------------------------------------------------------*/

static const Shelf_entry* find_entry(const Shelf* s, const char* name)
{
	int i;

	for (i = 0; i < s->count; i++) {
		if (strcmp(s->entries[i].name, name) == 0) {
			return &s->entries[i];
		}
	}
	return NULL;
}

static unsigned char* read_all(const char* path, long* size)
{
	FILE* fp = fopen(path, "rb");
	unsigned char* buf;

	*size = 0;
	if (fp == NULL) {
		return NULL;
	}
	fseek(fp, 0, SEEK_END);
	*size = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	buf = malloc((size_t)*size + 1);
	if (buf != NULL && fread(buf, 1, (size_t)*size, fp) != (size_t)*size) {
		free(buf);
		buf = NULL;
	}
	fclose(fp);
	return buf;
}

static bool write_all(const char* path, const void* data, size_t size)
{
	FILE* fp = fopen(path, "wb");
	bool ok;

	if (fp == NULL) {
		return false;
	}
	ok = fwrite(data, 1, size, fp) == size;
	return fclose(fp) == 0 && ok;
}

static bool copy_file(const char* from, const char* to)
{
	long size;
	unsigned char* buf = read_all(from, &size);
	bool ok;

	if (buf == NULL) {
		return false;
	}
	ok = write_all(to, buf, (size_t)size);
	free(buf);
	return ok;
}

/* A scratch folder below the undo fixture's directory (removed with it). */
static const char* make_scratch(void)
{
	if (shelf_path_join(scratch, sizeof(scratch), undo_fixture_dir(), "scratch") < Success ||
		!SDL_CreateDirectory(scratch)) {
		return NULL;
	}
	return scratch;
}

static const char* in_scratch(const char* name)
{
	static char buf[PATH_SIZE];

	if (shelf_path_join(buf, sizeof(buf), scratch, name) < Success) {
		return "";
	}
	return buf;
}

static void setup_tree(void)
{
	mu_check(undo_fixture_init(1) >= Success);
	mu_check(shelf_fixture_make() >= Success);
}

/*--------------------------------------------------------------*/
/* Listing.                                                     */
/*--------------------------------------------------------------*/

MU_TEST(lists_folders_and_browsable_files_only)
{
	static const char* const want[] = {
		"small.flc",
		"big.flc",
		"wide strip [1].flc",
		"caf\xC3\xA9_\xC3\xA9.flc",
		"a flic whose name is well over forty characters long.flc",
		"\xE6\x97\xA5\xE6\x9C\xAC.cel",
		"sprite.cel",
		"sub",
		"a folder with a rather long name for testing (1)",
	};
	int i, n = (int)(sizeof(want) / sizeof(want[0]));
	bool seen_file = false;

	setup_tree();
	mu_assert_int_eq(Success, shelf_list(&shelf, shelf_fixture_root()));
	mu_assert_int_eq(Success, shelf.err);
	mu_assert_int_eq(n, shelf.count);
	for (i = 0; i < n; i++) {
		mu_check(find_entry(&shelf, want[i]) != NULL);
	}
	mu_check(find_entry(&shelf, ".hidden.flc") == NULL);
	mu_check(find_entry(&shelf, "notes.txt") == NULL);

	/* Folders come first, and are folders. */
	for (i = 0; i < shelf.count; i++) {
		const Shelf_entry* e = &shelf.entries[i];

		if (e->is_folder) {
			mu_check(!seen_file);
			mu_check(e->kind == SHELF_KIND_FOLDER);
			mu_check(e->frames == 0 && e->size == 0);
		} else {
			seen_file = true;
		}
	}
	mu_check(find_entry(&shelf, "sub")->is_folder);
	mu_check(find_entry(&shelf, "small.flc")->kind == SHELF_KIND_FLIC);
	mu_check(find_entry(&shelf, "sprite.cel")->kind == SHELF_KIND_CEL);

	/* Suffixes in any case; other suffixes and hidden files stay out. */
	mu_check(make_scratch() != NULL);
	mu_check(copy_file(shelf_fixture_path("small.flc"), in_scratch("LOUD.FLC")));
	mu_check(copy_file(shelf_fixture_path("small.flc"), in_scratch("Old.Fli")));
	mu_check(copy_file(shelf_fixture_path("sprite.cel"), in_scratch("SPRITE.CEL")));
	mu_check(copy_file(shelf_fixture_path("small.flc"), in_scratch("small.flc.bak")));
	mu_check(copy_file(shelf_fixture_path("small.flc"), in_scratch(".flc")));
	mu_check(copy_file(shelf_fixture_path("small.flc"), in_scratch("flc")));
	mu_check(SDL_CreateDirectory(in_scratch(".hidden folder")));
	mu_check(SDL_CreateDirectory(in_scratch("folder.flc")));
	mu_assert_int_eq(Success, shelf_list(&shelf, scratch));
	mu_assert_int_eq(4, shelf.count);
	mu_check(find_entry(&shelf, "folder.flc") != NULL && find_entry(&shelf, "folder.flc")->is_folder);
	mu_check(find_entry(&shelf, "LOUD.FLC") != NULL);
	mu_check(find_entry(&shelf, "Old.Fli") != NULL);
	mu_check(find_entry(&shelf, "SPRITE.CEL") != NULL);
	mu_check(find_entry(&shelf, "SPRITE.CEL")->kind == SHELF_KIND_CEL);

	mu_check(shelf_is_browsable_name("a.FlC", NULL));
	mu_check(!shelf_is_browsable_name(".a.flc", NULL));
	mu_check(!shelf_is_browsable_name("a.flx", NULL));
	mu_check(!shelf_is_browsable_name("a.celx", NULL));
}

MU_TEST(reads_frames_size_and_speed_from_headers)
{
	int i, count;
	const Shelf_fixture_file* files = shelf_fixture_files(&count);
	long size;
	unsigned char* buf;
	const Shelf_entry* e;

	setup_tree();
	mu_assert_int_eq(Success, shelf_list(&shelf, shelf_fixture_root()));
	for (i = 0; i < count; i++) {
		const Shelf_fixture_file* f = &files[i];

		if (f->frames == 0 || f->name[0] == '.' || strchr(f->name, '/') != NULL) {
			continue;
		}
		e = find_entry(&shelf, f->name);
		mu_check(e != NULL);
		if (e == NULL) {
			continue;
		}
		mu_check(!e->unreadable);
		mu_assert_int_eq(f->frames, e->frames);
		mu_assert_int_eq(f->width, e->width);
		mu_assert_int_eq(f->height, e->height);
		mu_assert_int_eq(f->is_pic ? 0 : 71, e->speed_ms);
		buf = read_all(e->path, &size);
		free(buf);
		mu_check(size > 0);
		mu_check(e->size == size);
		mu_check(e->mtime > 1600000000); /* written just now */
	}

	/* A speed other than the fixture's, and an old .fli whose header keeps
	 * the speed in 1/70 s. */
	mu_check(make_scratch() != NULL);
	buf = read_all(shelf_fixture_path("big.flc"), &size);
	mu_check(buf != NULL && size > (long)sizeof(Fli_head));
	if (buf != NULL) {
		((Fli_head*)buf)->speed = 140;
		mu_check(write_all(in_scratch("slow.flc"), buf, (size_t)size));
		((Fhead_1_0*)buf)->type = FLIH_MAGIC;
		((Fhead_1_0*)buf)->jiffy_speed = 7;
		mu_check(write_all(in_scratch("old.fli"), buf, (size_t)size));
		free(buf);
	}
	mu_assert_int_eq(Success, shelf_list(&shelf, scratch));
	e = find_entry(&shelf, "slow.flc");
	mu_check(e != NULL && e->speed_ms == 140 && e->frames == 3 && e->width == 640);
	e = find_entry(&shelf, "old.fli");
	mu_check(e != NULL && e->speed_ms == 100 && e->frames == 3 && !e->unreadable);
	mu_check(e != NULL && e->size == size);
}

MU_TEST(unreadable_file_is_listed_with_flag)
{
	static const char junk[] = "this is not a flic at all, just some text";
	const Shelf_entry* e;

	setup_tree();
	mu_check(make_scratch() != NULL);
	mu_check(write_all(in_scratch("broken.flc"), junk, sizeof(junk)));
	mu_check(write_all(in_scratch("broken.cel"), junk, sizeof(junk)));
	mu_check(write_all(in_scratch("empty.fli"), "", 0));
	mu_check(copy_file(shelf_fixture_path("small.flc"), in_scratch("fine.flc")));

	mu_assert_int_eq(Success, shelf_list(&shelf, scratch));
	mu_assert_int_eq(4, shelf.count);

	e = find_entry(&shelf, "broken.flc");
	mu_check(e != NULL && e->unreadable && e->kind == SHELF_KIND_FLIC);
	mu_check(e != NULL && e->frames == 0 && e->width == 0 && e->height == 0 && e->speed_ms == 0);
	mu_check(e != NULL && e->size == (int64_t)sizeof(junk));
	e = find_entry(&shelf, "broken.cel");
	mu_check(e != NULL && e->unreadable && e->kind == SHELF_KIND_CEL);
	e = find_entry(&shelf, "empty.fli");
	mu_check(e != NULL && e->unreadable && e->size == 0);
	e = find_entry(&shelf, "fine.flc");
	mu_check(e != NULL && !e->unreadable && e->frames == 4);
}

MU_TEST(path_over_66_characters_lists)
{
	char deep[PATH_SIZE], parent[PATH_SIZE], last[PATH_SIZE];
	const Shelf_entry* e;

	setup_tree();
	snprintf(deep, sizeof(deep), "%s", shelf_fixture_path(SHELF_FIXTURE_LONG_DIR));
	mu_check(strlen(deep) > 66 + strlen(shelf_fixture_root()));

	mu_assert_int_eq(Success, shelf_list(&shelf, deep));
	mu_assert_int_eq(1, shelf.count);
	e = find_entry(&shelf, "deep.flc");
	mu_check(e != NULL && !e->unreadable && e->frames == 2 && e->width == 64 && e->height == 48);
	mu_check(e != NULL && strncmp(e->path, deep, strlen(deep)) == 0);

	/* The parent lists the inner folder by its own name. */
	mu_check(shelf_path_parent(parent, sizeof(parent), deep));
	mu_check(shelf_path_last(last, sizeof(last), deep) >= Success);
	mu_assert_string_eq("and another folder inside it, also long", last);
	mu_assert_int_eq(Success, shelf_list(&shelf, parent));
	mu_check(find_entry(&shelf, last) != NULL && find_entry(&shelf, last)->is_folder);

#ifndef _WIN32
	/* Deeper than Windows' old 260: five more 60-character folders. */
	{
		int i;
		char name[64];

		for (i = 0; i < 5; i++) {
			snprintf(name, sizeof(name), "%d level folder with a name of exactly sixty characters..", i);
			mu_check(shelf_path_join(deep, sizeof(deep), deep, name) >= Success);
			mu_check(SDL_CreateDirectory(deep));
		}
		mu_check(strlen(deep) > 300);
		mu_check(shelf_path_join(parent, sizeof(parent), deep, "deepest.flc") >= Success);
		mu_check(copy_file(shelf_fixture_path("small.flc"), parent));
		mu_assert_int_eq(Success, shelf_list(&shelf, deep));
		mu_assert_int_eq(1, shelf.count);
		mu_check(shelf.count == 1 && shelf.entries[0].frames == 4);
		mu_assert_string_eq(parent, shelf.entries[0].path);
	}
#endif
}

MU_TEST(utf8_and_long_names_round_trip)
{
	char long_name[SHELF_NAME_SIZE], last[SHELF_NAME_SIZE], joined[PATH_SIZE];
	const char* names[3];
	const Shelf_entry* e;
	int i;

	setup_tree();
	mu_check(make_scratch() != NULL);

	/* 100 two-byte characters: 200 bytes, inside every platform's limit. */
	long_name[0] = '\0';
	for (i = 0; i < 100; i++) {
		strcat(long_name, "\xC3\xBC");
	}
	strcat(long_name, ".flc");
	names[0] = long_name;
	names[1] = "caf\xC3\xA9_\xC3\xA9.flc";
	names[2] = "\xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x8E\xAC.flc"; /* CJK and an emoji */
	for (i = 0; i < 3; i++) {
		mu_check(copy_file(shelf_fixture_path("small.flc"), in_scratch(names[i])));
	}
	mu_check(SDL_CreateDirectory(in_scratch("\xD0\xBF\xD0\xB0\xD0\xBF\xD0\xBA\xD0\xB0")));

	mu_assert_int_eq(Success, shelf_list(&shelf, scratch));
	mu_assert_int_eq(4, shelf.count);
	for (i = 0; i < 3; i++) {
		e = find_entry(&shelf, names[i]);
		mu_check(e != NULL);
		if (e == NULL) {
			continue;
		}
		mu_check(!e->unreadable && e->frames == 4 && e->width == 320);
		mu_check(shelf_path_join(joined, sizeof(joined), scratch, names[i]) >= Success);
		mu_assert_string_eq(joined, e->path);
		mu_check(shelf_path_last(last, sizeof(last), e->path) >= Success);
		mu_assert_string_eq(names[i], last);
	}
	e = find_entry(&shelf, "\xD0\xBF\xD0\xB0\xD0\xBF\xD0\xBA\xD0\xB0");
	mu_check(e != NULL && e->is_folder);

	/* The fixture's UTF-8 cel, through the same path functions. */
	mu_assert_int_eq(Success, shelf_list(&shelf, shelf_fixture_root()));
	e = find_entry(&shelf, "\xE6\x97\xA5\xE6\x9C\xAC.cel");
	mu_check(e != NULL && !e->unreadable && e->frames == 3 && e->width == 48);
}

MU_TEST(unreadable_folder_returns_error_and_empty_list)
{
	char missing[PATH_SIZE];

	setup_tree();
	mu_assert_int_eq(Success, shelf_list(&shelf, shelf_fixture_root()));
	mu_check(shelf.count > 0);

	/* A folder that is not there empties the previous list. */
	mu_check(shelf_path_join(missing, sizeof(missing), shelf_fixture_root(), "not here") >= Success);
	mu_check(shelf_list(&shelf, missing) < Success);
	mu_check(shelf.err < Success);
	mu_assert_int_eq(0, shelf.count);
	mu_check(shelf.entries == NULL);

	/* A file is not a folder. */
	mu_check(shelf_list(&shelf, shelf_fixture_path("small.flc")) < Success);
	mu_assert_int_eq(0, shelf.count);

	/* No path at all. */
	mu_check(shelf_list(&shelf, "") < Success);
	mu_check(shelf_list(&shelf, NULL) < Success);
	mu_assert_int_eq(0, shelf.count);

#ifndef _WIN32
	/* A folder with no read permission (root reads it anyway). */
	if (geteuid() != 0) {
		mu_check(make_scratch() != NULL);
		mu_check(copy_file(shelf_fixture_path("small.flc"), in_scratch("x.flc")));
		mu_check(chmod(scratch, 0) == 0);
		mu_check(shelf_list(&shelf, scratch) < Success);
		mu_assert_int_eq(0, shelf.count);
		mu_check(shelf.entries == NULL);
		chmod(scratch, 0755);
	}
#endif

	/* And it recovers. */
	mu_assert_int_eq(Success, shelf_list(&shelf, shelf_fixture_root()));
	mu_assert_int_eq(Success, shelf.err);
	mu_check(shelf.count > 0);
	shelf_free(&shelf);
	mu_assert_int_eq(0, shelf.count);
	mu_check(shelf.entries == NULL);
}

/*--------------------------------------------------------------*/
/* Paths.                                                       */
/*--------------------------------------------------------------*/

MU_TEST(parent_and_join_handle_root_and_trailing_separators)
{
	char buf[PATH_SIZE];
	char small[8];

	/* join */
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), "/a/b", "c.flc"));
	mu_assert_string_eq("/a/b/c.flc", buf);
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), "/a/b/", "c.flc"));
	mu_assert_string_eq("/a/b/c.flc", buf);
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), "/a/b//", "c.flc"));
	mu_assert_string_eq("/a/b/c.flc", buf);
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), "/", "c.flc"));
	mu_assert_string_eq("/c.flc", buf);
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), "//", "c.flc"));
	mu_assert_string_eq("/c.flc", buf);
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), "", "c.flc"));
	mu_assert_string_eq("c.flc", buf);
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), "a", "c"));
	mu_assert_string_eq("a/c", buf);
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), "/a/", ""));
	mu_assert_string_eq("/a", buf);
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), "/a", "/c"));
	mu_assert_string_eq("/a/c", buf);
	/* in place */
	snprintf(buf, sizeof(buf), "/a/");
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), buf, "b"));
	mu_assert_string_eq("/a/b", buf);
	/* too long */
	mu_assert_int_eq(Err_too_big, shelf_path_join(small, sizeof(small), "/abc", "def"));
	mu_assert_string_eq("", small);
	mu_assert_int_eq(Success, shelf_path_join(small, sizeof(small), "/abc", "de"));
	mu_assert_string_eq("/abc/de", small);

	/* parent */
	mu_check(shelf_path_parent(buf, sizeof(buf), "/a/b/c"));
	mu_assert_string_eq("/a/b", buf);
	mu_check(shelf_path_parent(buf, sizeof(buf), "/a/b/c/"));
	mu_assert_string_eq("/a/b", buf);
	mu_check(shelf_path_parent(buf, sizeof(buf), "/a//b"));
	mu_assert_string_eq("/a", buf);
	mu_check(shelf_path_parent(buf, sizeof(buf), "/a"));
	mu_assert_string_eq("/", buf);
	mu_check(shelf_path_parent(buf, sizeof(buf), "/a/"));
	mu_assert_string_eq("/", buf);
	mu_check(!shelf_path_parent(buf, sizeof(buf), "/"));
	mu_assert_string_eq("/", buf);
	mu_check(!shelf_path_parent(buf, sizeof(buf), "///"));
	mu_assert_string_eq("/", buf);
	mu_check(shelf_path_parent(buf, sizeof(buf), "a/b"));
	mu_assert_string_eq("a", buf);
	mu_check(shelf_path_parent(buf, sizeof(buf), "a"));
	mu_assert_string_eq(".", buf);
	mu_check(!shelf_path_parent(buf, sizeof(buf), ""));
	mu_assert_string_eq("", buf);

	/* last */
	mu_assert_int_eq(Success, shelf_path_last(buf, sizeof(buf), "/a/b/c.flc"));
	mu_assert_string_eq("c.flc", buf);
	mu_assert_int_eq(Success, shelf_path_last(buf, sizeof(buf), "/a/b//"));
	mu_assert_string_eq("b", buf);
	mu_assert_int_eq(Success, shelf_path_last(buf, sizeof(buf), "/"));
	mu_assert_string_eq("/", buf);
	mu_assert_int_eq(Success, shelf_path_last(buf, sizeof(buf), "name"));
	mu_assert_string_eq("name", buf);
	mu_assert_int_eq(Err_too_big, shelf_path_last(small, sizeof(small), "/a/abcdefgh"));
	mu_assert_string_eq("", small);

	mu_check(shelf_path_root_len("/x") == 1);
	mu_check(shelf_path_root_len("x") == 0);

#ifdef _WIN32
	mu_check(shelf_path_root_len("C:\\x") == 3);
	mu_check(!shelf_path_parent(buf, sizeof(buf), "C:\\"));
	mu_assert_string_eq("C:\\", buf);
	mu_check(shelf_path_parent(buf, sizeof(buf), "C:\\a"));
	mu_assert_string_eq("C:\\", buf);
	mu_check(shelf_path_parent(buf, sizeof(buf), "C:/a/b/"));
	mu_assert_string_eq("C:/a", buf);
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), "C:\\", "x.flc"));
	mu_assert_string_eq("C:\\x.flc", buf);
	mu_assert_int_eq(Success, shelf_path_join(buf, sizeof(buf), "C:\\a\\", "x.flc"));
	mu_assert_string_eq("C:\\a\\x.flc", buf);
	mu_assert_int_eq(Success, shelf_path_last(buf, sizeof(buf), "C:\\a\\b\\"));
	mu_assert_string_eq("b", buf);
	mu_check(!shelf_path_parent(buf, sizeof(buf), "\\\\server\\share\\"));
	mu_assert_string_eq("\\\\server\\share\\", buf);
	mu_check(shelf_path_parent(buf, sizeof(buf), "\\\\server\\share\\a"));
	mu_assert_string_eq("\\\\server\\share\\", buf);
#else
	/* A backslash is part of a name off Windows. */
	mu_assert_int_eq(Success, shelf_path_last(buf, sizeof(buf), "/a/b\\c"));
	mu_assert_string_eq("b\\c", buf);
#endif
}

MU_TEST_SUITE(shelf_list_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(lists_folders_and_browsable_files_only);
	MU_RUN_TEST(reads_frames_size_and_speed_from_headers);
	MU_RUN_TEST(unreadable_file_is_listed_with_flag);
	MU_RUN_TEST(path_over_66_characters_lists);
	MU_RUN_TEST(utf8_and_long_names_round_trip);
	MU_RUN_TEST(unreadable_folder_returns_error_and_empty_list);
	MU_RUN_TEST(parent_and_join_handle_root_and_trailing_separators);
}

int main(void)
{
	MU_RUN_SUITE(shelf_list_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
