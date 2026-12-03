//
// Created by Charles Wardlaw on 2022-10-02.
//

#ifndef ANIMATOR_PRO_PJ_SDL_H
#define ANIMATOR_PRO_PJ_SDL_H

#include <stdtypes.h>

#include "pj_dialog.h"


/*--------------------------------------------------------------*/
struct SDL_Surface;
struct SDL_Palette;
struct SDL_Window;
struct SDL_Renderer;
struct SDL_Rect;

extern struct SDL_Surface* s_surface;
extern struct SDL_Window* window;
extern struct SDL_Surface* s_window_surface;
extern struct SDL_Renderer* renderer;
extern struct SDL_Texture* render_target;
extern struct SDL_Palette* vga_palette;

#define SDL_BITSPERPIXEL(format) (SDL_ISPIXELFORMAT_FOURCC(format) ? 0 : (((format) >> 8) & 0xFF))


int pj_sdl_get_video_size(LONG* width, LONG* height);
int pj_sdl_get_window_size(LONG* width, LONG* height);
int pj_sdl_get_window_scale(float* x, float* y);
LONG pj_sdl_get_display_scale(void);
struct SDL_FRect pj_sdl_fit_surface(const struct SDL_Surface* source, int target_w, int target_h);
/* Converts the screen into the window's XRGB8888 texture (pitch in bytes)
 * and presents it. */
typedef void (*pj_sdl_compose_func)(void* pixels, int pitch);
void pj_sdl_flip_window_surface(pj_sdl_compose_func compose);

/* For tests: fn(data) runs after every present (NULL: none). */
void pj_sdl_set_present_hook(void (*fn)(void* data), void* data);

/* For tests: fn() is pj_clock_1000 instead (NULL: SDL's millisecond clock). */
void pj_sdl_set_clock_hook(long (*fn)(void));

/* Milliseconds a present waits for after the one before: 90% of the
 * display's refresh period, 0 (no wait) headless. */
int pj_sdl_present_interval(void);

/* For tests: millis >= 0 is the present interval instead (-1: the
 * display's), and fn(millis) is the wait for it (NULL: SDL_Delay). */
void pj_sdl_set_present_interval(int millis);
void pj_sdl_set_delay_hook(void (*fn)(int millis));

/* Whether SDL runs on a driver with no display (dummy, offscreen). */
bool pj_sdl_headless(void);


const char* pj_sdl_resources_path();
const char* pj_sdl_preferences_path();

bool pj_is_directory(const char* path);

/* Show a native file dialog and block until it closes. NULL or empty title,
 * accept_label, patterns or default_location are left to the platform.
 * patterns is an SDL filter pattern ("fli;flc"); see pj_dialog_suffi_to_patterns.
 * Returns a static path buffer, or NULL on cancel or error. */
char* pj_dialog_file(Pj_dialog_mode mode, const char* title, const char* accept_label,
					 const char* filter_name, const char* patterns, const char* default_location);
char* pj_dialog_file_open(const char* type_name, const char* extensions, const char* default_path);
char* pj_dialog_file_save(const char* type_name, const char* extensions, const char* default_path);

// from sdl_mac.m
const char* pj_sdl_mac_bundle_path();

/* Move a file to the system Trash (macOS Trash, Windows Recycle Bin,
 * freedesktop trash on Linux).  Returns Success, Err_no_file when the file
 * does not exist, Err_no_trash when the file's volume has no trash (the
 * caller may then offer to delete it outright), or another error.
 * The macOS version is in sdl_mac.m, the others in trash.c. */
Errcode pj_trash_file(const char* utf8_path);

/* As pj_trash_file, and also writes where the file now lives (UTF-8) into
 * trashed_path when the platform reports it; otherwise trashed_path gets
 * an empty string.  trashed_path may be NULL. */
Errcode pj_trash_file_to(const char* utf8_path, char* trashed_path, size_t trashed_size);

#ifndef MIN
#define MIN(x, y) (x < y ? x : y)
#endif

#ifndef MAX
#define MAX(x, y) (x > y ? x : y)
#endif

#ifdef _MSC_VER
#define PATH_MAX 1024
#endif

#endif  // ANIMATOR_PRO_PJ_SDL_H
