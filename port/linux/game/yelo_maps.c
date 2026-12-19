/* OpenCE standalone .yelo map discovery (d:\yelo_maps\) for OpenCE mode menus. */

#include "cseries.h"
#include "errors.h"
#include "cache/cache_files.h"
#include "scenario/scenario_definitions.h"
#include "cache_file_formats.h"
#include "custom_edition_cache.h"
#include "yelo_maps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xtl.h>

#define YELO_MAP_REL_MAXIMUM (CUSTOM_EDITION_MAXIMUM_LEVEL_NAME_LENGTH - (sizeof(YELO_LEVEL_NAME_PREFIX) - 1))
#define YELO_MAP_DESCRIPTION_MAXIMUM 191

struct yelo_menu_map
{
	char rel_name[YELO_MAP_REL_MAXIMUM + 1];
	char package[64];
	char level_name[CUSTOM_EDITION_MAXIMUM_LEVEL_NAME_LENGTH + 1];
	wchar_t name[64];
	wchar_t description[YELO_MAP_DESCRIPTION_MAXIMUM + 1];
	boolean campaign;
};

static struct
{
	boolean scanned;
	short count;
	struct yelo_menu_map maps[YELO_MAPS_MAXIMUM];
} yelo_menu_catalog;

typedef char yelo_display_indices_are_separate[
	YELO_MAPS_FIRST_DISPLAY_INDEX + YELO_MAPS_MAXIMUM <= 0x7000 ? 1 : -1];

static void yelo_format_display_name(char const *stem, wchar_t *out_name, size_t max_chars)
{
	size_t i;
	boolean start_word = TRUE;

	for (i = 0; stem[i] && i + 1 < max_chars; i++)
	{
		unsigned char c = (unsigned char)stem[i];

		if (c == '_')
			c = ' ';
		else if (start_word && c >= 'a' && c <= 'z')
			c = (unsigned char)(c - ('a' - 'A'));
		out_name[i] = (c >= 32 && c < 127) ? (wchar_t)c : L'?';
		start_word = (c == ' ');
	}
	out_name[i] = 0;
}

static void yelo_format_description(struct yelo_menu_map *map, unsigned long file_bytes)
{
	char text[YELO_MAP_DESCRIPTION_MAXIMUM + 1];
	double mb = (double)file_bytes / (1024.0 * 1024.0);
	size_t i;

	if (map->package[0])
	{
		snprintf(text, sizeof(text), "OpenSauce .yelo (%s)\r\nFolder: %s  (%.1f MB)",
			map->campaign ? "Campaign Co-op" : "Multiplayer",
			map->package, mb);
	}
	else
	{
		snprintf(text, sizeof(text), "OpenSauce .yelo (%s)\r\nStand-alone .yelo map  (%.1f MB)",
			map->campaign ? "Campaign Co-op" : "Multiplayer", mb);
	}
	for (i = 0; text[i] && i < YELO_MAP_DESCRIPTION_MAXIMUM; i++)
		map->description[i] = (wchar_t)(unsigned char)text[i];
	map->description[i] = 0;
}

