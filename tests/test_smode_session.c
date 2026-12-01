/* test_smode_session.c - the interactive Poco run path keeps the activation
 * alive for a script mode: EnterMode() is honoured after main returns, the
 * script's library state survives into the session, ModeRestart() runs main
 * again, and a script that never calls EnterMode() runs as it always has. */

#include "minunit.h"

#include <stdio.h>
#include <string.h>

#include <poco/poco.h>

#include "smode.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "qpoco.h"

#define MAX_SESSIONS 4

typedef struct {
	int sessions;
	bool active[MAX_SESSIONS];
	char name[MAX_SESSIONS][SMODE_NAME_SIZE];
	unsigned flags[MAX_SESSIONS];
	int call_result[MAX_SESSIONS];  /* result of 'call', or -1 */
	int restarted[MAX_SESSIONS];    /* the script global 'restarted', or -1 */
	const char* call;               /* named function to call, or NULL */
	const char* call_first_only;    /* named function for the first session */
} Probe;

static Probe probe;
static void* quiet_token;

static Errcode probe_session(PocoActivation* activation, void* data)
{
	Probe* p = data;
	int ix = p->sessions++;
	const char* call;
	PocoCallbackValue value;

	if (ix >= MAX_SESSIONS) {
		return Err_too_big;
	}
	p->active[ix] = smode_active();
	strncpy(p->name[ix], smode_request_name(), SMODE_NAME_SIZE - 1);
	p->flags[ix] = smode_request_flags();
	value = poco_activation_get_global(activation, "restarted");
	p->restarted[ix] = value.kind == POCO_CALLBACK_VALUE_INT ? value.value.int_value : -1;
	p->call_result[ix] = -1;
	call = (ix == 0 && p->call_first_only != NULL) ? p->call_first_only : p->call;
	if (call != NULL) {
		PocoCall* pc = NULL;
		PocoCallbackValue result = {0};

		if (poco_call_begin(activation, call, &pc) == POCO_STATUS_OK &&
			poco_call_invoke(pc, &result) == POCO_STATUS_OK) {
			p->call_result[ix] =
				result.kind == POCO_CALLBACK_VALUE_INT ? result.value.int_value : 0;
		}
		poco_call_end(pc);
	}
	return Success;
}

static void test_setup(void)
{
	memset(&probe, 0, sizeof(probe));
	smode_set_runner(probe_session, &probe);
}

static void test_teardown(void)
{
	smode_set_runner(NULL, NULL);
	undo_fixture_errors_to_stderr(false, quiet_token);
	quiet_token = NULL;
	undo_cleanup();
	undo_fixture_cleanup();
}

static int begin(void)
{
	if (undo_fixture_init(2) < 0) {
		return 0;
	}
	quiet_token = undo_fixture_errors_to_stderr(true, NULL);
	if (undo_init() < 0) {
		return 0;
	}
	undo_clear_all();
	return 1;
}

static void fixture_path(char* buf, size_t size, const char* name)
{
	snprintf(buf, size, "%s/%s", undo_fixture_dir(), name);
}

static int write_file(const char* path, const char* text)
{
	FILE* f = fopen(path, "w");

	if (f == NULL) {
		return -1;
	}
	fputs(text, f);
	fclose(f);
	return 0;
}

static bool file_holds(const char* path, const char* text)
{
	char buf[256];
	size_t n;
	FILE* f = fopen(path, "r");

	if (f == NULL) {
		return false;
	}
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';
	return strcmp(buf, text) == 0;
}

static Errcode run_script(const char* name, const char* text)
{
	char path[1024];

	fixture_path(path, sizeof(path), name);
	if (write_file(path, text) < 0) {
		return Err_create;
	}
	return qrun_pocofile(path, false);
}

MU_TEST(script_without_entermode_runs_and_cleans_up_as_before)
{
	char out[1024];
	char text[2048];

	mu_check(begin());
	fixture_path(out, sizeof(out), "left_open.txt");
	/* The file is never closed by the script: library cleanup at the end of
	 * the run is what closes (and flushes) it. */
	snprintf(text, sizeof(text),
			 "void main(void)\n{\n"
			 "\tFILE *f = fopen(\"%s\", \"w\");\n"
			 "\tchar *buf = malloc(64);\n"
			 "\tfprintf(f, \"written\");\n"
			 "}\n",
			 out);
	mu_check(run_script("plain.poc", text) >= Success);
	mu_check(file_holds(out, "written"));
	mu_check(probe.sessions == 0);
	mu_check(!smode_active());
	mu_check(!smode_requested());
}

MU_TEST(entermode_request_is_seen_by_the_host_after_main_returns)
{
	mu_check(begin());
	mu_check(run_script("request.poc",
						"int restarted;\n"
						"void main(void)\n{\n"
						"\tif (InMode()) return;\n"
						"\tEnterMode(\"demo\", 1);\n"
						"}\n") >= Success);
	mu_check(probe.sessions == 1);
	mu_check(probe.active[0]);
	mu_check(strcmp(probe.name[0], "demo") == 0);
	mu_check(probe.flags[0] == 1);
	/* The request is consumed with the session. */
	mu_check(!smode_active());
	mu_check(!smode_requested());
}

