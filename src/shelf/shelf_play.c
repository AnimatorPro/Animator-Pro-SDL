/* shelf_play.c - playing flics for the Media Shelf.  See shelf_play.h. */

#include <string.h>

#include "jimk.h"
#include "browse.h"
#include "cmap.h"
#include "errcodes.h"
#include "fli.h"
#include "gfx.h"
#include "input.h"
#include "picfile.h"
#include "rcel.h"
#include "shelf_play.h"
#include "tagrast.h"

bool shelf_preview_animates(const Shelf_entry* e)
{
	return e != NULL && !e->is_folder && !e->unreadable && e->kind != SHELF_KIND_CEL &&
		   e->frames > 1;
}

/*--------------------------------------------------------------*/
/* The preview player.                                          */
/*--------------------------------------------------------------*/

void shelf_player_init(Shelf_player* p)
{
	int i;

	memset(p, 0, sizeof(*p));
	p->decoded = -1;
	for (i = 0; i < SHELF_PLAYER_STAMPS; i++) {
		p->stamp[i].of = -1;
	}
}

void shelf_player_close(Shelf_player* p)
{
	int i;

	if (p->open) {
		pj_fli_close(&p->flif);
	}
	pj_rcel_free(p->frame);
	for (i = 0; i < SHELF_PLAYER_STAMPS; i++) {
		pj_rcel_free(p->stamp[i].cel);
	}
	shelf_player_init(p);
}

Errcode shelf_player_open(Shelf_player* p, const char* path)
{
	Errcode err;

	shelf_player_close(p);
	if ((err = pj_fli_open((char*)path, &p->flif, XREADONLY)) < Success) {
		shelf_player_init(p);
		return err;
	}
	p->open = true;
	p->frames = p->flif.hdr.frame_count;
	if (p->frames < 1 || p->flif.hdr.width <= 0 || p->flif.hdr.height <= 0) {
		shelf_player_close(p);
		return Err_corrupted;
	}
	if ((err = valloc_ramcel(&p->frame, p->flif.hdr.width, p->flif.hdr.height)) < Success) {
		shelf_player_close(p);
		return err;
	}
	return Success;
}

/* Decode one frame toward the target: the first frame when nothing is
 * decoded or the target is behind (and not reached by the ring frame),
 * else the next, the ring frame after the last bringing back the first. */
static Errcode decode_one(Shelf_player* p)
{
	Errcode err;
	int last = p->frames - 1;

	if (p->decoded < 0 || (p->target < p->decoded && !(p->target == 0 && p->decoded == last))) {
		if ((err = pj_fli_seek_first(&p->flif)) < Success ||
			(err = pj_fli_read_next(NULL, &p->flif, p->frame, false)) < Success) {
			return err;
		}
		p->decoded = 0;
		return Success;
	}
	if ((err = pj_fli_read_next(NULL, &p->flif, p->frame, false)) < Success) {
		return err;
	}
	if (p->decoded == last) { /* the ring frame */
		p->decoded = 0;
		return xffseek(p->flif.xf, p->flif.hdr.frame2_oset, XSEEK_SET);
	}
	p->decoded++;
	return Success;
}

bool shelf_player_step(Shelf_player* p, int budget_ms)
{
	long start = pj_clock_1000();
	int was = p->decoded;

	if (!p->open) {
		return false;
	}
	if (p->target < 0) {
		p->target = 0;
	}
	if (p->target >= p->frames) {
		p->target = p->frames - 1;
	}
	while (p->decoded != p->target) {
		if (decode_one(p) < Success) {
			shelf_player_close(p);
			return was != -1;
		}
		if (pj_clock_1000() - start >= budget_ms) {
			break;
		}
	}
	return p->decoded != was;
}

