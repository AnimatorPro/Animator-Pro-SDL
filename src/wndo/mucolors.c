#include <string.h>
#include "memory.h"
#include "present.h"
#include "rastcurs.h"
#include "tagrast.h"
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
static uint32_t ui_base[256]; /* what entries 0-249 show instead of the palette */
static bool ui_base_set;

void mc_track_ccolor(const Pixel* pccolor)
{
	ui_ccolor = pccolor;
}

void mc_refresh_ui_table(Wscreen* s)
{
	const uint32_t* table = pj_present_table();
	uint32_t ui[256];
	int i;

	if (s == NULL || s->mc_ideals == NULL) {
		return;
	}
	mc_build_ui_table(table, s->mc_ideals, ui_ccolor != NULL ? *ui_ccolor : CURS_CCOLOR, ui);
	if (ui_base_set) {
		for (i = 0; i < CURS_CCOLOR; ++i) {
			ui[i] = OPAQUE | (ui_base[i] & 0xFFFFFFu);
		}
	}
	if (memcmp(ui, table + 256, sizeof(ui)) != 0) {
		pj_present_set_ui_table(ui);
	}
}

static void refresh_ui_screen(void)
{
	mc_refresh_ui_table(ui_screen);
}

void mc_set_ui_base(const uint32_t base[256])
{
	ui_base_set = base != NULL;
	if (base != NULL) {
		memcpy(ui_base, base, sizeof(ui_base));
	}
	refresh_ui_screen();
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

/**** reads for legacy readers ****/

#define FLATTEN_CHUNK 256

/* Classes of width pixels of r's row y from x (in bounds).  False when r
 * carries none. */
static bool rast_classes(Raster* r, UBYTE* cls, Coor x, Coor y, Ucoor width)
{
	UBYTE* plane;

	if (r->type == RT_WINDOW || r->type == RT_ROOTWNDO) {
		wndo_get_class_hseg((Wndo*)r, cls, x, y, width);
		return true;
	}
	if ((plane = pj_tagrast_class_plane(r)) == NULL) {
		return false;
	}
	memcpy(cls, plane + (size_t)y * r->hw.bm.bpr + x, width);
	return true;
}

void mc_flatten_read(Raster* r, Pixel* buf, Coor x, Coor y, Ucoor width)
{
	UBYTE cls[FLATTEN_CHUNK];
	Pixel legacy[NUM_MUCOLORS];
	bool have_legacy = false;
	bool presented;
	Ucoor n, i;

	if (r == NULL || ui_screen == NULL || ui_screen->mc_ideals == NULL ||
		(Ucoor)y >= r->height || x >= (Coor)r->width) {
		return;
	}
	if (x < 0) {
		if ((Coor)width <= -x) {
			return;
		}
		buf -= x;
		width += x;
		x = 0;
	}
	if (x + width > r->width) {
		width = r->width - x;
	}
	/* the screen as presented: its root window or the raster under it */
	presented = (void*)r == (void*)ui_screen || r == (Raster*)ui_screen->viscel;
	while (width > 0) {
		n = width < FLATTEN_CHUNK ? width : FLATTEN_CHUNK;
		if (!rast_classes(r, cls, x, y, n)) {
			return;
		}
		if (presented) {
			/* views' true-colour pictures: their closest indices */
			pj_present_flatten_views(buf, cls, x, y, (int)n);
		}
		for (i = 0; i < n; ++i) {
			Pixel p = buf[i];

			if (cls[i] != PJ_CLASS_UI) {
				continue;
			}
			if (p >= FIRST_MUCOLOR && p < FIRST_MUCOLOR + NUM_MUCOLORS) {
				if (!have_legacy) {
					mc_legacy_indices(ui_screen->viscel->cmap, ui_screen->mc_ideals, legacy);
					have_legacy = true;
				}
				buf[i] = legacy[p - FIRST_MUCOLOR];
			} else if (p == CURS_CCOLOR && ui_ccolor != NULL) {
				buf[i] = *ui_ccolor;
			}
		}
		buf += n;
		x += n;
		width -= n;
	}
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
