/* shelf_fixture.c - a folder tree of real flics and cels for shelf tests. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _MSC_VER
#include <direct.h>
#define rmdir _rmdir
#else
#include <unistd.h>
#endif

#include "cmap.h"
#include "errcodes.h"
#include "fli.h"
#include "flicel.h"
#include "jfile.h"
#include "jimk.h"
#include "picfile.h"
#include "rastcall.h"
#include "rcel.h"

#include "shelf_fixture.h"
#include "undo_fixture.h"

#define LONG_NAME "a flic whose name is well over forty characters long.flc"

static const Shelf_fixture_file files[] = {
	{"small.flc", 320, 200, 4, false, false},
	{"big.flc", 640, 400, 3, false, false},
	{"wide strip [1].flc", 200, 50, 5, false, false},
	{"caf\xC3\xA9_\xC3\xA9.flc", 64, 48, 3, false, false},
	{LONG_NAME, 80, 50, 2, false, false},
	{".hidden.flc", 64, 48, 2, false, false},
	{"notes.txt", 0, 0, 0, false, false},
	{"\xE6\x97\xA5\xE6\x9C\xAC.cel", 48, 32, 3, true, false},
	{"sprite.cel", 40, 30, 1, true, true},
	{"sub/inside.flc", 64, 48, 2, false, false},
	{SHELF_FIXTURE_LONG_DIR "/deep.flc", 64, 48, 2, false, false},
};

#define FILE_COUNT ((int)(sizeof(files) / sizeof(files[0])))

static char root[PATH_MAX];
static char path_buf[PATH_MAX * 2];

const char* shelf_fixture_root(void)
{
	return root;
}

const char* shelf_fixture_path(const char* relative)
{
	snprintf(path_buf, sizeof(path_buf), "%s/%s", root, relative);
	return path_buf;
}

const Shelf_fixture_file* shelf_fixture_files(int* count)
{
	*count = FILE_COUNT;
	return files;
}

/* A pattern that differs per file (seed) and per frame, with a palette of
 * its own so a thumbnail shows the file's colours. */
static void paint(Rcel* cel, int seed, int frame)
{
	int x, y, i;

	for (i = 0; i < COLORS; i++) {
		cel->cmap->ctab[i].r = (UBYTE)((i * 3 + seed * 40) & 0xFF);
		cel->cmap->ctab[i].g = (UBYTE)((i * 5 + seed * 70) & 0xFF);
		cel->cmap->ctab[i].b = (UBYTE)(255 - i);
	}
	for (y = 0; y < cel->height; y++) {
		for (x = 0; x < cel->width; x++) {
			int v = ((x + frame * 7) / 8 + (y / 8) * 3 + seed * 11) & 0xFF;

			pj_put_dot(cel, (Pixel)v, x, y);
		}
	}
}

/* Write a flic of f->frames frames; a cel gets the Animator Pro cel chunk
 * before its first frame, as save_the_cel writes it. */
static Errcode write_flic(const char* path, const Shelf_fixture_file* f, int seed)
{
	Errcode err;
	Flifile flif;
	Rcel *first = NULL, *prev = NULL, *cur = NULL, *t;
	Fli_frame* cbuf = NULL;
	int i;

	memset(&flif, 0, sizeof(flif));
	if ((err = valloc_ramcel(&first, (SHORT)f->width, (USHORT)f->height)) < Success ||
		(err = valloc_ramcel(&prev, (SHORT)f->width, (USHORT)f->height)) < Success ||
		(err = valloc_ramcel(&cur, (SHORT)f->width, (USHORT)f->height)) < Success ||
		(err = pj_fli_cel_alloc_cbuf(&cbuf, first)) < Success) {
		goto done;
	}
	if ((err = pj_fli_create((char*)path, &flif)) < Success) {
		goto done;
	}
	flif.hdr.width = (USHORT)f->width;
	flif.hdr.height = (USHORT)f->height;
	flif.hdr.speed = 71;
	if (f->is_cel) {
		Celdata cd;

		memset(&cd, 0, sizeof(cd));
		cd.id.type = FP_CELDATA;
		cd.id.size = sizeof(Celdata);
		cd.cent.x = (SHORT)(f->width / 2);
		cd.cent.y = (SHORT)(f->height / 2);
		if ((err = jwrite_chunk(flif.xf, &cd, sizeof(cd), FCID_PREFIX)) < Success) {
			goto done;
		}
	}
	paint(first, seed, 0);
	if ((err = pj_fli_add_frame1(NULL, &flif, cbuf, first)) < Success) {
		goto done;
	}
	pj_rcel_copy(first, prev);
	for (i = 1; i < f->frames; i++) {
		paint(cur, seed, i);
		if ((err = pj_fli_add_next(NULL, &flif, cbuf, prev, cur)) < Success) {
			goto done;
		}
		t = prev;
		prev = cur;
		cur = t;
	}
	err = pj_fli_add_ring(NULL, &flif, cbuf, prev, first);

done:
	pj_fli_close(&flif);
	pj_gentle_free(cbuf);
	pj_rcel_free(first);
	pj_rcel_free(prev);
	pj_rcel_free(cur);
	return err;
}

