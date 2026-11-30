/* jfcpfile.c */

#include "jimk.h"
#include "errcodes.h"
#include "jfile.h"
#include "memory.h"
#include "xfile.h"

#include <fcntl.h>
#include <stdio.h>
#if defined(__APPLE__)
#include <sys/clonefile.h>
#include <unistd.h>
#elif defined(__linux__)
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <unistd.h>
#elif defined(_WIN32)
__declspec(dllimport) int __stdcall CreateHardLinkA(const char* new_name, const char* existing,
													void* security);
#else
#include <unistd.h>
#endif

int pj_fault_copy;

/* Is this the copy pj_fault_copy fails? */
static bool cpfile_fault_now(void)
{
	return pj_fault_copy > 0 && --pj_fault_copy == 0;
}

/* Function: pj_cpfile
 *
 *  Copy a file.
 *
 *  opt_errfile is set to Success if the file is copied successfully,
 *  Err_read if an error occurred while reading from src, or
 *  Err_write if an error occurred while writing to dst.  A failed copy
 *  leaves no dst behind.
 */
Errcode pj_cpfile(const char* src, const char* dst, Errcode* opt_errfile)
{
	Errcode err;
	Errcode which = Success;
	XFILE* s = NULL;
	XFILE* d = NULL;
	size_t size;
	char sbuf[256]; /* stack buffer */
	char* buf = sbuf;
	size_t blocksize;
	bool fault;
	bool made_dst = false;

	if (!pj_assert(src != NULL)) {
		return Err_bad_input;
	}
	if (!pj_assert(dst != NULL)) {
		return Err_bad_input;
	}
	fault = cpfile_fault_now();

	err = xffopen(src, &s, XREADONLY);
	if (err < Success) {
		which = Err_read;
		goto cleanup;
	}

	err = xffopen(dst, &d, XWRITEONLY);
	if (err < Success) {
		which = Err_write;
		goto cleanup;
	}
	made_dst = true;

	blocksize = PJ_COPY_FILE_BLOCK;
	buf = pj_malloc(blocksize);
	if (buf == NULL) {
		blocksize = sizeof(sbuf);
		buf = sbuf;
	}

	for (;;) {
		size = xfread(buf, 1, blocksize, s);
		if (fault) {
			size /= 2; /* a read error part way through */
		}

		err = xffwrite(d, buf, size);
		if (err < Success) {
			which = Err_write;
			goto cleanup;
		}

		if (size < blocksize) {
			/* a short read is the end of the file only if nothing failed */
			if (fault || xferror(s)) {
				err = Err_read;
				which = Err_read;
				goto cleanup;
			}
			break;
		}
	}

	err = xffclose(&d);
	if (err < Success) {
		which = Err_write;
	}

cleanup:
	if (s != NULL) {
		xffclose(&s);
	}

	if (d != NULL) {
		xffclose(&d);
	}

	if (err < Success && made_dst) {
		pj_delete(dst); /* no partial copy */
	}

	if (buf != sbuf) {
		pj_free(buf);
	}

	if (opt_errfile != NULL) {
		*opt_errfile = which;
	}
	return err;
}

/* Function: pj_copyfile
 *
 *  Copy a file.  Report errors except for source file not existing.
 */
Errcode pj_copyfile(const char* src, const char* dst)
{
	Errcode err;
	Errcode errfile;

	if (!pj_assert(src != NULL)) {
		return Err_bad_input;
	}
	if (!pj_assert(dst != NULL)) {
		return Err_bad_input;
	}

	err = pj_cpfile(src, dst, &errfile);
	if (err < Success && err != Err_no_file) {
		err = errline(err, "%s", (errfile == Err_read) ? src : dst);
	}

	return err;
}

/* Function: pj_clonefile
 *
 *  Copy a file, sharing its blocks with the source where the filesystem
 *  supports it, so a large file costs no time or space until one side is
 *  written.  Falls back to pj_copyfile.
 */
Errcode pj_clonefile(const char* src, const char* dst)
{
#if defined(__APPLE__) || (defined(__linux__) && defined(FICLONE))
	char real_src[PATH_MAX * 2];
	char real_dst[PATH_MAX * 2];
	const char* s;
	const char* d;
#endif

	if (!pj_assert(src != NULL) || !pj_assert(dst != NULL)) {
		return Err_bad_input;
	}
#if defined(__APPLE__) || (defined(__linux__) && defined(FICLONE))
	s = pj_real_path(src, real_src, sizeof(real_src));
	d = pj_real_path(dst, real_dst, sizeof(real_dst));
#endif
	if (pj_fault_copy > 0) {
		return pj_copyfile(src, dst);
	}
#if defined(__APPLE__)
	unlink(d);
	if (clonefile(s, d, 0) == 0) {
		return Success;
	}
#elif defined(__linux__) && defined(FICLONE)
	{
		int in = open(s, O_RDONLY);

		if (in >= 0) {
			int out = open(d, O_WRONLY | O_CREAT | O_TRUNC, 0666);

			if (out >= 0) {
				int r = ioctl(out, FICLONE, in);

				close(out);
				if (r == 0) {
					close(in);
					return Success;
				}
				unlink(d);
			}
			close(in);
		}
	}
#endif
	return pj_copyfile(src, dst);
}

/* Function: pj_linkfile
 *
 *  Give src a second name, dst (a hard link), so both share one copy of the
 *  data.  Writing to either changes both, so use it only for files that are
 *  never written in place.  Falls back to pj_clonefile.
 */
Errcode pj_linkfile(const char* src, const char* dst)
{
	char real_src[PATH_MAX * 2];
	char real_dst[PATH_MAX * 2];
	const char* s;
	const char* d;

	if (!pj_assert(src != NULL) || !pj_assert(dst != NULL)) {
		return Err_bad_input;
	}
	s = pj_real_path(src, real_src, sizeof(real_src));
	d = pj_real_path(dst, real_dst, sizeof(real_dst));
	pj_delete(dst);
#if defined(_WIN32)
	if (CreateHardLinkA(d, s, NULL)) {
		return Success;
	}
#else
	if (link(s, d) == 0) {
		return Success;
	}
#endif
	return pj_clonefile(src, dst);
}
