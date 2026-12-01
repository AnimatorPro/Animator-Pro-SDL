#ifndef U8FILE_H
#define U8FILE_H

#include <stdio.h>

/* fopen() for a UTF-8 path.  Windows' fopen() reads the path in the ANSI
 * code page, so a UTF-8 name with non-ASCII characters is widened and opened
 * with _wfopen(); a name that is not valid UTF-8 (an ANSI name from an older
 * source) still goes to fopen().  Elsewhere this is fopen(). */
FILE* pj_fopen_utf8(const char* path, const char* mode);

#endif /* U8FILE_H */
