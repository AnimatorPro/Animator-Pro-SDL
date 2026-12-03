/* shelf_golden.h - whole-screen goldens for the shelf.
 *
 * Goldens live in tests/golden/shelf/<name>.gfr.  A comparison that fails
 * writes what the screen showed beside the golden, as <name>.actual.gfr and
 * <name>.actual.png (git ignores them), and a passing one deletes any left
 * from an earlier run.  GOLDEN_UPDATE=1 rewrites the golden instead, as for
 * every golden_frame.h comparison:
 *
 *   GOLDEN_UPDATE=1 ctest --test-dir _build -R test_shelf
 *
 * Name goldens after the screen size they were made at (for example
 * "grid_320x200", "grid_640x400").
 */
#ifndef SHELF_GOLDEN_H
#define SHELF_GOLDEN_H

#include "golden_frame.h"

/* Directory the shelf goldens live in; NULL restores tests/golden/shelf. */
void shelf_golden_set_dir(const char* dir);
const char* shelf_golden_dir(void);

/* Compare f with <dir>/<name>.gfr.  Returns 0 if identical (or rewritten
 * under GOLDEN_UPDATE=1); otherwise prints the first difference, writes
 * <name>.actual.gfr and <name>.actual.png beside the golden and returns
 * non-zero. */
int shelf_golden_compare(const GoldenFrame* f, const char* name);

/* Capture the presented screen and shelf_golden_compare() it. */
int shelf_golden_check_screen(const char* name);

#endif
