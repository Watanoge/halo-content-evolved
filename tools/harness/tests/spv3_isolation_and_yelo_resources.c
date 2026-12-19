#include "harness.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#endif

#define CUSTOM_EDITION_MAP_DIRECTORY "d:\\custom_maps\\"
#define YELO_MAP_DIRECTORY "d:\\yelo_maps\\"
#define CUSTOM_EDITION_INSTALL_MAP_DIRECTORY "h:\\maps\\"
#define SPV3_MAP_DIRECTORY "d:\\spv34_maps\\"
#define MAP_FILE_EXTENSION ".map"
#define YELO_FILE_EXTENSION ".yelo"
#define MAP_PATH_SIZE 256

enum resource_map_type
{
	_resource_map_none = 0,
	_resource_map_bitmaps = 1,
	_resource_map_sounds = 2,
	_resource_map_locale = 3,
	NUMBER_OF_RESOURCE_MAP_TYPES
};

enum launchpad_title
{
	_launchpad_title_none = 0,
	_launchpad_title_xbox = 1,
	_launchpad_title_opence = 2,
	_launchpad_title_spv3 = 3
};

static boolean lp_at_screen = FALSE;
static enum launchpad_title lp_active = _launchpad_title_opence;
static int test_main_menu = 0;
static int test_subengine_spv3 = 0;

static void launchpad_mode_initialize(void) {}
static boolean main_menu_is_active(void) { return test_main_menu ? TRUE : FALSE; }
static boolean cache_subengine_is_spv3(void) { return test_subengine_spv3 ? TRUE : FALSE; }

static int test_ce_install = 0;
static char const *test_existing_files[8];
static int test_existing_count = 0;

static boolean custom_edition_install_present(void) { return test_ce_install ? TRUE : FALSE; }

static boolean file_path_exists(char const *path)
{
	int i;

	if (!path)
		return FALSE;
	for (i = 0; i < test_existing_count; i++)
	{
		if (test_existing_files[i] && !_stricmp(test_existing_files[i], path))
			return TRUE;
	}
	return FALSE;
}

/* (this fork's: no custom campaign is mounted here) */
static boolean custom_campaign_file_path(char const *file_name, char *path)
{
	(void)file_name;
	(void)path;
	return FALSE;
}

static char const *resource_map_type_describe(enum resource_map_type type)
{
	switch (type)
	{
	case _resource_map_bitmaps: return "bitmaps";
	case _resource_map_sounds: return "sounds";
	case _resource_map_locale: return "loc";
	default: return "none";
	}
}

#include "under_test.inc"

