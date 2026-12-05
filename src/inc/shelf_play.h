/* shelf_play.h - playing flics for the Media Shelf: the preview player that
 * decodes the selected flic frame by frame into stamps in the shelf's UI
 * colours, and full-screen playback.
 */
#ifndef SHELF_PLAY_H
#define SHELF_PLAY_H

#include <stdbool.h>

#include "jimk.h"
#include "fli.h"
#include "shelf.h"

/* Does entry e's preview play?  Flics of more than one frame do; folders,
 * cels (which do not animate) and unreadable files do not. */
bool shelf_preview_animates(const Shelf_entry* e);

#define SHELF_PLAYER_STAMPS 2

/* A flic opened for playing, its frames decoded in order into a full-size
 * cel and shrunk on demand into stamps whose pixels index the 6x6x6 cube,
 * as thumbnails' do. */
typedef struct shelf_player {
	bool open;
	Flifile flif;
	Rcel* frame; /* the frame decoded, full size */
	int frames;  /* frames in the flic */
	int decoded; /* the frame in frame, -1 for none */
	int target;  /* the frame wanted */

	struct {
		Rcel* cel;
		int w, h; /* the box it fits */
		int of;   /* the frame it shows, -1 for none */
	} stamp[SHELF_PLAYER_STAMPS];
} Shelf_player;

/* An empty, closed player. */
void shelf_player_init(Shelf_player* p);

/* Open the flic at path, nothing decoded and frame 0 wanted.  Closes what
 * p held first. */
Errcode shelf_player_open(Shelf_player* p, const char* path);

/* Close the flic and free the frame and stamps; p is left empty. */
void shelf_player_close(Shelf_player* p);

/* Decode frames toward p->target, for at most budget_ms milliseconds of
 * the real clock (at least one frame is decoded when one is wanted).
 * Returns true when the frame decoded changed; an error closes the flic. */
bool shelf_player_step(Shelf_player* p, int budget_ms);

/* The decoded frame shrunk to fit width x height at its aspect ratio, in
 * stamp slot (0 to SHELF_PLAYER_STAMPS - 1), made again only when the frame
 * or the size changes.  NULL when nothing is decoded. */
const Rcel* shelf_player_stamp(Shelf_player* p, int slot, int width, int height);

/* Play the flic (or picture) name centred on screen: once, or with loop
 * until a click or key.  A still picture shows until a click or key (with
 * loop) or for five seconds.  The colours go into screen's colour map and
 * the hardware palette; the caller restores them. */
Errcode shelf_view_anim(char* name, Rcel* screen, bool loop);

/* Full-screen PLAY: play path on the screen at the picture's size until a
 * click or key, the shelf's wait tasks held meanwhile, then put the
 * picture palette back as it was.  The screen is left showing the flic's
 * last frame for the caller to redraw.  The picture itself is not touched. */
Errcode shelf_play_full(const char* path);

#endif
