#include "harness.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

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

static int test_full_ui = 0;
static int test_main_menu = 0;
static int test_spv3_map = 0;

static boolean launchpad_spv3_full_ui_active(void) { return test_full_ui ? TRUE : FALSE; }
static boolean main_menu_is_active(void) { return test_main_menu ? TRUE : FALSE; }
static boolean spv3_coop_is_spv3_map(char const *map_name)
{
	(void)map_name;
	return test_spv3_map ? TRUE : FALSE;
}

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
		/* Even when a stale network game points at spv34\..., OpenCE/Xbox/Launchpad
		   menus must NEVER activate the SPV3 theme. */
		test_full_ui = 0;
		test_main_menu = 1;
		test_spv3_map = 1;
		CHECK(launchpad_is_spv3_theme_active() == 0, "main menu stays non-SPV3 when stale SPV3 map present");

		test_full_ui = 1;
		test_main_menu = 1;
		test_spv3_map = 0;
		CHECK(launchpad_is_spv3_theme_active() == 1, "SPV3 full UI keeps SPV3 theme active");

		test_full_ui = 0;
		test_main_menu = 0;
		test_spv3_map = 1;
		CHECK(launchpad_is_spv3_theme_active() == 1, "in-game SPV3 map activates SPV3 theme");

		test_full_ui = 0;
		test_main_menu = 0;
		test_spv3_map = 0;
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
	}

	return 0;
}
