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

#endif /* MODE_H */
