/* smode.h - script modes: a Poco script that defines a full-screen mode.
 *
 * A script asks for a mode with EnterMode() from main.  The request is only
 * recorded; once main has returned successfully the host runs the session
 * against the same, still-live activation, so the script's globals, malloc
 * blocks and open files are all there for its callbacks.  Sessions do not
 * nest.  Without WITH_POCO there are no sessions and smode_active() is a
 * constant false. */
#ifndef SMODE_H
#define SMODE_H

#include <stdint.h>

#include "stdtypes.h"

#ifdef WITH_POCO

#include "cmap.h"
#include "raster.h"
#include "rcel.h"
#include "rectang.h"
#include "vertices.h"

struct PocoActivation;
struct cmap;

/* Longest mode name EnterMode() accepts, including the terminator. */
#define SMODE_NAME_SIZE 32

/* EnterMode() flags.  The undo policy is one of the two values. */
#define SMODE_UNDO_SESSION 0x0000 /* the visit is one undo step (Tween's model) */
#define SMODE_UNDO_LIVE 0x0001    /* tools push their own steps (Home's model) */
#define SMODE_FLAGS_KNOWN (SMODE_UNDO_LIVE)

/* Is a session open (its UI up, its callbacks callable)? */
bool smode_active(void);

/* Forget any request and restart left over from an earlier run.  Called by
 * the run path before each main. */
void smode_run_reset(void);

/* EnterMode(): record a request for the session to open after main returns.
 * Err_bad_input for an empty or over-long name or an unknown flag; refused
 * while a session is open. */
Errcode smode_request(const char* name, unsigned flags);

/* The recorded request. */
bool smode_requested(void);
const char* smode_request_name(void);
unsigned smode_request_flags(void);

/* ExitMode(code) and ModeRestart(arg): close the session after the current
 * callback; a restart then runs main(2, {script, arg}) again.  Ignored when
 * no session is open. */
void smode_request_exit(int code);
void smode_request_restart(const char* arg);

/* Run the recorded session against activation, whose main has returned
 * successfully: smode_begin(), the menu loop, smode_end().  script_path is
 * the script's file; the session's menu bar, panel labels and strings come
 * from its companion .mu, the same path with the extension ".mu".  The
 * request is consumed.  If the session ends with a restart request the
 * argument is copied to restart_arg (size bytes) and *restart is set. */
Errcode smode_run_session(struct PocoActivation* activation, const char* script_path, bool* restart,
						  char* restart_arg, size_t size);

/* The session's menu loop: the stock panel and the menu bar, until the
 * session is asked to close (ExitMode, ModeRestart, a failed callback,
 * Escape while idle).  Returns at once if it already has been.  Err_uninit
 * if no session is open, Err_in_use from inside a callback or the loop;
 * otherwise Success or the loop's error code, which is also what smode_end
 * will return unless a callback failed first. */
Errcode smode_menu_loop(void);

/* What smode_run_session runs in place of begin, menu loop and end.  Tests
 * install one to drive a session through smode_begin, smode_dispatch_* or
 * smode_menu_loop, and smode_end; a session the runner leaves open is
 * ended for it.  NULL restores the default. */
typedef Errcode (*Smode_runner)(struct PocoActivation* activation, void* data);
void smode_set_runner(Smode_runner runner, void* data);

/* Turns the status of a failed callback into an Errcode after reporting it
 * to the user; the run path installs one that knows the error file.  NULL
 * reports through softerr. */
typedef Errcode (*Smode_reporter)(int poco_status, void* data);
void smode_set_reporter(Smode_reporter reporter, void* data);

/* What the session asks, during a callback, whether the user wants it
 * cancelled (the abort key).  NULL restores the default, which polls with
 * smode_poll_abort_key once the callback has run a while. */
typedef int (*Smode_abort_check)(void* data);
void smode_set_abort_check(Smode_abort_check check, void* data);

/* One poll for the abort key, Escape.  Escape is taken and confirm (NULL:
 * the Poco abort box and handler, po_confirm_abort) decides whether to
 * cancel.  Any other key, click or move the poll reads is dropped
 * (poll_take_key).  Nothing is polled while the script has turned aborting
 * off (SetAbort). */
bool smode_poll_abort_key(bool (*confirm)(void));

/* What the default abort check asks once Escape is read; NULL (the
 * default) is po_confirm_abort.  For tests. */
void smode_set_abort_confirm(bool (*confirm)(void));

