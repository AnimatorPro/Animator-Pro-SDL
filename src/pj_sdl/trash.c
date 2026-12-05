/* trash.c - move a file to the system Trash on Windows and Linux.
 *
 * The macOS version of pj_trash_file_to() lives in sdl_mac.m, where it can
 * use NSFileManager.
 */

#if defined(__linux__) || defined(__unix__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* realpath, O_CLOEXEC */
#endif
#endif

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "errcodes.h"

#if defined(_WIN32)

/* windows.h and stdtypes.h (pulled in by pj_sdl.h) both define BYTE, ULONG
 * and friends differently, so this half does without pj_sdl.h. */
typedef int Errcode; /* as in stdtypes.h */
Errcode pj_trash_file_to(const char* utf8_path, char* trashed_path, size_t trashed_size);
Errcode pj_trash_file(const char* utf8_path);

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

/* Widen a UTF-8 string into a newly allocated wide string, or NULL. */
static wchar_t* widen_utf8(const char* utf8)
{
	int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, NULL, 0);
	if (count <= 0) {
		return NULL;
	}
	wchar_t* wide = (wchar_t*)malloc((size_t)count * sizeof(wchar_t));
	if (wide == NULL) {
		return NULL;
	}
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, wide, count) <= 0) {
		free(wide);
		return NULL;
	}
	return wide;
}

/* Does the volume holding full_path have a Recycle Bin? */
static bool volume_has_recycle_bin(const wchar_t* full_path)
{
	wchar_t root[MAX_PATH + 1];
	if (!GetVolumePathNameW(full_path, root, MAX_PATH + 1)) {
		return false;
	}

	SHQUERYRBINFO info;
	memset(&info, 0, sizeof(info));
	info.cbSize = sizeof(info);
	return SUCCEEDED(SHQueryRecycleBinW(root, &info));
}

Errcode pj_trash_file_to(const char* utf8_path, char* trashed_path, size_t trashed_size)
{
	if (trashed_path != NULL && trashed_size > 0) {
		trashed_path[0] = '\0'; /* the shell does not say where it went */
	}
	if (utf8_path == NULL || utf8_path[0] == '\0') {
		return Err_no_file;
	}

	wchar_t* wide = widen_utf8(utf8_path);
	if (wide == NULL) {
		return Err_file_name_err;
	}

	Errcode err		= Success;
	wchar_t* from	= NULL;
	DWORD full_size = GetFullPathNameW(wide, 0, NULL, NULL);
	if (full_size == 0) {
		err = Err_file_name_err;
		goto done;
	}

	/* SHFileOperationW wants a full path, double-NUL terminated. */
	from = (wchar_t*)calloc((size_t)full_size + 2, sizeof(wchar_t));
	if (from == NULL) {
		err = Err_no_memory;
		goto done;
	}
	if (GetFullPathNameW(wide, full_size + 1, from, NULL) == 0) {
		err = Err_file_name_err;
		goto done;
	}

	if (GetFileAttributesW(from) == INVALID_FILE_ATTRIBUTES) {
		DWORD last = GetLastError();
		err		   = (last == ERROR_ACCESS_DENIED) ? Err_access : Err_no_file;
		goto done;
	}

	/* FOF_ALLOWUNDO quietly deletes outright where there is no Recycle Bin,
	 * so check first and let the caller ask. */
	if (!volume_has_recycle_bin(from)) {
		err = Err_no_trash;
		goto done;
	}

	SHFILEOPSTRUCTW op;
	memset(&op, 0, sizeof(op));
	op.wFunc  = FO_DELETE;
	op.pFrom  = from;
	op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;

	int result = SHFileOperationW(&op);
	if (result != 0) {
		err = (result == ERROR_ACCESS_DENIED || result == 0x78 /* DE_ACCESSDENIEDSRC */)
				  ? Err_access
				  : Err_nogood;
	} else if (op.fAnyOperationsAborted) {
		err = Err_abort;
	}

done:
	free(from);
	free(wide);
	return err;
}

#elif !defined(__APPLE__)

#include "pj_sdl.h"

/* freedesktop.org Trash specification 1.0, home trash only:
 * the file moves into $XDG_DATA_HOME/Trash/files/<name> and its origin is
 * recorded in $XDG_DATA_HOME/Trash/info/<name>.trashinfo.  Files on another
 * filesystem than the home trash cannot be renamed into it; they get
 * Err_no_trash rather than a slow copy. */

