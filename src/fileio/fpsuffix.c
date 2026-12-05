#include "filepath.h"

char* fix_suffix(char* path)
/* returns a pointer to the suffix of the path's last name, or to the
 * string's terminating 0 if there is no suffix.  The suffix is left whole:
 * names are not limited to a dot plus three characters. */
{
	return pj_get_path_suffix(path);
}
