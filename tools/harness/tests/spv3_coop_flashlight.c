#include "harness.h"
#include <ctype.h>
#include <math.h>
#include <stdint.h>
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

typedef unsigned short word;
#define SET_FLAG(flags, bit, val) do { if (val) (flags) |= (unsigned long)FLAG(bit); else (flags) &= ~(unsigned long)FLAG(bit); } while (0)
#define VALID_INDEX(i, n) ((i) >= 0 && (i) < (n))
#define PIN(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))
#define csmemcpy memcpy
#define csmemset memset

enum
{
	HALO_PORT_MAXIMUM_NETWORK_PLAYERS = 16,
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
	SPV3_PERM_COUNT = 5,
	MAXIMUM_LOCAL_PLAYERS = 4,
	_game_connection_network_server = 2,
	_object_dead_bit = 2,
	_unit_integrated_light_on_bit = 19,
	_unit_desired_integrated_light_on_bit = 28,
	_unit_desired_integrated_light_off_bit = 29,
};

struct object_datum
{
	struct
	{
		long parent_object_index;
		unsigned long damage_flags;
		real shield_vitality;
		real body_vitality;
		boolean force_shield_update;
		real_vector3d translational_velocity;
	} object;
};

struct unit_datum
{
	struct
	{
		long parent_object_index;
		unsigned long damage_flags;
		real shield_vitality;
		real body_vitality;
		boolean force_shield_update;
		real_vector3d translational_velocity;
	} object;
	struct
	{
		unsigned long flags;
		real seat_power[2];
		real integrated_light_battery;
		real integrated_light_power;
		real active_camouflage;
	} unit;
};

struct player_datum
{
	long unit_index;
};

struct distributed_spv3_coop_request
{
	byte version;
	byte player_slot;
	byte kind;
	byte param;
};

static struct unit_datum test_unit;
static struct player_datum test_player;
static long test_player_list[MAXIMUM_LOCAL_PLAYERS];
static boolean test_device_groups_storage = TRUE;
static void *device_groups_data = &test_device_groups_storage;
static real test_flood_value = 0.0f;
static short test_connection = _game_connection_network_server;
static boolean test_coop_active = TRUE;