static void yelo_map_register(char const *package, char const *stem)
{
	char rel[256];
	char level_name[256];
	struct cache_file_identity identity;
	unsigned long file_bytes = 0;
	struct yelo_menu_map *map;
	short i;

	if (!stem || !stem[0] || yelo_menu_catalog.count >= YELO_MAPS_MAXIMUM)
		return;
	if (!_stricmp(stem, "ui") || !_stricmp(stem, "bitmaps") ||
		!_stricmp(stem, "sounds") || !_stricmp(stem, "loc"))
	{
		return;
	}
	if (package && package[0])
		snprintf(rel, sizeof(rel), "%s\\%s", package, stem);
	else
		snprintf(rel, sizeof(rel), "%s", stem);
	if (strlen(rel) > YELO_MAP_REL_MAXIMUM)
		return;
	snprintf(level_name, sizeof(level_name), "%s%s", YELO_LEVEL_NAME_PREFIX, rel);
	if (strlen(level_name) > CUSTOM_EDITION_MAXIMUM_LEVEL_NAME_LENGTH)
		return;
	for (i = 0; i < yelo_menu_catalog.count; i++)
	{
		if (!csstrcasecmp(yelo_menu_catalog.maps[i].rel_name, rel))
			return;
	}
	if (!custom_edition_cache_identify_info(level_name, &identity, &file_bytes))
		return;
	if (identity.scenario_type != _scenario_type_solo &&
		identity.scenario_type != _scenario_type_multiplayer)
	{
		return;
	}

	map = &yelo_menu_catalog.maps[yelo_menu_catalog.count++];
	memset(map, 0, sizeof(*map));
	snprintf(map->rel_name, sizeof(map->rel_name), "%s", rel);
	if (package && package[0])
		snprintf(map->package, sizeof(map->package), "%s", package);
	snprintf(map->level_name, sizeof(map->level_name), "%s", level_name);
	map->campaign = (identity.scenario_type == _scenario_type_solo);
	yelo_format_display_name(stem, map->name, NUMBEROF(map->name));
	yelo_format_description(map, file_bytes);
}

static void yelo_scan_directory(char const *package)
{
	char pattern[256];
	WIN32_FIND_DATAA data;
	HANDLE find;

	if (package && package[0])
		snprintf(pattern, sizeof(pattern), "%s%s\\*", YELO_MAP_DIRECTORY, package);
	else
		snprintf(pattern, sizeof(pattern), "%s*", YELO_MAP_DIRECTORY);
	find = FindFirstFileA(pattern, &data);
	if (find == INVALID_HANDLE_VALUE)
		return;
	do
	{
		char name[sizeof(data.cFileName) + 1];
		size_t length;

		memcpy(name, data.cFileName, sizeof(data.cFileName));
		name[sizeof(data.cFileName)] = 0;
		if (!strcmp(name, ".") || !strcmp(name, ".."))
			continue;
		if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		{
			if (!package && strlen(name) < sizeof(((struct yelo_menu_map *)0)->package))
				yelo_scan_directory(name);
			continue;
		}
		length = strlen(name);
		if (length > 5 && !_stricmp(name + length - 5, ".yelo"))
		{
			name[length - 5] = 0;
			yelo_map_register(package, name);
		}
	} while (FindNextFileA(find, &data));
	CloseHandle(find);
}

static int yelo_map_order(void const *left, void const *right)
{
	struct yelo_menu_map const *a = (struct yelo_menu_map const *)left;
	struct yelo_menu_map const *b = (struct yelo_menu_map const *)right;

	return csstrcasecmp(a->rel_name, b->rel_name);
}

static void yelo_maps_scan(void)
{
	if (yelo_menu_catalog.scanned)
		return;
	memset(&yelo_menu_catalog.maps, 0, sizeof(yelo_menu_catalog.maps));
	yelo_menu_catalog.scanned = TRUE;
	yelo_menu_catalog.count = 0;
	yelo_scan_directory(NULL);
	if (yelo_menu_catalog.count > 1)
	{
		qsort(yelo_menu_catalog.maps, (size_t)yelo_menu_catalog.count,
			sizeof(yelo_menu_catalog.maps[0]), yelo_map_order);
	}
}

void yelo_maps_rescan(void)
{
	yelo_menu_catalog.scanned = FALSE;
	yelo_maps_scan();
}

boolean yelo_maps_is_display_index(short display_index)
{
	return display_index >= YELO_MAPS_FIRST_DISPLAY_INDEX &&
		display_index < YELO_MAPS_FIRST_DISPLAY_INDEX + YELO_MAPS_MAXIMUM;
}

