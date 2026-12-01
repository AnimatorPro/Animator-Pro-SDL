#include <string.h>
#include "memory.h"
#include "present.h"
#include "rastcurs.h"
#include "wndo.h"

/* min difference color threshold */
#define SEE_T (24 * 24)

#define OPAQUE 0xFF000000u

bool mc_rgbs_visible(const Rgb3* rgbs)
/* Are colors distinct enough from each other? */
{
	int i, j;

	for (i = 0; i < NUM_MUCOLORS; ++i) {
		if (i == MC_RED) { /* let menu red be invisible if it wants... */
			continue;
		}
		for (j = 0; j < NUM_MUCOLORS; ++j) {
			if (j == MC_RED || i == j) {
				continue;
			}
			if (color_dif(&rgbs[i], &rgbs[j]) < SEE_T) {
				return false;
			}
		}
	}
	return true;
}

static void closest_mucolors(const Cmap* cmap, const Rgb3* ideals, Pixel* out, bool force_unique)
{
	Pixel ignores[NUM_MUCOLORS];
	Rgb3 ideal;
	int i;

	for (i = 0; i < NUM_MUCOLORS; ++i) {
		if (force_unique) {
			ideal = ideals[i];
			out[i] = (Pixel)closestc_excl(&ideal, (Rgb3*)cmap->ctab, cmap->num_colors, ignores, i);
			ignores[i] = out[i];
		} else {
			out[i] = (Pixel)closestc(&ideals[i], cmap->ctab, cmap->num_colors);
		}
	}
}

void mc_legacy_indices(const Cmap* cmap, const Rgb3* ideals, Pixel out[NUM_MUCOLORS])
{
	Rgb3 found[NUM_MUCOLORS];
	int i;

	closest_mucolors(cmap, ideals, out, false);
	for (i = 0; i < NUM_MUCOLORS; ++i) {
		found[i] = cmap->ctab[out[i]];
	}
	if (!mc_rgbs_visible(found)) {
		closest_mucolors(cmap, ideals, out, true);
	}
}

/**** the UI table ****/

void mc_build_ui_table(const uint32_t pic[256], const Rgb3* ideals, Pixel ccolor,
					   uint32_t out[256])
{
	int i;

	for (i = 0; i < 256; ++i) {
		out[i] = OPAQUE | (pic[i] & 0xFFFFFFu);
	}
	out[CURS_CCOLOR] = OPAQUE | (pic[ccolor] & 0xFFFFFFu);
	for (i = 0; i < NUM_MUCOLORS; ++i) {
		out[FIRST_MUCOLOR + i] = OPAQUE | ((uint32_t)ideals[i].r << 16) |
								 ((uint32_t)ideals[i].g << 8) | (uint32_t)ideals[i].b;
	}
}

static const Pixel* ui_ccolor;
static Wscreen* ui_screen; /* the screen whose menu colours are presented */

void mc_track_ccolor(const Pixel* pccolor)
{
	ui_ccolor = pccolor;
}

void mc_refresh_ui_table(Wscreen* s)
{
	const uint32_t* table = pj_present_table();
	uint32_t ui[256];

	if (s == NULL || s->mc_ideals == NULL) {
		return;
	}
	mc_build_ui_table(table, s->mc_ideals, ui_ccolor != NULL ? *ui_ccolor : CURS_CCOLOR, ui);
	if (memcmp(ui, table + 256, sizeof(ui)) != 0) {
		pj_present_set_ui_table(ui);
	}
}

static void refresh_ui_screen(void)
{
	mc_refresh_ui_table(ui_screen);
}

void mc_attach_ui_table(Wscreen* s)
{
	if (ui_screen != NULL) {
		return;
	}
	ui_screen = s;
	pj_present_set_ui_refresh(refresh_ui_screen);
	refresh_ui_screen();
}

void mc_detach_ui_table(Wscreen* s)
{
	if (s == NULL || ui_screen != s) {
		return;
	}
	pj_present_set_ui_refresh(NULL);
	pj_present_set_ui_table(NULL);
	ui_screen = NULL;
}

void set_new_mucolors(Rgb3* new_ideals, Wscreen* s)

/* loads a new set of menu colors into a screen's mc_ideals array and shows
 * them in every menu at once, through the UI table */
{
	pj_copy_bytes(new_ideals, s->mc_ideals, sizeof(Rgb3) * NUM_MUCOLORS);
	++s->mc_csetid;
	if (s == ui_screen) {
		mc_refresh_ui_table(s);
	}
}
