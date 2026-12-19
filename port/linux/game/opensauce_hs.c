/*
OPENSAUCE_HS.C

Native OpenSauce / SPV3 HaloScript evaluator functions, external globals,
and yelo scenario initialization for OpenCE.
*/

#include "cseries.h"
#include "errors.h"

#include "game/game.h"
#include "game/game_allegiance.h"
#include "game/game_engine.h"
#include "game/players.h"
#include "hs/hs.h"
#include "hs/object_lists.h"
#include "interface/ui_widget.h"
#include "items/weapons.h"
#include "items/weapon_definitions.h"
#include "math/real_math.h"
#include "memory/data.h"
#include "objects/objects.h"
#include "physics/physics.h"
#include "sound/sound_classes.h"
#include "tag_files/tag_groups.h"
#include "bitmaps/bitmap_group.h"
#include "main/main.h"
#include "rasterizer/rasterizer_console_vars.h"
#include "units/units.h"

#include "cache_file_formats.h"
#include "cache_subengine.h"
#include "mcc_grenades.h"
#include "opensauce_bsp_sets.h"
#include "opensauce_hs.h"
#include "opensauce_transforms.h"
#include "launchpad_mode.h"
#include "spv3_coop.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

/* ---------- constants */

enum
{
	OPENSAUCE_STOCK_GRAVITY_BITS = 0x3B69A000, /* unused placeholder, see OPENSAUCE_DEFAULT_GRAVITY */
	OPENSAUCE_TAG_GROUP_YELO = 'yelo',
	OPENSAUCE_TAG_GROUP_GELO = 'gelo',
	OPENSAUCE_TAG_GROUP_MATG = 'matg',
	OPENSAUCE_TAG_GROUP_AVTC = 'avtc',
	OPENSAUCE_TAG_GROUP_SCNR = 'scnr',
	OPENSAUCE_TAG_GROUP_DELA = 'DeLa',
	OPENSAUCE_TAG_GROUP_EFPC = 'efpc',
	OPENSAUCE_YELO_GELO_REF_OFFSET = 0x04,
	OPENSAUCE_YELO_UI_WIDGETS_OFFSET = 0x68,
	OPENSAUCE_YELO_GRAVITY_SCALE_OFFSET = 0x84,
	OPENSAUCE_GELO_UI_WIDGETS_OFFSET = 0x98,
	OPENSAUCE_MATG_GRENADES_OFFSET = 0x128,
	OPENSAUCE_SCNR_BSP_MODIFIERS_OFFSET = 0x508,
	OPENSAUCE_YELO_UI_WIDGET_STRIDE = 0x4C,
	OPENSAUCE_YELO_UI_WIDGET_TAG_REF_OFFSET = 0x20,
	OPENSAUCE_EFPC_EFFECTS_BLOCK_OFFSET = 0x18,
	OPENSAUCE_EFPC_EFFECT_STRIDE = 72,
	OPENSAUCE_EFPC_INSTANCES_BLOCK_OFFSET = 0x24,
	OPENSAUCE_EFPC_INSTANCE_STRIDE = 116,
	OPENSAUCE_MAX_UI_WIDGETS = 128,
	OPENSAUCE_MAX_PP_EFFECTS = 128,
	OPENSAUCE_MAX_RUNTIME_VECTORS = 64,
};

enum opensauce_pp_kind
{
	_opensauce_pp_kind_none = 0,
	_opensauce_pp_kind_visr,
	_opensauce_pp_kind_visr_flare,
	_opensauce_pp_kind_thermal,
	_opensauce_pp_kind_reflex,
	_opensauce_pp_kind_sprint,
	_opensauce_pp_kind_mxao_low,
	_opensauce_pp_kind_mxao_high,
	_opensauce_pp_kind_dof_low,
	_opensauce_pp_kind_dof_high,
	_opensauce_pp_kind_motion_blur_low,
	_opensauce_pp_kind_motion_blur_high,
	_opensauce_pp_kind_lens_flare,
	_opensauce_pp_kind_lens_dirt,
	_opensauce_pp_kind_visor,
	_opensauce_pp_kind_film_grain,
	_opensauce_pp_kind_colorblind_protan,
	_opensauce_pp_kind_colorblind_deutan,
	_opensauce_pp_kind_colorblind_tritan,
	_opensauce_pp_kind_aa_icons,
	_opensauce_pp_kind_ctn,
	_opensauce_pp_kind_rain,
	_opensauce_pp_kind_vignette,
};

extern boolean tag_index_is_group(long tag_index, long group_tag);
extern int config_boolean(char const *name);
extern long config_integer(char const *name);
extern double config_real(char const *name);
extern int config_text(char const *name, char *text, size_t size);
extern int config_write(char const *name, char const *value);
extern unsigned long config_changes(void);
extern boolean loud_dialog_hack;
extern boolean director_camera_switch_fast;
extern boolean display_precache_progress;

#define OPENSAUCE_DEFAULT_GRAVITY 0.0035651792f

/* ---------- structures */

struct opensauce_ui_widget_entry
{
	char name[32];
	long tag_index;
};

struct opensauce_pp_effect_state
{
	boolean active;
	real fade;
	real fade_start;
	real fade_target;
	real fade_duration;
	real fade_elapsed;
	byte kind;
};

struct opensauce_runtime_vector
{
	real x;
	real y;
	real z;
};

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

/* ---------- globals */

boolean opensauce_pp_motion_blur_enabled = FALSE;
real opensauce_pp_motion_blur_amount = 0.0f;
boolean opensauce_pp_internal_enabled = TRUE;
boolean opensauce_pp_external_enabled = TRUE;
boolean opensauce_pp_fxaa_enabled = FALSE;
boolean opensauce_rasterizer_gbuffer_enabled = TRUE;
boolean opensauce_rasterizer_effect_depth_fade = TRUE;

static struct opensauce_spv3_postprocess_config opensauce_spv3_cfg = {
	0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
	1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f,
	1.0f, 1.0f, 1.0f, 1.0f,
	1L, 0L, 0L, 0L, TRUE, TRUE,
	0L, 0.0f, 0.0f, 0.0f, 0.0f
};
static boolean opensauce_spv3_post_enabled = TRUE;
static unsigned long opensauce_spv3_cfg_changes = 0UL;
static boolean opensauce_spv3_cfg_initialized = FALSE;

enum
{
	OPENSAUCE_VISOR_LAYER_COUNT = 13
};

static char const *const opensauce_visor_bitmap_names[OPENSAUCE_VISOR_LAYER_COUNT] = {
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\textures\\centralhelmetbit",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\spv3_2_hud_visor\\buttomlefthelmetbit(4,4)",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\spv3_2_hud_visor\\buttomrighthelmetbit(4,4)",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\spv3_2_hud_visor\\buttomhelmetbit(1,4)",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\spv3_2_hud_visor\\topvisorlines(1,4)",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\spv3_2_hud_visor\\buttomleftvisorlines(2,2)",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\spv3_2_hud_visor\\buttomrightvisorlines(2,2)",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\spv3_2_hud_visor\\buttomvisorlines(3,4)",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\spv3_2_hud_visor\\topvisorholo(1,4)",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\spv3_2_hud_visor\\buttomleftvisorholo(2,2)",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\spv3_2_hud_visor\\buttomrightvisorholo(2,2)",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\spv3_2_hud_visor\\buttomvisorholo(1,8)",
	"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\textures\\alert"
};
static long opensauce_visor_bitmap_tags[OPENSAUCE_VISOR_LAYER_COUNT] = {
	NONE, NONE, NONE, NONE, NONE, NONE, NONE, NONE, NONE, NONE, NONE, NONE, NONE
};
static long opensauce_aa_icons_bitmap_tag = NONE;
static long opensauce_ctn_bitmap_tag = NONE;
static long opensauce_lens_dirt_bitmap_tag = NONE;
static long opensauce_noise_bitmap_tag = NONE;
static boolean opensauce_initc_saved = FALSE;
static boolean opensauce_saved_loud_dialog = FALSE;
static boolean opensauce_saved_cam_fast = FALSE;
static boolean opensauce_saved_precache = FALSE;
static boolean opensauce_saved_soft_filter = FALSE;
static boolean opensauce_saved_motion_sensor = TRUE;
static real opensauce_saved_f1 = 0.0f;
static short opensauce_aa_effect_index = NONE;
static short opensauce_hud_effect_index = NONE;
static long opensauce_aa_icon_index = 0L;
static real opensauce_hud_walk = 0.0f;
static real opensauce_ctn_time = 0.0f;
static boolean opensauce_visor_tags_resolved = FALSE;
static boolean opensauce_persistence_ready = FALSE;
static long opensauce_last_skulls_mask = 0;
static long opensauce_last_custom_flags = 0;

long opensauce_speed_hack_log_level = 0;
long opensauce_vehicle_incremental_rate = 0;
long opensauce_biped_incremental_rate = 0;
/* SPV3 sets projectile_incremental_rate=15 on SPV3 map load in opensauce_map_on_load(). */
long opensauce_projectile_incremental_rate = 0;
long opensauce_oddball_baseline_rate = 0;
long opensauce_local_player_update_rate = 0;
long opensauce_local_player_log_level = 0;
long opensauce_net_bandwidth = 0;
long opensauce_cl_remote_player_action_queue_limit = 0;
long opensauce_cl_remote_player_action_queue_tick_limit = 0;
boolean opensauce_leaf_to_leaf_latency = FALSE;
boolean opensauce_transport_dumping = FALSE;
boolean opensauce_log_server_player_update_history = FALSE;
boolean opensauce_use_new_vehicle_update_scheme = FALSE;
boolean opensauce_use_super_remote_players_action_update = FALSE;
short opensauce_developer_mode = 0;
real opensauce_multiplayer_hit_sound_volume = 0.0f;
boolean opensauce_multiplayer_draw_teammates_names = FALSE;
boolean opensauce_error_suppress_all = FALSE;
short opensauce_rasterizer_effects_level = 4;
boolean opensauce_hud_filter = FALSE;

static boolean opensauce_map_is_active = FALSE;
static boolean opensauce_map_is_main_menu = FALSE;
static real opensauce_map_gravity_scale = 1.0f;

enum
{
	OPENSAUCE_MAX_WEAPON_TRIGGER_BACKUPS = 32
};

struct opensauce_weapon_trigger_backup
{
	boolean used;
	long tag_index;
	long trigger_index;
	real initial_rof;
	real final_rof;
	real spew_time;
};

static struct opensauce_weapon_trigger_backup opensauce_weapon_trigger_backups[OPENSAUCE_MAX_WEAPON_TRIGGER_BACKUPS];

static boolean opensauce_finite_real(
	real v)
{
	return (v == v) && v > -1.0e30f && v < 1.0e30f;
}

static void opensauce_restore_weapon_triggers(
	void)
{
	int i;

	for (i = 0; i < OPENSAUCE_MAX_WEAPON_TRIGGER_BACKUPS; i++)
	{
		struct opensauce_weapon_trigger_backup *bk = &opensauce_weapon_trigger_backups[i];
		struct weapon_definition *def;
		struct weapon_trigger_definition *trigger;

		if (!bk->used)
			continue;
		if (tag_index_is_group(bk->tag_index, WEAPON_DEFINITION_TAG))
		{
			def = (struct weapon_definition *)tag_get(WEAPON_DEFINITION_TAG, bk->tag_index);
			if (def && bk->trigger_index >= 0 && bk->trigger_index < def->weapon.triggers.count)
			{
				trigger = TAG_BLOCK_GET_ELEMENT(&def->weapon.triggers,
					bk->trigger_index, struct weapon_trigger_definition);
				trigger->initial_rate_of_fire = bk->initial_rof;
				trigger->final_rate_of_fire = bk->final_rof;
				trigger->spew_time = bk->spew_time;
			}
		}
		bk->used = FALSE;
	}
}
static long opensauce_grenade_count = 2;
static real opensauce_pp_bloom_exposure = 1.0f;
static boolean opensauce_sound_gain_dirty = FALSE;

