/*
PACKED_MAPS.C

The game's side of the maps packed with zstd on the storage, which the host
packs on a thread of its own and reads unpacked (port/android/host/
host_packed_maps.c, packed_map.h): the Gameplay setting game.pack_maps, and
the maps folders as the host names them, told to it at the start and when
the setting changes (packed_maps_update, each frame); and each map the game
loads (packed_maps_map_loaded, from scenario_tags_load), with a Custom
Edition map's resource maps, which the host packs then if the setting says
so. Only the guests, whose host has the thread: elsewhere this does nothing.
*/

#include "cseries.h"
#include "cache/cache_files.h"
#include "tag_files/tag_files.h"
#include "custom_edition_cache.h"
#include "cache_file_formats.h"
#include "mcc_cache.h"
#include "halo_packed_maps.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---------- prototypes */

const char *config_string(const char *name);
unsigned long config_changes(void);
void platform_translate_path(const char *xbox_path, char *host_path, unsigned long host_path_size);

#if defined(HALO_ANDROID) || defined(HALO_PS5)
int host_packed_maps_configure(unsigned int mode, unsigned int maps_folder, unsigned int custom_maps_folder);
int host_packed_maps_loaded(unsigned int path);

/* ---------- globals */

static struct
{
	boolean told;
	unsigned long changes;
	int mode;
} packed_maps;

/* ---------- private */

/* game.pack_maps as the host takes it: 0 off, 1 the maps loaded, 2 all */
static int packed_maps_mode(void)
{
	char const *mode = config_string("game.pack_maps");

	if (mode && !strcmp(mode, "all"))
		return 2;
	if (mode && !strcmp(mode, "loaded"))
		return 1;
	return 0;
}

/* a map file the game read (its Xbox path), for the host to pack */
static void packed_maps_tell_loaded(char const *xbox_path)
{
	char host_path[512];

	platform_translate_path(xbox_path, host_path, sizeof(host_path));
	host_packed_maps_loaded((unsigned int)(uintptr_t)host_path);
}

/* ---------- public */

void packed_maps_update(void)
{
	char maps[512], custom_maps[512];
	unsigned long changes = config_changes();
	int mode;

	if (packed_maps.told && changes == packed_maps.changes)
		return;
	packed_maps.changes = changes;
	mode = packed_maps_mode();
	if (packed_maps.told && mode == packed_maps.mode)
		return;
	packed_maps.told = TRUE;
	packed_maps.mode = mode;
	platform_translate_path(cache_files_map_directory(), maps, sizeof(maps));
	platform_translate_path(CUSTOM_EDITION_MAP_DIRECTORY, custom_maps, sizeof(custom_maps));
	host_packed_maps_configure((unsigned int)mode, (unsigned int)(uintptr_t)maps,
		(unsigned int)(uintptr_t)custom_maps);
}

void packed_maps_map_loaded(char const *scenario_name)
{
	char path[256];

	if (!packed_maps.mode || !scenario_name || !scenario_name[0] || mcc_level_name(scenario_name))
		return;
	if (custom_edition_level_name(scenario_name))
	{
		unsigned long needed = custom_edition_map_resource_maps_needed(scenario_name);
		short type;

		if (custom_edition_map_file_path(scenario_name, path))
			packed_maps_tell_loaded(path);
		for (type = _resource_map_bitmaps; type < NUMBER_OF_RESOURCE_MAP_TYPES; type++)
		{
			if ((needed & (1UL << type)) && custom_edition_resource_map_file_path(type, path))
				packed_maps_tell_loaded(path);
		}
		return;
	}
	snprintf(path, sizeof(path), "%s%s.map", cache_files_map_directory(), tag_name_strip_path(scenario_name));
	packed_maps_tell_loaded(path);
}
#else
void packed_maps_update(void)
{
}

void packed_maps_map_loaded(char const *scenario_name)
{
	(void)scenario_name;
}
#endif
