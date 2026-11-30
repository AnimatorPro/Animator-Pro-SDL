#ifndef UNDO_REDO_H
#define UNDO_REDO_H

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#include "errcodes.h"
#include "flicel.h"
#include "rcel.h"
#include "stdtypes.h"

/* Types of operations that can be undone/redone */
typedef enum {
	UNDO_DRAW,        /* Drawing operations */
	UNDO_FRAME,       /* Frame operations */
	UNDO_RCEL,        /* Rcel operations */
	UNDO_PALETTE,     /* Palette operations */
	UNDO_POSITION,    /* Position operations */
	UNDO_COMPOSITE,   /* Combined operations (e.g., picture + palette) */
	UNDO_TIME_SEGMENT, /* Whole temp flic snapshot (Flic undo) */
	UNDO_SPEED,        /* Flic playback speed */
	UNDO_CEL,          /* The whole cel (or "no cel") */
	UNDO_CELPOS,       /* Cel position only (Fcelpos) */
	UNDO_ALT,          /* The swap screen (or "no swap screen") */
	UNDO_MASK          /* The mask (or "no mask") */
} UndoType;

struct UndoFlicState;

/* Extra objects a node carries alongside (or instead of) the frame. */
#define UNDO_AUX_ALT 1  /* alt_file holds the swap screen, "" if none */
#define UNDO_AUX_MASK 2 /* mask_file holds the mask, "" if none */
#define UNDO_AUX_CELPOS 4 /* cel_pos holds the cel position */
#define UNDO_AUX_CEL 8    /* cel_file/cel_flc/cel_rast hold the whole cel, "" if none */
#define UNDO_AUX_CELFRAME 16 /* cel_frame holds the cel's current frame */

/* Returned (as a non-error) by the push functions when the push was
 * suppressed, so callers that may undo_pop() on failure can tell it from a
 * real push. */
#define UNDO_PUSH_SKIPPED 1

/* The file a saved cel image (cel_flc) was copied from, as it was then.
 * Lets a later snapshot of the same image share the copy instead of making
 * another, and lets a restore point the cel back at the user's own file
 * while that file is unchanged. */
typedef struct UndoCelSource {
	char path[PATH_MAX]; /* resolved path; "" when not known */
	Fli_id id;           /* the image flic's header id */
	int64_t size;        /* file size and modification time */
	int64_t mtime_s;
	int32_t mtime_ns;
	char user; /* the user's own file, not the cel temp image */
} UndoCelSource;

/* Node in the undo/redo stack */
typedef struct UndoNode {
	char filename[64]; /* Name of file containing the data */
	struct UndoNode* next;
	SHORT start_frame; /* Starting frame of affected time segment */
	SHORT end_frame;   /* Ending frame of affected time segment */
	char cel_flc[64];  /* UNDO_CEL / UNDO_AUX_CEL: saved cel image file, "" if none */
	char cel_file[64]; /* UNDO_AUX_CEL: saved THECEL.TMP copy, "" if no cel */
	char cel_rast[64]; /* UNDO_CEL / UNDO_AUX_CEL: the cel's raster as shown, "" if none */
	UndoCelSource cel_src; /* UNDO_CEL / UNDO_AUX_CEL: where cel_flc came from */
	char alt_file[64];  /* swap screen snapshot when UNDO_AUX_ALT */
	char mask_file[64]; /* mask snapshot when UNDO_AUX_MASK */
	char make_mask;     /* vs.make_mask / vs.use_mask when UNDO_AUX_MASK */
	char use_mask;
	unsigned aux;       /* UNDO_AUX_* objects captured in this node */
	Fcelpos cel_pos;   /* UNDO_CELPOS: the saved position */
	SHORT cel_frame;   /* UNDO_AUX_CELFRAME: the cel's frame */
	UndoType type;     /* Type of undo operation */
	LONG speed;        /* UNDO_SPEED: the speed to restore */
	struct UndoFlicState* flic; /* UNDO_TIME_SEGMENT: vs fields and overlays */
} UndoNode;

/* Main undo system structure */
typedef struct {
	char undo_dir[PATH_MAX]; /* Directory for undo files */
	UndoNode* undo_head;     /* Most recent undo operation */
	UndoNode* redo_head;     /* Most recent redo operation */
	uint64_t undo_count;     /* Number of operations in undo stack */
	uint64_t redo_count;     /* Number of operations in redo stack */
	Rcel* undo_cel;          /* temp space to load the cel for copying */
} UndoSystem;

/* Initialize the undo system.  The undo directory is "undo" inside the
 * configured temp path (vconfg.temp_path); calling again re-targets it and
 * drops any existing history.  If the directory holds a manifest written for
 * the temp flic that is now open, that history is restored; otherwise the
 * directory is emptied. */
Errcode undo_init(void);

/* Write both stacks to <undo dir>/manifest, stamped with the temp flic's
 * update_time.  Call after flushing the temp flic header, before Exit. */
Errcode undo_save_manifest(void);

/* Release the in-memory history but keep the files and manifest on disk, so
 * the next undo_init() can pick the history up again. */
