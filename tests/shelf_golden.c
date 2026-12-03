/* shelf_golden.c - see shelf_golden.h */

#include <stdio.h>
#include <string.h>

#include "shelf_golden.h"

#ifndef SHELF_GOLDEN_DIR
#define SHELF_GOLDEN_DIR "tests/golden/shelf"
#endif

static char shelf_dir[1024] = SHELF_GOLDEN_DIR;

void shelf_golden_set_dir(const char* dir)
{
	snprintf(shelf_dir, sizeof(shelf_dir), "%s", dir != NULL ? dir : SHELF_GOLDEN_DIR);
}

const char* shelf_golden_dir(void)
{
	return shelf_dir;
}

int shelf_golden_compare(const GoldenFrame* f, const char* name)
{
	char gfr[1200], png[1200];
	int result;

	golden_set_dir(shelf_dir);
	result = golden_compare(f, name);
	golden_set_dir(NULL);

	snprintf(gfr, sizeof(gfr), "%s/%s.actual.gfr", shelf_dir, name);
	snprintf(png, sizeof(png), "%s/%s.actual.png", shelf_dir, name);
	if (result == 0) {
		remove(gfr);
		remove(png);
		return 0;
	}
	if (golden_write(f, gfr) != 0 || golden_dump_png(f, png) != 0) {
		fprintf(stderr, "golden %s: cannot write %s\n", name, gfr);
	} else {
		fprintf(stderr, "golden %s: actual screen written to %s\n", name, png);
	}
	return result;
}

int shelf_golden_check_screen(const char* name)
{
	GoldenFrame f;
	int result;

	memset(&f, 0, sizeof(f));
	if (golden_capture_screen(&f) != 0) {
		fprintf(stderr, "golden %s: cannot capture the screen\n", name);
		return -1;
	}
	result = shelf_golden_compare(&f, name);
	golden_frame_free(&f);
	return result;
}
