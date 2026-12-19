/*
SPV3_RAGDOLLS.H

Clean-room client-side articulated PBD ragdoll physics solver with per-faction
body weight scaling for SPV3.4 (strictly isolated to SPV3 mode).
*/

#ifndef __SPV3_RAGDOLLS_H
#define __SPV3_RAGDOLLS_H
#pragma once

#include "cseries.h"
#include "real_math.h"

#ifdef __cplusplus
extern "C" {
#endif

enum spv3_ragdoll_faction
{
	SPV3_RAGDOLL_FACTION_FLOOD = 0,
	SPV3_RAGDOLL_FACTION_MARINES,
	SPV3_RAGDOLL_FACTION_CREWMEN,
	SPV3_RAGDOLL_FACTION_ELITES,
	SPV3_RAGDOLL_FACTION_BRUTES,
	SPV3_RAGDOLL_FACTION_JACKALS,
	SPV3_RAGDOLL_FACTION_GRUNTS,
	SPV3_RAGDOLL_FACTION_HUNTERS,
	SPV3_RAGDOLL_FACTION_OTHER,
	SPV3_RAGDOLL_FACTION_COUNT
};

enum
{
	SPV3_RAGDOLL_MAX_ACTIVE = 32,
	SPV3_RAGDOLL_MAX_MOVING = 24,
	SPV3_RAGDOLL_RIG_COUNT = 32,
	SPV3_RAGDOLL_MAX_NODES = 64,
	SPV3_RAGDOLL_MAX_BRACES = 24,
	SPV3_LOOSE_PROP_MAX = 128,
	SPV3_PROP_MAX_NODES = 16,
	SPV3_PLANT_MAX = 64
};

struct spv3_ragdoll_brace
{
	short a;
	short b;
	real rest_dist;
	real stiffness;
};

struct spv3_ragdoll_body
{
	boolean active;
	boolean sleeping;
	long object_index;
	long definition_index;
	long model_index;
	short node_count;
	short faction;
	real weight_scale;
	real sleep_timer;
	real age_sec;

	short node_pelvis;
	short node_spine_top;
	short node_hip_l;
	short node_hip_r;
	short brace_count;

	real_point3d pos[SPV3_RAGDOLL_MAX_NODES];
	real_point3d prev_pos[SPV3_RAGDOLL_MAX_NODES];
	real inv_mass[SPV3_RAGDOLL_MAX_NODES];
	real radius[SPV3_RAGDOLL_MAX_NODES];
	short parent[SPV3_RAGDOLL_MAX_NODES];
	short primary_child[SPV3_RAGDOLL_MAX_NODES];
	byte is_sim[SPV3_RAGDOLL_MAX_NODES];
	byte joint_kind[SPV3_RAGDOLL_MAX_NODES]; /* 0=root/torso, 1=thigh/shoulder, 2=knee/elbow/head, 3=extremity */
	real node_scale[SPV3_RAGDOLL_MAX_NODES];
	real rest_len[SPV3_RAGDOLL_MAX_NODES];
	real_vector3d rest_dir_in_parent[SPV3_RAGDOLL_MAX_NODES];
	real_vector3d rest_child_dir[SPV3_RAGDOLL_MAX_NODES];
	real_matrix4x3 rest_local[SPV3_RAGDOLL_MAX_NODES];
	real_matrix4x3 out_matrices[SPV3_RAGDOLL_MAX_NODES];

	real_vector3d init_torso_up;
	real_vector3d init_torso_left;
	real_matrix3x3 init_pelvis_rot;

	struct spv3_ragdoll_brace braces[SPV3_RAGDOLL_MAX_BRACES];

	real_point3d bounds_center;
	real bounds_radius;

	real looseness;
	real moving_sec;
	short rig_index;
	long last_blast_tick;
	real init_pelvis_z;
};

struct spv3_loose_prop
{
	boolean active;
	boolean awake;
	boolean grounded;
	boolean is_item;
	long object_index;
	long definition_index;
	short node_count;
	real mass_kg;
	real radius;
	real moving_sec;
	real sleep_timer;

	real_point3d pos;
	real_vector3d vel;
	real_point3d init_pos;
	real_point3d local_center;
	real_vector3d half_extents;
	real_matrix3x3 rot;
	real_vector3d ang_vel;
	real_matrix3x3 init_rot;

	real_matrix4x3 rest_local[SPV3_PROP_MAX_NODES];
	real_matrix4x3 out_matrices[SPV3_PROP_MAX_NODES];
	real node_scale[SPV3_PROP_MAX_NODES];

	real_point3d bounds_center;
	real bounds_radius;
};

struct spv3_swaying_plant
{
	boolean active;
	boolean awake;
	long object_index;
	long definition_index;
	short node_count;
	real height;
	real max_tilt_rad;
	real omega;
	real damping_ratio;
	real tilt_x;
	real tilt_y;
	real vel_x;
	real vel_y;

	real_point3d pivot;
	real_matrix4x3 init_mats[SPV3_PROP_MAX_NODES];
	real_matrix4x3 out_matrices[SPV3_PROP_MAX_NODES];

	real_point3d bounds_center;
	real bounds_radius;
};

/* Callback used by the PBD solver for world/floor contact queries.
   Return TRUE if segment from start -> start+delta hits a surface, writing
   hit_point and unit hit_normal pointing outward. */
typedef boolean (*spv3_ragdoll_collide_fn)(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal);

/* Pure classification, rig lookup, weight & rule helpers (exercised by C unit tests). */
short spv3_ragdoll_classify_faction(char const *tag_name);
short spv3_ragdoll_find_rig(char const *tag_name);
char const *spv3_ragdoll_rig_name(short rig_index);
boolean spv3_ragdoll_tag_is_excluded(char const *tag_name);
boolean spv3_ragdoll_node_is_simulated(short node_index, char const *node_name);
real spv3_ragdoll_weight_scale(int weight_percent);
real spv3_ragdoll_impulse_multiplier(int weight_percent);
real spv3_ragdoll_explosion_strength_multiplier(char const *damage_tag_name);
boolean spv3_ragdoll_should_take_over(
	boolean play_death_anim,
	boolean player_at_once,
	boolean is_player,
	boolean is_airborne,
	real vert_speed_wu_per_tick,
	real anim_fraction,
	real dead_seconds);
boolean spv3_scenery_is_loose(
	char const *tag_name,
	real bounding_diameter,
	boolean has_collision_model,
	short coll_node_count);
real spv3_scenery_mass_kg(char const *tag_name, real bounding_diameter);
boolean spv3_scenery_is_plant(char const *tag_name);

void spv3_ragdoll_solve_body(
	struct spv3_ragdoll_body *body,
	real dt,
	real gravity_wu_per_sec2,
	spv3_ragdoll_collide_fn collide_fn,
	void *collide_ctx);
void spv3_ragdoll_rebuild_matrices(struct spv3_ragdoll_body *body);
void spv3_plant_apply_blast(
	struct spv3_swaying_plant *plant,
	real_point3d const *origin,
	real falloff_radius,
	real cutoff_radius,
	real strength);
void spv3_plant_step_spring(struct spv3_swaying_plant *plant, real dt);
void spv3_prop_apply_blast(
	struct spv3_loose_prop *prop,
	real_point3d const *origin,
	real falloff_radius,
	real cutoff_radius,
	real strength);
void spv3_prop_solve_step(
	struct spv3_loose_prop *prop,
	real dt,
	real gravity_wu_per_sec2,
	spv3_ragdoll_collide_fn collide_fn,
	void *collide_ctx);
void spv3_prop_solve_step_ex(
	struct spv3_loose_prop *prop,
	real dt,
	real gravity_wu_per_sec2,
	spv3_ragdoll_collide_fn collide_fn,
	void *collide_ctx,
	spv3_ragdoll_collide_fn ground_fn);
real spv3_prop_support_distance(
	struct spv3_loose_prop const *prop,
	real_vector3d const *normal);
void spv3_prop_world_aabb(
	struct spv3_loose_prop const *prop,
	real_point3d *out_com,
	real_vector3d *out_extents);
boolean spv3_prop_is_stacked_above(
	real_point3d const *cand_com,
	real_vector3d const *cand_extents,
	real_point3d const *moved_prev_com,
	real_vector3d const *moved_prev_extents);

boolean spv3_ragdolls_active(void);
void spv3_ragdoll_reset(void);
void spv3_ragdoll_scenery_tick(void);
void spv3_ragdoll_object_deleted(long object_index);
void spv3_ragdoll_note_damage(
	long object_index,
	real_vector3d const *direction,
	real acceleration_scale,
	short node_index,
	boolean explosive);
void spv3_ragdoll_note_explosion(
	real_point3d const *origin,
	real falloff_radius,
	real cutoff_radius,
	real force_scale,
	char const *damage_tag_name);
void spv3_ragdoll_on_unit_died(long unit_index);
void spv3_ragdoll_step(real game_time_sec);
void spv3_ragdoll_set_rendering(boolean rendering);
real_matrix4x3 *spv3_ragdoll_node_matrices(long object_index);
boolean spv3_ragdoll_adjust_bounding_sphere(
	long object_index,
	real_point3d *center,
	real *radius);
short spv3_ragdoll_include_rendered_objects(
	long *result_indices,
	short current_count,
	short maximum_count,
	boolean (*unmarked)(long object_index),
	boolean (*mark)(long object_index));

#ifdef __cplusplus
}
#endif

#endif /* __SPV3_RAGDOLLS_H */