int main(int argc, char **argv)
{
	char const *case_name = argc > 1 ? argv[1] : "";
	CHECK(argc == 2, "case required");

	CASE("spv3-theme-menu-isolation")
	{
		/* Even when an SPV3 sub-engine was previously active or during ui.map load,
		   OpenCE/Xbox/Launchpad menus and non-SPV3 maps must NEVER activate the SPV3 theme. */
		lp_at_screen = FALSE;
		lp_active = _launchpad_title_opence;
		test_main_menu = 1;
		test_subengine_spv3 = 1;
		CHECK(launchpad_is_spv3_theme_active() == 0, "main menu stays non-SPV3 when stale SPV3 subengine active");

		lp_at_screen = TRUE;
		lp_active = _launchpad_title_spv3;
		test_main_menu = 1;
		test_subengine_spv3 = 1;
		CHECK(launchpad_is_spv3_theme_active() == 0, "Launchpad screen stays non-SPV3");

		/* During main_load_ui_scenario(), main_menu_is_active() is still FALSE while loading OpenCE ui.map. */
		lp_at_screen = FALSE;
		lp_active = _launchpad_title_opence;
		test_main_menu = 0;
		test_subengine_spv3 = 0;
		CHECK(launchpad_is_spv3_theme_active() == 0, "OpenCE ui.map load does not inherit SPV3 theme");

		lp_at_screen = FALSE;
		lp_active = _launchpad_title_spv3;
		test_main_menu = 1;
		test_subengine_spv3 = 1;
		CHECK(launchpad_is_spv3_theme_active() == 1, "SPV3 full UI keeps SPV3 theme active");

		/* In SPV3 title mode, loading a generic .yelo / CE / Xbox map must NOT activate SPV3 theme. */
		lp_at_screen = FALSE;
		lp_active = _launchpad_title_spv3;
		test_main_menu = 0;
		test_subengine_spv3 = 0;
		CHECK(launchpad_is_spv3_theme_active() == 0, "SPV3 mode on non-SPV3 map does not activate SPV3 theme");

		lp_at_screen = FALSE;
		lp_active = _launchpad_title_spv3;
		test_main_menu = 0;
		test_subengine_spv3 = 1;
		CHECK(launchpad_is_spv3_theme_active() == 1, "in-game SPV3 map activates SPV3 theme");

		lp_at_screen = FALSE;
		lp_active = _launchpad_title_opence;
		test_main_menu = 0;
		test_subengine_spv3 = 0;
		CHECK(launchpad_is_spv3_theme_active() == 0, "in-game non-SPV3 map does not activate SPV3 theme");
	}

	CASE("yelo-resource-isolation")
	{
		char path[MAP_PATH_SIZE];

		test_ce_install = 0;
		test_existing_count = 1;
		test_existing_files[0] = "d:\\spv34_maps\\bitmaps.map";

		memset(path, 0, sizeof(path));
		CHECK(!custom_edition_resource_map_path_for_map_mod(
			"d:\\yelo_maps\\old_lords.yelo", NULL, _resource_map_bitmaps, path),
			"yelo_maps/old_lords.yelo must not fall back to spv34_maps/bitmaps.map");

		memset(path, 0, sizeof(path));
		CHECK(!custom_edition_resource_map_path_for_map_mod(
			"d:\\custom_maps\\bloodgulch.map", NULL, _resource_map_bitmaps, path),
			"custom_maps map must not fall back to spv34_maps/bitmaps.map");

		memset(path, 0, sizeof(path));
		CHECK(!custom_edition_resource_map_file_path(_resource_map_bitmaps, path),
			"global resource lookup must not pick spv34_maps/bitmaps.map");

		memset(path, 0, sizeof(path));
		CHECK(custom_edition_resource_map_path_for_map_mod(
			"d:\\spv34_maps\\spv3a30.yelo", NULL, _resource_map_bitmaps, path),
			"SPV3 map resolves spv34_maps/bitmaps.map");
		CHECK(!_stricmp(path, "d:\\spv34_maps\\bitmaps.map"), "resolved SPV3 bitmaps.map path");

		test_existing_count = 2;
		test_existing_files[1] = "d:\\custom_maps\\bitmaps.map";

		memset(path, 0, sizeof(path));
		CHECK(custom_edition_resource_map_path_for_map_mod(
			"d:\\yelo_maps\\old_lords.yelo", NULL, _resource_map_bitmaps, path),
			"yelo_maps/old_lords.yelo resolves custom_maps/bitmaps.map when present");
		CHECK(!_stricmp(path, "d:\\custom_maps\\bitmaps.map"), "resolved custom_maps bitmaps.map path");

		memset(path, 0, sizeof(path));
		CHECK(custom_edition_resource_map_file_path(_resource_map_bitmaps, path),
			"global resource lookup resolves custom_maps/bitmaps.map");
		CHECK(!_stricmp(path, "d:\\custom_maps\\bitmaps.map"), "global lookup chose custom_maps");

		/* Reject bitmaps.yelo as a resource map and prefer .yelo in SPV3/yelo lookups where supported. */
		test_existing_count = 3;
		test_existing_files[0] = "d:\\yelo_maps\\bitmaps.yelo";
		test_existing_files[1] = "d:\\spv34_maps\\spv3a10.map";
		test_existing_files[2] = "d:\\spv34_maps\\spv3a10.yelo";

		memset(path, 0, sizeof(path));
		CHECK(!custom_edition_resource_map_path_for_map_mod(
			"d:\\yelo_maps\\old_lords.yelo", NULL, _resource_map_bitmaps, path),
			"bitmaps.yelo must never satisfy bitmaps.map resource lookup");

		memset(path, 0, sizeof(path));
		CHECK(maps_folder_has_exact(SPV3_MAP_DIRECTORY, "spv3a10", ".yelo", path) &&
			!_stricmp(path, "d:\\spv34_maps\\spv3a10.yelo"),
			"spv34_maps exact lookup resolves .yelo");
	}

	return 0;
}
