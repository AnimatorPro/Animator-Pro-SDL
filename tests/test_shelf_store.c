/* test_shelf_store.c - the Media Shelf's recents, pins and user folders.
 *
 * The store file lives in the undo fixture's preferences directory
 * (VPAINT_PREFS_DIR), so every test starts from undo_fixture_init().
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _MSC_VER
#include <direct.h>
#else
#include <unistd.h>
#endif

#include "minunit.h"

#include "errcodes.h"
#include "jfile.h"
#include "jimk.h"
#include "shelf_store.h"

#include "undo_fixture.h"

static Shelf_store* st;

static void test_setup(void)
{
	st = calloc(1, sizeof(*st));
	undo_fixture_init(1);
	pj_delete(shelf_store_path());
}

static void test_teardown(void)
{
	shelf_set_user_folder_fn(NULL);
	pj_delete(shelf_store_path());
	undo_fixture_cleanup();
	free(st);
	st = NULL;
}

/* <undo_fixture_dir()>/name in a static buffer. */
static const char* scratch(const char* name)
{
	static char path[2][PATH_SIZE];
	static int which;

	which ^= 1;
	snprintf(path[which], PATH_SIZE, "%s/%s", undo_fixture_dir(), name);
	return path[which];
}

static void write_file(const char* path, const void* bytes, size_t n)
{
	FILE* fp = fopen(path, "wb");

	if (fp != NULL) {
		fwrite(bytes, 1, n, fp);
		fclose(fp);
	}
}

static void write_text(const char* path, const char* text)
{
	write_file(path, text, strlen(text));
}

static void rmdir_path(const char* path)
{
#ifdef _MSC_VER
	_rmdir(path);
#else
	rmdir(path);
#endif
}

/* The whole file as a malloc'd string, or NULL. */
static char* read_text(const char* path)
{
	FILE* fp = fopen(path, "rb");
	char* buf;
	long n;

	if (fp == NULL) {
		return NULL;
	}
	fseek(fp, 0, SEEK_END);
	n = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	buf = malloc(n + 1);
	n = (long)fread(buf, 1, n, fp);
	buf[n] = '\0';
	fclose(fp);
	return buf;
}

/*--------------------------------------------------------------*/
/* Recents.                                                     */
/*--------------------------------------------------------------*/

MU_TEST(recents_newest_first_capped_at_20)
{
	char path[64];
	int i;

	mu_assert_int_eq(20, SHELF_RECENT_MAX);
	for (i = 0; i < 25; i++) {
		snprintf(path, sizeof(path), "/flics/f%02d.flc", i);
		shelf_store_add_recent(st, path);
		mu_assert_int_eq(i < 20 ? i + 1 : 20, st->recent_count);
	}
	for (i = 0; i < 20; i++) {
		snprintf(path, sizeof(path), "/flics/f%02d.flc", 24 - i);
		mu_assert_string_eq(path, st->recent[i]);
	}

	/* The cap holds through a save and load. */
	mu_assert_int_eq(Success, shelf_store_save(st, NULL));
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(20, st->recent_count);
	mu_assert_string_eq("/flics/f24.flc", st->recent[0]);
	mu_assert_string_eq("/flics/f05.flc", st->recent[19]);

	/* Empty and over-long paths are not recorded. */
	{
		char* longpath = malloc(PATH_SIZE + 2);

		memset(longpath, 'a', PATH_SIZE + 1);
		longpath[PATH_SIZE + 1] = '\0';
		shelf_store_add_recent(st, longpath);
		shelf_store_add_recent(st, "");
		free(longpath);
	}
	mu_assert_string_eq("/flics/f24.flc", st->recent[0]);
	mu_assert_int_eq(20, st->recent_count);
}

