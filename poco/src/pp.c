/*****************************************************************************
 *
 * pp.c - C preprocessor.
 *
 *	08/25/90	(Ian)
 *				Changed all occurances of freemem() and gentle_freemem() to
 *				po_freemem() and poc_gentle_freemem().
 *	09/05/90	(Ian)
 *				Rewrote the prep_line() routine, and added a few support
 *				routines for it, including pp_define().
 *				Also, added support for #error, and made #line a see-and-
 *				ignore directive.
 *	09/06/90	(Ian)
 *				Added support for ANSI builtin macros (__TIME__, etc).
 *				Also added __POCO__ and NULL.  NULL is a strange case: it's
 *				not really a macro, and we don't substitute anything for it,
 *				but by having it defined as TSFL_ISBUILTIN, we ensure that a
 *				user can't #undef or redefine it (which would break Poco.)
 *	09/07/90	(Ian)
 *				Added support for #if.
 *	09/08/90	(Ian)
 *				Added support for #elif, extra #if/#elif/#else error checking.
 *	09/19/90	(Ian)
 *				Fixed a bug where a number such as 0x80 could get mistaken
 *				for a #defined symbol with the name x80 during expansion.
 *				Fixed a bug in pp_define() which was causing a symbol with
 *				a null value to contain garbage (eg, #define xyz\n wasn't
 *				always working right.)
 *	10/02/90	(Ian)
 *				Fixed bug in detecting EOF inside conditional.	We used to
 *				complain if we were out_of_it when EOF was detected.  Now we
 *				complain when ifdef_stack is not NULL at EOF, since this is
 *				the acurate indicator of whether #endif's are still needed.
 *	10/05/90	(Ian)
 *				Converted sprintf/pp_say_fatal pairs to pp_say_fatal w/formatting.
 *	10/21/90	(Ian)
 *				Added logic to po_pp_next_line() to get a line from the library
 *				protos if such is available, or from the input stream if not.
 *				See comment block for po_pp_next_line() for more details.
 *	10/25/90	(Ian)
 *				Added pp_pragma() routine, and new_file_stack_entry() routine,
 *				plus converted things so that the File_stack structure is
 *				shared by both files and builtin libraries.  Added pragma
 *				keywords 'macrosub' and 'nomacrosub', and logic in the
 *				pp_next_line() routine to feed lines to the macro substitutor
 *				or not, accordingly (basically rewrote pp_next_line()). Also,
 *				added handling of #pragma poco library <libname>, but we
 *				still need a function on the pj side to load libraries for us.
 *	10/28/90	(Ian)
 *				Added #pragma echo command, only when DEVELOPMENT is defined,
 *				so that our test/verification programs can talk to us.
 *	10/30/90	(Ian)
 *				Fixed a glitch in prev_file_stack() that was causing spurious
 *				EOF in #if errors.
 *	12/12/90	(Ian)
 *				Changed syntax of #pragma echo to #pragma poco echo. It still
 *				only works if DEVELOPMENT is #define'd.
 *				Also, removed 'strlwr()' call at head of #pragma handling
 *				routine; for echo, we don't want to lowercase the whole line
 *				because it screws our autotesting rexx program (besides, it
 *				just wasn't a smart thing to do.)  Now the stricmp() case-
 *				insensitive compare function is used to check the keywords,
 *				and the non-keyword part of the line is left alone.
 *	12/14/90	(Ian)
 *				Added #pragma poco stacksize NNNN.
 *	02/07/91	(Ian)
 *				Added new builtin macros:
 *					Array_els()
 *					PATH_SIZE
 *	03/20/91	(Ian)
 *				Changed logic for searching for #include files so that it can
 *				also be used for searching for library (poe) files.  Also,
 *				our host now passes in pathnames which include the trailing
 *				backslash.	As a side effect, this fixed a (previously
 *				unrealized) bug in which a #include with a mega-long filename
 *				would have overwritten the stack and crashed us.
 *	04/03/91	(Ian)
 *				Fixed bug in pp_count_qstring and pp_copy_qstring that would
 *				cause a glitch on a string such as "\\", the 2nd backslash
 *				would be seen (incorrectly) as escaping the string delimiter.
 *	04/14/91	(Peter)
 *				Re did pp_pragma() to handle more complex syntax and added an
 *				optional id_string to the #pragma library entry. renamed
 *				pp_chop_filename() to pp_chop_string() and added arg optionally
 *				to allow "<>" delimiters for include names.
 *	05/01/91	(Ian)
 *				Added code to handle #pragma poco eof.	When this pragma
 *				is encountered, we pretend we found the normal EOF at that
 *				point.	This allows massive comment blocks at the end of a
 *				program with absolutely no compile-time performance hit.
 *	08/17/92	(Ian)
 *				Changed pp_say_fatal() so that it sets the new global error
 *				line number (in the pcb) to the preprocessor's idea of the
 *				current line number.  This makes reporting of errors in
 *				preprocessing report the correct line number, since otherwise
 *				the line number comes from "the current token", a concept that
 *				means nothing when handling preprocessor statements.
 *	09/14/92	(Ian)
 *				Fixed pp_say_fatal() to check for t.file_stack being NULL.
 ****************************************************************************/

#include "filepath.h"
#include "linklist.h"
#include "poco_internal.h"
#include "chopper.h"
#include "pocmemry.h"
#include "pocoface.h"
#include "pp.h"
#include "ppeval.h"
#include "stdtypes.h"
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h> /* getcwd */
#include "poco_windows.h"
#else
#include <unistd.h>
#include <limits.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

/*----------------------------------------------------------------------------
 * Some macros...
 *--------------------------------------------------------------------------*/

#ifndef iscsymf
#define iscsymf(x) (isalpha(x) || (x) == '_')
#endif

#ifndef iscsym
#define iscsym(x) (isalnum(x) || (x) == '_')
#endif

#define TOKEN_MAX SZTOKE
#ifndef LINE_MAX
#define LINE_MAX SZTOKE
#endif
#define MAX_MACRO_PARMS 32
#define RECURSE_LIMIT 10000
#define free_string(s) \
	if (s != NULL) po_freemem(s)

/*----------------------------------------------------------------------------
 * error message literals...
 *--------------------------------------------------------------------------*/


static const char recurse_detected[] = "infinite loop detected during macro substitution";

static const char macro_overflow[] = "buffer size exceeded during macro expansion";
static const char macro_oneline[] = "end of line found before end of parameters for macro";
static const char macro_parmexceed[] = "maximum number of macro parameters exceeded";
static const char macro_name[] = "name of macro";
static const char macro_expect_name[] = "expecting name of macro";
static const char macro_parmname[] = "name of macro parameter";
static const char macro_needparm[] = "expecting parameter(s) for macro %s";
static const char macro_redefined[] = "macro redefined with non-identical value";
static const char macro_builtin[] = "a builtin macro cannot be un-defined";
static const char macro_toomany[] = "too many";
static const char macro_toofew[] = "not enough";
static const char macro_parmcount[] = "%s parameters for macro %s";
static const char comma_or_rparen[] = "comma or )";

static const char incl_name_missing[] = "missing or malformed name of file for #include";
static const char incl_open[] = "can't open source file %s";

static const char pragma_unknown[] = "'%s' is not a valid poco pragma";
static const char lib_name_missing[] = "missing or malformed filename for library pragma";
static const char use_name_missing[] = "missing or malformed filename for use pragma";
static const char native_arg_bad[] = "'#pragma poco native' expects 'begin' or 'end'";
static const char native_already_open[] =
	"'#pragma poco native begin' inside an open native region";
static const char native_not_open[] = "'#pragma poco native end' without a matching 'begin'";
static const char native_unterminated[] = "'#pragma poco native begin' without a matching 'end'";
static const char lib_cant_find[] = "can't find POE library module %s";
static const char lib_open_failed[] = "can't load POE library module %s";
static const char stksz_value_bad[] = "stacksize value must be in kbytes, between 4 and 64";
static const char unexpected_tok[] = "Unexpected \"%s\"";
static const char unexpected_eol[] = "Unexpected end of line.";
static const char if_defined_syntax[] = "syntax error in '#if defined' statement";

static const char ppcmd_unknown[] = "unknown preprocessor command '%s'";

static const char forced_fatal[] = "fatal error forced by #error directive...";

static const char else_unmatched[] = "#else/#elif without preceeding #if/#ifdef";
static const char endif_unmatched[] = "#endif without preceeding #if/#ifdef";
static const char else_multiple[] = "only one #else is allowed per #if/#ifdef";
static const char elif_after_else[] = "#elif cannot follow a #else directive";

static const char eof_in_conditional[] = "EOF inside #if/#ifdef";
static const char eol_in_conditional[] = "end of library prototypes inside #if/#ifdef";

/*****************************************************************************
 * complain about something and die.
 * this is used by all parts of the preprocessor, instead of calling
 * po_say_fatal() directly.  this lets us set the error line number to the
 * proper line, instead of taking it from curtoken.
 ****************************************************************************/
