/* shelf_rules.c - the Media Shelf's ordering, filtering and labelling
 * rules: sort keys, the FIND filter, tile labels, the PLACES path lines,
 * and the URL and names MORE's Reveal and Rename use.
 * Plain functions on entries and strings; no drawing.
 */

#include "shelf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "errcodes.h"
#include "memory.h"

static int ascii_lower(int c)
{
	return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static bool is_digit(int c)
{
	return c >= '0' && c <= '9';
}

static bool is_sep(char c)
{
#ifdef _WIN32
	return c == '/' || c == '\\';
#else
	return c == '/';
#endif
}

/*--------------------------------------------------------------*/
/* Sort.                                                        */
/*--------------------------------------------------------------*/

int shelf_name_cmp(const char* a, const char* b)
{
	const unsigned char* pa = (const unsigned char*)a;
	const unsigned char* pb = (const unsigned char*)b;

	while (*pa != '\0' && *pb != '\0') {
		if (is_digit(*pa) && is_digit(*pb)) {
			const unsigned char* ea;
			const unsigned char* eb;
			size_t la, lb;

			while (*pa == '0' && is_digit(pa[1])) {
				pa++;
			}
			while (*pb == '0' && is_digit(pb[1])) {
				pb++;
			}
			for (ea = pa; is_digit(*ea); ea++) {
			}
			for (eb = pb; is_digit(*eb); eb++) {
			}
			la = (size_t)(ea - pa);
			lb = (size_t)(eb - pb);
			if (la != lb) {
				return la < lb ? -1 : 1;
			}
			for (; pa < ea; pa++, pb++) {
				if (*pa != *pb) {
					return *pa < *pb ? -1 : 1;
				}
			}
			continue;
		}
		if (ascii_lower(*pa) != ascii_lower(*pb)) {
			return ascii_lower(*pa) - ascii_lower(*pb);
		}
		pa++;
		pb++;
	}
	if (*pa != *pb) {
		return *pa == '\0' ? -1 : 1;
	}
	return strcmp(a, b);
}

static int folders_first(const Shelf_entry* a, const Shelf_entry* b)
{
	if (a->is_folder != b->is_folder) {
		return a->is_folder ? -1 : 1;
	}
	return 0;
}

static int by_name(const void* va, const void* vb)
{
	const Shelf_entry* a = va;
	const Shelf_entry* b = vb;
	int c = folders_first(a, b);

	return c != 0 ? c : shelf_name_cmp(a->name, b->name);
}

static int by_date(const void* va, const void* vb)
{
	const Shelf_entry* a = va;
	const Shelf_entry* b = vb;
	int c = folders_first(a, b);

	if (c != 0) {
		return c;
	}
	if (a->mtime != b->mtime) {
		return a->mtime > b->mtime ? -1 : 1;
	}
	return shelf_name_cmp(a->name, b->name);
}

static int by_size(const void* va, const void* vb)
{
	const Shelf_entry* a = va;
	const Shelf_entry* b = vb;
	int c = folders_first(a, b);

	if (c != 0) {
		return c;
	}
	if (a->size != b->size) {
		return a->size > b->size ? -1 : 1;
	}
	return shelf_name_cmp(a->name, b->name);
}

static int by_frames(const void* va, const void* vb)
{
	const Shelf_entry* a = va;
	const Shelf_entry* b = vb;
	int c = folders_first(a, b);

	if (c != 0) {
		return c;
	}
	if (a->frames != b->frames) {
		return a->frames > b->frames ? -1 : 1;
	}
	return shelf_name_cmp(a->name, b->name);
}

void shelf_sort(Shelf_entry* entries, int count, Shelf_sort key)
{
	int (*cmp)(const void*, const void*);

	if (entries == NULL || count < 2) {
		return;
	}
	switch (key) {
	case SHELF_SORT_DATE:
		cmp = by_date;
		break;
	case SHELF_SORT_SIZE:
		cmp = by_size;
		break;
	case SHELF_SORT_FRAMES:
		cmp = by_frames;
		break;
	case SHELF_SORT_NAME:
	default:
		cmp = by_name;
		break;
	}
	qsort(entries, (size_t)count, sizeof(Shelf_entry), cmp);
}

/*--------------------------------------------------------------*/
/* FIND.                                                        */
/*--------------------------------------------------------------*/

bool shelf_filter_match(const char* name, const char* find)
{
	size_t i, j;

	if (find == NULL || find[0] == '\0') {
		return true;
	}
	if (name == NULL) {
		return false;
	}
	for (i = 0; name[i] != '\0'; i++) {
		for (j = 0; find[j] != '\0'; j++) {
			if (ascii_lower((unsigned char)name[i + j]) !=
				ascii_lower((unsigned char)find[j])) {
				break;
			}
		}
		if (find[j] == '\0') {
			return true;
		}
	}
	return false;
}

int shelf_filter(const Shelf_entry* entries, int count, const char* find, int* matches)
{
	int i;
	int n = 0;

	for (i = 0; i < count; i++) {
		if (shelf_filter_match(entries[i].name, find)) {
			matches[n++] = i;
		}
	}
	return n;
}

void shelf_filter_status(char* dst, size_t dst_size, int matched, int total)
{
	if (dst_size > 0) {
		snprintf(dst, dst_size, "%d OF %d", matched, total);
	}
}

/*--------------------------------------------------------------*/
/* Tile labels.                                                 */
/*--------------------------------------------------------------*/

/* Bytes in the UTF-8 character starting at s (1 for a stray byte). */
static size_t utf8_char_len(const char* s)
{
	size_t n = 1;

	while (s[n] != '\0' && ((unsigned char)s[n] & 0xC0) == 0x80 && n < 4) {
		n++;
	}
	return n;
}

void shelf_tile_label(char dst[SHELF_LABEL_SIZE], const char* name, bool is_folder)
{
	size_t len = strlen(name);
	size_t end = len; /* bytes of name shown, before any '/' */
	size_t chars = 0;
	size_t i;
	size_t cut7 = 0; /* bytes in the first 7 characters */
	size_t out;

	if (!is_folder) {
		const char* dot = strrchr(name, '.');

		if (dot != NULL && dot != name) {
			end = (size_t)(dot - name);
		}
	}
	for (i = 0; i < end; i += utf8_char_len(name + i)) {
		if (chars == SHELF_LABEL_CHARS - 2) {
			cut7 = i;
		}
		chars++;
	}
	if (chars == SHELF_LABEL_CHARS - 2) {
		cut7 = end;
	}
	if (is_folder) {
		chars++;
	}

	if (chars <= SHELF_LABEL_CHARS) {
		out = end;
		memcpy(dst, name, out);
		if (is_folder) {
			dst[out++] = '/';
		}
	} else {
		out = cut7;
		memcpy(dst, name, out);
		dst[out++] = '.';
		dst[out++] = '.';
	}
	dst[out] = '\0';
}

/*--------------------------------------------------------------*/
/* PLACES path lines.                                           */
/*--------------------------------------------------------------*/

static bool same_char(char a, char b)
{
	if (is_sep(a) && is_sep(b)) {
		return true;
	}
#ifdef _WIN32
	return ascii_lower((unsigned char)a) == ascii_lower((unsigned char)b);
#else
	return a == b;
#endif
}

/* Length of home without trailing separators (but keeping a root). */
static size_t trimmed_len(const char* path)
{
	size_t len = strlen(path);
	size_t root = shelf_path_root_len(path);

	while (len > root && is_sep(path[len - 1])) {
		len--;
	}
	return len;
}

/* Bytes of folder covered by home when folder is home or inside it, else 0. */
static size_t home_prefix(const char* folder, const char* home)
{
	size_t hl;
	size_t i;

	if (home == NULL || home[0] == '\0') {
		return 0;
	}
	hl = trimmed_len(home);
	if (hl == 0 || hl <= shelf_path_root_len(home)) {
		return 0; /* a root as home would make every path "~/" */
	}
	for (i = 0; i < hl; i++) {
		if (folder[i] == '\0' || !same_char(folder[i], home[i])) {
			return 0;
		}
	}
	if (folder[hl] != '\0' && !is_sep(folder[hl])) {
		return 0;
	}
	return hl;
}

static bool copy_part(char* dst, size_t dst_size, const char* src, size_t n)
{
	if (n >= dst_size) {
		return false;
	}
	memcpy(dst, src, n);
	dst[n] = '\0';
	return true;
}

int shelf_path_lines(const char* folder, const char* home, Shelf_path_line** lines)
{
	size_t len;
	size_t top; /* bytes of folder the top line covers */
	size_t i;
	int n = 1;
	int k;
	Shelf_path_line* out;

	*lines = NULL;
	if (folder == NULL || folder[0] == '\0') {
		return Err_bad_input;
	}
	len = trimmed_len(folder);
	top = home_prefix(folder, home);
	if (top == 0) {
		top = shelf_path_root_len(folder);
	}

	/* Count the folders below the top. */
	i = top;
	while (i < len) {
		while (i < len && is_sep(folder[i])) {
			i++;
		}
		if (i >= len) {
			break;
		}
		n++;
		while (i < len && !is_sep(folder[i])) {
			i++;
		}
	}
	if (top == 0) {
		n--; /* a relative path has no top line of its own */
	}
	if (n <= 0) {
		return Err_bad_input;
	}

	out = pj_zalloc(sizeof(*out) * (size_t)n);
	if (out == NULL) {
		return Err_no_memory;
	}

	k = 0;
	if (top > 0) {
		if (home_prefix(folder, home) == top) {
			strcpy(out[0].label, "~/");
		} else if (!copy_part(out[0].label, sizeof(out[0].label), folder, top)) {
			goto too_big;
		}
		if (!copy_part(out[0].path, sizeof(out[0].path), folder, top)) {
			goto too_big;
		}
		out[0].depth = 0;
		k = 1;
	}
	i = top;
	while (k < n) {
		size_t start;
		size_t name_len;

		while (i < len && is_sep(folder[i])) {
			i++;
		}
		start = i;
		while (i < len && !is_sep(folder[i])) {
			i++;
		}
		name_len = i - start;
		if (name_len + 2 > sizeof(out[k].label)) {
			goto too_big;
		}
		memcpy(out[k].label, folder + start, name_len);
		out[k].label[name_len] = '/';
		out[k].label[name_len + 1] = '\0';
		if (!copy_part(out[k].path, sizeof(out[k].path), folder, i)) {
			goto too_big;
		}
		out[k].depth = k;
		k++;
	}
	*lines = out;
	return n;

too_big:
	pj_free(out);
	return Err_too_big;
}

void shelf_path_lines_free(Shelf_path_line* lines)
{
	if (lines != NULL) {
		pj_free(lines);
	}
}

Errcode shelf_path_line_text(char* dst, size_t dst_size, const Shelf_path_line* line)
{
	size_t depth = line->depth > 0 ? (size_t)line->depth : 0;
	size_t label_len = strlen(line->label);

	if (dst_size == 0) {
		return Err_too_big;
	}
	if (depth + label_len >= dst_size) {
		dst[0] = '\0';
		return Err_too_big;
	}
	memset(dst, ' ', depth);
	memcpy(dst + depth, line->label, label_len + 1);
	return Success;
}

/*--------------------------------------------------------------*/
/* MORE: Reveal and Rename.                                     */
/*--------------------------------------------------------------*/

static bool url_plain(unsigned char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c) || c == '-' ||
		   c == '.' || c == '_' || c == '~' || c == '/';
}

