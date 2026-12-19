#include "harness.h"

#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#endif

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define OPENSAUCE_DEFAULT_GRAVITY 0.003565f
#define OPENSAUCE_VISOR_LAYER_COUNT 13
#define OPENSAUCE_MAX_PP_EFFECTS 8
#define OPENSAUCE_MAX_RUNTIME_VECTORS 16
#define OPENSAUCE_MAX_LUA_PP 8
#define OPENSAUCE_MAX_UI_WIDGETS 16
#define OPENSAUCE_MAX_WEAPON_TRIGGER_BACKUPS 32
#define OPENSAUCE_TAG_GROUP_MATG 0x6D617467U
#define OPENSAUCE_TAG_GROUP_AVTC 0x61767463U
#define OPENSAUCE_TAG_GROUP_SCNR 0x73636E72U
#define OPENSAUCE_TAG_GROUP_EFPC 0x65667063U
#define OPENSAUCE_TAG_GROUP_YELO 0x79656C6FU
#define OPENSAUCE_TAG_GROUP_GELO 0x67656C6FU
#define OPENSAUCE_MATG_GRENADES_OFFSET 0x128U
#define OPENSAUCE_SCNR_BSP_MODIFIERS_OFFSET 0x508U
#define OPENSAUCE_YELO_GRAVITY_SCALE_OFFSET 0x48U
#define OPENSAUCE_YELO_UI_WIDGETS_OFFSET 0x5CU
#define OPENSAUCE_YELO_GELO_REF_OFFSET 0x80U
#define OPENSAUCE_GELO_UI_WIDGETS_OFFSET 0x8CU
#define _error_silent 0
#define NUMBEROF(a) ((long)(sizeof(a) / sizeof((a)[0])))

static boolean test_is_spv3;
static boolean test_is_opensauce;

static boolean cache_subengine_is_spv3(void) { return test_is_spv3; }
static boolean cache_subengine_is_opensauce(void) { return test_is_opensauce; }

real global_gravity;
boolean opensauce_pp_motion_blur_enabled;
real opensauce_pp_motion_blur_amount;
boolean opensauce_pp_internal_enabled;
boolean opensauce_pp_external_enabled;
boolean opensauce_pp_fxaa_enabled;
boolean opensauce_rasterizer_gbuffer_enabled;
boolean opensauce_rasterizer_effect_depth_fade;
real opensauce_pp_bloom_exposure;
boolean opensauce_map_is_active;
boolean opensauce_map_is_main_menu;
real opensauce_map_gravity_scale;
boolean opensauce_persistence_ready;
long opensauce_grenade_count;
boolean opensauce_sound_gain_dirty;
real opensauce_pp_bloom_max_color[4];
int opensauce_pp_effects[OPENSAUCE_MAX_PP_EFFECTS];
int opensauce_ui_widgets[OPENSAUCE_MAX_UI_WIDGETS];
int opensauce_runtime_vectors[OPENSAUCE_MAX_RUNTIME_VECTORS];
int opensauce_lua_pp_overrides[OPENSAUCE_MAX_LUA_PP];
int opensauce_weapon_trigger_backups[OPENSAUCE_MAX_WEAPON_TRIGGER_BACKUPS];
long opensauce_ui_widget_count;
short opensauce_aa_effect_index;
short opensauce_hud_effect_index;
long opensauce_aa_icon_index;
real opensauce_hud_walk;
real opensauce_ctn_time;
long opensauce_aa_icons_bitmap_tag;
long opensauce_ctn_bitmap_tag;
long opensauce_lens_dirt_bitmap_tag;
long opensauce_noise_bitmap_tag;
boolean opensauce_visor_tags_resolved;
long opensauce_visor_bitmap_tags[OPENSAUCE_VISOR_LAYER_COUNT];
long opensauce_last_skulls_mask;
long opensauce_last_custom_flags;
boolean opensauce_initc_saved;
boolean opensauce_saved_loud_dialog;
boolean opensauce_saved_cam_fast;
boolean opensauce_saved_precache;
boolean opensauce_saved_soft_filter;
boolean opensauce_saved_motion_sensor;
real opensauce_saved_f1;
boolean loud_dialog_hack;
boolean director_camera_switch_fast;
boolean display_precache_progress;
struct
{
	boolean soft_filter_enabled;
	boolean draw_hud_motion_sensor;
	real f[8];
} rasterizer_debug_options;

