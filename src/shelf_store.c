/* shelf_store.c - the Media Shelf's recents, pins and user folders.
 * See shelf_store.h for the file format.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "aaconfig.h"
#include "errcodes.h"
#include "jfile.h"
#include "pj_sdl.h"
#include "shelf_store.h"
#include "tfile.h"
#include "xfile.h"

#define RECENT_PREFIX "recent "
#define PIN_PREFIX "pin "
#define SORT_PREFIX "sort "

static const char* const store_sort_names[] = {"name", "date", "size", "frames"};

/* Bigger than any well-formed store: every entry at its longest. */
#define STORE_MAX_BYTES ((long)(SHELF_RECENT_MAX + SHELF_PIN_MAX) * (PATH_SIZE + 8) + 1024)

void shelf_store_clear(Shelf_store* st)
{
	st->recent_count = 0;
	st->pin_count = 0;
	st->sort = SHELF_SORT_NAME;
}

const char* shelf_store_path(void)
{
	static char path[PATH_SIZE];

	snprintf(path, sizeof(path), "%s%s%s", pj_sdl_preferences_path(), DIR_DELIM_STR,
			 SHELF_STORE_FILE);
	return path;
}

static bool usable_path(const char* path)
{
	return path != NULL && path[0] != '\0' && strlen(path) < PATH_SIZE;
}

/*--------------------------------------------------------------*/
/* Reading and writing.                                         */
/*--------------------------------------------------------------*/

/* True if the n bytes at s are UTF-8 with no NUL or other control
 * characters except tab, CR and LF. */
static bool is_text(const unsigned char* s, long n)
{
	long i = 0;

	while (i < n) {
		unsigned char c = s[i];
		int more;

		if (c < 0x80) {
			if (c < 0x20 && c != '\t' && c != '\r' && c != '\n') {
				return false;
			}
			i++;
			continue;
		}
		if (c >= 0xc2 && c <= 0xdf) {
			more = 1;
		} else if (c >= 0xe0 && c <= 0xef) {
			more = 2;
		} else if (c >= 0xf0 && c <= 0xf4) {
			more = 3;
		} else {
			return false;
		}
		if (i + more >= n) {
			return false;
		}
		for (i++; more > 0; more--, i++) {
			if ((s[i] & 0xc0) != 0x80) {
				return false;
			}
		}
	}
	return true;
}

/* Parse the text in buf (NUL-terminated, may be edited) into st.  Returns
 * false if a line is damaged. */
static bool parse(Shelf_store* st, char* buf)
{
	char* line = buf;

	while (line != NULL && *line != '\0') {
		char* next = strchr(line, '\n');
		size_t len;

		if (next != NULL) {
			*next++ = '\0';
		}
		len = strlen(line);
		if (len > 0 && line[len - 1] == '\r') {
			line[--len] = '\0';
		}
		if (strncmp(line, RECENT_PREFIX, strlen(RECENT_PREFIX)) == 0) {
			const char* path = line + strlen(RECENT_PREFIX);

			if (!usable_path(path)) {
				return false;
			}
			if (st->recent_count < SHELF_RECENT_MAX) {
				int i;

				for (i = 0; i < st->recent_count; i++) {
					if (strcmp(st->recent[i], path) == 0) {
						break;
					}
				}
				if (i == st->recent_count) {
					strcpy(st->recent[st->recent_count++], path);
				}
			}
		} else if (strncmp(line, PIN_PREFIX, strlen(PIN_PREFIX)) == 0) {
			const char* path = line + strlen(PIN_PREFIX);

			if (!usable_path(path)) {
				return false;
			}
			if (!shelf_store_is_pinned(st, path) && st->pin_count < SHELF_PIN_MAX) {
				strcpy(st->pin[st->pin_count++], path);
			}
		} else if (strncmp(line, SORT_PREFIX, strlen(SORT_PREFIX)) == 0) {
			size_t k;

			/* an unknown key is left as name */
			for (k = 0; k < sizeof(store_sort_names) / sizeof(store_sort_names[0]); k++) {
				if (strcmp(line + strlen(SORT_PREFIX), store_sort_names[k]) == 0) {
					st->sort = (Shelf_sort)k;
				}
			}
		}
		/* Blank lines and lines of other kinds are skipped. */
		line = next;
	}
	return true;
}