void pp_say_fatal(Poco_cb* pcb, const char* fmt, ...)
{
	char sbuf[512];
	va_list args;

	if (pcb->compile_aborted) {
		return; /* only the first error is reported (po_say_fatal) */
	}

	va_start(args, fmt);
	vsprintf(sbuf, fmt, args);
	va_end(args);

	if (pcb->t.file_stack != NULL) {
		pcb->error_line_number = pcb->t.file_stack->line_count;
		pcb->error_presumed_name = pcb->t.file_stack->presumed_name;
		pcb->error_char_number = 0;
	}
	po_say_fatal(pcb, "%s", sbuf);
}

/*****************************************************************************
 * search include paths for file, return pointer to combined path/filename.
 *	note that the host which passes us the list of include directories has
 *	total control over the search path(s), even to the degree of preventing
 *	the inclusion of drive/path spec in the name specified in the poco code.
 *	if the host will allow device/path names to be specified, a path in the
 *	include list MUST be a null string ("") (this would typically be the
 *	first path in the list).  if no paths are a null string, all file searches
 *	will be rooted in the dirs specified in the include list.
 ****************************************************************************/
static char* pp_findfile(Poco_cb* pcb, Names* idirs, char* fname, char path[PATH_SIZE])
{
	FILE* f;
	int namelen;
	PoBoolean verbose = (pcb && pcb->t.verbose);
	PoBoolean found = false;

	if (0 == (namelen = strlen(fname))) { /* naughty naughty user...	  */
		return NULL;                      /* ...can't fool us that easy */
	}

	if (verbose) {
		fprintf(stderr, "[poco include] #include search for '%s'\n", fname);
	}

	while (idirs != NULL) {
		size_t dirlen = strlen(idirs->name);
		/* A directory may be given with or without its trailing separator, the
		 * same latitude poco_vm_add_library_path() allows.  An empty entry
		 * still means "use the name as written". */
		const char* separator =
			dirlen == 0 || idirs->name[dirlen - 1] == '/' || idirs->name[dirlen - 1] == '\\' ? ""
																							 : "/";

		if ((size_t)namelen + dirlen + strlen(separator) < PATH_SIZE) {
			sprintf(path, "%s%s%s", idirs->name, separator, fname);
			if (verbose) {
				fprintf(stderr, "[poco include search] trying '%s'\n", path);
			}
			if (NULL != (f = fopen(path, "r"))) {
				fclose(f);
				found = true;
				if (verbose) {
					fprintf(stderr, "[poco include search] found '%s'\n", path);
				}
				return path;
			}
		}
		idirs = idirs->next;
	}

	if (verbose && !found) {
		fprintf(stderr, "[poco include search] not found for '%s'\n", fname);
	}

	return NULL;
}

/*****************************************************************************
 * find symbol in symbol table.
 ****************************************************************************/
static Text_symbol* pp_in_hash_list(char* word, Text_symbol** list)
{
	Text_symbol* ts;

	ts = list[po_hashfunc(word)];
	while (ts != NULL) {
		if (ts->name[0] == *word) { /* quick-test 1st char before strcmp call */
			if (po_eqstrcmp(ts->name, word) == 0) {
				return (ts);
			}
		}
		ts = ts->next;
	}
	return NULL;
}

/*****************************************************************************
 * add a symbol to the symbol table.
 ****************************************************************************/
static void add_to_hash(Text_symbol* hash, Text_symbol** table)
{
	table += po_hashfunc(hash->name);
	hash->next = *table;
	*table = hash;
}

/*****************************************************************************
 * allocate a new Text_symbol, fill in the fields, add to hash table.
 ****************************************************************************/
static void pp_add_new_ts(Poco_cb* pcb, char* name, char* value, SHORT pcount, Ts_flags flags)
{
	register Text_symbol* ts;

	ts = po_memalloc(pcb, sizeof(Text_symbol));
	ts->name = name;
	ts->value = value;
	ts->parmcount = pcount;
	ts->flags = flags;
	add_to_hash(ts, pcb->t.define_list);
}

/*****************************************************************************
 * free a text_symbol structure, and its attachments.
 ****************************************************************************/
static void free_a_ts(Text_symbol* ts)
{
	if (!(ts->flags & TSFL_ISBUILTIN)) /* The name and value strings for		*/
	{                                  /* builtins are not dynamically alloc'd.*/
		free_string(ts->name);
		free_string(ts->value);
	}
	po_freemem(ts);
}

/*****************************************************************************
 * remove a name from the symbol table.
 ****************************************************************************/
static void unhash(char* name, Text_symbol** table)
{
	register struct text_symbol *hash, *last;

	table += po_hashfunc(name);
	hash = *table;
	if (hash == NULL) {
		return;
	}
	if (po_eqstrcmp(hash->name, name) == 0) {
		*table = hash->next;
		free_a_ts(hash);
		return;
	}
	last = hash;
	while ((hash = last->next) != NULL) {
		if (po_eqstrcmp(hash->name, name) == 0) {
			last->next = hash->next;
			free_a_ts(hash);
			return;
		}
		last = hash;
	}
}

static void free_hash_list(register struct text_symbol** hs)
/*****************************************************************************
 * free everything in the symbol table, by walking the hash table & its links.
 ****************************************************************************/
{
	register struct text_symbol *ts, *next;
	register int i;

	i = HASH_SIZE;
	while (--i >= 0) {
		next = *hs;
		while ((ts = next) != NULL) {
			next = ts->next;
			free_a_ts(ts);
		}
		*hs++ = NULL;
	}
}

/*****************************************************************************
 *
 ****************************************************************************/
static void new_file_stack_entry(Poco_cb* pcb, void* fp, char* fname, Fsflags flags)
{
	File_stack* new_filep;

	new_filep = po_memalloc(pcb, sizeof(File_stack));

	new_filep->source.file = fp;
	new_filep->name = po_clone_string(pcb, fname);
	new_filep->presumed_name = NULL;
	new_filep->source_index = pcb->current_unit_index;
	new_filep->line_count = 0;
	new_filep->flags = flags;
	new_filep->native_region = pcb->t.native_region;
	new_filep->pred = pcb->t.file_stack;
	pcb->t.file_stack = new_filep;
	pcb->t.native_region = false;
}

static void new_buffer_stack_entry(Poco_cb* pcb, const char* source, size_t source_length,
								   char* source_name)
{
	File_stack* new_filep;

	new_filep = po_memalloc(pcb, sizeof(File_stack));
	new_filep->source.buffer.data = source;
	new_filep->source.buffer.length = source_length;
	new_filep->source.buffer.position = 0;
	new_filep->name = po_clone_string(pcb, source_name);
	new_filep->presumed_name = NULL;
	new_filep->source_index = pcb->current_unit_index;
	new_filep->line_count = 0;
	new_filep->flags = FSF_ISBUFFER | FSF_MACSUB;
	new_filep->native_region = pcb->t.native_region;
	new_filep->pred = pcb->t.file_stack;
	pcb->t.file_stack = new_filep;
	pcb->t.native_region = false;
}

/*****************************************************************************
 *
 ****************************************************************************/
static void prev_file_stack_entry(Poco_cb* pcb)
{
	File_stack* fs = pcb->t.file_stack;
	bool source_ended = (fs->flags & (FSF_ISFILE | FSF_ISBUFFER)) != 0;
	bool region_open = pcb->t.native_region;

	if (fs->flags & FSF_ISFILE) {
		fclose(fs->source.file);
	}

	pcb->t.native_region = fs->native_region;
	free_string(fs->name);
	pcb->t.file_stack = fs->pred;
	po_freemem(fs);

	fs = pcb->t.file_stack;

	if (region_open) {
		pp_say_fatal(pcb, native_unterminated);
		PO_CHECK_ABORT_VOID(pcb);
	}

	if (fs == NULL && pcb->t.ifdef_stack != NULL) {
		if (source_ended) {
			pp_say_fatal(pcb, eof_in_conditional);
			PO_CHECK_ABORT_VOID(pcb);
		} else {
			pp_say_fatal(pcb, eol_in_conditional);
			PO_CHECK_ABORT_VOID(pcb);
		}
	}
}

/*****************************************************************************
 * trim leading and trailing whitespace from a sequence of characters.
 ****************************************************************************/
static char* pp_strtrim(char* line)
{
	char* first;
	char* last = NULL;

	while (isspace(*line)) {
		++line;
	}
	if (*line == '\0') {
		return line;
	}
	first = line;
	while (*line) {
		if (!isspace(*line)) {
			last = line;
		}
		++line;
	}
	*++last = '\0';
	return first;
}

/*****************************************************************************
 * search an array of pointers to strings for a matching string.
 ****************************************************************************/
static SHORT pp_in_parm_array(char** parms, SHORT pcount, char* word)
{
	int i;

	for (i = 1; i <= pcount; i++) {
		if (*parms[i] == *word) {
			if (0 == po_eqstrcmp(parms[i], word)) {
				return i;
			}
		}
	}
	return 0;
}

/*****************************************************************************
 * count chars in quoted string, escaped quotes are handled.
 * the return value is the length of the string, including the closing delim.
 ****************************************************************************/
static SHORT pp_count_qstring(Poco_cb* pcb, char* in, char delim)
{
	register SHORT c;
	register SHORT lastc = 0;
	register SHORT count = 0;

	for (;;) {
		++count;
		c = *in++;
		if (c == '\\' && lastc == '\\') {         /* don't let a slash-slash-delim screw us:*/
			lastc = ~c;                           /* make 2nd slash invisible when checking */
		} else if (c == delim && lastc != '\\') { /* the delim next time around. */
			break;
		} else {
			lastc = c;
		}
	}
	return count;
}