long opensauce_speed_hack_log_level;
long opensauce_vehicle_incremental_rate;
long opensauce_biped_incremental_rate;
long opensauce_projectile_incremental_rate;
long opensauce_oddball_baseline_rate;
long opensauce_local_player_update_rate;
long opensauce_local_player_log_level;
long opensauce_net_bandwidth;
long opensauce_cl_remote_player_action_queue_limit;
long opensauce_cl_remote_player_action_queue_tick_limit;
boolean opensauce_leaf_to_leaf_latency;
boolean opensauce_transport_dumping;
boolean opensauce_log_server_player_update_history;
boolean opensauce_use_new_vehicle_update_scheme;
boolean opensauce_use_super_remote_players_action_update;
short opensauce_developer_mode;
real opensauce_multiplayer_hit_sound_volume;
boolean opensauce_multiplayer_draw_teammates_names;
boolean opensauce_error_suppress_all;
short opensauce_rasterizer_effects_level = 4;
boolean opensauce_hud_filter;

static boolean opensauce_finite_real(real v) { (void)v; return TRUE; }
static boolean opensauce_cache_slice(byte const *c, unsigned long l, uint32_t a, uint32_t s, byte const **o)
{
	if (c && l >= a + s && a < l && s <= l - a)
	{
		*o = c + a;
		return TRUE;
	}
	*o = NULL;
	return FALSE;
}
static void opensauce_load_efpc_effects(byte const *c, unsigned long l, uint32_t a) { (void)c; (void)l; (void)a; }
static void opensauce_load_efpc_instances(byte const *c, unsigned long l, uint32_t a) { (void)c; (void)l; (void)a; }
static void opensauce_load_widgets_block(byte const *c, unsigned long l, byte const *b) { (void)c; (void)l; (void)b; }
static void opensauce_bsp_sets_on_load(byte const *c, unsigned long l) { (void)c; (void)l; }
static void opensauce_transforms_on_load(byte const *c, unsigned long l) { (void)c; (void)l; }
static void opensauce_bsp_sets_dispose(void) {}
static void opensauce_transforms_dispose(void) {}
static void opensauce_restore_weapon_triggers(void) {}
static void opensauce_reset_sound_gains(void) {}
static void opensauce_hs_sync_spv3_config(void) {}
static long opensauce_spv3_skulls_pack(void) { return 0; }
static void opensauce_spv3_skulls_unpack(long mask) { (void)mask; }
static long opensauce_spv3_custom_pack(void) { return 0; }
static long config_integer(char const *name) { (void)name; return 0; }
static void error(int level, char const *fmt, ...) { (void)level; (void)fmt; }

enum
{
	SPV3_MAX_ENTRIES = 64,
	_spv3_list_campaign = 0,
	_spv3_list_firefight = 1,
	_spv3_list_count = 2
};

struct spv3_map_entry
{
	char level_name[128];
	wchar_t display_name[64];
	wchar_t description[192];
	short sort_weight;
	short display_index;
};

static struct
{
	struct spv3_map_entry entries[_spv3_list_count][SPV3_MAX_ENTRIES];
	short counts[_spv3_list_count];
	boolean scanned;
	boolean scanning;
} spv3_maps;

static int test_scan_calls;

boolean spv3_maps_is_firefight_level(char const *level_name);

static void spv3_maps_scan(void)
{
	test_scan_calls++;
	if (test_scan_calls > 4)
		return;
	memset(&spv3_maps, 0, sizeof(spv3_maps));
	spv3_maps.scanning = TRUE;
	/* Simulate spv3_enum_cb checking a Campaign map during scan. */
	spv3_maps_is_firefight_level("spv34\\spv3a05");
	snprintf(spv3_maps.entries[_spv3_list_firefight][0].level_name, 128, "%s", "spv34\\spv3_tower_spartan");
	spv3_maps.counts[_spv3_list_firefight] = 1;
	spv3_maps.scanning = FALSE;
	spv3_maps.scanned = TRUE;
}

#include "under_test.inc"

