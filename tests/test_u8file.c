/* test_u8file.c - files with UTF-8 names (src/fileio/u8file.c).
 *
 * The decoder is plain C and is checked here on every platform.  The file
 * calls matter on Windows only: elsewhere fopen, mkdir and remove take UTF-8
 * already, so on macOS and Linux the file test cannot tell a broken
 * conversion from a working one.  On Windows it checks what was made under
 * its UTF-16 name with the wide calls, independently of the decoder.  Run it
 * on Windows (n-gate-05). */
#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "u8file.h"

#ifdef _WIN32
#include <windows.h>
#include <wchar.h>
#endif

static int decode(const char* s, uint16_t* out, int cap)
{
	return pj_utf8_to_utf16(s, out, cap);
}

MU_TEST(utf8_decodes_to_utf16_units)
{
	uint16_t u[16];

	mu_assert_int_eq(3, decode("abc", u, 16));
	mu_check(u[0] == 'a' && u[1] == 'b' && u[2] == 'c' && u[3] == 0);
	mu_assert_int_eq(0, decode("", u, 16));
	mu_check(u[0] == 0);
	/* U+00E9 (2 bytes), U+20AC (3 bytes), U+1D11E and U+10FFFF (4 bytes,
	 * surrogate pairs) */
	mu_assert_int_eq(1, decode("\xc3\xa9", u, 16));
	mu_assert_int_eq(0xE9, u[0]);
	mu_assert_int_eq(1, decode("\xe2\x82\xac", u, 16));
	mu_assert_int_eq(0x20AC, u[0]);
	mu_assert_int_eq(2, decode("\xf0\x9d\x84\x9e", u, 16));
	mu_assert_int_eq(0xD834, u[0]);
	mu_assert_int_eq(0xDD1E, u[1]);
	mu_assert_int_eq(2, decode("\xf4\x8f\xbf\xbf", u, 16));
	mu_assert_int_eq(0xDBFF, u[0]);
	mu_assert_int_eq(0xDFFF, u[1]);
	/* the smallest of each length */
	mu_assert_int_eq(1, decode("\xc2\x80", u, 16));
	mu_assert_int_eq(0x80, u[0]);
	mu_assert_int_eq(1, decode("\xe0\xa0\x80", u, 16));
	mu_assert_int_eq(0x800, u[0]);
	mu_assert_int_eq(1, decode("\xef\xbf\xbf", u, 16));
	mu_assert_int_eq(0xFFFF, u[0]);
	/* mixed */
	mu_assert_int_eq(6, decode("out \xc3\xa9/", u, 16));
	mu_check(u[3] == ' ' && u[4] == 0xE9 && u[5] == '/' && u[6] == 0);
}

MU_TEST(invalid_utf8_is_refused)
{
	uint16_t u[16];

	mu_assert_int_eq(-1, decode("\xe9", u, 16));             /* U+00E9 in Latin-1 */
	mu_assert_int_eq(-1, decode("caf\xe9 au lait", u, 16));  /* ANSI in a name */
	mu_assert_int_eq(-1, decode("\x80", u, 16));             /* stray continuation */
	mu_assert_int_eq(-1, decode("\xc3", u, 16));             /* truncated */
	mu_assert_int_eq(-1, decode("\xe2\x82", u, 16));         /* truncated */
	mu_assert_int_eq(-1, decode("\xc3(", u, 16));            /* no continuation */
	mu_assert_int_eq(-1, decode("\xc0\xaf", u, 16));         /* overlong '/' */
	mu_assert_int_eq(-1, decode("\xe0\x80\xaf", u, 16));     /* overlong */
	mu_assert_int_eq(-1, decode("\xf0\x80\x80\xaf", u, 16)); /* overlong */
	mu_assert_int_eq(-1, decode("\xed\xa0\x80", u, 16));     /* surrogate */
	mu_assert_int_eq(-1, decode("\xf4\x90\x80\x80", u, 16)); /* past U+10FFFF */
	mu_assert_int_eq(-1, decode("\xf8\x88\x80\x80\x80", u, 16));
	mu_assert_int_eq(-1, decode("\xff", u, 16));
}