/* An Animator 1 cel: a pic with its palette. */
static Errcode write_pic(const char* path, const Shelf_fixture_file* f, int seed)
{
	Errcode err;
	Rcel* cel = NULL;

	if ((err = valloc_ramcel(&cel, (SHORT)f->width, (USHORT)f->height)) < Success) {
		return err;
	}
	paint(cel, seed, 0);
	err = save_pic((char*)path, cel, 0, true);
	pj_rcel_free(cel);
	return err;
}

static Errcode write_text(const char* path)
{
	FILE* fp = fopen(path, "wb");

	if (fp == NULL) {
		return Err_create;
	}
	fputs("Not a flic.\n", fp);
	return fclose(fp) == 0 ? Success : Err_write;
}

Errcode shelf_fixture_write(const char* path, const Shelf_fixture_file* f, int seed)
{
	if (f->frames == 0) {
		return write_text(path);
	}
	if (f->is_pic) {
		return write_pic(path, f, seed);
	}
	return write_flic(path, f, seed);
}

/* Make every folder on the way to the file at relative. */
static Errcode make_parents(const char* relative)
{
	char dir[PATH_MAX * 2];
	const char* p;

	for (p = strchr(relative, '/'); p != NULL; p = strchr(p + 1, '/')) {
		snprintf(dir, sizeof(dir), "%s/%.*s", root, (int)(p - relative), relative);
		if (!pj_folder_exists(dir) && pj_make_dir(dir) < Success) {
			return Err_create;
		}
	}
	return Success;
}

Errcode shelf_fixture_make(void)
{
	Errcode err;
	int i;

	shelf_fixture_remove();
	if (undo_fixture_dir()[0] == '\0') {
		return Err_bad_input;
	}
	snprintf(root, sizeof(root), "%s/" SHELF_FIXTURE_PARENT, undo_fixture_dir());
	if (!pj_folder_exists(root) && pj_make_dir(root) < Success) {
		root[0] = '\0';
		return Err_create;
	}
	snprintf(root, sizeof(root), "%s/" SHELF_FIXTURE_PARENT "/shelf", undo_fixture_dir());
	if (pj_make_dir(root) < Success) {
		root[0] = '\0';
		return Err_create;
	}
	for (i = 0; i < FILE_COUNT; i++) {
		const Shelf_fixture_file* f = &files[i];
		const char* path;

		if ((err = make_parents(f->name)) < Success) {
			return err;
		}
		path = shelf_fixture_path(f->name);
		err = shelf_fixture_write(path, f, i);
		if (err < Success) {
			fprintf(stderr, "shelf_fixture: cannot write %s (%d)\n", path, err);
			return err;
		}
	}
	return Success;
}

static void remove_entries(const char* dir)
{
	char** names;
	char path[PATH_MAX * 2];
	int i, n;

	if ((n = undo_fixture_dir_names(dir, &names)) < 0) {
		return;
	}
	for (i = 0; i < n; i++) {
		snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
		if (pj_folder_exists(path)) {
			remove_entries(path);
			rmdir(path);
		} else {
			remove(path);
		}
	}
	undo_fixture_free_names(names, n);
}

void shelf_fixture_remove(void)
{
	if (root[0] == '\0') {
		return;
	}
	if (pj_folder_exists(root)) {
		remove_entries(root);
		rmdir(root);
	}
	/* and the folder holding it */
	*strrchr(root, '/') = '\0';
	rmdir(root);
	root[0] = '\0';
}
