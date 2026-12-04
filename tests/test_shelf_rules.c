/* test_shelf_rules.c - the Media Shelf's sort, FIND filter, tile labels and
 * PLACES path lines (shelf.h).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "minunit.h"

#include "errcodes.h"
#include "shelf.h"

/*--------------------------------------------------------------*/
/* Helpers.                                                     */
/*--------------------------------------------------------------*/

static Shelf_entry entries[8];

static void set_entry(Shelf_entry* e, const char* name, bool folder, int64_t mtime,
	int64_t size, int frames)
{
	memset(e, 0, sizeof(*e));
	snprintf(e->name, sizeof(e->name), "%s", name);
	e->is_folder = folder;
	e->kind = folder ? SHELF_KIND_FOLDER : SHELF_KIND_FLIC;
	e->mtime = mtime;
	e->size = size;
	e->frames = frames;
}

/* entries[] names joined by ' ' into buf, to compare an order at a glance. */
static const char* order(int n)
{
	static char buf[512];
	int i;

	buf[0] = '\0';
	for (i = 0; i < n; i++) {
		if (i > 0) {
			strcat(buf, " ");
		}
		strcat(buf, entries[i].name);
	}
	return buf;
}

/* A mix of folders and files: the folders' dates, sizes and frames would put
 * them last under every key if folders were not kept first. */
static int make_mix(void)
{
	set_entry(&entries[0], "b.flc", false, 300, 10, 5);
	set_entry(&entries[1], "zeta", true, 1, 0, 0);
	set_entry(&entries[2], "A.flc", false, 100, 30, 5);
	set_entry(&entries[3], "c.cel", false, 200, 20, 9);
	set_entry(&entries[4], "Alpha", true, 2, 0, 0);
	set_entry(&entries[5], "d.fli", false, 300, 30, 1);
	return 6;
}

/*--------------------------------------------------------------*/
/* Sort.                                                        */
/*--------------------------------------------------------------*/

MU_TEST(sort_puts_folders_first_then_by_key)
{
	int n;

	/* Name: case-insensitive. */
	n = make_mix();
	shelf_sort(entries, n, SHELF_SORT_NAME);
	mu_assert_string_eq("Alpha zeta A.flc b.flc c.cel d.fli", order(n));

	/* Date: newest first; b and d tie at 300 and fall back to name. */
	n = make_mix();
	shelf_sort(entries, n, SHELF_SORT_DATE);
	mu_assert_string_eq("Alpha zeta b.flc d.fli c.cel A.flc", order(n));

	/* Size: largest first; A and d tie at 30. */
	n = make_mix();
	shelf_sort(entries, n, SHELF_SORT_SIZE);
	mu_assert_string_eq("Alpha zeta A.flc d.fli c.cel b.flc", order(n));

	/* Frames: most first; A and b tie at 5. */
	n = make_mix();
	shelf_sort(entries, n, SHELF_SORT_FRAMES);
	mu_assert_string_eq("Alpha zeta c.cel A.flc b.flc d.fli", order(n));

	/* Empty and single lists are left alone. */
	shelf_sort(entries, 0, SHELF_SORT_NAME);
	shelf_sort(entries, 1, SHELF_SORT_DATE);
	mu_assert_string_eq("Alpha", order(1));
}

MU_TEST(natural_name_order)
{
	int n = 0;

	set_entry(&entries[n++], "walk10.flc", false, 0, 0, 0);
	set_entry(&entries[n++], "walk2.flc", false, 0, 0, 0);
	set_entry(&entries[n++], "Walk1.flc", false, 0, 0, 0);
	set_entry(&entries[n++], "walk.flc", false, 0, 0, 0);
	set_entry(&entries[n++], "walk02b.flc", false, 0, 0, 0);
	set_entry(&entries[n++], "walk2a.flc", false, 0, 0, 0);
	shelf_sort(entries, n, SHELF_SORT_NAME);
	mu_assert_string_eq("walk.flc Walk1.flc walk2.flc walk2a.flc walk02b.flc walk10.flc",
		order(n));

	mu_check(shelf_name_cmp("walk2", "walk10") < 0);
	mu_check(shelf_name_cmp("walk10", "walk2") > 0);
	mu_check(shelf_name_cmp("WALK", "walk") != 0); /* total order */
	mu_check(shelf_name_cmp("abc", "ABD") < 0);
	mu_check(shelf_name_cmp("a", "a") == 0);
	mu_check(shelf_name_cmp("a", "ab") < 0);
	mu_check(shelf_name_cmp("frame99999999999999999999", "frame100000000000000000000") < 0);
}

/*--------------------------------------------------------------*/
/* FIND.                                                        */
/*--------------------------------------------------------------*/