static struct opensauce_ui_widget_entry opensauce_ui_widgets[OPENSAUCE_MAX_UI_WIDGETS];
static long opensauce_ui_widget_count = 0;

static struct opensauce_pp_effect_state opensauce_pp_effects[OPENSAUCE_MAX_PP_EFFECTS];
static real opensauce_pp_bloom_max_color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
static struct opensauce_runtime_vector opensauce_runtime_vectors[OPENSAUCE_MAX_RUNTIME_VECTORS];
static real opensauce_lua_pp_overrides[5];

/* ---------- private helpers */

static int opensauce_stricmp(
	char const *a,
	char const *b)
{
	unsigned char ca;
	unsigned char cb;

	if (!a && !b)
		return 0;
	if (!a)
		return -1;
	if (!b)
		return 1;
	while (*a && *b)
	{
		ca = (unsigned char)tolower((unsigned char)*a++);
		cb = (unsigned char)tolower((unsigned char)*b++);
		if (ca != cb)
			return (int)ca - (int)cb;
	}
	return (int)(unsigned char)tolower((unsigned char)*a) - (int)(unsigned char)tolower((unsigned char)*b);
}

static boolean opensauce_stristr(
	char const *haystack,
	char const *needle)
{
	size_t nlen;
	char const *p;

	if (!haystack || !needle || !*needle)
		return FALSE;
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
			return TRUE;
	}
	return FALSE;
}

static boolean opensauce_cache_slice(
	byte const *tag_cache,
	unsigned long loaded_bytes,
	uint32_t address,
	uint32_t size,
	byte const **out_ptr);

static void opensauce_load_efpc_effects(
	byte const *tag_cache,
	unsigned long loaded_bytes,
	uint32_t data_addr)
{
	byte const *efpc = NULL;
	uint32_t count = 0;
	uint32_t addr = 0;
	byte const *effects = NULL;
	uint32_t i;

	if (!opensauce_cache_slice(tag_cache, loaded_bytes, data_addr, 0x30U, &efpc))
		return;
	memcpy(&count, efpc + OPENSAUCE_EFPC_EFFECTS_BLOCK_OFFSET, sizeof(count));
	memcpy(&addr, efpc + OPENSAUCE_EFPC_EFFECTS_BLOCK_OFFSET + 4U, sizeof(addr));
	if (count == 0 || count > OPENSAUCE_MAX_PP_EFFECTS)
		return;
	if (!opensauce_cache_slice(tag_cache, loaded_bytes, addr,
		count * OPENSAUCE_EFPC_EFFECT_STRIDE, &effects))
		return;

	for (i = 0; i < count; i++)
	{
		byte const *elem = effects + (size_t)i * OPENSAUCE_EFPC_EFFECT_STRIDE;
		char name[32];

		memcpy(name, elem + 16, 31);
		name[31] = '\0';
		if (opensauce_aa_effect_index == NONE && opensauce_stristr(name, "aa_icon"))
			opensauce_aa_effect_index = (short)i;
		else if (opensauce_hud_effect_index == NONE && opensauce_stristr(name, "spv3_hud"))
			opensauce_hud_effect_index = (short)i;
	}
}

static void opensauce_load_efpc_instances(
	byte const *tag_cache,
	unsigned long loaded_bytes,
	uint32_t data_addr)
{
	byte const *efpc = NULL;
	uint32_t count = 0;
	uint32_t addr = 0;
	byte const *insts = NULL;
	uint32_t i;

	if (!opensauce_cache_slice(tag_cache, loaded_bytes, data_addr, 0x30U, &efpc))
		return;
	memcpy(&count, efpc + OPENSAUCE_EFPC_INSTANCES_BLOCK_OFFSET, sizeof(count));
	memcpy(&addr, efpc + OPENSAUCE_EFPC_INSTANCES_BLOCK_OFFSET + 4U, sizeof(addr));
	if (count == 0 || count > OPENSAUCE_MAX_PP_EFFECTS)
		return;
	if (!opensauce_cache_slice(tag_cache, loaded_bytes, addr,
		count * OPENSAUCE_EFPC_INSTANCE_STRIDE, &insts))
		return;

	for (i = 0; i < count; i++)
	{
		byte const *elem = insts + (size_t)i * OPENSAUCE_EFPC_INSTANCE_STRIDE;
		char name[32];
		byte kind = _opensauce_pp_kind_none;

		memcpy(name, elem, 31);
		name[31] = '\0';
		if (opensauce_stristr(name, "flare") && opensauce_stristr(name, "visr"))
			kind = _opensauce_pp_kind_visr_flare;
		else if (opensauce_stristr(name, "visr"))
			kind = _opensauce_pp_kind_visr;
		else if (opensauce_stristr(name, "thermal"))
			kind = _opensauce_pp_kind_thermal;
		else if (opensauce_stristr(name, "reflex"))
			kind = _opensauce_pp_kind_reflex;
		else if (opensauce_stristr(name, "sprint"))
			kind = _opensauce_pp_kind_sprint;
		else if (opensauce_stristr(name, "mxao_high"))
			kind = _opensauce_pp_kind_mxao_high;
		else if (opensauce_stristr(name, "ambient_occlusion") || opensauce_stristr(name, "mxao"))
			kind = _opensauce_pp_kind_mxao_low;
		else if (opensauce_stristr(name, "depth_of_field_high") || opensauce_stristr(name, "dof_high"))
			kind = _opensauce_pp_kind_dof_high;
		else if (opensauce_stristr(name, "depth_of_field") || opensauce_stristr(name, "dof"))
			kind = _opensauce_pp_kind_dof_low;
		else if (opensauce_stristr(name, "motion_blur_high"))
			kind = _opensauce_pp_kind_motion_blur_high;
		else if (opensauce_stristr(name, "motion_blur"))
			kind = _opensauce_pp_kind_motion_blur_low;
		else if (opensauce_stristr(name, "lens_flare"))
			kind = _opensauce_pp_kind_lens_flare;
		else if (opensauce_stristr(name, "lensdirt_for_gameplay") || opensauce_stristr(name, "lensdirt") || opensauce_stristr(name, "lens_dirt"))
			kind = _opensauce_pp_kind_lens_dirt;
		else if (opensauce_stristr(name, "aa_icon"))
			kind = _opensauce_pp_kind_aa_icons;
		else if (opensauce_stricmp(name, "ctn") == 0 || opensauce_stristr(name, "ctn_"))
			kind = _opensauce_pp_kind_ctn;
		else if (opensauce_stristr(name, "hudv5") || opensauce_stristr(name, "visor"))
			kind = _opensauce_pp_kind_visor;
		else if (opensauce_stristr(name, "film_grain"))
			kind = _opensauce_pp_kind_film_grain;
		else if (opensauce_stristr(name, "rain"))
			kind = _opensauce_pp_kind_rain;
		else if (opensauce_stristr(name, "vignette"))
			kind = _opensauce_pp_kind_vignette;
		opensauce_pp_effects[i].kind = kind;
	}
}

static long opensauce_real_to_hs(
	real value)
{
	union opensauce_real_long u;

	u.real_value = value;
	return u.long_value;
}

static boolean opensauce_cache_slice(
	byte const *tag_cache,
	unsigned long loaded_bytes,
	uint32_t address,
	uint32_t size,
	byte const **out_ptr)
{
	uint32_t rel;

	if (!tag_cache || address < CUSTOM_EDITION_TAG_CACHE_ADDRESS)
		return FALSE;
	rel = address - CUSTOM_EDITION_TAG_CACHE_ADDRESS;
	if ((uint64_t)rel + (uint64_t)size > (uint64_t)loaded_bytes)
		return FALSE;
	*out_ptr = tag_cache + rel;
	return TRUE;
}

static struct player_datum *opensauce_player_get(
	short player_slot)
{
	long player_index = NONE;

	if (!players_globals || !player_data || !player_data->valid)
		return NULL;
	if (player_slot >= 0 && player_slot < MAXIMUM_NUMBER_OF_LOCAL_PLAYERS)
		player_index = local_player_get_player_index(player_slot);
	if (player_index == NONE && player_slot >= 0)
	{
		struct data_iterator iterator;
		struct player_datum *player;
		short seen = 0;

		data_iterator_new(&iterator, player_data);
		while ((player = (struct player_datum *)data_iterator_next(&iterator)) != NULL)
		{
			if (!player->quit_out_of_game && seen++ == player_slot)
				return player;
		}
		return NULL;
	}
	if (player_index == NONE)
		return NULL;
	return player_try_and_get(player_index);
}

static char const * const opensauce_sound_effect_classes[] =
{
	"projectile_",
	"weapon_",
	"impacts",
	"unit_",
	"vehicle_",
	"device_",
	"ambient_",
	"first_person_damage",
	"scripted_",
	"game_event"
};

static void opensauce_reset_sound_gains(
	void)
{
	unsigned long i;

	if (!opensauce_sound_gain_dirty)
		return;
	sound_class_set_gain("music", 1.0f, 0);
	for (i = 0; i < (unsigned long)(sizeof(opensauce_sound_effect_classes) / sizeof(opensauce_sound_effect_classes[0])); i++)
		sound_class_set_gain(opensauce_sound_effect_classes[i], 1.0f, 0);
	opensauce_sound_gain_dirty = FALSE;
}

static void opensauce_load_widgets_block(
	byte const *tag_cache,
	unsigned long loaded_bytes,
	byte const *block_header)
{
	uint32_t widget_count = 0;
	uint32_t widget_addr = 0;
	byte const *widgets = NULL;
	uint32_t wi;

	if (!block_header)
		return;
	memcpy(&widget_count, block_header, sizeof(widget_count));
	memcpy(&widget_addr, block_header + 4U, sizeof(widget_addr));
	if (widget_count == 0 || widget_count > OPENSAUCE_MAX_UI_WIDGETS)
		return;
	if (!opensauce_cache_slice(tag_cache, loaded_bytes, widget_addr,
		widget_count * OPENSAUCE_YELO_UI_WIDGET_STRIDE, &widgets))
		return;

	for (wi = 0; wi < widget_count && opensauce_ui_widget_count < OPENSAUCE_MAX_UI_WIDGETS; wi++)
	{
		byte const *elem = widgets + (size_t)wi * OPENSAUCE_YELO_UI_WIDGET_STRIDE;
		uint32_t ref_group = 0;
		int32_t ref_index = NONE;

		memcpy(&ref_group, elem + OPENSAUCE_YELO_UI_WIDGET_TAG_REF_OFFSET, sizeof(ref_group));
		memcpy(&ref_index, elem + OPENSAUCE_YELO_UI_WIDGET_TAG_REF_OFFSET + 0x0C, sizeof(ref_index));
		if (elem[0] && ref_index != NONE && (!ref_group || ref_group == OPENSAUCE_TAG_GROUP_DELA))
		{
			struct opensauce_ui_widget_entry *dst = &opensauce_ui_widgets[opensauce_ui_widget_count++];

			memcpy(dst->name, elem, 31);
			dst->name[31] = '\0';
			dst->tag_index = (long)ref_index;
		}
	}
}

static long opensauce_spv3_parse_level(
	char const *value,
	char const *const *names,
	long count,
	long fallback)
{
	long i;

	if (!value || !value[0])
		return fallback;
	for (i = 0; i < count; i++)
	{
		if (opensauce_stricmp(value, names[i]) == 0)
			return i;
	}
	return fallback;
}

static long opensauce_spv3_custom_pack(
	void)
{
	long flags = 0x40000000L;
	flags |= (opensauce_projectile_incremental_rate & 0xFFL);
	flags |= (opensauce_biped_incremental_rate & 0x0FL) << 8;
	if (opensauce_use_super_remote_players_action_update)
		flags |= (1L << 12);
	if (opensauce_hud_filter)
		flags |= (1L << 13);
	return flags;
}

static long opensauce_pow10(
	int exp)
{
	long p = 1L;
	int i;

	for (i = 0; i < exp; i++)
		p *= 10L;
	return p;
}

