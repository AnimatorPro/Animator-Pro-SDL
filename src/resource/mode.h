/* mode.h - names for the Script Mode library (see POCOLIB.TXT).
 *
 *  #include <mode.h>
 */
#ifndef MODE_H
#define MODE_H

/* EnterMode() flags: the undo policy. */
#define MODE_UNDO_SESSION 0 /* the whole visit is one undo step */
#define MODE_UNDO_LIVE 1    /* tools keep their own steps, as on Home */

/* The dirty bits mode_refresh() is given and ModeInvalidate() takes. */
#define MODE_DIRTY_FRAME 0x0001   /* the current frame changed */
#define MODE_DIRTY_CMAP 0x0002    /* the colour map changed */
#define MODE_DIRTY_PIXELS 0x0004  /* the frame's pixels changed */
#define MODE_DIRTY_INK 0x0008     /* ink, colour or mini palette changed */
#define MODE_DIRTY_LAYOUT 0x0010  /* the views were rearranged */
#define MODE_DIRTY_OVERLAY 0x0020 /* overlays were cleared or redrawn */
#define MODE_DIRTY_ALL 0x003F

/* ModeSetLayout(): the views on screen. */
#define MODE_LAYOUT_NONE 0    /* no view: the picture shows as usual */
#define MODE_LAYOUT_TEXTURE 1 /* the texture view covers the screen */
#define MODE_LAYOUT_PROXY 2   /* the proxy view covers the screen */
#define MODE_LAYOUT_SPLIT 3   /* texture view left, proxy view right */

/* View ids: mode_click()'s view, ModeViewAt(), ModeGetViewRect(), ... */
#define MODE_VIEW_TEXTURE 0
#define MODE_VIEW_PROXY 1

/* Modifier bits: GetModifiers(), and the mods of mode_key() and
 * mode_click(). */
#define MODE_SHIFT 0x0001
#define MODE_CTRL 0x0002
#define MODE_ALT 0x0004

/* mode_click()'s buttons. */
#define MODE_BUTTON_PEN 0x0001
#define MODE_BUTTON_RIGHT 0x0002

/* ModePaintRefused(): why mode_click's pen-down did not paint. */
#define MODE_REFUSED_NONE 0    /* it was not refused */
#define MODE_REFUSED_INK 1     /* the ink cannot paint in the view */
#define MODE_REFUSED_SURFACE 2 /* nothing under the pen may be painted */

#endif /* MODE_H */
