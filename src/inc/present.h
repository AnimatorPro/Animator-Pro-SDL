/* present.h - converting the screen to 32-bit pixels for display.
 *
 * The screen is an index plane with an optional class plane.  Each pixel
 * is presented as table[(class << 8) | index]: one table of 2 * 256 XRGB
 * entries, the picture palette (class PJ_CLASS_PIC) followed by the UI
 * table (class PJ_CLASS_UI).  Entries carry an opaque alpha byte, so the
 * result can go straight into an ARGB8888 texture.
 *
 * The table is persistent.  It is rebuilt when the palette or the UI table
 * changes, not once per frame.  Until pj_present_set_ui_table() is called
 * the UI table mirrors the picture palette.  The owner of the UI table can
 * register a refresh function (pj_present_set_ui_refresh()) that is called
 * after every palette change and before every frame; it calls
 * pj_present_set_ui_table() only when its table is out of date.
 *
 * After the table lookup, pj_present_compose() runs the registered view
 * layers in the order they were added, then draws the cursor sprite.
 */
#ifndef PRESENT_H
#define PRESENT_H

#include <stdint.h>

/* Number of entries in the presentation table. */
#define PJ_PRESENT_TABLE_SIZE (2 * 256)

/* Most view layers registered at once. */
#define PJ_PRESENT_MAX_VIEW_LAYERS 8

/* Convert w x h pixels.  out_pitch is in uint32_t units; index_pitch and
 * cls_pitch are in bytes.  cls may be NULL: every pixel is then picture
 * class. */
void pj_present_compose(uint32_t* out, int out_pitch, int w, int h, const uint8_t* index,
						int index_pitch, const uint8_t* cls, int cls_pitch);

/* Set count picture palette entries from start, from rgb: 3 bytes (r, g, b)
 * per entry, 0-255.  While no UI table is set the UI half follows. */
void pj_present_set_palette(int start, int count, const uint8_t* rgb);

/* Set the UI table: 256 XRGB entries (the top byte is ignored).  NULL
 * makes the UI table mirror the picture palette again. */
void pj_present_set_ui_table(const uint32_t ui_rgb[256]);

/* Register fn to keep the UI table current (NULL: none).  It is called at
 * the end of pj_present_set_palette() and at the start of
 * pj_present_compose(), and may call pj_present_set_ui_table(). */
void pj_present_set_ui_refresh(void (*fn)(void));

/* The frame a view layer works on: pj_present_compose()'s arguments and
 * the current table. */
typedef struct pj_present_frame {
	uint32_t* out;
	int out_pitch;
	int w, h;
	const uint8_t* index;
	int index_pitch;
	const uint8_t* cls; /* NULL: all picture class */
	int cls_pitch;
	const uint32_t* table; /* PJ_PRESENT_TABLE_SIZE entries */
} Pj_present_frame;

typedef void (*Pj_present_layer_fn)(const Pj_present_frame* frame, void* data);

/* Register a view layer, run on every compose after the table lookup.
 * Returns 0, or -1 when PJ_PRESENT_MAX_VIEW_LAYERS are registered or fn is
 * NULL. */
int pj_present_add_view_layer(Pj_present_layer_fn fn, void* data);

/* Remove the layer registered with the same fn and data, if any. */
void pj_present_remove_view_layer(Pj_present_layer_fn fn, void* data);

/* Set the cursor sprite: w x h UI-table indices (pitch w), index 0
 * transparent.  The pixel at (hot_x, hot_y) of the image is drawn at screen
 * (x, y).  The image is not copied and must stay valid while it is set.
 * A NULL image or visible false draws no sprite. */
void pj_present_set_cursor_sprite(const uint8_t* image, int w, int h, int hot_x, int hot_y, int x,
								  int y, int visible);

/* For tests: the table pj_present_compose() reads, and how many times it
 * has been rebuilt. */
const uint32_t* pj_present_table(void);
unsigned long pj_present_table_rebuilds(void);

#endif /* PRESENT_H */