boolean yelo_level_name(char const *level_name)
{
	size_t plen;

	if (!level_name)
		return FALSE;
	plen = sizeof(YELO_LEVEL_NAME_PREFIX) - 1;
	return strlen(level_name) >= plen &&
		_strnicmp(level_name, YELO_LEVEL_NAME_PREFIX, plen - 1) == 0 &&
		(level_name[plen - 1] == '\\' || level_name[plen - 1] == '/');
}

short yelo_maps_count(void)
{
	yelo_maps_scan();
	return yelo_menu_catalog.count;
}

short yelo_maps_type_count(boolean campaign)
{
	short index, count = 0;

	yelo_maps_scan();
	for (index = 0; index < yelo_menu_catalog.count; index++)
	{
		if (yelo_menu_catalog.maps[index].campaign == campaign)
			count++;
	}
	return count;
}

short yelo_maps_find(char const *level_name)
{
	char normalized[CUSTOM_EDITION_MAXIMUM_LEVEL_NAME_LENGTH + 1];
	size_t i;
	short index;

	yelo_maps_scan();
	if (!level_name)
		return NONE;
	for (i = 0; level_name[i] && i + 1 < sizeof(normalized); i++)
		normalized[i] = (level_name[i] == '/') ? '\\' : level_name[i];
	normalized[i] = '\0';
	for (index = 0; index < yelo_menu_catalog.count; index++)
	{
		if (!csstrcasecmp(yelo_menu_catalog.maps[index].level_name, normalized))
			return index;
	}
	return NONE;
}

boolean yelo_maps_campaign(short index)
{
	yelo_maps_scan();
	return index >= 0 && index < yelo_menu_catalog.count && yelo_menu_catalog.maps[index].campaign;
}

boolean yelo_maps_level_campaign(char const *level_name)
{
	short index = yelo_maps_find(level_name);

	return index != NONE && yelo_menu_catalog.maps[index].campaign;
}

char const *yelo_maps_level_name(short index)
{
	yelo_maps_scan();
	return index >= 0 && index < yelo_menu_catalog.count ? yelo_menu_catalog.maps[index].level_name : NULL;
}

wchar_t const *yelo_maps_name(short index)
{
	yelo_maps_scan();
	return index >= 0 && index < yelo_menu_catalog.count ? yelo_menu_catalog.maps[index].name : NULL;
}

wchar_t const *yelo_maps_description(short index)
{
	yelo_maps_scan();
	return index >= 0 && index < yelo_menu_catalog.count ? yelo_menu_catalog.maps[index].description : NULL;
}

static void yelo_browser_key(struct yelo_map_browser const *browser, short row, char key[64])
{
	short index = browser->entries[row];

	if (index < 0 || index >= yelo_menu_catalog.count)
	{
		key[0] = '\0';
		return;
	}
	if (browser->folders[row])
		snprintf(key, 64, "%s", yelo_menu_catalog.maps[index].package);
	else
		snprintf(key, 64, "%s", yelo_menu_catalog.maps[index].level_name);
}

static boolean yelo_browser_selected(struct yelo_map_browser const *browser, short row, char const *key)
{
	return browser->selected_folder == browser->folders[row] &&
		!csstrcasecmp(browser->selected, key);
}

static void yelo_browser_add_folder(struct yelo_map_browser *browser, short index)
{
	char const *pkg = yelo_menu_catalog.maps[index].package;
	short row;

	for (row = 0; row < browser->count; row++)
	{
		if (browser->folders[row] &&
			!csstrcasecmp(yelo_menu_catalog.maps[browser->entries[row]].package, pkg))
		{
			return;
		}
	}
	if (browser->count >= YELO_MAP_BROWSER_ROWS)
		return;
	browser->entries[browser->count] = index;
	browser->folders[browser->count++] = TRUE;
}

