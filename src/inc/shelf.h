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

/* List the files at paths, in that order, as one virtual folder (folder
 * ""): each entry named after its own file.  Paths that are missing, are
 * not files, or are not flics or cels are left out. */
Errcode shelf_list_files(Shelf* shelf, const char* const* paths, int n);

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

/*--------------------------------------------------------------*/
/* Rules the screen uses to order, filter and label entries.    */
/*--------------------------------------------------------------*/

typedef enum shelf_sort {
	SHELF_SORT_NAME,   /* natural order, case-insensitive */
	SHELF_SORT_DATE,   /* newest first */
	SHELF_SORT_SIZE,   /* largest file first */
	SHELF_SORT_FRAMES, /* most frames first */
} Shelf_sort;

/* Compare two names case-insensitively (ASCII letters), with runs of digits
 * compared by value so "walk2" comes before "walk10".  Names equal under
 * that order fall back to a byte compare, so the order is total. */
int shelf_name_cmp(const char* a, const char* b);

/* Sort entries: folders always first, then by key; ties fall back to the
 * name order. */
void shelf_sort(Shelf_entry* entries, int count, Shelf_sort key);

/* Does name contain find, ignoring the case of ASCII letters?  An empty or
 * NULL find matches every name. */
bool shelf_filter_match(const char* name, const char* find);

/* The indexes of the entries whose name matches find, in order, into
 * matches (room for count).  Returns how many matched. */
int shelf_filter(const Shelf_entry* entries, int count, const char* find, int* matches);

/* "n OF m" into dst, as FIND shows it. */
void shelf_filter_status(char* dst, size_t dst_size, int matched, int total);

/* Room for a tile label: 9 characters of up to 4 UTF-8 bytes each. */
#define SHELF_LABEL_CHARS 9
#define SHELF_LABEL_SIZE (SHELF_LABEL_CHARS * 4 + 1)

/* The label under a tile into dst (SHELF_LABEL_SIZE bytes): a file's name
 * without its suffix, a folder's name with a trailing '/'.  Longer than 9
 * characters, it is the first 7 characters then "..".  Characters are
 * UTF-8 characters, never split.  No case change. */
void shelf_tile_label(char dst[SHELF_LABEL_SIZE], const char* name, bool is_folder);

/* One line of the PLACES path list. */
typedef struct shelf_path_line {
	int depth;                       /* indent, in spaces */
	char label[SHELF_NAME_SIZE + 2]; /* "~/", the root, or "NAME/" */
	char path[PATH_SIZE];            /* the folder the line opens */
} Shelf_path_line;

/* The PLACES path lines for folder: one line per folder from the top, the
 * folder itself last.  The top is "~/" when folder is home or inside it
 * (home may be NULL or ""), otherwise the root.  Each line is one level
 * deeper than the one above.  *lines is allocated (free with
 * shelf_path_lines_free) and the count returned; a negative Errcode on
 * failure, with *lines NULL. */
int shelf_path_lines(const char* folder, const char* home, Shelf_path_line** lines);

void shelf_path_lines_free(Shelf_path_line* lines);

/* A path line as drawn: depth spaces then the label.  Err_too_big (dst
 * left "") when it does not fit. */
Errcode shelf_path_line_text(char* dst, size_t dst_size, const Shelf_path_line* line);

/*--------------------------------------------------------------*/
/* MORE: Reveal and Rename.                                     */
/*--------------------------------------------------------------*/

/* The file:// URL of folder into dst: every byte other than a letter, a
 * digit, '-', '.', '_', '~' and '/' percent-encoded (UTF-8 bytes too).  On
 * Windows '\\' becomes '/', a drive keeps its ':' ("file:///C:/x") and a
 * UNC path names its server ("file://server/share").  Err_too_big (dst
 * left "") when it does not fit. */
Errcode shelf_folder_url(char* dst, size_t dst_size, const char* folder);

/* The new name RENAME gives a file called old_name when typed is typed:
 * typed itself, or typed with old_name's suffix added when typed is not a
 * flic or cel name (shelf_is_browsable_name).  Err_bad_input for a name
 * that is empty or all spaces, Err_file_name_err for one holding '/' or
 * '\\' (or ':' on Windows), Err_too_big when it does not fit; dst is ""
 * then. */
Errcode shelf_rename_name(char* dst, size_t dst_size, const char* old_name, const char* typed);

#endif
