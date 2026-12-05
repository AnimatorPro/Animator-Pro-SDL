/* shelf_list.c - the Media Shelf model: list one folder, and the path
 * joining and splitting the shelf uses instead of the DOS-era splitter.
 */

#include "shelf.h"

#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_timer.h>

#include "errcodes.h"
#include "fli.h"
#include "jfile.h"
#include "memory.h"
#include "picfile.h"

/*--------------------------------------------------------------*/
/* Paths.                                                       */
/*--------------------------------------------------------------*/

static bool is_sep(char c)
{
#ifdef _WIN32
	return c == '/' || c == '\\';
#else
	return c == '/';
#endif
}

static char sep_char(void)
{
#ifdef _WIN32
	return '\\';
#else
	return '/';
#endif
}

size_t shelf_path_root_len(const char* path)
{
	if (path == NULL || path[0] == '\0') {
		return 0;
	}
#ifdef _WIN32
	if (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
		path[1] == ':') {
		return is_sep(path[2]) ? 3 : 2;
	}
	if (is_sep(path[0]) && is_sep(path[1])) {
		/* \\server\share\ */
		size_t i = 2;
		int parts = 0;

		while (path[i] != '\0' && parts < 2) {
			if (is_sep(path[i])) {
				parts++;
			}
			i++;
		}
		return i;
	}
#endif
	return is_sep(path[0]) ? 1 : 0;
}

/* Length of path without trailing separators, never cutting into the root. */
static size_t trimmed_len(const char* path)
{
	size_t root = shelf_path_root_len(path);
	size_t len = strlen(path);

	while (len > root && is_sep(path[len - 1])) {
		len--;
	}
	return len;
}

static Errcode copy_span(char* dst, size_t dst_size, const char* src, size_t len)
{
	if (dst_size == 0) {
		return Err_too_big;
	}
	if (len >= dst_size) {
		dst[0] = '\0';
		return Err_too_big;
	}
	memmove(dst, src, len);
	dst[len] = '\0';
	return Success;
}

Errcode shelf_path_join(char* dst, size_t dst_size, const char* folder, const char* name)
{
	size_t flen, nlen, root, total;
	bool add_sep;

	if (dst == NULL || dst_size == 0) {
		return Err_too_big;
	}
	if (folder == NULL) {
		folder = "";
	}
	if (name == NULL) {
		name = "";
	}
	while (is_sep(name[0])) {
		name++;
	}
	nlen = strlen(name);
	flen = trimmed_len(folder);
	root = shelf_path_root_len(folder);
	if (flen == 0) {
		return copy_span(dst, dst_size, name, nlen);
	}
	/* A root ending in a separator needs no other; "C:" stays drive-relative. */
	add_sep = nlen > 0 && !(flen == root && (is_sep(folder[flen - 1]) || folder[flen - 1] == ':'));
	total = flen + (add_sep ? 1 : 0) + nlen;
	if (total >= dst_size) {
		dst[0] = '\0';
		return Err_too_big;
	}
	if (dst != folder) {
		memmove(dst, folder, flen);
	}
	if (add_sep) {
		dst[flen++] = sep_char();
	}
	memmove(dst + flen, name, nlen);
	dst[total] = '\0';
	return Success;
}

bool shelf_path_parent(char* dst, size_t dst_size, const char* path)
{
	size_t root, len;

	if (path == NULL) {
		path = "";
	}
	root = shelf_path_root_len(path);
	len = trimmed_len(path);
	if (len <= root) {
		copy_span(dst, dst_size, path, root);
		return false;
	}
	/* Drop the last component, then the separators before it. */
	while (len > root && !is_sep(path[len - 1])) {
		len--;
	}
	while (len > root && is_sep(path[len - 1])) {
		len--;
	}
	if (len == 0) {
		return copy_span(dst, dst_size, ".", 1) >= Success;
	}
	return copy_span(dst, dst_size, path, len) >= Success;
}

Errcode shelf_path_last(char* dst, size_t dst_size, const char* path)
{
	size_t root, len, start;

	if (path == NULL) {
		path = "";
	}
	root = shelf_path_root_len(path);
	len = trimmed_len(path);
	if (len <= root) {
		return copy_span(dst, dst_size, path, root);
	}
	start = len;
	while (start > root && !is_sep(path[start - 1])) {
		start--;
	}
	return copy_span(dst, dst_size, path + start, len - start);
}