/*****************************************************************************
 * copy quoted string thru terminating quote, escaped quotes are handled.
 ****************************************************************************/
static void pp_copy_qstring(Poco_cb* pcb, char** out, char** in, char delim)
{
	char* inptr = *in;
	char* outptr = *out;
	register SHORT c;
	register SHORT lastc = 0;

	for (;;) {
		*outptr++ = c = *inptr++;
		if (c == 0) {
			pp_say_fatal(pcb, macro_oneline);
		}
		PO_CHECK_ABORT_VOID(pcb);
		if (c == '\\' && lastc == '\\') {         /* don't let a slash-slash-delim screw us:*/
			lastc = ~c;                           /* make 2nd slash invisible when checking */
		} else if (c == delim && lastc != '\\') { /* the delim next time around. */
			break;
		} else {
			lastc = c;
		}
	}
	*in = inptr;
	*out = outptr;
}

/*****************************************************************************
 * copy parenthesized string thru terminating paren, nested parens are handled.
 ****************************************************************************/
static void pp_copy_pstring(Poco_cb* pcb, char** out, char** in)
{
	char* inptr = *in;
	char* outptr = *out;
	register SHORT c;
	register SHORT pcount = 0;

	for (;;) {
		*outptr++ = c = *inptr++;
		if (c == 0) {
			pp_say_fatal(pcb, macro_oneline);
		}
		PO_CHECK_ABORT_VOID(pcb);
		if (c == '(') {
			++pcount;
		} else if (c == ')') {
			if (--pcount == 0) {
				break;
			}
		}
	}
	*in = inptr;
	*out = outptr;
}

/*
 * Helper: extract directory from a full path into dir buffer.
 */
static void pp_get_dir_from_path(const char* path, char* dir, size_t dir_size)
{
	const char* last_slash = strrchr(path, '/');
#ifdef _WIN32
	const char* last_backslash = strrchr(path, '\\');
	if (last_backslash > last_slash) {
		last_slash = last_backslash;
	}
#endif
	if (last_slash != NULL) {
		size_t len = (size_t)(last_slash - path + 1);
		if (len < dir_size) {
			strncpy(dir, path, len);
			dir[len] = '\0';
		} else {
			dir[0] = '\0';
		}
	} else {
		dir[0] = '\0';
	}
}

/*
 * Helper: ensure a directory path ends with a separator.
 */
static void pp_ensure_trailing_sep(char* dir, size_t dir_size)
{
	size_t len = strlen(dir);
	if (len == 0) {
		return;
	}
	if (dir[len - 1] != '/'
#ifdef _WIN32
		&& dir[len - 1] != '\\'
#endif
	) {
		if (len + 1 < dir_size) {
			strcat(dir, "/");
		}
	}
}

/*
 * Print the full candidate paths that will be searched for the library.
 * Order:
 *   1) Script directory
 *   2) Current working directory
 *   3) Poco executable directory
 */
static void pp_print_library_search_candidates(Poco_cb* pcb, const char* libname)
{
	char dir_path[PATH_SIZE * 2];
	char exe_path[PATH_SIZE * 2];
	const char* platform_ext;
	const char* dot = strrchr(libname, '.');
	int has_ext = (dot && dot != libname && *(dot + 1) != '\0');

	/* Only print if verbose flag is enabled */
	if (!pcb || !pcb->t.verbose) {
		return;
	}

#ifdef _WIN32
	platform_ext = ".dll";
#elif defined(__APPLE__)
	platform_ext = ".dylib";
#else
	platform_ext = ".so";
#endif

	fprintf(stderr, "[poco library] #pragma poco library search for '%s'\n", libname);

	/* 1) Script directory */
	if (pcb && pcb->t.file_stack && pcb->t.file_stack->name) {
		pp_get_dir_from_path(pcb->t.file_stack->name, dir_path, sizeof(dir_path));
		if (dir_path[0]) {
			pp_ensure_trailing_sep(dir_path, sizeof(dir_path));
			if (has_ext) {
				fprintf(stderr, "[poco library search] trying '%s%s'\n", dir_path, libname);
			} else {
				fprintf(stderr, "[poco library search] trying '%s%s%s'\n", dir_path, libname,
						".poe");
				fprintf(stderr, "[poco library search] trying '%s%s%s'\n", dir_path, libname,
						platform_ext);
			}
		}
	}

	/* 2) Current working directory */
	if (getcwd(dir_path, sizeof(dir_path)) != NULL) {
		pp_ensure_trailing_sep(dir_path, sizeof(dir_path));
		if (has_ext) {
			fprintf(stderr, "[poco library search] trying '%s%s'\n", dir_path, libname);
		} else {
			fprintf(stderr, "[poco library search] trying '%s%s%s'\n", dir_path, libname, ".poe");
			fprintf(stderr, "[poco library search] trying '%s%s%s'\n", dir_path, libname,
					platform_ext);
		}
	}

	/* 3) Poco executable directory */
#ifdef _WIN32
	{
		DWORD len = GetModuleFileNameA(NULL, exe_path, (DWORD)sizeof(exe_path));
		if (len > 0) {
			pp_get_dir_from_path(exe_path, dir_path, sizeof(dir_path));
			if (dir_path[0]) {
				pp_ensure_trailing_sep(dir_path, sizeof(dir_path));
				if (has_ext) {
					fprintf(stderr, "[poco library search] trying '%s%s'\n", dir_path, libname);
				} else {
					fprintf(stderr, "[poco library search] trying '%s%s%s'\n", dir_path, libname,
							".poe");
					fprintf(stderr, "[poco library search] trying '%s%s%s'\n", dir_path, libname,
							platform_ext);
				}
			}
		}
	}
#else
	{
		ssize_t r = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
		if (r > 0) {
			exe_path[r] = '\0';
			pp_get_dir_from_path(exe_path, dir_path, sizeof(dir_path));
			if (dir_path[0]) {
				pp_ensure_trailing_sep(dir_path, sizeof(dir_path));
				if (has_ext) {
					fprintf(stderr, "[poco library search] trying '%s%s'\n", dir_path, libname);
				} else {
					fprintf(stderr, "[poco library search] trying '%s%s%s'\n", dir_path, libname,
							".poe");
					fprintf(stderr, "[poco library search] trying '%s%s%s'\n", dir_path, libname,
							platform_ext);
				}
			}
		}
#ifdef __APPLE__
		/* Fallback for macOS bundles */
		uint32_t bsize = (uint32_t)sizeof(exe_path);
		if (_NSGetExecutablePath(exe_path, &bsize) == 0) {
			pp_get_dir_from_path(exe_path, dir_path, sizeof(dir_path));
			if (dir_path[0]) {
				pp_ensure_trailing_sep(dir_path, sizeof(dir_path));
				if (has_ext) {
					fprintf(stderr, "[poco library search] trying '%s%s'\n", dir_path, libname);
				} else {
					fprintf(stderr, "[poco library search] trying '%s%s%s'\n", dir_path, libname,
							".poe");
					fprintf(stderr, "[poco library search] trying '%s%s%s'\n", dir_path, libname,
							platform_ext);
				}
			}
		}
#endif
	}
#endif
}

/*****************************************************************************
 * concatenate two strings, don't null-term the destination.
 ****************************************************************************/
static char* pp_join_strings(char* dest, char* s)
{
	register char c;

	while ((c = *s++) != 0) {
		*dest++ = c;
	}
	return dest;
}

/* Escape the presumed file name so expanding __FILE__ yields one string token. */
static bool pp_file_literal(Poco_cb* pcb, char* out, size_t capacity)
{
	const File_stack* source = pcb->t.file_stack;
	const unsigned char* name = (const unsigned char*)(source->presumed_name != NULL
														   ? source->presumed_name : source->name);
	size_t size = 0;

	out[size++] = '"';
	while (*name != '\0') {
		unsigned char byte = *name++;
		if (size + 6 > capacity) {
			pp_say_fatal(pcb, "__FILE__ exceeds the preprocessor line limit");
			return false;
		}
		if (byte == '"' || byte == '\\') {
			out[size++] = '\\';
			out[size++] = (char)byte;
		} else if (byte < ' ' || byte == 127) {
			size += (size_t)snprintf(out + size, capacity - size, "\\%03o", (unsigned)byte);
		} else {
			out[size++] = (char)byte;
		}
	}
	out[size++] = '"';
	out[size] = '\0';
	return true;
}

/*****************************************************************************
 * perform macro substitution.
 ****************************************************************************/
