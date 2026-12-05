/* poco_windows.h - <windows.h> for Poco sources.
 *
 * Poco's BYTE is int8_t (poco_legacy_types.h) and windows.h's is unsigned
 * char.  Include this instead of <windows.h>: it renames windows.h's BYTE to
 * WIN_BYTE while it is read, so both can live in one file.
 */
#ifndef POCO_WINDOWS_H
#define POCO_WINDOWS_H

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#define BYTE WIN_BYTE
#include <windows.h>
#undef BYTE

#endif /* _WIN32 */

#endif /* POCO_WINDOWS_H */
