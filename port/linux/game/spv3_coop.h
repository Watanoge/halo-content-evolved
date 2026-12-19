/*
SPV3_COOP.H

SPV3 Campaign Co-op & Firefight Co-op runtime support:
- Multi-player armor abilities (Sprint, Regen, Camo, VISR, Thermal, Reflex, Speed Booster, Sword)
- Multi-player per-player Battle Rifle / SOCOM BR firing mode isolation
- Firefight shared Team Lives pool & loadout selection/respawn
- Co-op Campaign & Firefight ranked Kills/Assists/Deaths tracking
- Profile color & SPV3 armor permutation sync
- Instant manual checkpoint support & campaign player0_global recovery
*/

#ifndef __SPV3_COOP_H
#define __SPV3_COOP_H

#include "cseries.h"
#include "math/integer_math.h"

boolean spv3_coop_is_spv3_map(char const *map_name);
boolean spv3_coop_is_firefight_map(char const *map_name);
long spv3_coop_firefight_lives(void);
long spv3_coop_firefight_gametype_value(char const *gametype);
short spv3_coop_firefight_effects_level(char const *mode, char const *skulls);

void spv3_coop_initialize_for_new_map(void);
void spv3_coop_dispose_from_old_map(void);
void spv3_coop_on_revert_or_wipe(void);
void spv3_coop_post_hs_tick(void);
void spv3_coop_hud_draw(short local_player_index);

void spv3_hud_top_corner_scope_begin(void);
void spv3_hud_top_corner_scope_end(void);
void spv3_hud_zoomed_scope_begin(void);
void spv3_hud_zoomed_scope_end(void);
void spv3_hud_top_corner_offset_compute(
	short corner,
	union rectangle2d const *window,
	union rectangle2d const *viewport,
	real scale,
	real *out_dx,
	real *out_dy);
boolean spv3_hud_top_corner_adjust(
	short corner,
	union rectangle2d const *window,
	union rectangle2d const *viewport,
	real scale,
	real *out_dx,
	real *out_dy);

boolean spv3_coop_player_may_respawn(long player_index);
void spv3_coop_note_player_respawned(long player_index);
boolean spv3_coop_handle_lost_map(void);
boolean spv3_coop_suppress_dead_camera(void);
boolean spv3_coop_fast_spawn(void);
void spv3_coop_host_note_loadout_ui_opened(char const *widget_name);
/* port: a Fiesta Firefight game skips loadout_f: random weapons instead */
boolean spv3_fiesta_skip_loadout_ui(char const *widget_name);
boolean spv3_coop_client_handle_widget_script(char const *script_name);

boolean spv3_coop_get_local_postprocess(real *visr, real *visr_flare, real *thermal, real *reflex, real *sprint);
int spv3_visr_classify_raw(short object_type, short object_team, boolean is_dead,
	boolean is_local_unit, boolean has_occupant, int occupant_class,
	int parent_class, short local_team);
int spv3_visr_classify_object(long object_index);
boolean spv3_coop_note_host_weapon_trigger(long weapon_def_index, char const *weapon_name, long trigger_index, char const *key, char const *subkey, real val);
void spv3_coop_note_control_touched(long control_index, long unit_index);

void spv3_coop_record_damage(long victim_object_index, long attacker_player_index, short attacker_team_index, real damage_amount, boolean killed);
boolean spv3_coop_weapon_br_override(long weapon_index, short trigger_index, real *initial_rof, real *final_rof, real *spew_time);

boolean spv3_coop_scores_active(void);
void spv3_coop_scores_get_player(long player_index, long *kills, long *assists, long *deaths);
void spv3_coop_scores_format_title(wchar_t *out, long max_chars);

/* Host/client distributed sync (_distributed_message_spv3_coop = 108, request = 109) */
void spv3_coop_host_tick(void);
word spv3_coop_entry_size(void);
void spv3_coop_handle_message(void const *entries, short count);
word spv3_coop_request_entry_size(void);
void spv3_coop_handle_request(long machine_index, void const *entries, short count);

#endif /* __SPV3_COOP_H */
