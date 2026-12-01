/* op_file.c - objpaint.poe: file access and path resolution.  See op_file.h. */
#include "op_file.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <io.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

int op_file_fault_write;

/*----------------------------------------------------------------------------
 * Opening files with UTF-8 names
 *--------------------------------------------------------------------------*/

#ifdef _WIN32
/* malloc'd UTF-16 copy of a UTF-8 string, NULL on failure. */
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

static FILE* open_utf8(const char* path, const char* mode)
{
	wchar_t* wpath = widen(path);
	wchar_t* wmode = widen(mode);
	FILE* f = NULL;

	if (wpath != NULL && wmode != NULL) {
		f = _wfopen(wpath, wmode);
	}
	free(wpath);
	free(wmode);
	return f;
}

/* -1 nothing there, 0 a file, 1 a directory. */
static int path_kind(const char* path)
{
	wchar_t* w = widen(path);
	DWORD attr;

	if (w == NULL) {
		return -1;
	}
	attr = GetFileAttributesW(w);
	free(w);
	if (attr == INVALID_FILE_ATTRIBUTES) {
		return -1;
	}
	return (attr & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
}
#else
static FILE* open_utf8(const char* path, const char* mode)
{
	return fopen(path, mode);
}

static int path_kind(const char* path)
{
	struct stat st;

	if (stat(path, &st) != 0) {
		return -1;
	}
	if (S_ISDIR(st.st_mode)) {
		return 1;
	}
	return S_ISREG(st.st_mode) ? 0 : -1;
}
#endif

Errcode op_file_read(const char* path, size_t max_size, char** data, size_t* size)
{
	FILE* f;
	char* buf = NULL;
	size_t cap = 0;
	size_t len = 0;
	Errcode err = Success;

	*data = NULL;
	*size = 0;
	if (max_size > SIZE_MAX - 2) {
		max_size = SIZE_MAX - 2;
	}
	if (path == NULL || path[0] == '\0' || path_kind(path) != 0) {
		return Err_no_file;
	}
	f = open_utf8(path, "rb");
	if (f == NULL) {
		return Err_no_file;
	}
	for (;;) {
		size_t got;

		if (cap - len < 2) {
			/* Grow up to max_size + 2: room for one byte too many, and the NUL. */
			size_t limit = max_size + 2;
			size_t ncap = cap == 0 ? 65536 : (cap > SIZE_MAX / 2 ? limit : cap * 2);
			char* nbuf;

			if (ncap > limit) {
				ncap = limit;
			}
			if (ncap <= cap) {
				err = Err_too_big;
				break;
			}
			nbuf = (char*)realloc(buf, ncap);
			if (nbuf == NULL) {
				err = Err_no_memory;
				break;
			}
			buf = nbuf;
			cap = ncap;
		}
		got = fread(buf + len, 1, cap - len - 1, f);
		len += got;
		if (len > max_size) {
			err = Err_too_big;
			break;
		}
		if (got == 0) {
			if (ferror(f)) {
				err = Err_read;
			}
			break;
		}
	}
	fclose(f);
	if (err < Success) {
		free(buf);
		return err;
	}
	if (buf == NULL) {
		buf = (char*)malloc(1);
		if (buf == NULL) {
			return Err_no_memory;
		}
	}
	buf[len] = '\0';
	*data = buf;
	*size = len;
	return Success;
}

Errcode op_file_read_head(const char* path, size_t max_size, char** data, size_t* size,
						  bool* whole)
{
	FILE* f;
	char* buf;
	size_t len;
	int extra;

	*data = NULL;
	*size = 0;
	*whole = false;
	if (max_size > SIZE_MAX - 1) {
		max_size = SIZE_MAX - 1;
	}
	if (path == NULL || path[0] == '\0' || path_kind(path) != 0) {
		return Err_no_file;
	}
	f = open_utf8(path, "rb");
	if (f == NULL) {
		return Err_no_file;
	}
	buf = (char*)malloc(max_size + 1);
	if (buf == NULL) {
		fclose(f);
		return Err_no_memory;
	}
	len = fread(buf, 1, max_size, f);
	if (len < max_size) {
		if (ferror(f)) {
			fclose(f);
			free(buf);
			return Err_read;
		}
		*whole = true;
	} else {
		extra = fgetc(f);
		*whole = extra == EOF && !ferror(f);
	}
	fclose(f);
	buf[len] = '\0';
	*data = buf;
	*size = len;
	return Success;
}

/* An Errcode for a failed open or write, from errno. */
static Errcode errno_code(Errcode otherwise)
{
	switch (errno) {
		case ENOENT:
		case ENOTDIR:
			return Err_no_path;
		case EACCES:
		case EPERM:
		case EROFS:
			return Err_access;
		case ENOSPC:
			return Err_no_space;
		default:
			return otherwise;
	}
}

#ifdef _WIN32
static Errcode win_code(Errcode otherwise)
{
	switch (GetLastError()) {
		case ERROR_FILE_NOT_FOUND:
			return Err_no_file;
		case ERROR_PATH_NOT_FOUND:
			return Err_no_path;
		case ERROR_ACCESS_DENIED:
		case ERROR_SHARING_VIOLATION:
		case ERROR_WRITE_PROTECT:
			return Err_access;
		case ERROR_DISK_FULL:
		case ERROR_HANDLE_DISK_FULL:
			return Err_no_space;
		default:
			return otherwise;
	}
}
#endif

/* Write data to f and flush it to the disk. */
static Errcode write_all(FILE* f, const void* data, size_t size)
{
	size_t first = size;

	if (op_file_fault_write > 0 && --op_file_fault_write == 0) {
		/* as a full disk: part of the data lands, then the write fails */
		first = size / 2;
		if (first > 0 && fwrite(data, 1, first, f) != first) {
			return errno_code(Err_write);
		}
		return Err_no_space;
	}
	if (size > 0 && fwrite(data, 1, size, f) != size) {
		return errno_code(Err_write);
	}
	if (fflush(f) != 0) {
		return errno_code(Err_write);
	}
#ifdef _WIN32
	if (_commit(_fileno(f)) != 0) {
		return errno_code(Err_write);
	}
#else
	if (fsync(fileno(f)) != 0 && errno != EINVAL) {
		return errno_code(Err_write);
	}
#endif
	return Success;
}

Errcode op_file_write(const char* path, const void* data, size_t size)
{
	FILE* f;
	char* tmp;
	size_t n;
	Errcode err;

	if (path == NULL || path[0] == '\0' || (size > 0 && data == NULL)) {
		return Err_no_file;
	}
	n = strlen(path);
	tmp = (char*)malloc(n + sizeof(OP_FILE_TEMP_SUFFIX));
	if (tmp == NULL) {
		return Err_no_memory;
	}
	memcpy(tmp, path, n);
	memcpy(tmp + n, OP_FILE_TEMP_SUFFIX, sizeof(OP_FILE_TEMP_SUFFIX));
	errno = 0;
	f = open_utf8(tmp, "wb");
	if (f == NULL) {
		err = errno_code(Err_create);
		free(tmp);
		return err;
	}
	err = write_all(f, data, size);
	if (fclose(f) != 0 && err == Success) {
		err = errno_code(Err_write);
	}
	if (err == Success) {
		err = op_file_replace(tmp, path);
	}
	if (err < Success) {
		op_file_remove(tmp);
	}
	free(tmp);
	return err;
}

Errcode op_file_replace(const char* from, const char* to)
{
	if (from == NULL || to == NULL || from[0] == '\0' || to[0] == '\0') {
		return Err_no_file;
	}
#ifdef _WIN32
	{
		wchar_t* wfrom = widen(from);
		wchar_t* wto = widen(to);
		Errcode err = Success;

		if (wfrom == NULL || wto == NULL) {
			err = Err_no_file;
		} else if (!MoveFileExW(wfrom, wto, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
			err = win_code(Err_write);
		}
		free(wfrom);
		free(wto);
		return err;
	}
#else
	{
		struct stat st;

		if (path_kind(from) != 0) {
			return Err_no_file;
		}
		/* the file replaced keeps its permissions */
		if (stat(to, &st) == 0 && S_ISREG(st.st_mode)) {
			chmod(from, st.st_mode & 07777);
		}
		if (rename(from, to) != 0) {
			return errno_code(Err_write);
		}
		return Success;
	}
#endif
}

Errcode op_file_remove(const char* path)
{
	if (path == NULL || path[0] == '\0' || path_kind(path) != 0) {
		return Err_no_file;
	}
#ifdef _WIN32
	{
		wchar_t* w = widen(path);
		Errcode err = Success;

		if (w == NULL) {
			return Err_no_file;
		}
		if (!DeleteFileW(w)) {
			err = win_code(Err_access);
		}
		free(w);
		return err;
	}
#else
	return unlink(path) == 0 ? Success : errno_code(Err_access);
#endif
}

bool op_file_exists(const char* path)
{
	return path != NULL && path[0] != '\0' && path_kind(path) == 0;
}

bool op_dir_exists(const char* path)
{
	return path != NULL && path[0] != '\0' && path_kind(path) == 1;
}

/*----------------------------------------------------------------------------
 * Directory scan
 *--------------------------------------------------------------------------*/

static int lower_ascii(int c)
{
	return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static bool eq_ci(const char* a, const char* b)
{
	while (*a != '\0' && *b != '\0') {
		if (lower_ascii((unsigned char)*a) != lower_ascii((unsigned char)*b)) {
			return false;
		}
		a++;
		b++;
	}
	return *a == *b;
}

/* Keep a candidate entry name; an exact match ends the scan. */
static bool consider(const char* entry, const char* name, char* out, size_t out_size, bool* found)
{
	size_t n = strlen(entry);

	if (n >= out_size || !eq_ci(entry, name)) {
		return false;
	}
	if (!*found || strcmp(entry, name) == 0) {
		memcpy(out, entry, n + 1);
		*found = true;
	}
	return strcmp(entry, name) == 0;
}

bool op_dir_find_ci(const char* dir, const char* name, char* out, size_t out_size)
{
	bool found = false;

	if (dir == NULL || name == NULL || name[0] == '\0' || out == NULL || out_size == 0) {
		return false;
	}
	if (dir[0] == '\0') {
		dir = ".";
	}
#ifdef _WIN32
	{
		char* pattern;
		wchar_t* wpattern;
		WIN32_FIND_DATAW fd;
		HANDLE h;
		size_t dl = strlen(dir);

		pattern = (char*)malloc(dl + 3);
		if (pattern == NULL) {
			return false;
		}
		memcpy(pattern, dir, dl);
		memcpy(pattern + dl, "/*", 3);
		wpattern = widen(pattern);
		free(pattern);
		if (wpattern == NULL) {
			return false;
		}
		h = FindFirstFileW(wpattern, &fd);
		free(wpattern);
		if (h == INVALID_HANDLE_VALUE) {
			return false;
		}
		do {
			char entry[1024];
			int n = WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, entry, (int)sizeof(entry),
										NULL, NULL);

			if (n > 0 && consider(entry, name, out, out_size, &found)) {
				break;
			}
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
#else
	{
		DIR* d = opendir(dir);
		struct dirent* e;

		if (d == NULL) {
			return false;
		}
		while ((e = readdir(d)) != NULL) {
			if (consider(e->d_name, name, out, out_size, &found)) {
				break;
			}
		}
		closedir(d);
	}
#endif
	return found;
}

/*----------------------------------------------------------------------------
 * Paths
 *--------------------------------------------------------------------------*/

static char* dup_n(const char* s, size_t n)
{
	char* r = (char*)malloc(n + 1);

	if (r != NULL) {
		memcpy(r, s, n);
		r[n] = '\0';
	}
	return r;
}

/* Length of the root of a '/'-separated path: "/", "//", "C:/", "C:" or 0. */
static size_t root_len(const char* p)
{
	if (p[0] == '/' && p[1] == '/') {
		return 2;
	}
	if (p[0] == '/') {
		return 1;
	}
	if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':') {
		return p[2] == '/' ? 3 : 2;
	}
	return 0;
}

char* op_path_normalize(const char* path)
{
	size_t n = strlen(path);
	char* out = (char*)malloc(n + 2);
	size_t root;
	size_t o;
	size_t i;
	size_t keep_up = 0; /* leading ".." components that cannot fold */

	if (out == NULL) {
		return NULL;
	}
	for (i = 0; i <= n; i++) {
		out[i] = path[i] == '\\' ? '/' : path[i];
	}
	root = root_len(out);
	o = root;
	i = root;
	while (i < n) {
		size_t start;
		size_t len;

		while (i < n && out[i] == '/') {
			i++;
		}
		start = i;
		while (i < n && out[i] != '/') {
			i++;
		}
		len = i - start;
		if (len == 0 || (len == 1 && out[start] == '.')) {
			continue;
		}
		if (len == 2 && out[start] == '.' && out[start + 1] == '.') {
			if (o > root + keep_up * 3) {
				/* drop the last component written */
				while (o > root && out[o - 1] != '/') {
					o--;
				}
				if (o > root) {
					o--; /* the separator before it */
				}
				continue;
			}
			if (root > 0) {
				continue; /* ".." above the root stays at the root */
			}
			keep_up++;
		}
		if (o > root) {
			out[o++] = '/';
		}
		memmove(out + o, out + start, len);
		o += len;
	}
	out[o] = '\0';
	return out;
}

bool op_path_is_absolute(const char* path)
{
	if (path[0] == '/' || path[0] == '\\') {
		return true;
	}
	return root_len(path) == 3 || (root_len(path) == 2 && path[2] == '\\');
}

const char* op_path_base(const char* path)
{
	const char* b = path;
	const char* p;

	for (p = path; *p != '\0'; p++) {
		if (*p == '/' || *p == '\\' || (p == path + 1 && *p == ':')) {
			b = p + 1;
		}
	}
	return b;
}

char* op_path_dir(const char* path)
{
	const char* base = op_path_base(path);
	size_t n = (size_t)(base - path);

	while (n > 0 && (path[n - 1] == '/' || path[n - 1] == '\\')) {
		n--;
	}
	if (n == 0) {
		if (base != path) {
			return dup_n(path, 1); /* "/x" -> "/" */
		}
		return dup_n(".", 1);
	}
	if (n == 2 && path[1] == ':') {
		return dup_n(path, 3 <= (size_t)(base - path) ? 3 : 2); /* "C:/" */
	}
	return dup_n(path, n);
}

#if defined(_WIN32) || defined(__APPLE__)
#define PATH_CASE_FOLDS 1
#else
#define PATH_CASE_FOLDS 0
#endif

/* n bytes of a and b are the same path text. */
static bool path_chars_eq(const char* a, const char* b, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		int ca = (unsigned char)a[i];
		int cb = (unsigned char)b[i];

		if (PATH_CASE_FOLDS) {
			ca = lower_ascii(ca);
			cb = lower_ascii(cb);
		}
		if (ca != cb) {
			return false;
		}
	}
	return true;
}

bool op_path_eq(const char* a, const char* b)
{
	char* na;
	char* nb;
	bool eq = false;

	if (a == NULL || b == NULL) {
		return false;
	}
	na = op_path_normalize(a);
	nb = op_path_normalize(b);
	if (na != NULL && nb != NULL) {
		eq = strlen(na) == strlen(nb) && path_chars_eq(na, nb, strlen(na));
	}
	free(na);
	free(nb);
	return eq;
}

char* op_path_relative(const char* base_dir, const char* path)
{
	char* base = op_path_normalize(base_dir != NULL ? base_dir : "");
	char* norm = op_path_normalize(path);
	char* rel = NULL;
	size_t bl;

	if (base == NULL || norm == NULL) {
		free(base);
		free(norm);
		return NULL;
	}
	bl = strlen(base);
	if (bl == 0) {
		/* relative to the current directory: a relative path stays */
		rel = norm;
		norm = NULL;
	} else if (strlen(norm) > bl && path_chars_eq(base, norm, bl) &&
			   (norm[bl] == '/' || base[bl - 1] == '/')) {
		rel = dup_n(norm + bl + (norm[bl] == '/'), strlen(norm + bl + (norm[bl] == '/')));
	} else if (!op_path_is_absolute(base) && !op_path_is_absolute(norm)) {
		/* both relative: climb out of base to the part they share */
		size_t common = 0; /* length of the shared leading components */
		size_t i, ups = 0, rest, o = 0;
		const char* tail;

		size_t nl = strlen(norm);

		for (i = 1; i <= bl && i <= nl; i++) {
			if ((i == bl || base[i] == '/') && (norm[i] == '/' || norm[i] == '\0') &&
				path_chars_eq(base, norm, i)) {
				common = i;
			}
		}
		if (common < bl) {
			ups = 1;
			for (i = common + 1; i < bl; i++) {
				ups += base[i] == '/';
			}
		}
		tail = norm + common + (norm[common] == '/');
		rest = strlen(tail);
		rel = (char*)malloc(ups * 3 + rest + 2);
		if (rel != NULL) {
			for (i = 0; i < ups; i++) {
				memcpy(rel + o, "../", 3);
				o += 3;
			}
			memcpy(rel + o, tail, rest + 1);
			if (rest == 0 && o > 0) {
				rel[o - 1] = '\0';
			}
		}
	} else {
		rel = norm;
		norm = NULL;
	}
	free(base);
	free(norm);
	return rel;
}

char* op_path_join(const char* dir, const char* rel)
{
	size_t dl;
	size_t rl;
	char* joined;
	char* r;

	if (op_path_is_absolute(rel) || dir == NULL || dir[0] == '\0' ||
		(dir[0] == '.' && dir[1] == '\0')) {
		return op_path_normalize(rel);
	}
	dl = strlen(dir);
	rl = strlen(rel);
	if (dl > SIZE_MAX - rl - 2) {
		return NULL;
	}
	joined = (char*)malloc(dl + rl + 2);
	if (joined == NULL) {
		return NULL;
	}
	memcpy(joined, dir, dl);
	joined[dl] = '/';
	memcpy(joined + dl + 1, rel, rl + 1);
	r = op_path_normalize(joined);
	free(joined);
	return r;
}

/* Walk the components of rel (normalised, relative) under the existing
 * directory dir, matching each one ignoring case.  malloc'd path of an
 * existing file, or NULL. */
static char* resolve_ci_under(const char* dir, const char* rel)
{
	char* cur = dup_n(dir, strlen(dir));
	const char* p = rel;

	while (cur != NULL && *p != '\0') {
		const char* slash = strchr(p, '/');
		size_t len = slash != NULL ? (size_t)(slash - p) : strlen(p);
		char comp[1024];
		char found[1024];
		char* next;

		if (len == 0 || len >= sizeof(comp)) {
			break;
		}
		memcpy(comp, p, len);
		comp[len] = '\0';
		if (strcmp(comp, "..") == 0) {
			strcpy(found, comp);
		} else if (!op_dir_find_ci(cur, comp, found, sizeof(found))) {
			break;
		}
		next = op_path_join(cur, found);
		free(cur);
		cur = next;
		p += len;
		if (*p == '/') {
			p++;
		}
		if (*p == '\0') {
			if (cur != NULL && op_file_exists(cur)) {
				return cur;
			}
			break;
		}
	}
	free(cur);
	return NULL;
}

char* op_path_resolve(const char* base_dir, const char* ref)
{
	char* norm;
	char* cand;
	const char* base;

	if (ref == NULL || ref[0] == '\0') {
		return NULL;
	}
	if (base_dir == NULL || base_dir[0] == '\0') {
		base_dir = ".";
	}
	norm = op_path_normalize(ref);
	if (norm == NULL) {
		return NULL;
	}
	cand = op_path_join(base_dir, norm);
	if (cand != NULL && op_file_exists(cand)) {
		free(norm);
		return cand;
	}
	free(cand);
	cand = NULL;
	/* Case-insensitive, component by component. */
	if (op_path_is_absolute(norm)) {
		size_t root = root_len(norm);
		char* root_dir = dup_n(norm, root);

		if (root_dir != NULL && root < strlen(norm)) {
			cand = resolve_ci_under(root_dir, norm + root);
		}
		free(root_dir);
	} else {
		cand = resolve_ci_under(base_dir, norm);
	}
	/* The file name alone beside the referring file: maps written with the
	 * author's absolute paths, or with a folder that was flattened. */
	base = op_path_base(norm);
	if (cand == NULL && base[0] != '\0' && base != norm) {
		cand = resolve_ci_under(base_dir, base);
	}
	free(norm);
	return cand;
}