/* Dirty bits: what changed since the script last refreshed.  Host events set
 * them; after each event they are handed to mode_refresh once. */
#define SMODE_DIRTY_FRAME 0x0001   /* the current frame changed */
#define SMODE_DIRTY_CMAP 0x0002    /* the colour map changed */
#define SMODE_DIRTY_PIXELS 0x0004  /* the frame's pixels changed */
#define SMODE_DIRTY_INK 0x0008     /* ink, colour or minipalette changed */
#define SMODE_DIRTY_LAYOUT 0x0010  /* the views were rearranged */
#define SMODE_DIRTY_OVERLAY 0x0020 /* overlays were cleared or redrawn */
#define SMODE_DIRTY_ALL 0x003F

/* Open the session recorded by EnterMode() on activation: check the
 * script's callbacks, open the companion .mu and load its "Pull <name>" and
 * "NameString <name>_panel", save the host state the session changes,
 * install the session's hooks, then call mode_enter.  A missing .mu or one
 * without the Pull is reported and no session starts.  Refused while a session or a
 * built-in editor is open.  A missing required callback or one of the wrong
 * shape is reported, by name and with the prototype expected, and no session
 * starts; nor does one whose mode_enter fails. */
Errcode smode_begin(struct PocoActivation* activation);

/* Close the session: mode_exit (not after a callback failed), then restore
 * everything smode_begin saved.  Returns how the session ended: Success,
 * Err_abort for the abort key while idle, or the failed callback's error
 * (already reported).  Nothing to do, and Success, if no session is open. */
Errcode smode_end(void);

/* Events.  Each runs the callback for it, if the script defines one, then
 * drains the dirty mask.  Err_abort means the user cancelled the callback;
 * the session goes on.  Any other error has closed the session (see
 * smode_closing).  *used (may be NULL) is what mode_key / mode_click
 * returned. */
Errcode smode_dispatch_menu(int id);
Errcode smode_dispatch_key(int key, int mods, bool* used);
Errcode smode_dispatch_button(int id);
Errcode smode_dispatch_click(int view, int x, int y, int buttons, int mods, bool* used);

/* ModeInvalidate(): add dirty bits; drained after the current event. */
void smode_invalidate(unsigned bits);

/* Run the end-of-event work: an exit or restart request closes the session;
 * otherwise pending dirty bits go to mode_refresh.  Does nothing inside a
 * callback. */
void smode_drain(void);

/* ModeUndoStep(): from inside a callback, start a new undo step holding the
 * frame as it is now, so that what the callback goes on to draw is undone
 * by one Undo.  A callback runs inside the run's undo suppression; this
 * steps out of it for the one push.  Under MODE_UNDO_SESSION the visit is
 * already the step, and nothing is pushed.  Err_uninit outside a session's
 * callback; a snapshot that fails is reported and its error returned, and
 * the callback should then leave the frame alone. */
Errcode smode_undo_step(void);

/* ModeUndo() and ModeRedo(): Home's Undo (redo false) or Redo, done when
 * the callback returns, outside its undo suppression, with the views told
 * the frame changed, as the Undo and Redo keys do.  Nothing under
 * MODE_UNDO_SESSION, where the visit is one step.  Err_uninit outside a
 * session's callback. */
Errcode smode_request_undo(bool redo);

/* Called by the run path when, during main, a history barrier dropped the
 * run's undo entry and the run took a fresh one.  Under MODE_UNDO_LIVE the
 * session drops that entry as it opens, so Undo cannot go back past the
 * state main left. */
void smode_note_barrier_entry(void);

/* Is a callback running? */
bool smode_in_callback(void);

/* Has the session been asked to close (ExitMode, ModeRestart, a failed
 * callback, Escape while idle)?  The loop ends; smode_end closes. */
bool smode_closing(void);

/* Text of the last session error reported by smode_begin ("" if none). */
const char* smode_last_error(void);

/* The menu bar.  The session's pull-down is "Pull <name>" in the companion
 * .mu; a selection calls mode_menu(id) with the item's number.  NULL when no
 * session is open. */
struct menuhdr;
struct menuhdr* smode_pull(void);

/* ModeSetChecked() / ModeSetDisabled(): remember an item's asterisk or grey
 * state.  Applied to the pull-down each time it opens (an asterisk replaces
 * the item text's first character, so a checkable item starts with a
 * space).  Ids the .mu does not have are ignored. */
