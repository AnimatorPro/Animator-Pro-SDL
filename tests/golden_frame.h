/* golden_frame.h - capture the presented frame and compare it with a golden.
 *
 * A GoldenFrame is a packed RGB image (3 bytes per pixel, rows top to
 * bottom).  golden_compare() checks a frame byte for byte against
 * <dir>/<name>.gfr, where <dir> is tests/golden unless golden_set_dir() says
 * otherwise.  With GOLDEN_UPDATE=1 in the environment it rewrites the file
 * instead.  The .gfr layout is described in tests/golden/README.md.
 */
#ifndef GOLDEN_FRAME_H
#define GOLDEN_FRAME_H

#include <stdbool.h>

typedef struct golden_frame {
	int width;
	int height;
	unsigned char* rgb; /* width * height * 3 bytes */
} GoldenFrame;

/* First difference found by golden_compare_ex(). */
typedef struct golden_diff {
	bool size_mismatch; /* golden file missing, unreadable or another size */
	int x, y;           /* first differing pixel in raster order */
	unsigned char expected[3];
	unsigned char actual[3];
} GoldenDiff;

/* Allocate a zeroed frame of w x h.  Returns false on failure. */
bool golden_frame_alloc(GoldenFrame* f, int w, int h);

/* Free a frame's pixels and zero it. */
void golden_frame_free(GoldenFrame* f);

/* The presented frame: the visible screen cel as RGB, each pixel being its
 * colour map entry (rgb = cmap[index]).  Returns 0 on success. */
int golden_capture_screen(GoldenFrame* out);

/* Directory that golden names resolve in; NULL restores tests/golden. */
void golden_set_dir(const char* dir);

/* Write or read a .gfr file at path.  Return 0 on success. */
int golden_write(const GoldenFrame* f, const char* path);
int golden_read(GoldenFrame* out, const char* path);

/* Compare f with <dir>/<name>.gfr.  Returns 0 if identical; otherwise fills
 * diff (when non-NULL) and returns non-zero.  Honours GOLDEN_UPDATE=1 by
 * writing the file and returning 0. */
int golden_compare_ex(const GoldenFrame* f, const char* name, GoldenDiff* diff);

/* golden_compare_ex() that prints the first differing pixel to stderr. */
int golden_compare(const GoldenFrame* f, const char* name);

/* golden_compare_ex() and golden_compare() looking only at the pixels where
 * where[y * width + x] is non-zero (all of them when where is NULL). */
int golden_compare_where_ex(const GoldenFrame* f, const char* name, const unsigned char* where,
							GoldenDiff* diff);
int golden_compare_where(const GoldenFrame* f, const char* name, const unsigned char* where);

/* Compare the bytes of the file at actual_path with <dir>/<name>.txt.
 * Returns 0 if identical; otherwise prints the first differing line to
 * stderr and returns non-zero.  A missing golden is a failure.  Honours
 * GOLDEN_UPDATE=1 by copying the file over the golden and returning 0. */
int golden_compare_text(const char* actual_path, const char* name);

/* Write f as a PNG for a person to look at.  Returns 0 on success. */
int golden_dump_png(const GoldenFrame* f, const char* path);

#endif