long opensauce_spv3_skulls_pack(
	void)
{
	long mask = 0L;
	long spd = opensauce_speed_hack_log_level;
	long veh = opensauce_vehicle_incremental_rate;
	int i;

	if (spd > 0L)
	{
		for (i = 0; i < 9; i++)
		{
			if (((spd / opensauce_pow10(i)) % 10L) != 0L)
				mask |= (1L << i);
		}
	}
	if (veh > 0L)
	{
		for (i = 0; i < 6; i++)
		{
			if (((veh / opensauce_pow10(i + 3)) % 10L) != 0L)
				mask |= (1L << (9 + i));
		}
	}
	return mask;
}

void opensauce_spv3_skulls_unpack(
	long mask)
{
	long spd = 0L;
	long veh = 0L;
	int i;

	for (i = 0; i < 9; i++)
	{
		if ((mask & (1L << i)) != 0L)
			spd += opensauce_pow10(i);
	}
	for (i = 0; i < 6; i++)
	{
		if ((mask & (1L << (9 + i))) != 0L)
			veh += opensauce_pow10(i + 3);
	}
	opensauce_speed_hack_log_level = spd;
	opensauce_vehicle_incremental_rate = veh;
}

long opensauce_spv3_get_skulls_mask(
	void)
{
	if (opensauce_persistence_ready && cache_subengine_is_spv3())
		return opensauce_spv3_skulls_pack();
	return config_integer("spv3.skulls_mask") & 0x7FFFL;
}

void opensauce_spv3_set_skulls_mask(
	long mask)
{
	char buf[32];

	mask &= 0x7FFFL;
	opensauce_spv3_skulls_unpack(mask);
	opensauce_last_skulls_mask = mask;
	snprintf(buf, sizeof(buf), "%ld", mask);
	config_write("spv3.skulls_mask", buf);
}

static void opensauce_sync_initc_globals(
	void)
{
	boolean spv3_active = cache_subengine_is_spv3();

	if (!opensauce_map_is_active || !spv3_active || main_menu_is_active() || opensauce_map_is_main_menu)
		return;
	if (!opensauce_initc_saved)
	{
		opensauce_saved_loud_dialog = loud_dialog_hack;
		opensauce_saved_cam_fast = director_camera_switch_fast;
		opensauce_saved_precache = display_precache_progress;
		opensauce_saved_soft_filter = rasterizer_debug_options.soft_filter_enabled;
		opensauce_saved_motion_sensor = rasterizer_debug_options.draw_hud_motion_sensor;
		opensauce_saved_f1 = rasterizer_debug_options.f[1];
		opensauce_initc_saved = TRUE;
	}
	loud_dialog_hack = config_boolean("spv3.cinematic_bars") ? FALSE : TRUE;
	rasterizer_debug_options.draw_hud_motion_sensor = config_boolean("spv3.photo_mode") ? FALSE : TRUE;
	rasterizer_debug_options.soft_filter_enabled = (opensauce_spv3_cfg.volumetric > 0.5f) ? TRUE : FALSE;
	opensauce_use_super_remote_players_action_update = (opensauce_spv3_cfg.lens_dirt > 0.5f) ? FALSE : TRUE;
	opensauce_use_new_vehicle_update_scheme = (opensauce_spv3_cfg.film_grain > 0.5f) ? FALSE : TRUE;
	opensauce_multiplayer_draw_teammates_names = (opensauce_spv3_cfg.visor > 0.5f) ? FALSE : TRUE;
	opensauce_error_suppress_all = (opensauce_spv3_cfg.ssr > 0.5f) ? TRUE : FALSE;
	director_camera_switch_fast = (opensauce_spv3_cfg.adaptive_hdr > 0.5f) ? FALSE : TRUE;
	display_precache_progress = (opensauce_spv3_cfg.deband > 0.5f) ? TRUE : FALSE;
	opensauce_multiplayer_hit_sound_volume =
		(opensauce_spv3_cfg.motion_blur_level == 1) ? 1.1f :
		(opensauce_spv3_cfg.motion_blur_level == 2) ? 1.2f :
		(opensauce_spv3_cfg.motion_blur_level == 3) ? 1.3f : 1.0f;
	opensauce_cl_remote_player_action_queue_limit =
		(opensauce_spv3_cfg.mxao_level == 2) ? 4L :
		(opensauce_spv3_cfg.mxao_level == 1) ? 3L : 2L;
	opensauce_cl_remote_player_action_queue_tick_limit =
		(opensauce_spv3_cfg.dof_level == 2) ? 8L :
		(opensauce_spv3_cfg.dof_level == 1) ? 7L : 6L;
}

void opensauce_hs_sync_spv3_config(
	void)
{
	static char const *const level3[3] = { "off", "low", "high" };
	static char const *const blur4[4] = { "off", "mid", "low", "high" };
	static char const *const cb4[4] = { "off", "protanopia", "deuteranopia", "tritanopia" };
	char text[64];
	real gamma_val;
	unsigned long f1_bits = 0UL;

	if (!cache_subengine_is_spv3())
		return;

	opensauce_spv3_post_enabled = config_boolean("spv3.post_processing") != 0;
	opensauce_pp_internal_enabled = opensauce_spv3_post_enabled;
	opensauce_pp_external_enabled = opensauce_spv3_post_enabled;
	opensauce_rasterizer_gbuffer_enabled = config_boolean("spv3.gbuffer") != 0;
	opensauce_rasterizer_effect_depth_fade = config_boolean("spv3.depth_fade") != 0;
	text[0] = '\0';
	if (config_text("display.anti_aliasing", text, sizeof(text)))
		opensauce_pp_fxaa_enabled = (opensauce_stricmp(text, "off") != 0);

	opensauce_spv3_cfg.bloom = (opensauce_spv3_post_enabled && config_boolean("spv3.bloom")) ? 1.0f : 0.0f;
	opensauce_spv3_cfg.bloom_exposure = opensauce_pp_bloom_exposure;

	text[0] = '\0';
	config_text("spv3.mxao", text, sizeof(text));
	opensauce_spv3_cfg.mxao_level = opensauce_spv3_post_enabled ?
		opensauce_spv3_parse_level(text, level3, 3L, 1L) : 0L;

	text[0] = '\0';
	config_text("spv3.dof", text, sizeof(text));
	opensauce_spv3_cfg.dof_level = opensauce_spv3_post_enabled ?
		opensauce_spv3_parse_level(text, level3, 3L, 0L) : 0L;

	text[0] = '\0';
	config_text("spv3.motion_blur", text, sizeof(text));
	if (!opensauce_spv3_post_enabled)
		opensauce_spv3_cfg.motion_blur_level = 0L;
	else if (opensauce_stricmp(text, "builtin") == 0)
		opensauce_spv3_cfg.motion_blur_level = 1L;
	else
		opensauce_spv3_cfg.motion_blur_level = opensauce_spv3_parse_level(text, blur4, 4L, 0L);

	opensauce_spv3_cfg.lens_flare = (opensauce_spv3_post_enabled && config_boolean("spv3.lens_flare")) ? 1.0f : 0.0f;
	opensauce_spv3_cfg.lens_dirt = (opensauce_spv3_post_enabled && config_boolean("spv3.lens_dirt")) ? 1.0f : 0.0f;
	opensauce_spv3_cfg.visor = (opensauce_spv3_post_enabled && config_boolean("spv3.visor")) ? 1.0f : 0.0f;
	opensauce_spv3_cfg.film_grain = (opensauce_spv3_post_enabled && config_boolean("spv3.film_grain")) ? 1.0f : 0.0f;
	opensauce_spv3_cfg.sharpening = (opensauce_spv3_post_enabled && config_boolean("spv3.sharpening")) ? 1.0f : 0.0f;
	opensauce_spv3_cfg.gbuffer_enabled = opensauce_rasterizer_gbuffer_enabled;

	text[0] = '\0';
	config_text("spv3.colorblind", text, sizeof(text));
	opensauce_spv3_cfg.colorblind_mode = opensauce_spv3_post_enabled ?
		opensauce_spv3_parse_level(text, cb4, 4L, 0L) : 0L;

	gamma_val = (real)config_real("spv3.gamma");
	if (!(gamma_val >= 0.5f && gamma_val <= 2.5f))
		gamma_val = 1.0f;
	opensauce_spv3_cfg.gamma = opensauce_spv3_post_enabled ? gamma_val : 1.0f;
	opensauce_spv3_cfg.adaptive_hdr = (opensauce_spv3_post_enabled && config_boolean("spv3.adaptive_hdr")) ? 1.0f : 0.0f;
	opensauce_spv3_cfg.deband = (opensauce_spv3_post_enabled && config_boolean("spv3.deband")) ? 1.0f : 0.0f;
	opensauce_spv3_cfg.volumetric = (opensauce_spv3_post_enabled && config_boolean("spv3.volumetric")) ? 1.0f : 0.0f;
	opensauce_spv3_cfg.ssr = (opensauce_spv3_post_enabled && config_boolean("spv3.ssr")) ? 1.0f : 0.0f;
	opensauce_spv3_cfg.visr_thermal_enabled = opensauce_spv3_post_enabled && (config_boolean("spv3.visr_thermal") != 0);
	opensauce_spv3_cfg_changes = config_changes();
	opensauce_spv3_cfg_initialized = TRUE;

	opensauce_pp_motion_blur_enabled = (opensauce_spv3_cfg.motion_blur_level > 0);
	opensauce_pp_motion_blur_amount = (opensauce_spv3_cfg.motion_blur_level == 3) ? 1.0f :
		(opensauce_spv3_cfg.motion_blur_level == 2) ? 0.65f :
		(opensauce_spv3_cfg.motion_blur_level == 1) ? 0.35f : 0.0f;

	/* Mirror SPV3 options into f1 matching CMT/post_processing.lua bit encoding. */
	f1_bits |= (opensauce_spv3_cfg.mxao_level == 2) ? 4UL :
		(opensauce_spv3_cfg.mxao_level == 1) ? 2UL : 1UL;
	f1_bits |= (opensauce_spv3_cfg.dof_level == 2) ? 32UL :
		(opensauce_spv3_cfg.dof_level == 1) ? 16UL : 8UL;
	f1_bits |= (opensauce_spv3_cfg.motion_blur_level == 3) ? 512UL :
		(opensauce_spv3_cfg.motion_blur_level == 2) ? 256UL :
		(opensauce_spv3_cfg.motion_blur_level == 1) ? 128UL : 64UL;
	f1_bits |= (opensauce_spv3_cfg.lens_flare > 0.5f) ? 2048UL : 1024UL;
	f1_bits |= opensauce_spv3_post_enabled ? 8192UL : 4096UL;
	f1_bits |= (opensauce_spv3_cfg.lens_dirt > 0.5f) ? 32768UL : 16384UL;
	f1_bits |= (opensauce_spv3_cfg.visor > 0.5f) ? 131072UL : 65536UL;
	f1_bits |= 262144UL; /* 3D off */
	f1_bits |= 1UL << (22 + (int)PIN(opensauce_spv3_cfg.colorblind_mode, 0L, 3L));
	opensauce_sync_initc_globals();
	if (opensauce_map_is_active &&
		cache_subengine_is_spv3() &&
		!main_menu_is_active() &&
		!opensauce_map_is_main_menu)
	{
		rasterizer_debug_options.f[1] = (real)f1_bits;
	}
}