static struct
{
	boolean active;
	boolean is_firefight;
	byte ability_mask[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte ability_active[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte br_mode[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte armor_perm[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte flashlight_on[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte player_loadout[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte player_loadout_seq[HALO_PORT_MAXIMUM_NETWORK_PLAYERS];
	byte loadout_ui_seq;
	long last_sync_tick;
	short flood_device_group;
	boolean flood_checked;
	boolean flood_auto_light;
} spv3_coop;

union opensauce_hs_arg
{
	long long_value;
	real real_value;
	short short_value;
	unsigned short unsigned_short_value;
	boolean boolean_value;
	char const *string_value;
};

union opensauce_real_long
{
	real real_value;
	long long_value;
};

static union opensauce_hs_arg test_args[4];
static long test_return_value = 0;

static void *hs_macro_function_evaluate(short fn, long thread, boolean init)
{
	(void)fn; (void)thread; (void)init;
	return test_args;
}

static void hs_return(long thread, long val)
{
	(void)thread;
	test_return_value = val;
}

static long opensauce_real_to_hs(real v)
{
	union opensauce_real_long u;
	u.real_value = v;
	return u.long_value;
}

static real hs_to_real(long v)
{
	union opensauce_real_long u;
	u.long_value = v;
	return u.real_value;
}

static int opensauce_stricmp(char const *a, char const *b)
{
	return _stricmp(a, b);
}

static struct object_datum *object_try_and_get(long idx)
{
	return idx == 1 ? (struct object_datum *)&test_unit : NULL;
}

static struct unit_datum *unit_try_and_get(long idx)
{
	return idx == 1 ? &test_unit : NULL;
}

static struct player_datum const *player_try_and_get(long idx)
{
	return (idx & 0xFFFF) < HALO_PORT_MAXIMUM_NETWORK_PLAYERS ? &test_player : NULL;
}

static long *machine_get_player_list(long machine_index)
{
	return machine_index == 0 ? test_player_list : NULL;
}

static short game_connection(void) { return test_connection; }
static boolean network_coop_active(void) { return test_coop_active; }
static real device_group_get_value(short idx) { (void)idx; return test_flood_value; }
static void spv3_equip_player_loadout(long player_index, byte loadout) { (void)player_index; (void)loadout; }
static boolean spv3_equip_campaign_loadout(long player_index, byte loadout) { (void)player_index; (void)loadout; return FALSE; }
static void spv3_apply_armor_perm(long unit_index, byte perm) { (void)unit_index; (void)perm; }

#include "under_test.inc"

int main(int argc, char **argv)
{
	char const *case_name = argc > 1 ? argv[1] : "";
	CHECK(argc == 2, "case required");

	CASE("opensauce-real-keys")
	{
		memset(&test_unit, 0, sizeof(test_unit));
		test_unit.unit.seat_power[0] = 0.75f;
		test_unit.unit.seat_power[1] = 0.25f;
		test_unit.unit.integrated_light_battery = 0.65f;
		test_unit.unit.integrated_light_power = 0.90f;
		test_unit.unit.active_camouflage = 0.40f;

		test_args[0].long_value = 1;
		test_args[1].string_value = "integrated_light_toggle_power";
		opensauce_hs_unit_data_get_real_evaluate(0, 0, TRUE);
		CHECK(fabsf(hs_to_real(test_return_value) - 0.65f) < 1e-5f, "integrated_light_toggle_power get failed");

		test_args[1].string_value = "driver_power";
		opensauce_hs_unit_data_get_real_evaluate(0, 0, TRUE);
		CHECK(fabsf(hs_to_real(test_return_value) - 0.75f) < 1e-5f, "driver_power get failed");

		test_args[1].string_value = "gunner_power";
		opensauce_hs_unit_data_get_real_evaluate(0, 0, TRUE);
		CHECK(fabsf(hs_to_real(test_return_value) - 0.25f) < 1e-5f, "gunner_power get failed");

		test_args[1].string_value = "integrated_light_power";
		opensauce_hs_unit_data_get_real_evaluate(0, 0, TRUE);
		CHECK(fabsf(hs_to_real(test_return_value) - 0.90f) < 1e-5f, "integrated_light_power get failed");

		test_args[1].string_value = "camo_power";
		opensauce_hs_unit_data_get_real_evaluate(0, 0, TRUE);
		CHECK(fabsf(hs_to_real(test_return_value) - 0.40f) < 1e-5f, "camo_power get failed");

		test_args[1].string_value = "camo_power";
		test_args[2].real_value = 4.0f;
		opensauce_hs_unit_data_set_real_evaluate(0, 0, TRUE);
		CHECK(fabsf(test_unit.unit.active_camouflage - 4.0f) < 1e-5f, "camo_power set >1 failed");

		test_args[2].real_value = -0.5f;
		opensauce_hs_unit_data_set_real_evaluate(0, 0, TRUE);
		CHECK(test_unit.unit.active_camouflage == 0.0f, "camo_power negative clamp failed");

		test_args[1].string_value = "current_health";
		test_args[2].string_value = "";
		test_args[3].real_value = 0.35f;
		opensauce_hs_object_data_set_real_evaluate(0, 0, TRUE);
		CHECK(fabsf(test_unit.object.body_vitality - 0.35f) < 1e-5f, "current_health set failed");

		test_args[1].string_value = "transitional_velocity";
		test_args[2].string_value = "z";
		test_args[3].real_value = 1.25f;
		opensauce_hs_object_data_set_real_evaluate(0, 0, TRUE);
		CHECK(fabsf(test_unit.object.translational_velocity.k - 1.25f) < 1e-5f, "velocity z set failed");
		return 0;
	}

	CASE("coop-light-toggle-and-arm")
	{
		struct distributed_spv3_coop_request req;
		int i;

		memset(&spv3_coop, 0, sizeof(spv3_coop));
		memset(&test_unit, 0, sizeof(test_unit));
		for (i = 0; i < MAXIMUM_LOCAL_PLAYERS; i++)
			test_player_list[i] = NONE;
		test_player_list[0] = 0x80010002L; /* slot 2 */
		test_player.unit_index = 1;
		test_unit.object.parent_object_index = NONE;

		spv3_coop.active = TRUE;
		spv3_coop.is_firefight = TRUE;

		/* Arming helper arms on-foot living units & refills low battery */
		test_unit.unit.integrated_light_battery = 0.1f;
		test_unit.unit.flags = FLAG(_unit_desired_integrated_light_on_bit);
		spv3_arm_script_flashlight_toggle(1);
		CHECK(TEST_FLAG(test_unit.unit.flags, _unit_integrated_light_on_bit), "unit light not armed");
		CHECK(!TEST_FLAG(test_unit.unit.flags, _unit_desired_integrated_light_on_bit), "desired on bit not cleared");
		CHECK(test_unit.unit.integrated_light_battery >= 0.5f, "battery not refilled");

		/* Seated unit is skipped by arm helper */
		test_unit.unit.flags = 0;
		test_unit.object.parent_object_index = 99;
		spv3_arm_script_flashlight_toggle(1);
		CHECK(!TEST_FLAG(test_unit.unit.flags, _unit_integrated_light_on_bit), "seated unit should not arm");
		test_unit.object.parent_object_index = NONE;

		/* No ability: toggles flashlight_on 0 -> 1 -> 0 */
		req.version = SPV3_COOP_SYNC_VERSION;
		req.player_slot = 2;
		req.kind = SPV3_REQ_TOGGLE_LIGHT;
		req.param = 0;
		spv3_coop.ability_mask[2] = 0;
		spv3_coop.flashlight_on[2] = 0;
		spv3_coop_handle_request(0, &req, 1);
		CHECK(spv3_coop.flashlight_on[2] == 1, "no-ability light failed to turn ON");
		spv3_coop_handle_request(0, &req, 1);
		CHECK(spv3_coop.flashlight_on[2] == 0, "no-ability light failed to turn OFF");

		/* Passive Regen: primary is Regen, flashlight still toggles independently without activating Regen bit */
		spv3_coop.ability_mask[2] = (byte)(1u << SPV3_ABILITY_REGEN_BIT);
		CHECK(spv3_mask_uses_flashlight_toggle(spv3_coop.ability_mask[2]), "regen should keep flashlight toggle");
		spv3_coop_handle_request(0, &req, 1);
		CHECK(spv3_coop.flashlight_on[2] == 1, "regen light failed to turn ON");
		CHECK((spv3_coop.ability_active[2] & (1u << SPV3_ABILITY_REGEN_BIT)) == 0, "regen active bit should stay clear");
		spv3_coop_handle_request(0, &req, 1);
		CHECK(spv3_coop.flashlight_on[2] == 0, "regen light failed to turn OFF");

		/* VISR on Flood auto-light map: VISR ON forces flashlight OFF; VISR OFF restores flashlight ON */
		spv3_coop.flood_auto_light = TRUE;
		spv3_coop.flood_device_group = 2;
		test_flood_value = 1.0f;
		spv3_coop.flashlight_on[2] = 1;
		spv3_coop.ability_mask[2] = (byte)(1u << SPV3_ABILITY_VISR_BIT);
		CHECK(!spv3_mask_uses_flashlight_toggle(spv3_coop.ability_mask[2]), "VISR should not use flashlight click");
		spv3_coop_handle_request(0, &req, 1);
		CHECK((spv3_coop.ability_active[2] & (1u << SPV3_ABILITY_VISR_BIT)) != 0, "VISR failed to activate");
		CHECK(spv3_coop.flashlight_on[2] == 0, "VISR ON must force flashlight OFF");
		spv3_coop_handle_request(0, &req, 1);
		CHECK((spv3_coop.ability_active[2] & (1u << SPV3_ABILITY_VISR_BIT)) == 0, "VISR failed to deactivate");
		CHECK(spv3_coop.flashlight_on[2] == 1, "VISR OFF should restore Flood auto flashlight");
		return 0;
	}

	CHECK(FALSE, "unknown case");
	return 1;
}
