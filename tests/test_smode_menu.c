/* test_smode_menu.c - a script mode's menu bar comes from the script's
 * companion .mu, its panel is the stock one with the script's buttons, and
 * keys go to the script before the frame keys. */

#include "minunit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <poco/poco.h>

#include "input.h"
#include "jimk.h"
#include "menus.h"
#include "smode.h"
#include "softmenu.h"
#include "timesels.h"
#include "undo_fixture.h"
#include "undo_redo/undo_redo.h"
#include "qpoco.h"

#ifndef SMODE_FIXTURE_DIR
#error SMODE_FIXTURE_DIR must name tests/smode
#endif

static void* quiet_token;

static void test_setup(void)
{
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
	if (undo_fixture_init(3) < 0) {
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

/* Copy tests/smode/<name> into the test's directory. */
static int copy_fixture(const char* name)
{
	char from[1024];
	char to[1024];
	char buf[4096];
	size_t n;
	FILE* in;
	FILE* out;

	snprintf(from, sizeof(from), "%s/%s", SMODE_FIXTURE_DIR, name);
	fixture_path(to, sizeof(to), name);
	if ((in = fopen(from, "rb")) == NULL) {
		return -1;
	}
	if ((out = fopen(to, "wb")) == NULL) {
		fclose(in);
		return -1;
	}
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		fwrite(buf, 1, n, out);
	}
	fclose(in);
	fclose(out);
	return 0;
}

typedef void (*Session_body)(PocoActivation* activation);

static Session_body session_body;

static Errcode run_body(PocoActivation* activation, void* data)
{
	(void)data;
	session_body(activation);
	return Success;
}

static Errcode run_session_script(const char* name, const char* text, Session_body body)
{
	char path[1024];

	session_body = body;
	smode_set_runner(run_body, NULL);
	fixture_path(path, sizeof(path), name);
	if (write_file(path, text) < 0) {
		return Err_create;
	}
	return qrun_pocofile(path, false);
}

static int global_int(PocoActivation* activation, const char* name)
{
	PocoCallbackValue value = poco_activation_get_global(activation, name);

	return value.kind == POCO_CALLBACK_VALUE_INT ? value.value.int_value : -999;
}

static void set_global_int(PocoActivation* activation, const char* name, int v)
{
	PocoCallbackValue value = {0};

	value.kind = POCO_CALLBACK_VALUE_INT;
	value.value.int_value = v;
	poco_activation_set_global(activation, name, value);
}

/* The script of the "menu" mode (its .mu is tests/smode/menu.mu). */
#define MENU_SCRIPT                                                      \
	"int entered, menu_id, menus, button_id, buttons, last_key, keys;\n" \
	"int claim_left, text_ok, text_missing, text_short;\n"               \
	"void mode_enter(void)\n{\n"                                         \
	"\tchar buf[64];\n"                                                  \
	"\tentered = 1;\n"                                                   \
	"\tModeSetChecked(102, 1);\n"                                        \
	"\tModeSetDisabled(103, 1);\n"                                       \
	"\tModeStatus(\"Ready\");\n"                                         \
	"\tif (ModeString(\"hello\", buf, 64) >= 0)\n"                       \
	"\t\ttext_ok = strcmp(buf, \"Hello there\") == 0;\n"                 \
	"\ttext_missing = ModeString(\"nothere\", buf, 64) < 0;\n"           \
	"\tif (ModeString(\"hello\", buf, 4) < 0)\n"                         \
	"\t\ttext_short = strcmp(buf, \"Hel\") == 0;\n"                      \
	"}\n"                                                                \
	"void mode_menu(int id)\n{\n"                                        \
	"\tmenu_id = id;\n\tmenus = menus + 1;\n"                            \
	"\tif (id == 201) {\n"                                               \
	"\t\tModeSetChecked(102, 0);\n\t\tModeSetDisabled(103, 0);\n"        \
	"\t\tModeSetButton(2, 0);\n\t\tModeSetButtonDisabled(4, 1);\n"       \
	"\t}\n}\n"                                                           \
	"void mode_button(int id)\n{\n"                                      \
	"\tbutton_id = id;\n\tbuttons = buttons + 1;\n}\n"                   \
	"Boolean mode_key(int key, int mods)\n{\n"                           \
	"\tlast_key = key;\n\tkeys = keys + 1;\n"                            \
	"\tif (claim_left && key == 0x4b00)\n\t\treturn 1;\n"                \
	"\treturn 0;\n}\n"                                                   \
	"void main(void)\n{\n\tEnterMode(\"menu\", 0);\n}\n"

static struct {
	Errcode begin;
	Errcode end;
	bool active;
	int value[16];
	bool flag[16];
	char text[16][64];
} seen;

static int run_menu_mode(Session_body body)
{
	memset(&seen, 0, sizeof(seen));
	if (copy_fixture("menu.mu") < 0) {
		return 0;
	}
	run_session_script("menu.poc", MENU_SCRIPT, body);
	return 1;
}

static Pull* find_item(Menuhdr* pull, SHORT id)
{
	Pull* p;
	Pull* ip;

	for (p = pull->mbs; p != NULL; p = p->next) {
		if (p->id == id) {
			return p;
		}
		for (ip = p->children->children; ip != NULL; ip = ip->next) {
			if (ip->id == id) {
				return ip;
			}
		}
	}
	return NULL;
}

/*----------------------------------------------------------------------------
 * Menu bar
 *--------------------------------------------------------------------------*/

static void body_pull(PocoActivation* activation)
{
	Menuhdr* pull;
	Pull* item;

	seen.begin = smode_begin(activation);
	pull = smode_pull();
	seen.flag[0] = pull != NULL && pull->mbs != NULL;
	if (seen.flag[0]) {
		item = find_item(pull, 101);
		seen.flag[1] = item != NULL && strcmp((char*)item->data, "Hello") == 0;
		item = find_item(pull, 200);
		seen.flag[2] = item != NULL && strcmp((char*)item->data, "View") == 0;
		seen.flag[3] = pull->dodata != NULL && pull->domenu != NULL;
		/* What the menu loop does with a selection. */
		((void (*)(Menuhdr*, SHORT))pull->dodata)(pull, 101);
	}
	seen.value[0] = global_int(activation, "menu_id");
	seen.value[1] = global_int(activation, "menus");
	seen.end = smode_end();
	seen.flag[4] = smode_pull() == NULL;
}

MU_TEST(pull_loads_from_companion_mu_and_selection_reaches_mode_menu)
{
	mu_check(begin());
	mu_check(run_menu_mode(body_pull));
	mu_check(seen.begin == Success);
	mu_check(seen.flag[0]);
	mu_check(seen.flag[1]);
	mu_check(seen.flag[2]);
	mu_check(seen.flag[3]);
	mu_check(seen.value[0] == 101);
	mu_check(seen.value[1] == 1);
	mu_check(seen.end == Success);
	mu_check(seen.flag[4]); /* the pull is freed with the session */
}

static void body_begin_end(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.active = smode_active();
	seen.value[0] = global_int(activation, "entered");
	seen.end = smode_end();
}

MU_TEST(missing_companion_mu_is_reported_and_no_session_starts)
{
	char mu[1024];

	mu_check(begin());
	memset(&seen, 0, sizeof(seen));
	fixture_path(mu, sizeof(mu), "nomu.mu");
	remove(mu);
	run_session_script("nomu.poc",
					   "int entered;\n"
					   "void mode_enter(void)\n{\n\tentered = 1;\n}\n"
					   "void mode_menu(int id)\n{\n}\n"
					   "void main(void)\n{\n\tEnterMode(\"nomu\", 0);\n}\n",
					   body_begin_end);
	mu_check(seen.begin < Success);
	mu_check(!seen.active);
	mu_check(seen.value[0] == 0); /* mode_enter never ran */
	mu_check(strstr(smode_last_error(), "nomu.mu") != NULL);
	mu_check(!smode_active());

	/* A .mu without the mode's Pull is refused too. */
	memset(&seen, 0, sizeof(seen));
	write_file(mu, "NameString nomu_text\n{\nhello \"hi\"\n}\n");
	run_session_script("nomu.poc",
					   "int entered;\n"
					   "void mode_enter(void)\n{\n\tentered = 1;\n}\n"
					   "void mode_menu(int id)\n{\n}\n"
					   "void main(void)\n{\n\tEnterMode(\"nomu\", 0);\n}\n",
					   body_begin_end);
	mu_check(seen.begin < Success);
	mu_check(!seen.active);
	mu_check(seen.value[0] == 0);
	mu_check(!smode_active());
}

static void body_flags(PocoActivation* activation)
{
	Menuhdr* pull;
	Pull* check;
	Pull* grey;

	seen.begin = smode_begin(activation);
	pull = smode_pull();
	if (pull == NULL) {
		seen.end = smode_end();
		return;
	}
	check = find_item(pull, 102);
	grey = find_item(pull, 103);
	/* mode_enter set them; nothing is applied until the menu opens. */
	seen.flag[0] = ((char*)check->data)[0] == ' ';
	seen.flag[1] = (grey->flags & PULL_DISABLED) == 0;
	smode_apply_pull_state();
	seen.flag[2] = ((char*)check->data)[0] == '*';
	seen.flag[3] = strcmp((char*)check->data + 1, "Check") == 0;
	seen.flag[4] = (grey->flags & PULL_DISABLED) != 0;
	/* Changed by a later callback, applied the next time. */
	smode_dispatch_menu(201);
	smode_apply_pull_state();
	seen.flag[5] = ((char*)check->data)[0] == ' ';
	seen.flag[6] = (grey->flags & PULL_DISABLED) == 0;
	/* The menu bar's open hook is the one that applies them. */
	seen.flag[7] = pull->domenu != NULL && pull->domenu != menu_dopull;
	/* An id the .mu does not have is ignored. */
	smode_set_checked(999, true);
	smode_apply_pull_state();
	seen.end = smode_end();
}

MU_TEST(modesetchecked_and_modesetdisabled_are_applied_before_the_menu_opens)
{
	mu_check(begin());
	mu_check(run_menu_mode(body_flags));
	mu_check(seen.begin == Success);
	mu_check(seen.flag[0]);
	mu_check(seen.flag[1]);
	mu_check(seen.flag[2]);
	mu_check(seen.flag[3]);
	mu_check(seen.flag[4]);
	mu_check(seen.flag[5]);
	mu_check(seen.flag[6]);
	mu_check(seen.flag[7]);
	mu_check(seen.end == Success);
}

static void body_strings(PocoActivation* activation)
{
	char buf[64];

	seen.begin = smode_begin(activation);
	seen.value[0] = global_int(activation, "text_ok");
	seen.value[1] = global_int(activation, "text_missing");
	seen.value[2] = global_int(activation, "text_short");
	seen.value[3] = smode_string("hello", buf, sizeof(buf));
	strcpy(seen.text[0], buf);
	seen.end = smode_end();
	/* No session, no strings. */
	seen.value[4] = smode_string("hello", buf, sizeof(buf));
}

MU_TEST(modestring_reads_text_from_the_companion_mu)
{
	mu_check(begin());
	mu_check(run_menu_mode(body_strings));
	mu_check(seen.begin == Success);
	mu_check(seen.value[0] == 1);
	mu_check(seen.value[1] == 1);
	mu_check(seen.value[2] == 1);
	mu_check(seen.value[3] == (int)strlen("Hello there"));
	mu_check(strcmp(seen.text[0], "Hello there") == 0);
	mu_check(seen.end == Success);
	mu_check(seen.value[4] < Success);
}

/*----------------------------------------------------------------------------
 * Panel
 *--------------------------------------------------------------------------*/

/* Is b one of the panel's buttons (reached from the menu's button list)? */
static bool in_panel(Button* b)
{
	Button* p;

	for (p = smode_menu.mbs; p != NULL; p = p->next) {
		if (p == b) {
			return true;
		}
	}
	return false;
}

static void body_panel(PocoActivation* activation)
{
	int id;
	Button* b;

	seen.begin = smode_begin(activation);
	for (id = 1; id <= SMODE_PANEL_BUTTONS; ++id) {
		b = smode_panel_button(id);
		seen.flag[id] = b != NULL && in_panel(b);
		if (b != NULL && b->datme != NULL) {
			strncpy(seen.text[id], b->datme, sizeof(seen.text[id]) - 1);
		}
	}
	seen.flag[0] = smode_panel_button_is_toggle(2) && !smode_panel_button_is_toggle(1);
	strncpy(seen.text[0], smode_panel_title(), sizeof(seen.text[0]) - 1);
	strncpy(seen.text[9], smode_panel_status(), sizeof(seen.text[9]) - 1);
	/* Out of range ids have no button. */
	seen.flag[9] = smode_panel_button(0) == NULL && smode_panel_button(9) == NULL;
	seen.end = smode_end();
	/* After the session the panel has no script buttons. */
	seen.flag[10] = smode_panel_button(1) == NULL;
}

MU_TEST(panel_shows_only_buttons_named_in_the_mu)
{
	mu_check(begin());
	mu_check(run_menu_mode(body_panel));
	mu_check(seen.begin == Success);
	mu_check(seen.flag[1]);
	mu_check(seen.flag[2]);
	mu_check(!seen.flag[3]);
	mu_check(seen.flag[4]);
	mu_check(!seen.flag[5]);
	mu_check(!seen.flag[6]);
	mu_check(!seen.flag[7]);
	mu_check(!seen.flag[8]);
	mu_check(strcmp(seen.text[1], "Push") == 0);
	mu_check(strcmp(seen.text[2], "Toggle") == 0); /* the '*' only marks a toggle */
	mu_check(strcmp(seen.text[4], "Four") == 0);
	mu_check(seen.flag[0]);
	mu_check(strcmp(seen.text[0], "Menu Test") == 0);
	mu_check(strcmp(seen.text[9], "Ready") == 0);
	mu_check(seen.flag[9]);
	mu_check(seen.end == Success);
	mu_check(seen.flag[10]);
}

/* The button with keyboard shortcut key in the tree under b (children
 * included), or NULL. */
static Button* find_key(Button* b, int key)
{
	for (; b != NULL; b = b->next) {
		Button* c;

		if (b->key_equiv == key) {
			return b;
		}
		if ((c = find_key(b->children, key)) != NULL) {
			return c;
		}
	}
	return NULL;
}

static bool label_is(const Button* b, const char* text)
{
	return b != NULL && b->datme != NULL && strcmp((const char*)b->datme, text) == 0;
}

static void body_stock_buttons(PocoActivation* activation)
{
	Button* zoom;
	Button* b;

	seen.begin = smode_begin(activation);
	/* the group Zoom heads: Zoom, C, then Palette, and nothing after */
	zoom = find_key((Button*)smode_menu.mbs, 'z');
	seen.flag[0] = label_is(zoom, "Zoom");
	seen.flag[1] = zoom != NULL && label_is(zoom->next, "C");
	b = zoom != NULL && zoom->next != NULL ? zoom->next->next : NULL;
	seen.flag[2] = label_is(b, "Palette") && b->feelme != NULL;
	seen.flag[3] = b != NULL && b->next == NULL; /* no Pan */
	seen.end = smode_end();
}

static void body_bar(PocoActivation* activation)
{
	Menuhdr* mh;
	Pull* p;
	Pull* last = NULL;
	int left = -1, right = 0, charw;

	seen.begin = smode_begin(activation);
	mh = smode_pull();
	seen.flag[0] = mh != NULL;
	if (mh != NULL) {
		for (p = (Pull*)mh->mbs; p != NULL; p = p->next) {
			if (left < 0) {
				left = p->x;
			}
			last = p;
		}
		/* each title's slot is its text and three spaces */
		charw = last != NULL ? last->width / ((int)strlen(last->data) + 3) : 0;
		right = last != NULL ? last->x + (int)strlen(last->data) * charw : 0;
		seen.value[0] = left;
		seen.value[1] = vb.screen->wndo.width - right;
		seen.value[2] = charw;
	}
	seen.end = smode_end();
}

/* The mode's menu bar titles are centred on the screen. */
MU_TEST(menu_bar_titles_are_centred)
{
	mu_check(begin());
	mu_check(run_menu_mode(body_bar));
	mu_check(seen.begin == Success);
	mu_check(seen.flag[0]);
	mu_check(seen.value[0] > 0);
	mu_check(abs(seen.value[0] - seen.value[1]) <= seen.value[2]);
	mu_check(seen.end == Success);
}

/* Zoom, C and Palette in the stock row: no Pan, which moves the picture
 * under views it does not redraw. */
MU_TEST(panel_has_palette_and_no_pan)
{
	mu_check(begin());
	mu_check(run_menu_mode(body_stock_buttons));
	mu_check(seen.begin == Success);
	mu_check(seen.flag[0]);
	mu_check(seen.flag[1]);
	mu_check(seen.flag[2]);
	mu_check(seen.flag[3]);
	mu_check(seen.end == Success);
}

static void body_toggle(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.flag[0] = smode_panel_button_on(2);
	smode_panel_press(2);
	seen.flag[1] = smode_panel_button_on(2);
	seen.value[0] = global_int(activation, "button_id");
	seen.value[1] = global_int(activation, "buttons");
	smode_panel_press(2);
	seen.flag[2] = smode_panel_button_on(2);
	smode_panel_press(2);
	/* A push button does not latch. */
	smode_panel_press(1);
	seen.flag[3] = smode_panel_button_on(1);
	seen.value[2] = global_int(activation, "button_id");
	seen.value[3] = global_int(activation, "buttons");
	/* The script turns the toggle off and disables button 4. */
	smode_dispatch_menu(201);
	seen.flag[4] = smode_panel_button_on(2);
	seen.flag[5] = (smode_panel_button(4)->flags & MB_DISABLED) != 0;
	smode_panel_press(4); /* disabled: no call */
	seen.value[4] = global_int(activation, "buttons");
	/* A hidden button can't be pressed. */
	smode_panel_press(3);
	seen.value[5] = global_int(activation, "buttons");
	seen.end = smode_end();
}

MU_TEST(toggle_button_flips_then_calls_mode_button)
{
	mu_check(begin());
	mu_check(run_menu_mode(body_toggle));
	mu_check(seen.begin == Success);
	mu_check(!seen.flag[0]);
	mu_check(seen.flag[1]);
	mu_check(seen.value[0] == 2);
	mu_check(seen.value[1] == 1);
	mu_check(!seen.flag[2]);
	mu_check(!seen.flag[3]);
	mu_check(seen.value[2] == 1);
	mu_check(seen.value[3] == 4);
	mu_check(!seen.flag[4]);
	mu_check(seen.flag[5]);
	mu_check(seen.value[4] == 4);
	mu_check(seen.value[5] == 4);
	mu_check(seen.end == Success);
}

/*----------------------------------------------------------------------------
 * Keys
 *--------------------------------------------------------------------------*/

/* Run the session's key handler on key. */
static bool press_key(SHORT key)
{
	bool used;

	icb.hitstate |= KEYHIT;
	icb.inkey = key;
	used = smode_keys();
	icb.hitstate &= ~KEYHIT;
	icb.inkey = 0;
	return used;
}

static void body_keys(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.value[0] = undo_fixture_frame();
	/* Claimed by the script: the frame does not change. */
	set_global_int(activation, "claim_left", 1);
	undo_fixture_seek(1);
	seen.flag[0] = press_key(LARROW);
	seen.value[1] = global_int(activation, "last_key");
	seen.value[2] = undo_fixture_frame();
	/* Not claimed: falls through to the frame keys. */
	seen.flag[1] = press_key(RARROW);
	seen.value[3] = global_int(activation, "last_key");
	seen.value[4] = undo_fixture_frame();
	set_global_int(activation, "claim_left", 0);
	seen.flag[2] = press_key(LARROW);
	seen.value[5] = undo_fixture_frame();
	/* A key nobody wants. */
	seen.flag[3] = press_key('#');
	seen.value[6] = global_int(activation, "keys");
	seen.value[7] = global_int(activation, "last_key");
	seen.end = smode_end();
}

MU_TEST(mode_key_sees_keys_before_header_keys_and_arrows_fall_through)
{
	mu_check(begin());
	mu_check(run_menu_mode(body_keys));
	mu_check(seen.begin == Success);
	mu_check(seen.flag[0]);
	mu_check(seen.value[1] == LARROW);
	mu_check(seen.value[2] == 1);
	mu_check(seen.flag[1]);
	mu_check(seen.value[3] == RARROW);
	mu_check(seen.value[4] == 2);
	mu_check(seen.flag[2]);
	mu_check(seen.value[5] == 1);
	mu_check(!seen.flag[3]);
	mu_check(seen.value[6] == 4);
	mu_check(seen.value[7] == '#');
	mu_check(seen.end == Success);
}

static void body_play(PocoActivation* activation)
{
	seen.begin = smode_begin(activation);
	seen.flag[0] = flxtime_data.play_it == NULL; /* the panel's Play button */
	seen.value[0] = undo_fixture_frame();
	seen.flag[1] = press_key(DARROW); /* the header's Play key: eaten */
	seen.value[1] = global_int(activation, "last_key");
	seen.value[2] = undo_fixture_frame();
	seen.end = smode_end();
}

MU_TEST(play_is_disabled_inside_a_session)
{
	void (*oplay)(void*) = NULL;

	mu_check(begin());
	oplay = flxtime_data.play_it;
	mu_check(oplay != NULL);
	mu_check(run_menu_mode(body_play));
	mu_check(seen.begin == Success);
	mu_check(seen.flag[0]);
	mu_check(seen.flag[1]);
	mu_check(seen.value[1] == DARROW); /* the script saw it first */
	mu_check(seen.value[2] == seen.value[0]);
	mu_check(seen.end == Success);
	mu_check(flxtime_data.play_it == oplay);
}

/*----------------------------------------------------------------------------
 * load_soft_pull is load_soft_pull_from(&smu_sm, ...)
 *--------------------------------------------------------------------------*/

static void tween_selit(Menuhdr* mh, SHORT hit)
{
	(void)mh;
	(void)hit;
}

MU_TEST(existing_load_soft_pull_callers_are_unaffected)
{
	Menuhdr a;
	Menuhdr b;
	Pull* item;

	mu_check(begin());
	memset(&a, 0, sizeof(a));
	memset(&b, 0, sizeof(b));
	mu_check(load_soft_pull(&a, 7, "tween", TWEENP_MUID, tween_selit, NULL) == Success);
	mu_check(a.mbs != NULL);
	mu_check(a.domenu == menu_dopull);
	mu_check(a.dodata == (void*)tween_selit);
	mu_check(a.wndoid == TWEENP_MUID);
	mu_check((a.flags & MENU_NORESCALE) != 0);
	item = find_item(&a, 101);
	mu_check(item != NULL && strcmp((char*)item->data, "Undo") == 0);

	mu_check(load_soft_pull_from(&smu_sm, &b, 7, "tween", TWEENP_MUID, tween_selit, NULL) ==
			 Success);
	mu_check(b.width == a.width && b.height == a.height && b.x == a.x && b.y == a.y);
	mu_check(((Pull*)b.mbs)->width == ((Pull*)a.mbs)->width);
	smu_free_pull(&a);
	smu_free_pull(&b);

	/* A missing pull is still an error. */
	mu_check(load_soft_pull(&a, 7, "no_such_pull", TWEENP_MUID, tween_selit, NULL) < Success);
}

MU_TEST_SUITE(smode_menu_suite)
{
	MU_SUITE_CONFIGURE(&test_setup, &test_teardown);
	MU_RUN_TEST(pull_loads_from_companion_mu_and_selection_reaches_mode_menu);
	MU_RUN_TEST(missing_companion_mu_is_reported_and_no_session_starts);
	MU_RUN_TEST(modesetchecked_and_modesetdisabled_are_applied_before_the_menu_opens);
	MU_RUN_TEST(modestring_reads_text_from_the_companion_mu);
	MU_RUN_TEST(panel_shows_only_buttons_named_in_the_mu);
	MU_RUN_TEST(panel_has_palette_and_no_pan);
	MU_RUN_TEST(menu_bar_titles_are_centred);
	MU_RUN_TEST(toggle_button_flips_then_calls_mode_button);
	MU_RUN_TEST(mode_key_sees_keys_before_header_keys_and_arrows_fall_through);
	MU_RUN_TEST(play_is_disabled_inside_a_session);
	MU_RUN_TEST(existing_load_soft_pull_callers_are_unaffected);
}

int main(void)
{
	MU_RUN_SUITE(smode_menu_suite);
	MU_REPORT();
	undo_fixture_shutdown();
	return MU_EXIT_CODE;
}
