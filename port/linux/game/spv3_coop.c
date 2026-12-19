/*
SPV3_COOP.C

SPV3 Campaign Co-op & Firefight Co-op runtime support:
- Co-op Campaign & Firefight Kills / Assists / Deaths tracking (ranked by Kills)
- Multi-player per-player Battle Rifle / SOCOM BR firing mode isolation
- Multi-player armor ability execution (Sprint, Regen, Camo, VISR, Thermal, Reflex, Sword, Speed)
- Per-player flashlight & client GL post-processing state replication
- Player profile armor colors & SPV3 armor permutation sync
- Firefight shared Team Lives pool & loadout selection/respawn
- Instant manual checkpoints & campaign player0_global recovery
*/

#include "cseries.h"
#include "cseries/errors.h"
#include "cseries/cseries_windows.h"
#include "cache/cache_files.h"
#include "camera/director.h"
#include "cutscene/cinematics.h"
#include "devices/devices.h"
#include "game/cheats.h"
#include "game/game.h"
#include "game/game_allegiance.h"
#include "game/game_engine.h"
#include "game/players.h"
#include "hs/hs.h"
#include "interface/hud_messaging.h"
#include "interface/ui_widget.h"
#include "items/equipment.h"
#include "items/weapon_definitions.h"
#include "items/weapons.h"
#include "main/main.h"
#include "memory/data.h"
#include "networking/network_game_globals.h"
#include "networking/network_game_manager.h"
#include "networking/network_server_manager.h"
#include "objects/objects.h"
#include "physics/physics.h"
#include "rasterizer/rasterizer.h"
#include "rasterizer/rasterizer_text.h"
#include "render/render.h"
#include "scenario/scenario.h"
#include "scenario/scenario_definitions.h"
#include "sound/game_sound.h"
#include "sound/sound_definitions.h"
#include "tag_files/tag_files.h"
#include "tag_files/tag_groups.h"
#include "text/draw_string.h"
#include "text/font_group.h"
#include "text/unicode.h"
#include "units/units.h"

#include "cache_subengine.h"
#include "custom_edition_cache.h"
#include "launchpad_mode.h"
#include "mcc_cache.h"
#include "network_coop.h"
#include "network_distributed.h"
#include "opensauce_bsp_sets.h"
#include "opensauce_hs.h"
#include "spv3_coop.h"
#include "spv3_maps.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

extern long config_integer(char const *name);
extern char const *config_string(char const *name);

enum
{
	SPV3_COOP_SYNC_VERSION = 4,
	SPV3_COOP_MAX_PLAYERS = 16,

	SPV3_ABILITY_SPRINT_BIT = 0,
	SPV3_ABILITY_REGEN_BIT = 1,
	SPV3_ABILITY_CAMO_BIT = 2,
	SPV3_ABILITY_VISR_BIT = 3,
	SPV3_ABILITY_THERMAL_BIT = 4,
	SPV3_ABILITY_REFLEX_BIT = 5,
	SPV3_ABILITY_SWORD_BIT = 6,
	SPV3_ABILITY_SPEED_BIT = 7,

	SPV3_REQ_LOADOUT = 1,
	SPV3_REQ_TOGGLE_BR = 2,
	SPV3_REQ_TOGGLE_LIGHT = 3,
	SPV3_REQ_ARMOR_PERM = 4,

	SPV3_PERM_SPV3 = 0,
	SPV3_PERM_H1 = 1,
	SPV3_PERM_ODST = 2,
	SPV3_PERM_EVOLVED = 3,
	SPV3_PERM_OLD_LORDS = 4,
	SPV3_PERM_COUNT = 5,

	SPV3_MAX_SPRINT_STAMINA_TICKS = 150, /* 5 seconds */
	SPV3_WIPE_GRACE_TICKS = 90,          /* 3 seconds */
	SPV3_SYNC_INTERVAL_TICKS = 5,
	SPV3_ASSIST_WINDOW_TICKS = 240,      /* 8 seconds */
	SPV3_DAMAGE_TRACKER_SLOTS = 64,
};

struct distributed_spv3_coop_state
{
	byte version;
	byte is_firefight;
	byte firefight_wipe;
	byte flags;
	short firefight_lives;
	short firefight_max_lives;
	short bsp_index;
	short bsp_lightmap_index;
	short bsp_sky_set_index;
	byte loadout_ui_seq;
	byte host_loadout;
	real gravity;
	byte ability_mask[SPV3_COOP_MAX_PLAYERS];
	byte ability_active[SPV3_COOP_MAX_PLAYERS];
	byte br_mode[SPV3_COOP_MAX_PLAYERS];
	byte armor_perm[SPV3_COOP_MAX_PLAYERS];
	byte flashlight_on[SPV3_COOP_MAX_PLAYERS];
	word score_kills[SPV3_COOP_MAX_PLAYERS];
	word score_assists[SPV3_COOP_MAX_PLAYERS];
	word score_deaths[SPV3_COOP_MAX_PLAYERS];
	/* (the loadout screen the host's script showed: Firefight's loadout_f,
	or a campaign level's, as b30_evolved's loadout_selection) */
	char loadout_ui_widget[32];
};

struct distributed_spv3_coop_request
{
	byte version;
	byte player_slot;
	byte kind;
	byte param;
};

typedef char spv3_coop_state_size_assert[
	sizeof(struct distributed_spv3_coop_state) <= 256 ? 1 : -1];

static boolean spv3_has_prefix_ci(char const *text, char const *prefix)
{
	size_t i;

	if (!text || !prefix)
		return FALSE;
	for (i = 0; prefix[i]; i++)
	{
		char a = (char)tolower((unsigned char)text[i]);
		char b = (char)tolower((unsigned char)prefix[i]);

		if (a != b)
		{
			if ((prefix[i] == '\\' || prefix[i] == '/') && (text[i] == '\\' || text[i] == '/'))
				continue;
			return FALSE;
		}
	}
	return TRUE;
}

static char const *spv3_bare_level_name(char const *map_name)
{
	char const *slash;
	char const *backslash;

	if (!map_name)
		return "";
	slash = strrchr(map_name, '/');
	backslash = strrchr(map_name, '\\');
	if (slash && backslash)
		return (slash > backslash ? slash : backslash) + 1;
	if (slash)
		return slash + 1;
	if (backslash)
		return backslash + 1;
	return map_name;
}

static char const *spv3_effective_map_name(char const *map_name)
{
	struct scenario const *scenario;

	if (map_name != NULL)
		return map_name[0] ? map_name : NULL;
	if (main_menu_is_active())
		return NULL;
	scenario = global_scenario_try_and_get();
	if (scenario && scenario->type == _scenario_type_main_menu)
		return NULL;
	if (game_connection() != _game_connection_local)
	{
		struct network_game *game = network_game_get_game();
		if (game && game->map.name[0])
			return game->map.name;
		map_name = main_get_multiplayer_map_name();
		if (map_name && map_name[0])
			return map_name;
		return NULL;
	}
	if (!cache_subengine_is_spv3())
		return NULL;
	map_name = main_get_map_name();
	if (map_name && map_name[0] &&
		_stricmp(spv3_bare_level_name(map_name), "ui") != 0)
	{
		return map_name;
	}
	return NULL;
}

boolean spv3_coop_is_spv3_map(char const *map_name)
{
	map_name = spv3_effective_map_name(map_name);
	if (!map_name || !map_name[0])
		return FALSE;
	return spv3_has_prefix_ci(map_name, SPV3_LEVEL_NAME_PREFIX);
}

static boolean spv3_has_suffix_ci(char const *text, char const *suffix)
{
	size_t tlen;
	size_t slen;

	if (!text || !suffix)
		return FALSE;
	tlen = strlen(text);
	slen = strlen(suffix);
	return tlen >= slen && _stricmp(text + tlen - slen, suffix) == 0;
}

static boolean spv3_contains_ci(char const *haystack, char const *needle)
{
	size_t nlen;
	size_t i;

	if (!haystack || !needle || !needle[0])
		return FALSE;
	nlen = strlen(needle);
	for (i = 0; haystack[i]; i++)
	{
		if (_strnicmp(haystack + i, needle, nlen) == 0)
			return TRUE;
	}
	return FALSE;
}

static boolean spv3_bare_name_looks_firefight(char const *bare)
{
	static char const *const ff_prefixes[] = {
		"spv3_engine_", "spv3_rockslide_", "spv3_covieship_",
		"spv3_lobby_", "spv3_swamptower_", "spv3_tower_",
		"spv3_keyes_", "spv3_beach_"
	};
	static char const *const ff_suffixes[] = {
		"_spartan", "_flood", "_covenant", "_elite"
	};
	size_t i;

	if (!bare || !bare[0])
		return FALSE;
	for (i = 0; i < NUMBEROF(ff_prefixes); i++)
	{
		if (spv3_has_prefix_ci(bare, ff_prefixes[i]))
			return TRUE;
	}
	if (spv3_has_prefix_ci(bare, "spv3_"))
	{
		for (i = 0; i < NUMBEROF(ff_suffixes); i++)
		{
			if (spv3_has_suffix_ci(bare, ff_suffixes[i]))
				return TRUE;
		}
	}
	return spv3_contains_ci(bare, "firefight") || spv3_contains_ci(bare, "_ff_");
}

boolean spv3_coop_is_firefight_map(char const *map_name)
{
	char const *raw_arg = map_name;
	char const *bare;

	map_name = spv3_effective_map_name(map_name);
	if (!spv3_coop_is_spv3_map(map_name))
		return FALSE;
	if (raw_arg == NULL && global_scenario_try_and_get() != NULL && global_scenario_index != NONE)
	{
		char const *scnr_name = tag_get_name(global_scenario_index);
		if (spv3_yelo_scnr_path_is_firefight(scnr_name))
			return TRUE;
	}
	bare = spv3_bare_level_name(map_name);
	if (spv3_bare_name_looks_firefight(bare))
		return TRUE;
	return spv3_maps_is_firefight_level(map_name);
}

long spv3_coop_firefight_gametype_value(char const *gametype)
{
	if (gametype && !_stricmp(gametype, "defense"))
		return 2L;
	if (gametype && !_stricmp(gametype, "squad"))
		return 3L;
	if (gametype && !_stricmp(gametype, "juggernaut"))
		return 4L;
	return 1L;
}

short spv3_coop_firefight_effects_level(char const *mode, char const *skulls)
{
	short mode_base = 4;
	short variant_off = 0;

	if (skulls && !_stricmp(skulls, "skull_less"))
	{
		if (mode && !_stricmp(mode, "blitz"))
			return 101;
		if (mode && !_stricmp(mode, "tyrant"))
			return 103;
		if (mode && !_stricmp(mode, "endure"))
			return 104;
		return 102;
	}
	if (mode && !_stricmp(mode, "blitz"))
		mode_base = 1;
	else if (mode && !_stricmp(mode, "tyrant"))
		mode_base = 7;
	else if (mode && !_stricmp(mode, "endure"))
		mode_base = 10;
	if (skulls && !_stricmp(skulls, "pro"))
		variant_off = 1;
	else if (skulls && !_stricmp(skulls, "fiesta"))
		variant_off = 2;
	return (short)(mode_base + variant_off);
}

static void spv3_coop_apply_firefight_settings(void)
{
	opensauce_local_player_update_rate =
		spv3_coop_firefight_gametype_value(config_string("spv3.firefight_gametype"));
	opensauce_rasterizer_effects_level = spv3_coop_firefight_effects_level(
		config_string("spv3.firefight_mode"),
		config_string("spv3.firefight_skulls"));
}

long spv3_coop_firefight_lives(void)
{
	long lives = config_integer("spv3.firefight_lives");

	if (lives < 0)
		return 0;
	if (lives > 99)
		return 99;
	return lives;
}