static void opensauce_reset_runtime_state(
	void)
{
	opensauce_pp_motion_blur_enabled = FALSE;
	opensauce_pp_motion_blur_amount = 0.0f;
	opensauce_pp_internal_enabled = TRUE;
	opensauce_pp_external_enabled = TRUE;
	opensauce_pp_fxaa_enabled = FALSE;
	opensauce_rasterizer_gbuffer_enabled = TRUE;
	opensauce_rasterizer_effect_depth_fade = TRUE;
	opensauce_pp_bloom_exposure = 1.0f;

	opensauce_map_is_active = FALSE;
	opensauce_map_is_main_menu = FALSE;
	opensauce_map_gravity_scale = 1.0f;
	memset(opensauce_weapon_trigger_backups, 0, sizeof(opensauce_weapon_trigger_backups));
	opensauce_persistence_ready = FALSE;
	opensauce_grenade_count = 2;
	opensauce_sound_gain_dirty = FALSE;
	opensauce_pp_bloom_max_color[0] = 1.0f;
	opensauce_pp_bloom_max_color[1] = 1.0f;
	opensauce_pp_bloom_max_color[2] = 1.0f;
	opensauce_pp_bloom_max_color[3] = 1.0f;
	memset(opensauce_pp_effects, 0, sizeof(opensauce_pp_effects));
	memset(opensauce_ui_widgets, 0, sizeof(opensauce_ui_widgets));
	memset(opensauce_runtime_vectors, 0, sizeof(opensauce_runtime_vectors));
	memset(opensauce_lua_pp_overrides, 0, sizeof(opensauce_lua_pp_overrides));
	opensauce_ui_widget_count = 0;
	opensauce_aa_effect_index = NONE;
	opensauce_hud_effect_index = NONE;
	opensauce_aa_icon_index = 0L;
	opensauce_hud_walk = 0.0f;
	opensauce_ctn_time = 0.0f;
	opensauce_aa_icons_bitmap_tag = NONE;
	opensauce_ctn_bitmap_tag = NONE;
	opensauce_lens_dirt_bitmap_tag = NONE;
	opensauce_noise_bitmap_tag = NONE;
	opensauce_visor_tags_resolved = FALSE;
	{
		int vi;
		for (vi = 0; vi < OPENSAUCE_VISOR_LAYER_COUNT; vi++)
			opensauce_visor_bitmap_tags[vi] = NONE;
	}
	opensauce_last_skulls_mask = 0;
	opensauce_last_custom_flags = 0;
	opensauce_speed_hack_log_level = 0;
	opensauce_vehicle_incremental_rate = 0;
	opensauce_biped_incremental_rate = 0;
	opensauce_projectile_incremental_rate = 0;
	opensauce_oddball_baseline_rate = 0;
	opensauce_local_player_log_level = 0;
	opensauce_net_bandwidth = 0;
	opensauce_cl_remote_player_action_queue_limit = 0;
	opensauce_cl_remote_player_action_queue_tick_limit = 0;
	opensauce_leaf_to_leaf_latency = FALSE;
	opensauce_transport_dumping = FALSE;
	opensauce_log_server_player_update_history = FALSE;
	opensauce_use_new_vehicle_update_scheme = FALSE;
	opensauce_use_super_remote_players_action_update = FALSE;
	opensauce_developer_mode = 0;
	opensauce_multiplayer_hit_sound_volume = 0.0f;
	opensauce_multiplayer_draw_teammates_names = FALSE;
	opensauce_error_suppress_all = FALSE;
	opensauce_hud_filter = FALSE;
	global_gravity = OPENSAUCE_DEFAULT_GRAVITY;
}

void opensauce_reset_spv3_session_globals(
	void)
{
	opensauce_local_player_update_rate = 0;
	opensauce_rasterizer_effects_level = 4;
}

void opensauce_map_reset_for_restart(
	void)
{
	long i;

	if (!opensauce_map_is_active)
		return;
	opensauce_restore_weapon_triggers();
	opensauce_reset_sound_gains();
	opensauce_transforms_reset_runtime();
	opensauce_bsp_sets_reset_runtime();
	for (i = 0; i < OPENSAUCE_MAX_PP_EFFECTS; i++)
	{
		opensauce_pp_effects[i].active = FALSE;
		opensauce_pp_effects[i].fade = 0.0f;
		opensauce_pp_effects[i].fade_start = 0.0f;
		opensauce_pp_effects[i].fade_target = 0.0f;
		opensauce_pp_effects[i].fade_duration = 0.0f;
		opensauce_pp_effects[i].fade_elapsed = 0.0f;
	}
	memset(opensauce_runtime_vectors, 0, sizeof(opensauce_runtime_vectors));
	memset(opensauce_lua_pp_overrides, 0, sizeof(opensauce_lua_pp_overrides));
	opensauce_aa_icon_index = 0L;
	opensauce_hud_walk = 0.0f;
	opensauce_ctn_time = 0.0f;
	opensauce_pp_bloom_max_color[0] = 1.0f;
	opensauce_pp_bloom_max_color[1] = 1.0f;
	opensauce_pp_bloom_max_color[2] = 1.0f;
	opensauce_pp_bloom_max_color[3] = 1.0f;
	opensauce_pp_motion_blur_enabled = FALSE;
	opensauce_pp_motion_blur_amount = 0.0f;
	opensauce_pp_bloom_exposure = 1.0f;
	if (cache_subengine_is_spv3())
		opensauce_spv3_cfg_initialized = FALSE;
	global_gravity = OPENSAUCE_DEFAULT_GRAVITY * opensauce_map_gravity_scale;
}

/* ---------- map lifecycle */

boolean opensauce_map_active(
	void)
{
	return opensauce_map_is_active;
}

boolean opensauce_four_grenades_active(
	void)
{
	return opensauce_map_is_active && opensauce_grenade_count > 2;
}

void opensauce_map_on_load(
	byte const *tag_cache,
	unsigned long loaded_bytes)
{
	int32_t tag_count = 0;
	int32_t tag_i;
	uint32_t instances_addr = 0;
	uint32_t table_bytes;
	byte const *instances = NULL;
	boolean yelo_loaded = FALSE;
	boolean efpc_loaded = FALSE;
	float gravity_scale = 1.0f;

	opensauce_reset_runtime_state();
	if (!cache_subengine_is_spv3())
		opensauce_reset_spv3_session_globals();
	if (cache_subengine_is_opensauce())
		opensauce_map_is_active = TRUE;
	if (!tag_cache || loaded_bytes < 0x28UL)
		return;
	memcpy(&instances_addr, tag_cache + 0x00, sizeof(instances_addr));
	memcpy(&tag_count, tag_cache + 0x0C, sizeof(tag_count));
	if (tag_count <= 0 || tag_count > 65535)
		return;
	table_bytes = (uint32_t)tag_count * 0x20U;
	if (!opensauce_cache_slice(tag_cache, loaded_bytes, instances_addr, table_bytes, &instances))
		return;

	for (tag_i = 0; tag_i < tag_count; tag_i++)
	{
		byte const *entry = instances + (size_t)tag_i * 0x20U;
		uint32_t group_tag = 0;
		uint32_t data_addr = 0;

		memcpy(&group_tag, entry + 0x00, sizeof(group_tag));
		memcpy(&data_addr, entry + 0x14, sizeof(data_addr));

		if (group_tag == OPENSAUCE_TAG_GROUP_MATG)
		{
			byte const *matg = NULL;
			uint32_t gcount = 0;

			if (opensauce_cache_slice(tag_cache, loaded_bytes, data_addr, 0x134U, &matg))
			{
				memcpy(&gcount, matg + OPENSAUCE_MATG_GRENADES_OFFSET, sizeof(gcount));
				if (gcount > 2 && gcount <= 4)
					opensauce_grenade_count = (long)gcount;
			}
		}
		else if (group_tag == OPENSAUCE_TAG_GROUP_AVTC)
		{
			opensauce_map_is_active = TRUE;
		}
		else if (group_tag == OPENSAUCE_TAG_GROUP_SCNR)
		{
			byte const *scnr = NULL;
			uint32_t bsp_mod_count = 0;

			if (opensauce_cache_slice(tag_cache, loaded_bytes, data_addr, 0x40U, &scnr))
			{
				short scnr_type = 0;
				memcpy(&scnr_type, scnr + 0x3C, sizeof(scnr_type));
				opensauce_map_is_main_menu = (scnr_type == 2);
			}
			if (opensauce_cache_slice(tag_cache, loaded_bytes, data_addr, 0x514U, &scnr))
			{
				memcpy(&bsp_mod_count, scnr + OPENSAUCE_SCNR_BSP_MODIFIERS_OFFSET, sizeof(bsp_mod_count));
				if (bsp_mod_count > 0)
					opensauce_map_is_active = TRUE;
			}
		}
		else if (group_tag == OPENSAUCE_TAG_GROUP_EFPC && !efpc_loaded)
		{
			efpc_loaded = TRUE;
			opensauce_map_is_active = TRUE;
			opensauce_load_efpc_effects(tag_cache, loaded_bytes, data_addr);
			opensauce_load_efpc_instances(tag_cache, loaded_bytes, data_addr);
		}
		else if (group_tag == OPENSAUCE_TAG_GROUP_YELO && !yelo_loaded)
		{
			byte const *yelo = NULL;
			uint32_t gelo_group = 0;
			int32_t gelo_datum = NONE;

			opensauce_map_is_active = TRUE;
			if (!opensauce_cache_slice(tag_cache, loaded_bytes, data_addr, 0x90U, &yelo))
				continue;

			memcpy(&gravity_scale, yelo + OPENSAUCE_YELO_GRAVITY_SCALE_OFFSET, sizeof(gravity_scale));
			if (opensauce_finite_real(gravity_scale) && gravity_scale > 0.0f && gravity_scale <= 100.0f)
			{
				opensauce_map_gravity_scale = gravity_scale;
				global_gravity = OPENSAUCE_DEFAULT_GRAVITY * gravity_scale;
			}

			opensauce_load_widgets_block(tag_cache, loaded_bytes, yelo + OPENSAUCE_YELO_UI_WIDGETS_OFFSET);

			memcpy(&gelo_group, yelo + OPENSAUCE_YELO_GELO_REF_OFFSET, sizeof(gelo_group));
			memcpy(&gelo_datum, yelo + OPENSAUCE_YELO_GELO_REF_OFFSET + 0x0C, sizeof(gelo_datum));
			if (gelo_datum != NONE && (!gelo_group || gelo_group == OPENSAUCE_TAG_GROUP_GELO))
			{
				uint32_t gelo_index = (uint32_t)gelo_datum & 0xFFFFU;
				if (gelo_index < (uint32_t)tag_count)
				{
					byte const *gentry = instances + (size_t)gelo_index * 0x20U;
					uint32_t g_group = 0;
					uint32_t g_addr = 0;
					byte const *gelo = NULL;

					memcpy(&g_group, gentry + 0x00, sizeof(g_group));
					memcpy(&g_addr, gentry + 0x14, sizeof(g_addr));
					if (g_group == OPENSAUCE_TAG_GROUP_GELO &&
						opensauce_cache_slice(tag_cache, loaded_bytes, g_addr, 0xA4U, &gelo))
					{
						opensauce_load_widgets_block(tag_cache, loaded_bytes, gelo + OPENSAUCE_GELO_UI_WIDGETS_OFFSET);
					}
				}
			}

			yelo_loaded = TRUE;
		}
	}

	opensauce_bsp_sets_on_load(tag_cache, loaded_bytes);
	opensauce_transforms_on_load(tag_cache, loaded_bytes);
	if (opensauce_map_is_active)
	{
		if (opensauce_local_player_update_rate <= 0)
			opensauce_local_player_update_rate = 1;
		if (opensauce_rasterizer_effects_level <= 0)
			opensauce_rasterizer_effects_level = 4;

		if (cache_subengine_is_spv3())
		{
			long saved_skulls;
			long saved_custom;

			saved_skulls = config_integer("spv3.skulls_mask");
			opensauce_spv3_skulls_unpack(saved_skulls);
			opensauce_last_skulls_mask = opensauce_spv3_skulls_pack();

			saved_custom = config_integer("spv3.customization_flags");
			if ((saved_custom & 0x40000000L) != 0)
			{
				opensauce_projectile_incremental_rate = saved_custom & 0xFFL;
				opensauce_biped_incremental_rate = (saved_custom >> 8) & 0x0FL;
				opensauce_use_super_remote_players_action_update = ((saved_custom >> 12) & 1L) != 0;
				opensauce_hud_filter = ((saved_custom >> 13) & 1L) != 0;
			}
			else
			{
				opensauce_projectile_incremental_rate = 15;
			}
			opensauce_last_custom_flags = opensauce_spv3_custom_pack();
			opensauce_persistence_ready = TRUE;
			opensauce_hs_sync_spv3_config();
			opensauce_last_custom_flags = opensauce_spv3_custom_pack();
		}
		error(_error_silent, "opensauce: initialized scenario (gravity=%.4f, widgets=%ld, grenades=%ld)",
			(double)gravity_scale, opensauce_ui_widget_count, opensauce_grenade_count);
	}
}