/*--------------------------------------------------------------*/
/* Entries.                                                     */
/*--------------------------------------------------------------*/

static int ascii_lower(int c)
{
	return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static bool suffix_is(const char* name, const char* suffix)
{
	size_t nlen = strlen(name), slen = strlen(suffix), i;

	if (nlen <= slen) {
		return false;
	}
	name += nlen - slen;
	for (i = 0; i < slen; i++) {
		if (ascii_lower((unsigned char)name[i]) != suffix[i]) {
			return false;
		}
	}
	return true;
}

bool shelf_is_browsable_name(const char* name, Shelf_kind* kind)
{
	Shelf_kind k;

	if (name == NULL || name[0] == '.') {
		return false;
	}
	if (suffix_is(name, ".flc") || suffix_is(name, ".fli")) {
		k = SHELF_KIND_FLIC;
	} else if (suffix_is(name, ".cel")) {
		k = SHELF_KIND_CEL;
	} else {
		return false;
	}
	if (kind != NULL) {
		*kind = k;
	}
	return true;
}

static bool read_pic_header(Shelf_entry* e)
{
	XFILE* xf = NULL;
	Pic_header pic;
	bool ok = false;

	if (xffopen(e->path, &xf, XREADONLY) < Success || xf == NULL) {
		return false;
	}
	if (pj_read_pichead(xf, &pic) >= Success && pic.width > 0 && pic.height > 0) {
		e->frames = 1;
		e->width = pic.width;
		e->height = pic.height;
		e->speed_ms = 0;
		ok = true;
	}
	xffclose(&xf);
	return ok;
}

void shelf_read_header(Shelf_entry* e)
{
	Flifile flif;

	e->frames = e->width = e->height = e->speed_ms = 0;
	e->unreadable = false;
	if (e->is_folder) {
		e->kind = SHELF_KIND_FOLDER;
		return;
	}
	shelf_is_browsable_name(e->name, &e->kind);

	memset(&flif, 0, sizeof(flif));
	if (pj_fli_open(e->path, &flif, XREADONLY) >= Success) {
		e->frames = flif.hdr.frame_count;
		e->width = flif.hdr.width;
		e->height = flif.hdr.height;
		e->speed_ms = (int)flif.hdr.speed;
		pj_fli_close(&flif);
		return;
	}
	if (e->kind == SHELF_KIND_CEL && read_pic_header(e)) {
		return;
	}
	e->unreadable = true;
}

/*--------------------------------------------------------------*/
/* Listing.                                                     */
/*--------------------------------------------------------------*/

typedef struct list_state {
	Shelf* shelf;
	int capacity;
	Errcode err;
} List_state;

static Errcode add_entry(List_state* st, const Shelf_entry* e)
{
	Shelf* shelf = st->shelf;

	if (shelf->count == st->capacity) {
		int cap = st->capacity ? st->capacity * 2 : 32;
		Shelf_entry* grown = pj_malloc(sizeof(Shelf_entry) * (size_t)cap);

		if (grown == NULL) {
			return Err_no_memory;
		}
		if (shelf->count > 0) {
			memcpy(grown, shelf->entries, sizeof(Shelf_entry) * (size_t)shelf->count);
		}
		pj_free(shelf->entries);
		shelf->entries = grown;
		st->capacity = cap;
	}
	shelf->entries[shelf->count++] = *e;
	return Success;
}

static SDL_EnumerationResult SDLCALL list_one(void* userdata, const char* dirname,
											  const char* fname)
{
	List_state* st = userdata;
	Shelf_entry* e;
	SDL_PathInfo info;
	Shelf_kind kind = SHELF_KIND_FOLDER;
	Errcode err;

	(void)dirname;
	if (fname[0] == '.' || fname[0] == '\0') {
		return SDL_ENUM_CONTINUE; /* hidden, and "." and ".." */
	}
	e = pj_zalloc(sizeof(*e));
	if (e == NULL) {
		st->err = Err_no_memory;
		return SDL_ENUM_FAILURE;
	}
	if (copy_span(e->name, sizeof(e->name), fname, strlen(fname)) < Success ||
		shelf_path_join(e->path, sizeof(e->path), st->shelf->folder, fname) < Success) {
		goto skip; /* longer than the platform's paths: cannot be opened anyway */
	}
	if (!SDL_GetPathInfo(e->path, &info)) {
		goto skip;
	}
	if (info.type == SDL_PATHTYPE_DIRECTORY) {
		e->is_folder = true;
		e->kind = SHELF_KIND_FOLDER;
	} else if (info.type == SDL_PATHTYPE_FILE && shelf_is_browsable_name(fname, &kind)) {
		e->kind = kind;
		e->size = (int64_t)info.size;
	} else {
		goto skip;
	}
	e->mtime = (int64_t)SDL_NS_TO_SECONDS(info.modify_time);
	shelf_read_header(e);

	err = add_entry(st, e);
	pj_free(e);
	if (err < Success) {
		st->err = err;
		return SDL_ENUM_FAILURE;
	}
	return SDL_ENUM_CONTINUE;

skip:
	pj_free(e);
	return SDL_ENUM_CONTINUE;
}

void shelf_init(Shelf* shelf)
{
	memset(shelf, 0, sizeof(*shelf));
}

void shelf_free(Shelf* shelf)
{
	pj_free(shelf->entries);
	shelf->entries = NULL;
	shelf->count = 0;
}

Errcode shelf_list(Shelf* shelf, const char* folder)
{
	List_state st;
	SDL_PathInfo info;
	size_t len;

	shelf_free(shelf);
	shelf->folder[0] = '\0';
	shelf->err = Success;

	if (folder == NULL || folder[0] == '\0') {
		return shelf->err = Err_no_path;
	}
	len = trimmed_len(folder);
	if (copy_span(shelf->folder, sizeof(shelf->folder), folder, len) < Success) {
		return shelf->err = Err_too_big;
	}
	if (!SDL_GetPathInfo(shelf->folder, &info) || info.type != SDL_PATHTYPE_DIRECTORY) {
		return shelf->err = Err_no_path;
	}

	memset(&st, 0, sizeof(st));
	st.shelf = shelf;
	st.err = Success;
	if (!SDL_EnumerateDirectory(shelf->folder, list_one, &st)) {
		if (st.err >= Success) {
			st.err = Err_access;
		}
	}
	if (st.err < Success) {
		shelf_free(shelf);
		return shelf->err = st.err;
	}
	if (shelf->count > 1) {
		shelf_sort(shelf->entries, shelf->count, SHELF_SORT_NAME);
	}
	return Success;
}

Errcode shelf_list_files(Shelf* shelf, const char* const* paths, int n)
{
	List_state st;
	Shelf_entry* e;
	SDL_PathInfo info;
	Shelf_kind kind;
	int i;

	shelf_free(shelf);
	shelf->folder[0] = '\0';
	shelf->err = Success;
	if (n <= 0) {
		return Success;
	}
	if ((e = pj_zalloc(sizeof(*e))) == NULL) {
		return shelf->err = Err_no_memory;
	}
	memset(&st, 0, sizeof(st));
	st.shelf = shelf;
	st.err = Success;
	for (i = 0; i < n && st.err >= Success; i++) {
		memset(e, 0, sizeof(*e));
		if (paths[i] == NULL ||
			copy_span(e->path, sizeof(e->path), paths[i], strlen(paths[i])) < Success ||
			shelf_path_last(e->name, sizeof(e->name), e->path) < Success ||
			!shelf_is_browsable_name(e->name, &kind) || !SDL_GetPathInfo(e->path, &info) ||
			info.type != SDL_PATHTYPE_FILE) {
			continue; /* gone, or not a flic or cel */
		}
		e->kind = kind;
		e->size = (int64_t)info.size;
		e->mtime = (int64_t)SDL_NS_TO_SECONDS(info.modify_time);
		shelf_read_header(e);
		st.err = add_entry(&st, e);
	}
	pj_free(e);
	if (st.err < Success) {
		shelf_free(shelf);
		return shelf->err = st.err;
	}
	return Success;
}