Errcode shelf_store_load(Shelf_store* st, const char* file)
{
	XFILE* xf;
	Errcode err;
	char* buf;
	long n;

	shelf_store_clear(st);
	if (file == NULL) {
		file = shelf_store_path();
	}
	if (xffopen_utf8(file, &xf, XREADONLY) < Success) {
		return Success; /* no file yet */
	}
	if ((buf = malloc(STORE_MAX_BYTES + 1)) == NULL) {
		xffclose(&xf);
		return Err_no_memory;
	}
	n = (long)xfread(buf, 1, STORE_MAX_BYTES + 1, xf);
	err = xferror(xf) ? Err_read : Success;
	xffclose(&xf);
	if (err == Success && n <= STORE_MAX_BYTES && is_text((unsigned char*)buf, n)) {
		buf[n] = '\0';
		if (!parse(st, buf)) {
			shelf_store_clear(st);
		}
	}
	free(buf);
	return err;
}

static Errcode write_lines(XFILE* xf, const char* prefix, const char (*paths)[PATH_SIZE], int count)
{
	int i;

	for (i = 0; i < count; i++) {
		if (xfputs(prefix, xf) < 0 || xfputs(paths[i], xf) < 0 || xfputc('\n', xf) == EOF) {
			return Err_write;
		}
	}
	return Success;
}

Errcode shelf_store_save(const Shelf_store* st, const char* file)
{
	char tmp[PATH_SIZE + 8];
	XFILE* xf;
	Errcode err;

	if (file == NULL) {
		file = shelf_store_path();
	}
	if (snprintf(tmp, sizeof(tmp), "%s.tmp", file) >= (int)sizeof(tmp)) {
		return Err_overflow;
	}
	if ((err = xffopen_utf8(tmp, &xf, XWRITEONLY)) < Success) {
		return err;
	}
	err = write_lines(xf, RECENT_PREFIX, st->recent, st->recent_count);
	if (err >= Success) {
		err = write_lines(xf, PIN_PREFIX, st->pin, st->pin_count);
	}
	if (err >= Success && st->sort > SHELF_SORT_NAME && st->sort <= SHELF_SORT_FRAMES &&
		(xfputs(SORT_PREFIX, xf) < 0 || xfputs(store_sort_names[st->sort], xf) < 0 ||
		 xfputc('\n', xf) == EOF)) {
		err = Err_write;
	}
	if (err >= Success && xfflush(xf) != 0) {
		err = Err_write;
	}
	if (xffclose(&xf) < Success && err >= Success) {
		err = Err_write;
	}
	if (err >= Success) {
		err = pj_rename_replace(tmp, file);
	}
	if (err < Success) {
		pj_delete(tmp);
	}
	return err;
}

/*--------------------------------------------------------------*/
/* Recents.                                                     */
/*--------------------------------------------------------------*/

void shelf_store_add_recent(Shelf_store* st, const char* path)
{
	int i;
	int last;

	if (!usable_path(path)) {
		return;
	}
	/* The slot to shift down into: the path's own if it is there, else the
	 * end (or the oldest, when full). */
	for (last = 0; last < st->recent_count; last++) {
		if (strcmp(st->recent[last], path) == 0) {
			break;
		}
	}
	if (last == st->recent_count) {
		if (st->recent_count < SHELF_RECENT_MAX) {
			st->recent_count++;
		} else {
			last = SHELF_RECENT_MAX - 1;
		}
	}
	for (i = last; i > 0; i--) {
		strcpy(st->recent[i], st->recent[i - 1]);
	}
	strcpy(st->recent[0], path);
}

