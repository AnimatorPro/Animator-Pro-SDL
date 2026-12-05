/*****************************************************************************
 * POCOGVAR.C - Builtin lib routines to support Poco global string vars.
 *
 *	 Notes:
 *		Global string variables store data longer than the duration of the
 *		poco program that sets them (indeed, they live longer than a single
 *		host execution).  They are useful for communicating between related
 *		sets of poco programs, for storing user preferences, and for building
 *		auto-restart checkpointing kind of systems into a program.	Since they
 *		exist primarily to provide convenience, the routines in this module
 *		take a pretty mellow attitude towards failure.	If a given request
 *		cannot be serviced due to file I/O errors, we don't set builtin_err
 *		to shut down the whole show, we just report Err_not_found on a
 *		retrieval, or flat-out ignore the error on a store.
 *
 *		The global string vars come in two flavors, permanent and temporary.
 *		The permanent vars are stored in a file in the preferences directory
 *		(where aa.cfg lives); nothing makes them go away except an explicit
 *		delete request.  Older builds kept that file in the resource
 *		directory; it is read from there once, when the preferences copy does
 *		not exist yet, and the next save writes the preferences copy.  The
 *		temporary ones are stored in a PJ tempfile (device '=:', named by
 *		gvar_temp_name in tempname.c).  It is one of the state_temp_files, so
 *		it is deleted with the rest of the session's temp files when Animator
 *		quits without saving its state, and kept when an Exit saves it.
 *
 *		The logic for maintaining these variables is cheesy to the max.  The
 *		first time a poco program makes a call to a routine in this library,
 *		all the global vars from both files are loaded into a linked list.
 *		When changes are made (ie, VarSet, VarDelete), the changes are made
 *		to the linked list, and a change counter is incremented.  When the
 *		poco program ends, the library cleanup routine is called, and this
 *		routine dumps all the variables back into the two files, if the
 *		change counter is non-zero.  The logic for deleting a variable is
 *		also pretty cheesy:  we free up the value string, and then set the
 *		name field in the Globallv structure to '\0' to indicate the var has
 *		been deleted.  We don't unlink the var from the list, we just leave
 *		the 'tombstone' entry linked in for simplicity.  When the list is
 *		saved, the tombstones are skipped so that deleted vars don't get
 *		written out to the files.
 ****************************************************************************/

/*----------------------------------------------------------------------------
 * include the usual header files...
 *--------------------------------------------------------------------------*/

#include <stdio.h>
#include <string.h>

#include "errcodes.h"
#include "pocolib.h"
#include "memory.h"
#include "filepath.h"
#include "jfile.h"
#include "jimk.h"
#include "resource.h"
#include "pj_sdl/pj_sdl.h"

/* Must follow every header that still declares the old global. */
#include "ani_builtin_err.h"

/*----------------------------------------------------------------------------
 * data and constants...
 *--------------------------------------------------------------------------*/

static char permfname[] = "aaperm.glv";

#define CHANGE_COUNT_LIMIT 50  // number of changes before auto-list-compaction
#define PERMVAR_FLAG '$'       // names starting with this outlive resets.

#define MAX_VNAME_LEN 256    // who needs a variable name bigger than this?
#define MAX_VVALUE_LEN 1536  // 1.5k, because we're only g'teed 2k stack.

//! TODO: replace this linked list with the hashtable used by the poco FFI code

typedef struct globalv {
	struct globalv* next;
	char* value;
	char name[1];  // not really 1, just defines start of string.
} Globalv;

static Globalv* varlist = NULL;
static Globalv* listnext = NULL;
static int listchangecount = 0;

/*----------------------------------------------------------------------------
 * code...
 *--------------------------------------------------------------------------*/

/*****************************************************************************
 * alloc memory for a string and copy the existing string into it.
 ****************************************************************************/
static char* new_value(char* value)
{
	char* newvalue = pj_malloc(1 + strlen(value));
	if (NULL == newvalue) {
		return NULL;
	}
	strcpy(newvalue, value);
	return newvalue;
}

/*****************************************************************************
 * alloc a new global var, copy the name and value into it.
 ****************************************************************************/