void opensauce_map_dispose(
	void)
{
	if (opensauce_initc_saved)
	{
		loud_dialog_hack = opensauce_saved_loud_dialog;
		director_camera_switch_fast = opensauce_saved_cam_fast;
		display_precache_progress = opensauce_saved_precache;
		rasterizer_debug_options.soft_filter_enabled = opensauce_saved_soft_filter;
		rasterizer_debug_options.draw_hud_motion_sensor = opensauce_saved_motion_sensor;
		rasterizer_debug_options.f[1] = opensauce_saved_f1;
		opensauce_initc_saved = FALSE;
	}
	opensauce_restore_weapon_triggers();
	opensauce_reset_sound_gains();
	opensauce_bsp_sets_dispose();
	opensauce_transforms_dispose();
	opensauce_reset_runtime_state();
}

void opensauce_hs_tick(
	void)
{
	long i;
	boolean ctn_active = FALSE;

	if (cache_subengine_is_spv3() && opensauce_map_is_active &&
		opensauce_persistence_ready && main_menu_is_active())
	{
		long cur_skulls = opensauce_spv3_skulls_pack();
		long cur_custom = opensauce_spv3_custom_pack();
		char buf[32];

		if (cur_skulls != opensauce_last_skulls_mask)
		{
			opensauce_last_skulls_mask = cur_skulls;
			snprintf(buf, sizeof(buf), "%ld", cur_skulls);
			config_write("spv3.skulls_mask", buf);
		}
		if (cur_custom != opensauce_last_custom_flags)
		{
			opensauce_last_custom_flags = cur_custom;
			snprintf(buf, sizeof(buf), "%ld", cur_custom);
			config_write("spv3.customization_flags", buf);
		}
	}

	for (i = 0; i < OPENSAUCE_MAX_PP_EFFECTS; i++)
	{
		struct opensauce_pp_effect_state *st = &opensauce_pp_effects[i];

		if (st->fade_duration > 0.0f && st->fade_elapsed < st->fade_duration)
		{
			real t;

			st->fade_elapsed += (1.0f / 30.0f);
			t = st->fade_elapsed / st->fade_duration;
			if (t >= 1.0f)
			{
				t = 1.0f;
				st->fade = st->fade_target;
				st->fade_duration = 0.0f;
			}
			else
			{
				st->fade = st->fade_start + (st->fade_target - st->fade_start) * t;
			}
			if (t >= 1.0f && st->fade_target <= 0.01f)
				st->active = FALSE;
		}
		if (st->kind == _opensauce_pp_kind_ctn && st->active && st->fade > 0.01f)
			ctn_active = TRUE;
	}
	if (ctn_active)
	{
		opensauce_ctn_time += (1.0f / 30.0f) / 2.5f;
		if (opensauce_ctn_time > 1.0f)
			opensauce_ctn_time = 1.0f;
	}
	else
	{
		opensauce_ctn_time = 0.0f;
	}
}

void opensauce_hs_get_local_postprocess(
	real *visr,
	real *visr_flare,
	real *thermal,
	real *reflex,
	real *sprint)
{
	real v = 0.0f, vf = 0.0f, th = 0.0f, rx = 0.0f, sp = 0.0f;
	long i;

	if (visr) *visr = 0.0f;
	if (visr_flare) *visr_flare = 0.0f;
	if (thermal) *thermal = 0.0f;
	if (reflex) *reflex = 0.0f;
	if (sprint) *sprint = 0.0f;

	if (!opensauce_map_is_active)
	{
		if (visr) *visr = PIN(opensauce_lua_pp_overrides[0], 0.0f, 1.0f);
		if (visr_flare) *visr_flare = PIN(opensauce_lua_pp_overrides[1], 0.0f, 1.0f);
		if (thermal) *thermal = PIN(opensauce_lua_pp_overrides[2], 0.0f, 1.0f);
		if (reflex) *reflex = PIN(opensauce_lua_pp_overrides[3], 0.0f, 1.0f);
		if (sprint) *sprint = PIN(opensauce_lua_pp_overrides[4], 0.0f, 1.0f);
		return;
	}

	if (!spv3_coop_get_local_postprocess(&v, &vf, &th, &rx, &sp))
	{
		for (i = 0; i < OPENSAUCE_MAX_PP_EFFECTS; i++)
		{
			struct opensauce_pp_effect_state const *st = &opensauce_pp_effects[i];
			real strength;

			if (!st->active || st->kind == _opensauce_pp_kind_none)
				continue;
			strength = PIN(st->fade, 0.0f, 1.0f);
			switch (st->kind)
			{
			case _opensauce_pp_kind_visr:
				if (strength > v) v = strength;
				break;
			case _opensauce_pp_kind_visr_flare:
				if (st->fade > vf) vf = PIN(st->fade, 0.0f, 1.0f);
				break;
			case _opensauce_pp_kind_thermal:
				if (strength > th) th = strength;
				break;
			case _opensauce_pp_kind_reflex:
				if (strength > rx) rx = strength;
				break;
			case _opensauce_pp_kind_sprint:
				if (strength > sp) sp = strength;
				break;
			}
		}
	}
	if (opensauce_lua_pp_overrides[0] > v) v = PIN(opensauce_lua_pp_overrides[0], 0.0f, 1.0f);
	if (opensauce_lua_pp_overrides[1] > vf) vf = PIN(opensauce_lua_pp_overrides[1], 0.0f, 1.0f);
	if (opensauce_lua_pp_overrides[2] > th) th = PIN(opensauce_lua_pp_overrides[2], 0.0f, 1.0f);
	if (opensauce_lua_pp_overrides[3] > rx) rx = PIN(opensauce_lua_pp_overrides[3], 0.0f, 1.0f);
	if (opensauce_lua_pp_overrides[4] > sp) sp = PIN(opensauce_lua_pp_overrides[4], 0.0f, 1.0f);
	if (visr) *visr = v;
	if (visr_flare) *visr_flare = vf;
	if (thermal) *thermal = th;
	if (reflex) *reflex = rx;
	if (sprint) *sprint = sp;
}

/* port: why opensauce_hs_get_postprocess_config gives nothing to draw, or NULL when it may (render.c logs it when it
changes: the Android report of 2026-12-15 had neither the visor nor VISR and no line saying why) */
char const opensauce_hs_not_opensauce_reason[] = "the map is not an OpenSauce map";

char const *opensauce_hs_postprocess_off_reason(void)
{
	boolean spv3_active = cache_subengine_is_spv3() || launchpad_is_spv3_theme_active();

	if (!opensauce_map_is_active)
		return opensauce_hs_not_opensauce_reason;
	if (!opensauce_pp_internal_enabled)
		return spv3_active ? "spv3.post_processing (POST-PROCESSING) is off" : "the map's post-processing is off";
	if (spv3_active && !opensauce_spv3_post_enabled)
		return "spv3.post_processing (POST-PROCESSING) is off";
	return NULL;
}

boolean opensauce_hs_visr_active(
	void)
{
	real visr = 0.0f;
	real visr_flare = 0.0f;
	real thermal = 0.0f;
	real reflex = 0.0f;
	real sprint = 0.0f;

	if (!opensauce_map_is_active || main_menu_is_active() || opensauce_map_is_main_menu)
		return FALSE;
	if (!cache_subengine_is_spv3())
		return FALSE;
	if (!opensauce_spv3_cfg_initialized || opensauce_spv3_cfg_changes != config_changes())
		opensauce_hs_sync_spv3_config();
	if (!opensauce_pp_internal_enabled || !opensauce_spv3_post_enabled ||
		!opensauce_spv3_cfg.visr_thermal_enabled)
		return FALSE;
	opensauce_hs_get_local_postprocess(&visr, &visr_flare, &thermal, &reflex, &sprint);
	return (visr > 0.01f);
}

void opensauce_hs_get_postprocess_config(
	struct opensauce_spv3_postprocess_config *out)
{
	long i;
	boolean spv3_active = cache_subengine_is_spv3();

	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	out->gamma = 1.0f;
	out->bloom_exposure = opensauce_pp_bloom_exposure;

	if (!opensauce_map_is_active)
		return;

	if (spv3_active && (!opensauce_spv3_cfg_initialized || opensauce_spv3_cfg_changes != config_changes()))
		opensauce_hs_sync_spv3_config();

	if (!opensauce_pp_internal_enabled)
		return;
	if (spv3_active && !opensauce_spv3_post_enabled)
		return;

	opensauce_hs_get_local_postprocess(&out->visr, &out->visr_flare,
		&out->thermal, &out->reflex, &out->sprint);

	if (spv3_active && !opensauce_spv3_cfg.visr_thermal_enabled)
	{
		out->visr = 0.0f;
		out->visr_flare = 0.0f;
		out->thermal = 0.0f;
	}

	if (spv3_active)
	{
		out->gamma = opensauce_spv3_cfg.gamma;
		out->colorblind_mode = opensauce_spv3_cfg.colorblind_mode;
		out->deband = opensauce_spv3_cfg.deband;
	}
	if (main_menu_is_active())
		return;

	if (spv3_active)
	{
		out->bloom = opensauce_spv3_cfg.bloom;
		out->bloom_exposure = opensauce_pp_bloom_exposure;
		out->lens_flare = opensauce_spv3_cfg.lens_flare;
		out->lens_dirt = opensauce_spv3_cfg.lens_dirt;
		out->visor = opensauce_spv3_cfg.visor;
		out->film_grain = opensauce_spv3_cfg.film_grain;
		out->sharpening = opensauce_spv3_cfg.sharpening;
		out->adaptive_hdr = opensauce_spv3_cfg.adaptive_hdr;
		out->volumetric = opensauce_spv3_cfg.volumetric;
		out->ssr = opensauce_spv3_cfg.ssr;
		out->visr_thermal_enabled = opensauce_spv3_cfg.visr_thermal_enabled;
		out->mxao_level = opensauce_spv3_cfg.mxao_level;
		out->dof_level = opensauce_spv3_cfg.dof_level;
		out->motion_blur_level = opensauce_spv3_cfg.motion_blur_level;
		out->gbuffer_enabled = opensauce_rasterizer_gbuffer_enabled;
	}