bool shelf_store_remove_recent(Shelf_store* st, const char* path)
{
	int i;

	for (i = 0; i < st->recent_count; i++) {
		if (strcmp(st->recent[i], path) == 0) {
			for (; i < st->recent_count - 1; i++) {
				strcpy(st->recent[i], st->recent[i + 1]);
			}
			st->recent_count--;
			return true;
		}
	}
	return false;
}

static bool file_exists(const char* path)
{
	XFILE* xf;

	if (xffopen_utf8(path, &xf, XREADONLY) < Success) {
		return false;
	}
	xffclose(&xf);
	return true;
}

int shelf_store_recent_list(const Shelf_store* st, const char** out, int max)
{
	int i;
	int n = 0;

	for (i = 0; i < st->recent_count && n < max; i++) {
		if (file_exists(st->recent[i])) {
			out[n++] = st->recent[i];
		}
	}
	return n;
}

Errcode shelf_store_record_recent(const char* path)
{
	Shelf_store* st;
	Errcode err;

	if ((st = malloc(sizeof(*st))) == NULL) {
		return Err_no_memory;
	}
	if ((err = shelf_store_load(st, NULL)) >= Success) {
		shelf_store_add_recent(st, path);
		err = shelf_store_save(st, NULL);
	}
	free(st);
	return err;
}

bool shelf_store_rename_path(Shelf_store* st, const char* old_path, const char* new_path)
{
	bool changed = false;
	int i;

	if (!usable_path(old_path) || !usable_path(new_path) || strcmp(old_path, new_path) == 0) {
		return false;
	}
	for (i = 0; i < st->recent_count; i++) {
		if (strcmp(st->recent[i], old_path) == 0) {
			shelf_store_remove_recent(st, new_path);
			changed = true;
			break;
		}
	}
	for (i = 0; changed && i < st->recent_count; i++) {
		if (strcmp(st->recent[i], old_path) == 0) {
			strcpy(st->recent[i], new_path);
			break;
		}
	}
	for (i = 0; i < st->pin_count; i++) {
		if (strcmp(st->pin[i], old_path) == 0) {
			if (shelf_store_is_pinned(st, new_path)) {
				shelf_store_remove_pin(st, old_path);
			} else {
				strcpy(st->pin[i], new_path);
			}
			changed = true;
			break;
		}
	}
	return changed;
}

/* Load the store, apply change to it and save it when change says so. */
static Errcode update_store(bool (*change)(Shelf_store* st, const char* a, const char* b),
							const char* a, const char* b)
{
	Shelf_store* st;
	Errcode err;

	if ((st = malloc(sizeof(*st))) == NULL) {
		return Err_no_memory;
	}
	if ((err = shelf_store_load(st, NULL)) >= Success && change(st, a, b)) {
		err = shelf_store_save(st, NULL);
	}
	free(st);
	return err;
}

static bool remove_recent_change(Shelf_store* st, const char* path, const char* unused)
{
	(void)unused;
	return shelf_store_remove_recent(st, path);
}

Errcode shelf_store_note_rename(const char* old_path, const char* new_path)
{
	return update_store(shelf_store_rename_path, old_path, new_path);
}

Errcode shelf_store_note_delete(const char* path)
{
	return update_store(remove_recent_change, path, NULL);
}

static bool is_separator(char c);

static bool is_absolute(const char* path)
{
	return is_separator(path[0]) ||
		   (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
			path[1] == ':');
}

static bool same_path_char(char a, char b)
{
	if (is_separator(a) && is_separator(b)) {
		return true;
	}
#ifdef _WIN32
	return SDL_tolower((unsigned char)a) == SDL_tolower((unsigned char)b);
#else
	return a == b;
#endif
}

/* True if path is dir or lies under it.  dir ends at its first ';' (the
 * temp path was once a list) and may end in a separator. */
static bool is_under(const char* path, const char* dir)
{
	size_t len = strcspn(dir, ";");
	size_t i;

	while (len > 1 && is_separator(dir[len - 1])) {
		len--;
	}
	if (len == 0) {
		return false;
	}
	for (i = 0; i < len; i++) {
		if (!same_path_char(path[i], dir[i])) {
			return false;
		}
	}
	return path[i] == '\0' || is_separator(path[i]) || is_separator(dir[i - 1]);
}