static char* pp_expand(Poco_cb* pcb, register char* outbuf, char* savbuf, Text_symbol* ts,
					   register SHORT bufrspace, SHORT wordlen)
{
	char* rv;
	char* line;
	char* template;
	PPToken pptok;
	char dtlbuf[LINE_MAX];

	rv = line = outbuf;
	template = ts->value;

	if (ts->flags & TSFL_ISSPECIAL) /* If it requires special handling...	*/
	{
		time_t timenow;         /* time value return by time()			*/
		char* ctimestr;         /* -> string returned by ctime()		*/

		pptok = *template;
		template = dtlbuf;

		switch (pptok) {
			case PPTOK_SFILE:
				if (!pp_file_literal(pcb, dtlbuf, sizeof(dtlbuf))) {
					return outbuf;
				}
				goto SIMPLE_SUBSTITUTE;

			case PPTOK_SLINE:
				sprintf(dtlbuf, "%ld", pcb->t.file_stack->line_count);
				goto SIMPLE_SUBSTITUTE;

			case PPTOK_SDATE:
			case PPTOK_STIME:
				timenow = time(NULL);
				ctimestr = ctime(&timenow);
				if (pptok == PPTOK_STIME) {
					sprintf(dtlbuf, "\"%8.8s\"", &ctimestr[11]);
				} else {
					sprintf(dtlbuf, "\"%6.6s %4.4s\"", &ctimestr[4], &ctimestr[20]);
				}
				goto SIMPLE_SUBSTITUTE;

			case PPTOK_SNULL:
				rv += wordlen; /* NULL is a no-op, basically */
				break;
		}
	}

	else if (ts->flags & TSFL_HASPARMS) /* If macro has parameters...		*/
	{
		register SHORT c;
		register SHORT lastc;
		char* parmbuf;
		char* parmwrk;
		char* parms[MAX_MACRO_PARMS];
		char* thisparm;
		SHORT pcount;

		/*
		 * aquire a buffer to hold the parameter values.  note that a smallblk
		 * buffer is plenty...it is 512 bytes, which is also the max line length,
		 * so we know all the parms can fit in the buffer, and we do no checking
		 * as we copy the parms into it.
		 *
		 * ANSI allows whitespace between the macro name and the opening paren,
		 * skip any intervening space, then ensure an opening paren is present.
		 */
		parmbuf = po_cache_malloc(pcb, &pcb->smallblk_cache);

		line = po_skip_space(line + wordlen);
		if (line == NULL || *line != '(') {
			pp_say_fatal(pcb, macro_needparm, ts->name);
			PO_CHECK_ABORT(pcb, NULL);
		} else {
			++line;
		}

		/*
		 * gather the parameter values from the macro invokation.
		 * we just copy the parms from the input line (which will later be the
		 * output line) into the parm buffer, one after another.  we save a
		 * pointer to each parameter value in the buffer into an array, for use
		 * during the actual substitution.
		 */
		pcount = 0;
		thisparm = parmbuf;
		parmwrk = parmbuf;

		if (ts->parmcount == 0) {  // if it's a macro that 'has parms', but really
			if (*line++ == ')') {  // just has empty parens, then skip all the
				goto ENDOFPARMS;   // parm-gathering groodah.
			} else {
				pp_say_fatal(pcb, macro_parmcount, macro_toomany);
			}
			PO_CHECK_ABORT(pcb, NULL);
		}

		for (;;) {
			switch (*line) {
				case '\0':
					pp_say_fatal(pcb, macro_oneline);
					PO_CHECK_ABORT(pcb, NULL);
					break;
				case '"':
					pp_copy_qstring(pcb, &parmwrk, &line, '"');
					break;
				case '\'':
					pp_copy_qstring(pcb, &parmwrk, &line, '\'');
					break;
				case '(':
					pp_copy_pstring(pcb, &parmwrk, &line);
					break;
				case ')':
				case ',':
					*parmwrk++ = '\0';
					if (++pcount >= MAX_MACRO_PARMS) {
						pp_say_fatal(pcb, macro_parmcount, macro_toomany);
					}
					PO_CHECK_ABORT(pcb, NULL);
					parms[pcount] = pp_strtrim(thisparm);
					thisparm = parmwrk;
					if (*line++ == ')') {
						goto ENDOFPARMS;
					}
					break;
				default:
					*parmwrk++ = *line++;
					break;
			}
		}

ENDOFPARMS:

		/*
		 * make sure we got the right number of parameters.
		 *
		 * save the portion of the line that remains after the closing paren of
		 * the macro, so that we can splice it back on after the expansion.
		 */
		if (pcount != ts->parmcount) {
			pp_say_fatal(pcb, macro_parmcount,
						 ((pcount < ts->parmcount) ? macro_toofew : macro_toomany), ts->name);
			PO_CHECK_ABORT(pcb, NULL);
		}

		strcpy(savbuf, line);

		/*
		 * run through the expansion template, plugging in parameter values
		 * as we go.  this routine uses the 'magic values' placed into the
		 * template string during #define processing.  a value of 0x01 in the
		 * string indicates that the next byte in the string is the index number
		 * of a parm value to be substituted; the 0x01 and index byte are
		 * replaced by the text of the parm specified in the invokation.  a value
		 * of 0x02 is similar, except that it indicates that the parm value must
		 * be quoted as it is copied (ie, ANSI '#' stringizing).
		 *
		 * HACK ALERT!
		 *	note that there is a major shortcut here in checking for buffer
		 *	overflow:  if we do overflow the output buffer, it will overflow
		 *	into the save buffer; not a big deal.  after processing a logical
		 *	chunk of info (a parm, or all the template stuff between two parms)
		 *	we check for overflow and die if need be.
		 *	this whole concept works because the two buffers involved are
		 *	pcb->t.line_b1 and line_b2, which are adjacent (and must remain so).
		 */
		for (;;) {
			while ((c = *template ++) > PPTOK_PARMQ) {
				*outbuf++ = c; /* Copy template text between parms */
				--bufrspace;
			}

			if (bufrspace <= 0) { /* If overflow, die */
				pp_say_fatal(pcb, macro_overflow);
			}
			PO_CHECK_ABORT(pcb, NULL);

			if (c == 0) { /* If end of template, exit loop. */
				break;
			}

			else if (c == PPTOK_PARMN) /* Normal parameter substitution */
			{
				thisparm = parms[*template ++];
				while (0 != (c = *thisparm++)) {
					*outbuf++ = c;
					--bufrspace;
				}
			}

			else if (c == PPTOK_PARMQ) /* Stringized parameter substitution*/
			{
				*outbuf++ = '"';
				--bufrspace;
				thisparm = parms[*template ++];
				lastc = 0;
				while (0 != (c = *thisparm++)) {
					if ((c == '"' || c == '\\') && lastc != '\\') {
						*outbuf++ = '\\';
						--bufrspace;
					}
					*outbuf++ = lastc = c;
					--bufrspace;
				}
				*outbuf++ = '"';
				--bufrspace;
			}
			if (bufrspace <= 0) {
				pp_say_fatal(pcb, macro_overflow);
			}
			PO_CHECK_ABORT(pcb, NULL);
		}

		/*
		 * make sure the substitution left us enough room to put the tail back.
		 */
		if (bufrspace < strlen(savbuf)) {
			pp_say_fatal(pcb, macro_overflow);
		}
		PO_CHECK_ABORT(pcb, NULL);
		strcpy(outbuf, savbuf);

		po_freemem(parmbuf);
	}

	else /* Simple macro (no parms)... */
	{
		register SHORT diff;
		register SHORT len;

SIMPLE_SUBSTITUTE:

		/*
		 * for a macro without parameters, processing is pretty simple...
		 * if the replacement value is shorter than the original macro name,
		 * we just plug the replacement text over the top of the macro name in
		 * the line, replacing any extra chars with spaces.
		 * if the replacement value is longer than the original name, we save
		 * the tail of the line, plug in the replacement value, then splice on
		 * the tail we saved.
		 */
		len = strlen(template); /* Subtract len of token we're replacing*/
		diff = len - wordlen;   /* from length of replacement value.	*/
		if (diff <= 0)          /* If replacement will fit in-place...	*/
		{                       /* copy replacement over top of original*/
			line = pp_join_strings(line, template);
			while (diff++ < 0) { /* Wipe out rest of original token with */
				*line++ = ' ';   /* spaces. (Is this cheating or what?)  */
			}
		} else /* It's simple, but won't fit in-place. */
		{
			if ((bufrspace - diff) < 0) { /* Make sure we won't overflow buffer.  */
				pp_say_fatal(pcb, macro_overflow);
			}
			PO_CHECK_ABORT(pcb, NULL);
			strcpy(savbuf, line + wordlen);         /* Save input line tail,	*/
			line = pp_join_strings(line, template); /* put new value in line, */
			strcpy(line, savbuf);                   /* copy tail after new.	*/
		}
	}

	return rv;
}

/*****************************************************************************
 * drive macro substitution on a line before it gets returned to the tokenizer.
 ****************************************************************************/
static UBYTE* prep_line(Poco_cb* pcb, UBYTE* line_buf, UBYTE* word_buf, int bsize)
{
	register UBYTE c;
	SHORT ttype;
	SHORT bufrspace = bsize - 2;
	SHORT len;
	USHORT loopcount = 0;
	register UBYTE* in = line_buf;
	UBYTE* nxtchr;
	Text_symbol* ts;

	for (;;) {
		if (++loopcount > RECURSE_LIMIT) {
			pp_say_fatal(pcb, recurse_detected);
		}
		PO_CHECK_ABORT(pcb, NULL);
		if ('\0' == (c = *in++)) {
			break;
		}
		if (c == '\'' || c == '"') {
			len = pp_count_qstring(pcb, in, c);
			bufrspace -= len;
			in += len;
		} else if (c == '0' && (*in == 'x' || *in == 'X')) {
			++in;           /* don't let 0x... get mixed up with a #defined     */
			bufrspace -= 2; /* symbol with the name 'x...' !                    */
		} else if (!iscsymf(c)) {
			--bufrspace;
		} else {
			nxtchr = tokenize_word(--in, word_buf, NULL, NULL, &ttype, true);
			if (NULL != (ts = pp_in_hash_list(word_buf, pcb->t.define_list))) {
#ifdef DEBUG_PP
				printf("b: %s\n", pcb->t.line_b1);
				nxtchr = pp_expand(pcb, in, word_buf, ts, bufrspace, strlen(word_buf));
				printf("a: %s\n", pcb->t.line_b1);
#else
				nxtchr = pp_expand(pcb, in, word_buf, ts, bufrspace, strlen(word_buf));
#endif
			}
			bufrspace -= nxtchr - in;
			in = nxtchr;
		}
	}
	return line_buf;
}