#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* mkdir -p for the trash folders, mode 0700 as the spec asks. */
static bool make_dirs(const char* path)
{
	char buf[PATH_MAX];
	size_t len = strlen(path);
	if (len == 0 || len >= sizeof(buf)) {
		return false;
	}
	memcpy(buf, path, len + 1);

	for (char* p = buf + 1; *p != '\0'; ++p) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(buf, 0700) != 0 && errno != EEXIST) {
				return false;
			}
			*p = '/';
		}
	}
	if (mkdir(buf, 0700) != 0 && errno != EEXIST) {
		return false;
	}

	struct stat st;
	return stat(buf, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Find the home trash folder: $XDG_DATA_HOME/Trash, else
 * ~/.local/share/Trash. */
static bool home_trash_dir(char* out, size_t size)
{
	const char* data_home = getenv("XDG_DATA_HOME");
	int n;
	if (data_home != NULL && data_home[0] == '/') {
		n = snprintf(out, size, "%s/Trash", data_home);
	} else {
		const char* home = getenv("HOME");
		if (home == NULL || home[0] == '\0') {
			return false;
		}
		n = snprintf(out, size, "%s/.local/share/Trash", home);
	}
	return n > 0 && (size_t)n < size;
}

/* Percent-encode a path for the Path= key (RFC 2396 style, '/' kept). */
static bool url_escape_path(const char* path, char* out, size_t size)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t o				= 0;

	for (const unsigned char* p = (const unsigned char*)path; *p != '\0'; ++p) {
		unsigned char c = *p;
		bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
					 || strchr("/-_.!~*'()", c) != NULL;
		if (plain) {
			if (o + 1 >= size) {
				return false;
			}
			out[o++] = (char)c;
		} else {
			if (o + 3 >= size) {
				return false;
			}
			out[o++] = '%';
			out[o++] = hex[c >> 4];
			out[o++] = hex[c & 0x0F];
		}
	}
	out[o] = '\0';
	return true;
}

/* Absolute path of utf8_path without resolving a final symlink: the parent
 * folder is resolved, the name is kept. */
static bool absolute_path(const char* utf8_path, char* out, size_t size)
{
	char parent[PATH_MAX];
	const char* slash = strrchr(utf8_path, '/');
	const char* name;

	if (slash == NULL) {
		strcpy(parent, ".");
		name = utf8_path;
	} else if (slash == utf8_path) {
		strcpy(parent, "/");
		name = slash + 1;
	} else {
		size_t len = (size_t)(slash - utf8_path);
		if (len >= sizeof(parent)) {
			return false;
		}
		memcpy(parent, utf8_path, len);
		parent[len] = '\0';
		name		= slash + 1;
	}
	if (name[0] == '\0' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
		return false;
	}

	char resolved[PATH_MAX];
	if (realpath(parent, resolved) == NULL) {
		return false;
	}
	int n = snprintf(out, size, "%s%s%s", resolved, strcmp(resolved, "/") == 0 ? "" : "/", name);
	return n > 0 && (size_t)n < size;
}

/* Reserve a unique name in info/ by creating <name>.trashinfo exclusively.
 * On success trash_name holds the chosen name and *fd the open info file. */
