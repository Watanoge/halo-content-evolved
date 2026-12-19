/*
OPENSAUCE_HS.H

Native OpenSauce / SPV3 HaloScript evaluator functions, external globals,
and yelo scenario initialization for OpenCE.
*/

#ifndef __OPENSAUCE_HS_H
#define __OPENSAUCE_HS_H
#pragma once

#include "cseries.h"

#ifdef __cplusplus
extern "C" {
#endif

extern boolean opensauce_pp_motion_blur_enabled;
extern real opensauce_pp_motion_blur_amount;
extern boolean opensauce_pp_internal_enabled;
extern boolean opensauce_pp_external_enabled;
extern boolean opensauce_pp_fxaa_enabled;
extern boolean opensauce_rasterizer_gbuffer_enabled;
extern boolean opensauce_rasterizer_effect_depth_fade;

struct opensauce_spv3_postprocess_config
{
	real visr;
	real visr_flare;
	real thermal;
	real reflex;
	real sprint;
	real bloom;
	real bloom_exposure;
	real lens_flare;
	real lens_dirt;
	real visor;
	real film_grain;
	real sharpening;
	real gamma;
	real adaptive_hdr;
	real deband;
	real volumetric;
	real ssr;
	long mxao_level;        /* 0=off, 1=low, 2=high */
	long dof_level;         /* 0=off, 1=low, 2=high */
	long motion_blur_level; /* 0=off, 1=low, 2=mid, 3=high */
	long colorblind_mode;   /* 0=off, 1=protanopia, 2=deuteranopia, 3=tritanopia */
	boolean gbuffer_enabled;
	boolean visr_thermal_enabled;
	long aa_icon_index;     /* 0=none, 1=sprint, 2=thermal, 3=radar, 4=visr, 5=regen, 6=sword, 7=speed */
	real aa_icon_alpha;     /* 0..1 */
	real ctn_alpha;         /* 0..1 */
	real ctn_time;          /* 0..1 crossfade */
	real hud_walk;          /* 0..1 */
	real rain;              /* 0..1 */
	real vignette;          /* 0..1 */
};

extern long opensauce_speed_hack_log_level;
extern long opensauce_vehicle_incremental_rate;
extern long opensauce_biped_incremental_rate;
extern long opensauce_projectile_incremental_rate;
extern long opensauce_oddball_baseline_rate;
extern long opensauce_local_player_update_rate;
extern long opensauce_local_player_log_level;
extern long opensauce_net_bandwidth;
extern long opensauce_cl_remote_player_action_queue_limit;
extern long opensauce_cl_remote_player_action_queue_tick_limit;
extern boolean opensauce_leaf_to_leaf_latency;
extern boolean opensauce_transport_dumping;
extern boolean opensauce_log_server_player_update_history;
extern boolean opensauce_use_new_vehicle_update_scheme;
extern boolean opensauce_use_super_remote_players_action_update;
extern short opensauce_developer_mode;
extern real opensauce_multiplayer_hit_sound_volume;
extern boolean opensauce_multiplayer_draw_teammates_names;
extern boolean opensauce_error_suppress_all;
extern short opensauce_rasterizer_effects_level;
extern boolean opensauce_hud_filter;

boolean opensauce_map_active(
	void);

boolean opensauce_four_grenades_active(
	void);

void opensauce_map_on_load(
	byte const *tag_cache,
	unsigned long loaded_bytes);

void opensauce_map_dispose(
	void);

void opensauce_map_reset_for_restart(
	void);

void opensauce_reset_spv3_session_globals(
	void);

void opensauce_hs_tick(
	void);

void opensauce_hs_get_local_postprocess(
	real *visr,
	real *visr_flare,
	real *thermal,
	real *reflex,
	real *sprint);

void opensauce_hs_sync_spv3_config(
	void);

/* port: VISR's classes of what is drawn, which the stencil keeps for its
outlines' colours (rasterizer_port_visr_class) */
enum
{
	_visr_class_world = 0,
	_visr_class_enemy,
	_visr_class_friend,
	_visr_class_item,
	NUMBER_OF_VISR_CLASSES
};

/* a view begins: whether VISR is seen in it (FALSE: no class is given) */
void opensauce_hs_visr_window(
	short local_player_index,
	boolean active);
/* the class of a model drawn for the object (its index, or another
identifier), or NONE: none written */
long opensauce_hs_visr_model_class(
	long object_index,
	boolean first_person);

/* port: why no SPV3 post-processing is drawn, or NULL */
char const *opensauce_hs_postprocess_off_reason(void);
extern char const opensauce_hs_not_opensauce_reason[];
long opensauce_spv3_skulls_pack(
	void);

void opensauce_spv3_skulls_unpack(
	long mask);

long opensauce_spv3_get_skulls_mask(
	void);

void opensauce_spv3_set_skulls_mask(
	long mask);

boolean opensauce_hs_visr_active(
	void);

void opensauce_hs_get_postprocess_config(
	struct opensauce_spv3_postprocess_config *out);

long opensauce_hs_get_visor_bitmap_tag(
	int slot);

boolean opensauce_hs_has_visor_bitmaps(
	void);

long opensauce_hs_get_aa_icons_bitmap_tag(
	void);

long opensauce_hs_get_ctn_bitmap_tag(
	void);

long opensauce_hs_get_lens_dirt_bitmap_tag(
	void);

long opensauce_hs_get_noise_bitmap_tag(
	void);

/* effect_kind: 1=visr, 2=visr_flare, 3=thermal, 4=reflex, 5=sprint */
void opensauce_hs_lua_set_postprocess(
	short effect_kind,
	real value);

void opensauce_hs_lua_reset_postprocess(
	void);

boolean opensauce_open_scripted_ui_widget(
	char const *widget_name);

void opensauce_hs_abs_real_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_display_scripted_ui_widget_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_object_data_get_real_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_object_data_set_real_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_objects_distance_to_object_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_physics_set_gravity_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_play_bink_movie_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_player_data_get_object_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_player_data_set_real_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_pp_bloom_set_maximum_color_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_pp_get_effect_instance_current_fade_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_pp_set_effect_instance_active_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_pp_set_effect_instance_fade_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_pp_set_effect_shader_variable_integer_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_pp_set_effect_shader_variable_real_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_scenario_faux_zone_switch_sky_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_sound_set_music_gain_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_structure_bsp_set_sky_set_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_unit_data_get_integer_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_unit_data_get_object_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_unit_data_get_real_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_unit_data_set_integer_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_unit_data_set_real_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_weapon_data_get_real_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_weapon_data_set_real_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_weapon_data_trigger_set_real_evaluate(short function_index, long thread_index, boolean initialize);

void opensauce_hs_bit_test_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_bit_toggle_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_object_data_set_vector_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_pp_bloom_set_exposure_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_sound_set_effects_gain_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_structure_bsp_set_lightmap_set_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_ai_transform_actor_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_ai_transform_actors_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_ai_transform_actors_by_type_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_ai_actor_is_transforming_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_runtime_vector_set_evaluate(short function_index, long thread_index, boolean initialize);
void opensauce_hs_opence_ui_evaluate(short function_index, long thread_index, boolean initialize);

#ifdef __cplusplus
}
#endif

#endif /* __OPENSAUCE_HS_H */
