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

void opensauce_hs_tick(
	void);

void opensauce_hs_get_local_postprocess(
	real *visr,
	real *visr_flare,
	real *thermal,
	real *reflex,
	real *sprint);

/* effect_kind: 1=visr, 2=visr_flare, 3=thermal, 4=reflex, 5=sprint */
void opensauce_hs_lua_set_postprocess(
	short effect_kind,
	real value);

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