bool shelf_store_is_temp_file(const char* path)
{
	return path != NULL && (is_tdrive(path) || is_under(path, vconfg.temp_path));
}

Errcode shelf_store_note_file(const char* path)
{
	char full[PATH_SIZE];

	if (!usable_path(path) || shelf_store_is_temp_file(path)) {
		return Success;
	}
	if (is_absolute(path)) {
		strcpy(full, path);
	} else {
		char* cwd = SDL_GetCurrentDirectory(); /* ends in a separator */
		int n;

		if (cwd == NULL) {
			return Err_no_path;
		}
		n = snprintf(full, sizeof(full), "%s%s", cwd,
					 (path[0] == '.' && is_separator(path[1])) ? path + 2 : path);
		SDL_free(cwd);
		if (n < 0 || n >= (int)sizeof(full)) {
			return Err_too_big;
		}
		if (shelf_store_is_temp_file(full)) {
			return Success;
		}
	}
	return shelf_store_record_recent(full);
}

/*--------------------------------------------------------------*/
/* Pins.                                                        */
/*--------------------------------------------------------------*/

bool shelf_store_is_pinned(const Shelf_store* st, const char* path)
{
	int i;

	for (i = 0; i < st->pin_count; i++) {
		if (strcmp(st->pin[i], path) == 0) {
			return true;
		}
	}
	return false;
}

bool shelf_store_add_pin(Shelf_store* st, const char* path)
{
	if (!usable_path(path) || st->pin_count >= SHELF_PIN_MAX || shelf_store_is_pinned(st, path)) {
		return false;
	}
	strcpy(st->pin[st->pin_count++], path);
	return true;
}

bool shelf_store_remove_pin(Shelf_store* st, const char* path)
{
	int i;

	for (i = 0; i < st->pin_count; i++) {
		if (strcmp(st->pin[i], path) == 0) {
			for (; i < st->pin_count - 1; i++) {
				strcpy(st->pin[i], st->pin[i + 1]);
			}
			st->pin_count--;
			return true;
		}
	}
	return false;
}

/*--------------------------------------------------------------*/
/* User folders.                                                */
/*--------------------------------------------------------------*/

static const char* sdl_user_folder(Shelf_user_folder_kind kind)
{
	switch (kind) {
		case SHELF_FOLDER_HOME:
			return SDL_GetUserFolder(SDL_FOLDER_HOME);
		case SHELF_FOLDER_DESKTOP:
			return SDL_GetUserFolder(SDL_FOLDER_DESKTOP);
		case SHELF_FOLDER_DOCUMENTS:
			return SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS);
		default:
			return NULL;
	}
}

static Shelf_user_folder_fn user_folder_fn = sdl_user_folder;

void shelf_set_user_folder_fn(Shelf_user_folder_fn fn)
{
	user_folder_fn = fn != NULL ? fn : sdl_user_folder;
}

static bool is_separator(char c)
{
	return c == '/' || c == '\\';
}

/* Drop trailing separators, keeping a root ("/", "C:\"). */
static void trim_separators(char* path)
{
	size_t len = strlen(path);

	while (len > 1 && is_separator(path[len - 1]) && !(len == 3 && path[1] == ':')) {
		path[--len] = '\0';
	}
}

int shelf_user_folders(Shelf_user_folder* out)
{
	static const char* labels[SHELF_FOLDER_COUNT] = {"Home", "Desktop", "Documents"};
	int kind;
	int n = 0;

	for (kind = 0; kind < SHELF_FOLDER_COUNT; kind++) {
		const char* path = user_folder_fn((Shelf_user_folder_kind)kind);
		Shelf_user_folder* f = &out[n];

		if (!usable_path(path)) {
			continue;
		}
		strcpy(f->path, path);
		trim_separators(f->path);
		if (!pj_folder_exists(f->path)) {
			continue;
		}
		f->kind = (Shelf_user_folder_kind)kind;
		f->label = labels[kind];
		n++;
	}
	return n;
}