/*****************************************************************************
 * process #ifdef or #ifndef line.
 ****************************************************************************/
static void pp_ifdef(Poco_cb* pcb, char* line, char* word_buf, SHORT positive)
{
	register Conditional* con;
	SHORT ttype;

	if (NULL == (line = tokenize_word(line, word_buf, NULL, NULL, &ttype, true)) ||
		ttype != TOK_UNDEF) {
		po_expecting_got_str(pcb, macro_name, word_buf);
	}

	con = po_memalloc(pcb, sizeof(Conditional));
	if (NULL != pp_in_hash_list(word_buf, pcb->t.define_list)) {
		con->state = positive;
	} else {
		con->state = !positive;
	}
	if (!con->state) {
		pcb->t.out_of_it++;
	}
	con->next = pcb->t.ifdef_stack;
	pcb->t.ifdef_stack = con;
}

/*****************************************************************************
 * process #if line - returns TRUE/FALSE, depending on expression evaluation.
 ****************************************************************************/
static bool pp_if(Poco_cb* pcb, char* line, char* word_buf)
{
	register SHORT c;
	SHORT len;
	SHORT ttype;
	USHORT loopcount = 0;
	SHORT bufrspace = LINE_MAX - 2;
	register char* in = line;
	char* nxtchr;
	Text_symbol* ts;

	/*
	 * first, we prepare the line for evaluation.
	 * the following loop is similar to the loop in prep_line(), except that
	 * we handle defined and defined(), and we replaced any TOK_UNDEF items
	 * that are not macros with '0'.
	 */
	for (;;) {
		if (++loopcount > RECURSE_LIMIT) {
			pp_say_fatal(pcb, recurse_detected);
		}
		PO_CHECK_ABORT(pcb, false);
		if ('\0' == (c = *in++)) {
			break;
		}
		if (c == '\'' || c == '"') {
			len = pp_count_qstring(pcb, in, c);
			bufrspace -= len;
			in += len;
		} else if (c == '0' && (*in == 'x' || *in == 'X')) {
			++in;           /* don't let 0x... get mixed up with a #defined     */
			bufrspace -= 2; /* symbol with the name 'x...' !                    */
		} else if (!iscsymf(c)) {
			--bufrspace;
		} else {
			nxtchr = tokenize_word(--in, word_buf, NULL, NULL, &ttype, true);
			len = strlen(word_buf);
			if (NULL == (ts = pp_in_hash_list(word_buf, pcb->t.define_list))) {
				if (0 == po_eqstrcmp(word_buf, "defined")) {
					if (NULL ==
						(nxtchr = tokenize_word(nxtchr, word_buf, NULL, NULL, &ttype, true))) {
						pp_say_fatal(pcb, if_defined_syntax);
					}
					PO_CHECK_ABORT(pcb, false);
					if (ttype == '(') {
						if (NULL ==
							(nxtchr = tokenize_word(nxtchr, word_buf, NULL, NULL, &ttype, true))) {
							pp_say_fatal(pcb, if_defined_syntax);
						}
						PO_CHECK_ABORT(pcb, false);
						if (NULL == (nxtchr = po_skip_space(nxtchr)) || *nxtchr != ')') {
							pp_say_fatal(pcb, if_defined_syntax);
							PO_CHECK_ABORT(pcb, false);
						} else {
							++nxtchr;
						}
					}
					len = nxtchr - in;
					poco_stuff_bytes(in, ' ', len);
					ts = pp_in_hash_list(word_buf, pcb->t.define_list);
					*in = (ts == NULL) ? '0' : '1';
				} else {
					poco_stuff_bytes(in, ' ', len); /* Unknown identifier,  */
					*in = '0';                      /* replace with 0       */
				}
			} else {
				nxtchr = pp_expand(pcb, in, word_buf, ts, bufrspace, len);
			}
			bufrspace -= nxtchr - in;
			in = nxtchr;
		}
	}

	return po_pp_eval(pcb, line, word_buf);
}

/*****************************************************************************
 * process #define line.
 ****************************************************************************/
static void pp_define(Poco_cb* pcb, char* line, char* wrkbuf)
{
	SHORT ttype;
	SHORT parmnum;
	SHORT pcount = 0;
	Ts_flags flags = 0;
	char* name;
	char* parms[MAX_MACRO_PARMS];
	char* value;
	char* sharp;
	Text_symbol* old;

	/*
	 * isolate the name of the macro and validate it...
	 */
	line = tokenize_word(line, wrkbuf, NULL, NULL, &ttype, true);
	if (line == NULL || ttype != TOK_UNDEF) {
		po_expecting_got_str(pcb, macro_name, wrkbuf);
	}
	name = wrkbuf;
	wrkbuf += 1 + strlen(name);

	/*
	 * if there are parameters, tokenize them and store pointers to
	 * their names in the parms array...
	 * an array is used instead of a linked list because we will later save
	 * time & space by refering to the parms by index number rather than name.
	 */
	if (*line && *line++ == '(') {
		flags |= TSFL_HASPARMS;
		line = tokenize_word(line, wrkbuf, NULL, NULL, &ttype, true);
		while (ttype != TOK_RPAREN) {
			if (ttype != TOK_UNDEF) {
				po_expecting_got_str(pcb, macro_parmname, wrkbuf);
			}
			if (++pcount >= MAX_MACRO_PARMS) {
				pp_say_fatal(pcb, macro_parmexceed);
			}
			PO_CHECK_ABORT_VOID(pcb);
			parms[pcount] = wrkbuf;
			wrkbuf += 1 + strlen(wrkbuf);
			line = tokenize_word(line, wrkbuf, NULL, NULL, &ttype, true);
			if (ttype != ',' && ttype != TOK_RPAREN) {
				po_expecting_got_str(pcb, comma_or_rparen, wrkbuf);
			} else if (ttype != TOK_RPAREN) {
				line = tokenize_word(line, wrkbuf, NULL, NULL, &ttype, true);
			}
		}
	}

	/*
	 * process the macro value string.
	 * if the macro has parameters, each TOK_UNDEF item from the value
	 * string is compared to all the parameter names.  if a match is found,
	 * a 'magic number' is placed into the value string, followed by the
	 * index of the parm (ie, its relative position within the parm list).
	 * during substitution, we use the magic/index pairs to plug in the
	 * parms specified on the invokation.
	 */
	value = wrkbuf;

	sharp = NULL;
	ttype = ~TOK_UNDEF; /* Initial tok type is anything but TOK_UNDEF */
	for (;;) {
		if (NULL == (line = po_skip_space(line))) {
			*wrkbuf = '\0'; /* tie off last value token */
			break;
		}
		if (iscsymf(*line) && ttype == TOK_UNDEF) { /* Last tok & this tok	*/
			*wrkbuf++ = ' ';                        /* both UNDEF, add space*/
		}
		line = tokenize_word(line, wrkbuf, NULL, NULL, &ttype, true);
		if (ttype == '#') {
			if (*line == '#') {
				++line;                        /* double sharp - go backwards	*/
				while (*(wrkbuf - 1) == ' ') { /* in value string until we are */
					--wrkbuf;                  /* just past last non-blank tok.*/
				}
			} else {
				if (iscsymf(*line)) { /* single sharp - remember where*/
					sharp = wrkbuf;   /* only if any chance its a parm*/
				}
			}
		} else {
			if (ttype == TOK_UNDEF && pcount != 0 &&
				(0 != (parmnum = pp_in_parm_array(parms, pcount, wrkbuf)))) {
				if (sharp != NULL) {
					wrkbuf = sharp;          /* parm preceded by a sharp,	*/
					*wrkbuf++ = PPTOK_PARMQ; /* set magic # followed 		*/
					*wrkbuf++ = parmnum;     /* by parameter number. 		*/
				} else {
					*wrkbuf++ = PPTOK_PARMN; /* parm without a sharp, set	*/
					*wrkbuf++ = parmnum;     /* magic # and parm number. 	*/
				}
			} else {
				wrkbuf += strlen(wrkbuf); /* plain ol' token in buf.    */
			}
			sharp = NULL; /* one way or another we're done with the # now.*/
		}
	}

	/*
	 * check for redefinition of a macro...
	 * note that we have to do this *after* the value has been completely
	 * processed, because ANSI says the values must be 'identical except for
	 * whitespace', so we can't just do a straight strcmp() of the whole line.
	 * also, ANSI says the parameters on a redefine must match exactly in
	 * both count and names; we care about count, but not the names:
	 *	 #define x(a,b)  xxx	// these two are
	 *	 #define x(x,y)  xxx	// equal in our eyes
	 */

	if (NULL != (old = pp_in_hash_list(name, pcb->t.define_list))) {
		if (old->parmcount == pcount && 0 == po_eqstrcmp(old->value, value)) {
			return;
		} else {
			pp_say_fatal(pcb, macro_redefined);
		}
		PO_CHECK_ABORT_VOID(pcb);
	}

	/*
	 * its a new one, build the symbol, add it to the pp symbol table.
	 */

	pp_add_new_ts(pcb, po_clone_string(pcb, name), po_clone_string(pcb, value), pcount, flags);
}