static Globalv* new_global_var(char* name, char* value)
{
	Globalv* newvar = pj_malloc(sizeof(Globalv) + strlen(name));

	if (NULL == newvar) {
		return NULL;
	}
	strcpy(newvar->name, name);

	newvar->value = new_value(value);
	if (NULL == newvar->value) {
		pj_free(newvar);
		return NULL;
	}

	newvar->next = varlist;
	varlist = newvar;
	return newvar;
}

/*****************************************************************************
 * path of the permanent vars file, in the preferences directory.
 ****************************************************************************/
static void perm_file_path(char* path)
{
	snprintf(path, PATH_SIZE, "%s%s%s", pj_sdl_preferences_path(), DIR_DELIM_STR, permfname);
}

/*****************************************************************************
 * path of the temporary vars file, resolved into the temp directory.
 ****************************************************************************/
static void temp_file_path(char* path)
{
	get_full_path(gvar_temp_name, path);
}

/*****************************************************************************
 * write nullterm'd string (including nullterm char) to file.
 *	resist the temptation to change this to fputs, we have to preserve EOL
 *	chars as they exist in the variable data string.
 ****************************************************************************/
static void write_nt_string(FILE* ofile, char* str)
{
	do {
		fputc(*str, ofile);
	} while (*str++);
}

/*****************************************************************************
 * read a nullterm'd string of up to maxlen chars.
 *	resist the temptation to change this to fgets, we have to preserve EOL
 *	chars as they exist in the variable data string.
 ****************************************************************************/
static Errcode read_nt_string(FILE* ifile, char* str, int maxlen)
{
	int inchar;

	for (;;) {
		if (0 == --maxlen) {
			return Err_truncated;
		}

		inchar = fgetc(ifile);
		if (EOF == inchar) {
			return Err_eof;
		}

		if (0x00 == (*str++ = inchar)) {
			return Success;
		}
	}
}

/*****************************************************************************
 * dump list of global vars (if any) to the temp files.
 *	 if we have trouble opening the permenant data file, we return the error
 *	 status to the caller, in case this dump was triggered by a GlobalVarFlush.
 *	 if we have trouble opening the temporary file, we ignore it.
 ****************************************************************************/
static Errcode dump_global_vars(void)
{
	Errcode err = Success;
	FILE* opfile = NULL;  // file for permenant vars
	FILE* otfile = NULL;  // file for temporary vars
	FILE* to_file;        // holds one of the above
	Globalv* vl;
	Globalv* vlnext;
	char path[PATH_SIZE];

	if (NULL == varlist) {
		// no list, punt.
		return Success;
	}

	if (0 == listchangecount) {
		// unmodified list, just free it.
		goto FREE_LIST;
	}

	perm_file_path(path);
	opfile = fopen(path, "wb");
	if (opfile == NULL) {
		err = Err_create;
	}

	temp_file_path(path);
	otfile = fopen(path, "wb");  // we don't care about errors here.

	for (vl = varlist; vl != NULL; vl = vlnext) {
		if (vl->name[0]) {  // skip deleted-var tombstones
			to_file = (vl->name[0] == PERMVAR_FLAG) ? opfile : otfile;
			if (to_file != NULL) {
				write_nt_string(to_file, vl->name);   // we hope these writes
				write_nt_string(to_file, vl->value);  // work, but we don't care.
			}
		}
		vlnext = vl->next;
	}

FREE_LIST:

	if (opfile != NULL) {
		fclose(opfile);
	}
	if (otfile != NULL) {
		fclose(otfile);
	}

	for (vl = varlist; vl != NULL; vl = vlnext) {
		if (vl->name[0]) {
			pj_free(vl->value);
		}
		vlnext = vl->next;
		pj_free(vl);
	}

	listchangecount = 0;
	varlist = NULL;
	listnext = NULL;
	return err;
}

/*****************************************************************************
 * load vars from one of the var files, return TRUE if anything loaded.
 ****************************************************************************/
