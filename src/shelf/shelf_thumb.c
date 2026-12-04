/* shelf_thumb.c - the Media Shelf's thumbnail cache.  See shelf_thumb.h. */

#include <stdlib.h>
#include <string.h>

#include "browse.h"
#include "errcodes.h"
#include "jimk.h"
#include "rastcall.h"
#include "rcel.h"
#include "shelf_screen.h"
#include "shelf_thumb.h"

typedef struct thumb {
	char* path;
	int64_t mtime;
	int width, height;
	Errcode err;
	Rcel* stamp; /* NULL when err < Success */
} Thumb;

static Thumb* thumbs;
static int count, room;
static int decodes;

/* A cel's clear pixels become a checkerboard anchored at the stamp's top
 * left. */
static void checker_clear(Rcel* stamp, int check)
{
	int x, y;

	if (check < 1) {
		check = 1;
	}
	for (y = 0; y < stamp->height; y++) {
		for (x = 0; x < stamp->width; x++) {
			if (pj_get_dot(stamp, x, y) == PSTAMP_CLEAR) {
				pj_put_dot(stamp,
						   ((x / check) + (y / check)) & 1 ? SHELF_C_CHECK_LIGHT
														   : SHELF_C_CHECK_DARK,
						   x, y);
			}
		}
	}
}

const Rcel* shelf_thumb_get(const char* path, int64_t mtime, int width, int height, bool cel,
							int check, Errcode* err)
{
	Thumb* t;
	int i;

	for (i = 0; i < count; i++) {
		t = &thumbs[i];
		if (t->mtime == mtime && t->width == width && t->height == height &&
			strcmp(t->path, path) == 0) {
			if (err != NULL) {
				*err = t->err;
			}
			return t->stamp;
		}
	}
	if (count == room) {
		int more = room == 0 ? 32 : room * 2;
		Thumb* grown = realloc(thumbs, (size_t)more * sizeof(*grown));

		if (grown == NULL) {
			if (err != NULL) {
				*err = Err_no_memory;
			}
			return NULL;
		}
		thumbs = grown;
		room = more;
	}
	t = &thumbs[count];
	memset(t, 0, sizeof(*t));
	if ((t->path = malloc(strlen(path) + 1)) == NULL) {
		if (err != NULL) {
			*err = Err_no_memory;
		}
		return NULL;
	}
	strcpy(t->path, path);
	t->mtime = mtime;
	t->width = width;
	t->height = height;
	decodes++;
	if (width <= 0 || height <= 0 || width > 0xFFFF || height > 0xFFFF) {
		t->err = Err_bad_input;
	} else {
		t->err = make_postage_stamp(path, (USHORT)width, (USHORT)height, cel, &t->stamp);
	}
	if (t->err >= Success && cel) {
		checker_clear(t->stamp, check);
	}
	count++;
	if (err != NULL) {
		*err = t->err;
	}
	return t->stamp;
}

void shelf_thumb_free_all(void)
{
	int i;

	for (i = 0; i < count; i++) {
		free(thumbs[i].path);
		pj_rcel_free(thumbs[i].stamp);
	}
	free(thumbs);
	thumbs = NULL;
	count = room = 0;
	decodes = 0;
}

int shelf_thumb_decodes(void)
{
	return decodes;
}

int shelf_thumb_count(void)
{
	return count;
}

bool shelf_thumb_cached(const char* path)
{
	int i;

	for (i = 0; i < count; i++) {
		if (strcmp(thumbs[i].path, path) == 0) {
			return true;
		}
	}
	return false;
}