/*****************************************************************************
 * process #undef line.
 ****************************************************************************/
static void pp_undef(Poco_cb* pcb, char* line, char* word_buf)
{
	SHORT ttype;
	Text_symbol* ts;

	if (NULL == (line = tokenize_word(line, word_buf, NULL, NULL, &ttype, true))) {
		pp_say_fatal(pcb, macro_expect_name);
	}
	PO_CHECK_ABORT_VOID(pcb);

	if (NULL != (ts = pp_in_hash_list(word_buf, pcb->t.define_list))) {
		if (ts->flags & TSFL_ISBUILTIN) {
			pp_say_fatal(pcb, macro_builtin);
		}
		PO_CHECK_ABORT_VOID(pcb);
		unhash(word_buf, pcb->t.define_list);
	}
}

/*****************************************************************************
 *
 ****************************************************************************/
static char* pp_chop_string(Poco_cb* pcb, char* line, char* word_buf, bool include_name)
{
	char c;
	bool already_tried_expansion = false;

	for (;;) {
		if (NULL == (line = po_skip_space(line))) {
			goto eoline;
		}

		c = *line;
		if (c == '"') {
			break;
		} else if (c == '<') {
			if (!include_name) {
				goto unexpected;
			}
			c = '>';
			break;
		}

		if (already_tried_expansion) {
			goto unexpected;
		}

		prep_line(pcb, line, word_buf, LINE_MAX);
		already_tried_expansion = true;
	}

	if (*(line = po_chop_to(++line, word_buf, c)) == 0) {
		goto eoline;
	}

	return (++line);

unexpected:
	word_buf[0] = c; /* the unexpected char */
	return (NULL);
eoline:
	word_buf[0] = 0;
	return (NULL);
}

/*****************************************************************************
 * process #pragma line. A little state machine to parse pragma lines
 ****************************************************************************/
static void pp_pragma(Poco_cb* pcb, char* line, char* word_buf)
{
	SHORT ttype;
	int state = 0;           /* state switch */
	bool keep_quotes = true; /* keep quotes on strings */
	bool end_ok = true;
	const char* fatal;      /* fatal error text */
	int want_pp_string = 0; /* 0 == non string token,
							 * 1 == allow "<>" include delimiter as well as "",
							 * 2 == quoted string only */
	char tbuf[PATH_SIZE];   /* temp buffer */

	for (;;) {
		if (want_pp_string) {
			if ((line = pp_chop_string(pcb, line, word_buf, want_pp_string == 1)) == NULL) {
				if (!end_ok) {
					goto unexpected;
				}
			}
		} else {
			if ((line = tokenize_word(line, word_buf, NULL, NULL, &ttype, keep_quotes)) == NULL) {
				if (!end_ok) {
					word_buf[1] = 0;
					goto unexpected;
				}
			} else if (!end_ok && word_buf[0] == ';') {
				goto unexpected;
			}
		}

		switch (state) {
				/*** top level case following "#pragma" must find "poco"
					 or line ignored ***/

			case 0: {
				if (0 != strcmp("poco", word_buf)) {
					return;
				}
				state = 1;
				break;
			}

				/*** second level case #pragma poco ???? ***/
			case 1: {
				if (0 == strcmp("library", word_buf)) {
					want_pp_string = 1; /* want an include name */
					end_ok = false;
					state = 3;
				} else if (0 == strcmp("use", word_buf)) {
					want_pp_string = 1;
					end_ok = false;
					state = 6;
				} else if (0 == strcmp("eof", word_buf)) {
					prev_file_stack_entry(pcb);  // pretend we hit EOF
					goto pragma_done;
				} else if (0 == strcmp("macrosub", word_buf)) {
					pcb->t.file_stack->flags |= FSF_MACSUB;
					goto pragma_done;
				} else if (0 == strcmp("nomacrosub", word_buf)) {
					pcb->t.file_stack->flags &= ~FSF_MACSUB;
					goto pragma_done;
				} else if (0 == strcmp("native", word_buf)) {
					/* end_ok stays true so a bare '#pragma poco native' reaches
					 * state 7 and gets the native diagnostic, not "Unexpected". */
					end_ok = true;
					word_buf[0] = '\0';
					state = 7;
				} else if (0 == strcmp("stacksize", word_buf)) {
					state = 2;
				} else if (0 == strcmp("echo", word_buf)) {
					keep_quotes = false;
					state = 5;
				} else {
					fatal = pragma_unknown;
					goto fatal_error;
				}
				break;
			}
				/************* begin 3rd level cases ************/

				/*** stacksize cases ***/
			case 2: {
				long wrksize = 1024 * atol(word_buf);

				if (wrksize >= POCO_STACKSIZE_MIN && wrksize <= POCO_STACKSIZE_MAX) {
					pcb->run.stack_size = wrksize;
					goto pragma_done;
				}
				pp_say_fatal(pcb, stksz_value_bad);
				PO_CHECK_ABORT_VOID(pcb);
			}
				/***** library cases *****/
			case 3: /* want a library name */
			{
				char* path;

				if (0 == po_eqstrcmp(word_buf, "poco$builtin")) {
					path = word_buf;
				} else {
					word_buf[sizeof(tbuf) - 1] = 0; /* in case we are too big */
					/* Print search candidates in required order */
					pp_print_library_search_candidates(pcb, word_buf);
					/* Defer actual resolution to the loader; pass raw name */
					path = word_buf;
				}
				want_pp_string = 2; /* quotes only */
				end_ok = true;      /* we can finish here */
				strcpy(tbuf, path);
				state = 4;
				break;
			}
			case 4: /* we have a lib name and may be sent an id_string */
			{
				Poco_lib* lib;
				char* id_string;

				if (line != NULL) {
					id_string = word_buf;
				} else if (word_buf[0] && word_buf[0] != ';') {
					goto unexpected;
				} else {
					id_string = NULL;
				}

				if (NULL == (lib = po_open_library(pcb, tbuf, id_string))) {
					word_buf = tbuf;
					fatal = lib_open_failed;
					goto fatal_error;
				}
				new_file_stack_entry(pcb, lib, lib->name, FSF_ISLIB);
				goto pragma_done;
			}
				/**** echo cases ****/
			case 5: {
				fprintf(pcb->t.err_file, "%s\n", word_buf);
				goto pragma_done;
			}
				/**** source-use case (resolved by the multi-unit file front end) ****/
			case 6: {
				if (word_buf[0] == '\0') {
					pp_say_fatal(pcb, use_name_missing);
					PO_CHECK_ABORT_VOID(pcb);
				}
				goto pragma_done;
			}
				/**** host-provided native region cases ****/
			case 7: {
				/* A missing argument is as wrong as a misspelt one, and says so
				 * with the same message rather than a bare "Unexpected". */
				if (word_buf[0] == '\0' || word_buf[0] == ';') {
					fatal = native_arg_bad;
					goto fatal_error;
				}
				if (0 == strcmp("begin", word_buf)) {
					if (pcb->t.native_region) {
						fatal = native_already_open;
						goto fatal_error;
					}
					pcb->t.native_region = true;
				} else if (0 == strcmp("end", word_buf)) {
					if (!pcb->t.native_region) {
						fatal = native_not_open;
						goto fatal_error;
					}
					pcb->t.native_region = false;
				} else {
					fatal = native_arg_bad;
					goto fatal_error;
				}
				/* Nothing may follow the keyword: silently swallowing trailing
				 * tokens hides typos that change which region a declaration is
				 * in, and that changes how it is bound. */
				state = 8;
				end_ok = true;
				break;
			}
			case 8: {
				if (word_buf[0] != '\0' && word_buf[0] != ';') {
					fatal = native_arg_bad;
					goto fatal_error;
				}
				goto pragma_done;
			}
				/**** default should never happen ****/
			default:
				goto pragma_done;
		}
	}

pragma_done:
	return;
unexpected:
	if (word_buf[0]) {
		fatal = unexpected_eol;
	} else {
		fatal = unexpected_tok;
	}
fatal_error:
	pp_say_fatal(pcb, fatal, word_buf);
	PO_CHECK_ABORT_VOID(pcb);
	return;
}

static const char* pp_scan_word(const char* cursor, const char* end, const char* word)
{
	size_t length = strlen(word);

	while (cursor < end && isspace((unsigned char)*cursor)) {
		++cursor;
	}
	if ((size_t)(end - cursor) < length || memcmp(cursor, word, length) != 0 ||
		(cursor + length < end && iscsym((unsigned char)cursor[length]))) {
		return NULL;
	}
	return cursor + length;
}

/*
 * Discover literal source dependencies before parsing so used units can be
 * compiled first.  The ordinary pragma parser above remains authoritative for
 * syntax during compilation; this lightweight pass only extracts dependency
 * names and deliberately ignores text that does not begin a directive line.
 */