static bool load_a_file(const char* fname)
{
	bool anyloaded = false;
	FILE* ifile;
	char vname[MAX_VNAME_LEN];
	char vvalue[MAX_VVALUE_LEN];

	if (NULL == (ifile = fopen(fname, "rb"))) {
		return false;
	}

	for (;;) {
		if (Success != read_nt_string(ifile, vname, MAX_VNAME_LEN)) {
			goto ERROR_EXIT;
		}
		if (Success != read_nt_string(ifile, vvalue, MAX_VVALUE_LEN)) {
			goto ERROR_EXIT;
		}
		if (NULL == new_global_var(vname, vvalue)) {
			goto ERROR_EXIT;
		}
		anyloaded = true;
	}

ERROR_EXIT:

	fclose(ifile);
	return anyloaded;
}

/*****************************************************************************
 * load the global vars from the temp files into a linked list.
 ****************************************************************************/
static Errcode load_global_vars(void)
{
	bool anyloaded;
	Globalv* dmyvar;
	char path[PATH_SIZE];

	if (NULL != varlist) {   // should never happen, but if it does,
		dump_global_vars();  // this will keep everything in sync.
	}

	perm_file_path(path);
	if (pj_exists(path)) {
		anyloaded = load_a_file(path);  // load permenant vars
	} else {
		/* first run after the move: take the vars from the old location
		 * and count a change, so the next dump writes the new file. */
		make_resource_name(permfname, path);
		anyloaded = load_a_file(path);
		if (anyloaded) {
			listchangecount = 1;
		}
	}
	temp_file_path(path);
	anyloaded |= load_a_file(path);  // load temporary vars

	/*------------------------------------------------------------------------
	 * strange dept:
	 *	if we didn't load anything from the files, we add a dummy variable
	 *	then delete it.  this results in the varlist header pointing to the
	 *	tombstone of the deleted var, which is to say, it is not NULL.	the
	 *	net effect is that we won't try to load the files on every GetVar
	 *	call once we've determined that there's nothing to load.
	 *----------------------------------------------------------------------*/

	if (!anyloaded) {
		// add a dummy var,
		if (NULL == (dmyvar = new_global_var("x", "x"))) {
			return Err_no_memory;  // punt on failure.
		}
		pj_free(dmyvar->value);  // free up dummy value.
		dmyvar->name[0] = 0x00;  // indicate var deleted.
	}

	return Success;
}

/*****************************************************************************
 * save then reload global vars, po_compacts memory from deleted/modified vars.
 ****************************************************************************/
static Errcode po_compact_global_vars(void)
{
	Errcode err;
	if (Success > (err = dump_global_vars())) {
		return err;
	}
	return load_global_vars();
}

/*****************************************************************************
 * search the linked list for a variable of a given name.
 ****************************************************************************/
static Globalv* find_global_var(char* name)
{
	Globalv* vl;
	char firstchar = name[0];

	for (vl = varlist; vl != NULL; vl = vl->next) {
		if (firstchar == vl->name[0] && 0 == strcmp(name, vl->name)) {
			return vl;
		}
	}
	return NULL;
}

/*****************************************************************************
 * ErrCode GlobalVarGet(char *name, char *value);
 *	 search for the named variable and if found return its value in the
 *	 specified string.	if not found, the return string is unchanged.
 ****************************************************************************/
static Errcode po_gvar_get(char* name, char* value)
{
	Globalv* var;
	Errcode err;

	if (NULL == varlist) {
		err = load_global_vars();
		if (Success != err) {
			return err;
		}
	}

	if (NULL == name) {
		return builtin_err = Err_null_ref;
	}

	var = find_global_var(name);
	if (NULL == var) {
		return Err_not_found;
	}

	if (NULL == value) {
		return builtin_err = Err_null_ref;
	}

	strcpy(value, var->value);
	return Success;
}

/*****************************************************************************
 * ErrCode GlobalVarSet(char *name, char *value);
 *	 set the named variable to the specified value.
 ****************************************************************************/
static Errcode po_gvar_set(char* name, char* value)
{
	Errcode err;
	Globalv* var;
	char* newvalue;

	if (NULL == varlist) {
		err = load_global_vars();
		if (Success != err) {
			return err;
		}
	}

	if (NULL == name || NULL == value) {
		return builtin_err = Err_null_ref;
	}

	if (strlen(name) > MAX_VNAME_LEN || strlen(value) > MAX_VVALUE_LEN) {
		return builtin_err = Err_truncated;
	}

	if (NULL == (var = find_global_var(name))) {
		if (NULL == new_global_var(name, value)) {
			return Err_no_memory;
		}
	} else {
		if (strlen(value) <= strlen(var->value)) {  // copy in place if
			strcpy(var->value, value);              // it fits.
		} else {
			newvalue = new_value(value);
			if (NULL == newvalue) {
				return Err_no_memory;
			}
			pj_free(var->value);
			var->value = newvalue;
		}
	}

	if (++listchangecount > CHANGE_COUNT_LIMIT) {
		po_compact_global_vars();
	}
	return Success;
}