void smode_set_checked(int id, bool on);
void smode_set_disabled(int id, bool off);

/* What the pull-down does as it opens, before menu_dopull: apply the
 * remembered states. */
void smode_apply_pull_state(void);

/* ModeString(): the text of key in "NameString <name>_text" of the
 * companion .mu, copied to buf (size bytes).  Returns its length, or
 * Err_too_big with as much as fits, or another error (Err_not_found) with
 * buf empty. */
int smode_string(const char* key, char* buf, int size);

/* The session's key handler: the abort key, then mode_key, then the frame
 * keys (Play excepted), then under MODE_UNDO_LIVE Home's Undo and Redo
 * keys, which set SMODE_DIRTY_PIXELS | SMODE_DIRTY_CMAP.  Reads icb as
 * menu-loop key handlers do; true if the key was used. */
bool smode_keys(void);

/* Views (smodeview.c).  A view is a window below the menus and above the
 * pencel, which stays open (and paintable) under it.  The texture view
 * shows the pencel through the zoom machinery (zoom_attach_view) and runs
 * the current pen tool on a pen-down; with Alt held, or paint off for the
 * view, the pen-down goes to mode_click instead.  The proxy view shows the
 * module's picture of the model: its window holds one fill index, so all
 * of it shows the picture; a pen-down paints through the module's index
 * image (smode_proxy_doit) or goes to mode_click.  Values
 * match mode.h's MODE_LAYOUT_*, MODE_VIEW_*, MODE_SHIFT ... and
 * MODE_BUTTON_*.
 *
 * Layouts: TEXTURE, the texture view covering the screen; PROXY, the proxy
 * view covering it; SPLIT, the texture view left of split_x (the screen's
 * centre) and the proxy view right of it.  In SPLIT the first
 * SMODE_DIVIDER_COLS columns of the proxy view's picture are the divider,
 * drawn by the host in SMODE_DIVIDER_RGB; the module renders the rest. */
#define SMODE_LAYOUT_NONE 0
#define SMODE_LAYOUT_TEXTURE 1
#define SMODE_LAYOUT_PROXY 2
#define SMODE_LAYOUT_SPLIT 3

#define SMODE_DIVIDER_COLS 2
#define SMODE_DIVIDER_RGB 0x101010u

#define SMODE_VIEW_TEXTURE 0
#define SMODE_VIEW_PROXY 1
#define SMODE_VIEW_COUNT 2

#define SMODE_SHIFT 0x0001
#define SMODE_CTRL 0x0002
#define SMODE_ALT 0x0004

#define SMODE_BUTTON_PEN 0x0001
#define SMODE_BUTTON_RIGHT 0x0002

struct rectangle;
struct wndo;

/* ModeSetLayout(): close the views and open the layout's.  The menus are
 * not touched; the texture view's zoom and the module's camera carry over.
 * Sets SMODE_DIRTY_LAYOUT when the layout changes.  Err_uninit outside a
 * session, Err_bad_input for an unknown layout. */
Errcode smode_set_layout(int layout);
int smode_layout(void);

/* ModeViewAt(): the view whose window holds screen point x, y, or -1. */
int smode_view_at(int x, int y);

/* ModeGetViewRect(): view's window in screen coordinates; Err_not_found
 * (and *r all zero) if it is not open. */
Errcode smode_view_rect(int view, struct rectangle* r);

/* The view's window, or NULL if it is not open. */
struct wndo* smode_view_wndo(int view);

/* ModeSetTextureZoom(): the texture view's scale (1 to 16) and the pencel
 * pixel at its top left, kept inside the pencel.  Where the texture at
 * that scale is smaller than the view it is centred in it, and only the
 * texture's rectangle paints.  Applies now if the view is open, else when
 * it opens.  Err_bad_input for a scale out of range, Err_uninit outside a
 * session. */
Errcode smode_set_texture_zoom(int scale, int src_x, int src_y);
/* ModeGetTextureZoom(): what is shown (the source clipped to the pencel). */
void smode_texture_zoom(int* scale, int* src_x, int* src_y);

/* ModeSetPaint(): may a pen-down in view run the pen tool?  On for the
 * texture view when a session opens. */
Errcode smode_set_paint(int view, bool enabled);
bool smode_paint(int view);

/* ModeRedraw(): redraw view now: its window, then its picture and ref
 * (smode_view_refresh).  Synchronous: a proxy view is rendered before it
 * returns. */
