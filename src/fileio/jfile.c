/** jfile.c - Unbuffered file i/o functions.
 ** All PJ and Convert file i/o goes through the routines contained
 ** here.   There are 3 primary types of files - files which reside
 ** on a normal DOS device,  files that reside on our internal
 ** ramdisk (#: device see rfile.c), and files that reside in the temporary
 ** filing system (=: and <: devices see tfile.c).
 **
 ** The primary control structure - Jfile - is defined in filemode.h.  A
 ** instance of this is returned by pj_open() and pj_create(),  and passed in
 ** as the first parameter to the other jfile related functions including
 ** of course pj_read() and pj_write().   Jfile is constructed such that
 ** routines to implement this system see Jfile as a pointer to a struct jfl
 ** while clients see it as a void *.
 **
 ** The struct jfl itself is contained in "jflstruc.ih" in this directory.
 ** It consists of a pointer to a "device" (which will be either
 ** msdos, ram-disk, or temp file),  and a union for a "handle"
 ** which contains data for that particular device.
 ** The device is primarily a jumptable of functions for open, close, etc.
 **
 ** So at this level our open/close/read/write/seek etc. functions
 ** do little but jump through to the corresponding functions in the
 ** attached device jumptable.   It serves as a way for dealing with
 ** files resident on disparate devices in a uniform fashion.
 **
 ** jfile.c begins with 3 families of glue routines to connect each of
 ** the three types of devices to a jfile device,  and
 ** a corresponding instance of a jfile device.
 **
 **/

#if defined(__WATCOMC__)
#include <dos.h>
#include <io.h>
#else /* __WATCOMC__ */
#include <sys/stat.h>
#include <sys/types.h>
#ifdef _MSC_VER
#include <direct.h>
#include <io.h>
#else
#include <dirent.h>
#include <unistd.h>
#endif
#endif /* __WATCOMC__ */

#ifdef _MSC_VER
/* From <windows.h>, which clashes with the project's own names. */
__declspec(dllimport) int __stdcall MoveFileExA(const char* existing, const char* new_name,
												unsigned long flags);
#define PJ_MOVEFILE_REPLACE_EXISTING 0x1UL
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#endif /* _MSC_VER */

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include "aaconfig.h"
#include "errcodes.h"
#include "jfile.h"
#include "memory.h"
#include "msfile.h"
#include "tfile.h"

/*
 * Delete a file.
 */
/* "=:" and "<:" name files in the temp directory, as xfopen() does. */
const char* pj_real_path(const char* name, char* buf, size_t size)
{
	if (is_tdrive(name)) {
		snprintf(buf, size, "%s/%s", vconfg.temp_path, name + 2);
		return buf;
	}
	return name;
}

Errcode pj_delete(const char* name)
{
	char real_path[PATH_MAX * 2];

	return unlink(pj_real_path(name, real_path, sizeof(real_path))) == 0 ? Success : Err_stdio;
}

int pj_fault_rename;

Errcode pj_rename(const char* old, const char* new)
{
	char real_old[PATH_MAX * 2];
	char real_new[PATH_MAX * 2];

	if (pj_fault_rename < 0 || (pj_fault_rename > 0 && --pj_fault_rename == 0)) {
		return Err_stdio;
	}
	old = pj_real_path(old, real_old, sizeof(real_old));
	new = pj_real_path(new, real_new, sizeof(real_new));
	return rename(old, new) == 0 ? Success : Err_stdio;
}

/* Rename, replacing new if it exists.  rename() already does that on POSIX;
 * on Windows it refuses an existing target. */
Errcode pj_rename_replace(const char* old, const char* new)
{
	char real_old[PATH_MAX * 2];
	char real_new[PATH_MAX * 2];

	old = pj_real_path(old, real_old, sizeof(real_old));
	new = pj_real_path(new, real_new, sizeof(real_new));
#ifdef _MSC_VER
	return MoveFileExA(old, new, PJ_MOVEFILE_REPLACE_EXISTING) ? Success : Err_stdio;
#else
	return rename(old, new) == 0 ? Success : Err_stdio;
#endif
}

Errcode pj_make_dir(const char* path)
{
#ifdef _MSC_VER
	return _mkdir(path) == 0 ? Success : Err_stdio;
#else
	return mkdir(path, 0755) == 0 ? Success : Err_stdio;
#endif
}

/* Call fn with the name of each entry in dir, other than "." and "..",
 * until fn returns false. */
Errcode pj_dir_each(const char* dir, bool (*fn)(const char* name, void* data), void* data)
{
#ifdef _MSC_VER
	char pattern[PATH_MAX * 2];
	struct _finddata_t fd;
	intptr_t h;

	snprintf(pattern, sizeof(pattern), "%s/*", dir);
	h = _findfirst(pattern, &fd);
	if (h == -1) {
		return Err_stdio;
	}
	do {
		if (strcmp(fd.name, ".") != 0 && strcmp(fd.name, "..") != 0 && !fn(fd.name, data)) {
			break;
		}
	} while (_findnext(h, &fd) == 0);
	_findclose(h);
	return Success;
#else
	DIR* d = opendir(dir);
	struct dirent* e;

	if (d == NULL) {
		return Err_stdio;
	}
	while ((e = readdir(d)) != NULL) {
		if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0 && !fn(e->d_name, data)) {
			break;
		}
	}
	closedir(d);
	return Success;
#endif
}

/* Does file exist? Boolean does not handle errors now */
bool pj_exists(const char* title)
{
	Errcode err;
	XFILE* xf;

	err = xffopen(title, &xf, XREADONLY);
	if (err < Success) {
		return false;
	}

	xffclose(&xf);
	return true;
}

bool pj_folder_exists(const char *path)
{
	struct stat st;

	if (stat(path, &st) == 0) {
		return S_ISDIR(st.st_mode);
	}
	return false;
}


/*
 * Return size of a (closed) file.
 */
long pj_file_size(const char* title)
{
	long size;
	Errcode err;
	XFILE* xf;

	err = xffopen(title, &xf, XREADONLY);
	if (err < Success) {
		return err;
	}

	size = xffseek_tell(xf, 0, XSEEK_END);
	xffclose(&xf);
	return size;
}

/* returns 1 if device is fixed 0 if not < 0 if error */
Errcode pj_is_fixed(const char* device)
{
	// #!TODO: Remove this function from usage?
	int dc = toupper(*device);

	if (dc == 'A' || dc == 'B') {
		return 0;
	}

	return 1;
}
