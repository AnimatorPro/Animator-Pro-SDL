#include "errcodes.h"
#include "filepath.h"
#include "pj_sdl.h"
#include "reqlib.h"
#include "vsetfile.h"
#include <string.h>

/* Native file dialog using, and updating, the remembered path for path_type.
 * Returns a static path buffer, or NULL on cancel (the remembered path is then
 * left unchanged). On SAVE with force_suffix, a name without a suffix gets the
 * first concrete suffix of suffi appended. */
char* vset_file_dialog(Pj_dialog_mode mode, char* prompt, char* suffi, char* button,
					   int path_type, char* outpath, bool force_suffix)
{
	static Vset_path cpath;
	static char chosen[PATH_SIZE];
	char patterns[PATH_SIZE];
	char filter_name[PATH_SIZE];
	char suffix[PATH_SIZE];

	if (vset_get_pathinfo(path_type, &cpath) < Success) {
		cpath.path[0] = '\0';
	}
	if (pj_dialog_suffi_to_patterns(suffi, patterns, sizeof(patterns)) < Success) {
		strcpy(patterns, "*");
	}
	if (pj_dialog_filter_name(suffi, filter_name, sizeof(filter_name)) < Success) {
		strcpy(filter_name, "All files");
	}

	char* picked = pj_dialog_file(mode, prompt, button, filter_name, patterns, cpath.path);
	if (picked == NULL) {
		return NULL;
	}

	size_t len = strlen(picked);
	if (len >= sizeof(chosen)) {
		return NULL;
	}
	memcpy(chosen, picked, len + 1);

	if (mode == PJ_DIALOG_SAVE && force_suffix && *pj_get_path_suffix(chosen) == '\0'
		&& pj_dialog_first_suffix(suffi, suffix, sizeof(suffix)) >= Success) {
		if (len + strlen(suffix) >= sizeof(chosen)) {
			return NULL;
		}
		strcat(chosen, suffix);
	}

	strcpy(cpath.path, chosen);
	vset_set_pathinfo(path_type, &cpath);
	if (outpath != NULL) {
		strcpy(outpath, chosen);
	}
	return chosen;
}