	for (i = 0; i < OPENSAUCE_MAX_PP_EFFECTS; i++)
	{
		struct opensauce_pp_effect_state const *st = &opensauce_pp_effects[i];
		real strength;

		if (!st->active)
			continue;
		strength = PIN(st->fade, 0.0f, 1.0f);
		if (strength <= 0.01f)
			continue;

		switch (st->kind)
		{
		case _opensauce_pp_kind_dof_low:
			if (out->dof_level < 1L) out->dof_level = 1L;
			break;
		case _opensauce_pp_kind_dof_high:
			if (out->dof_level < 2L) out->dof_level = 2L;
			break;
		case _opensauce_pp_kind_mxao_low:
			if (out->mxao_level < 1L) out->mxao_level = 1L;
			break;
		case _opensauce_pp_kind_mxao_high:
			if (out->mxao_level < 2L) out->mxao_level = 2L;
			break;
		case _opensauce_pp_kind_motion_blur_low:
			if (out->motion_blur_level < 1L) out->motion_blur_level = 1L;
			break;
		case _opensauce_pp_kind_motion_blur_high:
			if (out->motion_blur_level < 3L) out->motion_blur_level = 3L;
			break;
		case _opensauce_pp_kind_lens_flare:
			if (strength > out->lens_flare) out->lens_flare = strength;
			break;
		case _opensauce_pp_kind_lens_dirt:
			if (strength > out->lens_dirt) out->lens_dirt = strength;
			break;
		case _opensauce_pp_kind_visor:
			if (strength > out->visor) out->visor = strength;
			break;
		case _opensauce_pp_kind_film_grain:
			if (strength > out->film_grain) out->film_grain = strength;
			break;
		case _opensauce_pp_kind_colorblind_protan:
			out->colorblind_mode = 1L;
			break;
		case _opensauce_pp_kind_colorblind_deutan:
			out->colorblind_mode = 2L;
			break;
		case _opensauce_pp_kind_colorblind_tritan:
			out->colorblind_mode = 3L;
			break;
		case _opensauce_pp_kind_aa_icons:
			if (strength > out->aa_icon_alpha) out->aa_icon_alpha = strength;
			break;
		case _opensauce_pp_kind_ctn:
			if (strength > out->ctn_alpha) out->ctn_alpha = strength;
			break;
		case _opensauce_pp_kind_rain:
			if (strength > out->rain) out->rain = strength;
			break;
		case _opensauce_pp_kind_vignette:
			if (strength > out->vignette) out->vignette = strength;
			break;
		default:
			break;
		}
	}
	out->aa_icon_index = opensauce_aa_icon_index;
	out->ctn_time = opensauce_ctn_time;
	out->hud_walk = opensauce_hud_walk;
	if (spv3_active && out->aa_icon_index == 0L)
	{
		if (out->sprint > 0.01f)
			out->aa_icon_index = 1L;
		else if (out->thermal > 0.01f)
			out->aa_icon_index = 2L;
		else if (out->visr > 0.01f)
			out->aa_icon_index = 4L;
		if (out->aa_icon_index > 0L)
			out->aa_icon_alpha = 1.0f;
	}
	if (out->aa_icon_index > 0L && out->aa_icon_alpha <= 0.01f && out->visor > 0.01f)
		out->aa_icon_alpha = 1.0f;
}

void opensauce_hs_lua_set_postprocess(
	short effect_kind,
	real value)
{
	if (effect_kind >= _opensauce_pp_kind_visr && effect_kind <= _opensauce_pp_kind_sprint)
	{
		real clamped = (value == value) ? PIN(value, 0.0f, 1.0f) : 0.0f;
		opensauce_lua_pp_overrides[effect_kind - _opensauce_pp_kind_visr] = clamped;
	}
}

void opensauce_hs_lua_reset_postprocess(
	void)
{
	memset(opensauce_lua_pp_overrides, 0, sizeof(opensauce_lua_pp_overrides));
}

static void opensauce_ensure_visor_bitmap_tags(void)
{
	int i;

	if (opensauce_visor_tags_resolved || !opensauce_map_is_active)
		return;
	opensauce_visor_tags_resolved = TRUE;
	for (i = 0; i < OPENSAUCE_VISOR_LAYER_COUNT; i++)
		opensauce_visor_bitmap_tags[i] = tag_loaded(BITMAP_GROUP_TAG, opensauce_visor_bitmap_names[i]);
	opensauce_aa_icons_bitmap_tag = tag_loaded(BITMAP_GROUP_TAG,
		"cmt\\postprocess\\gameplay\\spv3_2_hud_aa_icons\\textures\\icons");
	opensauce_ctn_bitmap_tag = tag_loaded(BITMAP_GROUP_TAG,
		"cmt\\postprocess\\gameplay\\spv3_2_hud_visor_fx\\textures\\ctn");
	opensauce_lens_dirt_bitmap_tag = tag_loaded(BITMAP_GROUP_TAG,
		"cmt\\postprocess\\graphics\\lens_dirt_fx\\textures\\lensdirttex_a10");
	if (opensauce_lens_dirt_bitmap_tag == NONE)
		opensauce_lens_dirt_bitmap_tag = tag_loaded(BITMAP_GROUP_TAG,
			"cmt\\postprocess\\graphics\\lens_dirt_fx\\textures\\lensdirttex_c10");
	if (opensauce_lens_dirt_bitmap_tag == NONE)
		opensauce_lens_dirt_bitmap_tag = tag_loaded(BITMAP_GROUP_TAG,
			"cmt\\postprocess\\bitmaps\\lensdirtchap");
	opensauce_noise_bitmap_tag = tag_loaded(BITMAP_GROUP_TAG,
		"cmt\\postprocess\\bitmaps\\rgb_noise");
}

long opensauce_hs_get_visor_bitmap_tag(
	int slot)
{
	if (slot < 0 || slot >= OPENSAUCE_VISOR_LAYER_COUNT || !opensauce_map_is_active)
		return NONE;
	opensauce_ensure_visor_bitmap_tags();
	return opensauce_visor_bitmap_tags[slot];
}

boolean opensauce_hs_has_visor_bitmaps(
	void)
{
	int i;

	if (!opensauce_map_is_active)
		return FALSE;
	opensauce_ensure_visor_bitmap_tags();
	for (i = 0; i < OPENSAUCE_VISOR_LAYER_COUNT; i++)
	{
		if (opensauce_visor_bitmap_tags[i] != NONE)
			return TRUE;
	}
	return FALSE;
}

long opensauce_hs_get_aa_icons_bitmap_tag(
	void)
{
	if (!opensauce_map_is_active)
		return NONE;
	opensauce_ensure_visor_bitmap_tags();
	return opensauce_aa_icons_bitmap_tag;
}

long opensauce_hs_get_ctn_bitmap_tag(
	void)
{
	if (!opensauce_map_is_active)
		return NONE;
	opensauce_ensure_visor_bitmap_tags();
	return opensauce_ctn_bitmap_tag;
}

long opensauce_hs_get_lens_dirt_bitmap_tag(
	void)
{
	if (!opensauce_map_is_active)
		return NONE;
	opensauce_ensure_visor_bitmap_tags();
	return opensauce_lens_dirt_bitmap_tag;
}

long opensauce_hs_get_noise_bitmap_tag(
	void)
{
	if (!opensauce_map_is_active)
		return NONE;
	opensauce_ensure_visor_bitmap_tags();
	return opensauce_noise_bitmap_tag;
}

/* ---------- hs evaluators */

void opensauce_hs_abs_real_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		real v = args[0].real_value;
		hs_return(thread_index, opensauce_real_to_hs((real)fabs((double)v)));
	}
}

boolean opensauce_open_scripted_ui_widget(
	char const *widget_name)
{
	long i;

	if (!widget_name || !widget_name[0])
		return FALSE;
	for (i = 0; i < opensauce_ui_widget_count; i++)
	{
		if (opensauce_stricmp(opensauce_ui_widgets[i].name, widget_name) == 0 &&
			tag_index_is_group(opensauce_ui_widgets[i].tag_index, OPENSAUCE_TAG_GROUP_DELA))
		{
			return ui_widget_load_by_name_or_tag(
				NULL,
				opensauce_ui_widgets[i].tag_index,
				NULL,
				0,
				NONE,
				NONE,
				NONE) != NULL;
		}
	}
	return FALSE;
}

void opensauce_hs_display_scripted_ui_widget_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		char const *widget_name = args[0].string_value;

		/* port: (an SPV3 loadout screen, Firefight's loadout_f or a
		campaign level's: co-op's players are shown it too, spv3_coop.c) */
		if (spv3_fiesta_skip_loadout_ui(widget_name))
			;
		else if (opensauce_open_scripted_ui_widget(widget_name) && widget_name)
			spv3_coop_host_note_loadout_ui_opened(widget_name);
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_object_data_get_real_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		struct object_datum const *obj = object_try_and_get(args[0].long_value);
		char const *key = args[1].string_value;
		char const *subkey = args[2].string_value;
		real result = 0.0f;

		if (obj && key)
		{
			char sub = (subkey && subkey[0]) ? (char)tolower((unsigned char)subkey[0]) : '\0';

			if (opensauce_stricmp(key, "current_shield") == 0)
				result = obj->object.shield_vitality;
			else if (opensauce_stricmp(key, "current_vitality") == 0)
				result = obj->object.body_vitality;
			else if (opensauce_stricmp(key, "maximum_vitality") == 0)
				result = obj->object.maximum_body_vitality;
			else if (opensauce_stricmp(key, "maximum_shield") == 0)
				result = obj->object.maximum_shield_vitality;
			else if (opensauce_stricmp(key, "forward") == 0)
			{
				if (sub == 'x') result = obj->object.forward.i;
				else if (sub == 'y') result = obj->object.forward.j;
				else if (sub == 'z') result = obj->object.forward.k;
			}
			else if (opensauce_stricmp(key, "transitional_velocity") == 0 ||
				opensauce_stricmp(key, "translational_velocity") == 0)
			{
				if (sub == 'x') result = obj->object.translational_velocity.i;
				else if (sub == 'y') result = obj->object.translational_velocity.j;
				else if (sub == 'z') result = obj->object.translational_velocity.k;
			}
			else if (opensauce_stricmp(key, "function_out") == 0)
			{
				if (sub >= 'a' && sub <= 'd')
					result = obj->object.outgoing_function_values[sub - 'a'];
			}
		}
		hs_return(thread_index, opensauce_real_to_hs(result));
	}
}

void opensauce_hs_object_data_set_real_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		struct object_datum *obj = object_try_and_get(args[0].long_value);
		char const *key = args[1].string_value;
		char const *subkey = args[2].string_value;
		real value = args[3].real_value;

		if (obj && key && (value == value) && value > -1.0e30f && value < 1.0e30f)
		{
			if (opensauce_stricmp(key, "current_shield") == 0)
			{
				obj->object.shield_vitality = value;
				obj->object.force_shield_update = TRUE;
			}
			else if (opensauce_stricmp(key, "current_vitality") == 0 ||
				opensauce_stricmp(key, "current_health") == 0)
			{
				obj->object.body_vitality = value;
			}
			else if (opensauce_stricmp(key, "transitional_velocity") == 0 ||
				opensauce_stricmp(key, "translational_velocity") == 0)
			{
				char sub = (subkey && subkey[0]) ? (char)tolower((unsigned char)subkey[0]) : '\0';

				if (sub == 'x')
					obj->object.translational_velocity.i = value;
				else if (sub == 'y')
					obj->object.translational_velocity.j = value;
				else if (sub == 'z')
					obj->object.translational_velocity.k = value;
			}
		}
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_objects_distance_to_object_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		long list_index = args[0].long_value;
		long target_index = args[1].long_value;
		real minimum_distance = -1.0f;
		real_point3d target_pos;

		if (list_index != NONE && target_index != NONE && object_try_and_get(target_index))
		{
			long ref = NONE;
			long item_index;

			object_get_origin(target_index, &target_pos);
			for (item_index = object_list_get_first(list_index, &ref);
				item_index != NONE;
				item_index = object_list_get_next(list_index, &ref))
			{
				real_point3d item_pos;
				real dx;
				real dy;
				real dz;
				real dist;

				if (!object_try_and_get(item_index))
					continue;
				object_get_origin(item_index, &item_pos);
				dx = item_pos.x - target_pos.x;
				dy = item_pos.y - target_pos.y;
				dz = item_pos.z - target_pos.z;
				dist = (real)sqrt((double)dx * (double)dx + (double)dy * (double)dy + (double)dz * (double)dz);
				if (minimum_distance < 0.0f || dist < minimum_distance)
					minimum_distance = dist;
			}
		}
		hs_return(thread_index, opensauce_real_to_hs(minimum_distance));
	}
}

void opensauce_hs_physics_set_gravity_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		real scale = args[0].real_value;

		if (scale == scale && scale >= 0.0f && scale <= 100.0f)
			global_gravity = OPENSAUCE_DEFAULT_GRAVITY * scale;
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_play_bink_movie_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		if (args[0].string_value && args[0].string_value[0])
			error(_error_silent, "opensauce: skipping bink movie '%s'", args[0].string_value);
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_player_data_get_object_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		struct player_datum const *player = opensauce_player_get(args[0].short_value);
		char const *key = args[1].string_value;
		long result = NONE;

		if (player && key && opensauce_stricmp(key, "slave_unit") == 0)
			result = player->unit_index;
		hs_return(thread_index, result);
	}
}

