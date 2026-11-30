/* undo_sites.h - the post-input bodies of the user-operation sites that push
 * an undo step, factored out of the interactive code so that tests can drive
 * them without input. */
#ifndef UNDO_SITES_H
#define UNDO_SITES_H

#include "jimk.h"
#include "menus.h"
#include "redo.h"
#include "textedit.h"

/* pentools.c */
extern Errcode box_apply(Rectangle* rect);
extern Errcode circle_apply(Circle_p* circp);
extern Errcode line_apply(Short_xy* xys);
/* The cel is moved by 'mover' (move_rcel when interactive); the undo step is
 * dropped if it fails. */
typedef Errcode (*MoverFunc)(Rcel* rc, bool fit_cel, bool one_color);
extern Errcode move_or_copy_commit(Rcel* clipcel, Move_p* mop, bool clear_move_out,
								   MoverFunc mover);

/* sep.c */
extern Errcode sep_tool_commit(const Rectangle* rect, UBYTE* ctable, int ccount);

/* hitext.c */
extern void titles_paste(Text_file* gf);

/* vpsubs.c */
extern void restore_undoable(void);

/* vpaint.c */
extern Errcode load_pic_undoable(char* path, Errcode (*loader)(char* path));

/* cluster.c */
extern void palette_copy_color(const Rgb3* rgb, Pixel where);

/* palet2.c */
extern void pal_slider_run(Button* m, void (*feel)(Button* m));

#endif /* UNDO_SITES_H */
