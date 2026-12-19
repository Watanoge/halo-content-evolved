/*
SPV3_MAPS.C

Catalogs installed SPV3 Campaign & Firefight .yelo maps for SPV3-scoped Co-op
menus without modifying Custom Edition map lists or vanilla .map caches.
*/

#include "cseries.h"
#include "text/unicode.h"

#include "custom_edition_cache.h"
#include "spv3_coop.h"
#include "spv3_maps.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xtl.h>

enum
{
	SPV3_MAX_ENTRIES = 64,
};

struct spv3_map_entry
{
	char level_name[128];
	wchar_t display_name[64];
	wchar_t description[192];
	short sort_weight;
	short display_index;
};

struct spv3_map_metadata
{
	char const *stem;
	short weight;
	wchar_t const *title;
	wchar_t const *desc;
};

static const struct spv3_map_metadata spv3_campaign_meta[] =
{
	{ "spv3a05", 5, L"Discovery", L"SPV3 Campaign\r\nPrologue Co-op\r\n\r\n2-128 Players" },
	{ "spv3a10", 10, L"Pillar of Autumn", L"SPV3 Campaign\r\nMission Co-op\r\n\r\n2-128 Players" },
	{ "spv3a30", 20, L"Halo", L"SPV3 Campaign\r\nMission Co-op\r\n\r\n2-128 Players" },
	{ "spv3a50", 30, L"Truth & Recon.", L"SPV3 Campaign\r\nMission Co-op\r\n\r\n2-128 Players" },
	{ "spv3b30", 40, L"Silent Cartographer", L"SPV3 Campaign\r\nMission Co-op\r\n\r\n2-128 Players" },
	{ "spv3b30_evolved", 45, L"SC: Evolved", L"Evolved Mission\r\nSPV3 Co-op\r\n\r\n2-128 Players" },
	{ "spv3b40", 50, L"Assault Control Rm", L"SPV3 Campaign\r\nMission Co-op\r\n\r\n2-128 Players" },
	{ "spv3c10", 60, L"343 Guilty Spark", L"SPV3 Campaign\r\nMission Co-op\r\n\r\n2-128 Players" },
	{ "spv3c20", 70, L"The Library", L"SPV3 Campaign\r\nMission Co-op\r\n\r\n2-128 Players" },
	{ "spv3c40", 80, L"Two Betrayals", L"SPV3 Campaign\r\nMission Co-op\r\n\r\n2-128 Players" },
	{ "spv3d20", 90, L"Keyes", L"SPV3 Campaign\r\nMission Co-op\r\n\r\n2-128 Players" },
	{ "spv3d25", 95, L"None Left Behind", L"SPV3 Bonus\r\nMission Co-op\r\n\r\n2-128 Players" },
	{ "spv3d30", 97, L"The Commander", L"SPV3 Campaign\r\nMission Co-op\r\n\r\n2-128 Players" },
	{ "spv3d30_evolved", 98, L"Commander: Evolved", L"Evolved Mission\r\nSPV3 Co-op\r\n\r\n2-128 Players" },
	{ "spv3d40", 100, L"The Maw", L"SPV3 Finale\r\nWarthog Run\r\n\r\n2-128 Players" },
	{ "spv3_lumoria_a", 110, L"Lumoria: Chapter I", L"Lumoria Co-op\r\nChapter I\r\n\r\n2-128 Players" },
	{ "spv3_lumoria_b", 120, L"Lumoria: Chapter II", L"Lumoria Co-op\r\nChapter II\r\n\r\n2-128 Players" },
	{ "spv3_lumoria_cd", 130, L"Lumoria: Finale", L"Lumoria Co-op\r\nFinale\r\n\r\n2-128 Players" },
};