MU_TEST(filter_is_case_insensitive_substring_with_counts)
{
	int matches[16];
	char status[32];
	int i, got;
	const char* names[15] = {
		"intro.flc", "walk_cycle_v3.flc", "title.flc", "city_night.flc", "hero_jump.flc",
		"explode.flc", "dancing.flc", "sparkle.cel", "logo_spin.flc", "desert_run.flc",
		"renders", "sprites", "a.flc", "b.flc", "c.flc",
	};
	Shelf_entry* many = calloc(15, sizeof(Shelf_entry));

	mu_check(many != NULL);
	for (i = 0; i < 15; i++) {
		set_entry(&many[i], names[i], i >= 10 && i < 12, 0, 0, 0);
	}

	got = shelf_filter(many, 15, "WALK", matches);
	mu_assert_int_eq(1, got);
	mu_assert_int_eq(1, matches[0]);
	shelf_filter_status(status, sizeof(status), got, 15);
	mu_assert_string_eq("1 OF 15", status);

	/* Substring anywhere, both cases, folders too. */
	got = shelf_filter(many, 15, "Er", matches);
	mu_assert_int_eq(3, got); /* hero_jump, desert_run, renders */
	mu_assert_int_eq(4, matches[0]);
	mu_assert_int_eq(9, matches[1]);
	mu_assert_int_eq(10, matches[2]);

	/* The suffix is part of the name. */
	mu_assert_int_eq(1, shelf_filter(many, 15, ".CEL", matches));

	/* Empty matches everything, in order. */
	got = shelf_filter(many, 15, "", matches);
	mu_assert_int_eq(15, got);
	mu_assert_int_eq(14, matches[14]);
	mu_assert_int_eq(15, shelf_filter(many, 15, NULL, matches));

	got = shelf_filter(many, 15, "zzz", matches);
	mu_assert_int_eq(0, got);
	shelf_filter_status(status, sizeof(status), got, 15);
	mu_assert_string_eq("0 OF 15", status);

	mu_check(shelf_filter_match("Duck Movie", "duck m"));
	mu_check(!shelf_filter_match("duck", "duck movie"));
	mu_check(shelf_filter_match("\xc3\xa9t\xc3\xa9.flc", "\xc3\xa9t")); /* UTF-8 bytes match as given */
	free(many);
}

/*--------------------------------------------------------------*/
/* Tile labels.                                                 */
/*--------------------------------------------------------------*/

MU_TEST(tile_label_cuts_to_seven_plus_dots)
{
	char label[SHELF_LABEL_SIZE];

	shelf_tile_label(label, "WALK_CYCLE_V3.FLC", false);
	mu_assert_string_eq("WALK_CY..", label);
	shelf_tile_label(label, "HERO_JUMP.FLC", false); /* exactly 9: kept */
	mu_assert_string_eq("HERO_JUMP", label);
	shelf_tile_label(label, "SPARKLE.CEL", false);
	mu_assert_string_eq("SPARKLE", label);
	shelf_tile_label(label, "CITY_NIGHT.FLC", false); /* 10: cut */
	mu_assert_string_eq("CITY_NI..", label);
	shelf_tile_label(label, "Mixed.Case.flc", false); /* only the last suffix goes */
	mu_assert_string_eq("Mixed.C..", label);
	shelf_tile_label(label, "noext", false);
	mu_assert_string_eq("noext", label);
	shelf_tile_label(label, "", false);
	mu_assert_string_eq("", label);
}

MU_TEST(tile_label_never_splits_utf8)
{
	char label[SHELF_LABEL_SIZE];

	/* Nine 2-byte characters: 18 bytes, but 9 characters, so kept. */
	shelf_tile_label(label, "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9.flc",
		false);
	mu_assert_string_eq("\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9", label);

	/* Ten: the first seven whole characters then "..". */
	shelf_tile_label(label,
		"\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9.flc", false);
	mu_assert_string_eq("\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9..", label);

	/* Mixed widths: 3-byte and 4-byte characters among ASCII. */
	shelf_tile_label(label, "a\xe6\x97\xa5" "b\xf0\x9f\x98\x80" "cdefgh.cel", false);
	mu_assert_string_eq("a\xe6\x97\xa5" "b\xf0\x9f\x98\x80" "cde..", label);

	/* Nine 4-byte characters fill the buffer exactly. */
	shelf_tile_label(label,
		"\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80"
		"\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80",
		false);
	mu_assert_int_eq(36, (int)strlen(label));
}

MU_TEST(folder_label_gets_trailing_slash)
{
	char label[SHELF_LABEL_SIZE];

	shelf_tile_label(label, "RENDERS", true);
	mu_assert_string_eq("RENDERS/", label);
	shelf_tile_label(label, "PROJECTS", true); /* 8 + '/' is 9: kept */
	mu_assert_string_eq("PROJECTS/", label);
	shelf_tile_label(label, "FAVORITES", true); /* 9 + '/' is 10: cut */
	mu_assert_string_eq("FAVORIT..", label);
	shelf_tile_label(label, "v1.2", true); /* a folder keeps its dot */
	mu_assert_string_eq("v1.2/", label);
}

