/* browse.c - The Browse items: open the Media Shelf on the flic or cel path
   and load what it returns. */

#include <string.h>
#include "jimk.h"
#include "browse.h"
#include "errcodes.h"
#include "flicel.h"
#include "shelf_screen.h"

void go_browse(void)
/* do browse menu with default action to load */
{
	char name[PATH_SIZE];
	Vset_path cpath;

	Vset_path celpath;
	Errcode err;

	vset_get_pathinfo(FLI_PATH, &cpath);
	err = shelf_browse(cpath.path, SHELF_KIND_FLIC, name, sizeof(name), &cpath.scroller_top);
	if (err == SHELF_AS_CEL) {
		/* AS CEL: loaded as the cel, as the cel shelf's LOAD does */
		if (load_the_cel(name) >= Success) {
			vset_get_pathinfo(CEL_PATH, &celpath);
			strcpy(celpath.path, name);
			vset_set_pathinfo(CEL_PATH, &celpath);
		}
		strcpy(cpath.path, name);
	} else if (err >= Success) {
		if (confirm_dirty_load()) {
			resize_load_fli(name);
		}
		strcpy(cpath.path, name);
	}
	vset_set_pathinfo(FLI_PATH, &cpath);
}

Errcode go_browse_cels(void)
/* do browse menu with default action to load */
{
	Errcode err;
	char name[PATH_SIZE];
	Vset_path cpath;

	vset_get_pathinfo(CEL_PATH, &cpath);
	if ((err = shelf_browse(cpath.path, SHELF_KIND_CEL, name, sizeof(name),
							&cpath.scroller_top)) >= Success) {
		err = load_the_cel(name);
		strcpy(cpath.path, name);
	}
	vset_set_pathinfo(CEL_PATH, &cpath);
	return err;
}
