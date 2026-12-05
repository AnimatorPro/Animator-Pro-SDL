/* shelf_thumb.h - the Media Shelf's thumbnails: postage stamps of flics and
 * cels (make_postage_stamp), made when a tile first shows and kept in
 * memory by path, modification time and size until shelf_thumb_free_all.
 *
 * Stamp pixels index the 6x6x6 cube the shelf loads into UI table entries
 * 0-215, so they are drawn as PJ_CLASS_UI pixels; a cel's clear pixels are
 * a dark checkerboard (SHELF_C_CHECK_DARK and SHELF_C_CHECK_LIGHT).
 */
#ifndef SHELF_THUMB_H
#define SHELF_THUMB_H

#include <stdbool.h>
#include <stdint.h>

#include "jimk.h"

/* The stamp of the file at path, last modified at mtime, fitting width x
 * height screen pixels at the file's own aspect ratio; cel for a cel, whose
 * clear pixels become a checkerboard of check x check squares.  Made on the
 * first call for that path, time and size, from the cache after.  NULL, with
 * the reason in *err (may be NULL), when the file cannot be read; that is
 * remembered too. */
const Rcel* shelf_thumb_get(const char* path, int64_t mtime, int width, int height, bool cel,
							int check, Errcode* err);

/* Free every stamp. */
void shelf_thumb_free_all(void);

/* Files read to make stamps since the last shelf_thumb_free_all. */
int shelf_thumb_decodes(void);

/* Stamps (and unreadable files) held. */
int shelf_thumb_count(void);

/* Is anything held for path? */
bool shelf_thumb_cached(const char* path);

#endif
