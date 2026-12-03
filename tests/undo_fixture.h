/* undo_fixture.h - headless harness for driving the app's core in tests.
 *
 * The first undo_fixture_init() boots the application core once per process
 * (SDL dummy video driver, resources, tools, a small pencel and undof).  Every
 * init gives the test a fresh scratch directory and a new temp flic of N
 * frames; undo_fixture_cleanup() closes the flic and deletes the directory.
 * undo_fixture_shutdown() tears the whole core down at the end of a run.
 */
#ifndef UNDO_FIXTURE_H
#define UNDO_FIXTURE_H

#include "jimk.h"

#define UNDO_FIXTURE_WIDTH 64
#define UNDO_FIXTURE_HEIGHT 48

/* Boot (first call) and create a temp flic of frame_count blank frames.
 * Returns Success or a negative Errcode. */
Errcode undo_fixture_init(int frame_count);

/* undo_fixture_init with a pencel and flic of width x height instead of
 * UNDO_FIXTURE_WIDTH x UNDO_FIXTURE_HEIGHT.  The screen's own size makes the
 * pencel the whole screen. */
Errcode undo_fixture_init_size(int frame_count, int width, int height);

/* Screen size for the following inits: the next init reopens the screen at
 * width x height (menus scale with it).  0, 0 returns to the size the core
 * booted at. */
void undo_fixture_set_screen_size(int width, int height);

/* Close the temp flic and delete the per-test directory. */
void undo_fixture_cleanup(void);

/* Tear the application core down; call once before exit. */
void undo_fixture_shutdown(void);

/* Directory holding this test's temp and preference files. */
const char* undo_fixture_dir(void);

/* Number of frames in the temp flic. */
int undo_fixture_frame_count(void);

/* Index of the current frame. */
int undo_fixture_frame(void);

/* Go to frame ix through the normal seek path (current frame is written back
 * first). */
void undo_fixture_seek(int ix);

/* Draw a deterministic pattern, derived from seed, into the current frame and
 * mark it dirty.  Different seeds give different pixels and palette entries. */
void undo_fixture_draw_pattern(int seed);

/* Checksum of the current frame's pixels and cmap. */
unsigned long undo_fixture_checksum(void);

/* Frame count of the flic at path (-1 on error), with a pixel hash of each
 * of the first max frames in sums. */
int undo_fixture_flic_frames(const char* path, unsigned long* sums, int max);

/* Hash of a file's bytes ("=:" names allowed); 0 if it cannot be read. */
unsigned long undo_fixture_file_sum(const char* path);

/* undo_fixture_file_sum for a flic or a cel record (THECEL.TMP), leaving out
 * the create and update times in its header; 0 if it cannot be read. */
unsigned long undo_fixture_flic_sum_untimed(const char* path);

/* Move the create and update times in the header of the flic or cel record
 * at path back by 'seconds', as if it had been written that much earlier.
 * Returns false if path is not a flic. */
bool undo_fixture_age_flic(const char* path, long seconds);

/* undo_fixture_age_flic on every flic-format file in the undo directory
 * whose name ends in 'suffix'; returns how many were aged. */
int undo_fixture_age_undo_flics(const char* suffix, long seconds);

/* Make error boxes non-modal: while on, errline/softerr print to stderr
 * instead of waiting for a click.  Returns the previous setting's token;
 * pass it back with on=false to restore. */
void* undo_fixture_errors_to_stderr(bool on, void* token);

/* Names of the entries in dir other than "." and ".." (portable stand-in for
 * opendir/readdir).  *names gets a malloc'd array of malloc'd strings; free it
 * with undo_fixture_free_names().  Returns the count, or -1 if dir can't be
 * read. */
int undo_fixture_dir_names(const char* dir, char*** names);
void undo_fixture_free_names(char** names, int count);

#endif
