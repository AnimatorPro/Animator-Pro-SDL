//
// Created by Charles Wardlaw on 2022-10-02.
//

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_surface.h>

#include "pj_sdl.h"


/*--------------------------------------------------------------*/
SDL_Surface* s_surface = NULL;
SDL_Window* window = NULL;
SDL_Surface* s_window_surface = NULL;
SDL_Renderer* renderer = NULL;
SDL_Texture* render_target = NULL;
SDL_Palette* vga_palette = NULL;

/*--------------------------------------------------------------*/
int pj_sdl_get_video_size(LONG* width, LONG* height)
{
	if (!s_surface) {
		*width = -1;
		*height = -1;
		return 0;
	}

	*width = s_surface->w;
	*height = s_surface->h;
	return 1;
}

/*--------------------------------------------------------------*/
int pj_sdl_get_window_size(int* width, int* height)
{
	if (!window) {
		*width = -1;
		*height = -1;
		return 0;
	}

	SDL_GetWindowSize(window, width, height);
	return 1;
}

/*--------------------------------------------------------------*/
int pj_sdl_get_window_scale(float* x, float* y)
{
	LONG video_w, video_h;
	int window_w, window_h;

	*x = 1.0f;
	*y = 1.0f;

	if (!pj_sdl_get_video_size(&video_w, &video_h)) {
		fprintf(stderr, "Unable to get video size!\n");
		return 0;
	}

	if (!pj_sdl_get_window_size(&window_w, &window_h)) {
		fprintf(stderr, "Unable to get window size!\n");
		return 0;
	}

	float video_wf = video_w;
	float video_hf = video_h;
	float window_wf = window_w;
	float window_hf = window_h;

	*x = window_wf / video_wf;
	*y = window_hf / video_hf;

	return 1;
}

/*--------------------------------------------------------------*/
LONG pj_sdl_get_display_scale()
{
	return 4;
}

/*--------------------------------------------------------------*/
static SDL_FRect pj_sdl_rect_convert(const SDL_Rect* rect)
{
	SDL_FRect result = {rect->x, rect->y, rect->w, rect->h};
	return result;
}

/*--------------------------------------------------------------*/
SDL_FRect pj_sdl_fit_surface(const SDL_Surface* source, const int target_w, const int target_h)
{
	SDL_Rect result_rect = {.x = 0, .y = 0, .w = source->w, .h = source->h};

	const double scale_x = ((double)target_w) / ((double)source->w);
	const double scale_y = ((double)target_h) / ((double)source->h);

	const bool can_scale_x = (source->h * scale_x) < target_h;

	if (can_scale_x) {
		result_rect.w = target_w;
		result_rect.h = source->h * scale_x;
		result_rect.y = (target_h - result_rect.h) / 2;
	} else {
		result_rect.h = target_h;
		result_rect.w = source->w * scale_y;
		result_rect.x = (target_w - result_rect.w) / 2;
	}

	return pj_sdl_rect_convert(&result_rect);
}

/*--------------------------------------------------------------*/
static void (*present_hook)(void* data);
static void* present_hook_data;

void pj_sdl_set_present_hook(void (*fn)(void* data), void* data)
{
	present_hook = fn;
	present_hook_data = data;
}

bool pj_sdl_headless(void)
{
	const char* driver = SDL_GetCurrentVideoDriver();

	return driver != NULL && (strcmp(driver, "dummy") == 0 || strcmp(driver, "offscreen") == 0);
}

/*--------------------------------------------------------------*/
/* Presents are paced to the display's refresh in software as well as by
 * vsync, which does not always hold them back (an occluded window on macOS
 * presents at once): a present comes at least 90% of a refresh period
 * after the one before, waiting for it if need be.  The 10% leaves room
 * for vsync's own wait, so the two together do not miss a refresh. */
long pj_clock_1000(void);

static int present_interval_override = -1;
static void (*delay_hook)(int millis);
static long last_present_ms;
static bool presented;

void pj_sdl_set_present_interval(int millis)
{
	present_interval_override = millis;
}

void pj_sdl_set_delay_hook(void (*fn)(int millis))
{
	delay_hook = fn;
}

int pj_sdl_present_interval(void)
{
	const SDL_DisplayMode* mode;
	float hz;

	if (present_interval_override >= 0) {
		return present_interval_override;
	}
	if (window == NULL || pj_sdl_headless()) {
		return 0; /* no display to keep pace with */
	}
	mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
	hz = (mode != NULL && mode->refresh_rate > 0.0f) ? mode->refresh_rate : 60.0f;
	return (int)(900.0f / hz);
}

