/* shelf_screen.h - the Media Shelf screen: a modal full-screen browser of
 * one folder's subfolders, flics and cels.
 *
 * The screen is laid out at 320x200 (the mockup's coordinates) and scaled
 * by a whole-screen scale to the screen size, built from Buttons and shown
 * through the menu window machinery.  While it is open the UI table holds
 * the 6x6x6 colour cube and the shelf's own colours (mc_set_ui_base); the
 * picture palette and the picture are never touched.
 */
#ifndef SHELF_SCREEN_H
#define SHELF_SCREEN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "shelf.h"

/* UI table entries the shelf draws with, besides the cube (0-215) and the
 * menu colours. */
#define SHELF_C_TILE 216  /* tile and preview background */
#define SHELF_C_FOLDER 217 /* folder icon */
#define SHELF_C_FOLDER_LINE 218
#define SHELF_C_CHECK_DARK 219 /* checkerboard behind a cel's clear pixels */
#define SHELF_C_CHECK_LIGHT 220

/* Open the shelf at folder, browsing for kind (SHELF_KIND_FLIC or
 * SHELF_KIND_CEL).  Returns Success with the chosen file's full path in
 * chosen (size bytes), or Err_abort (chosen untouched) when the user
 * cancels.  A folder that cannot be read shows a message in the grid.
 *
 * A click selects a tile and a second click on it within DHIT_MICROS opens
 * it; the arrows move the selection, Page Up and Down a screenful, Home and
 * End to the ends.  Enter or LOAD opens the selection: a file is chosen, a
 * folder is shown in place of this one.  Escape or CANCEL closes.
 *
 * Back (<) returns to what was shown before (a history kept while the
 * shelf is open), up (^) and Backspace go to the folder holding this one,
 * and the two path buttons go to the folder they name.  PLACES opens a
 * pull-down of Recent (the recent files that still exist, as a virtual
 * folder), Home, Desktop and Documents, the current path one folder per
 * line, the pinned folders, and pinning or unpinning the folder shown.
 *
 * FIND, or typing a printable character other than a space, turns FIND and
 * the path buttons into a field "FIND: <text>" with "n OF m"; the grid shows
 * the entries whose names hold the text (any case), the first selected.
 * Backspace edits it, Escape closes it and shows everything again, and
 * Enter opens the selection.  SORT orders the grid by name, date, size or
 * frames (folders first); the choice is kept in the shelf store for the
 * next opening.  A change of either scrolls the grid to the top.
 *
 * The selected flic plays in the preview box and on its tile (which shows
 * the play marker while it plays) at the flic's own speed, on the input
 * loop's wait task; cels and stills do not animate.  PLAY plays or pauses
 * it.  A click or drag on the scrub bar sets the frame and pauses, and then
 * Left and Right step a frame (until the grid is used again).  A click on
 * the preview, or the right button on PLAY, plays the file full screen
 * until a click or key (shelf_play_full).
 *
 * AS CEL chooses the selected file to load as the cel and returns
 * SHELF_AS_CEL rather than Success; the cel shelf has no AS CEL, as LOAD
 * loads the cel there.  MORE opens a pull-down of REVEAL (the file's folder
 * in Finder or Explorer, the shelf staying open), RENAME (a string
 * requester; an empty name, one with a separator or one already taken is
 * refused with a message, and a name without a flic or cel suffix keeps
 * the old one) and DELETE (confirmed, then to the Trash; where there is no
 * Trash, confirmed again and deleted for good).  The recents follow a
 * rename and lose a deleted file, and the grid is listed again. */
#define SHELF_AS_CEL 1
Errcode shelf_open(const char* folder, Shelf_kind kind, char* chosen, size_t size);

/* The folder the shelf starts in for a stored path (a Vset_path's path):
 * the path itself when it is a folder, else the folder holding it, else the
 * nearest folder above that exists, else Home, else ".". */
Errcode shelf_start_folder(char* dst, size_t dst_size, const char* stored);

/* The shelf as the Browse items open it: at shelf_start_folder(stored),
 * with the stored file selected when it is listed, and the grid scrolled to
 * *top_row (a row number), which is written back on closing.  Otherwise as
 * shelf_open, SHELF_AS_CEL included. */
Errcode shelf_browse(const char* stored, Shelf_kind kind, char* chosen, size_t size,
					 SHORT* top_row);

/* The UI table the shelf presents entries 0-249 from: the 6x6x6 cube in
 * 0-215 (red major, levels 0, 42, 85, 128, 170, 213), the shelf colours,
 * black elsewhere.  XRGB. */
void shelf_ui_base(uint32_t out[256]);

/* A file size as the strip shows it: "512B", "12KB", "1.2MB", "3.4GB". */
void shelf_format_size(char* dst, size_t dst_size, int64_t size);

/* A modification time as the strip shows it, against now (both seconds
 * since 1970, shown in local time): "TODAY 09:41", "YESTERDAY 18:02", or
 * "3 NOV 2026".  "" for a time of 0. */
void shelf_format_time(char* dst, size_t dst_size, int64_t mtime, int64_t now);

/* The two detail lines under the full name for entry e:
 *   "24 FRAMES  640X400  70MS"  (no speed for a still; "FOLDER", "CAN'T READ")
 *   "1.2MB  MODIFIED TODAY 09:41" */
void shelf_detail_lines(const Shelf_entry* e, int64_t now, char* line1, char* line2,
						size_t size);

/* Text as the shelf draws it: the menu fonts are 8-bit with no UTF-8, so
 * each UTF-8 character becomes one character, an accented Latin letter its
 * base letter ("caf\xC3\xA9" -> "cafe") and anything else '?'.  dst may be
 * src. */
void shelf_display_text(char* dst, size_t dst_size, const char* src);

/* For tests: the shelf open now (NULL when none is), and whether it is
 * showing the recent files rather than a folder. */
const Shelf* shelf_screen_shelf(void);
bool shelf_screen_in_recent(void);

/* For tests: what the grid shows (FIND's matches in the SORT order), the
 * entry at grid position pos (NULL past the end), the selected entry (NULL
 * for none), whether the FIND field is open, and SORT's label. */
int shelf_screen_shown_count(void);
const Shelf_entry* shelf_screen_shown(int pos);
const Shelf_entry* shelf_screen_selected(void);
bool shelf_screen_finding(void);
const char* shelf_screen_sort_label(void);

/* What DELETE moves a file to the Trash with: pj_trash_file, or fn when it
 * is not NULL (tests). */
typedef Errcode (*Shelf_trash_fn)(const char* path);
void shelf_screen_set_trash_fn(Shelf_trash_fn fn);

/* What REVEAL hands its file:// URL to: SDL_OpenURL, or fn when it is not
 * NULL (tests). */
typedef bool (*Shelf_open_url_fn)(const char* url);
void shelf_screen_set_open_url_fn(Shelf_open_url_fn fn);

/* For tests: the time the strip compares modification times with (0: the
 * clock). */
void shelf_screen_set_clock(int64_t now);

/* For tests: the preview's millisecond clock stopped at now when fixed,
 * else pj_clock_1000(). */
void shelf_screen_set_millis(bool fixed, long now);

/* For tests: the frame the preview shows (-1 with no shelf open), the
 * frame the scrub bar is at, and whether the preview is playing. */
int shelf_screen_preview_frame(void);
int shelf_screen_preview_position(void);
bool shelf_screen_preview_playing(void);

#endif