const Rcel* shelf_player_stamp(Shelf_player* p, int slot, int width, int height)
{
	UBYTE xlat[COLORS];
	SHORT sw, sh;

	if (!p->open || p->decoded < 0 || slot < 0 || slot >= SHELF_PLAYER_STAMPS || width <= 0 ||
		height <= 0) {
		return NULL;
	}
	if (p->stamp[slot].cel != NULL && p->stamp[slot].w == width && p->stamp[slot].h == height &&
		p->stamp[slot].of == p->decoded) {
		return p->stamp[slot].cel;
	}
	pj_get_stampsize((SHORT)width, (SHORT)height, p->frame->width, p->frame->height, &sw, &sh);
	if (p->stamp[slot].cel != NULL &&
		(p->stamp[slot].cel->width != sw || p->stamp[slot].cel->height != sh)) {
		pj_rcel_free(p->stamp[slot].cel);
		p->stamp[slot].cel = NULL;
	}
	if (p->stamp[slot].cel == NULL && valloc_ramcel(&p->stamp[slot].cel, sw, sh) < Success) {
		p->stamp[slot].cel = NULL;
		return NULL;
	}
	pj_scale_blit((Raster*)p->frame, 0, 0, p->frame->width, p->frame->height,
				  (Raster*)p->stamp[slot].cel, 0, 0, sw, sh, NULL);
	pj_make_pstamp_xlat(p->frame->cmap->ctab, xlat, COLORS);
	xlat_rast((Raster*)p->stamp[slot].cel, xlat, 1);
	p->stamp[slot].w = width;
	p->stamp[slot].h = height;
	p->stamp[slot].of = p->decoded;
	return p->stamp[slot].cel;
}

/*--------------------------------------------------------------*/
/* Full-screen playback.                                        */
/*--------------------------------------------------------------*/

/* Wait until clock (pj_clock_1000) or a click or key.  True on the
 * timeout, false on input. */
static bool wait_frame(LONG clock)
{
	LONG left = clock - pj_clock_1000();

	return timed_wait_input(ANY_CLICK, left > 0 ? (ULONG)left : 0) < Success;
}

Errcode shelf_view_anim(char* name, Rcel* screen, bool loop)
{
	Errcode err;
	Flifile flif;
	LONG clock;
	Rcel stack_cel; /* (clipped) cel to play fli */
	Rcel* cel;
	int i;

	err = pj_fli_open(name, &flif, XREADONLY);
	if (err < Success) {
		pj_clear_rast(screen);
		if ((err = load_pic(name, screen, 0, true)) >= Success) {
			if (loop) {
				wait_click();
			} else {
				timed_wait_input(ANY_CLICK, 5000); /* wait 5 seconds */
			}
		}
		return (err);
	}

	cel = center_virtual_rcel(screen, &stack_cel, flif.hdr.width, flif.hdr.height);
	if (cel->width < screen->width || cel->height < screen->height) {
		pj_clear_rast(screen);
	}

	xffseek(flif.xf, flif.hdr.frame1_oset, XSEEK_SET);
	clock = pj_clock_1000();
	hide_mouse();

	i = 0;
	do {
		for (; i <= flif.hdr.frame_count; i++) {
			if ((pj_fli_read_next(name, &flif, cel, 1)) < 0) {
				goto OUT;
			}
			clock += flif.hdr.speed;
			if (!wait_frame(clock)) {
				goto OUT;
			}
			if (clock > pj_clock_1000()) {
				clock = pj_clock_1000();
			}
		}
		if (loop) {
			xffseek(flif.xf, flif.hdr.frame2_oset, XSEEK_SET);
			i = 1; /* got first frame already last ringed it */
		}
	} while (loop);

OUT:
	pj_fli_close(&flif);
	show_mouse();
	return (err);
}

Errcode shelf_play_full(const char* path)
{
	char name[PATH_SIZE];
	Cmap* played = vb.cel_a->cmap; /* the screen's, which every window shares */
	Cmap* saved = NULL;
	Errcode err;

	if (strlen(path) >= sizeof(name)) {
		return Err_bad_input;
	}
	strcpy(name, path);
	if ((err = pj_cmap_alloc(&saved, COLORS)) < Success) {
		return err;
	}
	pj_cmap_copy(played, saved);
	disable_wtasks();
	pj_class_push(PJ_CLASS_PIC);
	err = shelf_view_anim(name, vb.cel_a, true);
	pj_class_pop();
	enable_wtasks();
	pj_cmap_copy(saved, played);
	pj_cmap_free(saved);
	see_cmap();
	return err;
}