static void pace_present(void)
{
	int interval = pj_sdl_present_interval();
	long now = pj_clock_1000();
	long wait;

	if (interval > 0 && presented) {
		wait = last_present_ms + interval - now;
		if (wait > 0 && wait <= interval) {
			if (delay_hook != NULL) {
				delay_hook((int)wait);
			} else {
				SDL_Delay((Uint32)wait);
			}
			now = pj_clock_1000();
		}
	}
	last_present_ms = now;
	presented = true;
}

void pj_sdl_flip_window_surface(pj_sdl_compose_func compose)
{
	void* pixels = NULL;
	int pitch = 0;

	pace_present(); /* before composing, so what shows is the latest */

	// Lock the texture so we have access to its pixels for writing
	if (!SDL_LockTexture(render_target, NULL, &pixels, &pitch)) {
		SDL_Log("Could not lock texture: %s", SDL_GetError());
		SDL_DestroyTexture(render_target);
		SDL_DestroyRenderer(renderer);
		SDL_DestroyWindow(window);
		SDL_Quit();
	}

	compose(pixels, pitch);

	// Unlock the texture-- commit changes
	SDL_UnlockTexture(render_target);

	const SDL_FRect source_rect =
		pj_sdl_rect_convert(&(SDL_Rect){0, 0, s_surface->w, s_surface->h});
	int window_w, window_h;
	pj_sdl_get_window_size(&window_w, &window_h);
	const SDL_FRect target_rect = pj_sdl_fit_surface(s_surface, window_w, window_h);

	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0xFF);
	SDL_RenderClear(renderer);
	SDL_RenderTexture(renderer, render_target, &source_rect, &target_rect);
	SDL_RenderPresent(renderer);
	if (present_hook != NULL) {
		present_hook(present_hook_data);
	}
}

/*--------------------------------------------------------------*/
const char* pj_sdl_resources_path()
{
	static char resources_path[PATH_MAX] = {0};
	const char* base_path = SDL_GetBasePath();

#ifdef IS_BUNDLE
	// On macOS, resources path is very specific
	snprintf(resources_path, PATH_MAX, pj_sdl_mac_bundle_path());
#else
	// When not in a bundle, use the resources folder next to the executable
	snprintf(resources_path, PATH_MAX, "%sresource", base_path);
#endif
	return resources_path;
}

/*--------------------------------------------------------------*/
const char* pj_sdl_preferences_path()
{
	static char preferences_path[PATH_MAX] = {0};
	if (preferences_path[0] == '\0') {
		/* VPAINT_PREFS_DIR redirects all preferences and temp files; the
		 * test fixture uses it to work in a scratch directory. */
		const char* override_path = SDL_getenv("VPAINT_PREFS_DIR");
		if (override_path != NULL && override_path[0] != '\0') {
			snprintf(preferences_path, PATH_MAX, "%s", override_path);
		} else {
			snprintf(preferences_path, PATH_MAX, SDL_GetPrefPath("skeletonheavy", "vpaint"));
			// eat the last separator
			preferences_path[SDL_strlen(preferences_path) - 1] = '\0';
		}
	}

	return preferences_path;
}

/*--------------------------------------------------------------
 * This is used all over.
 *--------------------------------------------------------------*/
static long (*clock_hook)(void);

void pj_sdl_set_clock_hook(long (*fn)(void))
{
	clock_hook = fn;
}

long pj_clock_1000()
{
	if (clock_hook != NULL) {
		return clock_hook();
	}
	return (long)SDL_GetTicks();
}

/*--------------------------------------------------------------*/
/*
 * File Dialog Support
 */
/*--------------------------------------------------------------*/

typedef struct {
	char** files;
	bool completed;
	SDL_Mutex* mutex;
	int error;
} DialogResult;

static void FreeFileList(char** files)
{
	if (files) {
		for (int i = 0; files[i]; i++) {
			SDL_free(files[i]);
		}
		SDL_free(files);
	}
}

