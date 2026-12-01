/* u8file.c - opening files with UTF-8 names (see u8file.h). */

#include "u8file.h"

#ifdef _WIN32
#include <stdlib.h>
#include <windows.h>

/* malloc'd UTF-16 copy of a UTF-8 string; NULL if it is not valid UTF-8. */
static wchar_t* widen(const char* s)
{
	int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
	wchar_t* w;

	if (n <= 0) {
		return NULL;
	}
	w = (wchar_t*)malloc((size_t)n * sizeof(wchar_t));
	if (w == NULL) {
		return NULL;
	}
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n) != n) {
		free(w);
		return NULL;
	}
	return w;
}

static int is_ascii(const char* s)
{
	while (*s != '\0') {
		if ((unsigned char)*s++ >= 0x80) {
			return 0;
		}
	}
	return 1;
}

FILE* pj_fopen_utf8(const char* path, const char* mode)
{
	wchar_t* wpath;
	wchar_t* wmode;
	FILE* f = NULL;

	if (is_ascii(path) || (wpath = widen(path)) == NULL) {
		return fopen(path, mode); /* ASCII, or an ANSI name */
	}
	wmode = widen(mode);
	if (wmode != NULL) {
		f = _wfopen(wpath, wmode);
	}
	free(wpath);
	free(wmode);
	return f;
}
#else
FILE* pj_fopen_utf8(const char* path, const char* mode)
{
	return fopen(path, mode);
}
#endif
