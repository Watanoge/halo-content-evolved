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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void platform_translate_data_path(const char *xbox_path, char *host_path, unsigned long host_path_size);
extern int platform_enum_host_files(const char *host_dir, void (*callback)(const char *name, void *context), void *context);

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
	{ "spv3_engine_covenant", 25, L"Engine (Covenant)", L"Firefight Co-op\r\nPlayable Elite\r\n\r\nShared Team Lives" },
	{ "spv3_rockslide_spartan", 30, L"Rockslide (UNSC)", L"Firefight Co-op\r\nUNSC Arena\r\n\r\nShared Team Lives" },
	{ "spv3_rockslide_flood", 40, L"Rockslide (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
	{ "spv3_covieship_spartan", 50, L"Covie Ship (UNSC)", L"Firefight Co-op\r\nUNSC Arsenal\r\n\r\nShared Team Lives" },
	{ "spv3_covieship_flood", 60, L"Covie Ship (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
	{ "spv3_lobby_spartan", 70, L"Lobby (UNSC)", L"Firefight Co-op\r\nUNSC Arsenal\r\n\r\nShared Team Lives" },
	{ "spv3_lobby_flood", 80, L"Lobby (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
	{ "spv3_swamptower_spartan", 90, L"Swamp Tower (UNSC)", L"Firefight Co-op\r\nUNSC Arsenal\r\n\r\nShared Team Lives" },
	{ "spv3_swamptower_flood", 100, L"Swamp Tower (Flood)", L"Firefight Co-op\r\nFlood Survival\r\n\r\nShared Team Lives" },
};

static struct
{
	struct spv3_map_entry entries[_spv3_list_count][SPV3_MAX_ENTRIES];
	short counts[_spv3_list_count];
	boolean scanned;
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

static void add_entry(
	enum spv3_map_list_kind kind,
	char const *prefix,
	char const *stem,
	struct spv3_map_metadata const *meta)
{
	short idx;
	struct spv3_map_entry *e;
	short base = base_for_list(kind);

	if (spv3_maps.counts[kind] >= SPV3_MAX_ENTRIES)
		return;
	idx = spv3_maps.counts[kind]++;
	e = &spv3_maps.entries[kind][idx];
	snprintf(e->level_name, sizeof(e->level_name), "%s%s", prefix, stem);
	if (meta)
	{
		ustrncpy(e->display_name, meta->title, NUMBEROF(e->display_name) - 1);
		ustrncpy(e->description, meta->desc, NUMBEROF(e->description) - 1);
		e->sort_weight = meta->weight;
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
	if (len <= 5 || _stricmp(filename + len - 5, ".yelo") != 0 || len - 5 >= sizeof(stem))
		return;
	memcpy(stem, filename, len - 5);
	stem[len - 5] = 0;
	snprintf(level, sizeof(level), "%s%s", SPV3_LEVEL_NAME_PREFIX, stem);
	if (spv3_coop_is_firefight_map(level))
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

void spv3_maps_scan(void)
{
	char host_dir[512];
	short k, i;

	memset(&spv3_maps, 0, sizeof(spv3_maps));
	platform_translate_data_path("d:\\spv34_maps", host_dir, sizeof(host_dir));
	if (host_dir[0])
		platform_enum_host_files(host_dir, spv3_enum_cb, NULL);

	for (k = 0; k < _spv3_list_count; k++)
	{
		short base = base_for_list((enum spv3_map_list_kind)k);

		if (spv3_maps.counts[k] > 1)
			qsort(spv3_maps.entries[k], (size_t)spv3_maps.counts[k], sizeof(struct spv3_map_entry), compare_map_entry);
		for (i = 0; i < spv3_maps.counts[k]; i++)
			spv3_maps.entries[k][i].display_index = (short)(base + i);
	}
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

/* ---- Firefight's variants and gamemodes (the co-op Map screen's steps
between a Firefight map and its difficulty): each row's number for the
maps' set_modes script, which reads rasterizer_effects_level for the
variant (Blitz ends after one round, Endure plays the most; Pro adds random
skulls, Fiesta rolls them) and local_player_update_rate for the gamemode
(2, Generator Defense, is not offered: SPV3's own menu has no row for it) */

static struct
{
	short value;
	wchar_t const *title;
	wchar_t const *desc;
} const spv3_ff_variants[SPV3_FF_VARIANT_COUNT] =
{
	{ 4, L"Standard", L"Firefight Variant\r\nFull Game\r\n\r\nA Skull Each Round" },
	{ 5, L"Standard Pro", L"Firefight Variant\r\nFull Game\r\n\r\nRandom Skulls" },
	{ 6, L"Standard Fiesta", L"Firefight Variant\r\nFull Game\r\n\r\nFiesta Skulls" },
	{ 1, L"Blitz", L"Firefight Variant\r\nOne Round\r\n\r\nA Skull Each Wave" },
	{ 2, L"Blitz Pro", L"Firefight Variant\r\nOne Round\r\n\r\nRandom Skulls" },
	{ 3, L"Blitz Fiesta", L"Firefight Variant\r\nOne Round\r\n\r\nFiesta Skulls" },
	{ 7, L"Tyrant", L"Firefight Variant\r\nFull Game\r\n\r\nTwo Skulls Each Round" },
	{ 8, L"Tyrant Pro", L"Firefight Variant\r\nFull Game\r\n\r\nRandom Skull Pairs" },
	{ 9, L"Tyrant Fiesta", L"Firefight Variant\r\nFull Game\r\n\r\nDouble Fiesta Skulls" },
	{ 10, L"Endure", L"Firefight Variant\r\nLong Game\r\n\r\nA Skull Each Round" },
	{ 11, L"Endure Pro", L"Firefight Variant\r\nLong Game\r\n\r\nRandom Skulls" },
	{ 12, L"Endure Fiesta", L"Firefight Variant\r\nLong Game\r\n\r\nFiesta Skulls" },
};

static struct
{
	long value;
	wchar_t const *title;
	wchar_t const *desc;
} const spv3_ff_gamemodes[SPV3_FF_GAMEMODE_COUNT] =
{
	{ 1, L"Survival", L"Firefight Gamemode\r\nClassic Waves\r\n\r\nOutlast Every Round" },
	{ 3, L"Squad Survival", L"Firefight Gamemode\r\nA Marine Squad\r\n\r\nKeep the Squad Alive" },
	{ 4, L"Juggernaut", L"Firefight Gamemode\r\nHeroes and Allies\r\n\r\nEverything Unlocked" },
};

/* (the Firefight map chosen: the variant and gamemode rows show its picture) */
static short spv3_ff_options_map = NONE;

static boolean spv3_ff_variant_index(short display_index)
{
	return display_index >= SPV3_FF_VARIANT_DISPLAY_BASE &&
		display_index < SPV3_FF_VARIANT_DISPLAY_BASE + SPV3_FF_VARIANT_COUNT;
}

static boolean spv3_ff_gamemode_index(short display_index)
{
	return display_index >= SPV3_FF_GAMEMODE_DISPLAY_BASE &&
		display_index < SPV3_FF_GAMEMODE_DISPLAY_BASE + SPV3_FF_GAMEMODE_COUNT;
}

short spv3_ff_variant_value(short row)
{
	return spv3_ff_variants[PIN(row, 0, SPV3_FF_VARIANT_COUNT - 1)].value;
}

short spv3_ff_variant_row(short value)
{
	short row;

	for (row = 0; row < SPV3_FF_VARIANT_COUNT; row++)
	{
		if (spv3_ff_variants[row].value == value)
			return row;
	}
	return 0;
}

long spv3_ff_gamemode_value(short row)
{
	return spv3_ff_gamemodes[PIN(row, 0, SPV3_FF_GAMEMODE_COUNT - 1)].value;
}

short spv3_ff_gamemode_row(long value)
{
	short row;

	for (row = 0; row < SPV3_FF_GAMEMODE_COUNT; row++)
	{
		if (spv3_ff_gamemodes[row].value == value)
			return row;
	}
	return 0;
}

void spv3_ff_options_map_set(short display_index)
{
	spv3_ff_options_map = display_index;
}

boolean spv3_maps_is_display_index(short display_index)
{
	if (display_index >= SPV3_DIFFICULTY_DISPLAY_BASE &&
		display_index < SPV3_DIFFICULTY_DISPLAY_BASE + SPV3_DIFFICULTY_COUNT)
	{
		return TRUE;
	}
	if (spv3_ff_variant_index(display_index) || spv3_ff_gamemode_index(display_index))
		return TRUE;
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
	if (spv3_ff_variant_index(display_index))
		return (wchar_t *)spv3_ff_variants[display_index - SPV3_FF_VARIANT_DISPLAY_BASE].title;
	if (spv3_ff_gamemode_index(display_index))
		return (wchar_t *)spv3_ff_gamemodes[display_index - SPV3_FF_GAMEMODE_DISPLAY_BASE].title;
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
	if (spv3_ff_variant_index(display_index))
		return (wchar_t *)spv3_ff_variants[display_index - SPV3_FF_VARIANT_DISPLAY_BASE].desc;
	if (spv3_ff_gamemode_index(display_index))
		return (wchar_t *)spv3_ff_gamemodes[display_index - SPV3_FF_GAMEMODE_DISPLAY_BASE].desc;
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
	if (spv3_ff_variant_index(display_index) || spv3_ff_gamemode_index(display_index))
		return FALSE;
	if (display_index >= SPV3_CAMPAIGN_DISPLAY_BASE &&
		display_index < SPV3_CAMPAIGN_DISPLAY_BASE + SPV3_MAPS_PER_LIST)
		return TRUE;
	if (display_index >= SPV3_FIREFIGHT_DISPLAY_BASE &&
		display_index < SPV3_FIREFIGHT_DISPLAY_BASE + SPV3_MAPS_PER_LIST)
		return TRUE;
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
		return (short)(25 + (display_index - SPV3_DIFFICULTY_DISPLAY_BASE));
	}
	/* (a variant or gamemode: the Firefight map's own picture) */
	if (spv3_ff_variant_index(display_index) || spv3_ff_gamemode_index(display_index))
	{
		if (spv3_ff_options_map != NONE && !spv3_ff_variant_index(spv3_ff_options_map) &&
			!spv3_ff_gamemode_index(spv3_ff_options_map))
		{
			return spv3_maps_preview_frame(spv3_ff_options_map);
		}
		return 21;
	}
	if (display_index >= SPV3_CAMPAIGN_DISPLAY_BASE &&
		display_index < SPV3_FIREFIGHT_DISPLAY_BASE + SPV3_MAPS_PER_LIST)
	{
		if (e)
		{
			char const *stem = strrchr(e->level_name, '\\');
			short i;

			stem = stem ? stem + 1 : e->level_name;
			for (i = 0; i < 18; i++)
			{
				if (!_stricmp(stem, spv3_stems[i]))
					return i;
			}
			if (!_strnicmp(stem, "spv3_rockslide", 14))
				return 18;
			if (!_strnicmp(stem, "spv3_engine", 11))
				return 19;
			if (!_strnicmp(stem, "spv3_covieship", 14))
				return 20;
			if (!_strnicmp(stem, "spv3_swamptower", 15))
				return 21;
			if (!_strnicmp(stem, "spv3_lobby", 10))
				return 22;
		}
		if (display_index >= SPV3_FIREFIGHT_DISPLAY_BASE)
			return 24;
		return 23;
	}
	return 0;
}