MU_TEST(recent_again_moves_to_top)
{
	char path[64];
	int i;

	shelf_store_add_recent(st, "/a.flc");
	shelf_store_add_recent(st, "/b.flc");
	shelf_store_add_recent(st, "/c.flc");
	shelf_store_add_recent(st, "/b.flc");
	mu_assert_int_eq(3, st->recent_count);
	mu_assert_string_eq("/b.flc", st->recent[0]);
	mu_assert_string_eq("/c.flc", st->recent[1]);
	mu_assert_string_eq("/a.flc", st->recent[2]);

	/* Already at the top: nothing moves. */
	shelf_store_add_recent(st, "/b.flc");
	mu_assert_int_eq(3, st->recent_count);
	mu_assert_string_eq("/b.flc", st->recent[0]);
	mu_assert_string_eq("/a.flc", st->recent[2]);

	/* In a full list, moving the oldest to the top drops nothing. */
	shelf_store_clear(st);
	for (i = 0; i < SHELF_RECENT_MAX; i++) {
		snprintf(path, sizeof(path), "/f%02d.flc", i);
		shelf_store_add_recent(st, path);
	}
	shelf_store_add_recent(st, "/f00.flc");
	mu_assert_int_eq(SHELF_RECENT_MAX, st->recent_count);
	mu_assert_string_eq("/f00.flc", st->recent[0]);
	mu_assert_string_eq("/f19.flc", st->recent[1]);
	mu_assert_string_eq("/f01.flc", st->recent[SHELF_RECENT_MAX - 1]);

	/* Removing keeps the rest in order. */
	mu_check(shelf_store_remove_recent(st, "/f19.flc"));
	mu_check(!shelf_store_remove_recent(st, "/f19.flc"));
	mu_assert_int_eq(SHELF_RECENT_MAX - 1, st->recent_count);
	mu_assert_string_eq("/f00.flc", st->recent[0]);
	mu_assert_string_eq("/f18.flc", st->recent[1]);
}

MU_TEST(missing_recent_left_out_of_list)
{
	const char* list[SHELF_RECENT_MAX];
	char first[PATH_SIZE];
	char second[PATH_SIZE];
	char gone[PATH_SIZE];
	int n;

	snprintf(first, sizeof(first), "%s", scratch("first.flc"));
	snprintf(second, sizeof(second), "%s", scratch("café second.cel"));
	snprintf(gone, sizeof(gone), "%s", scratch("gone.flc"));
	write_text(first, "x");
	write_text(second, "x");

	shelf_store_add_recent(st, first);
	shelf_store_add_recent(st, gone);
	shelf_store_add_recent(st, second);

	n = shelf_store_recent_list(st, list, SHELF_RECENT_MAX);
	mu_assert_int_eq(2, n);
	mu_assert_string_eq(second, list[0]);
	mu_assert_string_eq(first, list[1]);

	/* max limits the list. */
	mu_assert_int_eq(1, shelf_store_recent_list(st, list, 1));
	mu_assert_string_eq(second, list[0]);

	/* The missing file stays in the file and comes back when it reappears. */
	mu_assert_int_eq(Success, shelf_store_save(st, NULL));
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(3, st->recent_count);
	mu_assert_string_eq(gone, st->recent[1]);
	write_text(gone, "x");
	n = shelf_store_recent_list(st, list, SHELF_RECENT_MAX);
	mu_assert_int_eq(3, n);
	mu_assert_string_eq(gone, list[1]);
}

/*--------------------------------------------------------------*/
/* Pins.                                                        */
/*--------------------------------------------------------------*/

MU_TEST(pins_add_remove_no_duplicates)
{
	mu_check(shelf_store_add_pin(st, "/art/one"));
	mu_check(shelf_store_add_pin(st, "/art/two"));
	mu_check(shelf_store_add_pin(st, "/art/three"));
	mu_check(!shelf_store_add_pin(st, "/art/two"));
	mu_check(!shelf_store_add_pin(st, ""));
	mu_assert_int_eq(3, st->pin_count);
	mu_assert_string_eq("/art/one", st->pin[0]);
	mu_assert_string_eq("/art/two", st->pin[1]);
	mu_assert_string_eq("/art/three", st->pin[2]);
	mu_check(shelf_store_is_pinned(st, "/art/two"));

	mu_check(shelf_store_remove_pin(st, "/art/two"));
	mu_check(!shelf_store_remove_pin(st, "/art/two"));
	mu_check(!shelf_store_is_pinned(st, "/art/two"));
	mu_assert_int_eq(2, st->pin_count);
	mu_assert_string_eq("/art/one", st->pin[0]);
	mu_assert_string_eq("/art/three", st->pin[1]);

	/* Re-adding puts it at the end. */
	mu_check(shelf_store_add_pin(st, "/art/two"));
	mu_assert_string_eq("/art/two", st->pin[2]);

	/* Duplicates in the file are read once. */
	write_text(shelf_store_path(), "pin /x\npin /y\npin /x\n");
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(2, st->pin_count);
	mu_assert_string_eq("/x", st->pin[0]);
	mu_assert_string_eq("/y", st->pin[1]);
}