void opensauce_hs_player_data_set_real_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		struct player_datum *player = opensauce_player_get(args[0].short_value);
		char const *key = args[1].string_value;

		if (player && key && opensauce_stricmp(key, "speed") == 0 &&
			opensauce_finite_real(args[2].real_value) && args[2].real_value >= 0.0f && args[2].real_value <= 100.0f)
			player->speed_multiplier = args[2].real_value;
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_pp_bloom_set_maximum_color_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		if (opensauce_finite_real(args[0].real_value)) opensauce_pp_bloom_max_color[0] = args[0].real_value;
		if (opensauce_finite_real(args[1].real_value)) opensauce_pp_bloom_max_color[1] = args[1].real_value;
		if (opensauce_finite_real(args[2].real_value)) opensauce_pp_bloom_max_color[2] = args[2].real_value;
		if (opensauce_finite_real(args[3].real_value)) opensauce_pp_bloom_max_color[3] = args[3].real_value;
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_pp_get_effect_instance_current_fade_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		short idx = args[0].short_value;
		real fade = 0.0f;

		if (idx >= 0 && idx < OPENSAUCE_MAX_PP_EFFECTS)
			fade = opensauce_pp_effects[idx].fade;
		hs_return(thread_index, opensauce_real_to_hs(fade));
	}
}

void opensauce_hs_pp_set_effect_instance_active_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		short idx = args[0].short_value;

		if (idx >= 0 && idx < OPENSAUCE_MAX_PP_EFFECTS)
		{
			boolean active = args[1].boolean_value ? TRUE : FALSE;

			opensauce_pp_effects[idx].active = active;
			if (!active && opensauce_pp_effects[idx].fade_duration <= 0.0f)
				opensauce_pp_effects[idx].fade = 0.0f;
			else if (active && opensauce_pp_effects[idx].fade <= 0.0f &&
				opensauce_pp_effects[idx].fade_duration <= 0.0f)
				opensauce_pp_effects[idx].fade = 1.0f;
		}
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_pp_set_effect_instance_fade_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		short idx = args[0].short_value;
		real start_val = args[1].real_value;
		real end_val = args[2].real_value;
		real duration = args[3].real_value;

		if (idx >= 0 && idx < OPENSAUCE_MAX_PP_EFFECTS &&
			opensauce_finite_real(start_val) && opensauce_finite_real(end_val))
		{
			if (opensauce_finite_real(duration) && duration > 0.02f)
			{
				opensauce_pp_effects[idx].fade_start = PIN(start_val, 0.0f, 1.0f);
				opensauce_pp_effects[idx].fade_target = PIN(end_val, 0.0f, 1.0f);
				opensauce_pp_effects[idx].fade_duration = duration;
				opensauce_pp_effects[idx].fade_elapsed = 0.0f;
				opensauce_pp_effects[idx].fade = opensauce_pp_effects[idx].fade_start;
			}
			else if (duration == duration)
			{
				opensauce_pp_effects[idx].fade_duration = 0.0f;
				opensauce_pp_effects[idx].fade = PIN(end_val, 0.0f, 1.0f);
			}
		}
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_pp_set_effect_shader_variable_integer_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		short effect_idx = args[0].short_value;
		short var_idx = args[1].short_value;
		long target_val = args[2].long_value;

		if (opensauce_aa_effect_index != NONE && effect_idx == opensauce_aa_effect_index && var_idx == 0)
			opensauce_aa_icon_index = PIN(target_val, 0L, 7L);
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_pp_set_effect_shader_variable_real_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		short effect_idx = args[0].short_value;
		short var_idx = args[1].short_value;
		real v0 = args[2].real_value;

		if (opensauce_hud_effect_index != NONE && effect_idx == opensauce_hud_effect_index && var_idx == 0 &&
			opensauce_finite_real(v0))
			opensauce_hud_walk = PIN(v0, 0.0f, 1.0f);
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_scenario_faux_zone_switch_sky_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		(void)args;
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_sound_set_music_gain_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		sound_class_set_gain("music", args[0].real_value, 0);
		opensauce_sound_gain_dirty = TRUE;
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_structure_bsp_set_sky_set_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		boolean ok = opensauce_bsp_sets_set_sky_set(args[0].short_value, args[1].string_value);
		hs_return(thread_index, ok ? TRUE : FALSE);
	}
}

void opensauce_hs_unit_data_get_integer_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		long unit_index = args[0].long_value;
		struct unit_datum const *unit = unit_try_and_get(unit_index);
		char const *key = args[1].string_value;
		long result = 0;

		if (unit && key)
		{
			if (opensauce_stricmp(key, "current_grenade_index") == 0)
				result = (long)(signed char)unit->unit.current_grenade_index;
			else if (opensauce_stricmp(key, "current_weapon_index") == 0)
				result = (long)unit->unit.current_weapon_index;
			else if (opensauce_stricmp(key, "total_grenade_count[frag]") == 0)
				result = (long)(unsigned char)unit->unit.grenade_counts[0];
			else if (opensauce_stricmp(key, "total_grenade_count[plasma]") == 0)
				result = (long)(unsigned char)unit->unit.grenade_counts[1];
			else if (opensauce_stricmp(key, "total_grenade_count[custom2]") == 0)
				result = (long)mcc_grenades_get(unit_index, 2);
			else if (opensauce_stricmp(key, "total_grenade_count[custom3]") == 0)
				result = (long)mcc_grenades_get(unit_index, 3);
			else if (opensauce_stricmp(key, "vehicle_seat_index") == 0)
				result = (long)(unsigned short)unit->unit.parent_seat_index;
			else if (opensauce_stricmp(key, "zoom_level") == 0)
				result = (long)(unsigned char)unit->unit.current_zoom_level;
		}
		hs_return(thread_index, result);
	}
}

void opensauce_hs_unit_data_get_object_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		struct unit_datum const *unit = unit_try_and_get(args[0].long_value);
		char const *key = args[1].string_value;
		long result = NONE;

		if (unit && key)
		{
			if (opensauce_stricmp(key, "weapon0") == 0) result = unit->unit.weapon_object_indices[0];
			else if (opensauce_stricmp(key, "weapon1") == 0) result = unit->unit.weapon_object_indices[1];
			else if (opensauce_stricmp(key, "weapon2") == 0) result = unit->unit.weapon_object_indices[2];
			else if (opensauce_stricmp(key, "weapon3") == 0) result = unit->unit.weapon_object_indices[3];
		}
		hs_return(thread_index, result);
	}
}

void opensauce_hs_unit_data_get_real_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		struct unit_datum const *unit = unit_try_and_get(args[0].long_value);
		char const *key = args[1].string_value;
		real result = 0.0f;

		if (unit && key)
		{
			if (opensauce_stricmp(key, "camo_power") == 0)
				result = unit->unit.active_camouflage;
			else if (opensauce_stricmp(key, "driver_power") == 0)
				result = unit->unit.seat_power[0];
			else if (opensauce_stricmp(key, "gunner_power") == 0)
				result = unit->unit.seat_power[1];
			else if (opensauce_stricmp(key, "integrated_light_toggle_power") == 0)
				result = unit->unit.integrated_light_battery;
			else if (opensauce_stricmp(key, "integrated_light_power") == 0)
				result = unit->unit.integrated_light_power;
		}
		hs_return(thread_index, opensauce_real_to_hs(result));
	}
}

void opensauce_hs_unit_data_set_integer_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		long unit_index = args[0].long_value;
		struct unit_datum *unit = unit_try_and_get(unit_index);
		char const *key = args[1].string_value;
		long val = args[2].long_value;

		if (unit && key)
		{
			if (opensauce_stricmp(key, "total_grenade_count[frag]") == 0)
				unit->unit.grenade_counts[0] = (char)PIN(val, 0, 127);
			else if (opensauce_stricmp(key, "total_grenade_count[plasma]") == 0)
				unit->unit.grenade_counts[1] = (char)PIN(val, 0, 127);
			else if (opensauce_stricmp(key, "total_grenade_count[custom2]") == 0)
				mcc_grenades_set(unit_index, 2, (short)PIN(val, 0, 127));
			else if (opensauce_stricmp(key, "total_grenade_count[custom3]") == 0)
				mcc_grenades_set(unit_index, 3, (short)PIN(val, 0, 127));
		}
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_unit_data_set_real_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		struct unit_datum *unit = unit_try_and_get(args[0].long_value);
		char const *key = args[1].string_value;
		real val = args[2].real_value;

		if (unit && key && (val == val) && val > -1.0e30f && val < 1.0e30f)
		{
			if (opensauce_stricmp(key, "driver_power") == 0)
				unit->unit.seat_power[0] = PIN(val, 0.0f, 1.0f);
			else if (opensauce_stricmp(key, "gunner_power") == 0)
				unit->unit.seat_power[1] = PIN(val, 0.0f, 1.0f);
			else if (opensauce_stricmp(key, "integrated_light_toggle_power") == 0)
				unit->unit.integrated_light_battery = PIN(val, 0.0f, 1.0f);
			else if (opensauce_stricmp(key, "integrated_light_power") == 0)
				unit->unit.integrated_light_power = PIN(val, 0.0f, 1.0f);
			else if (opensauce_stricmp(key, "camo_power") == 0)
				unit->unit.active_camouflage = val < 0.0f ? 0.0f : val;
		}
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_weapon_data_get_real_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		struct weapon_datum const *weapon = weapon_try_and_get(args[0].long_value);
		char const *key = args[1].string_value;
		real result = 0.0f;

		if (weapon && key)
		{
			if (opensauce_stricmp(key, "age") == 0)
				result = weapon->weapon.age;
			else if (opensauce_stricmp(key, "heat") == 0)
				result = weapon->weapon.heat;
			else if (opensauce_stricmp(key, "illumination") == 0)
				result = weapon->weapon.triggers[0].illumination;
		}
		hs_return(thread_index, opensauce_real_to_hs(result));
	}
}

void opensauce_hs_weapon_data_set_real_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		struct weapon_datum *weapon = weapon_try_and_get(args[0].long_value);
		char const *key = args[1].string_value;
		real val = args[2].real_value;

		if (weapon && key && opensauce_finite_real(val))
		{
			if (opensauce_stricmp(key, "age") == 0)
				weapon->weapon.age = val;
			else if (opensauce_stricmp(key, "heat") == 0)
				weapon->weapon.heat = val;
			else if (opensauce_stricmp(key, "illumination") == 0)
				weapon->weapon.triggers[0].illumination = val;
		}
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_weapon_data_trigger_set_real_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		struct weapon_datum *weapon = weapon_try_and_get(args[0].long_value);
		long trigger_index = args[1].long_value;
		char const *key = args[2].string_value;
		char const *subkey = args[3].string_value;
		real val = args[4].real_value;

		if (weapon && weapon->definition_index != NONE && key &&
			opensauce_finite_real(val) && val >= 0.0f && val <= 1000.0f)
		{
			char const *wname = tag_get_name(weapon->definition_index);

			if (spv3_coop_note_host_weapon_trigger(weapon->definition_index, wname, trigger_index, key, subkey, val))
			{
				hs_return(thread_index, 0);
				return;
			}
			{
			struct weapon_definition *def = (struct weapon_definition *)tag_get(
				WEAPON_DEFINITION_TAG, weapon->definition_index);

			if (def && trigger_index >= 0 && trigger_index < def->weapon.triggers.count)
			{
				struct weapon_trigger_definition *trigger = TAG_BLOCK_GET_ELEMENT(
					&def->weapon.triggers, trigger_index, struct weapon_trigger_definition);
				boolean modifying = (opensauce_stricmp(key, "rounds_per_second") == 0 ||
					opensauce_stricmp(key, "spew_time") == 0);

				if (modifying)
				{
					int bk_i;
					boolean have_bk = FALSE;
					int free_bk = NONE;

					for (bk_i = 0; bk_i < OPENSAUCE_MAX_WEAPON_TRIGGER_BACKUPS; bk_i++)
					{
						if (opensauce_weapon_trigger_backups[bk_i].used)
						{
							if (opensauce_weapon_trigger_backups[bk_i].tag_index == weapon->definition_index &&
								opensauce_weapon_trigger_backups[bk_i].trigger_index == trigger_index)
							{
								have_bk = TRUE;
								break;
							}
						}
						else if (free_bk == NONE)
						{
							free_bk = bk_i;
						}
					}
					if (!have_bk && free_bk != NONE)
					{
						opensauce_weapon_trigger_backups[free_bk].used = TRUE;
						opensauce_weapon_trigger_backups[free_bk].tag_index = weapon->definition_index;
						opensauce_weapon_trigger_backups[free_bk].trigger_index = trigger_index;
						opensauce_weapon_trigger_backups[free_bk].initial_rof = trigger->initial_rate_of_fire;
						opensauce_weapon_trigger_backups[free_bk].final_rof = trigger->final_rate_of_fire;
						opensauce_weapon_trigger_backups[free_bk].spew_time = trigger->spew_time;
					}
				}
				if (opensauce_stricmp(key, "rounds_per_second") == 0)
				{
					if (!subkey || !subkey[0])
					{
						trigger->initial_rate_of_fire = val;
						trigger->final_rate_of_fire = val;
					}
					else if (opensauce_stricmp(subkey, "lower") == 0)
						trigger->initial_rate_of_fire = val;
					else if (opensauce_stricmp(subkey, "upper") == 0)
						trigger->final_rate_of_fire = val;
				}
				else if (opensauce_stricmp(key, "spew_time") == 0)
				{
					trigger->spew_time = val;
				}
			}
			}
		}
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_bit_test_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		unsigned long bits = (unsigned long)args[0].long_value;
		short bit_index = args[1].short_value;
		boolean result = (bit_index >= 0 && bit_index < 32 && ((bits & (1UL << bit_index)) != 0));

		hs_return(thread_index, result ? TRUE : FALSE);
	}
}