/*****************************************************************************
 * Errcode GlobalVarDelete(char *name);
 *	delete the named variable.
 ****************************************************************************/
static Errcode po_gvar_del(char* name)
{
	Errcode err;
	Globalv* var;

	if (NULL == varlist) {
		err = load_global_vars();
		if (Success != err) {
			return err;
		}
	}

	if (name == NULL) {
		return builtin_err = Err_null_ref;
	}

	if (name[0] == 0x00) {
		return Err_not_found;  // naughty caller passed an empty string!
	}

	var = find_global_var(name);
	if (NULL == var) {
		return Err_not_found;
	}

	pj_free(var->value);
	var->name[0] = 0x00;
	if (++listchangecount) {
		po_compact_global_vars();
	}

	return Success;
}

/*****************************************************************************
 *
 ****************************************************************************/
static Errcode po_gvar_next(char** nameptr, char** valueptr)
{
	Globalv* cur = listnext;

	if (cur == NULL) {
		return Err_not_found;
	}

	if (NULL == nameptr || NULL == valueptr) {
		return builtin_err = Err_null_ref;
	}

	*nameptr = cur->name;
	*valueptr = cur->value;

	listnext = cur->next;
	return Success;
}

/*****************************************************************************
 *
 ****************************************************************************/
static Errcode po_gvar_first(char** nameptr, char** valueptr)
{
	Errcode err;

	if (NULL == (listnext = varlist)) {
		err = load_global_vars();
		if (Success > err) {
			return err;
		}
		listnext = varlist;
	}

	return po_gvar_next(nameptr, valueptr);
}

/*----------------------------------------------------------------------------
 * library protos...
 *
 * Maintenance notes:
 *	To add a function to this library, add the pointer and prototype string
 *	TO THE END of the following list.  Then go to POCOLIB.H and add a
 *	corresponding prototype to the library structure typedef therein which
 *	matches the name of the structure below.  When creating the prototype
 *	in POCOLIB.H, remember that all arguments prototyped below as pointers
 *	must be defined as Popot types in the prototype in pocolib.h; any number
 *	of stars in the Poco proto still equate to a Popot with no stars in the
 *	pocolib.h prototype.
 *
 *	DO NOT ADD NEW PROTOTYPES OTHER THAN AT THE END OF AN EXISTING STRUCTURE!
 *	DO NOT DELETE A PROTOTYPE EVER! (The best you could do would be to point
 *	the function to a no-op service routine).  Breaking these rules will
 *	require the recompilation of every POE module in the world.  These
 *	rules apply only to library functions which are visible to POE modules
 *	(ie, most of them).  If a specific typedef name exists in pocolib.h, the
 *	rules apply.  If the protos are coded as a generic array of Lib_proto
 *	structs without an explicit typedef in pocolib.h, the rules do not apply.
 *--------------------------------------------------------------------------*/

PolibGlobalv po_libglobalv = {
	po_gvar_get,
	"ErrCode GlobalVarGet(char *name, char *value);",
	po_gvar_set,
	"ErrCode GlobalVarSet(char *name, char *value);",
	po_gvar_del,
	"ErrCode GlobalVarDelete(char *name);",
	po_compact_global_vars,
	"ErrCode GlobalVarFlush(void);",
	po_gvar_first,
	"ErrCode GlobalVarFirst(char **name, char **value);",
	po_gvar_next,
	"ErrCode GlobalVarNext(char **name, char **value);",
};

Poco_lib po_globalv_lib = {
	NULL,                        // -> next
	"Global Variable",           // Library name
	(const Lib_proto*)&po_libglobalv,  // pointer to jumptable/protos
	POLIB_GLOBALV_SIZE,          // number of functions in library
	NULL,                        // library init routine
	dump_global_vars,            // library cleanup routine
};
