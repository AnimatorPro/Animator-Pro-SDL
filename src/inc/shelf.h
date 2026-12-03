/* shelf.h - the Media Shelf model: one folder's subfolders and flic and cel
 * files with the details the shelf shows.  No drawing.
 *
 * Paths are PATH_SIZE buffers of UTF-8.  The model joins and splits paths
 * itself (shelf_path_join, shelf_path_parent, shelf_path_last) and never
 * goes through the DOS-era splitter, so any path the platform allows lists.
 */
#ifndef SHELF_H
#define SHELF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "filepath.h"
#include "jimk.h"

/* Room for one file name in UTF-8: 255 UTF-16 units of three bytes each. */
#define SHELF_NAME_SIZE 768

typedef enum shelf_kind {
	SHELF_KIND_FOLDER,
	SHELF_KIND_FLIC, /* .flc or .fli */
	SHELF_KIND_CEL,  /* .cel: an Animator Pro cel (a flic) or an Animator 1 cel (a pic) */
} Shelf_kind;

typedef struct shelf_entry {
	char name[SHELF_NAME_SIZE]; /* display name, UTF-8 */
	char path[PATH_SIZE];       /* full path */
	bool is_folder;
	Shelf_kind kind;
	int frames;      /* 0 for a folder or an unreadable file */
	int width;       /* pixels */
	int height;      /* pixels */
	int speed_ms;    /* milliseconds a frame; 0 for a still cel */
	int64_t size;    /* file size in bytes; 0 for a folder */
	int64_t mtime;   /* modification time, seconds since 1970 UTC */
	bool unreadable; /* the header could not be read; frames, width, height and speed are 0 */
} Shelf_entry;

typedef struct shelf {
	char folder[PATH_SIZE]; /* the folder listed */
	Shelf_entry* entries;   /* folders first, then files, each in name order */
	int count;
	Errcode err; /* result of the last shelf_list */
} Shelf;

/* An empty shelf. */
void shelf_init(Shelf* shelf);

/* List folder, replacing the shelf's entries.  Subfolders and .flc, .fli and
 * .cel files (any case) are listed; names starting with '.' and other files
 * are left out.  A file whose header cannot be read is listed with
 * unreadable set.  A folder that cannot be opened leaves the list empty and
 * returns (and stores in shelf->err) a negative Errcode. */
Errcode shelf_list(Shelf* shelf, const char* folder);

/* Free the entries; the shelf is empty afterwards. */
void shelf_free(Shelf* shelf);

/* Is name a browsable file name (.flc, .fli or .cel, any case)?  Sets *kind
 * when it is and kind is not NULL. */
bool shelf_is_browsable_name(const char* name, Shelf_kind* kind);

/* Read one file's details into e (name and path already set): kind, frames,
 * size, speed and unreadable.  Size and time are not touched. */
void shelf_read_header(Shelf_entry* e);

/* Paths.  Separators are '/' (and '\\' on Windows); a root is "/" (or
 * "C:\", "C:/" or "\\server\share\" on Windows).  Trailing separators other
 * than a root's are ignored on input and never written. */

/* folder + separator + name into dst.  An empty folder gives name.
 * Err_too_big (dst left "") when the result does not fit. */
Errcode shelf_path_join(char* dst, size_t dst_size, const char* folder, const char* name);

/* The folder holding path into dst.  Returns false, with the root (or "")
 * in dst, when path is a root or has no parent; a bare relative name's
 * parent is ".". */
bool shelf_path_parent(char* dst, size_t dst_size, const char* path);

/* The last component of path into dst: "b" for "/a/b/", the root itself for
 * a root.  Err_too_big (dst left "") when it does not fit. */
Errcode shelf_path_last(char* dst, size_t dst_size, const char* path);

/* Length of path's root prefix: 1 for "/x", 3 for "C:\x", 0 for a relative
 * path. */
size_t shelf_path_root_len(const char* path);

#endif