/*--------------------------------------------------------------*/
/* The file.                                                    */
/*--------------------------------------------------------------*/

MU_TEST(store_survives_round_trip_and_damage)
{
	static const char bad_utf8[] = "recent /a\xff\xfe.flc\n";
	static const char with_nul[] = "recent /a.flc\n\0\0\0pin /b\n";
	char tmp[PATH_SIZE + 8];
	char* text;
	char* longline;
	size_t n;

	/* No file: empty. */
	st->recent_count = 5;
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(0, st->recent_count);
	mu_assert_int_eq(0, st->pin_count);

	/* The file sits in the preferences directory. */
	mu_check(getenv("VPAINT_PREFS_DIR") != NULL);
	mu_check(strncmp(shelf_store_path(), getenv("VPAINT_PREFS_DIR"),
					 strlen(getenv("VPAINT_PREFS_DIR"))) == 0);
	mu_check(strstr(shelf_store_path(), SHELF_STORE_FILE) != NULL);

	/* Round trip, with UTF-8, spaces and brackets. */
	shelf_store_add_recent(st, "/art/old one.flc");
	shelf_store_add_recent(st, "/art/日本/café [2].cel");
	mu_check(shelf_store_add_pin(st, "/art/日本"));
	mu_check(shelf_store_add_pin(st, "C:\\Users\\me\\Flics"));
	mu_assert_int_eq(Success, shelf_store_save(st, NULL));
	text = read_text(shelf_store_path());
	mu_check(text != NULL);
	mu_assert_string_eq(
		"recent /art/日本/café [2].cel\n"
		"recent /art/old one.flc\n"
		"pin /art/日本\n"
		"pin C:\\Users\\me\\Flics\n",
		text);
	free(text);
	snprintf(tmp, sizeof(tmp), "%s.tmp", shelf_store_path());
	mu_check(!pj_exists(tmp));

	shelf_store_clear(st);
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(2, st->recent_count);
	mu_assert_string_eq("/art/日本/café [2].cel", st->recent[0]);
	mu_assert_string_eq("/art/old one.flc", st->recent[1]);
	mu_assert_int_eq(2, st->pin_count);
	mu_assert_string_eq("/art/日本", st->pin[0]);
	mu_assert_string_eq("C:\\Users\\me\\Flics", st->pin[1]);

	/* shelf_store_record_recent adds to what is on disk. */
	mu_assert_int_eq(Success, shelf_store_record_recent("/art/new.flc"));
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(3, st->recent_count);
	mu_assert_string_eq("/art/new.flc", st->recent[0]);
	mu_assert_int_eq(2, st->pin_count);

	/* CRLF line ends, blank lines and lines of other kinds are fine. */
	write_text(shelf_store_path(), "recent /a.flc\r\n\r\nsort date\r\npin /b\r\n");
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(1, st->recent_count);
	mu_assert_string_eq("/a.flc", st->recent[0]);
	mu_assert_int_eq(1, st->pin_count);
	mu_assert_string_eq("/b", st->pin[0]);

	/* Damaged files read as empty. */
	write_file(shelf_store_path(), bad_utf8, sizeof(bad_utf8) - 1);
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(0, st->recent_count);

	write_file(shelf_store_path(), with_nul, sizeof(with_nul) - 1);
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(0, st->recent_count);
	mu_assert_int_eq(0, st->pin_count);

	write_text(shelf_store_path(), "recent /a.flc\nrecent \n");
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(0, st->recent_count);

	n = PATH_SIZE + 16;
	longline = malloc(n + 1);
	memcpy(longline, "pin ", 4);
	memset(longline + 4, 'a', n - 4);
	longline[n] = '\0';
	write_text(shelf_store_path(), longline);
	free(longline);
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(0, st->pin_count);

	write_text(shelf_store_path(), "recent /a.flc\nrecent /b.flc\xe6\x97");
	mu_assert_int_eq(Success, shelf_store_load(st, NULL));
	mu_assert_int_eq(0, st->recent_count);

	/* A save that cannot write its temporary leaves the old file alone. */
	write_text(shelf_store_path(), "pin /kept\n");
	shelf_store_clear(st);
	shelf_store_add_recent(st, "/lost.flc");
	mu_assert_int_eq(Success, pj_make_dir(tmp));
	mu_check(shelf_store_save(st, NULL) < Success);
	text = read_text(shelf_store_path());
	mu_check(text != NULL);
	mu_assert_string_eq("pin /kept\n", text);
	free(text);
	rmdir_path(tmp);

	/* A save whose rename fails (the target is a folder with a file in it)
	 * leaves no temporary behind. */
	{
		char target[PATH_SIZE];
		char inside[PATH_SIZE + 16];
		char target_tmp[PATH_SIZE + 8];

		snprintf(target, sizeof(target), "%s", scratch("store as folder"));
		snprintf(inside, sizeof(inside), "%s/x", target);
		snprintf(target_tmp, sizeof(target_tmp), "%s.tmp", target);
		mu_assert_int_eq(Success, pj_make_dir(target));
		write_text(inside, "x");
		mu_check(shelf_store_save(st, target) < Success);
		mu_check(!pj_exists(target_tmp));
		mu_check(pj_exists(inside));
		pj_delete(inside);
		rmdir_path(target);
	}
}

