#ifndef PJ_DIALOG_H
#define PJ_DIALOG_H

/* Native file dialog types and DOS suffix-list translation.
 * No SDL dependency: the dialog itself lives in src/pj_sdl/pj_sdl.c. */

#include <stddef.h>

#include "stdtypes.h"

typedef enum {
	PJ_DIALOG_OPEN,
	PJ_DIALOG_SAVE,
} Pj_dialog_mode;

/* Translate a DOS suffix list (".MSK", ".SET;.FLC", ".FL?;.CEL") into an SDL
 * filter pattern ("msk", "set;flc", "fli;flc;cel"). ".*", "", NULL, or any
 * '?' wildcard other than ".FL?" yields "*". Output is lowercase with
 * duplicates removed. Returns Err_overflow if out_size is too small. */
Errcode pj_dialog_suffi_to_patterns(const char* suffi, char* out, size_t out_size);

/* Write the first concrete suffix of a DOS suffix list, lowercase and with
 * its dot (".FL?;.CEL" -> ".fli"). Returns Err_not_found if the list has no
 * concrete suffix, Err_overflow if out_size is too small. */
Errcode pj_dialog_first_suffix(const char* suffi, char* out, size_t out_size);

/* Write a display name for the filter: "MSK files", "SET/FLC files",
 * "All files" when the patterns are "*". */
Errcode pj_dialog_filter_name(const char* suffi, char* out, size_t out_size);

#endif
