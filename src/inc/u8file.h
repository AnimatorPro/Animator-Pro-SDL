#ifndef U8FILE_H
#define U8FILE_H

#include <stdint.h>
#include <stdio.h>

/* Opening, making and removing files with UTF-8 names.
 *
 * Windows' C library reads a char* path in the ANSI code page, so these
 * convert a UTF-8 name with non-ASCII characters to UTF-16 and use the wide
 * calls (_wfopen, _wmkdir, _wremove); a name that is not valid UTF-8 (an
 * ANSI name from an older source) still goes to the char* call.  Elsewhere
 * the char* calls take UTF-8 already and these are fopen, mkdir and
 * remove. */

FILE* pj_fopen_utf8(const char* path, const char* mode);
/* 0, or -1 on failure. */
int pj_mkdir_utf8(const char* path);
int pj_remove_utf8(const char* path);

/* Decode UTF-8 s into UTF-16 code units in out (capacity units, including
 * the terminating 0).  Returns the units written before the terminator, or
 * -1 if s is not valid UTF-8 (overlong forms, surrogates, values past
 * U+10FFFF, truncated or stray bytes) or does not fit.  The Windows calls
 * above use it; it is plain C so it is tested on every platform. */
int pj_utf8_to_utf16(const char* s, uint16_t* out, int capacity);

#endif /* U8FILE_H */
