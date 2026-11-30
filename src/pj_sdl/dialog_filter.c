/* dialog_filter.c - translate DOS suffix lists into native dialog filters.
 *
 * Kept free of SDL so unit tests can link it directly. */

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "errcodes.h"
#include "pj_dialog.h"

#define MAX_EXT_LEN 31
#define MAX_EXTS 32

typedef struct {
	char ext[MAX_EXTS][MAX_EXT_LEN + 1]; /* lowercase, no dot */
	int count;
	bool all; /* some entry means "any file" */
} Ext_list;

static bool ext_list_has(const Ext_list* list, const char* ext)
{
	for (int i = 0; i < list->count; i++) {
		if (strcmp(list->ext[i], ext) == 0) {
			return true;
		}
	}
	return false;
}

static Errcode ext_list_add(Ext_list* list, const char* ext)
{
	if (ext_list_has(list, ext)) {
		return Success;
	}
	if (list->count >= MAX_EXTS) {
		return Err_overflow;
	}
	strcpy(list->ext[list->count++], ext);
	return Success;
}

/* Split suffi on ';' and expand each entry. Entries keep their order;
 * ".FL?" becomes "fli" then "flc". */
static Errcode parse_suffi(const char* suffi, Ext_list* list)
{
	memset(list, 0, sizeof(*list));
	if (suffi == NULL) {
		list->all = true;
		return Success;
	}

	const char* p = suffi;
	while (*p) {
		char tok[MAX_EXT_LEN + 1];
		size_t len = 0;

		while (*p == ';' || isspace((unsigned char)*p)) {
			p++;
		}
		/* "*.ext" and ".ext" both name the extension "ext" */
		if (*p == '*' && p[1] == '.') {
			p++;
		}
		if (*p == '.') {
			p++;
		}
		while (*p && *p != ';' && !isspace((unsigned char)*p)) {
			if (len >= MAX_EXT_LEN) {
				return Err_overflow;
			}
			tok[len++] = (char)tolower((unsigned char)*p);
			p++;
		}
		tok[len] = '\0';

		if (len == 0) {
			continue;
		}
		if (strcmp(tok, "fl?") == 0) {
			Errcode err = ext_list_add(list, "fli");
			if (err >= Success) {
				err = ext_list_add(list, "flc");
			}
			if (err < Success) {
				return err;
			}
		} else if (strpbrk(tok, "*?") != NULL) {
			list->all = true;
		} else {
			Errcode err = ext_list_add(list, tok);
			if (err < Success) {
				return err;
			}
		}
	}
	if (list->count == 0) {
		list->all = true;
	}
	return Success;
}

Errcode pj_dialog_suffi_to_patterns(const char* suffi, char* out, size_t out_size)
{
	Ext_list list;
	size_t used = 0;

	if (out == NULL || out_size == 0) {
		return Err_overflow;
	}
	out[0] = '\0';

	Errcode err = parse_suffi(suffi, &list);
	if (err < Success) {
		return err;
	}
	if (list.all) {
		if (out_size < 2) {
			return Err_overflow;
		}
		strcpy(out, "*");
		return Success;
	}

	for (int i = 0; i < list.count; i++) {
		size_t len = strlen(list.ext[i]);
		size_t need = len + (i > 0 ? 1 : 0);
		if (used + need + 1 > out_size) {
			out[0] = '\0';
			return Err_overflow;
		}
		if (i > 0) {
			out[used++] = ';';
		}
		memcpy(out + used, list.ext[i], len);
		used += len;
		out[used] = '\0';
	}
	return Success;
}

Errcode pj_dialog_first_suffix(const char* suffi, char* out, size_t out_size)
{
	Ext_list list;

	if (out == NULL || out_size == 0) {
		return Err_overflow;
	}
	out[0] = '\0';

	Errcode err = parse_suffi(suffi, &list);
	if (err < Success) {
		return err;
	}
	if (list.count == 0) {
		return Err_not_found;
	}
	if (strlen(list.ext[0]) + 2 > out_size) {
		return Err_overflow;
	}
	out[0] = '.';
	strcpy(out + 1, list.ext[0]);
	return Success;
}

Errcode pj_dialog_filter_name(const char* suffi, char* out, size_t out_size)
{
	char patterns[MAX_EXTS * (MAX_EXT_LEN + 1) + 1];
	static const char all_files[] = "All files";
	static const char files[] = " files";

	if (out == NULL || out_size == 0) {
		return Err_overflow;
	}
	out[0] = '\0';

	Errcode err = pj_dialog_suffi_to_patterns(suffi, patterns, sizeof(patterns));
	if (err < Success) {
		return err;
	}
	if (strcmp(patterns, "*") == 0) {
		if (sizeof(all_files) > out_size) {
			return Err_overflow;
		}
		strcpy(out, all_files);
		return Success;
	}
	if (strlen(patterns) + sizeof(files) > out_size) {
		return Err_overflow;
	}
	for (char* c = patterns; *c; c++) {
		*c = (*c == ';') ? '/' : (char)toupper((unsigned char)*c);
	}
	snprintf(out, out_size, "%s%s", patterns, files);
	return Success;
}
