#include "harness.h"

#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#endif

#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum
{
	SPV3_DIFFICULTY_DISPLAY_BASE      = 0x6700,
	SPV3_DIFFICULTY_COUNT             = 4,
	SPV3_CAMPAIGN_DISPLAY_BASE        = 0x6800,
	SPV3_FIREFIGHT_ARENA_DISPLAY_BASE = 0x6900,
	SPV3_FIREFIGHT_ARENA_COUNT        = 9,
	SPV3_FIREFIGHT_DISPLAY_BASE       = 0x6A00,
	SPV3_MAPS_PER_LIST                = 256,
};

enum spv3_campaign_group
{
	_spv3_camp_landfall = 0,
	_spv3_camp_outbreak = 1,
	_spv3_camp_lumoria = 2,
	_spv3_camp_group_count = 3
};

enum
{
	_object_type_biped = 0,
	_object_type_vehicle = 1,
	_object_type_weapon = 2,
	_object_type_equipment = 3,
	_object_type_scenery = 6,
	_object_type_control = 8,
};

static boolean game_team_is_enemy(short a, short b)
{
	return a != b;
}

long opensauce_speed_hack_log_level = 0;
long opensauce_vehicle_incremental_rate = 0;
long opensauce_last_skulls_mask = 0;
static boolean opensauce_persistence_ready = TRUE;
static boolean test_is_spv3 = TRUE;
static long test_config_skulls = 0;
static char test_written_config[64];

static boolean cache_subengine_is_spv3(void) { return test_is_spv3; }
static long config_integer(char const *name) { (void)name; return test_config_skulls; }
static int config_write(char const *name, char const *value)
{
	(void)name;
	snprintf(test_written_config, sizeof(test_written_config), "%s", value ? value : "");
	test_config_skulls = strtol(test_written_config, NULL, 10);
	return 1;
}

struct spv3_arena_metadata
{
	char const *prefix;
	wchar_t const *title;
	wchar_t const *desc;
};

static const struct spv3_arena_metadata spv3_firefight_arenas[SPV3_FIREFIGHT_ARENA_COUNT] =
{
	{ "spv3_rockslide", L"Rockslide", L"" },
	{ "spv3_engine", L"Engine Room", L"" },
	{ "spv3_covieship", L"Covie Ship", L"" },
	{ "spv3_swamptower", L"Swamp Tower", L"" },
	{ "spv3_lobby", L"Lobby", L"" },
	{ "spv3_beach", L"Beach", L"" },
	{ "spv3_tower", L"Tower Valley", L"" },
	{ "spv3_keyes", L"Keyes Lift", L"" },
	{ "", L"Custom Arenas", L"" },
};

struct spv3_map_entry
{
	char level_name[128];
};

static struct spv3_map_entry test_entries[4];

static struct spv3_map_entry *entry_for_display_index(short display_index)
{
	if (display_index >= SPV3_FIREFIGHT_DISPLAY_BASE &&
		display_index < SPV3_FIREFIGHT_DISPLAY_BASE + 4)
	{
		return &test_entries[display_index - SPV3_FIREFIGHT_DISPLAY_BASE];
	}
	return NULL;
}

#include "under_test.inc"