Errcode shelf_folder_url(char* dst, size_t dst_size, const char* folder)
{
	static const char hex[] = "0123456789ABCDEF";
	const char* s = folder;
	size_t n;
	unsigned char c;

	if (dst == NULL || dst_size == 0) {
		return Err_too_big;
	}
	dst[0] = '\0';
	if (folder == NULL) {
		return Err_bad_input;
	}
	n = (size_t)snprintf(dst, dst_size, "file://");
#ifdef _WIN32
	if (is_sep(s[0]) && is_sep(s[1])) {
		s += 2; /* \\server\share: the server is the URL's host */
	} else if (((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) && s[1] == ':') {
		if (n + 4 >= dst_size) {
			dst[0] = '\0';
			return Err_too_big;
		}
		dst[n++] = '/';
		dst[n++] = s[0];
		dst[n++] = ':';
		s += 2;
	}
#endif
	for (; *s != '\0'; s++) {
		c = (unsigned char)*s;
		if (is_sep((char)c)) {
			c = '/';
		}
		if (n + (url_plain(c) ? 1 : 3) >= dst_size) {
			dst[0] = '\0';
			return Err_too_big;
		}
		if (url_plain(c)) {
			dst[n++] = (char)c;
		} else {
			dst[n++] = '%';
			dst[n++] = hex[c >> 4];
			dst[n++] = hex[c & 15];
		}
	}
	dst[n] = '\0';
	return Success;
}

Errcode shelf_rename_name(char* dst, size_t dst_size, const char* old_name, const char* typed)
{
	const char* s;
	const char* suffix = "";
	bool blank = true;

	if (dst == NULL || dst_size == 0) {
		return Err_too_big;
	}
	dst[0] = '\0';
	for (s = typed; *s != '\0'; s++) {
		if (*s == '/' || *s == '\\') {
			return Err_file_name_err;
		}
#ifdef _WIN32
		if (*s == ':') {
			return Err_file_name_err;
		}
#endif
		blank &= *s == ' ';
	}
	if (blank) {
		return Err_bad_input;
	}
	if (!shelf_is_browsable_name(typed, NULL) && old_name != NULL &&
		(s = strrchr(old_name, '.')) != NULL && s != old_name) {
		suffix = s;
	}
	if ((size_t)snprintf(dst, dst_size, "%s%s", typed, suffix) >= dst_size) {
		dst[0] = '\0';
		return Err_too_big;
	}
	return Success;
}