static Errcode reserve_info_file(const char* info_dir,
								 const char* files_dir,
								 const char* name,
								 char* trash_name,
								 size_t trash_name_size,
								 char* info_path,
								 size_t info_path_size,
								 int* fd)
{
	/* Split "stem.ext" so duplicates read "stem.2.ext". */
	const char* dot = strrchr(name, '.');
	size_t stem_len = (dot != NULL && dot != name) ? (size_t)(dot - name) : strlen(name);
	const char* ext = (dot != NULL && dot != name) ? dot : "";

	for (int i = 1; i < 10000; ++i) {
		int n;
		if (i == 1) {
			n = snprintf(trash_name, trash_name_size, "%s", name);
		} else {
			n = snprintf(trash_name, trash_name_size, "%.*s.%d%s", (int)stem_len, name, i, ext);
		}
		if (n <= 0 || (size_t)n >= trash_name_size) {
			return Err_file_name_err;
		}

		n = snprintf(info_path, info_path_size, "%s/%s.trashinfo", info_dir, trash_name);
		if (n <= 0 || (size_t)n >= info_path_size) {
			return Err_file_name_err;
		}

		/* Also skip names already taken in files/ (orphans). */
		char files_path[PATH_MAX];
		n = snprintf(files_path, sizeof(files_path), "%s/%s", files_dir, trash_name);
		if (n <= 0 || (size_t)n >= sizeof(files_path)) {
			return Err_file_name_err;
		}
		struct stat st;
		if (lstat(files_path, &st) == 0) {
			continue;
		}

		*fd = open(info_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		if (*fd >= 0) {
			return Success;
		}
		if (errno != EEXIST) {
			return (errno == EACCES) ? Err_access : Err_create;
		}
	}
	return Err_extant;
}

static bool write_all(int fd, const char* buf, size_t len)
{
	while (len > 0) {
		ssize_t w = write(fd, buf, len);
		if (w < 0) {
			if (errno == EINTR) {
				continue;
			}
			return false;
		}
		buf += w;
		len -= (size_t)w;
	}
	return true;
}

Errcode pj_trash_file_to(const char* utf8_path, char* trashed_path, size_t trashed_size)
{
	if (trashed_path != NULL && trashed_size > 0) {
		trashed_path[0] = '\0';
	}
	if (utf8_path == NULL || utf8_path[0] == '\0') {
		return Err_no_file;
	}

	struct stat src_st;
	if (lstat(utf8_path, &src_st) != 0) {
		return (errno == EACCES) ? Err_access : Err_no_file;
	}

	char abs_path[PATH_MAX];
	if (!absolute_path(utf8_path, abs_path, sizeof(abs_path))) {
		return Err_file_name_err;
	}
	const char* name = strrchr(abs_path, '/') + 1;

	char trash_dir[PATH_MAX];
	char files_dir[PATH_MAX];
	char info_dir[PATH_MAX];
	if (!home_trash_dir(trash_dir, sizeof(trash_dir))
		|| snprintf(files_dir, sizeof(files_dir), "%s/files", trash_dir) >= (int)sizeof(files_dir)
		|| snprintf(info_dir, sizeof(info_dir), "%s/info", trash_dir) >= (int)sizeof(info_dir))
	{
		return Err_no_trash;
	}
	if (!make_dirs(files_dir) || !make_dirs(info_dir)) {
		return Err_no_trash;
	}

	/* A rename cannot cross filesystems. */
	struct stat trash_st;
	if (stat(files_dir, &trash_st) != 0 || trash_st.st_dev != src_st.st_dev) {
		return Err_no_trash;
	}

	char escaped[PATH_MAX * 3];
	if (!url_escape_path(abs_path, escaped, sizeof(escaped))) {
		return Err_file_name_err;
	}

	char trash_name[PATH_MAX];
	char info_path[PATH_MAX];
	int fd	  = -1;
	Errcode err = reserve_info_file(info_dir, files_dir, name, trash_name, sizeof(trash_name),
									info_path, sizeof(info_path), &fd);
	if (err < Success) {
		return err;
	}

	char date[32];
	time_t now = time(NULL);
	struct tm local;
	localtime_r(&now, &local);
	strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &local);

	char header[64];
	int hlen = snprintf(header, sizeof(header), "[Trash Info]\nPath=");
	char footer[64];
	int flen	= snprintf(footer, sizeof(footer), "\nDeletionDate=%s\n", date);
	bool wrote	= write_all(fd, header, (size_t)hlen) && write_all(fd, escaped, strlen(escaped))
				 && write_all(fd, footer, (size_t)flen);
	bool closed = close(fd) == 0;
	if (!wrote || !closed) {
		unlink(info_path);
		return Err_write;
	}

	char dest[PATH_MAX];
	if (snprintf(dest, sizeof(dest), "%s/%s", files_dir, trash_name) >= (int)sizeof(dest)) {
		unlink(info_path);
		return Err_file_name_err;
	}
	if (rename(abs_path, dest) != 0) {
		int e = errno;
		unlink(info_path);
		if (e == EXDEV) {
			return Err_no_trash;
		}
		if (e == ENOENT) {
			return Err_no_file;
		}
		return (e == EACCES || e == EPERM) ? Err_access : Err_nogood;
	}

	if (trashed_path != NULL && strlen(dest) < trashed_size) {
		strcpy(trashed_path, dest);
	}
	return Success;
}

#endif /* platform */

#if !defined(__APPLE__)
Errcode pj_trash_file(const char* utf8_path)
{
	return pj_trash_file_to(utf8_path, NULL, 0);
}
#endif