bool po_pp_scan_uses(const char* source, size_t source_length, Poco_use_visitor visitor,
					 void* context, char* error, size_t error_capacity)
{
	const char* cursor = source;
	const char* end = source + source_length;
	size_t line_number = 1;
	bool in_comment = false;

	while (cursor < end) {
		const char* line = cursor;
		const char* line_end = memchr(cursor, '\n', (size_t)(end - cursor));
		const char* scan;
		char path[PATH_SIZE];
		size_t path_length;
		char delimiter;

		if (line_end == NULL) {
			line_end = end;
		}
		cursor = line_end < end ? line_end + 1 : end;
		scan = line;
		while (scan < line_end) {
			while (scan < line_end && isspace((unsigned char)*scan)) {
				++scan;
			}
			if (in_comment) {
				const char* close = NULL;
				const char* candidate;
				for (candidate = scan; candidate + 1 < line_end; ++candidate) {
					if (candidate[0] == '*' && candidate[1] == '/') {
						close = candidate;
						break;
					}
				}
				if (close == NULL) {
					break;
				}
				in_comment = false;
				scan = close + 2;
				continue;
			}
			if (scan + 1 < line_end && scan[0] == '/' && scan[1] == '*') {
				in_comment = true;
				scan += 2;
				continue;
			}
			break;
		}
		if (scan >= line_end || *scan != '#') {
			++line_number;
			continue;
		}
		++scan;
		if ((scan = pp_scan_word(scan, line_end, "pragma")) == NULL ||
			(scan = pp_scan_word(scan, line_end, "poco")) == NULL ||
			(scan = pp_scan_word(scan, line_end, "use")) == NULL) {
			++line_number;
			continue;
		}
		while (scan < line_end && isspace((unsigned char)*scan)) {
			++scan;
		}
		if (scan >= line_end || (*scan != '"' && *scan != '<')) {
			if (error != NULL && error_capacity != 0) {
				snprintf(error, error_capacity, "%s at line %zu", use_name_missing, line_number);
			}
			return false;
		}
		delimiter = *scan++ == '"' ? '"' : '>';
		path_length = 0;
		while (scan < line_end && *scan != delimiter) {
			if (path_length + 1 >= sizeof(path)) {
				if (error != NULL && error_capacity != 0) {
					snprintf(error, error_capacity, "use path is too long at line %zu",
							 line_number);
				}
				return false;
			}
			path[path_length++] = *scan++;
		}
		if (scan >= line_end || path_length == 0) {
			if (error != NULL && error_capacity != 0) {
				snprintf(error, error_capacity, "%s at line %zu", use_name_missing, line_number);
			}
			return false;
		}
		path[path_length] = '\0';
		if (visitor != NULL && !visitor(context, path, line_number)) {
			return false;
		}
		++line_number;
	}
	return true;
}

/*****************************************************************************
 * process #include line.
 ****************************************************************************/
static void pp_include(Poco_cb* pcb, char* line, char* word_buf)
{
	FILE* fp;
	char path[PATH_SIZE];

	if (NULL == pp_chop_string(pcb, line, word_buf, true)) {
		pp_say_fatal(pcb, incl_name_missing);
		PO_CHECK_ABORT_VOID(pcb);
	}

	if (NULL == pp_findfile(pcb, pcb->t.include_dirs, word_buf, path)) {
		pp_say_fatal(pcb, incl_open, word_buf);
		PO_CHECK_ABORT_VOID(pcb);
	}

	if (NULL == (fp = fopen(path, "r"))) {
		pp_say_fatal(pcb, incl_open, word_buf);
		PO_CHECK_ABORT_VOID(pcb);
	}

	new_file_stack_entry(pcb, fp, path, FSF_ISFILE | FSF_MACSUB);
}

/* Intern diagnostic names for tokens, opcode locations and serialized images. */
static PocoLogicalSource* pp_logical_source(Poco_cb* pcb, const char* name)
{
	PocoLogicalSource* source;

	for (source = pcb->logical_sources; source != NULL; source = source->next) {
		if (strcmp(source->name, name) == 0) {
			return source;
		}
	}
	if (pcb->next_logical_source >= INT32_MAX) {
		pp_say_fatal(pcb, "too many #line file names");
		return NULL;
	}
	source = po_memalloc(pcb, sizeof(*source));
	if (source == NULL) {
		return NULL;
	}
	source->name = po_clone_string(pcb, name);
	if (source->name == NULL) {
		return NULL;
	}
	source->index = pcb->next_logical_source++;
	source->next = pcb->logical_sources;
	pcb->logical_sources = source;
	return source;
}

static void pp_line(Poco_cb* pcb, char* line, char* word_buf)
{
	File_stack* file = pcb->t.file_stack;
	PocoLogicalSource* mapped = NULL;
	long number = 0;

	line = po_skip_space(line);
	if (line == NULL) {
		goto malformed;
	}
	/* Expand arguments just as ordinary tokens, keeping enough room to
	 * grow the replacement even when the original directive was indented. */
	memmove(pcb->t.line_b1, line, strlen(line) + 1);
	line = (char*)prep_line(pcb, (UBYTE*)pcb->t.line_b1, (UBYTE*)word_buf, LINE_MAX);
	PO_CHECK_ABORT_VOID(pcb);
	line = po_skip_space(line);
	if (line == NULL || *line < '0' || *line > '9') {
		goto malformed;
	}
	do {
		int digit = *line++ - '0';

		if (number > (INT32_MAX - digit) / 10) {
			goto malformed;
		}
		number = number * 10 + digit;
	} while (*line >= '0' && *line <= '9');
	if (number == 0) {
		goto malformed;
	}
	line = po_skip_space(line);
	if (line != NULL) {
		char name[SZTOKE];
		short length;
		short type;
		char* end;

		if (*line != '"') {
			goto malformed;
		}
		end = tokenize_word(line, word_buf, name, &length, &type, false);
		if (end == NULL || type != TOK_QUO || end[-1] != '"' ||
			po_skip_space(end) != NULL) {
			goto malformed;
		}
		if (memchr(name, '\0', (size_t)length) != NULL) {
			goto malformed;
		}
		mapped = pp_logical_source(pcb, name);
		if (mapped == NULL) {
			return;
		}
	} else if (file->presumed_name == NULL && file->pred != NULL &&
			   !(file->pred->flags & FSF_ISLIB)) {
		mapped = pp_logical_source(pcb, file->name);
		if (mapped == NULL) {
			return;
		}
	}

	if (mapped != NULL) {
		file->presumed_name = mapped->name;
		file->source_index = mapped->index;
	}
	file->line_count = number - 1;
	return;

malformed:
	pp_say_fatal(pcb, "expected #line followed by a decimal line from 1 to 2147483647 and an optional file name");
}

/*****************************************************************************
 * feed a line to the preprocessor, we know it starts with a sharp character.
 ****************************************************************************/