MU_TEST(utf8_decode_respects_the_capacity)
{
	uint16_t u[4];

	mu_assert_int_eq(3, decode("abc", u, 4));
	mu_assert_int_eq(-1, decode("abcd", u, 4)); /* no room for the 0 */
	mu_assert_int_eq(-1, decode("ab\xf0\x9d\x84\x9e", u, 4));
	mu_assert_int_eq(-1, decode("", u, 0));
}

/* Make a directory and a file with non-ASCII names, write, read back and
 * remove them through the UTF-8 calls; on Windows, also find them under
 * their UTF-16 names with the wide calls. */
MU_TEST(utf8_names_make_open_and_remove_files)
{
	char base[1024];
	char dir[1100];
	char file[1200];
	char got[16] = {0};
	FILE* f;
#ifdef _WIN32
	wchar_t wbase[MAX_PATH];
	wchar_t wfile[MAX_PATH + 64];
	DWORD attr;

	mu_check(GetTempPathW(MAX_PATH, wbase) > 0);
	mu_check(WideCharToMultiByte(CP_UTF8, 0, wbase, -1, base, sizeof(base), NULL, NULL) > 0);
	base[strlen(base) - 1] = 0; /* the trailing backslash */
	wbase[wcslen(wbase) - 1] = 0;
#else
	const char* tmp = getenv("TMPDIR");

	snprintf(base, sizeof(base), "%s", tmp != NULL && tmp[0] != 0 ? tmp : "/tmp");
	if (base[strlen(base) - 1] == '/') {
		base[strlen(base) - 1] = 0;
	}
#endif
	/* "u8file " U+00E9 U+20AC, and "f " U+00FC U+1D11E ".txt" */
	snprintf(dir, sizeof(dir), "%s/u8file \xc3\xa9\xe2\x82\xac", base);
	snprintf(file, sizeof(file), "%s/f \xc3\xbc\xf0\x9d\x84\x9e.txt", dir);
	pj_remove_utf8(file);
	mu_assert_int_eq(0, pj_mkdir_utf8(dir));
	f = pj_fopen_utf8(file, "wb");
	mu_check(f != NULL);
	if (f == NULL) {
		return;
	}
	fputs("written", f);
	mu_assert_int_eq(0, fclose(f));

#ifdef _WIN32
	/* the names on disk are the UTF-16 ones, not the bytes in ANSI */
	swprintf(wfile, sizeof(wfile) / sizeof(wfile[0]), L"%ls\\u8file \u00e9\u20ac", wbase);
	attr = GetFileAttributesW(wfile);
	mu_check(attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY));
	swprintf(wfile, sizeof(wfile) / sizeof(wfile[0]),
			 L"%ls\\u8file \u00e9\u20ac\\f \u00fc\xD834\xDD1E.txt", wbase);
	f = _wfopen(wfile, L"rb");
#else
	f = fopen(file, "rb");
#endif
	mu_check(f != NULL);
	if (f != NULL) {
		mu_check(fgets(got, sizeof(got), f) != NULL);
		fclose(f);
	}
	mu_assert_string_eq("written", got);

	/* and back through the UTF-8 call */
	f = pj_fopen_utf8(file, "rb");
	mu_check(f != NULL);
	if (f != NULL) {
		fclose(f);
	}

	mu_assert_int_eq(0, pj_remove_utf8(file));
	f = pj_fopen_utf8(file, "rb");
	mu_check(f == NULL);
	if (f != NULL) {
		fclose(f);
	}
#ifdef _WIN32
	swprintf(wfile, sizeof(wfile) / sizeof(wfile[0]), L"%ls\\u8file \u00e9\u20ac", wbase);
	mu_check(RemoveDirectoryW(wfile));
#else
	mu_assert_int_eq(0, remove(dir));
#endif
}

MU_TEST_SUITE(u8file_suite)
{
	MU_RUN_TEST(utf8_decodes_to_utf16_units);
	MU_RUN_TEST(invalid_utf8_is_refused);
	MU_RUN_TEST(utf8_decode_respects_the_capacity);
	MU_RUN_TEST(utf8_names_make_open_and_remove_files);
}

int main(void)
{
	MU_RUN_SUITE(u8file_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
