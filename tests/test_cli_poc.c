/* test_cli_poc.c - the command line of the real ani: -poc names a script
 * that runs once the screen is up, and an unknown switch is refused.
 *
 * ani runs on SDL's dummy video driver, its preferences in a directory of
 * the build tree, from src/ (where it finds its resources).  The script
 * writes a file and ani then goes on to its menus, so the test stops it
 * once the file is there. */

#include "minunit.h"

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

#include <SDL3/SDL.h>

#ifndef ANI_EXE
#error ANI_EXE must name the built ani
#endif

#define RUN_LIMIT_MS 60000
/* how long ani may take to stop once signalled */
#define SIGNAL_LIMIT_MS 10000

static char dir[1024], prefs[1024], script[1024], marker[1024], done[1024];

static void test_setup(void)
{
	snprintf(dir, sizeof(dir), "%s", CLI_POC_DIR);
	snprintf(prefs, sizeof(prefs), "%s/prefs", dir);
	snprintf(script, sizeof(script), "%s/mark.poc", dir);
	snprintf(marker, sizeof(marker), "%s/ran.txt", dir);
	snprintf(done, sizeof(done), "%s/done.txt", dir);
	SDL_CreateDirectory(prefs);
	SDL_RemovePath(marker);
	SDL_RemovePath(done);
}

static void test_teardown(void)
{
	SDL_RemovePath(marker);
	SDL_RemovePath(done);
	SDL_RemovePath(script);
}

static bool write_text(const char* path, const char* text)
{
	FILE* f = fopen(path, "w");

	if (f == NULL) {
		return false;
	}
	fputs(text, f);
	return fclose(f) == 0;
}

/* ani with args (after its name).  Once stop_on exists (if not NULL) it is
 * sent signal sig, or killed if sig is 0; *stopped says stop_on appeared,
 * and *exited (if not NULL) that ani then exited of itself, within
 * SIGNAL_LIMIT_MS of the signal.  Its exit code; -1 if it did not exit by
 * itself. */
static int run_ani_signal(const char* const* args, const char* stop_on, int sig, bool* stopped,
						  bool* exited)
{
	const char* argv[8];
	SDL_Environment* env = SDL_CreateEnvironment(true);
	SDL_PropertiesID props = SDL_CreateProperties();
	SDL_Process* p;
	Uint64 t0 = SDL_GetTicks();
	int i, code = -1;

	*stopped = false;
	if (exited != NULL) {
		*exited = false;
	}
	argv[0] = ANI_EXE;
	for (i = 0; args[i] != NULL && i < 6; i++) {
		argv[i + 1] = args[i];
	}
	argv[i + 1] = NULL;
	SDL_SetEnvironmentVariable(env, "SDL_VIDEODRIVER", "dummy", true);
	SDL_SetEnvironmentVariable(env, "SDL_AUDIODRIVER", "dummy", true);
	SDL_SetEnvironmentVariable(env, "VPAINT_PREFS_DIR", prefs, true);
	SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void*)argv);
	SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
	SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, ANI_SRC_DIR);
	p = SDL_CreateProcessWithProperties(props);
	SDL_DestroyProperties(props);
	SDL_DestroyEnvironment(env);
	if (p == NULL) {
		fprintf(stderr, "cannot run %s: %s\n", ANI_EXE, SDL_GetError());
		return -1;
	}
	for (;;) {
		if (SDL_WaitProcess(p, false, &code)) {
			break;
		}
		if (stop_on != NULL && SDL_GetPathInfo(stop_on, NULL)) {
			*stopped = true;
			break;
		}
		if (SDL_GetTicks() - t0 > RUN_LIMIT_MS) {
			break;
		}
		SDL_Delay(20);
	}
	if (*stopped && sig != 0) {
		pid_t pid = (pid_t)SDL_GetNumberProperty(SDL_GetProcessProperties(p), SDL_PROP_PROCESS_PID_NUMBER, 0);

		t0 = SDL_GetTicks();
		if (pid > 0 && kill(pid, sig) == 0) {
			while (SDL_GetTicks() - t0 < SIGNAL_LIMIT_MS) {
				if (SDL_WaitProcess(p, false, &code)) {
					if (exited != NULL) {
						*exited = true;
					}
					break;
				}
				SDL_Delay(20);
			}
		}
		if (exited == NULL || !*exited) {
			code = -1;
		}
	}
	if (code == -1 || (*stopped && (exited == NULL || !*exited))) {
		SDL_KillProcess(p, true);
		SDL_WaitProcess(p, true, NULL);
		code = -1;
	}
	SDL_DestroyProcess(p);
	return code;
}

static int run_ani(const char* const* args, const char* stop_on, bool* stopped)
{
	return run_ani_signal(args, stop_on, 0, stopped, NULL);
}

/* A script that writes the file the test waits for, then ani is at Home. */
static bool write_done_script(void)
{
	char text[2048];

	snprintf(text, sizeof(text), "void main(void)\n{\n\tFILE *f = fopen(\"%s\", \"w\");\n\tfclose(f);\n}\n",
			 done);
	return write_text(script, text);
}

/* SIGTERM to a headless ani waiting at Home stops it (SDL used to turn the
 * signal into a quit event that nothing read, so only SIGKILL did). */
MU_TEST(sigterm_stops_a_headless_ani)
{
	const char* args[] = {"-poc", script, NULL};
	bool stopped, exited;

	mu_check(write_done_script());
	run_ani_signal(args, done, SIGTERM, &stopped, &exited);
	mu_check(stopped);
	mu_check(exited);
}

MU_TEST(sigint_stops_a_headless_ani)
{
	const char* args[] = {"-poc", script, NULL};
	bool stopped, exited;

	mu_check(write_done_script());
	run_ani_signal(args, done, SIGINT, &stopped, &exited);
	mu_check(stopped);
	mu_check(exited);
}

MU_TEST(ani_dash_poc_runs_the_named_script)
{
	char text[2048];
	char got[16] = "";
	const char* args[] = {"-poc", script, NULL};
	bool stopped;
	FILE* f;

	/* the marker, then (once it is closed) the file the test waits for */
	snprintf(text, sizeof(text),
			 "void main(void)\n{\n\tFILE *f = fopen(\"%s\", \"w\");\n\n"
			 "\tfprintf(f, \"ran\\n\");\n\tfclose(f);\n"
			 "\tf = fopen(\"%s\", \"w\");\n\tfclose(f);\n}\n",
			 marker, done);
	mu_check(write_text(script, text));
	run_ani(args, done, &stopped);
	mu_check(stopped);
	f = fopen(marker, "r");
	mu_check(f != NULL);
	if (f != NULL) {
		mu_check(fgets(got, sizeof(got), f) != NULL);
		fclose(f);
	}
	mu_assert_string_eq("ran\n", got);
}

MU_TEST(an_unknown_switch_stops_ani_with_an_error)
{
	const char* args[] = {"-nonsense", NULL};
	bool stopped;
	int code = run_ani(args, NULL, &stopped);

	mu_check(!stopped);
	mu_check(code != 0 && code != -1);
}

MU_TEST_SUITE(cli_poc_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(ani_dash_poc_runs_the_named_script);
	MU_RUN_TEST(an_unknown_switch_stops_ani_with_an_error);
	MU_RUN_TEST(sigterm_stops_a_headless_ani);
	MU_RUN_TEST(sigint_stops_a_headless_ani);
}

int main(void)
{
	MU_RUN_SUITE(cli_poc_suite);
	MU_REPORT();
	return MU_EXIT_CODE;
}
