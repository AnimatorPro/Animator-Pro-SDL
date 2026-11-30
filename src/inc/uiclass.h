/* uiclass.h - class plane spike (UI_CLASS_SPIKE).
 *
 * Every pixel of the screen, and of the backing-store rasters of windows on
 * it, carries a class byte beside its index:
 *   UIC_PIC - the index is a colour of the picture's palette;
 *   UIC_UI  - the index is an entry of the UI table (251-255 are the menu
 *             colours, 250 the current colour, the rest mirror the picture).
 * The class plane of a tagged raster sits directly after its index plane:
 * bp[0] + psize.  The raster library writes the current class into it at
 * the moment it writes an index.  Presentation converts with
 * table[class][index] and draws the cursor sprite last.
 *
 * Only built with -DUI_CLASS_SPIKE.  This is a spike, not the design later
 * code builds on.
 */
#ifndef UICLASS_H
#define UICLASS_H

#ifdef UI_CLASS_SPIKE

#include <stdbool.h>
#include <stdint.h>

#include "raster.h"
#include "rastlib.h"

enum { UIC_PIC = 0, UIC_UI = 1 };

/* Raster type of a tagged bytemap (backing store of windows on a tagged
 * screen).  A type of its own so that blits between it and plain bytemaps
 * dispatch through its library. */
#define RT_TAGGED_BYTEMAP 8

/* Current class and its scope.  push returns the previous class. */
int pj_uiclass_get(void);
int pj_uiclass_push(int cls);
void pj_uiclass_pop(int previous);

/* The class plane of r, or NULL when r is not a tagged raster. */
UBYTE* pj_uiclass_plane(const Raster* r);

/* Library for the screen: wraps base (which keeps its own non-pixel
 * entries).  The screen's buffer must hold 2 * psize bytes. */
Rastlib* pj_uiclass_screen_lib(const Rastlib* base);

/* Open a tagged bytemap: one allocation of index plane + class plane. */
Errcode pj_open_tagged_bytemap(Rasthdr* spec, Bytemap* bm);

/* UI table entries 250-255.  Entry 250 follows the picture colour given. */
void pj_uiclass_set_menu_rgb(const UBYTE rgb[5][3]);
void pj_uiclass_set_ccolor(Pixel pic_index);

/* Cursor sprite.  cel is any raster readable with GET_DOT; index 0 is
 * transparent; 250-255 are UI entries; other indices go through xlat[]
 * (the cursor translation table) into the picture palette. */
void pj_uiclass_sprite_set(Raster* cel, int x, int y, const Pixel* xlat);
void pj_uiclass_sprite_hide(void);

/* Convert w x h pixels of index plane + class plane into XRGB8888 using the
 * picture palette pic[256] (0x00RRGGBB) and the UI table, then draw the
 * sprite.  out_pitch is in pixels. */
void pj_uiclass_present(const UBYTE* index, const UBYTE* cls, int src_pitch, int w, int h,
						const uint32_t pic[256], uint32_t* out, int out_pitch);

/* Same conversion, the whole screen, for tests: uses the screen raster set
 * by pj_uiclass_set_screen() and the picture palette pic[]. */
void pj_uiclass_set_screen(Raster* screen);
Raster* pj_uiclass_screen(void);

/* quickdat.c: the home panel opened outside its menu loop, for tests. */
Errcode spike_open_quick_menu(void);
void spike_close_quick_menu(void);

#endif /* UI_CLASS_SPIKE */

#endif /* UICLASS_H */