Errcode smode_redraw(int view);

/* A view's true-colour picture.  Each open view has two view-sized buffers
 * (pitch the window's width): direct, the XRGB picture the user sees, and
 * ref, the window's indices the picture stands for.  The presentation loop
 * shows direct where the view's window owns a picture-class pixel whose
 * index equals ref, and the palette or UI colour elsewhere (present.h).
 * Err_not_found (and NULLs) if the view is not open. */
Errcode smode_view_buffers(int view, uint32_t** direct, UBYTE** ref);

/* Render view's picture and copy its window into ref (not when nothing has
 * written to a window since the last copy: pj_present_screen_writes).  With
 * no module the
 * built-in renderer runs: the window through the screen palette inside the
 * texture, SMODE_SURROUND_RGB around it (all of a proxy view).  The divider
 * is drawn over the result.  Done when the view opens, on a pan or zoom, on
 * ModeRedraw and when a drain finds the view's input changed (texels, the
 * frame or its colours, overlays); only from an event handler, where no
 * self-drawn cursor is up. */
#define SMODE_SURROUND_RGB 0x000000u
Errcode smode_view_refresh(int view);
void smode_views_refresh(void);

/* For tests: how many times view's window has been copied into its ref,
 * and its picture rendered, since the session began. */
unsigned long smode_view_ref_reads(int view);
unsigned long smode_view_renders(int view);

/* The native view service (design 4.13): the C channel between the views
 * and a native module.  While a session is open the host registers an
 * AniModeViewService as "ani.mode.view", ABI SMODE_VIEW_SERVICE_ABI, in the
 * module service registry (ani_poco_services.h); a module that kept its
 * PocoModuleHost asks for it with host->get_service once the session is
 * open (from a builtin its mode_enter calls), and registers its ops with
 * set_ops.  The session withdraws the service and forgets the ops at its
 * end.
 *
 * With ops registered a view's picture comes from ops->render instead of the
 * built-in renderer.  After every event the drain (smode_drain) first calls
 * texture_changed with the pencel rectangle changed since the last report:
 * what the texture view's zoom mirror saw, or the whole pencel after an
 * undo, a redo, a frame change, ModeInvalidate(MODE_DIRTY_PIXELS) or
 * smode_texture_changed(NULL); then frame_changed on SMODE_DIRTY_FRAME or
 * _CMAP; then it re-renders the views whose input changed, then
 * mode_refresh.  A texel change, a frame or colour-map change,
 * SMODE_DIRTY_OVERLAY and set_ops re-render every view; a pan or zoom
 * re-renders the texture view, ModeRedraw the view named.  Right after
 * set_ops the next drain reports the whole pencel and the frame.
 *
 * Live refresh: while the proxy view is open a wait task
 * (smode_views_live_refresh) shows texels painted in the texture view on
 * the model during the stroke, at most every SMODE_LIVE_REFRESH_MS.
 *
 * Ops are plain C calls, made at any time (inside a callback too) and never
 * into Poco.  No op is handed display colours to interpret, and none reads
 * direct back.  brush_footprint gives the brush ring (below); render_index,
 * stroke_begin, stroke_bake and pixels_per_texel serve 3D painting
 * (smode_proxy_doit), pick_index a colour pick over the proxy view
 * (smode_view_pick). */
#define SMODE_VIEW_SERVICE_NAME "ani.mode.view"
#define SMODE_VIEW_SERVICE_ABI 2u

/* render's flags: no wireframe or vertex dots (the picture during a 3D
 * stroke). */
#define SMODE_RENDER_CLEAN 0x0001

/* stroke_bake's flags: Use Mask, Create Mask. */
#define SMODE_BAKE_USE_MASK 0x0001
#define SMODE_BAKE_MAKE_MASK 0x0002

/* A view's true-colour target: XRGB8888, pitch in pixels. */
typedef struct AniModeDirect {
	uint32_t* pixels;
	int pitch;
	int width, height;
} AniModeDirect;

/* The texture view's zoom and pan: texel (src_x, src_y) is drawn scale by
 * scale at view point (box_x, box_y), and the texture fills the view
 * rectangle box_x, box_y, box_w, box_h: the part of the view the texture
 * covers, which is less than all of it where the texture is smaller or is
 * panned past its edges; tex_w, tex_h is the texture's size.  Outside the
 * box is the surround. */