static void FileDialogCallback(void* userdata, const char* const* files, int filter)
{
	(void)filter;
	DialogResult* result = (DialogResult*)userdata;

	SDL_LockMutex(result->mutex);

	// Clear previous results
	FreeFileList(result->files);
	result->files = NULL;
	result->error = 0;

	if (!files) {
		result->error = SDL_GetError()[0] ? -1 : 0;
	} else {
		// Copy file list
		int count = 0;
		while (files[count]) {
			count++;
		}

		if (count > 0) {
			result->files = SDL_malloc((count + 1) * sizeof(char*));
			if (result->files) {
				for (int i = 0; i < count; i++) {
					result->files[i] = SDL_strdup(files[i]);
				}
				result->files[count] = NULL;
			}
		}
	}

	result->completed = true;
	SDL_UnlockMutex(result->mutex);
}

/* Show a file dialog configured by props and pump events until it closes.
 * Returns the selected file list (free with FreeFileList) or NULL. */
static char** ShowDialogBlocking(SDL_FileDialogType type, SDL_PropertiesID props)
{
	DialogResult result = {0};
	result.mutex = SDL_CreateMutex();
	if (!result.mutex) {
		fprintf(stderr, "Mutex creation failed: %s\n", SDL_GetError());
		return NULL;
	}

	SDL_ShowFileDialogWithProperties(type, FileDialogCallback, &result, props);

	// Event processing loop
	SDL_Event event;
	while (1) {
		SDL_PumpEvents();
		while (SDL_PollEvent(&event)) {
			if (event.type == SDL_EVENT_QUIT) {
				SDL_DestroyMutex(result.mutex);
				FreeFileList(result.files);
				return NULL;
			}
		}

		SDL_LockMutex(result.mutex);
		bool completed = result.completed;
		SDL_UnlockMutex(result.mutex);

		if (completed) {
			break;
		}
		SDL_Delay(10);
	}

	SDL_LockMutex(result.mutex);
	char** final_files = result.files;
	if (result.error) {
		fprintf(stderr, "Dialog error: %s\n", SDL_GetError());
		FreeFileList(final_files);
		final_files = NULL;
	}
	SDL_UnlockMutex(result.mutex);

	SDL_DestroyMutex(result.mutex);
	return final_files;
}

static bool has_text(const char* s)
{
	return s != NULL && s[0] != '\0';
}

/*--------------------------------------------------------------*/
char* pj_dialog_file(Pj_dialog_mode mode, const char* title, const char* accept_label,
					 const char* filter_name, const char* patterns,
					 const char* default_location)
{
	static char chosen_path[PATH_MAX];

	SDL_PropertiesID props = SDL_CreateProperties();
	if (props == 0) {
		fprintf(stderr, "Dialog properties creation failed: %s\n", SDL_GetError());
		return NULL;
	}

	const SDL_DialogFileFilter filters[] = {
		{has_text(filter_name) ? filter_name : "Files", patterns}};
	if (has_text(patterns)) {
		SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, (void*)filters);
		SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, 1);
	}
	if (window) {
		SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, window);
	}
	if (has_text(title)) {
		SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, title);
	}
	if (has_text(accept_label)) {
		SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_ACCEPT_STRING, accept_label);
	}
	if (has_text(default_location)) {
		SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, default_location);
	}
	SDL_SetBooleanProperty(props, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, false);

	SDL_FileDialogType type =
		(mode == PJ_DIALOG_SAVE) ? SDL_FILEDIALOG_SAVEFILE : SDL_FILEDIALOG_OPENFILE;
	char** files = ShowDialogBlocking(type, props);
	SDL_DestroyProperties(props);

	if (files == NULL || files[0] == NULL) {
		FreeFileList(files);
		return NULL;
	}

	size_t len = strlen(files[0]);
	if (len >= sizeof(chosen_path)) {
		fprintf(stderr, "Dialog path too long: %s\n", files[0]);
		FreeFileList(files);
		return NULL;
	}
	memcpy(chosen_path, files[0], len + 1);
	FreeFileList(files);
	return chosen_path;
}

/*--------------------------------------------------------------*/
char* pj_dialog_file_open(const char* type_name, const char* extensions, const char* default_path)
{
	return pj_dialog_file(PJ_DIALOG_OPEN, NULL, NULL, type_name, extensions, default_path);
}

/*--------------------------------------------------------------*/
char* pj_dialog_file_save(const char* type_name, const char* extensions, const char* default_path)
{
	return pj_dialog_file(PJ_DIALOG_SAVE, NULL, NULL, type_name, extensions, default_path);
}
