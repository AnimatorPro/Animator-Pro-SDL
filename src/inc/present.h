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
 * True-colour views (pj_present_add_view) registered ahead of any other
 * layer, and not overlapping each other, are drawn in the lookup's own
 * pass instead, so that each of their pixels is written once.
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

/* A view's true-colour picture.  Per screen pixel inside the view's
 * rectangle: where the view's window does not own the pixel (a menu is on
 * top) the table lookup stands; a UI-class pixel keeps its UI colour; a
 * picture-class pixel whose index equals ref shows direct (then the ring,
 * if it covers the pixel); any other picture-class pixel keeps its palette
 * colour (paint since the picture was rendered). */
typedef struct pj_present_ring_px {
	int x, y;     /* view coordinates */
	uint32_t rgb; /* XRGB, or PJ_PRESENT_RING_CONTRAST */
} Pj_present_ring_px;

/* A ring pixel's rgb: white, or black where the direct colour under it is
 * light (pj_present_ring_contrast), chosen as the frame is composed. */
#define PJ_PRESENT_RING_CONTRAST 0x01000000u

/* The contrast ring's colour over direct colour under (XRGB): 0x000000
 * when its luma (0.299 R + 0.587 G + 0.114 B) is 128 or more, else
 * 0xFFFFFF. */
uint32_t pj_present_ring_contrast(uint32_t under);

typedef struct pj_present_view {
	int x, y, w, h;         /* screen rectangle */
	const uint32_t* direct; /* w x h XRGB, pitch w */
	const uint8_t* ref;     /* w x h indices, pitch w */
	/* Which pixels of view row vy the view's window owns on screen:
	 * out[0..w) non-zero where it does.  NULL: all of them. */
	void (*visible_row)(void* data, int vy, uint8_t* out);
	void* visible_data;
	uint8_t* row; /* w bytes of scratch for visible_row */
	const Pj_present_ring_px* ring;
	int ring_count;
} Pj_present_view;

/* The view layer function: data is a Pj_present_view. */
void pj_present_view_layer(const Pj_present_frame* frame, void* view);

/* pj_present_add_view_layer(pj_present_view_layer, view), and its remove. */
int pj_present_add_view(Pj_present_view* view);
void pj_present_remove_view(Pj_present_view* view);

/* For a reader of the presented screen (a screen save): buf holds width
 * indices of screen row y from x, cls their classes (NULL: all picture).
 * Each pixel a registered view shows in direct colour becomes the palette
 * index closest to that colour. */
void pj_present_flatten_views(uint8_t* buf, const uint8_t* cls, int x, int y, int width);

/* Set the cursor sprite: w x h UI-table indices (pitch w), index 0
 * transparent.  The pixel at (hot_x, hot_y) of the image is drawn at screen
 * (x, y).  The image is not copied and must stay valid while it is set.
 * A NULL image or visible false draws no sprite. */
void pj_present_set_cursor_sprite(const uint8_t* image, int w, int h, int hot_x, int hot_y, int x,
								  int y, int visible);

/* For tests: whether the cursor sprite is drawn now. */
int pj_present_cursor_sprite_visible(void);

/* For tests: where the cursor sprite's image is drawn (its top left);
 * false, and nothing stored, when it is not drawn. */
int pj_present_cursor_sprite_at(int* x, int* y);

/* Whether the screen needs presenting.  Anything that changes what
 * pj_present_compose() would make calls pj_present_invalidate(): the
 * palette and UI table, view layers coming and going (here), every write
 * to the screen raster or to a window on it (pj_present_screen_written,
 * from the tagged screen library and the window library), and the owners
 * of view pictures when they change them.  The cursor sprite and the
 * views' rings are compared with the ones last presented instead, so
 * hiding and showing them again in the same place changes nothing. */
void pj_present_invalidate(void);

/* A write to the screen or to a window on it: invalidates, and counts. */
void pj_present_screen_written(void);

/* Between pj_present_ignore_writes(1) and pj_present_ignore_writes(0)
 * (they nest), screen writes neither invalidate nor count: a cursor drawn
 * and taken off again in the same place changes nothing. */
void pj_present_ignore_writes(int on);

/* How many pj_present_screen_written() calls there have been: unchanged
 * means no window's pixels changed in between. */
unsigned long pj_present_screen_writes(void);

/* Whether anything changed since pj_present_shown(): invalidated, or the
 * cursor sprite is not the one presented.  Brings the UI table up to date
 * first. */
int pj_present_pending(void);

/* The screen as it is now is being presented. */
void pj_present_shown(void);

/* For tests: the table pj_present_compose() reads, and how many times it
 * has been rebuilt. */
const uint32_t* pj_present_table(void);
unsigned long pj_present_table_rebuilds(void);

#endif /* PRESENT_H */