typedef struct AniModeTexXform {
	int scale;
	int src_x, src_y;
	int box_x, box_y, box_w, box_h;
	int tex_w, tex_h;
} AniModeTexXform;

/* Implemented by the module.  ud is what set_ops was given. */
typedef struct AniModeViewOps {
	/* The picture.  kind is SMODE_VIEW_TEXTURE or SMODE_VIEW_PROXY; tx is
	 * the texture view's zoom and pan (NULL for the proxy view). */
	void (*render)(void* ud, int view, int kind, const AniModeDirect* out, const AniModeTexXform* tx,
				   unsigned flags);
	/* 3D painting (smode_proxy_doit).  The rasters these ops get are the
	 * size of render's out for the proxy view, and their coordinates are
	 * out's: the view less the divider.
	 *
	 * render_index: the proxy view as indices of the active palette, from
	 * the last render's buffers, into target; fill where nothing is. */
	void (*render_index)(void* ud, int view, Rcel* target, Pixel fill);
	/* A pen-down at x, y: set the paint mask's bits (cleared before the
	 * call) where this stroke may not paint.  false: nothing is paintable
	 * at x, y; the tool does not start and mode_click gets the pen-down. */
	bool (*stroke_begin)(void* ud, int x, int y, Bitmap* paint_mask);
	/* After a stroke: before is the index image the stroke started from,
	 * after the view now; they differ only inside rect.  Write the change
	 * into texture (the real pencel), honouring user_mask when flags has
	 * SMODE_BAKE_USE_MASK and setting its bits when SMODE_BAKE_MAKE_MASK.
	 * Returns the writes that changed a texel: 0 when none did. */
	int (*stroke_bake)(void* ud, Rcel* before, Rcel* after, const Rectangle* rect, Rcel* texture,
					   Bitmap* user_mask, unsigned flags);
	/* The texel index under view point x, y; -1 for none. */
	int (*pick_index)(void* ud, int view, int x, int y);
	/* The outline of the pixels a brush stamped at x, y would paint, as
	 * view coordinates.  brush is one byte per pixel, as Rbrush holds it.
	 * Returns the count. */
	int (*brush_footprint)(void* ud, int view, int x, int y, const UBYTE* brush, int bw, int bh,
						   int cx, int cy, Short_xy* out, int capacity);
	/* texture (the pencel) changed inside rect, pencel coordinates. */
	void (*texture_changed)(void* ud, Rcel* texture, const Rectangle* rect);
	/* The current frame or its colour map changed. */
	void (*frame_changed)(void* ud, int frame_ix, const Cmap* cmap);
	/* "Texel-Size Brush" (design 7.2): the screen pixels per texel at
	 * view point x, y, asked right after stroke_begin accepted a pen-down
	 * there and for the brush ring at the cursor; 0 (or NULL) leaves the
	 * brush alone.  May be NULL. */
	double (*pixels_per_texel)(void* ud, int view, int x, int y);
} AniModeViewOps;

/* Implemented by the host. */
typedef struct AniModeViewService {
	uint32_t abi_version; /* SMODE_VIEW_SERVICE_ABI */
	/* Register ops (copied by pointer: keep it alive) and ud; NULL ops to
	 * unregister.  Err_uninit outside a session. */
	Errcode (*set_ops)(const AniModeViewOps* ops, void* ud);
	/* The rectangle, in screen coordinates, that render's out covers:
	 * the view's window (smode_view_rect), less the divider's columns on
	 * the left of a proxy view in the split layout.  All zero if the view
	 * is not open. */
	void (*get_view_rect)(int view, Rectangle* out);
} AniModeViewService;

/* The service table the session registers. */
const AniModeViewService* smode_view_service(void);

/* The ops registered now, NULL for none. */
const AniModeViewOps* smode_view_ops(void);

/* Tell the next drain that the pencel changed inside rect (pencel
 * coordinates), or all of it for NULL: what a host-initiated write the
 * zoom mirror does not see (undo, redo, a bake) calls. */
void smode_texture_changed(const Rectangle* rect);

/* The drain's view work (smode_drain, before mode_refresh): tell the
 * service what changed since the last drain, given the dirty bits about to
 * be handed out, then re-render the views whose input changed. */
void smode_views_drain(unsigned dirty);

/* The live refresh's wait task, at time now (pj_clock_1000): if the proxy
 * view is open with a module's render op, SMODE_LIVE_REFRESH_MS have passed
 * since it last rendered, and texels have changed (the zoom mirror's dirty
 * rectangle, or a reported change) with no frame change pending, report
 * them with texture_changed and render the proxy view's picture.  Only
 * native ops are called and only direct is written.  True if it rendered. */