void yelo_map_browser_open(struct yelo_map_browser *browser, boolean campaign)
{
	char key[64];
	short index, pass, row;

	yelo_maps_scan();
	browser->campaign = campaign;
	browser->count = browser->chosen = 0;
	for (pass = 0; pass < 2; pass++)
	{
		for (index = 0; index < yelo_menu_catalog.count; index++)
		{
			char const *pkg;

			if (yelo_menu_catalog.maps[index].campaign != campaign)
				continue;
			pkg = yelo_menu_catalog.maps[index].package;
			if (browser->folder[0])
			{
				if (pass || csstrcasecmp(browser->folder, pkg))
					continue;
			}
			else if (pkg[0])
			{
				if (!pass)
					yelo_browser_add_folder(browser, index);
				continue;
			}
			else if (!pass)
			{
				continue;
			}
			if (browser->count >= YELO_MAP_BROWSER_ROWS)
				continue;
			row = browser->count++;
			browser->entries[row] = index;
			browser->folders[row] = FALSE;
			yelo_browser_key(browser, row, key);
			if (yelo_browser_selected(browser, row, key))
				browser->chosen = row;
		}
		if (!pass && !browser->folder[0])
		{
			for (row = 0; row < browser->count; row++)
			{
				yelo_browser_key(browser, row, key);
				if (yelo_browser_selected(browser, row, key))
					browser->chosen = row;
			}
		}
	}
	if (!browser->count && browser->folder[0])
	{
		browser->folder[0] = 0;
		yelo_map_browser_open(browser, campaign);
		return;
	}
	if (browser->count)
		yelo_map_browser_select(browser, browser->chosen);
	else
		browser->selected[0] = 0;
}

void yelo_map_browser_select(struct yelo_map_browser *browser, short row)
{
	if (row < 0 || row >= browser->count)
		return;
	browser->chosen = row;
	browser->selected_folder = browser->folders[row];
	yelo_browser_key(browser, row, browser->selected);
}

boolean yelo_map_browser_enter(struct yelo_map_browser *browser, short row)
{
	short index;

	if (row < 0 || row >= browser->count || !browser->folders[row])
		return FALSE;
	index = browser->entries[row];
	if (index < 0 || index >= yelo_menu_catalog.count)
		return FALSE;
	snprintf(browser->folder, sizeof(browser->folder), "%s",
		yelo_menu_catalog.maps[index].package);
	browser->selected[0] = 0;
	yelo_map_browser_open(browser, browser->campaign);
	return TRUE;
}

boolean yelo_map_browser_back(struct yelo_map_browser *browser)
{
	if (!browser->folder[0])
		return FALSE;
	snprintf(browser->selected, sizeof(browser->selected), "%s", browser->folder);
	browser->selected_folder = TRUE;
	browser->folder[0] = 0;
	yelo_map_browser_open(browser, browser->campaign);
	return TRUE;
}

short yelo_map_browser_index(struct yelo_map_browser const *browser, short row)
{
	return row >= 0 && row < browser->count && !browser->folders[row] ? browser->entries[row] : NONE;
}

void yelo_map_browser_text(struct yelo_map_browser const *browser, short row, wchar_t text[64])
{
	short index;
	short used = 0;
	size_t i;

	text[0] = 0;
	if (row < 0 || row >= browser->count)
		return;
	index = browser->entries[row];
	if (index < 0 || index >= yelo_menu_catalog.count)
		return;
	if (browser->folders[row])
	{
		char const *pkg = yelo_menu_catalog.maps[index].package;

		text[used++] = L'[';
		for (i = 0; pkg[i] && used < 62; i++)
		{
			unsigned char c = (unsigned char)pkg[i];
			text[used++] = (c >= 32 && c < 127) ? (wchar_t)c : L'?';
		}
		text[used++] = L']';
		text[used] = 0;
	}
	else
	{
		wchar_t const *name = yelo_menu_catalog.maps[index].name;

		while (used < 63 && name[used])
		{
			text[used] = name[used];
			used++;
		}
		text[used] = 0;
	}
}