void opensauce_hs_bit_toggle_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		unsigned long bits = (unsigned long)args[0].long_value;
		short bit_index = args[1].short_value;
		boolean set_bit = args[2].boolean_value;

		if (bit_index >= 0 && bit_index < 32)
		{
			if (set_bit)
				bits |= (1UL << bit_index);
			else
				bits &= ~(1UL << bit_index);
		}
		hs_return(thread_index, (long)bits);
	}
}

void opensauce_hs_object_data_set_vector_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		struct object_datum *obj = object_try_and_get(args[0].long_value);
		char const *key = args[1].string_value;
		short vec_index = args[2].short_value;
		boolean ok = FALSE;

		if (obj && key && vec_index >= 0 && vec_index < OPENSAUCE_MAX_RUNTIME_VECTORS)
		{
			struct opensauce_runtime_vector const *vec = &opensauce_runtime_vectors[vec_index];

			if (opensauce_finite_real(vec->x) && opensauce_finite_real(vec->y) && opensauce_finite_real(vec->z))
			{
				if (opensauce_stricmp(key, "position") == 0)
				{
					obj->object.position.x = vec->x;
					obj->object.position.y = vec->y;
					obj->object.position.z = vec->z;
					ok = TRUE;
				}
				else if (opensauce_stricmp(key, "velocity") == 0 ||
					opensauce_stricmp(key, "translational_velocity") == 0 ||
					opensauce_stricmp(key, "transitional_velocity") == 0)
				{
					obj->object.translational_velocity.i = vec->x;
					obj->object.translational_velocity.j = vec->y;
					obj->object.translational_velocity.k = vec->z;
					ok = TRUE;
				}
				else if (opensauce_stricmp(key, "angular_velocity") == 0)
				{
					obj->object.angular_velocity.i = vec->x;
					obj->object.angular_velocity.j = vec->y;
					obj->object.angular_velocity.k = vec->z;
					ok = TRUE;
				}
				else if (opensauce_stricmp(key, "forward") == 0 || opensauce_stricmp(key, "up") == 0)
				{
					real len_sq = vec->x * vec->x + vec->y * vec->y + vec->z * vec->z;
					if (opensauce_finite_real(len_sq) && len_sq >= 1.0e-8f)
					{
						real inv_len = 1.0f / (real)sqrt((double)len_sq);
						if (opensauce_stricmp(key, "forward") == 0)
						{
							obj->object.forward.i = vec->x * inv_len;
							obj->object.forward.j = vec->y * inv_len;
							obj->object.forward.k = vec->z * inv_len;
						}
						else
						{
							obj->object.up.i = vec->x * inv_len;
							obj->object.up.j = vec->y * inv_len;
							obj->object.up.k = vec->z * inv_len;
						}
						ok = TRUE;
					}
				}
			}
		}
		hs_return(thread_index, ok ? TRUE : FALSE);
	}
}

void opensauce_hs_pp_bloom_set_exposure_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		if (opensauce_finite_real(args[0].real_value) && args[0].real_value >= 0.0f)
			opensauce_pp_bloom_exposure = args[0].real_value;
		(void)args[1].real_value;
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_sound_set_effects_gain_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		real gain = args[0].real_value;
		unsigned long i;

		for (i = 0; i < (unsigned long)(sizeof(opensauce_sound_effect_classes) / sizeof(opensauce_sound_effect_classes[0])); i++)
			sound_class_set_gain(opensauce_sound_effect_classes[i], gain, 0);
		opensauce_sound_gain_dirty = TRUE;
		hs_return(thread_index, 0);
	}
}

void opensauce_hs_structure_bsp_set_lightmap_set_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		boolean ok = opensauce_bsp_sets_set_lightmap_set(args[0].short_value, args[1].string_value);
		hs_return(thread_index, ok ? TRUE : FALSE);
	}
}

void opensauce_hs_ai_transform_actor_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		boolean ok = opensauce_transforms_transform_actor(
			args[0].long_value,
			args[1].string_value,
			args[2].string_value);
		hs_return(thread_index, ok ? TRUE : FALSE);
	}
}

void opensauce_hs_ai_transform_actors_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		boolean ok = opensauce_transforms_transform_actors(
			args[0].long_value,
			args[1].string_value,
			args[2].string_value);
		hs_return(thread_index, ok ? TRUE : FALSE);
	}
}

void opensauce_hs_ai_transform_actors_by_type_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		boolean ok = opensauce_transforms_transform_actors_by_type(
			args[0].long_value,
			args[1].long_value,
			args[2].string_value,
			args[3].string_value);
		hs_return(thread_index, ok ? TRUE : FALSE);
	}
}

void opensauce_hs_ai_actor_is_transforming_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		boolean transforming = opensauce_transforms_actor_is_transforming(args[0].long_value);
		hs_return(thread_index, transforming ? TRUE : FALSE);
	}
}

void opensauce_hs_runtime_vector_set_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	union opensauce_hs_arg const *args =
		(union opensauce_hs_arg const *)hs_macro_function_evaluate(function_index, thread_index, initialize);

	if (args)
	{
		short vec_index = args[0].short_value;
		char const *op = args[1].string_value;
		real x = args[2].real_value;
		real y = args[3].real_value;
		real z = args[4].real_value;
		boolean ok = FALSE;

		if (op && vec_index >= 0 && vec_index < OPENSAUCE_MAX_RUNTIME_VECTORS &&
			opensauce_finite_real(x) && opensauce_finite_real(y) && opensauce_finite_real(z))
		{
			struct opensauce_runtime_vector *vec = &opensauce_runtime_vectors[vec_index];

			if (opensauce_stricmp(op, "=") == 0 || opensauce_stricmp(op, "set") == 0)
			{
				vec->x = x;
				vec->y = y;
				vec->z = z;
				ok = TRUE;
			}
			else if (opensauce_stricmp(op, "+") == 0 || opensauce_stricmp(op, "+=") == 0 || opensauce_stricmp(op, "add") == 0)
			{
				vec->x += x;
				vec->y += y;
				vec->z += z;
				ok = TRUE;
			}
			else if (opensauce_stricmp(op, "-") == 0 || opensauce_stricmp(op, "-=") == 0 || opensauce_stricmp(op, "subtract") == 0)
			{
				vec->x -= x;
				vec->y -= y;
				vec->z -= z;
				ok = TRUE;
			}
			else if (opensauce_stricmp(op, "*") == 0 || opensauce_stricmp(op, "*=") == 0 || opensauce_stricmp(op, "multiply") == 0)
			{
				vec->x *= x;
				vec->y *= y;
				vec->z *= z;
				ok = TRUE;
			}
			else if (opensauce_stricmp(op, "/") == 0 || opensauce_stricmp(op, "/=") == 0 || opensauce_stricmp(op, "divide") == 0)
			{
				vec->x = (x != 0.0f) ? (vec->x / x) : 0.0f;
				vec->y = (y != 0.0f) ? (vec->y / y) : 0.0f;
				vec->z = (z != 0.0f) ? (vec->z / z) : 0.0f;
				ok = TRUE;
			}
		}
		hs_return(thread_index, ok ? TRUE : FALSE);
	}
}

void opensauce_hs_opence_ui_evaluate(
	short function_index,
	long thread_index,
	boolean initialize)
{
	(void)function_index;
	(void)initialize;
	launchpad_return_to_screen();
	hs_return(thread_index, 0);
}

/* ---------- VISR's classes */

/* the view being drawn: whether VISR is seen in it, and its player's team */
static boolean opensauce_visr_classes_active;
static long opensauce_visr_player_unit = NONE;
static short opensauce_visr_player_team = NONE;

void opensauce_hs_visr_window(
	short local_player_index,
	boolean active)
{
	opensauce_visr_classes_active = active;
	opensauce_visr_player_unit = NONE;
	opensauce_visr_player_team = NONE;
	if (active && local_player_index >= 0 && local_player_index < MAXIMUM_NUMBER_OF_LOCAL_PLAYERS)
	{
		long player_index = local_player_get_player_index(local_player_index);

		/* (the player's team, which its unit is given, and is there before it: players.c) */
		if (player_index != NONE)
		{
			struct player_datum const *player = player_get(player_index);

			opensauce_visr_player_unit = player->unit_index;
			opensauce_visr_player_team = (short)player->team_index;
		}
	}
	return;
}

long opensauce_hs_visr_model_class(
	long object_index,
	boolean first_person)
{
	struct object_datum const *object;
	short depth;

	if (!opensauce_visr_classes_active)
		return NONE;
	/* (the player's own arms and weapon) */
	if (first_person)
		return _visr_class_friend;
	/* (an object's index has an identifier: a flag's or a hill's model is
	drawn with 1, and the sky's with none) */
	if (object_index == NONE || !(object_index >> 16))
		return NONE;
	object = object_try_and_get(object_index);
	if (!object)
		return NONE;
	/* an item held, or anything else on a unit: the unit's class */
	for (depth = 0;
		depth < 4 && !TEST_FLAG(_object_mask_unit, object->object.type) &&
		object->object.parent_object_index != NONE;
		depth++)
	{
		struct object_datum const *parent = object_try_and_get(object->object.parent_object_index);

		if (!parent || !TEST_FLAG(_object_mask_unit, parent->object.type))
			break;
		object_index = object->object.parent_object_index;
		object = parent;
	}
	if (TEST_FLAG(_object_mask_unit, object->object.type))
	{
		short team = object->object.owner_team_index;

		if (TEST_FLAG(object->object.damage_flags, _object_dead_bit))
			return _visr_class_world;
		if (object_index == opensauce_visr_player_unit)
			return _visr_class_friend;
		/* (the campaign's humans are the player's friends whether or not its script made them allies: a10's crew) */
		if (!game_engine_running() && (team == _game_team_player || team == _game_team_human))
			return _visr_class_friend;
		if (team == NONE || opensauce_visr_player_team == NONE)
			return _visr_class_enemy;
		return game_team_is_enemy(opensauce_visr_player_team, team) ? _visr_class_enemy : _visr_class_friend;
	}
	if (TEST_FLAG(_object_mask_item, object->object.type))
		return _visr_class_item;
	/* (a projectile is mostly see-through: what is behind it keeps its class) */
	if (TEST_FLAG(_object_mask_projectile, object->object.type))
		return NONE;
	return _visr_class_world;
}