static void feed_preproc(Poco_cb* pcb, char* line, char* word_buf)
{
	SHORT ttype;

	line = po_skip_space(++line); /*skip to first token */

	/* sharp followed by all white space is compiler comment*/

	if (line != NULL) {
		line = tokenize_word(line, word_buf, NULL, NULL, &ttype, true);

		/* define */

		if (po_eqstrcmp(word_buf, "define") == 0 && pcb->t.out_of_it == 0) {
			pp_define(pcb, line, word_buf);
		}

		/* include */

		else if (po_eqstrcmp(word_buf, "include") == 0 && pcb->t.out_of_it == 0) {
			pp_include(pcb, line, word_buf);
		}

		/* undef */

		else if (po_eqstrcmp(word_buf, "undef") == 0 && pcb->t.out_of_it == 0) {
			pp_undef(pcb, line, word_buf);
		}

		/* error */

		else if (po_eqstrcmp(word_buf, "error") == 0 && pcb->t.out_of_it == 0) {
			line = po_skip_space(line);
			if (line != NULL) {
				if (line != NULL) {
					pp_say_fatal(pcb, "#error: %s", line);
					PO_CHECK_ABORT_VOID(pcb);
				} else {
					pp_say_fatal(pcb, forced_fatal);
					PO_CHECK_ABORT_VOID(pcb);
				}
			}
		}
		/* line */

		else if (po_eqstrcmp(word_buf, "line") == 0 && pcb->t.out_of_it == 0) {
			pp_line(pcb, line, word_buf);
		}

		/* pragma */

		else if (po_eqstrcmp(word_buf, "pragma") == 0 && pcb->t.out_of_it == 0) {
			pp_pragma(pcb, line, word_buf);
		}

		/* ifdef */

		else if (po_eqstrcmp(word_buf, "ifdef") == 0) {
			pp_ifdef(pcb, line, word_buf, true);
		}

		/* ifndef */

		else if (po_eqstrcmp(word_buf, "ifndef") == 0) {
			pp_ifdef(pcb, line, word_buf, false);
		}

		/* if */

		else if (po_eqstrcmp(word_buf, "if") == 0) {
			register Conditional* con;

			con = po_memalloc(pcb, sizeof(Conditional));
			con->else_state = false;
			con->next = pcb->t.ifdef_stack;
			pcb->t.ifdef_stack = con;

			/* inside a skipped group the expression is not evaluated, as
			 * in C: the group is false, and so is everything in it */
			if (pcb->t.out_of_it > 0 || 0 == (con->state = pp_if(pcb, line, word_buf))) {
				con->state = false;
				pcb->t.out_of_it++;
			}
		}

		/* elif */

		else if (po_eqstrcmp(word_buf, "elif") == 0) {
			register Conditional* con;

			if (NULL == (con = pcb->t.ifdef_stack)) {
				pp_say_fatal(pcb, else_unmatched);
			}
			PO_CHECK_ABORT_VOID(pcb);

			if (con->else_state == PP_NO_ELSE_SEEN) {
				if (con->state) {
					con->state = false;
					con->else_state = PP_DONE_ELIF;
					++pcb->t.out_of_it;
				} else if (pcb->t.out_of_it == 1) {
					/* the group's own false branch is all that is skipped:
					 * C evaluates this #elif */
					if (0 != (con->state = pp_if(pcb, line, word_buf))) {
						--pcb->t.out_of_it;
					}
				}
				/* else an enclosing group is skipped: not evaluated */
			} else if (con->else_state == PP_DONE_ELSE) {
				pp_say_fatal(pcb, elif_after_else);
			}
			PO_CHECK_ABORT_VOID(pcb);
		}

		/* else */

		else if (po_eqstrcmp(word_buf, "else") == 0) {
			register Conditional* con;

			if (NULL == (con = pcb->t.ifdef_stack)) {
				pp_say_fatal(pcb, else_unmatched);
			}
			PO_CHECK_ABORT_VOID(pcb);

			if (con->else_state ==
				PP_NO_ELSE_SEEN) { /* C *almost* has the grace of APL.  Consider the next line...*/
				pcb->t.out_of_it += (con->state = !con->state) ? -1 : 1;
			} else if (con->else_state == PP_DONE_ELSE) {
				pp_say_fatal(pcb, else_multiple);
			}
			PO_CHECK_ABORT_VOID(pcb);

			con->else_state = PP_DONE_ELSE;
		}

		/* endif */

		else if (po_eqstrcmp(word_buf, "endif") == 0) {
			register Conditional* con;

			if ((con = pcb->t.ifdef_stack) == NULL) {
				pp_say_fatal(pcb, endif_unmatched);
			}
			PO_CHECK_ABORT_VOID(pcb);

			if (!con->state) {
				--pcb->t.out_of_it;
			}
			pcb->t.ifdef_stack = con->next;
			po_freemem(con);
		}

		/* unknown pp command */

		else if (pcb->t.out_of_it == 0) {
			pp_say_fatal(pcb, ppcmd_unknown, word_buf);
			PO_CHECK_ABORT_VOID(pcb);
		}
	}
}

/*****************************************************************************
 * free all memory allocated by the preprocessor.
 ****************************************************************************/
void po_free_pp(Poco_cb* pcb)
{
	register File_stack* fp;

	while ((fp = pcb->t.file_stack) != NULL) /*only meaningful during error abort*/
	{
		free_string(fp->name);
		if (fp->flags & FSF_ISFILE) {
			fclose(fp->source.file);
		}
		pcb->t.file_stack = fp->pred;
		po_freemem(fp);
	}

	po_freelist(&pcb->t.ifdef_stack); /*this also only meaningful during abort*/

	free_hash_list(pcb->t.define_list);
}

/*****************************************************************************
 * fire up the preprocessor, do pre-defined symbols & #include for main file.
 ****************************************************************************/
static void po_init_pp_defines(Poco_cb* pcb)
{
	char wrkstr[256];
	register Names* cldefs;


	pcb->t.out_of_it = 0;
	pcb->t.native_region = false;

	/*
	 * do pre-defined symbols passed to us by our parent...
	 */

	cldefs = pcb->t.pre_defines;
	while (cldefs) {
		sprintf(wrkstr, "#define %s", cldefs->name);
		feed_preproc(pcb, wrkstr, pcb->t.line_b2);
		cldefs = cldefs->next;
	}

	/*
	 * do our special pre-defines that can't be #undef'd or redefined...
	 */

	pp_add_new_ts(pcb, "__POCO__", VRSN_STR, 0, TSFL_ISBUILTIN);
	pp_add_new_ts(pcb, "__FILE__", "\001", 0, TSFL_ISBUILTIN + TSFL_ISSPECIAL);
	pp_add_new_ts(pcb, "__LINE__", "\002", 0, TSFL_ISBUILTIN + TSFL_ISSPECIAL);
	pp_add_new_ts(pcb, "__DATE__", "\003", 0, TSFL_ISBUILTIN + TSFL_ISSPECIAL);
	pp_add_new_ts(pcb, "__TIME__", "\004", 0, TSFL_ISBUILTIN + TSFL_ISSPECIAL);
	pp_add_new_ts(pcb, "NULL", "\005", 0, TSFL_ISBUILTIN + TSFL_ISSPECIAL);
#if defined(DEVELOPMENT)
	pp_add_new_ts(pcb, "cdecl", "\0", 0, TSFL_ISBUILTIN);
#endif

	/*
	 * do our more mundane pre-defines; these could be undef'd or redef'd by
	 * the poco program if it really wanted/needed to.	these things are mostly
	 * provided as a convenience...
	 */

	sprintf(wrkstr, "#define PATH_SIZE %d", (int)PATH_SIZE);
	feed_preproc(pcb, wrkstr, pcb->t.line_b2);
	feed_preproc(pcb, "#define Array_els(a) (sizeof((a))/sizeof((a)[0]))", pcb->t.line_b2);
	feed_preproc(pcb, "#define TRUE  1", pcb->t.line_b2);
	feed_preproc(pcb, "#define FALSE 0", pcb->t.line_b2);
}

static void po_init_pp_libraries(Poco_cb* pcb)
{
	if (pcb->builtin_lib != NULL) {
		feed_preproc(pcb, "#pragma poco library <poco$builtin>", pcb->t.line_b2);
	}
}

bool po_init_pp(Poco_cb* pcb, char* filename)
{
	char wrkstr[256];

	po_init_pp_defines(pcb);

	/*
	 * do #include of root file...
	 * do #pragma for builtin libraries.
	 */

	sprintf(wrkstr, "#include <%s>", filename);
	feed_preproc(pcb, wrkstr, pcb->t.line_b2);
	po_init_pp_libraries(pcb);

	return true;
}

bool po_init_pp_buffer(Poco_cb* pcb, char* source_name, const char* source, size_t source_length)
{
	po_init_pp_defines(pcb);
	new_buffer_stack_entry(pcb, source, source_length, source_name);
	po_init_pp_libraries(pcb);

	return true;
}

/*****************************************************************************
 * get next input line, feed to preproc or prep_line, return prep'd line.
 *
 *	 to process the builtin libraries, the compile_poco routine will init
 *	 the preprocessor (po_init_pp), and will then set library_protos.lib to
 *	 the pointer passed by our parents.  the po_init_pp call opens the main
 *	 input file, but does not cause a read from it.  thus, when po_pp_next_line
 *	 is called the first time, it will begin getting data from the builtin
 *	 library protos first (if our parent passed a non-NULL lib pointer).
 *	 this has done away with the old indirection method of obtaining lines
 *	 (wherein pcb->next_line was a pointer to either po_pp_next_line or a
 *	 routine to get a proto line).	now, this routine is the sole source of
 *	 input from the parser's point of view; herein we decide whether to get
 *	 a line from a library proto or from the input stream.
 *
 * NOTE:
 *	 proto lines are subject to the following restrictions:
 *	   - preprocessor macro substitution IS NOT DONE on proto lines!
 *	   - proto lines cannot be completely blank
 *	   - proto lines cannot contain comments (except #-type lines, which can)
 *	   - proto lines may contain preprocessor commands, providing the sharp
 *		 character is in the first column
 *	   - proto lines CANNOT contain a "#pragma library" statement, nested
 *		 library processing is not allowed
 *	   - if the proto line is a function prototype, it must have a non-NULL
 *		 function pointer in the 'func' field
 *	   - if a proto line is not a function prototype (eg, a typedef,
 *		 a #define, etc), the 'func' pointer should be NULL
 ****************************************************************************/
char* po_pp_next_line(Poco_cb* pcb)
{
	File_stack* fs;
	char* instring;

	do {
		PO_CHECK_ABORT(pcb, NULL);
		if ((fs = pcb->t.file_stack) == NULL) { /* all out of input */
			return NULL;
		}

		if (fs->flags & FSF_ISLIB) {
			instring = po_get_libproto_line(pcb);
		} else {
			instring = po_get_csource_line(pcb);
		}

		if (instring == NULL) {
			prev_file_stack_entry(pcb);
		} else {
			pcb->t.line_buf = instring = po_skip_space(instring);
			if (instring != NULL) {
				if (*instring == '#') {
					feed_preproc(pcb, instring, pcb->t.line_b2);
					instring = NULL;
				} else {
					if (pcb->t.out_of_it) {
						instring = NULL;
					} else {
						if (fs->flags & FSF_MACSUB) {
							instring = prep_line(pcb, pcb->t.line_b1, pcb->t.line_b2, LINE_MAX);
							instring = po_skip_space(instring);
						}
					}
				}
			}
		}
	} while (instring == NULL);

	return (pcb->t.line_buf = instring);
}