struct spv3_damage_record
{
	long victim_object_index;
	long last_tick[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
};

struct spv3_scen_device_group
{
	char name[32];
	real initial_value;
	unsigned long flags;
	long unused[3];
};

#define SPV3_RESET_CONTROL_SLOTS 8

static struct
{
	boolean active;
	boolean is_firefight;
	boolean wipe_triggered;
	long firefight_lives;
	long firefight_max_lives;
	long wipe_grace_ticks;
	boolean player_was_alive[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	boolean player_died_once[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	short sprint_stamina[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte ability_mask[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte ability_active[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte picked_ability[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte br_mode[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte armor_perm[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte flashlight_on[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte last_sent_flashlight_on[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte last_sent_ability_active[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	word score_kills[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	word score_assists[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	word score_deaths[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	boolean scores_dirty;
	byte player_loadout[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte player_loadout_seq[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	long player_equipped_unit[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	long last_firefight_player_unit;
	short flood_device_group;
	boolean flood_checked;
	boolean flood_auto_light;
	byte loadout_ui_seq;
	byte host_loadout;
	char loadout_ui_widget[32];
	byte last_sent_loadout_seq;
	byte last_sent_host_loadout;
	byte client_seen_loadout_seq;
	long last_sync_tick;
	short last_sent_lm;
	short last_sent_sky;
	short last_sent_bsp;
	short last_sent_lives;
	boolean last_sent_wipe;
	boolean last_light_button;
	byte last_local_ability_mask;
	byte last_sent_armor_perm;
	long last_sent_armor_unit;
	long slot_player_index[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	struct
	{
		long index;
		long tick;
	} reset_controls[SPV3_RESET_CONTROL_SLOTS];
	real local_pp_visr;
	real local_pp_flare;
	real local_pp_thermal;
	real local_pp_reflex;
	real local_pp_sprint;
	boolean prev_pp_visr_on;
	struct spv3_damage_record dmg[SPV3_DAMAGE_TRACKER_SLOTS];
	long dmg_cursor;
} spv3_coop;

static real spv3_absf(real v)
{
	return v < 0.0f ? -v : v;
}

static real spv3_ramp(real current, real target, real up_rate, real down_rate)
{
	if (current < target)
	{
		current += up_rate;
		if (current > target)
			current = target;
	}
	else if (current > target)
	{
		current -= down_rate;
		if (current < target)
			current = target;
	}
	return PIN(current, 0.0f, 1.0f);
}

static int spv3_stristr(char const *haystack, char const *needle)
{
	size_t nlen;
	char const *p;

	if (!haystack || !needle || !*needle)
		return 0;
	nlen = strlen(needle);
	for (p = haystack; *p; p++)
	{
		size_t i;
		for (i = 0; i < nlen && p[i]; i++)
		{
			if (tolower((unsigned char)p[i]) != tolower((unsigned char)needle[i]))
				break;
		}
		if (i == nlen)
			return 1;
	}
	return 0;
}

static void spv3_play_local_sound(char const *tag_path)
{
	long snd_index;

	if (!tag_path || !tag_path[0])
		return;
	snd_index = tag_loaded(SOUND_DEFINITION_TAG, tag_path);
	if (snd_index != NONE)
		unspatialized_impulse_sound_new(snd_index, 1.0f);
}

static void spv3_send_request(byte player_slot, byte kind, byte param)
{
	struct
	{
		struct distributed_message_header header;
		struct distributed_spv3_coop_request req;
	} msg;

	csmemset(&msg, 0, sizeof(msg));
	msg.req.version = SPV3_COOP_SYNC_VERSION;
	msg.req.player_slot = player_slot;
	msg.req.kind = kind;
	msg.req.param = param;
	distributed_send(&msg, _distributed_message_spv3_coop_request, 1,
		sizeof(msg), _distributed_to_host_reliably);
}

static byte spv3_armor_perm_from_rate(long rate)
{
	if (rate == 0)
		return SPV3_PERM_H1;
	if (rate == 2009)
		return SPV3_PERM_ODST;
	if (rate == 2015)
		return SPV3_PERM_EVOLVED;
	if (rate == 5017)
		return SPV3_PERM_OLD_LORDS;
	return SPV3_PERM_SPV3;
}

static void spv3_apply_armor_perm(long unit_index, byte perm_code)
{
	static char const *const perm_names[SPV3_PERM_COUNT] = {
		"_spv3",
		"_h1",
		"_odst",
		"_evolved",
		"_old_lords",
	};
	char perm_buf[32];
	struct object_datum *obj;

	if (unit_index == NONE || perm_code >= SPV3_PERM_COUNT)
		return;
	obj = object_try_and_get(unit_index);
	if (!obj)
		return;
	strncpy(perm_buf, perm_names[perm_code], sizeof(perm_buf) - 1);
	perm_buf[sizeof(perm_buf) - 1] = 0;
	object_permute_region(unit_index, perm_buf, 0, TRUE);
}

static void spv3_sync_unit_colors(void)
{
	struct data_iterator iterator;
	struct player_datum *player;

	if (!player_data || !network_coop_active())
		return;

	data_iterator_new(&iterator, player_data);
	while ((player = (struct player_datum *)data_iterator_next(&iterator)) != NULL)
	{
		struct object_datum *obj;
		real_rgb_color desired;
		real_rgb_color current;

		if (player->quit_out_of_game || player->unit_index == NONE)
			continue;
		obj = object_try_and_get(player->unit_index);
		if (!obj)
			continue;
		game_engine_player_get_change_color(&desired, iterator.datum_index);
		current = obj->object.base_change_colors[2];
		if (spv3_absf(current.red - desired.red) > 0.02f ||
			spv3_absf(current.green - desired.green) > 0.02f ||
			spv3_absf(current.blue - desired.blue) > 0.02f)
		{
			players_coop_color_unit(player->unit_index, &desired);
		}
	}
}

static void spv3_detect_unit_abilities(struct unit_datum const *unit, byte picked_mask, byte *out_mask)
{
	short wi;
	byte bits = picked_mask;

	if (!unit)
	{
		*out_mask = 0;
		return;
	}

	for (wi = 0; wi < MAXIMUM_WEAPONS_PER_UNIT; wi++)
	{
		long widx = unit->unit.weapon_object_indices[wi];
		struct object_datum const *wobj = widx != NONE ? object_try_and_get(widx) : NULL;
		char const *name = wobj ? tag_get_name(wobj->definition_index) : NULL;

		if (!name)
			continue;
		if (spv3_stristr(name, "_sprint"))
			bits |= (1u << SPV3_ABILITY_SPRINT_BIT);
	}
	if (unit->unit.equipment_object_index != NONE)
	{
		struct object_datum const *eobj = object_try_and_get(unit->unit.equipment_object_index);
		char const *ename = eobj ? tag_get_name(eobj->definition_index) : NULL;

		if (ename)
		{
			if (spv3_stristr(ename, "sprint"))
				bits |= (1u << SPV3_ABILITY_SPRINT_BIT);
			else if (spv3_stristr(ename, "regen"))
				bits |= (1u << SPV3_ABILITY_REGEN_BIT);
			else if (spv3_stristr(ename, "camo") || spv3_stristr(ename, "stealth"))
				bits |= (1u << SPV3_ABILITY_CAMO_BIT);
			else if (spv3_stristr(ename, "visr"))
				bits |= (1u << SPV3_ABILITY_VISR_BIT);
			else if (spv3_stristr(ename, "thermal"))
				bits |= (1u << SPV3_ABILITY_THERMAL_BIT);
			else if (spv3_stristr(ename, "reflex"))
				bits |= (1u << SPV3_ABILITY_REFLEX_BIT);
			else if (spv3_stristr(ename, "sword"))
				bits |= (1u << SPV3_ABILITY_SWORD_BIT);
			else if (spv3_stristr(ename, "speed"))
				bits |= (1u << SPV3_ABILITY_SPEED_BIT);
		}
	}
	if (unit->unit.active_camouflage > 0.1f)
		bits |= (1u << SPV3_ABILITY_CAMO_BIT);
	*out_mask = bits;
}

static long spv3_find_scenario_weapon_tag(char const *object_name)
{
	struct scenario const *scenario = global_scenario_try_and_get();
	short name_index = NONE;
	short ni;
	short wi;

	if (!scenario || !object_name || !object_name[0])
		return NONE;
	for (ni = 0; ni < scenario->object_names.count; ni++)
	{
		struct scenario_object_name const *on = TAG_BLOCK_GET_ELEMENT(
			&scenario->object_names, ni, struct scenario_object_name);
		if (on && _stricmp(on->name, object_name) == 0)
		{
			name_index = ni;
			break;
		}
	}
	if (name_index == NONE)
		return NONE;
	for (wi = 0; wi < scenario->weapons.count; wi++)
	{
		struct scenario_weapon_datum const *wd = TAG_BLOCK_GET_ELEMENT(
			&scenario->weapons, wi, struct scenario_weapon_datum);
		if (wd && wd->object.name_index == name_index &&
			VALID_INDEX(wd->object.palette_entry_index, scenario->weapon_palette.count))
		{
			struct scenario_object_palette_entry const *pal = TAG_BLOCK_GET_ELEMENT(
				&scenario->weapon_palette, wd->object.palette_entry_index, struct scenario_object_palette_entry);
			if (pal)
				return pal->reference.index;
		}
	}
	return NONE;
}

/* port: Firefight's Fiesta sub variants (rasterizer_effects_level 3, 6, 9
and 12). SPV3's own maps only re-roll skulls for them (fiesta_roll, and
only Blitz Fiesta counts any) and still show the loadout screen; here a
Fiesta game has no loadout screen and every spawn gets two weapons at
random from the map's own handheld ones. The map's scripts run on the
host (or solo) alone, so this does too. */
static boolean spv3_fiesta_active(void)
{
	short level = opensauce_rasterizer_effects_level;

	if (game_connection() == _game_connection_network_client)
		return FALSE;
	if (level != 3 && level != 6 && level != 9 && level != 12)
		return FALSE;
	return hs_find_script_by_name("fiesta_roll") != NONE &&
		hs_find_script_by_name("continue_life_lost") != NONE;
}

static boolean spv3_fiesta_weapon_ok(char const *name, boolean strict)
{
	static char const *const skipped[] = {
		"sprint", "_hero", "_ai", "hunter_weapon", "enemy_", "suicide",
		"jackal_shield", "\\effects\\", "_venting", "_firefight", "flag",
		"ball", "\\vehicles\\", "\\characters\\", "\\devices\\", "grenade\\",
	};
	short i;

	if (!name || !name[0])
		return FALSE;
	if (strict && _strnicmp(name, "cmt\\weapons\\", 12) != 0)
		return FALSE;
	for (i = 0; i < (short)NUMBEROF(skipped); i++)
	{
		if (spv3_stristr(name, skipped[i]))
			return FALSE;
	}
	return TRUE;
}

static unsigned long spv3_fiesta_random(void)
{
	static unsigned long state;

	if (!state)
		state = 0x9E3779B9u ^ (unsigned long)game_time_get() ^ (unsigned long)system_milliseconds();
	state ^= state << 13;
	state ^= state >> 17;
	state ^= state << 5;
	state &= 0xFFFFFFFFu;
	return state;
}

/* (a weapon tag at random, other than except; the strict pool is SPV3's
own handheld weapons, the loose one any of the map's) */
static long spv3_fiesta_pick_weapon(long except)
{
	long pool[256];
	short count = 0;
	short pass;

	for (pass = 0; pass < 2 && count == 0; pass++)
	{
		struct tag_iterator tags;
		long tag_index;

		tag_iterator_new(&tags, WEAPON_DEFINITION_TAG);
		while ((tag_index = tag_iterator_next(&tags)) != NONE && count < (short)NUMBEROF(pool))
		{
			if (tag_index != except && spv3_fiesta_weapon_ok(tag_get_name(tag_index), pass == 0))
				pool[count++] = tag_index;
		}
	}
	return count ? pool[spv3_fiesta_random() % (unsigned long)count] : NONE;
}

static boolean spv3_fiesta_equip_unit(long unit_index)
{
	struct unit_datum *unit = unit_try_and_get(unit_index);
	long first = NONE;
	short k;
	boolean given = FALSE;

	if (!unit || TEST_FLAG(unit->object.damage_flags, _object_dead_bit))
		return FALSE;
	unit_delete_all_weapons(unit_index);
	for (k = 0; k < 2; k++)
	{
		long tag_index = spv3_fiesta_pick_weapon(first);
		struct object_placement_data placement;
		long weapon_index;

		if (tag_index == NONE)
			break;
		if (k == 0)
			first = tag_index;
		object_placement_data_new(&placement, tag_index, unit_index);
		weapon_index = object_new(&placement);
		if (weapon_index == NONE)
			continue;
		if (unit_add_weapon_to_inventory(unit_index, weapon_index, k == 0))
			given = TRUE;
		else
			object_delete(weapon_index);
	}
	unit = unit_try_and_get(unit_index);
	if (unit && unit->unit.grenade_counts[0] == 0)
		unit->unit.grenade_counts[0] = 2;
	return given;
}

boolean spv3_fiesta_skip_loadout_ui(char const *widget_name)
{
	long player_index;

	if (!widget_name || _stricmp(widget_name, "loadout_f") != 0 || !spv3_fiesta_active())
		return FALSE;
	/* (the script's sleep_until (!= 0 loadout) goes on, and its
	loadout_loader has no loadout 6 to give) */
	hs_runtime_port_scenario_global_set("loadout", 6);
	player_index = local_player_get_player_index(0);
	if (player_index != NONE)
	{
		struct player_datum const *player = player_try_and_get(player_index);

		if (player && player->unit_index != NONE)
			spv3_fiesta_equip_unit(player->unit_index);
	}
	error(_error_silent, "spv3 fiesta: loadout screen skipped, random weapons given (variant %d)",
		(int)opensauce_rasterizer_effects_level);
	if (!hs_evaluate_by_name("continue_life_lost"))
		error(_error_silent, "spv3 fiesta: map has no continue_life_lost");
	return TRUE;
}

static void spv3_equip_player_loadout(long player_index, byte loadout)
{
	static char const *const loadout_weapons[5][2] = {
		{ "loadout_ar", "loadout_pistol" },
		{ "loadout_br", "loadout_smg" },
		{ "loadout_ar_socom", "loadout_pistol_socom" },
		{ "loadout_br_socom", "loadout_amped_smg" },
		{ "loadout_dmr", "loadout_spec_smg" },
	};
	struct player_datum const *player = player_try_and_get(player_index);
	struct unit_datum *unit;
	long slot = DATUM_INDEX_TO_ABSOLUTE_INDEX(player_index);
	short k;

	if (!player || player->unit_index == NONE || loadout < 1 || loadout > 5 ||
		!VALID_INDEX(slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
		return;
	unit = unit_try_and_get(player->unit_index);
	if (!unit || TEST_FLAG(unit->object.damage_flags, _object_dead_bit))
		return;

	/* (Fiesta: weapons at random, not the loadout) */
	if (spv3_fiesta_active())
		spv3_fiesta_equip_unit(player->unit_index);
	else
		unit_delete_all_weapons(player->unit_index);
	for (k = spv3_fiesta_active() ? 2 : 0; k < 2; k++)
	{
		long tag_index = spv3_find_scenario_weapon_tag(loadout_weapons[loadout - 1][k]);
		struct object_placement_data placement;
		long weapon_index;

		if (tag_index == NONE)
			continue;
		object_placement_data_new(&placement, tag_index, player->unit_index);
		weapon_index = object_new(&placement);
		if (weapon_index != NONE &&
			!unit_add_weapon_to_inventory(player->unit_index, weapon_index, k == 0))
		{
			object_delete(weapon_index);
		}
	}
	unit = unit_try_and_get(player->unit_index);
	if (unit)
	{
		if (unit->object.body_vitality < 1.0f)
			unit->object.body_vitality = 1.0f;
		if (unit->object.shield_vitality < 1.0f)
			unit->object.shield_vitality = 1.0f;
		if (unit->unit.grenade_counts[0] == 0)
			unit->unit.grenade_counts[0] = 2;
	}
	spv3_coop.player_equipped_unit[slot] = player->unit_index;
}

/* a campaign level's loadout (a50, b30, b40, c10, b30_evolved): its
setloadout<n> scripts give player 0 alone the starting profile
"loadout<n>" (player_add_equipment (player0) loadout<n>), so a co-op
game's other players are given theirs here */
static boolean spv3_equip_campaign_loadout(long player_index, byte loadout)
{
	struct scenario *scenario = global_scenario_try_and_get();
	struct player_datum const *player = player_try_and_get(player_index);
	struct unit_datum const *unit;
	long slot = DATUM_INDEX_TO_ABSOLUTE_INDEX(player_index);
	char name[16];
	short index;

	if (!scenario || !player || player->unit_index == NONE || loadout < 1 || loadout > 5 ||
		!VALID_INDEX(slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
		return FALSE;
	unit = unit_try_and_get(player->unit_index);
	if (!unit || TEST_FLAG(unit->object.damage_flags, _object_dead_bit))
		return FALSE;
	snprintf(name, sizeof(name), "loadout%d", (int)loadout);
	for (index = 0; index < scenario->starting_profiles.count; index++)
	{
		struct scenario_starting_profile const *profile = TAG_BLOCK_GET_ELEMENT(
			&scenario->starting_profiles, index, struct scenario_starting_profile);

		if (profile && !_stricmp(profile->name, name))
		{
			player_add_equipment(player->unit_index, index, TRUE);
			spv3_coop.player_equipped_unit[slot] = player->unit_index;
			return TRUE;
		}
	}
	return FALSE;
}

static byte spv3_primary_ability_bit(byte mask)
{
	if (mask & (1u << SPV3_ABILITY_VISR_BIT))
		return SPV3_ABILITY_VISR_BIT;
	if (mask & (1u << SPV3_ABILITY_THERMAL_BIT))
		return SPV3_ABILITY_THERMAL_BIT;
	if (mask & (1u << SPV3_ABILITY_REFLEX_BIT))
		return SPV3_ABILITY_REFLEX_BIT;
	if (mask & (1u << SPV3_ABILITY_REGEN_BIT))
		return SPV3_ABILITY_REGEN_BIT;
	if (mask & (1u << SPV3_ABILITY_CAMO_BIT))
		return SPV3_ABILITY_CAMO_BIT;
	if (mask & (1u << SPV3_ABILITY_SPRINT_BIT))
		return SPV3_ABILITY_SPRINT_BIT;
	return 0xFF;
}

static boolean spv3_mask_uses_flashlight_toggle(byte mask)
{
	byte bit = spv3_primary_ability_bit(mask);

	return bit == 0xFF || bit == SPV3_ABILITY_REGEN_BIT;
}

static void spv3_arm_script_flashlight_toggle(long unit_index)
{
	struct unit_datum *unit = unit_try_and_get(unit_index);

	if (!unit || TEST_FLAG(unit->object.damage_flags, _object_dead_bit) ||
		unit->object.parent_object_index != NONE)
	{
		return;
	}
	SET_FLAG(unit->unit.flags, _unit_integrated_light_on_bit, TRUE);
	SET_FLAG(unit->unit.flags, _unit_desired_integrated_light_on_bit, FALSE);
	SET_FLAG(unit->unit.flags, _unit_desired_integrated_light_off_bit, FALSE);
	if (unit->unit.integrated_light_battery < 0.5f)
		unit->unit.integrated_light_battery = 1.0f;
}

static boolean spv3_flood_auto_light_active(void)
{
	return spv3_coop.is_firefight &&
		spv3_coop.flood_auto_light &&
		spv3_coop.flood_device_group != NONE &&
		device_groups_data &&
		device_group_get_value(spv3_coop.flood_device_group) > 0.5f;
}

static void spv3_unlock_fr_power_groups(void)
{
	struct scenario *scenario = global_scenario_try_and_get();
	short gi;

	if (!scenario || !device_groups_data || spv3_coop.is_firefight)
		return;
	for (gi = 0; gi < MIN(scenario->device_groups.count, (long)device_groups_data->maximum_count); gi++)
	{
		struct spv3_scen_device_group const *dg = (struct spv3_scen_device_group const *)
			tag_block_get_element_with_size(&scenario->device_groups, gi, sizeof(struct spv3_scen_device_group));
		size_t nlen;

		if (!dg || _strnicmp(dg->name, "fr_", 3) != 0)
			continue;
		nlen = strlen(dg->name);
		if (nlen >= 6 && _stricmp(dg->name + nlen - 6, "_power") == 0)
		{
			if (device_group_get_value(gi) < 0.99f)
			{
				device_group_set_actual_value(gi, 1.0f);
				device_group_set_desired_value(gi, 1.0f);
			}
		}
	}
}

void spv3_coop_initialize_for_new_map(void)
{
	short i;

	memset(&spv3_coop, 0, sizeof(spv3_coop));
	spv3_coop.active = spv3_coop_is_spv3_map(NULL) != FALSE;
	if (!spv3_coop.active)
		return;

	spv3_coop.is_firefight = spv3_coop_is_firefight_map(NULL) != FALSE;
	if (spv3_coop.is_firefight && game_connection() == _game_connection_network_server)
		spv3_coop_apply_firefight_settings();
	spv3_coop.firefight_max_lives = spv3_coop.is_firefight ? spv3_coop_firefight_lives() : 0;
	spv3_coop.firefight_lives = spv3_coop.firefight_max_lives;
	spv3_coop.wipe_grace_ticks = SPV3_WIPE_GRACE_TICKS;
	spv3_coop.last_sync_tick = NONE;
	spv3_coop.last_sent_lm = NONE;
	spv3_coop.last_sent_sky = NONE;
	spv3_coop.last_sent_bsp = NONE;
	spv3_coop.last_sent_lives = NONE;
	spv3_coop.last_sent_armor_perm = 0xFF;
	spv3_coop.last_sent_armor_unit = NONE;
	for (i = 0; i < SPV3_RESET_CONTROL_SLOTS; i++)
		spv3_coop.reset_controls[i].index = NONE;
	spv3_coop.last_firefight_player_unit = NONE;
	spv3_coop.flood_device_group = NONE;
	spv3_coop.flood_checked = FALSE;
	spv3_coop.flood_auto_light = FALSE;
	for (i = 0; i < HALO_PORT_MAXIMUM_NETWORK_PLAYERS; i++)
	{
		spv3_coop.slot_player_index[i] = NONE;
		spv3_coop.sprint_stamina[i] = SPV3_MAX_SPRINT_STAMINA_TICKS;
		spv3_coop.player_equipped_unit[i] = NONE;
		spv3_coop.armor_perm[i] = spv3_armor_perm_from_rate(opensauce_projectile_incremental_rate);
	}
	for (i = 0; i < SPV3_DAMAGE_TRACKER_SLOTS; i++)
		spv3_coop.dmg[i].victim_object_index = NONE;
}

void spv3_coop_dispose_from_old_map(void)
{
	memset(&spv3_coop, 0, sizeof(spv3_coop));
}

void spv3_coop_on_revert_or_wipe(void)
{
	short i;

	if (!spv3_coop.active)
		return;
	spv3_coop.firefight_lives = spv3_coop.firefight_max_lives;
	spv3_coop.wipe_triggered = FALSE;
	spv3_coop.wipe_grace_ticks = SPV3_WIPE_GRACE_TICKS;
	spv3_coop.last_firefight_player_unit = NONE;
	spv3_coop.last_sent_armor_unit = NONE;
	spv3_coop.last_local_ability_mask = 0;
	spv3_coop.prev_pp_visr_on = FALSE;
	spv3_coop.local_pp_visr = 0.0f;
	spv3_coop.local_pp_flare = 0.0f;
	spv3_coop.local_pp_thermal = 0.0f;
	spv3_coop.local_pp_reflex = 0.0f;
	spv3_coop.local_pp_sprint = 0.0f;
	for (i = 0; i < SPV3_RESET_CONTROL_SLOTS; i++)
	{
		spv3_coop.reset_controls[i].index = NONE;
		spv3_coop.reset_controls[i].tick = 0;
	}
	for (i = 0; i < HALO_PORT_MAXIMUM_NETWORK_PLAYERS; i++)
	{
		spv3_coop.player_was_alive[i] = FALSE;
		spv3_coop.player_died_once[i] = FALSE;
		spv3_coop.player_equipped_unit[i] = NONE;
		spv3_coop.picked_ability[i] = 0;
		spv3_coop.ability_mask[i] = 0;
		spv3_coop.ability_active[i] = 0;
		spv3_coop.flashlight_on[i] = 0;
		spv3_coop.sprint_stamina[i] = SPV3_MAX_SPRINT_STAMINA_TICKS;
	}
	spv3_coop.last_sync_tick = NONE;
	spv3_coop.scores_dirty = TRUE;
	for (i = 0; i < SPV3_DAMAGE_TRACKER_SLOTS; i++)
	{
		long j;
		spv3_coop.dmg[i].victim_object_index = NONE;
		for (j = 0; j < HALO_PORT_MAXIMUM_NETWORK_PLAYERS; j++)
			spv3_coop.dmg[i].last_tick[j] = NONE;
	}
}

static long spv3_find_damage_slot(long victim_object_index, boolean create)
{
	long i;
	long free_slot = NONE;

	for (i = 0; i < SPV3_DAMAGE_TRACKER_SLOTS; i++)
	{
		if (spv3_coop.dmg[i].victim_object_index == victim_object_index)
			return i;
		if (free_slot == NONE && spv3_coop.dmg[i].victim_object_index == NONE)
			free_slot = i;
	}
	if (!create)
		return NONE;
	if (free_slot == NONE)
	{
		free_slot = spv3_coop.dmg_cursor % SPV3_DAMAGE_TRACKER_SLOTS;
		spv3_coop.dmg_cursor++;
	}
	spv3_coop.dmg[free_slot].victim_object_index = victim_object_index;
	for (i = 0; i < HALO_PORT_MAXIMUM_NETWORK_PLAYERS; i++)
		spv3_coop.dmg[free_slot].last_tick[i] = NONE;
	return free_slot;
}

void spv3_coop_record_damage(
	long victim_object_index,
	long attacker_player_index,
	short attacker_team_index,
	real damage_amount,
	boolean killed)
{
	struct unit_datum const *victim_unit;
	long victim_player_index;
	long now = game_time_get();

	(void)attacker_team_index;
	if (!spv3_coop.active || game_engine_running() || game_connection() == _game_connection_network_client)
		return;
	victim_unit = object_try_and_get_and_verify_type(victim_object_index, _object_mask_unit);
	if (!victim_unit)
		return;

	victim_player_index = player_index_from_unit_index(victim_object_index);
	if (victim_player_index != NONE)
	{
		if (killed)
		{
			long vslot = DATUM_INDEX_TO_ABSOLUTE_INDEX(victim_player_index);
			if (VALID_INDEX(vslot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS) &&
				spv3_coop.score_deaths[vslot] < 0xFFFFu)
			{
				spv3_coop.score_deaths[vslot]++;
				spv3_coop.scores_dirty = TRUE;
			}
		}
		return;
	}

	if (victim_unit->object.owner_team_index == NONE ||
		!game_team_is_enemy(_game_team_player, victim_unit->object.owner_team_index))
		return;

	if (damage_amount > 0.0f && attacker_player_index != NONE)
	{
		long aslot = DATUM_INDEX_TO_ABSOLUTE_INDEX(attacker_player_index);
		if (VALID_INDEX(aslot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
		{
			long dslot = spv3_find_damage_slot(victim_object_index, TRUE);
			if (dslot != NONE)
				spv3_coop.dmg[dslot].last_tick[aslot] = now;
		}
	}

	if (killed)
	{
		long aslot = attacker_player_index != NONE ?
			DATUM_INDEX_TO_ABSOLUTE_INDEX(attacker_player_index) : NONE;
		long dslot = spv3_find_damage_slot(victim_object_index, FALSE);
		long s;

		if (VALID_INDEX(aslot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS) &&
			spv3_coop.score_kills[aslot] < 0xFFFFu)
		{
			spv3_coop.score_kills[aslot]++;
			spv3_coop.scores_dirty = TRUE;
		}
		if (dslot != NONE)
		{
			for (s = 0; s < HALO_PORT_MAXIMUM_NETWORK_PLAYERS; s++)
			{
				long dt = spv3_coop.dmg[dslot].last_tick[s];
				if (s != aslot && dt != NONE && now - dt <= SPV3_ASSIST_WINDOW_TICKS &&
					spv3_coop.score_assists[s] < 0xFFFFu)
				{
					spv3_coop.score_assists[s]++;
					spv3_coop.scores_dirty = TRUE;
				}
			}
			spv3_coop.dmg[dslot].victim_object_index = NONE;
		}
	}
}

boolean spv3_coop_scores_active(void)
{
	return spv3_coop.active && !game_engine_running();
}

void spv3_coop_scores_get_player(long player_index, long *kills, long *assists, long *deaths)
{
	long slot = player_index != NONE ? DATUM_INDEX_TO_ABSOLUTE_INDEX(player_index) : NONE;
	long k = 0, a = 0, d = 0;

	if (VALID_INDEX(slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
	{
		k = spv3_coop.score_kills[slot];
		a = spv3_coop.score_assists[slot];
		d = spv3_coop.score_deaths[slot];
	}
	if (kills)
		*kills = k;
	if (assists)
		*assists = a;
	if (deaths)
		*deaths = d;
}

void spv3_coop_scores_format_title(wchar_t *out, long max_chars)
{
	if (!out || max_chars <= 0)
		return;
	if (spv3_coop.is_firefight)
	{
		if (spv3_coop.firefight_max_lives <= 0)
			usnprintf(out, (size_t)max_chars, L"Co-op Firefight   Lives: Unlimited");
		else
			usnprintf(out, (size_t)max_chars, L"Co-op Firefight   Lives: %ld / %ld",
				spv3_coop.firefight_lives, spv3_coop.firefight_max_lives);
	}
	else
	{
		usnprintf(out, (size_t)max_chars, L"Co-op Campaign");
	}
	out[max_chars - 1] = 0;
}

void spv3_coop_note_control_touched(long control_index, long unit_index)
{
	long player_index;
	long slot;
	struct player_datum const *player;
	struct object_datum const *ctrl;
	struct scenario const *scenario;
	char const *tag_name;
	char const *obj_name = "";
	byte bit = 0xFF;
	boolean is_passive = FALSE;

	if (!spv3_coop.active || game_connection() != _game_connection_network_server || !network_coop_active())
		return;
	player_index = player_index_from_unit_index(unit_index);
	if (player_index == NONE)
		return;
	slot = DATUM_INDEX_TO_ABSOLUTE_INDEX(player_index);
	player = player_try_and_get(player_index);
	if (!player || !VALID_INDEX(slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
		return;

	ctrl = object_try_and_get(control_index);
	if (!ctrl)
		return;
	tag_name = tag_get_name(ctrl->definition_index);
	scenario = global_scenario_try_and_get();
	if (scenario && VALID_INDEX(ctrl->object.name_index, scenario->object_names.count))
	{
		struct scenario_object_name const *on = TAG_BLOCK_GET_ELEMENT(
			&scenario->object_names, ctrl->object.name_index, struct scenario_object_name);
		if (on)
			obj_name = on->name;
	}

	if ((tag_name && spv3_stristr(tag_name, "visr")) || spv3_stristr(obj_name, "visr"))
		bit = SPV3_ABILITY_VISR_BIT;
	else if ((tag_name && spv3_stristr(tag_name, "thermal")) || spv3_stristr(obj_name, "thermal") ||
		spv3_stristr(obj_name, "speed_boost_aa"))
		bit = SPV3_ABILITY_THERMAL_BIT;
	else if ((tag_name && spv3_stristr(tag_name, "regen")) || spv3_stristr(obj_name, "regen"))
		bit = SPV3_ABILITY_REGEN_BIT;
	else if ((tag_name && spv3_stristr(tag_name, "sprint")) || spv3_stristr(obj_name, "running_aa") ||
		spv3_stristr(obj_name, "sprint"))
		bit = SPV3_ABILITY_SPRINT_BIT;
	else if ((tag_name && (spv3_stristr(tag_name, "camo") || spv3_stristr(tag_name, "stealth"))) ||
		spv3_stristr(obj_name, "camo"))
		bit = SPV3_ABILITY_CAMO_BIT;
	else if ((tag_name && spv3_stristr(tag_name, "reflex")) || spv3_stristr(obj_name, "reflex"))
		bit = SPV3_ABILITY_REFLEX_BIT;
	else if ((tag_name && spv3_stristr(tag_name, "sword")) || spv3_stristr(obj_name, "sword"))
		bit = SPV3_ABILITY_SWORD_BIT;
	else if (spv3_stristr(obj_name, "speed_upgrade") || spv3_stristr(obj_name, "boots"))
	{
		bit = SPV3_ABILITY_SPEED_BIT;
		is_passive = TRUE;
	}
	if (bit == 0xFF)
		return;

	if (is_passive)
	{
		spv3_coop.picked_ability[slot] |= (byte)(1u << bit);
	}
	else
	{
		byte passive_keep = (byte)(spv3_coop.picked_ability[slot] & (1u << SPV3_ABILITY_SPEED_BIT));
		spv3_coop.picked_ability[slot] = (byte)(passive_keep | (1u << bit));
		spv3_coop.ability_active[slot] &= (byte)(1u << SPV3_ABILITY_SPEED_BIT);
	}

	if (player->local_player_index == NONE)
	{
		short i;
		long empty = NONE;
		long reset_tick = game_time_get() + 2;

		for (i = 0; i < SPV3_RESET_CONTROL_SLOTS; i++)
		{
			if (spv3_coop.reset_controls[i].index == control_index)
			{
				spv3_coop.reset_controls[i].tick = reset_tick;
				return;
			}
			if (spv3_coop.reset_controls[i].index == NONE && empty == NONE)
				empty = i;
		}
		if (empty != NONE)
		{
			spv3_coop.reset_controls[empty].index = control_index;
			spv3_coop.reset_controls[empty].tick = reset_tick;
		}
	}
}

boolean spv3_coop_note_host_weapon_trigger(
	long weapon_def_index,
	char const *weapon_name,
	long trigger_index,
	char const *key,
	char const *subkey,
	real val)
{
	long lp;
	long host_slot = 0;
	boolean is_socom;
	byte old_mode;

	(void)weapon_def_index;
	(void)subkey;
	if (!spv3_coop.active || !network_coop_active() || !weapon_name || !spv3_stristr(weapon_name, "battle_rifle"))
		return FALSE;

	if (trigger_index != 0 || !key)
		return FALSE;
	if (_stricmp(key, "spew_time") != 0 && _stricmp(key, "rounds_per_second") != 0)
		return FALSE;

	if (_stricmp(key, "spew_time") == 0)
	{
		lp = local_player_get_player_index(0);
		if (lp != NONE)
		{
			long slot = DATUM_INDEX_TO_ABSOLUTE_INDEX(lp);
			if (VALID_INDEX(slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
				host_slot = slot;
		}
		old_mode = spv3_coop.br_mode[host_slot];
		is_socom = spv3_stristr(weapon_name, "socom") != 0;
		if (is_socom)
		{
			byte sbr = 0;
			if (val < 0.25f)
				sbr = 1;
			else if (val < 0.35f)
				sbr = 0;
			else if (val < 0.50f)
				sbr = 2;
			else
				sbr = 3;
			spv3_coop.br_mode[host_slot] = (byte)((spv3_coop.br_mode[host_slot] & 0x03u) | (sbr << 2));
		}
		else
		{
			byte br = (val < 0.15f) ? 1 : 0;
			spv3_coop.br_mode[host_slot] = (byte)((spv3_coop.br_mode[host_slot] & 0x0Cu) | br);
		}
		if (spv3_coop.br_mode[host_slot] != old_mode)
			spv3_coop.last_sync_tick = NONE;
	}
	return TRUE;
}

boolean spv3_coop_weapon_br_override(
	long weapon_index,
	short trigger_index,
	real *initial_rof,
	real *final_rof,
	real *spew_time)
{
	struct object_datum const *weapon_obj;
	char const *wname;
	long player_index;
	long slot;
	boolean is_socom;
	byte mode;
	real rof = 0.0f;
	real spew = 0.0f;

	if (!spv3_coop.active || !network_coop_active() || trigger_index != 0)
		return FALSE;
	weapon_obj = object_try_and_get(weapon_index);
	if (!weapon_obj || weapon_obj->definition_index == NONE || weapon_obj->object.parent_object_index == NONE)
		return FALSE;
	wname = tag_get_name(weapon_obj->definition_index);
	if (!wname || !spv3_stristr(wname, "battle_rifle"))
		return FALSE;

	player_index = player_index_from_unit_index(weapon_obj->object.parent_object_index);
	if (player_index == NONE)
		return FALSE;
	slot = DATUM_INDEX_TO_ABSOLUTE_INDEX(player_index);
	if (!VALID_INDEX(slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
		return FALSE;

	is_socom = spv3_stristr(wname, "socom") != 0;
	if (is_socom)
	{
		mode = (byte)((spv3_coop.br_mode[slot] >> 2) & 0x03u);
		if (mode == 1)
		{
			rof = 10.0f;
			spew = 0.205f;
		}
		else if (mode == 2)
		{
			rof = 2.0f;
			spew = 0.405f;
		}
		else if (mode == 3)
		{
			rof = 1.0f;
			spew = 0.605f;
		}
		else
		{
			rof = 5.0f;
			spew = 0.305f;
		}
	}
	else
	{
		mode = (byte)(spv3_coop.br_mode[slot] & 0x03u);
		if (mode == 1)
		{
			rof = 30.0f;
			spew = 0.075f;
		}
		else
		{
			rof = spv3_coop.is_firefight ? 5.0f : 3.5f;
			spew = 0.305f;
		}
	}

	if (initial_rof)
		*initial_rof = rof;
	if (final_rof)
		*final_rof = rof;
	if (spew_time)
		*spew_time = spew;
	return TRUE;
}

static void spv3_coop_client_tick(void)
{
	long lp = local_player_get_player_index(0);
	long slot = lp != NONE ? DATUM_INDEX_TO_ABSOLUTE_INDEX(lp) : NONE;
	struct player_datum const *player = lp != NONE ? player_try_and_get(lp) : NULL;
	struct unit_datum const *unit = (player && player->unit_index != NONE) ?
		unit_try_and_get(player->unit_index) : NULL;
	byte perm;
	boolean light_btn;
	boolean pressed;
	byte new_bits;

	spv3_sync_unit_colors();

	if (player && VALID_INDEX(slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
	{
		perm = spv3_armor_perm_from_rate(opensauce_projectile_incremental_rate);
		if (player->unit_index != NONE &&
			(spv3_coop.last_sent_armor_perm != perm || spv3_coop.last_sent_armor_unit != player->unit_index))
		{
			spv3_coop.last_sent_armor_perm = perm;
			spv3_coop.last_sent_armor_unit = player->unit_index;
			spv3_coop.armor_perm[slot] = perm;
			spv3_send_request((byte)slot, SPV3_REQ_ARMOR_PERM, perm);
		}
	}

	if (!player || !unit || TEST_FLAG(unit->object.damage_flags, _object_dead_bit) ||
		!VALID_INDEX(slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
	{
		spv3_coop.last_light_button = FALSE;
	}
	else
	{
		new_bits = (byte)(spv3_coop.ability_mask[slot] & ~spv3_coop.last_local_ability_mask);
		if (new_bits != 0 && game_time_get() > 30)
		{
			if (new_bits & (1u << SPV3_ABILITY_VISR_BIT))
				hud_print_message(0, L"Armor Module Acquired: VISR Night Vision");
			else if (new_bits & (1u << SPV3_ABILITY_THERMAL_BIT))
				hud_print_message(0, L"Armor Module Acquired: Thermal Vision");
			else if (new_bits & (1u << SPV3_ABILITY_REGEN_BIT))
				hud_print_message(0, L"Armor Module Acquired: Health Regeneration");
			else if (new_bits & (1u << SPV3_ABILITY_SPRINT_BIT))
				hud_print_message(0, L"Armor Module Acquired: Sprint");
			else if (new_bits & (1u << SPV3_ABILITY_CAMO_BIT))
				hud_print_message(0, L"Armor Module Acquired: Active Camouflage");
			else if (new_bits & (1u << SPV3_ABILITY_REFLEX_BIT))
				hud_print_message(0, L"Armor Module Acquired: Reflex Enhancer");
			else if (new_bits & (1u << SPV3_ABILITY_SWORD_BIT))
				hud_print_message(0, L"Armor Module Acquired: Energy Sword");
			else if (new_bits & (1u << SPV3_ABILITY_SPEED_BIT))
				hud_print_message(0, L"Armor Upgrade Acquired: Speed Booster");
		}
		spv3_coop.last_local_ability_mask = spv3_coop.ability_mask[slot];

		light_btn = TEST_FLAG(unit->unit.control_flags, _unit_control_integrated_light_bit) != FALSE;
		pressed = light_btn && !spv3_coop.last_light_button;
		spv3_coop.last_light_button = light_btn;

		if (pressed && unit->object.parent_object_index == NONE && !ui_widgets_active() && !cinematic_in_progress())
		{
			boolean handle_as_br = FALSE;
			if (unit->unit.current_zoom_level != (char)NONE &&
				VALID_INDEX(unit->unit.current_weapon_index, MAXIMUM_WEAPONS_PER_UNIT))
			{
				long widx = unit->unit.weapon_object_indices[unit->unit.current_weapon_index];
				struct object_datum const *wobj = widx != NONE ? object_try_and_get(widx) : NULL;
				char const *wname = wobj ? tag_get_name(wobj->definition_index) : NULL;

				if (wname && spv3_stristr(wname, "battle_rifle"))
				{
					handle_as_br = TRUE;
					if (spv3_stristr(wname, "socom"))
					{
						byte sbr = (byte)((spv3_coop.br_mode[slot] >> 2) & 0x03u);
						static byte const next_sbr[4] = { 2, 0, 3, 1 };
						static wchar_t const *const labels[4] = {
							L"SOCOM BR: 3-Round Burst",
							L"SOCOM BR: 2-Round Burst",
							L"SOCOM BR: 4-Round Burst",
							L"SOCOM BR: 6-Round Burst",
						};
						sbr = next_sbr[sbr];
						spv3_coop.br_mode[slot] = (byte)((spv3_coop.br_mode[slot] & 0x03u) | (sbr << 2));
						hud_print_message(0, labels[sbr]);
					}
					else
					{
						byte br = (byte)((spv3_coop.br_mode[slot] & 0x01u) ^ 1u);
						spv3_coop.br_mode[slot] = (byte)((spv3_coop.br_mode[slot] & 0x0Cu) | br);
						hud_print_message(0, br ? L"Battle Rifle: 1-Round Single Shot" :
							L"Battle Rifle: 3-Round Burst");
					}
					spv3_play_local_sound("sound\\sfx\\weapons\\pistol\\eject");
					spv3_send_request((byte)slot, SPV3_REQ_TOGGLE_BR, spv3_coop.br_mode[slot]);
				}
			}
			if (!handle_as_br)
			{
				if (spv3_mask_uses_flashlight_toggle(spv3_coop.ability_mask[slot]))
					spv3_play_local_sound("sound\\sfx\\weapons\\assault rifle\\flashlight");
				spv3_send_request((byte)slot, SPV3_REQ_TOGGLE_LIGHT, 0);
			}
		}
	}

	/* Mirror host-authoritative flashlight state onto every player unit for GL dynamic lights */
	{
		struct data_iterator piter;
		struct player_datum *p;

		data_iterator_new(&piter, player_data);
		while ((p = (struct player_datum *)data_iterator_next(&piter)) != NULL)
		{
			long ps = DATUM_INDEX_TO_ABSOLUTE_INDEX(piter.datum_index);
			struct unit_datum *u;

			if (p->quit_out_of_game || p->unit_index == NONE ||
				!VALID_INDEX(ps, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
				continue;
			u = unit_try_and_get(p->unit_index);
			if (u)
			{
				boolean on = spv3_coop.flashlight_on[ps] != 0;

				u->unit.seat_power[0] = on ? 1.0f : 0.0f;
				u->unit.integrated_light_power = on ? 1.0f : 0.0f;
				SET_FLAG(u->unit.flags, _unit_integrated_light_on_bit, on);
				if (ps == slot && u->unit.integrated_light_battery < 0.5f)
					u->unit.integrated_light_battery = 1.0f;
			}
		}
	}
}

static void spv3_coop_clear_player_slot(long slot)
{
	spv3_coop.slot_player_index[slot] = NONE;
	spv3_coop.player_was_alive[slot] = FALSE;
	spv3_coop.player_died_once[slot] = FALSE;
	spv3_coop.sprint_stamina[slot] = SPV3_MAX_SPRINT_STAMINA_TICKS;
	spv3_coop.ability_mask[slot] = 0;
	spv3_coop.ability_active[slot] = 0;
	spv3_coop.picked_ability[slot] = 0;
	spv3_coop.br_mode[slot] = 0;
	spv3_coop.armor_perm[slot] = spv3_armor_perm_from_rate(opensauce_projectile_incremental_rate);
	spv3_coop.flashlight_on[slot] = 0;
	spv3_coop.last_sent_flashlight_on[slot] = 0;
	spv3_coop.last_sent_ability_active[slot] = 0;
	spv3_coop.player_loadout[slot] = 0;
	spv3_coop.player_loadout_seq[slot] = 0;
	spv3_coop.player_equipped_unit[slot] = NONE;
	spv3_coop.score_kills[slot] = 0;
	spv3_coop.score_assists[slot] = 0;
	spv3_coop.score_deaths[slot] = 0;
	spv3_coop.scores_dirty = TRUE;
	spv3_coop.last_sync_tick = NONE;
}

void spv3_coop_post_hs_tick(void)
{
	struct data_iterator iterator;
	struct player_datum *player;
	boolean host_coop;
	boolean seen[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	long s;
	long living = 0;
	long total = 0;
	long first_living_unit = NONE;
	long player0_unit = NONE;

	if (!spv3_coop.active || main_menu_is_active())
		return;
	if (!player_data || !player_data->valid)
		return;

	host_coop = (game_connection() == _game_connection_network_server && network_coop_active());
	if (!host_coop && game_connection() == _game_connection_network_client)
	{
		if (network_coop_active())
			spv3_coop_client_tick();
		return;
	}

	if (spv3_coop.is_firefight && host_coop)
	{
		long hl;

		/* solo Firefight scripts re-arm deathless_player and hijack the camera */
		if (!cinematic_in_progress())
			cheat.deathless_player = FALSE;
		hs_runtime_port_sleep_script("respawn_player");
		hs_runtime_port_sleep_script("elite_respawn_watch");
		if (!spv3_coop.flood_checked)
		{
			struct scenario *scenario = global_scenario_try_and_get();
			short gi;

			if (scenario && device_groups_data)
			{
				for (gi = 0; gi < MIN(scenario->device_groups.count, (long)device_groups_data->maximum_count); gi++)
				{
					struct spv3_scen_device_group const *dg = (struct spv3_scen_device_group const *)
						tag_block_get_element_with_size(&scenario->device_groups, gi, sizeof(struct spv3_scen_device_group));
					if (dg && _stricmp(dg->name, "map_has_flood") == 0)
					{
						spv3_coop.flood_device_group = gi;
						break;
					}
				}
			}
			spv3_coop.flood_auto_light = (spv3_coop.flood_device_group != NONE &&
				hs_find_script_by_name("engine_room_sauce") != NONE);
			spv3_coop.flood_checked = TRUE;
		}
		hl = hs_runtime_port_scenario_global_get("loadout");
		if (hl >= 1 && hl <= 5)
			spv3_coop.host_loadout = (byte)hl;
	}

	if (host_coop)
	{
		short ci;

		spv3_sync_unit_colors();
		spv3_unlock_fr_power_groups();
		for (ci = 0; ci < SPV3_RESET_CONTROL_SLOTS; ci++)
		{
			long ctrl_idx = spv3_coop.reset_controls[ci].index;
			if (ctrl_idx != NONE && game_time_get() >= spv3_coop.reset_controls[ci].tick)
			{
				if (object_try_and_get_and_verify_type(ctrl_idx, _object_mask_device))
				{
					device_set_actual_position(ctrl_idx, 0.0f);
					device_set_desired_position(ctrl_idx, 0.0f);
				}
				spv3_coop.reset_controls[ci].index = NONE;
			}
		}
	}

	if (spv3_coop.wipe_grace_ticks > 0)
		spv3_coop.wipe_grace_ticks--;

	memset(seen, 0, sizeof(seen));
	data_iterator_new(&iterator, player_data);
	while ((player = (struct player_datum *)data_iterator_next(&iterator)) != NULL)
	{
		long slot = DATUM_INDEX_TO_ABSOLUTE_INDEX(iterator.datum_index);
		struct unit_datum *unit;
		boolean alive;
		boolean was_alive;
		byte abilities = 0;

		if (!VALID_INDEX(slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
			continue;
		if (player->quit_out_of_game)
		{
			if (spv3_coop.slot_player_index[slot] != NONE)
				spv3_coop_clear_player_slot(slot);
			continue;
		}
		seen[slot] = TRUE;
		if (spv3_coop.slot_player_index[slot] != iterator.datum_index)
		{
			if (spv3_coop.slot_player_index[slot] != NONE)
				spv3_coop_clear_player_slot(slot);
			spv3_coop.slot_player_index[slot] = iterator.datum_index;
		}

		total++;
		unit = player->unit_index != NONE ? unit_try_and_get(player->unit_index) : NULL;
		alive = (unit != NULL && !TEST_FLAG(unit->object.damage_flags, _object_dead_bit));
		was_alive = spv3_coop.player_was_alive[slot];

		if (spv3_coop.player_was_alive[slot] && !alive)
		{
			spv3_coop.player_died_once[slot] = TRUE;
			if (spv3_coop.is_firefight && host_coop)
				spv3_coop.player_equipped_unit[slot] = NONE;
		}
		spv3_coop.player_was_alive[slot] = alive;

		if (!alive)
		{
			spv3_coop.ability_mask[slot] = 0;
			spv3_coop.ability_active[slot] = 0;
			if (spv3_coop.is_firefight)
				spv3_coop.picked_ability[slot] = 0;
			spv3_coop.flashlight_on[slot] = 0;
			spv3_coop.sprint_stamina[slot] = SPV3_MAX_SPRINT_STAMINA_TICKS;
			if (spv3_coop.is_firefight && host_coop &&
				spv3_coop.firefight_max_lives > 0 && spv3_coop.firefight_lives <= 0 &&
				player->respawn_timer < 30)
				player->respawn_timer = 30;
			continue;
		}

		if (host_coop && player->local_player_index == NONE && !was_alive &&
			spv3_flood_auto_light_active())
		{
			spv3_coop.flashlight_on[slot] = 1;
		}

		living++;
		if (first_living_unit == NONE)
			first_living_unit = player->unit_index;
		if (slot == 0)
			player0_unit = player->unit_index;

		if (spv3_coop.is_firefight && host_coop &&
			spv3_coop.player_equipped_unit[slot] != player->unit_index)
		{
			if (player->local_player_index == NONE)
			{
				byte chosen = spv3_coop.player_loadout[slot] ? spv3_coop.player_loadout[slot] : spv3_coop.host_loadout;
				if (chosen < 1 || chosen > 5)
					chosen = !cinematic_in_progress() ? 1 : 0;
				if (chosen >= 1 && chosen <= 5)
					spv3_equip_player_loadout(iterator.datum_index, chosen);
			}
			else if (spv3_coop.player_died_once[slot] ||
				(!cinematic_in_progress() && unit->unit.weapon_object_indices[0] == NONE &&
				spv3_coop.host_loadout >= 1))
			{
				byte chosen = spv3_coop.host_loadout >= 1 && spv3_coop.host_loadout <= 5 ?
					spv3_coop.host_loadout : 1;
				spv3_equip_player_loadout(iterator.datum_index, chosen);
			}
			else if (unit->unit.weapon_object_indices[0] != NONE)
			{
				spv3_coop.player_equipped_unit[slot] = player->unit_index;
			}
			unit = unit_try_and_get(player->unit_index);
		}
		/* (a campaign level's loadout, once the host chose: a player its
		script does not arm, and one who comes back without a weapon, is
		given the loadout chosen, theirs or else the host's) */
		else if (!spv3_coop.is_firefight && host_coop && player->local_player_index != 0 &&
			spv3_coop.player_equipped_unit[slot] != player->unit_index &&
			hs_runtime_port_scenario_global_get("loadout_confirmed") == 1)
		{
			if (unit->unit.weapon_object_indices[0] == NONE)
			{
				long host_choice = hs_runtime_port_scenario_global_get("loadout");
				byte chosen;

				if (host_choice < 1 || host_choice > 5)
					host_choice = hs_runtime_port_scenario_global_get("selected_loadout");
				chosen = spv3_coop.player_loadout[slot] ? spv3_coop.player_loadout[slot] :
					(byte)(host_choice >= 1 && host_choice <= 5 ? host_choice : 1);
				if (!spv3_equip_campaign_loadout(iterator.datum_index, chosen))
					spv3_coop.player_equipped_unit[slot] = player->unit_index;
			}
			else
				spv3_coop.player_equipped_unit[slot] = player->unit_index;
			unit = unit_try_and_get(player->unit_index);
		}

		if (host_coop)
		{
			if (player->local_player_index != NONE)
			{
				byte host_perm = spv3_armor_perm_from_rate(opensauce_projectile_incremental_rate);
				spv3_coop.armor_perm[slot] = host_perm;
				spv3_coop.flashlight_on[slot] = unit->unit.seat_power[0] > 0.5f ? 1 : 0;
			}
			else if (spv3_coop.armor_perm[slot] != 0)
			{
				spv3_apply_armor_perm(player->unit_index, spv3_coop.armor_perm[slot]);
			}
		}

		spv3_detect_unit_abilities(unit, spv3_coop.picked_ability[slot], &abilities);
		if (player->local_player_index != NONE && !spv3_coop.is_firefight)
		{
			long fr_idx = hs_runtime_port_scenario_global_get("fr_index");
			if (fr_idx == 0)
				abilities |= (1u << SPV3_ABILITY_VISR_BIT);
			else if (fr_idx == 3)
				abilities |= (1u << SPV3_ABILITY_REGEN_BIT);
		}
		spv3_coop.ability_mask[slot] = abilities;

		/* Remote co-op players: SPV3 HS scripts only drive host player0_global / the_player */
		if (host_coop && player->local_player_index == NONE)
		{
			byte act = spv3_coop.ability_active[slot];
			boolean speed_passive = (abilities & (1u << SPV3_ABILITY_SPEED_BIT)) != 0;
			real target_speed = speed_passive ? 1.15f : 1.0f;
			boolean sprint_on = (act & (1u << SPV3_ABILITY_SPRINT_BIT)) != 0 ||
				(spv3_coop.flashlight_on[slot] && (abilities & (1u << SPV3_ABILITY_SPRINT_BIT)) != 0 &&
				!(abilities & ((1u << SPV3_ABILITY_VISR_BIT) | (1u << SPV3_ABILITY_THERMAL_BIT) |
					(1u << SPV3_ABILITY_REFLEX_BIT) | (1u << SPV3_ABILITY_REGEN_BIT) |
					(1u << SPV3_ABILITY_CAMO_BIT))));

			if (sprint_on && (abilities & (1u << SPV3_ABILITY_SPRINT_BIT)) != 0)
			{
				boolean moving = (spv3_absf(unit->unit.throttle.i) > 0.25f ||
					spv3_absf(unit->unit.throttle.j) > 0.25f);
				if (moving && spv3_coop.sprint_stamina[slot] > 0)
				{
					target_speed = 1.40f;
					spv3_coop.sprint_stamina[slot]--;
					spv3_coop.ability_active[slot] |= (1u << SPV3_ABILITY_SPRINT_BIT);
				}
				else
				{
					if (spv3_coop.sprint_stamina[slot] < SPV3_MAX_SPRINT_STAMINA_TICKS)
						spv3_coop.sprint_stamina[slot]++;
					if (spv3_coop.sprint_stamina[slot] <= 0)
						spv3_coop.ability_active[slot] &= (byte)~(1u << SPV3_ABILITY_SPRINT_BIT);
				}
			}
			else
			{
				spv3_coop.ability_active[slot] &= (byte)~(1u << SPV3_ABILITY_SPRINT_BIT);
				if (spv3_coop.sprint_stamina[slot] < SPV3_MAX_SPRINT_STAMINA_TICKS)
					spv3_coop.sprint_stamina[slot]++;
			}
			player->speed_multiplier = target_speed;

			if ((abilities & (1u << SPV3_ABILITY_REGEN_BIT)) != 0)
			{
				if (unit->object.body_vitality > 0.0f && unit->object.body_vitality < 1.0f)
					unit->object.body_vitality = MIN(1.0f, unit->object.body_vitality + 0.008f);
				if (unit->object.shield_vitality < 1.0f)
					unit->object.shield_vitality = MIN(1.0f, unit->object.shield_vitality + 0.012f);
			}

			if ((act & (1u << SPV3_ABILITY_CAMO_BIT)) != 0 && (abilities & (1u << SPV3_ABILITY_CAMO_BIT)) != 0)
			{
				if (unit->unit.active_camouflage < 0.95f)
					unit->unit.active_camouflage = 1.0f;
			}

			/* Remote player's integrated battery tracks stamina/charge & drives host-authoritative beam */
			unit->unit.integrated_light_battery = (real)spv3_coop.sprint_stamina[slot] /
				(real)SPV3_MAX_SPRINT_STAMINA_TICKS;
			unit->unit.seat_power[0] = spv3_coop.flashlight_on[slot] ? 1.0f : 0.0f;
			unit->unit.integrated_light_power = spv3_coop.flashlight_on[slot] ? 1.0f : 0.0f;
			SET_FLAG(unit->unit.flags, _unit_integrated_light_on_bit, spv3_coop.flashlight_on[slot] != 0);
		}
	}

	for (s = 0; s < HALO_PORT_MAXIMUM_NETWORK_PLAYERS; s++)
	{
		if (!seen[s] && spv3_coop.slot_player_index[s] != NONE)
			spv3_coop_clear_player_slot(s);
	}

	if (host_coop && !spv3_coop.is_firefight && !cinematic_in_progress() &&
		(player0_unit != NONE || first_living_unit != NONE))
	{
		long cur_p0 = hs_runtime_port_scenario_global_get("player0_global");
		struct unit_datum const *p0u = cur_p0 != NONE ? unit_try_and_get(cur_p0) : NULL;

		if (!p0u || TEST_FLAG(p0u->object.damage_flags, _object_dead_bit))
		{
			long target = player0_unit != NONE ? player0_unit : first_living_unit;
			hs_runtime_port_scenario_global_set("player0_global", target);
			if (target == player0_unit)
				spv3_arm_script_flashlight_toggle(target);
			hs_runtime_port_scenario_global_set("fr_update_enabled", 1);
			hs_runtime_port_wake_script("cmt_spv3_player_updater");
		}
	}

	if (spv3_coop.is_firefight && host_coop && (player0_unit != NONE || first_living_unit != NONE))
	{
		long target = player0_unit != NONE ? player0_unit : first_living_unit;

		hs_runtime_port_scenario_global_set("the_player", target);
		if (target != spv3_coop.last_firefight_player_unit)
		{
			spv3_coop.last_firefight_player_unit = target;
			if (target == player0_unit)
				spv3_arm_script_flashlight_toggle(target);
		}
	}

	if (spv3_coop.is_firefight && host_coop && !spv3_coop.wipe_triggered &&
		spv3_coop.wipe_grace_ticks == 0 && total > 0 && living == 0 &&
		spv3_coop.firefight_max_lives > 0 && spv3_coop.firefight_lives <= 0)
	{
		spv3_coop.wipe_triggered = TRUE;
		spv3_coop.last_sync_tick = NONE;
		main_lost_map();
	}
}

boolean spv3_coop_get_local_postprocess(
	real *visr,
	real *visr_flare,
	real *thermal,
	real *reflex,
	real *sprint)
{
	long lp;
	long slot;
	byte act;
	boolean v_on;
	boolean t_on;
	boolean r_on;
	boolean s_on;

	if (!spv3_coop.active || game_connection() != _game_connection_network_client || !network_coop_active())
		return FALSE;

	lp = local_player_get_player_index(0);
	slot = lp != NONE ? DATUM_INDEX_TO_ABSOLUTE_INDEX(lp) : NONE;
	act = VALID_INDEX(slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS) ? spv3_coop.ability_active[slot] : 0;

	v_on = (act & (1u << SPV3_ABILITY_VISR_BIT)) != 0;
	t_on = (act & (1u << SPV3_ABILITY_THERMAL_BIT)) != 0;
	r_on = (act & (1u << SPV3_ABILITY_REFLEX_BIT)) != 0;
	s_on = (act & (1u << SPV3_ABILITY_SPRINT_BIT)) != 0;

	if (v_on && !spv3_coop.prev_pp_visr_on)
	{
		spv3_coop.local_pp_flare = 1.0f;
		spv3_play_local_sound("cmt\\sounds\\sfx\\powerups\\armor_module\\fx\\armor_module_visr_on");
	}
	else if (!v_on && spv3_coop.prev_pp_visr_on)
	{
		spv3_play_local_sound("cmt\\sounds\\sfx\\powerups\\armor_module\\fx\\armor_module_visr_off");
	}
	spv3_coop.prev_pp_visr_on = v_on;

	spv3_coop.local_pp_visr = spv3_ramp(spv3_coop.local_pp_visr, v_on ? 1.0f : 0.0f, 0.20f, 0.08f);
	spv3_coop.local_pp_flare = spv3_ramp(spv3_coop.local_pp_flare, 0.0f, 0.0f, 0.06f);
	spv3_coop.local_pp_thermal = spv3_ramp(spv3_coop.local_pp_thermal, t_on ? 1.0f : 0.0f, 0.20f, 0.08f);
	spv3_coop.local_pp_reflex = spv3_ramp(spv3_coop.local_pp_reflex, r_on ? 1.0f : 0.0f, 0.20f, 0.08f);
	spv3_coop.local_pp_sprint = spv3_ramp(spv3_coop.local_pp_sprint, s_on ? 1.0f : 0.0f, 0.15f, 0.10f);

	if (visr)
		*visr = spv3_coop.local_pp_visr;
	if (visr_flare)
		*visr_flare = spv3_coop.local_pp_flare;
	if (thermal)
		*thermal = spv3_coop.local_pp_thermal;
	if (reflex)
		*reflex = spv3_coop.local_pp_reflex;
	if (sprint)
		*sprint = spv3_coop.local_pp_sprint;
	return TRUE;
}

boolean spv3_coop_player_may_respawn(long player_index)
{
	(void)player_index;
	if (!spv3_coop.active || !spv3_coop.is_firefight)
		return TRUE;
	if (game_connection() != _game_connection_network_server || !network_coop_active())
		return TRUE;
	if (spv3_coop.wipe_triggered)
		return FALSE;
	if (spv3_coop.firefight_max_lives <= 0)
		return TRUE;
	return spv3_coop.firefight_lives > 0;
}

void spv3_coop_note_player_respawned(long player_index)
{
	(void)player_index;
	if (!spv3_coop.active || !spv3_coop.is_firefight)
		return;
	if (game_connection() != _game_connection_network_server || !network_coop_active())
		return;
	if (spv3_coop.firefight_max_lives > 0 && spv3_coop.firefight_lives > 0)
	{
		spv3_coop.firefight_lives--;
		spv3_coop.last_sync_tick = NONE;
	}
}

boolean spv3_coop_handle_lost_map(void)
{
	if (!spv3_coop.active || !spv3_coop.is_firefight)
		return FALSE;
	if (game_connection() != _game_connection_network_server || !network_coop_active())
		return FALSE;

	if (spv3_coop.firefight_max_lives > 0 &&
		(spv3_coop.firefight_lives <= 0 || spv3_coop.wipe_triggered))
	{
		spv3_coop.wipe_triggered = TRUE;
		spv3_coop.last_sync_tick = NONE;
		network_game_server_port_cooperative_won(NULL);
		return TRUE;
	}

	/* leave grace at 0 so an immediate 0-lives wipe still triggers the banner */
	spv3_coop.wipe_triggered = FALSE;
	spv3_coop.wipe_grace_ticks = 0;
	players_respawn_at_checkpoint();
	if (players_are_all_dead())
		main_lost_map();
	return TRUE;
}

boolean spv3_coop_suppress_dead_camera(void)
{
	return spv3_coop.active && spv3_coop.is_firefight && network_coop_active();
}

boolean spv3_coop_fast_spawn(void)
{
	return spv3_coop.active && spv3_coop.is_firefight && network_coop_active();
}

void spv3_coop_host_note_loadout_ui_opened(char const *widget_name)
{
	if (!spv3_coop.active || !widget_name || !spv3_stristr(widget_name, "loadout") ||
		game_connection() != _game_connection_network_server || !network_coop_active())
		return;
	strncpy(spv3_coop.loadout_ui_widget, widget_name, sizeof(spv3_coop.loadout_ui_widget) - 1);
	spv3_coop.loadout_ui_widget[sizeof(spv3_coop.loadout_ui_widget) - 1] = 0;
	if (++spv3_coop.loadout_ui_seq == 0)
		spv3_coop.loadout_ui_seq = 1;
}

boolean spv3_coop_client_handle_widget_script(char const *script_name)
{
	long lp;
	byte slot;

	if (!spv3_coop.active || !script_name)
		return FALSE;

	if (_stricmp(script_name, "cmt_extras_checkpoint") == 0)
	{
		if (game_connection() != _game_connection_network_client)
		{
			main_save_map_nonsafe();
			hud_print_message(0, L"Checkpoint Created");
		}
		return TRUE;
	}

	/* (Firefight's loadout and a campaign level's: the host gives it) */
	if (game_connection() != _game_connection_network_client || !network_coop_active())
		return FALSE;
	if (strlen(script_name) != 11 || _strnicmp(script_name, "setloadout", 10) != 0 ||
		script_name[10] < '1' || script_name[10] > '5')
		return FALSE;

	lp = local_player_get_player_index(0);
	slot = lp != NONE ? (byte)DATUM_INDEX_TO_ABSOLUTE_INDEX(lp) : 0;
	spv3_send_request(slot, SPV3_REQ_LOADOUT, (byte)(script_name[10] - '0'));
	return TRUE;
}

void spv3_coop_hud_draw(short local_player_index)
{
	long font_index;
	struct font_header *font;
	real_argb_color color = { 1.0f, 0.85f, 0.93f, 1.0f };
	rectangle2d bounds;
	short height;
	wchar_t text[64];

	(void)local_player_index;
	if (!spv3_coop.active || !spv3_coop.is_firefight || !network_coop_active() ||
		ui_widgets_active() || cinematic_in_progress())
		return;
	font_index = hud_get_font_index();
	if (font_index == NONE)
		return;
	font = font_definition_get(font_index);
	height = (short)(font->ascending_height + font->descending_height);

	if (spv3_coop.wipe_triggered)
	{
		usnprintf(text, NUMBEROF(text) - 1, L"FIREFIGHT: GAME OVER");
		color.red = 1.0f; color.green = 0.25f; color.blue = 0.25f;
	}
	else if (spv3_coop.firefight_max_lives <= 0)
	{
		usnprintf(text, NUMBEROF(text) - 1, L"FIREFIGHT LIVES: UNLIMITED");
		color.red = 0.72f; color.green = 0.94f; color.blue = 1.0f;
	}
	else if (spv3_coop.firefight_lives > 0)
	{
		usnprintf(text, NUMBEROF(text) - 1, L"FIREFIGHT LIVES: %ld", spv3_coop.firefight_lives);
		if (spv3_coop.firefight_lives <= 2)
		{
			color.red = 1.0f; color.green = 0.72f; color.blue = 0.30f;
		}
	}
	else
	{
		usnprintf(text, NUMBEROF(text) - 1, spv3_coop.wipe_triggered ?
			L"FIREFIGHT OVER: NO LIVES LEFT" : L"FIREFIGHT: NO LIVES LEFT");
		color.red = 1.0f; color.green = 0.35f; color.blue = 0.35f;
	}
	text[NUMBEROF(text) - 1] = 0;

	{
		rectangle2d wb = render.camera.window_bounds;
		rectangle2d vp = render.camera.viewport_bounds;
		float win_w = (float)(wb.x1 - wb.x0);
		float win_h = (float)(wb.y1 - wb.y0);
		real hud_dx = 0.0f;
		real hud_dy = 0.0f;

		spv3_hud_top_corner_offset_compute(0, &wb, &vp, 1.0f, &hud_dx, &hud_dy);
		bounds = wb;
		bounds.x0 = (short)(wb.x0 + (short)(win_w * 0.042f) + (short)hud_dx);
		bounds.y0 = (short)(wb.y0 + (short)(win_h * 0.148f) + (short)hud_dy);
		if (bounds.x0 < vp.x0 + 4)
			bounds.x0 = (short)(vp.x0 + 4);
		if (bounds.y0 < vp.y0 + 4)
			bounds.y0 = (short)(vp.y0 + 4);
		bounds.y1 = (short)(bounds.y0 + height + 8);
	}
	draw_string_set_draw_mode(font_index, NONE, 0, 0, &color);
	rasterizer_text_set_scale(1.0f, 0.0f, 0.0f);
	rasterizer_draw_unicode_string(&bounds, NULL, NULL, 0, text);
}

static long spv3_hud_top_corner_depth = 0;
static long spv3_hud_zoomed_depth = 0;

void spv3_hud_top_corner_scope_begin(void)
{
	spv3_hud_top_corner_depth++;
}

void spv3_hud_top_corner_scope_end(void)
{
	if (spv3_hud_top_corner_depth > 0)
		spv3_hud_top_corner_depth--;
}

void spv3_hud_zoomed_scope_begin(void)
{
	spv3_hud_zoomed_depth++;
}

void spv3_hud_zoomed_scope_end(void)
{
	if (spv3_hud_zoomed_depth > 0)
		spv3_hud_zoomed_depth--;
}

void spv3_hud_top_corner_offset_compute(
	short corner,
	rectangle2d const *window,
	rectangle2d const *viewport,
	real scale,
	real *out_dx,
	real *out_dy)
{
	short top_gap;
	short side_gap;
	short lift_y;
	short out_x;

	if (out_dx)
		*out_dx = 0.0f;
	if (out_dy)
		*out_dy = 0.0f;
	if (!window || !viewport || !out_dx || !out_dy || (corner != 0 && corner != 1))
		return;

	top_gap = (short)(window->y0 - viewport->y0);
	lift_y = top_gap > 6 ? (short)MIN(28, (int)(top_gap - 6)) : 0;
	side_gap = (corner == 0) ? (short)(window->x0 - viewport->x0) : (short)(viewport->x1 - window->x1);
	out_x = side_gap > 8 ? (short)MIN(14, (int)(side_gap - 8)) : 0;
	*out_dx = (corner == 0 ? -(real)out_x : (real)out_x) * scale;
	*out_dy = -(real)lift_y * scale;
}

boolean spv3_hud_top_corner_adjust(
	short corner,
	rectangle2d const *window,
	rectangle2d const *viewport,
	real scale,
	real *out_dx,
	real *out_dy)
{
	if (out_dx)
		*out_dx = 0.0f;
	if (out_dy)
		*out_dy = 0.0f;
	if (spv3_hud_top_corner_depth <= 0 || spv3_hud_zoomed_depth > 0)
		return FALSE;
	if (!launchpad_is_spv3_theme_active() || !custom_edition_cache_spv3_loaded() || mcc_cache_tags_loaded())
		return FALSE;
	spv3_hud_top_corner_offset_compute(corner, window, viewport, scale, out_dx, out_dy);
	return (*out_dx != 0.0f || *out_dy != 0.0f);
}

void spv3_coop_host_tick(void)
{
	struct
	{
		struct distributed_message_header header;
		struct distributed_spv3_coop_state state;
	} message;
	long now = game_time_get();
	short bsp_idx = global_structure_bsp_index_get();
	short lm_idx;
	short sky_idx;
	boolean dirty;
	short max_chunks = 1;
	short chunk;

	if (!spv3_coop.active || game_connection() != _game_connection_network_server || !network_coop_active())
		return;

	lm_idx = opensauce_bsp_sets_get_lightmap_index(bsp_idx);
	sky_idx = opensauce_bsp_sets_get_sky_index(bsp_idx);
	dirty = (spv3_coop.last_sync_tick == NONE ||
		spv3_coop.scores_dirty ||
		spv3_coop.last_sent_bsp != bsp_idx ||
		spv3_coop.last_sent_lm != lm_idx ||
		spv3_coop.last_sent_sky != sky_idx ||
		spv3_coop.last_sent_lives != (short)spv3_coop.firefight_lives ||
		spv3_coop.last_sent_wipe != spv3_coop.wipe_triggered ||
		spv3_coop.last_sent_loadout_seq != spv3_coop.loadout_ui_seq ||
		spv3_coop.last_sent_host_loadout != spv3_coop.host_loadout ||
		memcmp(spv3_coop.last_sent_flashlight_on, spv3_coop.flashlight_on, sizeof(spv3_coop.flashlight_on)) != 0 ||
		memcmp(spv3_coop.last_sent_ability_active, spv3_coop.ability_active, sizeof(spv3_coop.ability_active)) != 0 ||
		now - spv3_coop.last_sync_tick >= SPV3_SYNC_INTERVAL_TICKS);
	if (!dirty)
		return;

	if (player_data)
	{
		struct data_iterator iterator;
		struct player_datum const *player;
		data_iterator_new(&iterator, player_data);
		while ((player = (struct player_datum const *)data_iterator_next(&iterator)) != NULL)
		{
			long slot = DATUM_INDEX_TO_ABSOLUTE_INDEX(iterator.datum_index);
			if (!player->quit_out_of_game && VALID_INDEX(slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
			{
				short needed = (short)((slot / SPV3_COOP_MAX_PLAYERS) + 1);
				if (needed > max_chunks)
					max_chunks = needed;
			}
		}
		if (max_chunks > (short)(HALO_PORT_MAXIMUM_NETWORK_PLAYERS / SPV3_COOP_MAX_PLAYERS))
			max_chunks = (short)(HALO_PORT_MAXIMUM_NETWORK_PLAYERS / SPV3_COOP_MAX_PLAYERS);
	}

	spv3_coop.scores_dirty = FALSE;
	spv3_coop.last_sync_tick = now;
	spv3_coop.last_sent_bsp = bsp_idx;
	spv3_coop.last_sent_lm = lm_idx;
	spv3_coop.last_sent_sky = sky_idx;
	spv3_coop.last_sent_lives = (short)spv3_coop.firefight_lives;
	spv3_coop.last_sent_wipe = spv3_coop.wipe_triggered;
	spv3_coop.last_sent_loadout_seq = spv3_coop.loadout_ui_seq;
	spv3_coop.last_sent_host_loadout = spv3_coop.host_loadout;
	csmemcpy(spv3_coop.last_sent_flashlight_on, spv3_coop.flashlight_on, sizeof(spv3_coop.last_sent_flashlight_on));
	csmemcpy(spv3_coop.last_sent_ability_active, spv3_coop.ability_active, sizeof(spv3_coop.last_sent_ability_active));

	for (chunk = 0; chunk < max_chunks; chunk++)
	{
		short base = (short)(chunk * SPV3_COOP_MAX_PLAYERS);

		csmemset(&message, 0, sizeof(message));
		message.state.version = SPV3_COOP_SYNC_VERSION;
		message.state.is_firefight = spv3_coop.is_firefight ? 1 : 0;
		message.state.firefight_wipe = spv3_coop.wipe_triggered ? 1 : 0;
		message.state.flags = (byte)(chunk & 0x07);
		message.state.firefight_lives = spv3_coop.firefight_max_lives > 0 ?
			(short)PIN(spv3_coop.firefight_lives, 0, 32767) : -1;
		message.state.firefight_max_lives = (short)PIN(spv3_coop.firefight_max_lives, 0, 32767);
		message.state.bsp_index = bsp_idx;
		message.state.bsp_lightmap_index = lm_idx;
		message.state.bsp_sky_set_index = sky_idx;
		message.state.loadout_ui_seq = spv3_coop.loadout_ui_seq;
		message.state.host_loadout = spv3_coop.host_loadout;
		csmemcpy(message.state.loadout_ui_widget, spv3_coop.loadout_ui_widget, sizeof(message.state.loadout_ui_widget));
		message.state.gravity = global_gravity;
		csmemcpy(message.state.ability_mask, &spv3_coop.ability_mask[base], sizeof(message.state.ability_mask));
		csmemcpy(message.state.ability_active, &spv3_coop.ability_active[base], sizeof(message.state.ability_active));
		csmemcpy(message.state.br_mode, &spv3_coop.br_mode[base], sizeof(message.state.br_mode));
		csmemcpy(message.state.armor_perm, &spv3_coop.armor_perm[base], sizeof(message.state.armor_perm));
		csmemcpy(message.state.flashlight_on, &spv3_coop.flashlight_on[base], sizeof(message.state.flashlight_on));
		csmemcpy(message.state.score_kills, &spv3_coop.score_kills[base], sizeof(message.state.score_kills));
		csmemcpy(message.state.score_assists, &spv3_coop.score_assists[base], sizeof(message.state.score_assists));
		csmemcpy(message.state.score_deaths, &spv3_coop.score_deaths[base], sizeof(message.state.score_deaths));
		distributed_send(&message, _distributed_message_spv3_coop, 1, sizeof(message), _distributed_to_clients);
	}
}

word spv3_coop_entry_size(void)
{
	return (word)sizeof(struct distributed_spv3_coop_state);
}

void spv3_coop_handle_message(void const *entries, short count)
{
	struct distributed_spv3_coop_state state;
	short base;

	if (!spv3_coop.active || !entries || count < 1 ||
		game_connection() != _game_connection_network_client || !network_coop_active())
		return;
	csmemcpy(&state, entries, sizeof(state));
	if (state.version != SPV3_COOP_SYNC_VERSION)
		return;
	base = (short)((state.flags & 0x07) * SPV3_COOP_MAX_PLAYERS);
	if (base < 0 || base + SPV3_COOP_MAX_PLAYERS > HALO_PORT_MAXIMUM_NETWORK_PLAYERS)
		return;

	spv3_coop.is_firefight = state.is_firefight != 0;
	spv3_coop.wipe_triggered = state.firefight_wipe != 0;
	spv3_coop.firefight_max_lives = state.firefight_max_lives;
	spv3_coop.firefight_lives = state.firefight_lives;
	spv3_coop.host_loadout = state.host_loadout;

	if (distributed_real_valid(state.gravity) && state.gravity > 0.0001f && state.gravity < 1.0f)
		global_gravity = state.gravity;

	if (state.bsp_index >= 0)
		opensauce_bsp_sets_apply_indices(state.bsp_index, state.bsp_lightmap_index, state.bsp_sky_set_index);

	if (state.loadout_ui_seq != 0 &&
		state.loadout_ui_seq != spv3_coop.client_seen_loadout_seq && !ui_widgets_active())
	{
		state.loadout_ui_widget[sizeof(state.loadout_ui_widget) - 1] = 0;
		spv3_coop.client_seen_loadout_seq = state.loadout_ui_seq;
		opensauce_open_scripted_ui_widget(state.loadout_ui_widget[0] ? state.loadout_ui_widget : "loadout_f");
	}

	csmemcpy(&spv3_coop.ability_mask[base], state.ability_mask, sizeof(state.ability_mask));
	csmemcpy(&spv3_coop.ability_active[base], state.ability_active, sizeof(state.ability_active));
	csmemcpy(&spv3_coop.br_mode[base], state.br_mode, sizeof(state.br_mode));
	csmemcpy(&spv3_coop.armor_perm[base], state.armor_perm, sizeof(state.armor_perm));
	csmemcpy(&spv3_coop.flashlight_on[base], state.flashlight_on, sizeof(state.flashlight_on));
	csmemcpy(&spv3_coop.score_kills[base], state.score_kills, sizeof(state.score_kills));
	csmemcpy(&spv3_coop.score_assists[base], state.score_assists, sizeof(state.score_assists));
	csmemcpy(&spv3_coop.score_deaths[base], state.score_deaths, sizeof(state.score_deaths));
}

word spv3_coop_request_entry_size(void)
{
	return (word)sizeof(struct distributed_spv3_coop_request);
}

void spv3_coop_handle_request(long machine_index, void const *entries, short count)
{
	struct distributed_spv3_coop_request req;
	long const *plist;
	short m;
	long matched_player = NONE;
	struct player_datum const *player;

	if (!spv3_coop.active || !entries || count < 1 ||
		game_connection() != _game_connection_network_server || !network_coop_active())
		return;
	csmemcpy(&req, entries, sizeof(req));
	if (req.version != SPV3_COOP_SYNC_VERSION ||
		!VALID_INDEX(req.player_slot, HALO_PORT_MAXIMUM_NETWORK_PLAYERS))
		return;

	plist = machine_get_player_list(machine_index);
	if (!plist)
		return;
	for (m = 0; m < MAXIMUM_LOCAL_PLAYERS; m++)
	{
		long pi = plist[m];
		if (pi != NONE && (byte)DATUM_INDEX_TO_ABSOLUTE_INDEX(pi) == req.player_slot)
		{
			matched_player = pi;
			break;
		}
	}
	if (matched_player == NONE)
		return;
	player = player_try_and_get(matched_player);

	if (req.kind == SPV3_REQ_LOADOUT)
	{
		if (req.param < 1 || req.param > 5)
			return;
		spv3_coop.player_loadout[req.player_slot] = req.param;
		/* (a campaign level's loadout: its starting profile, now) */
		if (!spv3_coop.is_firefight)
			spv3_equip_campaign_loadout(matched_player, req.param);
		else if (spv3_coop.loadout_ui_seq != 0 &&
			spv3_coop.player_loadout_seq[req.player_slot] != spv3_coop.loadout_ui_seq &&
			player && player->unit_index != NONE)
		{
			spv3_coop.player_loadout_seq[req.player_slot] = spv3_coop.loadout_ui_seq;
			spv3_equip_player_loadout(matched_player, req.param);
		}
	}
	else if (req.kind == SPV3_REQ_TOGGLE_BR)
	{
		spv3_coop.br_mode[req.player_slot] = (byte)(req.param & 0x0Fu);
		spv3_coop.last_sync_tick = NONE;
	}
	else if (req.kind == SPV3_REQ_ARMOR_PERM)
	{
		if (req.param < SPV3_PERM_COUNT)
		{
			spv3_coop.armor_perm[req.player_slot] = req.param;
			if (player && player->unit_index != NONE)
				spv3_apply_armor_perm(player->unit_index, req.param);
		}
	}
	else if (req.kind == SPV3_REQ_TOGGLE_LIGHT)
	{
		byte mask = spv3_coop.ability_mask[req.player_slot];
		byte primary_bit = spv3_primary_ability_bit(mask);

		if (primary_bit == SPV3_ABILITY_REGEN_BIT || primary_bit == 0xFF)
		{
			spv3_coop.flashlight_on[req.player_slot] = spv3_coop.flashlight_on[req.player_slot] ? 0 : 1;
		}
		else
		{
			boolean now_on = (spv3_coop.ability_active[req.player_slot] & (1u << primary_bit)) == 0;
			if (now_on)
				spv3_coop.ability_active[req.player_slot] |= (byte)(1u << primary_bit);
			else
				spv3_coop.ability_active[req.player_slot] &= (byte)~(1u << primary_bit);

			if (primary_bit == SPV3_ABILITY_VISR_BIT)
			{
				if (now_on)
					spv3_coop.flashlight_on[req.player_slot] = 0;
				else if (spv3_flood_auto_light_active())
					spv3_coop.flashlight_on[req.player_slot] = 1;
			}
		}
		spv3_coop.last_sync_tick = NONE;
	}
}

int spv3_visr_classify_raw(
	short object_type,
	short object_team,
	boolean is_dead,
	boolean is_local_unit,
	boolean has_occupant,
	int occupant_class,
	int parent_class,
	short local_team)
{
	if (is_local_unit)
		return 0;

	switch (object_type)
	{
	case _object_type_biped:
		if (is_dead)
			return 0;
		if (object_team == NONE)
			return 3;
		return game_team_is_enemy(local_team, object_team) ? 2 : 1;

	case _object_type_vehicle:
		if (has_occupant && occupant_class > 0)
			return occupant_class;
		return 3;

	case _object_type_weapon:
	case _object_type_equipment:
		if (parent_class >= 0)
			return parent_class;
		return 3;

	case _object_type_control:
		return 4;

	default:
		return 0;
	}
}

static int spv3_visr_classify_object_depth(long object_index, int depth)
{
	struct object_datum const *obj;
	long lp_slot;
	long local_unit = NONE;
	short local_team = _game_team_player;
	boolean is_local = FALSE;
	boolean is_dead;
	boolean has_occupant = FALSE;
	int occupant_class = 0;
	int parent_class = -1;

	if (object_index == NONE)
		return 0;
	obj = object_try_and_get(object_index);
	if (!obj)
		return 0;

	lp_slot = local_player_get_player_index(0);
	if (lp_slot != NONE)
	{
		struct player_datum const *p = player_get(lp_slot);
		if (p)
		{
			local_unit = p->unit_index;
			local_team = p->team_index;
		}
	}
	is_local = (local_unit != NONE && object_index == local_unit);
	is_dead = TEST_FLAG(obj->object.damage_flags, _object_dead_bit) != 0;

	if (obj->object.type == _object_type_vehicle)
	{
		struct unit_datum const *u = (struct unit_datum const *)obj;
		if (u->unit.driver_object_index != NONE)
		{
			has_occupant = TRUE;
			if (depth == 0)
				occupant_class = spv3_visr_classify_object_depth(u->unit.driver_object_index, 1);
		}
		else if (u->unit.gunner_object_index != NONE)
		{
			has_occupant = TRUE;
			if (depth == 0)
				occupant_class = spv3_visr_classify_object_depth(u->unit.gunner_object_index, 1);
		}
		else if (obj->object.owner_team_index != NONE)
		{
			has_occupant = TRUE;
			occupant_class = game_team_is_enemy(local_team, obj->object.owner_team_index) ? 2 : 1;
		}
	}
	else if ((obj->object.type == _object_type_weapon || obj->object.type == _object_type_equipment) &&
		obj->object.parent_object_index != NONE && depth == 0)
	{
		parent_class = spv3_visr_classify_object_depth(obj->object.parent_object_index, 1);
	}

	return spv3_visr_classify_raw(
		obj->object.type,
		obj->object.owner_team_index,
		is_dead,
		is_local,
		has_occupant,
		occupant_class,
		parent_class,
		local_team);
}

int spv3_visr_classify_object(long object_index)
{
	return spv3_visr_classify_object_depth(object_index, 0);
}