#define SMODE_LIVE_REFRESH_MS 33
bool smode_views_live_refresh(long now);

/* The brush ring (design 7.2a): the footprint on the model of the brush
 * a stamp at the cursor would paint, drawn by the presentation loop over
 * the proxy view's picture in the contrast colour (white, black over a
 * light picture).  It is shown while the cursor is over a part of the
 * proxy view its window owns, right of the divider, no button is down, no
 * tool or callback runs, paint is on for the proxy view and the module
 * has a brush_footprint op; the footprint is asked again when the
 * position, the brush (vl.brush, one pixel with vs.use_brush off) or the
 * picture changes.  Where the module's pixels_per_texel answers p > 0 for
 * the cursor's point, the brush is the one a stroke begun there would get
 * (smode_proxy_doit's round((size + 1) * p) - 1, clamped); the user's brush
 * is left as it was.  Nothing is written to the window, ref or direct.
 * Where the footprint is empty the cursor sprite is the screen's cursor;
 * where there is a ring there is no sprite.
 *
 * smode_views_track_ring updates it for the cursor now: the proxy view's
 * procmouse, its cursor and the live refresh's wait task call it.
 * smode_view_ring copies up to capacity of its points as x, y pairs in the
 * proxy window's coordinates into xy (may be NULL) and returns how many
 * there are. */
void smode_views_track_ring(void);
int smode_view_ring(int* xy, int capacity);

/* GetModifiers(): SMODE_SHIFT | SMODE_CTRL | SMODE_ALT of the current
 * input. */
int smode_modifiers(void);

/* The texture view's doit: a pen-down runs the pen tool in the view, or
 * goes to mode_click (Alt, or paint off).  A pen-down outside the
 * texture's rectangle does not paint. */
int smode_texview_doit(void* wndo);

/* The proxy view's doit.  A pen-down goes to mode_click, x, y relative to
 * the view's window, with Alt or Ctrl held (navigation and picking), paint
 * off for the view, no module ops for 3D painting (render_index,
 * stroke_begin, stroke_bake), or an ink that reads the swap screen (Scrape:
 * smode_paint_refused() says so to mode_click).  Otherwise it runs the
 * current pen tool on the module's index image (design 4.12.3): the picture
 * is rendered clean, the index image goes into the view's window, and for
 * the tool's run the window is the pencel, with a view-sized undof (whose
 * pixels are the view's ref meanwhile) and the stroke's paint mask as the
 * mask; the tool's own undo pushes are dropped.  Each stroke is baked into
 * the real pencel as one UNDO_FRAME step, at the next tti_input or when the
 * tool returns; a stroke that changes no index, or whose bake writes no
 * texel, leaves no step.  A pen-down stroke_begin refuses ends the tool and
 * goes to mode_click.  With the module's pixels_per_texel answering p > 0
 * for a pen-down and the brush on, the stroke's brush size is
 * round((size + 1) * p) - 1 (the brush's width scaled from texels to
 * pixels), clamped to 0 .. SMODE_BRUSH_SIZE_MAX, and the user's size is
 * put back when the stroke is flushed.  The swap is held only while the tool runs: bakes,
 * callbacks, frame changes and requesters after it see the real pencel. */
int smode_proxy_doit(void* wndo);

/* The largest brush size (the brush menu's slider). */
#define SMODE_BRUSH_SIZE_MAX 31

/* Why the pen-down mode_click is handling now did not paint
 * (ModePaintRefused()): SMODE_REFUSED_NONE when it was not refused (a
 * modifier was held, paint is off for the view, no module paints the view,
 * or no pen-down is being handled), SMODE_REFUSED_INK when the current ink
 * cannot paint in the view (Scrape in the proxy view), SMODE_REFUSED_SURFACE
 * when nothing under the pen may be painted (the module's stroke_begin
 * refused it). */
#define SMODE_REFUSED_NONE 0
#define SMODE_REFUSED_INK 1
#define SMODE_REFUSED_SURFACE 2
int smode_paint_refused(void);

/* A colour pick at screen point sx, sy (design 4.12.3): over the proxy
 * view's picture (right of the divider), with the module's pick_index,
 * true, and *out the index it answers, or, where it answers none (the
 * background), *out left as it was.  false anywhere else: the caller reads
 * the screen.  Never reads a view's direct buffer. */
