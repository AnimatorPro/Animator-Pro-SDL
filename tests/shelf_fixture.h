/* shelf_fixture.h - a folder tree of real flics and cels for shelf tests.
 *
 * shelf_fixture_make() builds <undo_fixture_dir()>/media/shelf after
 * undo_fixture_init(): small flics of several frames at a few sizes, Animator
 * cels, a hidden flic, a text file, and subfolders, with names that are long,
 * have spaces and brackets, or are UTF-8.  shelf_fixture_remove() deletes the
 * tree (undo_fixture_cleanup() would too).
 *
 *   shelf/
 *     small.flc                       320x200, 4 frames
 *     big.flc                         640x400, 3 frames
 *     wide strip [1].flc              200x50, 5 frames (not 16:10)
 *     café_é.flc                      64x48, 3 frames
 *     a flic whose name is well over forty characters long.flc  80x50, 2 frames
 *     .hidden.flc                     64x48, 2 frames
 *     notes.txt                       text
 *     日本.cel                        Animator Pro cel: 48x32 flic, cel chunk, 3 frames
 *     sprite.cel                      Animator 1 cel: 40x30 pic
 *     sub/
 *       inside.flc                    64x48, 2 frames
 *     <SHELF_FIXTURE_LONG_DIR>/
 *       deep.flc                      64x48, 2 frames
 */
#ifndef SHELF_FIXTURE_H
#define SHELF_FIXTURE_H

#include <stdbool.h>

#include "jimk.h"

/* The folder holding the tree, so a screen showing the folder above the
 * root shows the same name in every run. */
#define SHELF_FIXTURE_PARENT "media"

/* Relative path (two folders, more than 66 characters) of the deep folder. */
#define SHELF_FIXTURE_LONG_DIR                                                                   \
	"a folder with a rather long name for testing (1)/and another folder inside it, also long"

/* One file the fixture writes. */
typedef struct shelf_fixture_file {
	const char* name; /* path relative to the shelf root */
	int width, height;
	int frames;  /* 0 for a file that is not a flic or cel */
	bool is_cel; /* .cel: Animator Pro cel (flic) or Animator 1 cel (pic) */
	bool is_pic; /* written as a pic (Animator 1 cel) rather than a flic */
} Shelf_fixture_file;

/* Build the tree.  Returns Success or a negative Errcode. */
Errcode shelf_fixture_make(void);

/* Delete the tree if it is there. */
void shelf_fixture_remove(void);

/* Absolute path of the shelf root ("" before shelf_fixture_make). */
const char* shelf_fixture_root(void);

/* Absolute path of a file or folder relative to the root, in a static
 * buffer overwritten by the next call. */
const char* shelf_fixture_path(const char* relative);

/* Write one file as the fixture writes f (a flic, cel, pic or text file)
 * at an absolute path, its pattern and palette chosen by seed.  A cel's
 * clear colour is 0, and seed 0 paints 0 in its top left 8x8 corner. */
Errcode shelf_fixture_write(const char* path, const Shelf_fixture_file* f, int seed);

/* The files the fixture writes, and how many. */
const Shelf_fixture_file* shelf_fixture_files(int* count);

#endif