int main(int argc, char **argv)
{
	char const *case_name = argc == 2 ? argv[1] : "";

	CASE("skulls-decimal-roundtrip")
	{
		static long const expected_spd[9] = {
			1L, 10L, 100L, 1000L, 10000L, 100000L, 1000000L, 10000000L, 100000000L
		};
		static long const expected_veh[6] = {
			1000L, 10000L, 100000L, 1000000L, 10000000L, 100000000L
		};
		int b;

		for (b = 0; b < 9; b++)
		{
			long mask = 1L << b;
			opensauce_spv3_skulls_unpack(mask);
			CHECK(opensauce_speed_hack_log_level == expected_spd[b] &&
				opensauce_vehicle_incremental_rate == 0L,
				"bit %d unpacked to spd=%ld veh=%ld", b,
				opensauce_speed_hack_log_level, opensauce_vehicle_incremental_rate);
			CHECK(opensauce_spv3_skulls_pack() == mask,
				"bit %d pack mismatch %ld", b, opensauce_spv3_skulls_pack());
		}
		for (b = 0; b < 6; b++)
		{
			long mask = 1L << (9 + b);
			opensauce_spv3_skulls_unpack(mask);
			CHECK(opensauce_speed_hack_log_level == 0L &&
				opensauce_vehicle_incremental_rate == expected_veh[b],
				"bit %d unpacked to spd=%ld veh=%ld", 9 + b,
				opensauce_speed_hack_log_level, opensauce_vehicle_incremental_rate);
			CHECK(opensauce_spv3_skulls_pack() == mask,
				"bit %d pack mismatch %ld", 9 + b, opensauce_spv3_skulls_pack());
		}

		opensauce_spv3_set_skulls_mask(0x7FFFL);
		CHECK(opensauce_speed_hack_log_level == 111111111L,
			"all-skulls spd=%ld", opensauce_speed_hack_log_level);
		CHECK(opensauce_vehicle_incremental_rate == 111111000L,
			"all-skulls veh=%ld", opensauce_vehicle_incremental_rate);
		CHECK(opensauce_spv3_get_skulls_mask() == 0x7FFFL,
			"get_skulls_mask=%ld", opensauce_spv3_get_skulls_mask());

		opensauce_spv3_set_skulls_mask(0L);
		CHECK(opensauce_speed_hack_log_level == 0L && opensauce_vehicle_incremental_rate == 0L,
			"zero clear failed");
	}
	else CASE("map-groups-and-arenas")
	{
		short a, d;

		CHECK(spv3_maps_campaign_group_for_level("spv3_34\\spv3a10") == _spv3_camp_landfall, "a10 group");
		CHECK(spv3_maps_campaign_group_for_level("spv3_34\\spv3b40") == _spv3_camp_landfall, "b40 group");
		CHECK(spv3_maps_campaign_group_for_level("spv3_34\\spv3c10") == _spv3_camp_outbreak, "c10 group");
		CHECK(spv3_maps_campaign_group_for_level("spv3_34\\spv3d40") == _spv3_camp_outbreak, "d40 group");
		CHECK(spv3_maps_campaign_group_for_level("spv3_34\\spv3_lumoria_a") == _spv3_camp_lumoria, "lumoria group");

		CHECK(spv3_maps_firefight_arena_for_level("spv3_34\\spv3_rockslide_spartan") == 0, "rockslide");
		CHECK(spv3_maps_firefight_arena_for_level("spv3_34\\spv3_engine_flood") == 1, "engine");
		CHECK(spv3_maps_firefight_arena_for_level("spv3_34\\spv3_covieship_covenant") == 2, "covieship");
		CHECK(spv3_maps_firefight_arena_for_level("spv3_34\\spv3_swamptower_spartan") == 3, "swamptower");
		CHECK(spv3_maps_firefight_arena_for_level("spv3_34\\spv3_lobby_flood") == 4, "lobby");
		CHECK(spv3_maps_firefight_arena_for_level("spv3_34\\spv3_beach_spartan") == 5, "beach");
		CHECK(spv3_maps_firefight_arena_for_level("spv3_34\\spv3_tower_flood") == 6, "tower");
		CHECK(spv3_maps_firefight_arena_for_level("spv3_34\\spv3_keyes_spartan") == 7, "keyes");
		CHECK(spv3_maps_firefight_arena_for_level("spv3_34\\spv3_custom_arena") == 8, "unknown arena");

		for (a = 0; a < 8; a++)
		{
			CHECK(spv3_maps_preview_frame((short)(SPV3_FIREFIGHT_ARENA_DISPLAY_BASE + a)) == 18 + a,
				"arena %d preview mismatch", a);
		}
		CHECK(spv3_maps_preview_frame((short)(SPV3_FIREFIGHT_ARENA_DISPLAY_BASE + 8)) == 27, "custom preview");
		for (d = 0; d < 4; d++)
		{
			CHECK(spv3_maps_preview_frame((short)(SPV3_DIFFICULTY_DISPLAY_BASE + d)) == 28 + d,
				"diff %d preview mismatch", d);
		}

		snprintf(test_entries[0].level_name, sizeof(test_entries[0].level_name), "spv3_34\\spv3_beach_spartan");
		snprintf(test_entries[1].level_name, sizeof(test_entries[1].level_name), "spv3_34\\spv3_tower_flood");
		snprintf(test_entries[2].level_name, sizeof(test_entries[2].level_name), "spv3_34\\spv3_keyes_spartan");
		CHECK(spv3_maps_preview_frame((short)(SPV3_FIREFIGHT_DISPLAY_BASE + 0)) == 23, "beach variant frame");
		CHECK(spv3_maps_preview_frame((short)(SPV3_FIREFIGHT_DISPLAY_BASE + 1)) == 24, "tower variant frame");
		CHECK(spv3_maps_preview_frame((short)(SPV3_FIREFIGHT_DISPLAY_BASE + 2)) == 25, "keyes variant frame");
	}
	else CASE("visr-classification")
	{
		CHECK(spv3_visr_classify_raw(_object_type_biped, 0, FALSE, TRUE, FALSE, 0, -1, 0) == 0, "local unit -> 0");
		CHECK(spv3_visr_classify_raw(_object_type_biped, 0, FALSE, FALSE, FALSE, 0, -1, 0) == 1, "ally -> 1");
		CHECK(spv3_visr_classify_raw(_object_type_biped, 2, FALSE, FALSE, FALSE, 0, -1, 0) == 2, "enemy -> 2");
		CHECK(spv3_visr_classify_raw(_object_type_biped, 2, TRUE, FALSE, FALSE, 0, -1, 0) == 0, "dead enemy -> 0");
		CHECK(spv3_visr_classify_raw(_object_type_vehicle, -1, FALSE, FALSE, FALSE, 0, -1, 0) == 3, "empty vehicle -> 3");
		CHECK(spv3_visr_classify_raw(_object_type_vehicle, 2, FALSE, FALSE, TRUE, 2, -1, 0) == 2, "enemy vehicle -> 2");
		CHECK(spv3_visr_classify_raw(_object_type_vehicle, 0, FALSE, FALSE, TRUE, 1, -1, 0) == 1, "ally vehicle -> 1");
		CHECK(spv3_visr_classify_raw(_object_type_weapon, -1, FALSE, FALSE, FALSE, 0, -1, 0) == 3, "dropped weapon -> 3");
		CHECK(spv3_visr_classify_raw(_object_type_weapon, -1, FALSE, FALSE, FALSE, 0, 2, 0) == 2, "enemy held weapon -> 2");
		CHECK(spv3_visr_classify_raw(_object_type_equipment, -1, FALSE, FALSE, FALSE, 0, -1, 0) == 3, "equipment -> 3");
		CHECK(spv3_visr_classify_raw(_object_type_control, -1, FALSE, FALSE, FALSE, 0, -1, 0) == 4, "control -> 4");
		CHECK(spv3_visr_classify_raw(_object_type_scenery, -1, FALSE, FALSE, FALSE, 0, -1, 0) == 0, "scenery -> 0");
	}
	else
	{
		return 2;
	}

	return 0;
}