static const struct spv3_map_metadata spv3_firefight_meta[] =
{
	{ "spv3_engine_spartan", 10, L"Engine (UNSC)", L"Firefight Co-op\r\nUNSC Arsenal\r\n\r\nShared Team Lives" },
	{ "spv3_engine_flood", 20, L"Engine (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
	{ "spv3_engine_covenant", 25, L"Engine (Covenant)", L"Firefight Co-op\r\nCovenant vs Flood\r\n\r\nShared Team Lives" },
	{ "spv3_rockslide_spartan", 30, L"Rockslide (UNSC)", L"Firefight Co-op\r\nUNSC Arena\r\n\r\nShared Team Lives" },
	{ "spv3_rockslide_flood", 40, L"Rockslide (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
	{ "spv3_rockslide_covenant", 45, L"Rockslide (Covenant)", L"Firefight Co-op\r\nCovenant vs Flood\r\n\r\nShared Team Lives" },
	{ "spv3_covieship_spartan", 50, L"Covie Ship (UNSC)", L"Firefight Co-op\r\nUNSC Arsenal\r\n\r\nShared Team Lives" },
	{ "spv3_covieship_flood", 60, L"Covie Ship (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
	{ "spv3_covieship_covenant", 65, L"Covie Ship (Covenant)", L"Firefight Co-op\r\nCovenant vs Flood\r\n\r\nShared Team Lives" },
	{ "spv3_lobby_spartan", 70, L"Lobby (UNSC)", L"Firefight Co-op\r\nUNSC Arsenal\r\n\r\nShared Team Lives" },
	{ "spv3_lobby_flood", 80, L"Lobby (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
	{ "spv3_lobby_covenant", 85, L"Lobby (Covenant)", L"Firefight Co-op\r\nCovenant vs Flood\r\n\r\nShared Team Lives" },
	{ "spv3_swamptower_spartan", 90, L"Swamp Tower (UNSC)", L"Firefight Co-op\r\nUNSC Arsenal\r\n\r\nShared Team Lives" },
	{ "spv3_swamptower_flood", 100, L"Swamp Tower (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
	{ "spv3_swamptower_covenant", 105, L"Swamp Tower (Covenant)", L"Firefight Co-op\r\nCovenant vs Flood\r\n\r\nShared Team Lives" },
	{ "spv3_tower_spartan", 110, L"Tower Valley (UNSC)", L"Firefight Co-op\r\nUNSC Arsenal\r\n\r\nShared Team Lives" },
	{ "spv3_tower_flood", 115, L"Tower Valley (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
	{ "spv3_keyes_spartan", 120, L"Keyes Lift (UNSC)", L"Firefight Co-op\r\nUNSC Arsenal\r\n\r\nShared Team Lives" },
	{ "spv3_keyes_flood", 125, L"Keyes Lift (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
	{ "spv3_beach_spartan", 130, L"Beach (UNSC)", L"Firefight Co-op\r\nUNSC Arsenal\r\n\r\nShared Team Lives" },
	{ "spv3_beach_flood", 135, L"Beach (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
};

static struct
{
	struct spv3_map_entry entries[_spv3_list_count][SPV3_MAX_ENTRIES];
	short counts[_spv3_list_count];
	boolean scanned;
	boolean scanning;
} spv3_maps;

static const struct spv3_map_metadata *find_meta(
	const struct spv3_map_metadata *table,
	size_t count,
	char const *stem)
{
	size_t i;

	for (i = 0; i < count; i++)
	{
		if (!_stricmp(table[i].stem, stem))
			return &table[i];
	}
	return NULL;
}

static short base_for_list(enum spv3_map_list_kind kind)
{
	switch (kind)
	{
	case _spv3_list_campaign: return SPV3_CAMPAIGN_DISPLAY_BASE;
	case _spv3_list_firefight: return SPV3_FIREFIGHT_DISPLAY_BASE;
	default: return 0;
	}
}

static unsigned long spv3_read_le32(byte const *p)
{
	return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
		((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static boolean spv3_ends_with_ci(char const *text, char const *suffix)
{
	size_t tl = strlen(text);
	size_t sl = strlen(suffix);

	return tl >= sl && _stricmp(text + tl - sl, suffix) == 0;
}

static void spv3_format_unknown_firefight_title(char const *stem, wchar_t *out, size_t max_chars)
{
	char const *start = stem;
	char buf[96];
	char const *faction = NULL;
	size_t len;
	size_t i;
	size_t out_len = 0;
	boolean cap = TRUE;

	if (_strnicmp(start, "spv3_", 5) == 0)
		start += 5;
	snprintf(buf, sizeof(buf), "%s", start);
	if (spv3_ends_with_ci(buf, "_spartan"))
	{
		buf[strlen(buf) - 8] = 0;
		faction = " (UNSC)";
	}
	else if (spv3_ends_with_ci(buf, "_flood"))
	{
		buf[strlen(buf) - 6] = 0;
		faction = " (Flood)";
	}
	else if (spv3_ends_with_ci(buf, "_covenant"))
	{
		buf[strlen(buf) - 9] = 0;
		faction = " (Covenant)";
	}
	else if (spv3_ends_with_ci(buf, "_elite"))
	{
		buf[strlen(buf) - 6] = 0;
		faction = " (Covenant)";
	}
	len = strlen(buf);
	for (i = 0; i < len && out_len + 1 < max_chars; i++)
	{
		unsigned char c = (unsigned char)buf[i];
		if (c == '_')
		{
			out[out_len++] = L' ';
			cap = TRUE;
		}
		else
		{
			if (cap && c >= 'a' && c <= 'z')
				c = (unsigned char)(c - ('a' - 'A'));
			out[out_len++] = (wchar_t)c;
			cap = FALSE;
		}
	}
	if (faction)
	{
		for (i = 0; faction[i] && out_len + 1 < max_chars; i++)
			out[out_len++] = (wchar_t)(unsigned char)faction[i];
	}
	out[out_len] = 0;
}

boolean spv3_yelo_scnr_path_is_firefight(char const *scnr_path)
{
	char lower[260];
	size_t i;

	if (!scnr_path || !scnr_path[0])
		return FALSE;
	for (i = 0; scnr_path[i] && i + 1 < sizeof(lower); i++)
	{
		char c = (char)tolower((unsigned char)scnr_path[i]);
		lower[i] = (c == '/') ? '\\' : c;
	}
	lower[i] = 0;
	return strstr(lower, "\\firefight\\") != NULL || _strnicmp(lower, "firefight\\", 10) == 0;
}

static boolean spv3_yelo_probe_is_firefight(char const *stem)
{
	enum { CACHE_TAG_ARRAY_VA = 0x40440000UL };
	char path[260];
	HANDLE file;
	DWORD file_size;
	DWORD bytes_read = 0;
	byte hdr[0x800];
	byte idx_hdr[0x28];
	byte tag_entry[0x20];
	char scnr_name[256];
	unsigned long tag_idx_off, tag_idx_len, tag_arr_va, scnr_datum, tag_count;
	unsigned long scnr_idx, arr_rel, scnr_byte_off, entry_rel, entry_off;
	unsigned long name_va, name_rel, name_off, to_read;
	boolean is_ff = FALSE;

	if (!stem || !stem[0])
		return FALSE;
	snprintf(path, sizeof(path), "%s%s.yelo", SPV3_MAP_DIRECTORY, stem);
	file = CreateFileA(path, GENERIC_READ, 1, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	file_size = GetFileSize(file, NULL);
	if (file_size == INVALID_FILE_SIZE || file_size < 0x828UL ||
		!ReadFile(file, hdr, sizeof(hdr), &bytes_read, NULL) || bytes_read != sizeof(hdr) ||
		memcmp(hdr, "daeh", 4) != 0)
	{
		CloseHandle(file);
		return FALSE;
	}
	tag_idx_off = spv3_read_le32(hdr + 0x10);
	tag_idx_len = spv3_read_le32(hdr + 0x14);
	if (tag_idx_off < 0x800UL || tag_idx_off > 0x7FFFFFFFUL ||
		tag_idx_off > file_size - 0x28UL ||
		tag_idx_len < 0x28UL || tag_idx_len > file_size - tag_idx_off)
	{
		CloseHandle(file);
		return FALSE;
	}
	if (SetFilePointer(file, (LONG)tag_idx_off, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER ||
		!ReadFile(file, idx_hdr, sizeof(idx_hdr), &bytes_read, NULL) || bytes_read != sizeof(idx_hdr))
	{
		CloseHandle(file);
		return FALSE;
	}
	tag_arr_va = spv3_read_le32(idx_hdr + 0x00);
	scnr_datum = spv3_read_le32(idx_hdr + 0x04);
	tag_count = spv3_read_le32(idx_hdr + 0x0C);
	scnr_idx = scnr_datum & 0xFFFFUL;
	if (tag_arr_va < CACHE_TAG_ARRAY_VA || tag_count == 0 || tag_count > 65535UL || scnr_idx >= tag_count)
	{
		CloseHandle(file);
		return FALSE;
	}
	arr_rel = tag_arr_va - CACHE_TAG_ARRAY_VA;
	scnr_byte_off = scnr_idx * 0x20UL;
	if (arr_rel > tag_idx_len - 0x20UL ||
		scnr_byte_off > tag_idx_len - 0x20UL - arr_rel)
	{
		CloseHandle(file);
		return FALSE;
	}
	entry_rel = arr_rel + scnr_byte_off;
	if (entry_rel > 0x7FFFFFFFUL - tag_idx_off)
	{
		CloseHandle(file);
		return FALSE;
	}
	entry_off = tag_idx_off + entry_rel;
	if (SetFilePointer(file, (LONG)entry_off, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER ||
		!ReadFile(file, tag_entry, sizeof(tag_entry), &bytes_read, NULL) || bytes_read != sizeof(tag_entry) ||
		memcmp(tag_entry, "rncs", 4) != 0)
	{
		CloseHandle(file);
		return FALSE;
	}
	name_va = spv3_read_le32(tag_entry + 0x10);
	if (name_va >= CACHE_TAG_ARRAY_VA)
	{
		name_rel = name_va - CACHE_TAG_ARRAY_VA;
		if (name_rel < tag_idx_len && name_rel <= 0x7FFFFFFFUL - tag_idx_off)
		{
			name_off = tag_idx_off + name_rel;
			if (SetFilePointer(file, (LONG)name_off, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER)
			{
				to_read = (tag_idx_len - name_rel) < (sizeof(scnr_name) - 1) ?
					(unsigned long)(tag_idx_len - name_rel) : (unsigned long)(sizeof(scnr_name) - 1);
				if (to_read > 0 && ReadFile(file, scnr_name, to_read, &bytes_read, NULL) && bytes_read > 0)
				{
					scnr_name[bytes_read] = 0;
					is_ff = spv3_yelo_scnr_path_is_firefight(scnr_name);
				}
			}
		}
	}
	CloseHandle(file);
	return is_ff;
}

static void add_entry(
	enum spv3_map_list_kind kind,
	char const *prefix,
	char const *stem,
	struct spv3_map_metadata const *meta)
{
	short idx;
	struct spv3_map_entry *e;
	short base = base_for_list(kind);
	char candidate[128];

	if (spv3_maps.counts[kind] >= SPV3_MAX_ENTRIES)
		return;
	snprintf(candidate, sizeof(candidate), "%s%s", prefix, stem);
	for (idx = 0; idx < spv3_maps.counts[kind]; idx++)
	{
		if (!_stricmp(spv3_maps.entries[kind][idx].level_name, candidate))
			return;
	}
	idx = spv3_maps.counts[kind]++;
	e = &spv3_maps.entries[kind][idx];
	snprintf(e->level_name, sizeof(e->level_name), "%s", candidate);
	if (meta)
	{
		ustrncpy(e->display_name, meta->title, NUMBEROF(e->display_name) - 1);
		ustrncpy(e->description, meta->desc, NUMBEROF(e->description) - 1);
		e->sort_weight = meta->weight;
	}
	else if (kind == _spv3_list_firefight)
	{
		spv3_format_unknown_firefight_title(stem, e->display_name, NUMBEROF(e->display_name));
		ustrncpy(e->description, L"Firefight Co-op\r\nCustom Arena\r\n\r\nShared Team Lives",
			NUMBEROF(e->description) - 1);
		e->sort_weight = 500;
	}
	else
	{
		size_t k;
		for (k = 0; stem[k] && k < NUMBEROF(e->display_name) - 1; k++)
			e->display_name[k] = (wchar_t)(unsigned char)(stem[k] == '_' ? ' ' : stem[k]);
		e->display_name[k] = 0;
		ustrncpy(e->description, L"Custom Scenario Map", NUMBEROF(e->description) - 1);
		e->sort_weight = 999;
	}
	e->display_name[NUMBEROF(e->display_name) - 1] = 0;
	e->description[NUMBEROF(e->description) - 1] = 0;
	e->display_index = (short)(base + idx);
}

static int compare_map_entry(const void *a, const void *b)
{
	const struct spv3_map_entry *ea = (const struct spv3_map_entry *)a;
	const struct spv3_map_entry *eb = (const struct spv3_map_entry *)b;

	if (ea->sort_weight != eb->sort_weight)
		return ea->sort_weight - eb->sort_weight;
	return _stricmp(ea->level_name, eb->level_name);
}

static void spv3_enum_cb(const char *filename, void *context)
{
	size_t len;
	char stem[96];
	char level[128];
	const struct spv3_map_metadata *meta;

	(void)context;
	if (!filename)
		return;
	if (!_stricmp(filename, "ui.yelo") || !_stricmp(filename, "ui.map") ||
		!_stricmp(filename, "bitmaps.map") || !_stricmp(filename, "sounds.map") || !_stricmp(filename, "loc.map"))
	{
		return;
	}
	len = strlen(filename);
	if (len <= 5 || _stricmp(filename + len - 5, ".yelo") != 0 || len - 5 >= sizeof(stem) ||
		(sizeof(SPV3_LEVEL_NAME_PREFIX) - 1) + (len - 5) > CUSTOM_EDITION_MAXIMUM_LEVEL_NAME_LENGTH)
		return;
	memcpy(stem, filename, len - 5);
	stem[len - 5] = 0;
	snprintf(level, sizeof(level), "%s%s", SPV3_LEVEL_NAME_PREFIX, stem);
	if (spv3_yelo_probe_is_firefight(stem) || spv3_coop_is_firefight_map(level))
	{
		meta = find_meta(spv3_firefight_meta, NUMBEROF(spv3_firefight_meta), stem);
		add_entry(_spv3_list_firefight, SPV3_LEVEL_NAME_PREFIX, stem, meta);
	}
	else
	{
		meta = find_meta(spv3_campaign_meta, NUMBEROF(spv3_campaign_meta), stem);
		add_entry(_spv3_list_campaign, SPV3_LEVEL_NAME_PREFIX, stem, meta);
	}
}

void spv3_maps_invalidate(void)
{
	spv3_maps.scanned = FALSE;
}

void spv3_maps_scan(void)
{
	char pattern[128];
	WIN32_FIND_DATAA data;
	HANDLE find;
	short k, i;

	if (spv3_maps.scanning)
		return;
	memset(&spv3_maps, 0, sizeof(spv3_maps));
	spv3_maps.scanning = TRUE;
	snprintf(pattern, sizeof(pattern), "%s*.yelo", SPV3_MAP_DIRECTORY);
	find = FindFirstFileA(pattern, &data);
	if (find != INVALID_HANDLE_VALUE)
	{
		do
		{
			char name[sizeof(data.cFileName) + 1];

			if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				continue;
			memcpy(name, data.cFileName, sizeof(data.cFileName));
			name[sizeof(data.cFileName)] = 0;
			spv3_enum_cb(name, NULL);
		} while (FindNextFileA(find, &data));
		CloseHandle(find);
	}

	for (k = 0; k < _spv3_list_count; k++)
	{
		short base = base_for_list((enum spv3_map_list_kind)k);

		if (spv3_maps.counts[k] > 1)
			qsort(spv3_maps.entries[k], (size_t)spv3_maps.counts[k], sizeof(struct spv3_map_entry), compare_map_entry);
		for (i = 0; i < spv3_maps.counts[k]; i++)
			spv3_maps.entries[k][i].display_index = (short)(base + i);
	}
	spv3_maps.scanning = FALSE;
	spv3_maps.scanned = TRUE;
}

static struct spv3_map_entry *entry_for_display_index(short display_index)
{
	short k;

	if (!spv3_maps.scanned)
		spv3_maps_scan();
	for (k = 0; k < _spv3_list_count; k++)
	{
		short base = base_for_list((enum spv3_map_list_kind)k);
		short idx = (short)(display_index - base);

		if (idx >= 0 && idx < spv3_maps.counts[k])
			return &spv3_maps.entries[k][idx];
	}
	return NULL;
}

short spv3_maps_count(enum spv3_map_list_kind list_kind)
{
	if (!spv3_maps.scanned)
		spv3_maps_scan();
	if (list_kind < 0 || list_kind >= _spv3_list_count)
		return 0;
	return spv3_maps.counts[list_kind];
}

short spv3_maps_display_index(enum spv3_map_list_kind list_kind, short entry)
{
	if (!spv3_maps.scanned)
		spv3_maps_scan();
	if (list_kind < 0 || list_kind >= _spv3_list_count)
		return NONE;
	if (entry < 0 || entry >= spv3_maps.counts[list_kind])
		return NONE;
	return spv3_maps.entries[list_kind][entry].display_index;
}

static wchar_t const * const spv3_difficulty_titles[SPV3_DIFFICULTY_COUNT] =
{
	L"Normal",
	L"Heroic",
	L"Legendary",
	L"Noble",
};

static wchar_t const * const spv3_difficulty_descriptions[SPV3_DIFFICULTY_COUNT] =
{
	L"SPV3 Standard\r\nBalanced Combat\r\n\r\nSingleplayer Rules",
	L"SPV3 Heroic\r\nTactical Challenge\r\n\r\nSingleplayer Rules",
	L"SPV3 Legendary\r\nBrutal Combat\r\n\r\nSingleplayer Rules",
	L"SPV3 Noble\r\nExtreme Overhaul\r\n\r\nSingleplayer Rules",
};

struct spv3_arena_metadata
{
	char const *prefix;
	wchar_t const *title;
	wchar_t const *desc;
};

static const struct spv3_arena_metadata spv3_firefight_arenas[SPV3_FIREFIGHT_ARENA_COUNT] =
{
	{ "spv3_rockslide", L"Rockslide", L"SPV3 Firefight Arena\r\nInstallation 04\r\n\r\nSelect Scenario Variant" },
	{ "spv3_engine", L"Engine Room", L"SPV3 Firefight Arena\r\nPillar of Autumn\r\n\r\nSelect Scenario Variant" },
	{ "spv3_covieship", L"Covie Ship", L"SPV3 Firefight Arena\r\nTruth & Reconciliation\r\n\r\nSelect Scenario Variant" },
	{ "spv3_swamptower", L"Swamp Tower", L"SPV3 Firefight Arena\r\nFlood Quarantine\r\n\r\nSelect Scenario Variant" },
	{ "spv3_lobby", L"Lobby", L"SPV3 Firefight Arena\r\nCommand Spire\r\n\r\nSelect Scenario Variant" },
	{ "spv3_beach", L"Beach", L"SPV3 Firefight Arena\r\nSilent Shoreline\r\n\r\nSelect Scenario Variant" },
	{ "spv3_tower", L"Tower Valley", L"SPV3 Firefight Arena\r\nForerunner Valley\r\n\r\nSelect Scenario Variant" },
	{ "spv3_keyes", L"Keyes Lift", L"SPV3 Firefight Arena\r\nCovenant Crucible\r\n\r\nSelect Scenario Variant" },
	{ "", L"Custom Arenas", L"SPV3 Firefight Arena\r\nInstalled Add-on\r\n\r\nSelect Scenario Variant" },
};

static wchar_t const * const spv3_campaign_group_titles[_spv3_camp_group_count] =
{
	L"PART 1: LANDFALL",
	L"PART 2: OUTBREAK",
	L"LUMORIA",
};

static char const *spv3_level_stem(char const *level_name)
{
	char const *slash;

	if (!level_name)
		return "";
	slash = strrchr(level_name, '\\');
	return slash ? slash + 1 : level_name;
}

enum spv3_campaign_group spv3_maps_campaign_group_for_level(char const *level_name)
{
	char const *stem = spv3_level_stem(level_name);

	if (_strnicmp(stem, "spv3_lumoria", 12) == 0 || strstr(stem, "lumoria") != NULL)
		return _spv3_camp_lumoria;
	if (_strnicmp(stem, "spv3c", 5) == 0 || _strnicmp(stem, "spv3d", 5) == 0)
		return _spv3_camp_outbreak;
	return _spv3_camp_landfall;
}

wchar_t const *spv3_maps_campaign_group_name(enum spv3_campaign_group group)
{
	if (group < 0 || group >= _spv3_camp_group_count)
		return L"";
	return spv3_campaign_group_titles[group];
}

short spv3_maps_campaign_group_count(enum spv3_campaign_group group)
{
	short i;
	short count = 0;

	if (!spv3_maps.scanned)
		spv3_maps_scan();
	if (group < 0 || group >= _spv3_camp_group_count)
		return 0;
	for (i = 0; i < spv3_maps.counts[_spv3_list_campaign]; i++)
	{
		if (spv3_maps_campaign_group_for_level(spv3_maps.entries[_spv3_list_campaign][i].level_name) == group)
			count++;
	}
	return count;
}

short spv3_maps_campaign_group_display_index(enum spv3_campaign_group group, short entry)
{
	short i;
	short match = 0;

	if (!spv3_maps.scanned)
		spv3_maps_scan();
	if (group < 0 || group >= _spv3_camp_group_count || entry < 0)
		return NONE;
	for (i = 0; i < spv3_maps.counts[_spv3_list_campaign]; i++)
	{
		if (spv3_maps_campaign_group_for_level(spv3_maps.entries[_spv3_list_campaign][i].level_name) == group)
		{
			if (match == entry)
				return spv3_maps.entries[_spv3_list_campaign][i].display_index;
			match++;
		}
	}
	return NONE;
}

short spv3_maps_firefight_arena_for_level(char const *level_name)
{
	char const *stem = spv3_level_stem(level_name);
	short i;

	for (i = 0; i < 8; i++)
	{
		size_t plen = strlen(spv3_firefight_arenas[i].prefix);
		if (!_strnicmp(stem, spv3_firefight_arenas[i].prefix, plen) &&
			(stem[plen] == '\0' || stem[plen] == '_'))
			return i;
	}
	return 8;
}

short spv3_maps_firefight_arena_count(void)
{
	short arena;
	short count = 0;

	if (!spv3_maps.scanned)
		spv3_maps_scan();
	for (arena = 0; arena < SPV3_FIREFIGHT_ARENA_COUNT; arena++)
	{
		if (spv3_maps_firefight_arena_variant_count((short)(SPV3_FIREFIGHT_ARENA_DISPLAY_BASE + arena)) > 0)
			count++;
	}
	return count;
}

short spv3_maps_firefight_arena_display_index(short entry)
{
	short arena;
	short match = 0;

	if (!spv3_maps.scanned)
		spv3_maps_scan();
	if (entry < 0)
		return NONE;
	for (arena = 0; arena < SPV3_FIREFIGHT_ARENA_COUNT; arena++)
	{
		short disp = (short)(SPV3_FIREFIGHT_ARENA_DISPLAY_BASE + arena);
		if (spv3_maps_firefight_arena_variant_count(disp) > 0)
		{
			if (match == entry)
				return disp;
			match++;
		}
	}
	return NONE;
}

short spv3_maps_firefight_arena_variant_count(short arena_display_index)
{
	short arena = (short)(arena_display_index - SPV3_FIREFIGHT_ARENA_DISPLAY_BASE);
	short i;
	short count = 0;

	if (!spv3_maps.scanned)
		spv3_maps_scan();
	if (arena < 0 || arena >= SPV3_FIREFIGHT_ARENA_COUNT)
		return 0;
	for (i = 0; i < spv3_maps.counts[_spv3_list_firefight]; i++)
	{
		if (spv3_maps_firefight_arena_for_level(spv3_maps.entries[_spv3_list_firefight][i].level_name) == arena)
			count++;
	}
	return count;
}

short spv3_maps_firefight_arena_variant_display_index(short arena_display_index, short entry)
{
	short arena = (short)(arena_display_index - SPV3_FIREFIGHT_ARENA_DISPLAY_BASE);
	short i;
	short match = 0;

	if (!spv3_maps.scanned)
		spv3_maps_scan();
	if (arena < 0 || arena >= SPV3_FIREFIGHT_ARENA_COUNT || entry < 0)
		return NONE;
	for (i = 0; i < spv3_maps.counts[_spv3_list_firefight]; i++)
	{
		if (spv3_maps_firefight_arena_for_level(spv3_maps.entries[_spv3_list_firefight][i].level_name) == arena)
		{
			if (match == entry)
				return spv3_maps.entries[_spv3_list_firefight][i].display_index;
			match++;
		}
	}
	return NONE;
}

boolean spv3_maps_is_display_index(short display_index)
{
	if (display_index >= SPV3_DIFFICULTY_DISPLAY_BASE &&
		display_index < SPV3_DIFFICULTY_DISPLAY_BASE + SPV3_DIFFICULTY_COUNT)
	{
		return TRUE;
	}
	if (display_index >= SPV3_FIREFIGHT_ARENA_DISPLAY_BASE &&
		display_index < SPV3_FIREFIGHT_ARENA_DISPLAY_BASE + SPV3_FIREFIGHT_ARENA_COUNT)
	{
		return TRUE;
	}
	return entry_for_display_index(display_index) != NULL;
}

short spv3_maps_find_display_index(char const *level_name)
{
	short k, i;

	if (!level_name || !level_name[0])
		return NONE;
	if (!spv3_maps.scanned)
		spv3_maps_scan();
	for (k = 0; k < _spv3_list_count; k++)
	{
		for (i = 0; i < spv3_maps.counts[k]; i++)
		{
			if (!_stricmp(spv3_maps.entries[k][i].level_name, level_name))
				return spv3_maps.entries[k][i].display_index;
		}
	}
	return NONE;
}

char const *spv3_maps_level_name(short display_index)
{
	struct spv3_map_entry *e = entry_for_display_index(display_index);

	return e ? e->level_name : NULL;
}

wchar_t *spv3_maps_name(short display_index)
{
	struct spv3_map_entry *e;

	if (display_index >= SPV3_DIFFICULTY_DISPLAY_BASE &&
		display_index < SPV3_DIFFICULTY_DISPLAY_BASE + SPV3_DIFFICULTY_COUNT)
	{
		return (wchar_t *)spv3_difficulty_titles[display_index - SPV3_DIFFICULTY_DISPLAY_BASE];
	}
	if (display_index >= SPV3_FIREFIGHT_ARENA_DISPLAY_BASE &&
		display_index < SPV3_FIREFIGHT_ARENA_DISPLAY_BASE + SPV3_FIREFIGHT_ARENA_COUNT)
	{
		return (wchar_t *)spv3_firefight_arenas[display_index - SPV3_FIREFIGHT_ARENA_DISPLAY_BASE].title;
	}
	e = entry_for_display_index(display_index);
	return e ? e->display_name : NULL;
}

wchar_t *spv3_maps_description(short display_index)
{
	struct spv3_map_entry *e;

	if (display_index >= SPV3_DIFFICULTY_DISPLAY_BASE &&
		display_index < SPV3_DIFFICULTY_DISPLAY_BASE + SPV3_DIFFICULTY_COUNT)
	{
		return (wchar_t *)spv3_difficulty_descriptions[display_index - SPV3_DIFFICULTY_DISPLAY_BASE];
	}
	if (display_index >= SPV3_FIREFIGHT_ARENA_DISPLAY_BASE &&
		display_index < SPV3_FIREFIGHT_ARENA_DISPLAY_BASE + SPV3_FIREFIGHT_ARENA_COUNT)
	{
		return (wchar_t *)spv3_firefight_arenas[display_index - SPV3_FIREFIGHT_ARENA_DISPLAY_BASE].desc;
	}
	e = entry_for_display_index(display_index);
	return e ? e->description : NULL;
}

boolean spv3_maps_is_campaign_display_index(short display_index)
{
	if (display_index >= SPV3_DIFFICULTY_DISPLAY_BASE &&
		display_index < SPV3_DIFFICULTY_DISPLAY_BASE + SPV3_DIFFICULTY_COUNT)
	{
		return FALSE;
	}
	if (display_index >= SPV3_FIREFIGHT_ARENA_DISPLAY_BASE &&
		display_index < SPV3_FIREFIGHT_ARENA_DISPLAY_BASE + SPV3_FIREFIGHT_ARENA_COUNT)
	{
		return FALSE;
	}
	if (display_index >= SPV3_CAMPAIGN_DISPLAY_BASE &&
		display_index < SPV3_CAMPAIGN_DISPLAY_BASE + SPV3_MAPS_PER_LIST)
		return TRUE;
	if (display_index >= SPV3_FIREFIGHT_DISPLAY_BASE &&
		display_index < SPV3_FIREFIGHT_DISPLAY_BASE + SPV3_MAPS_PER_LIST)
		return TRUE;
	return FALSE;
}

boolean spv3_maps_is_firefight_level(char const *level_name)
{
	short i;

	if (!level_name || !level_name[0] || spv3_maps.scanning)
		return FALSE;
	if (!spv3_maps.scanned)
		spv3_maps_scan();
	for (i = 0; i < spv3_maps.counts[_spv3_list_firefight]; i++)
	{
		if (!_stricmp(spv3_maps.entries[_spv3_list_firefight][i].level_name, level_name))
			return TRUE;
	}
	return FALSE;
}

short spv3_maps_preview_frame(short display_index)
{
	struct spv3_map_entry *e = entry_for_display_index(display_index);
	static char const * const spv3_stems[18] = {
		"spv3a05", "spv3a10", "spv3a30", "spv3a50", "spv3b30", "spv3b30_evolved", "spv3b40",
		"spv3c10", "spv3c20", "spv3c40", "spv3d20", "spv3d25", "spv3d30", "spv3d30_evolved", "spv3d40",
		"spv3_lumoria_a", "spv3_lumoria_b", "spv3_lumoria_cd"
	};

	if (display_index >= SPV3_DIFFICULTY_DISPLAY_BASE &&
		display_index < SPV3_DIFFICULTY_DISPLAY_BASE + SPV3_DIFFICULTY_COUNT)
	{
		return (short)(28 + (display_index - SPV3_DIFFICULTY_DISPLAY_BASE));
	}
	if (display_index >= SPV3_FIREFIGHT_ARENA_DISPLAY_BASE &&
		display_index < SPV3_FIREFIGHT_ARENA_DISPLAY_BASE + SPV3_FIREFIGHT_ARENA_COUNT)
	{
		short arena = (short)(display_index - SPV3_FIREFIGHT_ARENA_DISPLAY_BASE);
		return arena < 8 ? (short)(18 + arena) : (short)27;
	}
	if (display_index >= SPV3_CAMPAIGN_DISPLAY_BASE &&
		display_index < SPV3_FIREFIGHT_DISPLAY_BASE + SPV3_MAPS_PER_LIST)
	{
		if (e)
		{
			char const *stem = spv3_level_stem(e->level_name);
			short i;
			short arena;

			for (i = 0; i < 18; i++)
			{
				if (!_stricmp(stem, spv3_stems[i]))
					return i;
			}
			arena = spv3_maps_firefight_arena_for_level(e->level_name);
			if (arena >= 0 && arena < 8)
				return (short)(18 + arena);
		}
		if (display_index >= SPV3_FIREFIGHT_DISPLAY_BASE)
			return 27;
		return 26;
	}
	return 0;
}
