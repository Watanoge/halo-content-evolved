#include "harness.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#endif

#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#endif

#define NUMBEROF(a) (sizeof(a) / sizeof((a)[0]))
#define SPV3_LEVEL_NAME_PREFIX "spv34\\"
#define _error_silent 0
#define _game_connection_local 0

static void csstrncpy(char *dst, char const *src, size_t n)
{
	if (n == 0)
		return;
	strncpy(dst, src, n);
	dst[n - 1] = 0;
}

static struct
{
	boolean main_menu_scenario_loaded;
	boolean want_to_be_at_main_menu;
	char soloplayer_map_name[256];
	boolean allow_persistent_storage;
	short connection;
	boolean defer_map_change;
} main_globals;

/* main_set_map_name's log of a map set over a quit (main.c) */
static boolean main_port_quit_pending = FALSE;
static unsigned long main_port_frame_number = 0;

static boolean test_spv3_full_ui = TRUE;
static boolean test_map_present = FALSE;
static boolean test_in_editor = FALSE;
static boolean test_in_progress = FALSE;
static int test_deferred_count = 0;
static int test_main_menu_deferred_count = 0;
static wchar_t const *test_last_error_text = NULL;
static short test_last_error_player = -1;

static boolean launchpad_spv3_full_ui_active(void) { return test_spv3_full_ui; }
static boolean custom_edition_spv3_map_present(char const *name) { (void)name; return test_map_present; }
static boolean game_in_editor(void) { return test_in_editor; }
static boolean game_in_progress(void) { return test_in_progress; }

static boolean custom_edition_level_name(char const *name)
{
	return name && _strnicmp(name, SPV3_LEVEL_NAME_PREFIX, strlen(SPV3_LEVEL_NAME_PREFIX)) == 0;
}

static boolean mcc_level_name(char const *name)
{
	return name && _strnicmp(name, "mcc\\", 4) == 0;
}

static void error(short priority, char const *fmt, ...)
{
	(void)priority;
	(void)fmt;
}

static void display_error_text_deferred(wchar_t const *text, short local_player_index)
{
	test_deferred_count++;
	test_last_error_text = text;
	test_last_error_player = local_player_index;
}

static void display_error_text_when_main_menu_loaded(wchar_t const *text)
{
	test_main_menu_deferred_count++;
	test_last_error_text = text;
}

#include "under_test.inc"

static void reset_state(boolean menu_loaded, boolean spv3_ui, boolean present)
{
	memset(&main_globals, 0, sizeof(main_globals));
	main_globals.main_menu_scenario_loaded = menu_loaded;
	main_globals.want_to_be_at_main_menu = TRUE;
	csstrncpy(main_globals.soloplayer_map_name, "spv34\\spv3a10", sizeof(main_globals.soloplayer_map_name));
	main_globals.connection = _game_connection_local;
	test_spv3_full_ui = spv3_ui;
	test_map_present = present;
	test_in_editor = FALSE;
	test_in_progress = FALSE;
	test_deferred_count = 0;
	test_main_menu_deferred_count = 0;
	test_last_error_text = NULL;
	test_last_error_player = -1;
}

int main(int argc, char **argv)
{
	char const *case_name = argc > 1 ? argv[1] : "";
	CHECK(argc == 2, "case required");

	CASE("missing-spv3-map-menu")
	{
		reset_state(TRUE, TRUE, FALSE);
		main_set_map_name("spv3c20_evolved");
		CHECK(main_globals.want_to_be_at_main_menu == TRUE, "must stay on main menu");
		CHECK(strcmp(main_globals.soloplayer_map_name, "spv34\\spv3a10") == 0, "map name must remain unchanged");
		CHECK(main_globals.defer_map_change == FALSE, "defer_map_change must stay FALSE");
		CHECK(test_deferred_count == 1, "expected deferred error dialog");
		CHECK(test_main_menu_deferred_count == 0, "unexpected main-menu-loaded queue");
		CHECK(test_last_error_player == 0, "expected local player 0");
		CHECK(test_last_error_text != NULL && wcsstr(test_last_error_text, L"spv3c20_evolved.yelo") != NULL,
			"expected missing .yelo name in error text");
		return 0;
	}

	CASE("missing-spv3-map-ingame")
	{
		reset_state(FALSE, TRUE, FALSE);
		test_in_progress = TRUE;
		main_set_map_name("spv3c20_evolved");
		CHECK(main_globals.want_to_be_at_main_menu == TRUE, "must stay at menu flag");
		CHECK(strcmp(main_globals.soloplayer_map_name, "spv34\\spv3a10") == 0, "map name must remain unchanged");
		CHECK(main_globals.defer_map_change == FALSE, "defer_map_change must stay FALSE");
		CHECK(test_deferred_count == 0, "unexpected in-menu deferred dialog");
		CHECK(test_main_menu_deferred_count == 1, "expected main-menu-loaded error queue");
		CHECK(test_last_error_text != NULL && wcsstr(test_last_error_text, L"spv3c20_evolved.yelo") != NULL,
			"expected missing .yelo name in queued text");
		return 0;
	}

	CASE("present-spv3-map-routes")
	{
		reset_state(TRUE, TRUE, TRUE);
		main_set_map_name("spv3c20_evolved");
		CHECK(main_globals.want_to_be_at_main_menu == FALSE, "expected menu exit");
		CHECK(strcmp(main_globals.soloplayer_map_name, "spv34\\spv3c20_evolved") == 0,
			"expected spv34\\ prefix routing");
		CHECK(test_deferred_count == 0 && test_main_menu_deferred_count == 0, "expected no error");
		return 0;
	}

	CASE("non-spv3-mode-untouched")
	{
		reset_state(TRUE, FALSE, FALSE);
		main_set_map_name("a10");
		CHECK(main_globals.want_to_be_at_main_menu == FALSE, "expected normal map transition");
		CHECK(strcmp(main_globals.soloplayer_map_name, "a10") == 0, "expected a10 soloplayer_map_name");
		CHECK(test_deferred_count == 0 && test_main_menu_deferred_count == 0, "expected no error");
		return 0;
	}

	CHECK(FALSE, "unknown case");
	return 1;
}
