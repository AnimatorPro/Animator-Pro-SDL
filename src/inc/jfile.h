#ifndef JFILE_H
#define JFILE_H

#include <stddef.h>

#ifndef STDTYPES_H
#include "stdtypes.h"
#endif

#ifndef FILEPATH_H
#include "filepath.h"
#endif

#ifndef XFILE_H
#include "xfile.h"
#endif

#ifndef FILEMODE_H

/* I'm copying this over from rexlib/inc/filemode.h for now;
 * I don't know how much of the pocorex stuff I'll be supporting
 * in the long run. */

typedef void* Jfile;
/* JFILE_INTERNALS */

#define JNONE NULL /* if open fails this is it */

/* seek parameters */
#define JSEEK_START 0 /* defines for mode parameter to jseek */
#define JSEEK_REL 1
#define JSEEK_END 2

/* Normal MS-DOS open flags for mode parameter to jcreate() and jopen() */
#define JUNDEFINED -1
#define JREADONLY 0
#define JWRITEONLY 1
#define JREADWRITE 2

#endif

/** basic low level dos file calls found in the syslib **/

/* Low-level unbuffered file I/O (from legacy syslib) */
Jfile pj_open(char* path, int mode);
Jfile pj_create(char* path, int mode);
Errcode pj_close(Jfile f);
Errcode pj_closez(Jfile* jf);
long pj_read(Jfile f, void* buf, long size);
long pj_write(Jfile f, void* buf, long size);
long pj_seek(Jfile f, long offset, int mode);
long pj_tell(Jfile f);
Errcode pj_readoset(Jfile f, void* buf, long offset, size_t size);

bool pj_exists(const char* path);
bool pj_folder_exists(const char* path);
Errcode pj_ioerr(void);

void remove_path_name(char* path);
/* Map "=:"/"<:" temp-drive names to real paths in buf; others returned as-is. */
const char* pj_real_path(const char* name, char* buf, size_t size);
Errcode pj_delete(const char* path);
Errcode pj_rename(const char* oldname, const char* newname);
/* Rename over newname if it exists (Windows rename() refuses to). */
Errcode pj_rename_replace(const char* oldname, const char* newname);
Errcode pj_make_dir(const char* path);
/* Call fn with each entry name in dir except "." and "..", until it returns false. */
Errcode pj_dir_each(const char* dir, bool (*fn)(const char* name, void* data), void* data);

#ifdef PRIVATE_CODE

#define MAX_DEVICES 26
int pj_get_devices(UBYTE* devids);

/* device level calls */

Errcode get_dir(char* dir); /* get current directory */
Errcode change_dir(const char* name);

long pj_file_size(const char* path);
Errcode pj_is_fixed(const char* device);
Errcode pj_pathdev_is_fixed(char* path);

Errcode pj_write_zeros(XFILE* xf, LONG oset, ULONG bytes);
Errcode copy_in_file(XFILE* xf, LONG bytes, LONG soff, LONG doff);
Errcode pj_copydata(XFILE* src, XFILE* dst, size_t size);

/* Size of block of memory used during copy file */
#define PJ_COPY_FILE_BLOCK (32 * 1024L)

extern Errcode pj_copyfile(const char* src, const char* dst);
/* Like pj_copyfile, but shares the data blocks (copy on write) where the
 * filesystem can: APFS, btrfs, XFS.  Falls back to a byte copy. */
extern Errcode pj_clonefile(const char* src, const char* dst);
/* Make dst a second name for src (a hard link); falls back to
 * pj_clonefile.  Only for files nothing writes in place afterwards. */
extern Errcode pj_linkfile(const char* src, const char* dst);

extern Errcode pj_cpfile(const char* src, const char* dst, Errcode* opt_errfile);

/* Test hooks that force file operations to fail.  Each counter, when > 0,
 * counts down on every call of its kind; the call that takes it to 0 fails.
 *  pj_fault_copy: a pj_cpfile/pj_clonefile copy gets a read error after part
 *                 of the data (pj_clonefile does not clone while it is set).
 *  pj_fault_rename: pj_rename fails; < 0 makes every call fail.
 * pj_fault_open_read, while set, makes every read-only open of that file
 * fail. */
extern int pj_fault_copy;
extern int pj_fault_rename;
extern const char* pj_fault_open_read;

extern Errcode pj_copydata_oset(XFILE* src, XFILE* dst, LONG soset, LONG doset, size_t size);

Errcode pj_insert_space(XFILE* xf, LONG offset, LONG gapsize);

Errcode read_gulp(const char* name, void* buf, long size);
Errcode write_gulp(const char* name, void* buf, long size);

struct fndata;

/* set the 'DTA' area for directory search */
extern void pj_dset_dta(struct fndata* fn);
extern bool pj_dfirst(char* pattern, int attributes);
extern bool pj_dnext(void);

/* PRIVATE_CODE */ #endif

extern void init_stdfiles(void);
extern void cleanup_lfiles(void);

#endif
