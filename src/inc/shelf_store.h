/* shelf_store.h - the Media Shelf's recent files, pinned folders and the
 * user folders PLACES lists.
 *
 * Recents and pins live in one UTF-8 text file in the preferences directory
 * (SHELF_STORE_FILE), one entry per line:
 *
 *   recent <path>      newest first, at most SHELF_RECENT_MAX
 *   pin <path>         in the order they were added
 *   sort <key>         the shelf's SORT choice: name, date, size or frames;
 *                      written only when it is not name
 *
 * Lines of any other kind are ignored.  A missing file, or one that is not
 * text (NUL bytes, bad UTF-8, a line longer than a path), reads as empty.
 * Saving writes a temporary file beside it and renames it over the old one.
 *
 * No drawing here and no fnsplit family: paths are handled whole.
 */
#ifndef SHELF_STORE_H
#define SHELF_STORE_H

#include <stdbool.h>

#include "jimk.h"
#include "filepath.h"
#include "shelf.h"

#define SHELF_STORE_FILE "media_shelf.txt"
#define SHELF_RECENT_MAX 20
#define SHELF_PIN_MAX 32

typedef struct shelf_store {
	int recent_count;
	int pin_count;
	char recent[SHELF_RECENT_MAX][PATH_SIZE]; /* [0] is the newest */
	char pin[SHELF_PIN_MAX][PATH_SIZE];       /* in the order added */
	Shelf_sort sort;                          /* SORT's choice */
} Shelf_store;

/* Empty the store: no recents or pins, sorting by name. */
void shelf_store_clear(Shelf_store* st);

/* Full path of the store file in the preferences directory, in a static
 * buffer. */
const char* shelf_store_path(void);

/* Read the store from file (shelf_store_path() if NULL).  A missing or
 * damaged file leaves the store empty and still returns Success; other read
 * errors return a negative Errcode with the store empty. */
Errcode shelf_store_load(Shelf_store* st, const char* file);

/* Write the store to file (shelf_store_path() if NULL) through a temporary
 * file and a rename.  Returns Success or a negative Errcode; on failure the
 * old file is left as it was. */
Errcode shelf_store_save(const Shelf_store* st, const char* file);

/* Put path at the top of the recents, moving it there if it is already in
 * the list and dropping the oldest past SHELF_RECENT_MAX.  Empty or
 * over-long paths are ignored. */
void shelf_store_add_recent(Shelf_store* st, const char* path);

/* Take path out of the recents.  Returns true if it was there. */
bool shelf_store_remove_recent(Shelf_store* st, const char* path);

/* The recents whose files still exist, newest first: up to max pointers
 * into st go in out.  Returns how many. */
int shelf_store_recent_list(const Shelf_store* st, const char** out, int max);

/* Pin a folder at the end of the pins.  Returns false if it is already
 * pinned, the list is full, or the path is empty or too long. */
bool shelf_store_add_pin(Shelf_store* st, const char* path);

/* Unpin a folder, keeping the others in order.  Returns true if it was
 * pinned. */
bool shelf_store_remove_pin(Shelf_store* st, const char* path);

bool shelf_store_is_pinned(const Shelf_store* st, const char* path);

/* Load the store file, add path to its recents and save it again: the one
 * call a successful load or save makes. */
Errcode shelf_store_record_recent(const char* path);

/* The file at old_path is now at new_path: a recent or a pin naming it
 * names new_path instead, keeping its place (a recent of new_path already
 * there is dropped).  Returns true if anything changed. */
bool shelf_store_rename_path(Shelf_store* st, const char* old_path, const char* new_path);

/* Load the store file, apply shelf_store_rename_path and save it if that
 * changed anything: what RENAME on the shelf calls. */
Errcode shelf_store_note_rename(const char* old_path, const char* new_path);

/* Load the store file, take path out of the recents and save it if it was
 * there: what DELETE on the shelf calls. */
Errcode shelf_store_note_delete(const char* path);

/* True for the files Animator writes for itself: temp-drive names ("=:",
 * "<:") and anything inside the working temp path, which also holds the
 * undo files. */
bool shelf_store_is_temp_file(const char* path);

/* What the flic and cel loads and saves call when they succeed: path made
 * absolute, temp files skipped, then shelf_store_record_recent.  A store
 * that cannot be written is not the load's or save's failure, so errors go
 * no further than the return value. */
Errcode shelf_store_note_file(const char* path);

/*--------------------------------------------------------------*/
/* User folders for PLACES.                                     */
/*--------------------------------------------------------------*/

typedef enum shelf_user_folder_kind {
	SHELF_FOLDER_HOME,
	SHELF_FOLDER_DESKTOP,
	SHELF_FOLDER_DOCUMENTS,
	SHELF_FOLDER_COUNT
} Shelf_user_folder_kind;

typedef struct shelf_user_folder {
	Shelf_user_folder_kind kind;
	const char* label;    /* "Home", "Desktop", "Documents" */
	char path[PATH_SIZE]; /* no trailing separator except for a root */
} Shelf_user_folder;

/* Home, Desktop and Documents, in that order, from SDL_GetUserFolder.  A
 * folder SDL cannot supply, or that does not exist, is left out.  Returns how
 * many went in out (at most SHELF_FOLDER_COUNT). */
int shelf_user_folders(Shelf_user_folder* out);

/* Replace the SDL_GetUserFolder lookup (tests); NULL restores it.  The
 * function returns the folder's path or NULL. */
typedef const char* (*Shelf_user_folder_fn)(Shelf_user_folder_kind kind);
void shelf_set_user_folder_fn(Shelf_user_folder_fn fn);

#endif
