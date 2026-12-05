/* init_sdl.c */

#define SCRNINIT_CODE
#define VDEV_INTERNALS
#include <SDL3/SDL.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifndef _MSC_VER
#include <unistd.h>
#endif

#include "aaconfig.h"
#include "argparse.h"
#include "errcodes.h"
#include "jimk.h"
#include "msfile.h"
#include "pj_sdl.h"
#include "resource.h"

char pj_mcga_name[] = "=SDL.DRV";

// from xfile.c
extern const char* SEP;

Doserr pj_dget_err(void)
{
	return -1;
}

void new_config(void)
{
}

/*--------------------------------------------------------------*/
static int dir_exists(const char* const path)
{
	struct stat info;

	int statRC = stat(path, &info);
	if (statRC != 0) {
		if (errno == ENOENT) {
			return 0;
		}  // something along the path does not exist
		if (errno == ENOTDIR) {
			return 0;
		}  // something in path prefix is not a dir
		return -1;
	}

	return (info.st_mode & S_IFDIR) ? 1 : 0;
}

/*--------------------------------------------------------------*/
/* The command line: the caller's switches and do_others, with  */
/* the startup switches of the DOS version (startup.c).          */
/*--------------------------------------------------------------*/

static Do_aparse others;

static Errcode set_config_name(Argparse_list* ap, int argc, char** argv, int position)
{
	(void)ap;
	(void)position;
	if (vb.config_name != NULL || argc < 2 || *argv[1] == '-') {
		return Err_bad_input;
	}
	vb.config_name = argv[1];
	return 1;
}

/* -m and -mem take a size: memory is not limited here. */
static Errcode skip_memory(Argparse_list* ap, int argc, char** argv, int position)
{
	(void)ap;
	(void)argv;
	(void)position;
	return argc < 2 ? Err_bad_input : 1;
}

/* -drv and -d take a driver and a mode: there is only the SDL driver. */
static Errcode skip_vdriver(Argparse_list* ap, int argc, char** argv, int position)
{
	(void)ap;
	(void)argv;
	(void)position;
	return argc < 3 ? Err_bad_input : 2;
}

static Errcode rethelp(Argparse_list* ap, int argc, char** argv, int position)
{
	(void)ap;
	(void)argc;
	(void)argv;
	(void)position;
	return Err_reported;
}

/* What no switch takes: macOS's own arguments (-psn_..., and -NS... or
 * -Apple... with a value, as Xcode passes) are skipped; the rest is the
 * caller's. */
static Errcode other_arg(Argparse_list* ap, int argc, char** argv, int position)
{
	const char* arg = argv[0];

	if (strncmp(arg, "-psn_", 5) == 0) {
		return 0;
	}
	if (strncmp(arg, "-NS", 3) == 0 || strncmp(arg, "-Apple", 6) == 0) {
		return argc < 2 ? 0 : 1;
	}
	return others != NULL ? others(ap, argc, argv, position) : Err_bad_input;
}

static Errcode parse_command_line(Argparse_list* more_args, Do_aparse do_others, int argc,
								  char** argv)
{
	static Argparse_list apl[] = {
		ARGP(apl, 0, "-?", rethelp),
		ARGP(apl, 1, "?", rethelp),
		ARGP(apl, 2, "/?", rethelp),
		ARGP(apl, 3, "-drv", skip_vdriver),
		ARGP(apl, 4, "-d", skip_vdriver),
		ARGP(apl, 5, "-cfg", set_config_name),
		ARGP(apl, 6, "-c", set_config_name),
		ARGP(apl, 7, "-m", skip_memory),
		ARGP(apl, APLAST, "-mem", skip_memory),
	};

	vb.config_name = NULL;
	if (argc < 2 || argv == NULL) {
		return Success;
	}
	apl[Array_els(apl) - 1].next = more_args;
	others = do_others;
	if (parse_args(apl, other_arg, argc, argv) < Success) {
		fprintf(stderr,
				"usage: %s [-poc script.poc] [-flic file.flc] [-cfg config] [file.flc | "
				"script.poc]\n",
				argv[0] != NULL ? argv[0] : "ani");
		return Err_reported;
	}
	return Success;
}

/*--------------------------------------------------------------*/

Errcode init_pj_startup(Argparse_list* more_args, Do_aparse do_others, int argc, char** argv,
						char* help_key, char* menufile_name)
{
	bool force_config;
	Errcode err;
	(void)help_key;

	vb.ivmode = -1;

	init_stdfiles();
	init_mem(0);

	/* init_resource_path(char *path); */

	char resource_paths[3][PATH_MAX];
	int resource_paths_count = 2;
	getcwd(resource_paths[1], PATH_MAX);

	snprintf(resource_paths[0], PATH_MAX, pj_sdl_resources_path());
	snprintf(resource_paths[1], PATH_MAX, "%s%sresource", resource_paths[1], SEP);

	err = Failure;

	for (int i = 0; i < resource_paths_count; i++) {
		if (dir_exists(resource_paths[i])) {
			snprintf(resource_dir, PATH_MAX, resource_paths[i]);
			err = init_menu_resource(menufile_name);
			if (err == Success) {
				fprintf(stdout, "+ Resources folder:  %s\n", resource_dir);
				fflush(stdout);
				break;
			}
		}
	}

	if (err < Success) {
		return err;
	}

	if ((err = parse_command_line(more_args, do_others, argc, argv)) < Success) {
		return err;
	}

	if (vb.config_name == NULL) {
		force_config = true;
		vb.config_name = get_default_config_name();
	} else {
		force_config = false;
	}

	err = init_config(force_config);
	if (err < Success) {
		return err;
	}

	return Success;
}

/* Whether SDL is to run without a display (SDL_VIDEODRIVER dummy or
 * offscreen), known before SDL_Init. */
static bool headless_requested(void)
{
	const char* driver = SDL_GetHint(SDL_HINT_VIDEO_DRIVER);

	if (driver == NULL) {
		driver = SDL_getenv("SDL_VIDEODRIVER");
	}
	return driver != NULL &&
		   (SDL_strcasecmp(driver, "dummy") == 0 || SDL_strcasecmp(driver, "offscreen") == 0);
}

Errcode open_pj_startup_screen(Errcode (*init_with_screen)(void* data), void* data)
{
	Screen_mode* open_mode;
	Screen_mode* alt_mode;

	Uint32 flags =
		(SDL_INIT_AUDIO | SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD | SDL_INIT_EVENTS);

	/* Register as a regular foreground GUI app so the window can take focus
	 * over the launching terminal on macOS. Must be set before SDL_Init. */
	SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "0");

	/* With a display, SIGTERM and SIGINT arrive as SDL_EVENT_QUIT and Home
	 * asks the Quit question.  Without one nobody can answer it: leave the
	 * signals their default action, so a headless run (a test, a script
	 * run) stops when it is told to. */
	if (headless_requested()) {
		SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
	}

	SDL_Init(flags);

	open_mode = &vconfg.smode;
	alt_mode = NULL;

	return init_screen(open_mode, alt_mode, init_with_screen, data);
}

void cleanup_startup(void)
{
}