MU_TEST(entermode_rejects_a_bad_request)
{
	mu_check(begin());
	mu_check(run_script("bad.poc",
						"void main(void)\n{\n"
						"\tif (EnterMode(\"\", 0) >= 0) return;\n"
						"\tif (EnterMode(\"m\", 0x100) >= 0) return;\n"
						"}\n") >= Success);
	mu_check(probe.sessions == 0);
}

MU_TEST(entermode_in_a_failed_main_starts_no_session)
{
	mu_check(begin());
	mu_check(run_script("fails.poc",
						"void main(void)\n{\n"
						"\tint *p = NULL;\n"
						"\tEnterMode(\"demo\", 0);\n"
						"\t*p = 1;\n"
						"}\n") < Success);
	mu_check(probe.sessions == 0);
	mu_check(!smode_active());
	mu_check(!smode_requested());
}

MU_TEST(script_malloc_from_main_is_alive_when_the_session_starts)
{
	mu_check(begin());
	probe.call = "check";
	mu_check(run_script("alive.poc",
						"char *buf;\n"
						"int check(void)\n{\n"
						"\tif (buf == NULL || strcmp(buf, \"kept\") != 0) return 0;\n"
						"\tstrcpy(buf, \"used\");\n"
						"\tif (strcmp(buf, \"used\") != 0) return 0;\n"
						"\treturn 7;\n"
						"}\n"
						"void main(void)\n{\n"
						"\tbuf = malloc(32);\n"
						"\tstrcpy(buf, \"kept\");\n"
						"\tEnterMode(\"alive\", 0);\n"
						"}\n") >= Success);
	mu_check(probe.sessions == 1);
	mu_check(probe.call_result[0] == 7);
}

MU_TEST(mode_restart_runs_main_again_with_argv1)
{
	mu_check(begin());
	probe.call_first_only = "again";
	mu_check(run_script("restart.poc",
						"int restarted;\n"
						"int again(void)\n{\n"
						"\tModeRestart(\"second\");\n"
						"\treturn 1;\n"
						"}\n"
						"int main(int argc, char **argv)\n{\n"
						"\tif (argc == 2 && strcmp(argv[1], \"second\") == 0)\n"
						"\t\trestarted = 1;\n"
						"\telse if (argc == 1)\n"
						"\t\trestarted = 0;\n"
						"\telse\n"
						"\t\trestarted = 9;\n"
						"\tEnterMode(\"restart\", 0);\n"
						"\treturn 0;\n"
						"}\n") >= Success);
	mu_check(probe.sessions == 2);
	mu_check(probe.call_result[0] == 1);
	mu_check(probe.restarted[0] == 0);
	mu_check(probe.restarted[1] == 1);
	mu_check(!smode_active());
	mu_check(!smode_requested());
}

MU_TEST(chain_after_a_session_is_ignored_and_reported)
{
	char marker[1024];
	char next[1024];
	char text[2048];
	int ignored = smode_chains_ignored();

	mu_check(begin());
	fixture_path(marker, sizeof(marker), "chained.txt");
	fixture_path(next, sizeof(next), "next.poc");
	snprintf(text, sizeof(text),
			 "void main(void)\n{\n"
			 "\tFILE *f = fopen(\"%s\", \"w\");\n"
			 "\tfprintf(f, \"ran\");\n"
			 "\tfclose(f);\n"
			 "}\n",
			 marker);
	mu_check(write_file(next, text) == 0);
	snprintf(text, sizeof(text),
			 "void main(void)\n{\n"
			 "\tPocoChainTo(\"%s\");\n"
			 "\tEnterMode(\"chain\", 0);\n"
			 "}\n",
			 next);
	mu_check(run_script("chain.poc", text) >= Success);
	mu_check(probe.sessions == 1);
	mu_check(!file_holds(marker, "ran"));
	mu_check(smode_chains_ignored() == ignored + 1);

	/* Without a session the chain still runs. */
	snprintf(text, sizeof(text),
			 "void main(void)\n{\n"
			 "\tPocoChainTo(\"%s\");\n"
			 "}\n",
			 next);
	mu_check(run_script("chain2.poc", text) >= Success);
	mu_check(file_holds(marker, "ran"));
	mu_check(smode_chains_ignored() == ignored + 1);
}

MU_TEST_SUITE(smode_session_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(script_without_entermode_runs_and_cleans_up_as_before);
	MU_RUN_TEST(entermode_request_is_seen_by_the_host_after_main_returns);
	MU_RUN_TEST(entermode_rejects_a_bad_request);
	MU_RUN_TEST(entermode_in_a_failed_main_starts_no_session);
	MU_RUN_TEST(script_malloc_from_main_is_alive_when_the_session_starts);
	MU_RUN_TEST(mode_restart_runs_main_again_with_argv1);
	MU_RUN_TEST(chain_after_a_session_is_ignored_and_reported);
}

int main(void)
{
	MU_RUN_SUITE(smode_session_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