void undo_suspend(void);

/* Leaving the program.  keep_history (Exit): persist the history for the next
 * launch; otherwise (Quit) discard it and empty the undo directory.  Call
 * after the temp flic header has been flushed. */
void undo_exit(bool keep_history);

/* Drop all history and release resources. */
void undo_cleanup(void);

/* Save the current frame as a new undo step for a user operation.  Any redo
 * history is discarded. */
Errcode undo_push(const UndoType type);

/* Like undo_push, but leaves the redo history alone, for a long operation
 * that may be aborted.  Call undo_discard_redo() once it commits. */
Errcode undo_push_keep_redo(const UndoType type);
void undo_discard_redo(void);

/* Check the result of the snapshot taken before an operation that changes
 * frames.  Success (or UNDO_PUSH_SKIPPED) means go ahead.  If the snapshot
 * failed, the error is shown and Err_reported comes back: the caller must
 * leave the flic alone, since older entries depend on its frame layout.
 * Undo being off altogether (Err_undo_init) is not a refusal. */
Errcode undo_refuse_failed_push(Errcode push_result);

/* Start a user operation: save_undo() (keeps undof as the pre-op frame, cmap
 * included) then push a snapshot.  Push failure is not fatal to the caller. */
Errcode undo_begin(const UndoType type);

/* Like undo_begin, but the entry also carries the objects in 'aux'
 * (UNDO_AUX_*), restored together with the frame by one Undo. */
Errcode undo_begin_aux(const UndoType type, unsigned aux);

/* Start an operation that changes both the frame and the cel position: one
 * Frame entry whose Undo also puts the cel back at 'before'. */
Errcode undo_begin_frame_celpos(const Fcelpos* before);

/* Around an operation that renders the cel and moves it on (Paste, renders
 * that use the cel): every undo entry pushed in between also records the
 * cel's position 'pos' and its frame 'frame' from before the operation, and
 * Undo puts the cel back there.  enter/leave nest; the outermost wins. */
void undo_cel_before_enter(const Fcelpos* pos, SHORT frame);
void undo_cel_before_leave(void);

/* While a Poco program runs (enter/leave nest), pushes are suppressed so the
 * whole run is the single entry made before it started. */
void undo_run_enter(void);
void undo_run_leave(void);

/* Did a history barrier (undo_clear_all: load, reset, resize) drop the run's
 * entry since the run started or since the last call?  Clears the flag. */
bool undo_run_take_barrier(void);

/* While a modal editor with its own undo (tween, optics, text editor, cel
 * menu) is open, the global stack takes no pushes of frame or object entries.
 * Whole-flic entries (UNDO_TIME_SEGMENT, UNDO_SPEED) are not suspended: they
 * come from commits the editor has no undo for (render, time-menu edits).
 * Single-frame renders from inside an editor (AUTO_EDITOR_RENDER) bracket the
 * commit with undo_commit_enter/leave, which lifts the suspension.
 * enter/leave nest. */
/* A visit to the Anim Cel menu, Tween or Optics is one undo step:
 * undo_session_begin snapshots the whole scene and enters the modal
 * suspension; inside, every push is dropped; undo_session_end keeps the step
 * if anything changed, else drops it and leaves the redo stack as it was.
 * They nest; only the outermost pair counts. */
void undo_session_begin(void);
void undo_session_end(void);
void undo_modal_enter(void);
void undo_modal_leave(void);
void undo_commit_enter(void);
void undo_commit_leave(void);
bool undo_global_suspended(void);

/* Push a Flic snapshot for an operation that already built a replacement
 * temp flic.  old_file (the flic as it was before the operation) is moved into
 * the undo directory rather than copied.  Call before changing vs.frame_ix,
 * vs.start_seg/stop_seg or the overlays, which are recorded now. */
Errcode undo_push_flic_adopt(const char* old_file);

/* Record, before an operation that ends in undo_push_flic_adopt, the state
 * the adopt push keeps besides the flic: the mask, while Create Mask is on.
 * The next undo_push_flic_adopt takes it; undo_adopt_cancel drops it when
 * the operation fails before that point. */
Errcode undo_adopt_begin(void);
void undo_adopt_cancel(void);

/* Record the cel position 'before' as an undo step (the position the cel
 * had before a move, turn or stretch).  Does nothing while the cel menu is
 * open. */
Errcode undo_push_cel_position(const Fcelpos* before);

/* Save the current frame as a redo step (does not touch the undo stack). */
Errcode redo_push(const UndoType type);

Errcode undo_perform(void);
Errcode redo_perform(void);

bool undo_available(void);
bool redo_available(void);

/* Forget all undo and redo history (deletes the files). */
void undo_clear_all(void);

/* Pop an operation without adding it to the other stack. */
void undo_pop(void);
void redo_pop(void);

/* Test hooks: number of entries on each stack. */
uint64_t undo_stack_count(void);
uint64_t redo_stack_count(void);

/* Test hook: number of whole temp flic copies taken so far. */
uint64_t undo_flic_snapshot_count(void);

#endif /* UNDO_REDO_H */