static int wcscmp_ascii(wchar_t const *w, char const *ascii)
{
	size_t i = 0;
	while (ascii[i])
	{
		if (w[i] != (wchar_t)(unsigned char)ascii[i])
			return 1;
		i++;
	}
	return w[i] == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
	char const *case_name = argc > 1 ? argv[1] : "";

	CASE("map-detect")
	{
		static char const *const ff_names[] = {
			"spv3_engine_spartan", "spv3_engine_flood", "spv3_engine_covenant",
			"spv3_rockslide_spartan", "spv3_rockslide_flood", "spv3_rockslide_covenant",
			"spv3_covieship_spartan", "spv3_covieship_flood", "spv3_covieship_covenant",
			"spv3_lobby_spartan", "spv3_lobby_flood", "spv3_lobby_covenant",
			"spv3_swamptower_spartan", "spv3_swamptower_flood", "spv3_swamptower_covenant",
			"spv3_tower_spartan", "spv3_keyes_spartan", "spv3_beach_spartan",
			"spv3_newmap_firefight", "spv3_custom_ff_arena"
		};
		static char const *const non_ff_names[] = {
			"spv3a05", "spv3a10", "spv3b30_evolved", "spv3d40",
			"spv3_lumoria_a", "spv3_lumoria_cd", "bloodgulch", "ui"
		};
		size_t i;
		wchar_t title[64];

		CHECK(spv3_yelo_scnr_path_is_firefight("cmt\\scenarios\\firefight\\lumoria_tower\\spv3_tower_spartan"),
			"tower scnr path detected");
		CHECK(spv3_yelo_scnr_path_is_firefight("CMT/SCENARIOS/FIREFIGHT/ROCKSLIDE_CVF/SPV3_ROCKSLIDE_COVENANT"),
			"mixed-case slash firefight scnr path detected");
		CHECK(!spv3_yelo_scnr_path_is_firefight("cmt\\scenarios\\singleplayer\\a10\\spv3a10"),
			"singleplayer scnr path excluded");
		CHECK(!spv3_yelo_scnr_path_is_firefight(NULL), "null scnr path safe");

		for (i = 0; i < sizeof(ff_names) / sizeof(ff_names[0]); i++)
			CHECK(spv3_bare_name_looks_firefight(ff_names[i]), "%s", ff_names[i]);
		for (i = 0; i < sizeof(non_ff_names) / sizeof(non_ff_names[0]); i++)
			CHECK(!spv3_bare_name_looks_firefight(non_ff_names[i]), "%s", non_ff_names[i]);

		spv3_format_unknown_firefight_title("spv3_tower_spartan", title, 64);
		CHECK(wcscmp_ascii(title, "Tower (UNSC)") == 0, "auto title un-spartan");
		spv3_format_unknown_firefight_title("spv3_rockslide_covenant", title, 64);
		CHECK(wcscmp_ascii(title, "Rockslide (Covenant)") == 0, "auto title covenant");
		spv3_format_unknown_firefight_title("spv3_deep_canyon_flood", title, 64);
		CHECK(wcscmp_ascii(title, "Deep Canyon (Flood)") == 0, "auto title multiword flood");
	}
	else CASE("gametype-and-mode-mapping")
	{
		CHECK(spv3_coop_firefight_gametype_value("survival") == 1L, "survival -> 1");
		CHECK(spv3_coop_firefight_gametype_value("defense") == 2L, "defense -> 2");
		CHECK(spv3_coop_firefight_gametype_value("squad") == 3L, "squad -> 3");
		CHECK(spv3_coop_firefight_gametype_value("juggernaut") == 4L, "juggernaut -> 4");
		CHECK(spv3_coop_firefight_gametype_value("unknown") == 1L, "fallback -> 1");

		CHECK(spv3_coop_firefight_effects_level("blitz", "normal") == 1, "blitz normal");
		CHECK(spv3_coop_firefight_effects_level("blitz", "pro") == 2, "blitz pro");
		CHECK(spv3_coop_firefight_effects_level("blitz", "fiesta") == 3, "blitz fiesta");
		CHECK(spv3_coop_firefight_effects_level("standard", "normal") == 4, "standard normal");
		CHECK(spv3_coop_firefight_effects_level("standard", "pro") == 5, "standard pro");
		CHECK(spv3_coop_firefight_effects_level("standard", "fiesta") == 6, "standard fiesta");
		CHECK(spv3_coop_firefight_effects_level("tyrant", "normal") == 7, "tyrant normal");
		CHECK(spv3_coop_firefight_effects_level("tyrant", "pro") == 8, "tyrant pro");
		CHECK(spv3_coop_firefight_effects_level("tyrant", "fiesta") == 9, "tyrant fiesta");
		CHECK(spv3_coop_firefight_effects_level("endure", "normal") == 10, "endure normal");
		CHECK(spv3_coop_firefight_effects_level("endure", "pro") == 11, "endure pro");
		CHECK(spv3_coop_firefight_effects_level("endure", "fiesta") == 12, "endure fiesta");

		CHECK(spv3_coop_firefight_effects_level("blitz", "skull_less") == 101, "blitz skull-less");
		CHECK(spv3_coop_firefight_effects_level("standard", "skull_less") == 102, "standard skull-less");
		CHECK(spv3_coop_firefight_effects_level("tyrant", "skull_less") == 103, "tyrant skull-less");
		CHECK(spv3_coop_firefight_effects_level("endure", "skull_less") == 104, "endure skull-less");
	}
	else CASE("globals-persist-across-load")
	{
		byte dummy[0x50];
		uint32_t inst_addr = 0x30U;
		int32_t tag_count = 1;
		uint32_t avtc_group = OPENSAUCE_TAG_GROUP_AVTC;

		memset(dummy, 0, sizeof(dummy));
		memcpy(dummy + 0x00, &inst_addr, sizeof(inst_addr));
		memcpy(dummy + 0x0C, &tag_count, sizeof(tag_count));
		memcpy(dummy + 0x30, &avtc_group, sizeof(avtc_group));

		test_is_spv3 = TRUE;
		test_is_opensauce = TRUE;
		opensauce_local_player_update_rate = 3;
		opensauce_rasterizer_effects_level = 101;

		/* Solo ui.yelo -> Firefight map calls map_dispose then map_on_load. */
		opensauce_map_dispose();
		opensauce_map_on_load(dummy, sizeof(dummy));
		CHECK(opensauce_local_player_update_rate == 3, "gametype preserved across SPV3 map load");
		CHECK(opensauce_rasterizer_effects_level == 101, "SKULLLESS preserved across SPV3 map load");

		/* Leaving SPV3 for Xbox/OpenCE resets session globals cleanly. */
		{
			byte xbox_dummy[0x30];
			memset(xbox_dummy, 0, sizeof(xbox_dummy));
			test_is_spv3 = FALSE;
			test_is_opensauce = FALSE;
			opensauce_map_dispose();
			opensauce_map_on_load(xbox_dummy, sizeof(xbox_dummy));
			CHECK(opensauce_local_player_update_rate == 0, "gametype reset on non-SPV3 map");
			CHECK(opensauce_rasterizer_effects_level == 4, "mode reset on non-SPV3 map");
		}

		/* Cold SPV3 load initializes unset globals to Survival (1) + Standard (4). */
		test_is_spv3 = TRUE;
		test_is_opensauce = TRUE;
		opensauce_rasterizer_effects_level = 0;
		opensauce_map_on_load(dummy, sizeof(dummy));
		CHECK(opensauce_local_player_update_rate == 1, "cold SPV3 load defaults gametype to 1");
		CHECK(opensauce_rasterizer_effects_level == 4, "cold SPV3 load defaults mode to 4");

		/* Launchpad mode switch reset works cleanly. */
		opensauce_local_player_update_rate = 4;
		opensauce_rasterizer_effects_level = 102;
		opensauce_reset_spv3_session_globals();
		CHECK(opensauce_local_player_update_rate == 0 && opensauce_rasterizer_effects_level == 4,
			"session reset restores defaults");
	}
	else CASE("scan-no-recursion")
	{
		memset(&spv3_maps, 0, sizeof(spv3_maps));
		test_scan_calls = 0;

		CHECK(spv3_maps_is_firefight_level("spv34\\spv3_tower_spartan") == TRUE,
			"firefight level detected after single scan");
		CHECK(spv3_maps_is_firefight_level("spv34\\spv3a05") == FALSE,
			"campaign level excluded after scan");
		CHECK(test_scan_calls == 1, "scan executes once with zero re-entrant recursion");
	}
	else
	{
		CHECK(0, "unknown test case: %s", case_name);
	}

	return 0;
}
