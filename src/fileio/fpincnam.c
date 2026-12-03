#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "filepath.h"

int pj_inc_filename(char* path)
{
	char* pt;
	char* name;
	char suffix[PATH_SIZE];
	char numbuf[32];
	int numend, digilen;
	long number;

	name = pj_get_path_name(path);
	pt = fix_suffix(name);
	snprintf(suffix, sizeof(suffix), "%s", pt);
	*pt = 0;
	digilen = 0;

	while (pt > name && isdigit((unsigned char)pt[-1])) {
		--pt;
		++digilen;
	}

	numend = 8 - (pt - name); /* what is left for number */
	if (digilen < 2) {
		digilen = 2;
	}
	if (digilen > (int)sizeof(numbuf) - 1) {
		digilen = sizeof(numbuf) - 1;
	}
	number = atol(pt) + 1;
	if (number > 9999999) { /* just for safety */
		number = 9999999;
	}

	numend -= sprintf(numbuf, "%0*ld", digilen, number);
	if (numend < 0) {
		pt += numend;
		if (pt < name) {
			pt = name;
		}
	}

	sprintf(pt, "%s%s", numbuf, suffix);
	return (number);
}