/*--------------------------------------------------------------*/
/* User folders.                                                */
/*--------------------------------------------------------------*/

static char stub_home[PATH_SIZE];
static char stub_docs[PATH_SIZE];

static const char* stub_some(Shelf_user_folder_kind kind)
{
	switch (kind) {
		case SHELF_FOLDER_HOME:
			return stub_home; /* with a trailing separator, as SDL gives */
		case SHELF_FOLDER_DESKTOP:
			return NULL; /* SDL cannot say */
		case SHELF_FOLDER_DOCUMENTS:
			return stub_docs; /* SDL names it but it is not there */
		default:
			return NULL;
	}
}

static const char* stub_all(Shelf_user_folder_kind kind)
{
	return kind == SHELF_FOLDER_DESKTOP ? "" : stub_home;
}

MU_TEST(user_folders_skip_unknown)
{
	Shelf_user_folder folders[SHELF_FOLDER_COUNT];
	int n;
	int i;

	snprintf(stub_home, sizeof(stub_home), "%s/", undo_fixture_dir());
	snprintf(stub_docs, sizeof(stub_docs), "%s/no such folder/", undo_fixture_dir());

	shelf_set_user_folder_fn(stub_some);
	n = shelf_user_folders(folders);
	mu_assert_int_eq(1, n);
	mu_assert_int_eq(SHELF_FOLDER_HOME, folders[0].kind);
	mu_assert_string_eq("Home", folders[0].label);
	mu_assert_string_eq(undo_fixture_dir(), folders[0].path);

	/* An empty answer counts as unknown too; order is kept. */
	shelf_set_user_folder_fn(stub_all);
	n = shelf_user_folders(folders);
	mu_assert_int_eq(2, n);
	mu_assert_int_eq(SHELF_FOLDER_HOME, folders[0].kind);
	mu_assert_int_eq(SHELF_FOLDER_DOCUMENTS, folders[1].kind);
	mu_assert_string_eq("Documents", folders[1].label);

	/* The real lookup: whatever SDL supplies exists and has no trailing
	 * separator. */
	shelf_set_user_folder_fn(NULL);
	n = shelf_user_folders(folders);
	mu_check(n >= 0 && n <= SHELF_FOLDER_COUNT);
	for (i = 0; i < n; i++) {
		size_t len = strlen(folders[i].path);

		mu_check(pj_folder_exists(folders[i].path));
		mu_check(len == 1 || folders[i].path[len - 1] != '/');
		mu_check(i == 0 || folders[i].kind > folders[i - 1].kind);
	}
}

MU_TEST_SUITE(shelf_store_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(recents_newest_first_capped_at_20);
	MU_RUN_TEST(recent_again_moves_to_top);
	MU_RUN_TEST(missing_recent_left_out_of_list);
	MU_RUN_TEST(pins_add_remove_no_duplicates);
	MU_RUN_TEST(store_survives_round_trip_and_damage);
	MU_RUN_TEST(user_folders_skip_unknown);
}

int main(void)
{
	MU_RUN_SUITE(shelf_store_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
