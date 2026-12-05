/* u8file.c - files with UTF-8 names (see u8file.h). */

#include "u8file.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <wchar.h>
#else
#include <sys/stat.h>
#endif

int pj_utf8_to_utf16(const char* s, uint16_t* out, int capacity)
{
	const unsigned char* p = (const unsigned char*)s;
	int n = 0;

	while (*p != 0) {
		unsigned long c;
		int extra, i;

		if (*p < 0x80) {
			c = *p;
			extra = 0;
		} else if ((*p & 0xE0) == 0xC0) {
			c = *p & 0x1F;
			extra = 1;
		} else if ((*p & 0xF0) == 0xE0) {
			c = *p & 0x0F;
			extra = 2;
		} else if ((*p & 0xF8) == 0xF0) {
			c = *p & 0x07;
			extra = 3;
		} else {
			return -1; /* a continuation byte, or 0xF8 and up */
		}
		for (i = 1; i <= extra; i++) {
			if ((p[i] & 0xC0) != 0x80) {
				return -1; /* truncated (this also stops at the 0) */
			}
			c = (c << 6) | (p[i] & 0x3F);
		}
		if ((extra == 1 && c < 0x80) || (extra == 2 && c < 0x800) || (extra == 3 && c < 0x10000) ||
			c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) {
			return -1; /* overlong, past Unicode, or a surrogate */
		}
		p += extra + 1;
		if (c >= 0x10000) {
			if (n + 2 >= capacity) {
				return -1;
			}
			c -= 0x10000;
			out[n++] = (uint16_t)(0xD800 + (c >> 10));
			out[n++] = (uint16_t)(0xDC00 + (c & 0x3FF));
		} else {
			if (n + 1 >= capacity) {
				return -1;
			}
			out[n++] = (uint16_t)c;
		}
	}
	if (n >= capacity) {
		return -1;
	}
	out[n] = 0;
	return n;
}

#ifdef _WIN32
/* malloc'd UTF-16 copy of s if it holds non-ASCII UTF-8; NULL for an ASCII
 * or ANSI name (or no memory), which the char* call then takes. */
static wchar_t* widen(const char* s)
{
	const unsigned char* p;
	uint16_t* units;
	wchar_t* w;
	int cap, n, i;

	for (p = (const unsigned char*)s; *p != 0 && *p < 0x80; p++) {
	}
	if (*p == 0) {
		return NULL; /* ASCII */
	}
	cap = (int)((const char*)p - s) + (int)strlen((const char*)p) + 1;
	units = (uint16_t*)malloc((size_t)cap * sizeof(uint16_t));
	if (units == NULL) {
		return NULL;
	}
	n = pj_utf8_to_utf16(s, units, cap);
	if (n < 0) {
		free(units);
		return NULL; /* not UTF-8: an ANSI name */
	}
	w = (wchar_t*)malloc((size_t)(n + 1) * sizeof(wchar_t));
	if (w != NULL) {
		for (i = 0; i <= n; i++) {
			w[i] = (wchar_t)units[i];
		}
	}
	free(units);
	return w;
}

FILE* pj_fopen_utf8(const char* path, const char* mode)
{
	wchar_t* wpath = widen(path);
	wchar_t wmode[8];
	FILE* f;
	int i;

	if (wpath == NULL) {
		return fopen(path, mode);
	}
	for (i = 0; mode[i] != 0 && i < 7; i++) {
		wmode[i] = (wchar_t)(unsigned char)mode[i]; /* modes are ASCII */
	}
	wmode[i] = 0;
	f = _wfopen(wpath, wmode);
	free(wpath);
	return f;
}

int pj_mkdir_utf8(const char* path)
{
	wchar_t* wpath = widen(path);
	int r;

	if (wpath == NULL) {
		return _mkdir(path) == 0 ? 0 : -1;
	}
	r = _wmkdir(wpath) == 0 ? 0 : -1;
	free(wpath);
	return r;
}

int pj_remove_utf8(const char* path)
{
	wchar_t* wpath = widen(path);
	int r;

	if (wpath == NULL) {
		return remove(path) == 0 ? 0 : -1;
	}
	r = _wremove(wpath) == 0 ? 0 : -1;
	free(wpath);
	return r;
}
#else
FILE* pj_fopen_utf8(const char* path, const char* mode)
{
	return fopen(path, mode);
}

int pj_mkdir_utf8(const char* path)
{
	return mkdir(path, 0755) == 0 ? 0 : -1;
}

int pj_remove_utf8(const char* path)
{
	return remove(path) == 0 ? 0 : -1;
}
#endif