/*--------------------------------------------------------------*/
/* PLACES path lines.                                           */
/*--------------------------------------------------------------*/

static const char* line_text(const Shelf_path_line* line)
{
	static char buf[1024];

	if (shelf_path_line_text(buf, sizeof(buf), line) < Success) {
		return "(too big)";
	}
	return buf;
}

MU_TEST(path_lines_from_home_and_from_root)
{
	Shelf_path_line* lines = NULL;
	int n;
#ifdef _WIN32
	const char* home = "C:\\Users\\kiki";
	const char* in_home = "C:\\Users\\kiki\\PROJECTS\\DUCK MOVIE\\FLICS\\";
	const char* outside = "D:\\WORK\\FLICS";
	const char* root = "D:\\";
	const char* root_label = "D:\\";
#else
	const char* home = "/Users/kiki/";
	const char* in_home = "/Users/kiki/PROJECTS/DUCK MOVIE/FLICS/";
	const char* outside = "/Volumes/WORK/FLICS";
	const char* root = "/";
	const char* root_label = "/";
#endif

	/* Inside home: as in shelf-320x200-places.png. */
	n = shelf_path_lines(in_home, home, &lines);
	mu_assert_int_eq(4, n);
	mu_assert_string_eq("~/", line_text(&lines[0]));
	mu_assert_string_eq(" PROJECTS/", line_text(&lines[1]));
	mu_assert_string_eq("  DUCK MOVIE/", line_text(&lines[2]));
	mu_assert_string_eq("   FLICS/", line_text(&lines[3]));
	mu_assert_int_eq(3, lines[3].depth);
	mu_check(strncmp(lines[0].path, home, strlen(lines[0].path)) == 0);
	mu_assert_int_eq((int)strlen(in_home) - 1, (int)strlen(lines[3].path));
	mu_check(strncmp(lines[2].path, in_home, strlen(lines[2].path)) == 0);
	mu_check(strcmp(lines[2].path + strlen(lines[2].path) - 10, "DUCK MOVIE") == 0);
	shelf_path_lines_free(lines);

	/* Home itself is one line. */
	n = shelf_path_lines(home, home, &lines);
	mu_assert_int_eq(1, n);
	mu_assert_string_eq("~/", line_text(&lines[0]));
	shelf_path_lines_free(lines);

	/* Outside home: from the root. */
	n = shelf_path_lines(outside, home, &lines);
	mu_assert_int_eq(4 - (root_label[1] != '\0' ? 1 : 0), n);
	mu_assert_string_eq(root_label, line_text(&lines[0]));
	mu_assert_string_eq(root_label, lines[0].path);
#ifdef _WIN32
	mu_assert_string_eq(" WORK/", line_text(&lines[1]));
	mu_assert_string_eq("  FLICS/", line_text(&lines[2]));
#else
	mu_assert_string_eq(" Volumes/", line_text(&lines[1]));
	mu_assert_string_eq("  WORK/", line_text(&lines[2]));
	mu_assert_string_eq("   FLICS/", line_text(&lines[3]));
#endif
	mu_assert_string_eq(outside, lines[n - 1].path);
	shelf_path_lines_free(lines);

	/* A sibling whose name starts with home's is not inside it. */
#ifndef _WIN32
	n = shelf_path_lines("/Users/kikiother/x", home, &lines);
	mu_assert_int_eq(4, n);
	mu_assert_string_eq("/", line_text(&lines[0]));
	shelf_path_lines_free(lines);
#endif

	/* The root alone, and no home at all. */
	n = shelf_path_lines(root, NULL, &lines);
	mu_assert_int_eq(1, n);
	mu_assert_string_eq(root_label, line_text(&lines[0]));
	shelf_path_lines_free(lines);
	n = shelf_path_lines(in_home, "", &lines);
	mu_assert_int_eq(6, n);
	mu_assert_string_eq(root_label, line_text(&lines[0]));
	shelf_path_lines_free(lines);

	/* Bad input leaves no lines. */
	mu_check(shelf_path_lines("", home, &lines) < Success);
	mu_check(lines == NULL);
}

MU_TEST_SUITE(shelf_rules_suite)
{
	MU_RUN_TEST(sort_puts_folders_first_then_by_key);
	MU_RUN_TEST(natural_name_order);
	MU_RUN_TEST(filter_is_case_insensitive_substring_with_counts);
	MU_RUN_TEST(tile_label_cuts_to_seven_plus_dots);
	MU_RUN_TEST(tile_label_never_splits_utf8);
	MU_RUN_TEST(folder_label_gets_trailing_slash);
	MU_RUN_TEST(path_lines_from_home_and_from_root);
}

int main(void)
{
	MU_RUN_SUITE(shelf_rules_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
