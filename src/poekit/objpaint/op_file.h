/* op_file.h - objpaint.poe: file access and path resolution.
 *
 * Paths are UTF-8 on every platform.  On Windows they are converted to UTF-16
 * and opened with the wide-character API, so non-ASCII paths work there; the
 * C library's fopen would read them in the ANSI code page.  Everything the
 * module reads from or writes to disk goes through here. */
#ifndef OP_FILE_H
#define OP_FILE_H

#include <stdbool.h>
#include <stddef.h>

#include "stdtypes.h"
#include "errcodes.h"

/* Read a whole file into a malloc'd buffer with a NUL after the last byte
 * (not counted in *size).  Err_no_file if it cannot be opened, Err_too_big
 * if it is larger than max_size, Err_read, Err_no_memory. */
Errcode op_file_read(const char* path, size_t max_size, char** data, size_t* size);

/* Read at most the first max_size bytes of a file into a malloc'd buffer with
 * a NUL after them; *whole is set when that is the entire file.  Err_no_file,
 * Err_read, Err_no_memory. */
Errcode op_file_read_head(const char* path, size_t max_size, char** data, size_t* size,
						  bool* whole);

/* Write size bytes to path, replacing it.  The bytes go to a temporary file
 * beside path (path + OP_FILE_TEMP_SUFFIX), flushed to disk, which then
 * replaces path in one rename; a failure part way, a full disk say, leaves
 * path as it was and removes the temporary file.  A file replaced keeps its
 * permission bits.  Err_no_path (no such directory), Err_access (not
 * writable), Err_no_space, Err_write, Err_create. */
Errcode op_file_write(const char* path, const void* data, size_t size);

#define OP_FILE_TEMP_SUFFIX ".objpaint-tmp"

/* Rename from to to, replacing to if it exists (atomically where the system
 * can).  to keeps its permission bits.  Err_no_file, Err_access, Err_write. */
Errcode op_file_replace(const char* from, const char* to);

/* Delete a file.  Err_no_file if there is none, Err_access. */
Errcode op_file_remove(const char* path);

/* Tests only: when set to n > 0, the n-th op_file_write from now fails part
 * way through as a full disk would.  0 (the default) never fails. */
extern int op_file_fault_write;

/* A regular file or a directory exists at path. */
bool op_file_exists(const char* path);
bool op_dir_exists(const char* path);

/* Look in directory dir for an entry whose name equals name ignoring ASCII
 * case.  On success out (of out_size bytes) holds the entry's name as it is
 * on disk.  An exact match is preferred to a case-insensitive one. */
bool op_dir_find_ci(const char* dir, const char* name, char* out, size_t out_size);

/* malloc'd copy of path with '\' turned into '/', "." components dropped and
 * "dir/.." pairs folded.  NULL if out of memory. */
char* op_path_normalize(const char* path);

/* An absolute path: "/x", "//server/x" or "C:/x" (after normalising). */
bool op_path_is_absolute(const char* path);

/* malloc'd directory part of path, without the trailing '/' ("." if there is
 * none). */
char* op_path_dir(const char* path);

/* The file-name part of path (a pointer into path). */
const char* op_path_base(const char* path);

/* The same path, after normalising, ignoring ASCII case on Windows and
 * macOS (whose file systems usually do). */
bool op_path_eq(const char* a, const char* b);

/* malloc'd path to path from directory base_dir: relative, with '/', when
 * path is under base_dir; otherwise path itself, normalised (or, when both
 * are relative, a relative path through ".."). */
char* op_path_relative(const char* base_dir, const char* path);

/* malloc'd dir + "/" + rel, normalised; rel alone when it is absolute or dir
 * is "." or empty. */
char* op_path_join(const char* dir, const char* rel);

/* Find the file a reference names, as MTLs and OBJs write them: '\' is
 * normalised, a relative reference is taken relative to base_dir, and when
 * the exact path does not exist each component is looked up ignoring case;
 * as a last resort the reference's file name alone is looked for in base_dir.
 * Returns the malloc'd, normalised path of an existing file, or NULL. */
char* op_path_resolve(const char* base_dir, const char* ref);

#endif /* OP_FILE_H */