bool smode_view_pick(int sx, int sy, Pixel* out);

/* Is a proxy view stroke armed (its tool running)? */
bool smode_proxy_stroke_armed(void);

/* Session glue: smode_views_begin() as the session opens (layout NONE,
 * scale 1 at 0,0, texture paint on); smode_views_end() closes the views
 * and gives the zoom back to the user, before the session's rezoom(). */
void smode_views_begin(void);
void smode_views_end(void);

/* While the host runs a pen tool in a view no callback is made: host
 * events only set dirty bits, drained once the tool returns. */
void smode_set_in_tool(bool in_tool);
bool smode_in_tool(void);

/* The panel (smodedat.c): Tween's row of standard controls, then up to
 * SMODE_PANEL_BUTTONS script buttons and a status line.  Labels come from
 * "NameString <name>_panel { title "..." b1 "..." ... b8 "..." }"; a
 * missing bN hides that button and a label starting with '*' makes it a
 * toggle. */
#define SMODE_PANEL_BUTTONS 8

struct button;
struct softmenu;
extern struct menuhdr smode_menu;

/* Load the panel's labels for mode name from sm and lay out its buttons;
 * free them again. */
Errcode smode_panel_load(struct softmenu* sm, const char* name);
void smode_panel_free(void);

/* Button id (1..SMODE_PANEL_BUTTONS), NULL if it is hidden or out of
 * range. */
struct button* smode_panel_button(int id);
bool smode_panel_button_is_toggle(int id);
bool smode_panel_button_on(int id);

/* ModeSetButton() / ModeSetButtonDisabled() */
void smode_panel_set_button(int id, bool on);
void smode_panel_set_button_disabled(int id, bool off);

/* A click on button id: a toggle flips first; then mode_button(id).  Not
 * for a hidden or disabled button. */
void smode_panel_press(int id);

/* ModeStatus(): the panel's status line. */
void smode_panel_set_status(const char* text);
const char* smode_panel_status(void);
const char* smode_panel_title(void);
/* The title as the panel last drew it: in full, or cut short with "..."
 * where the title bar is too narrow for it. */
const char* smode_panel_title_shown(void);
/* The status line as last drawn: in full, or cut short with "...". */
const char* smode_panel_status_shown(void);

/* Called at the top of a builtin a session can't allow: those that change
 * the flic's size, frame count or file, run another program, or open an
 * editor of their own.  If a session is open (for PocoChainTo and system,
 * also once EnterMode() has been asked for) the builtin named is reported,
 * the running script is stopped as by the abort key (a callback stopped this
 * way leaves its session open), and true is returned: the builtin is to
 * return at once.  smode_forbidden_count() counts the refusals and
 * smode_forbidden_last() names the latest. */
bool po_smode_forbidden(const char* name);
int smode_forbidden_count(void);
const char* smode_forbidden_last(void);

/* A PocoChainTo() left by a script that ran a session is not followed:
 * report it.  smode_chains_ignored() counts the reports. */
void smode_report_chain_ignored(const char* path);
int smode_chains_ignored(void);

/* UI colour values: what GetUIColors() returns, SMODE_UI_COLOR | 251..255.
 * Any value 0x100-0x1FF carries bit 8; other values above 255 are plain
 * colours truncated to 8 bits, as they always were. */
#define SMODE_UI_COLOR 0x100

bool smode_is_ui_color(int color);

/* The palette index of cmap that stands in for UI colour value color on a
 * picture: for a menu colour the closest index, as GetMenuColors() gives
 * it for that palette; otherwise the low 8 bits. */
int smode_ui_color_index(const struct cmap* cmap, int color);

/* Before a colour-taking Screen builtin draws *color into dest.  A UI
 * colour value on the physical screen, when the screen is not the picture,
 * becomes its low 8 bits and a UI class scope is opened: true is returned
 * and the caller closes it with pj_class_pop() after drawing.  On any other
 * destination it becomes the closest index in dest's palette (a picture
 * pixel).  Any other value is left alone. */
bool smode_ui_color_begin(void* dest, int* color);

#else /* WITH_POCO */

static inline bool smode_active(void)
{
	return false;
}

static inline bool smode_view_pick(int sx, int sy, Pixel* out)
{
	(void)sx;
	(void)sy;
	(void)out;
	return false;
}

#endif /* WITH_POCO */

#endif /* SMODE_H */
