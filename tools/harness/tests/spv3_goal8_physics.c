#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#endif

typedef signed char sbyte;
typedef unsigned char byte;
typedef short int16;
typedef unsigned short word;
typedef long int32;
typedef unsigned long dword;
typedef unsigned char boolean;
typedef float real;

typedef struct real_point3d {
	real x, y, z;
} real_point3d;

typedef struct real_vector3d {
	real i, j, k;
} real_vector3d;

typedef struct real_matrix3x3 {
	real_vector3d forward;
	real_vector3d left;
	real_vector3d up;
} real_matrix3x3;

typedef struct real_matrix4x3 {
	real scale;
	union {
		real n[4][3];
		struct {
			real_vector3d forward;
			real_vector3d left;
			real_vector3d up;
			real_point3d position;
		};
	};
} real_matrix4x3;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef NONE
#define NONE (-1)
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef PIN
#define PIN(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))
#endif
#ifndef PI
#define PI 3.14159265358979323846f
#endif

#define SPV3_RAGDOLL_FIXED_DT (1.0f / 60.0f)
#define SPV3_RAGDOLL_GRAVITY_WU 3.20866f
#define SPV3_RAGDOLL_MAX_MOVING_SECONDS 6.0f

#include "types.inc"

#define FLAG(b) (1u << (b))
#define TEST_FLAG(v, b) (((v) & FLAG(b)) != 0)

enum
{
	_game_connection_local = 0,
	_game_connection_network_client = 1,
	_game_connection_network_server = 2,
	_object_mask_biped = 1 << 0,
	_object_mask_scenery = 1 << 6,
	_object_invisible_bit = 0,
	_object_outside_of_map_bit = 1,
	_object_connected_to_map_bit = 2,
	_object_dead_bit = 2,
};

struct object_datum
{
	long definition_index;
	struct
	{
		unsigned long flags;
		unsigned long damage_flags;
		long parent_object_index;
		real_point3d position;
		real_vector3d forward;
		real_vector3d up;
		real_point3d bounding_sphere_center;
	} object;
};

struct location
{
	long leaf_index;
	short cluster_index;
	word bonus;
};

struct rendered_cluster
{
	short cluster_index;
};

struct player_datum
{
	long dead_unit_index;
};

struct object_iterator
{
	long index;
	int cursor;
};

static struct spv3_ragdoll_body spv3_ragdoll_pool[SPV3_RAGDOLL_MAX_ACTIVE];
static struct spv3_loose_prop spv3_loose_prop_pool[SPV3_LOOSE_PROP_MAX];
static struct spv3_swaying_plant spv3_plant_pool[SPV3_PLANT_MAX];
static boolean spv3_world_physics_enabled = TRUE;
static boolean spv3_ragdoll_rendering = TRUE;
static short spv3_ragdoll_last_bsp = NONE;
static short spv3_prop_watchdog_cursor = 0;
static real global_gravity = 0.0035651792f;

static struct
{
	long local_player_index;
	short cluster_index;
	long rendered_cluster_count;
	long frustum;
} render = { 0, 0, 1, 0 };

static struct rendered_cluster mock_rendered_clusters[8] = { { 0 } };
static struct player_datum mock_local_player = { NONE };
static long mock_local_player_index = NONE;
static short mock_point_cluster = 0;
static boolean mock_frustum_visible = TRUE;
static unsigned long mock_marked_bits = 0;

static short mock_connection = _game_connection_local;
static boolean mock_in_progress = TRUE;
static boolean mock_physics_active = TRUE;
static boolean mock_has_bsp = TRUE;
static short mock_bsp_idx = 0;
static struct object_datum mock_objects[8];
static boolean mock_object_present[8];
static boolean mock_force_outside_once = FALSE;
static int mock_set_pos_calls = 0;
static real_point3d mock_last_set_pos;
static real_vector3d mock_last_set_fwd;
static real_vector3d mock_last_set_up;
static int mock_acquire_calls = 0;
static boolean mock_ground_floor_enabled = TRUE;
static real mock_ground_floor_z = 0.0f;

static short game_connection(void) { return mock_connection; }
static boolean game_in_progress(void) { return mock_in_progress; }
static void *global_structure_bsp_get(void) { return mock_has_bsp ? (void *)1 : NULL; }
static short global_structure_bsp_index_get(void) { return mock_bsp_idx; }
static boolean spv3_physics_mode_active(void) { return mock_physics_active; }
static void spv3_ragdoll_sync_config(boolean *out_enabled) { if (out_enabled) *out_enabled = TRUE; }
static long local_player_get_player_index(long lpi) { (void)lpi; return mock_local_player_index; }
static struct player_datum *player_get(long pi) { (void)pi; return &mock_local_player; }
static short render_frustum_sphere_visible(long const *fr, real_point3d const *c, real r)
{
	(void)fr; (void)c; (void)r;
	return mock_frustum_visible ? 1 : 0;
}
static void scenario_location_from_point(struct location *loc, real_point3d const *pt)
{
	(void)pt;
	loc->leaf_index = 0;
	loc->cluster_index = mock_point_cluster;
	loc->bonus = 0;
}
static struct rendered_cluster *rendered_cluster_get(long rc)
{
	return &mock_rendered_clusters[rc];
}
static void spv3_ragdoll_reset(void)
{
	memset(spv3_ragdoll_pool, 0, sizeof(spv3_ragdoll_pool));
	memset(spv3_loose_prop_pool, 0, sizeof(spv3_loose_prop_pool));
	memset(spv3_plant_pool, 0, sizeof(spv3_plant_pool));
	spv3_prop_watchdog_cursor = 0;
}
static struct object_datum *object_try_and_get(long idx)
{
	return (idx >= 0 && idx < 8 && mock_object_present[idx]) ? &mock_objects[idx] : NULL;
}
static struct object_datum *object_try_and_get_and_verify_type(long idx, unsigned long mask)
{
	(void)mask;
	return object_try_and_get(idx);
}
static void object_iterator_new(struct object_iterator *iter, unsigned long mask, unsigned long flags)
{
	(void)mask;
	(void)flags;
	iter->cursor = 0;
	iter->index = NONE;
}
static struct object_datum *object_iterator_next(struct object_iterator *iter)
{
	while (iter->cursor < 8)
	{
		int slot = iter->cursor++;
		if (mock_object_present[slot])
		{
			iter->index = slot;
			return &mock_objects[slot];
		}
	}
	return NULL;
}
static void object_set_position(
	long idx,
	real_point3d const *pos,
	real_vector3d const *fwd,
	real_vector3d const *up)
{
	struct object_datum *obj = object_try_and_get(idx);
	mock_set_pos_calls++;
	if (pos) mock_last_set_pos = *pos;
	if (fwd) mock_last_set_fwd = *fwd;
	if (up) mock_last_set_up = *up;
	if (!obj) return;
	if (pos) obj->object.position = *pos;
	if (fwd) obj->object.forward = *fwd;
	if (up) obj->object.up = *up;
	if (mock_force_outside_once)
	{
		mock_force_outside_once = FALSE;
		obj->object.flags |= FLAG(_object_outside_of_map_bit);
	}
	else
	{
		obj->object.flags &= ~FLAG(_object_outside_of_map_bit);
	}
}
static struct spv3_loose_prop *spv3_loose_prop_acquire(long idx, struct object_datum const *obj, boolean is_item)
{
	(void)idx; (void)obj; (void)is_item;
	mock_acquire_calls++;
	return NULL;
}
static boolean spv3_prop_candidate_world_aabb(
	long idx,
	struct object_datum const *obj,
	real_point3d *out_com,
	real_vector3d *out_ext)
{
	(void)idx;
	if (!obj || !out_com || !out_ext)
		return FALSE;
	*out_com = obj->object.position;
	out_com->z += 0.30f;
	out_ext->i = 0.40f; out_ext->j = 0.40f; out_ext->k = 0.30f;
	return TRUE;
}
static boolean spv3_prop_engine_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal);
static boolean spv3_prop_ground_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal);

#include "under_test.inc"

static boolean spv3_prop_ground_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal)
{
	real end_z;
	real fz = mock_ground_floor_z;
	(void)ctx;
	(void)ignore_object_index;
	if (!mock_ground_floor_enabled)
		return FALSE;
	end_z = start->z + delta->k;
	if (start->z >= fz && end_z <= fz && delta->k < -1.0e-6f)
	{
		real t = (fz - start->z) / delta->k;
		t = PIN(t, 0.0f, 1.0f);
		hit_point->x = start->x + delta->i * t;
		hit_point->y = start->y + delta->j * t;
		hit_point->z = fz;
		hit_normal->i = 0.0f; hit_normal->j = 0.0f; hit_normal->k = 1.0f;
		return TRUE;
	}
	if (start->z < fz && end_z <= fz)
	{
		hit_point->x = start->x;
		hit_point->y = start->y;
		hit_point->z = fz;
		hit_normal->i = 0.0f; hit_normal->j = 0.0f; hit_normal->k = 1.0f;
		return TRUE;
	}
	return FALSE;
}

static boolean spv3_prop_engine_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal)
{
	return spv3_prop_ground_collide(ctx, ignore_object_index, start, delta, hit_point, hit_normal);
}

static boolean slope45_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal)
{
	real inv_sqrt2 = 0.70710678f;
	real n_x = 0.0f, n_y = 0.0f, n_z = inv_sqrt2;
	/* Plane n_x * x + n_z * z = 0 where n_x = inv_sqrt2, n_z = inv_sqrt2 -> z = -x, so slope z=-x */
	real s0, s1;
	(void)ctx; (void)ignore_object_index; (void)n_y;
	n_x = inv_sqrt2;
	s0 = n_x * start->x + n_z * start->z;
	s1 = n_x * (start->x + delta->i) + n_z * (start->z + delta->k);
	if (s0 >= 0.0f && s1 <= 0.0f && (s0 - s1) > 1.0e-6f)
	{
		real t = PIN(s0 / (s0 - s1), 0.0f, 1.0f);
		hit_point->x = start->x + delta->i * t;
		hit_point->y = start->y + delta->j * t;
		hit_point->z = start->z + delta->k * t;
		hit_normal->i = n_x; hit_normal->j = 0.0f; hit_normal->k = n_z;
		return TRUE;
	}
	if (s0 < 0.0f)
	{
		hit_point->x = start->x;
		hit_point->y = start->y;
		hit_point->z = -start->x;
		hit_normal->i = n_x; hit_normal->j = 0.0f; hit_normal->k = n_z;
		return TRUE;
	}
	return FALSE;
}

static void reset_scenery_fixture(void)
{
	spv3_ragdoll_reset();
	mock_connection = _game_connection_local;
	mock_in_progress = TRUE;
	mock_physics_active = TRUE;
	mock_has_bsp = TRUE;
	mock_bsp_idx = 0;
	spv3_world_physics_enabled = TRUE;
	spv3_ragdoll_rendering = TRUE;
	spv3_ragdoll_last_bsp = 0;
	global_gravity = 0.0035651792f;
	memset(mock_objects, 0, sizeof(mock_objects));
	memset(mock_object_present, 0, sizeof(mock_object_present));
	mock_force_outside_once = FALSE;
	mock_set_pos_calls = 0;
	mock_acquire_calls = 0;
}

static void init_mock_scenery_object(long idx, real_point3d pos)
{
	memset(&mock_objects[idx], 0, sizeof(mock_objects[idx]));
	mock_object_present[idx] = TRUE;
	mock_objects[idx].definition_index = 42;
	mock_objects[idx].object.flags = FLAG(_object_connected_to_map_bit);
	mock_objects[idx].object.parent_object_index = NONE;
	mock_objects[idx].object.position = pos;
	mock_objects[idx].object.forward.i = 1.0f;
	mock_objects[idx].object.up.k = 1.0f;
}

static boolean floor_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal)
{
	real end_z;
	(void)ctx;
	(void)ignore_object_index;
	end_z = start->z + delta->k;
	if (start->z >= 0.0f && end_z <= 0.0f && delta->k < -1.0e-6f) {
		real t = -start->z / delta->k;
		t = PIN(t, 0.0f, 1.0f);
		hit_point->x = start->x + delta->i * t;
		hit_point->y = start->y + delta->j * t;
		hit_point->z = 0.0f;
		hit_normal->i = 0.0f;
		hit_normal->j = 0.0f;
		hit_normal->k = 1.0f;
		return TRUE;
	}
	if (start->z < 0.0f && end_z <= 0.0f) {
		hit_point->x = start->x;
		hit_point->y = start->y;
		hit_point->z = 0.0f;
		hit_normal->i = 0.0f;
		hit_normal->j = 0.0f;
		hit_normal->k = 1.0f;
		return TRUE;
	}
	return FALSE;
}

static int assert_near(real actual, real expected, real tol, char const *label)
{
	if (fabsf(actual - expected) > tol) {
		fprintf(stderr, "FAIL %s: expected %.5f, got %.5f\n", label, expected, actual);
		return 0;
	}
	return 1;
}

static void set_identity_mat4x3(real_matrix4x3 *m)
{
	memset(m, 0, sizeof(*m));
	m->scale = 1.0f;
	m->forward.i = 1.0f;
	m->left.j = 1.0f;
	m->up.k = 1.0f;
}

static int test_canonical_rigs_and_bones(void)
{
	int i;
	if (SPV3_RAGDOLL_RIG_COUNT != 32) {
		fprintf(stderr, "FAIL rig count: %d\n", (int)SPV3_RAGDOLL_RIG_COUNT);
		return 1;
	}
	if (SPV3_RAGDOLL_MAX_MOVING != 24) {
		fprintf(stderr, "FAIL max moving: %d\n", (int)SPV3_RAGDOLL_MAX_MOVING);
		return 1;
	}
	for (i = 0; i < SPV3_RAGDOLL_RIG_COUNT; ++i) {
		short idx = spv3_ragdoll_find_rig(spv3_ragdoll_rigs[i].tag_path);
		char const *name = spv3_ragdoll_rig_name(idx);
		if (idx != i || !name || strcmp(name, spv3_ragdoll_rigs[i].tag_path) != 0) {
			fprintf(stderr, "FAIL canonical rig %d (%s): got idx=%d name=%s\n",
				i, spv3_ragdoll_rigs[i].tag_path, (int)idx, name ? name : "NULL");
			return 1;
		}
	}
	if (spv3_ragdoll_find_rig("characters/cyborg/cyborg") < 0) {
		fprintf(stderr, "FAIL forward-slash rig lookup failed\n");
		return 1;
	}
	if (spv3_ragdoll_find_rig("characters\\brute\\brute") != NONE ||
		spv3_ragdoll_find_rig("characters\\custom_alien\\custom_alien") != NONE) {
		fprintf(stderr, "FAIL unknown rig should return NONE\n");
		return 1;
	}
	if (strcmp(spv3_ragdoll_rig_name(NONE), "auto_rig") != 0) {
		fprintf(stderr, "FAIL auto_rig fallback name\n");
		return 1;
	}
	if (!spv3_ragdoll_node_is_simulated(0, "frame root") ||
		!spv3_ragdoll_node_is_simulated(2, "bip01 spine1") ||
		!spv3_ragdoll_node_is_simulated(4, "bip01 head")) {
		fprintf(stderr, "FAIL simulated bone accepted check\n");
		return 1;
	}
	if (spv3_ragdoll_node_is_simulated(5, "frame shield") ||
		spv3_ragdoll_node_is_simulated(6, "frame backleftflap") ||
		spv3_ragdoll_node_is_simulated(7, "bip01 l index1") ||
		spv3_ragdoll_node_is_simulated(8, "bip01 r ring2") ||
		spv3_ragdoll_node_is_simulated(9, "bip01 l thumb1")) {
		fprintf(stderr, "FAIL non-simulated attachment/finger bone rejected check\n");
		return 1;
	}
	return 0;
}

static void init_test_chain_body(
	struct spv3_ragdoll_body *body,
	real looseness,
	byte child_joint_kind)
{
	int i;
	memset(body, 0, sizeof(*body));
	body->active = TRUE;
	body->sleeping = FALSE;
	body->object_index = 1;
	body->node_count = 3;
	body->weight_scale = 1.0f;
	body->looseness = looseness;
	body->rig_index = NONE;
	body->node_pelvis = 0;
	body->node_spine_top = 1;
	body->node_hip_l = NONE;
	body->node_hip_r = NONE;
	body->init_torso_up.k = 1.0f;
	body->init_torso_left.j = 1.0f;
	body->init_pelvis_rot.forward.i = 1.0f;
	body->init_pelvis_rot.left.j = 1.0f;
	body->init_pelvis_rot.up.k = 1.0f;

	body->parent[0] = NONE;
	body->parent[1] = 0;
	body->parent[2] = 1;
	body->primary_child[0] = 1;
	body->primary_child[1] = 2;
	body->primary_child[2] = NONE;

	body->pos[0].x = 0.0f; body->pos[0].y = 0.0f; body->pos[0].z = 1.0f;
	body->pos[1].x = 0.0f; body->pos[1].y = 0.0f; body->pos[1].z = 1.4f;
	body->pos[2].x = 0.0f; body->pos[2].y = 0.0f; body->pos[2].z = 1.8f;

	body->joint_kind[0] = 0;
	body->joint_kind[1] = 0;
	body->joint_kind[2] = child_joint_kind;

	for (i = 0; i < 3; ++i) {
		body->prev_pos[i] = body->pos[i];
		body->inv_mass[i] = (i == 0) ? 0.0f : 1.0f;
		body->is_sim[i] = 1;
		body->radius[i] = 0.08f;
		body->node_scale[i] = 1.0f;
		body->rest_len[i] = (i == 0) ? 0.0f : 0.4f;
		body->rest_child_dir[i].k = 1.0f;
		set_identity_mat4x3(&body->rest_local[i]);
	}
}

static int test_looseness_and_sleep(void)
{
	struct spv3_ragdoll_body tight_body;
	struct spv3_ragdoll_body loose_body;
	struct spv3_ragdoll_body knee_tight;
	struct spv3_ragdoll_body knee_loose;
	int step;

	/* Torso joint (joint_kind=0): looseness=1.6 widens cone from cos=0.32 to cos=0.236 */
	init_test_chain_body(&tight_body, 1.0f, 0);
	init_test_chain_body(&loose_body, 1.6f, 0);

	tight_body.pos[2].x = 0.396f;
	tight_body.pos[2].z = 1.45f;
	tight_body.prev_pos[2] = tight_body.pos[2];
	loose_body.pos[2] = tight_body.pos[2];
	loose_body.prev_pos[2] = loose_body.pos[2];

	spv3_ragdoll_solve_body(&tight_body, SPV3_RAGDOLL_FIXED_DT, 0.0f, floor_collide, NULL);
	spv3_ragdoll_solve_body(&loose_body, SPV3_RAGDOLL_FIXED_DT, 0.0f, floor_collide, NULL);

	if (loose_body.pos[2].x <= tight_body.pos[2].x + 0.002f) {
		fprintf(stderr, "FAIL looseness cone did not widen torso flex (loose=%.4f tight=%.4f)\n",
			loose_body.pos[2].x, tight_body.pos[2].x);
		return 1;
	}

	/* Knee/elbow joint (joint_kind=2): keeps strict -0.35 cone regardless of looseness */
	init_test_chain_body(&knee_tight, 1.0f, 2);
	init_test_chain_body(&knee_loose, 1.6f, 2);
	knee_tight.pos[2].x = 0.20f;
	knee_tight.pos[2].z = 1.05f;
	knee_tight.prev_pos[2] = knee_tight.pos[2];
	knee_loose.pos[2] = knee_tight.pos[2];
	knee_loose.prev_pos[2] = knee_loose.pos[2];

	spv3_ragdoll_solve_body(&knee_tight, SPV3_RAGDOLL_FIXED_DT, 0.0f, floor_collide, NULL);
	spv3_ragdoll_solve_body(&knee_loose, SPV3_RAGDOLL_FIXED_DT, 0.0f, floor_collide, NULL);

	if (fabsf(knee_loose.pos[2].x - knee_tight.pos[2].x) > 0.001f ||
		fabsf(knee_loose.pos[2].z - knee_tight.pos[2].z) > 0.001f) {
		fprintf(stderr, "FAIL knee/elbow strict cone varied with looseness\n");
		return 1;
	}

	/* Verify moving_sec >= 6.0f force-sleeps an unsettled ragdoll */
	init_test_chain_body(&loose_body, 1.6f, 0);
	loose_body.moving_sec = 5.98f;
	for (step = 0; step < 5 && !loose_body.sleeping; ++step) {
		loose_body.prev_pos[2].x = loose_body.pos[2].x + 0.02f;
		spv3_ragdoll_solve_body(&loose_body, SPV3_RAGDOLL_FIXED_DT, 0.0f, floor_collide, NULL);
	}
	if (!loose_body.sleeping) {
		fprintf(stderr, "FAIL moving_sec cap did not force-sleep ragdoll (moving_sec=%.2f)\n",
			loose_body.moving_sec);
		return 1;
	}

	/* NaN dt must be rejected safely without NaN corruption */
	{
		volatile float zero_v = 0.0f;
		real nan_dt = zero_v / zero_v;
		real saved_x = tight_body.pos[2].x;
		spv3_ragdoll_solve_body(&tight_body, nan_dt, 0.0f, floor_collide, NULL);
		if (tight_body.pos[2].x != saved_x) {
			fprintf(stderr, "FAIL ragdoll solver corrupted position on NaN dt\n");
			return 1;
		}
	}
	return 0;
}

static int test_death_anim_and_explosion_mult(void)
{
	real mult;
	if (!spv3_ragdoll_should_take_over(FALSE, FALSE, FALSE, FALSE, 0.0f, 0.0f, 0.0f)) {
		fprintf(stderr, "FAIL play_death_anim=FALSE should take over at once\n");
		return 1;
	}
	if (!spv3_ragdoll_should_take_over(TRUE, TRUE, TRUE, FALSE, 0.0f, 0.0f, 0.0f)) {
		fprintf(stderr, "FAIL player_at_once should take over at once\n");
		return 1;
	}
	if (spv3_ragdoll_should_take_over(TRUE, TRUE, FALSE, FALSE, 0.01f, 0.25f, 0.5f)) {
		fprintf(stderr, "FAIL grounded mid-death-anim AI should wait before ragdoll handoff\n");
		return 1;
	}
	if (!spv3_ragdoll_should_take_over(TRUE, TRUE, FALSE, FALSE, 0.0f, 0.70f, 0.8f)) {
		fprintf(stderr, "FAIL anim_fraction >= 0.70 should trigger ragdoll handoff\n");
		return 1;
	}
	if (!spv3_ragdoll_should_take_over(TRUE, TRUE, FALSE, FALSE, 0.0f, 0.30f, 4.0f)) {
		fprintf(stderr, "FAIL dead_seconds >= 4.0 should trigger ragdoll handoff\n");
		return 1;
	}
	if (!spv3_ragdoll_should_take_over(TRUE, TRUE, FALSE, TRUE, 0.0f, 0.05f, 0.05f)) {
		fprintf(stderr, "FAIL airborne unit should trigger ragdoll handoff\n");
		return 1;
	}
	if (!spv3_ragdoll_should_take_over(TRUE, TRUE, FALSE, FALSE, 0.03f, 0.05f, 0.05f)) {
		fprintf(stderr, "FAIL vert_speed >= 0.03 should trigger ragdoll handoff\n");
		return 1;
	}

	mult = spv3_ragdoll_explosion_strength_multiplier("weapons\\brute_shot\\damage_effects\\explosion");
	if (!assert_near(mult, 2.0f, 0.001f, "brute_shot mult")) return 1;
	mult = spv3_ragdoll_explosion_strength_multiplier("weapons\\frag grenade\\explosion");
	if (!assert_near(mult, 1.0f, 0.001f, "frag mult")) return 1;
	return 0;
}

static int test_loose_scenery_and_prop_solver(void)
{
	struct spv3_loose_prop crate;
	struct spv3_loose_prop oxy;
	real_point3d blast;
	int step;
	real crate_mass;
	real oxy_mass;

	if (!spv3_scenery_is_loose("scenery\\human\\crate_small\\crate_small", 0.6f, TRUE, 1) ||
		!spv3_scenery_is_loose("scenery\\covenant\\c_storage\\c_storage", 1.0f, TRUE, 3) ||
		!spv3_scenery_is_loose("scenery\\forerunner\\c_uplink\\c_uplink", 0.9f, TRUE, 2)) {
		fprintf(stderr, "FAIL loose scenery accept check\n");
		return 1;
	}
	if (spv3_scenery_is_loose("scenery\\trees\\pine\\pine", 1.0f, TRUE, 1) ||
		spv3_scenery_is_loose("scenery\\rocks\\boulder\\boulder", 1.0f, TRUE, 1) ||
		spv3_scenery_is_loose("scenery\\doors\\door_a\\door_a", 1.0f, TRUE, 1) ||
		spv3_scenery_is_loose("scenery\\human\\generator\\generator", 1.0f, TRUE, 1) ||
		spv3_scenery_is_loose("scenery\\human\\big_crate\\big_crate", 2.5f, TRUE, 1) ||
		spv3_scenery_is_loose("scenery\\human\\crate_small\\crate_small", 0.6f, FALSE, 1) ||
		spv3_scenery_is_loose("scenery\\human\\unknown_multi\\unknown_multi", 0.8f, TRUE, 2)) {
		fprintf(stderr, "FAIL loose scenery reject check\n");
		return 1;
	}

	crate_mass = spv3_scenery_mass_kg("scenery\\human\\crate_small\\crate_small", 0.5f);
	oxy_mass = spv3_scenery_mass_kg("scenery\\human\\oxygen_tank\\oxygen_tank", 0.5f);
	if (!assert_near(oxy_mass, 1000.0f, 0.01f, "oxygen_tank mass kg")) return 1;
	if (crate_mass >= oxy_mass * 0.25f) {
		fprintf(stderr, "FAIL crate should be much lighter than 1000kg oxygen_tank\n");
		return 1;
	}

	memset(&crate, 0, sizeof(crate));
	crate.active = TRUE;
	crate.awake = FALSE;
	crate.object_index = 10;
	crate.node_count = 1;
	crate.radius = 0.25f;
	crate.mass_kg = crate_mass;
	crate.pos.x = 1.0f;
	crate.pos.z = 0.3f;
	crate.init_pos = crate.pos;
	crate.node_scale[0] = 1.0f;
	crate.rot.forward.i = 1.0f;
	crate.rot.left.j = 1.0f;
	crate.rot.up.k = 1.0f;
	crate.init_rot = crate.rot;

	oxy = crate;
	oxy.mass_kg = oxy_mass;

	blast.x = 0.0f;
	blast.y = 0.0f;
	blast.z = 0.2f;
	spv3_prop_apply_blast(&crate, &blast, 1.0f, 4.0f, 3.0f);
	spv3_prop_apply_blast(&oxy, &blast, 1.0f, 4.0f, 3.0f);

	if (!crate.awake || crate.vel.i <= oxy.vel.i * 3.0f) {
		fprintf(stderr, "FAIL light crate did not launch much harder than oxygen tank (crate=%.4f oxy=%.4f)\n",
			crate.vel.i, oxy.vel.i);
		return 1;
	}

	for (step = 0; step < 400 && crate.awake; ++step) {
		spv3_prop_solve_step(&crate, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
	}
	if (crate.awake) {
		fprintf(stderr, "FAIL loose prop never came to rest on floor\n");
		return 1;
	}

	/* Out-of-level safety restore if falling > 25 wu below init_pos */
	crate.awake = TRUE;
	crate.pos.x = 9.0f;
	crate.pos.z = crate.init_pos.z - 30.0f;
	spv3_prop_solve_step(&crate, SPV3_RAGDOLL_FIXED_DT, 3.20866f, NULL, NULL);
	if (!assert_near(crate.pos.x, crate.init_pos.x, 0.001f, "out-of-level restore x") ||
		!assert_near(crate.pos.z, crate.init_pos.z, 0.001f, "out-of-level restore z") ||
		crate.awake) {
		fprintf(stderr, "FAIL out-of-level restore state\n");
		return 1;
	}

	/* Second blast after >= 6.0s grounded auto-sleep resets moving_sec and re-wakes prop */
	crate.awake = TRUE;
	crate.grounded = TRUE;
	crate.pos.z = 0.25f;
	crate.moving_sec = 5.99f;
	crate.vel.i = 0.05f;
	crate.vel.j = 0.0f;
	crate.vel.k = 0.0f;
	for (step = 0; step < 4 && crate.awake; ++step) {
		spv3_prop_solve_step(&crate, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
	}
	if (crate.awake) {
		fprintf(stderr, "FAIL loose prop did not auto-sleep after 6.0s moving_sec cap\n");
		return 1;
	}
	spv3_prop_apply_blast(&crate, &blast, 1.0f, 4.0f, 3.0f);
	if (!crate.awake || crate.moving_sec != 0.0f) {
		fprintf(stderr, "FAIL second blast after 6.0s auto-sleep did not wake or reset moving_sec\n");
		return 1;
	}
	{
		volatile float zero_v = 0.0f;
		real nan_dt = zero_v / zero_v;
		real saved_x = crate.pos.x;
		spv3_prop_solve_step(&crate, nan_dt, 3.20866f, floor_collide, NULL);
		if (crate.pos.x != saved_x) {
			fprintf(stderr, "FAIL loose prop solver corrupted position on NaN dt\n");
			return 1;
		}
	}
	return 0;
}

static int test_scenery_flush_and_airborne_nosleep(void)
{
	struct spv3_loose_prop crate;
	real_point3d com;
	real_vector3d ext;
	int step;

	/* Bottom-pivoted tall crate: local_center = (0,0,0.35), half_extents = (0.30, 0.20, 0.35) */
	memset(&crate, 0, sizeof(crate));
	crate.active = TRUE;
	crate.awake = TRUE;
	crate.object_index = 1;
	crate.node_count = 1;
	crate.mass_kg = 25.0f;
	crate.local_center.z = 0.35f;
	crate.half_extents.i = 0.30f;
	crate.half_extents.j = 0.20f;
	crate.half_extents.k = 0.35f;
	crate.radius = 0.20f;
	crate.pos.z = 0.8f;
	crate.init_pos = crate.pos;
	crate.rot.forward.i = 1.0f;
	crate.rot.left.j = 1.0f;
	crate.rot.up.k = 1.0f;
	crate.init_rot = crate.rot;

	/* 1. Upright (0 deg): bottom-pivoted origin rests flush at pos.z = 0.0 */
	for (step = 0; step < 300 && crate.awake; ++step)
		spv3_prop_solve_step(&crate, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
	spv3_prop_world_aabb(&crate, &com, &ext);
	if (crate.awake || !crate.grounded ||
		!assert_near(crate.pos.z, 0.0f, 0.002f, "upright pos.z") ||
		!assert_near(com.z - ext.k, 0.0f, 0.002f, "upright world bottom"))
		return 1;

	/* 2. Sideways (90 deg pitch around Y: local up -> +X, forward -> -Z): half_extents along Z is hx=0.30, pos.z = 0.30 */
	crate.awake = TRUE;
	crate.grounded = FALSE;
	crate.pos.x = 0.0f; crate.pos.y = 0.0f; crate.pos.z = 0.8f;
	crate.vel.i = crate.vel.j = crate.vel.k = 0.0f;
	crate.ang_vel.i = crate.ang_vel.j = crate.ang_vel.k = 0.0f;
	crate.moving_sec = 0.0f; crate.sleep_timer = 0.0f;
	crate.rot.forward.i = 0.0f; crate.rot.forward.j = 0.0f; crate.rot.forward.k = -1.0f;
	crate.rot.left.i    = 0.0f; crate.rot.left.j    = 1.0f; crate.rot.left.k    =  0.0f;
	crate.rot.up.i      = 1.0f; crate.rot.up.j      = 0.0f; crate.rot.up.k      =  0.0f;
	for (step = 0; step < 300 && crate.awake; ++step)
		spv3_prop_solve_step(&crate, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
	spv3_prop_world_aabb(&crate, &com, &ext);
	if (crate.awake || !crate.grounded ||
		!assert_near(crate.pos.z, 0.30f, 0.002f, "sideways pos.z") ||
		!assert_near(com.z - ext.k, 0.0f, 0.002f, "sideways world bottom"))
		return 1;

	/* 3. Upside-down (180 deg around X: local up -> -Z): pivot sits at top -> pos.z = 0.70, world bottom = 0.0 */
	crate.awake = TRUE;
	crate.grounded = FALSE;
	crate.pos.x = 0.0f; crate.pos.y = 0.0f; crate.pos.z = 1.2f;
	crate.vel.i = crate.vel.j = crate.vel.k = 0.0f;
	crate.ang_vel.i = crate.ang_vel.j = crate.ang_vel.k = 0.0f;
	crate.moving_sec = 0.0f; crate.sleep_timer = 0.0f;
	crate.rot.forward.i = 1.0f; crate.rot.forward.j =  0.0f; crate.rot.forward.k =  0.0f;
	crate.rot.left.i    = 0.0f; crate.rot.left.j    = -1.0f; crate.rot.left.k    =  0.0f;
	crate.rot.up.i      = 0.0f; crate.rot.up.j      =  0.0f; crate.rot.up.k      = -1.0f;
	for (step = 0; step < 300 && crate.awake; ++step)
		spv3_prop_solve_step(&crate, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
	spv3_prop_world_aabb(&crate, &com, &ext);
	if (crate.awake || !crate.grounded ||
		!assert_near(crate.pos.z, 0.70f, 0.002f, "upside-down pos.z") ||
		!assert_near(com.z - ext.k, 0.0f, 0.002f, "upside-down world bottom"))
		return 1;

	/* 4. 45-degree sloped floor clearance: min signed distance along normal equals support_distance */
	crate.awake = TRUE;
	crate.grounded = FALSE;
	crate.pos.x = 0.0f; crate.pos.y = 0.0f; crate.pos.z = 0.6f;
	crate.vel.i = crate.vel.j = crate.vel.k = 0.0f;
	crate.ang_vel.i = crate.ang_vel.j = crate.ang_vel.k = 0.0f;
	crate.rot.forward.i = 1.0f; crate.rot.forward.j = 0.0f; crate.rot.forward.k = 0.0f;
	crate.rot.left.i    = 0.0f; crate.rot.left.j    = 1.0f; crate.rot.left.k    = 0.0f;
	crate.rot.up.i      = 0.0f; crate.rot.up.j      = 0.0f; crate.rot.up.k      = 1.0f;
	spv3_prop_solve_step(&crate, SPV3_RAGDOLL_FIXED_DT, 3.20866f, slope45_collide, NULL);
	spv3_prop_world_aabb(&crate, &com, &ext);
	{
		real_vector3d slope_n = { 0.70710678f, 0.0f, 0.70710678f };
		real signed_dist = slope_n.i * com.x + slope_n.k * com.z;
		real expected_support = spv3_prop_support_distance(&crate, &slope_n);
		if (signed_dist < expected_support - 0.005f)
		{
			fprintf(stderr, "FAIL sloped-floor clearance sank (signed=%.4f support=%.4f)\n",
				signed_dist, expected_support);
			return 1;
		}
	}

	/* 5. Never sleep while airborne: apex vel=0 AND moving_sec >= 6.0s both keep awake until grounded */
	crate.awake = TRUE;
	crate.grounded = FALSE;
	crate.pos.x = 0.0f; crate.pos.y = 0.0f; crate.pos.z = 8.0f;
	crate.init_pos = crate.pos;
	crate.vel.i = crate.vel.j = crate.vel.k = 0.0f;
	crate.ang_vel.i = crate.ang_vel.j = crate.ang_vel.k = 0.0f;
	crate.moving_sec = 5.99f;
	crate.sleep_timer = 0.44f;
	for (step = 0; step < 100; ++step)
	{
		spv3_prop_solve_step(&crate, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
		if (!crate.awake || crate.sleep_timer != 0.0f)
		{
			fprintf(stderr, "FAIL airborne prop slept in mid-air at step=%d z=%.3f\n", step, crate.pos.z);
			return 1;
		}
	}
	/* Now let it finish falling to z=0 and confirm it does sleep once grounded */
	for (step = 0; step < 300 && crate.awake; ++step)
		spv3_prop_solve_step(&crate, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
	if (crate.awake || !crate.grounded || !assert_near(crate.pos.z, 0.0f, 0.026f, "landed after long fall"))
		return 1;
	return 0;
}

static int test_scenery_tick_sync_and_rollback(void)
{
	real_point3d start_pos = { 0.0f, 0.0f, 2.0f };
	real_point3d prev_pos;
	struct spv3_loose_prop *prop;

	reset_scenery_fixture();
	init_mock_scenery_object(0, start_pos);
	prop = &spv3_loose_prop_pool[0];
	prop->active = TRUE;
	prop->awake = TRUE;
	prop->grounded = FALSE;
	prop->is_item = FALSE;
	prop->object_index = 0;
	prop->definition_index = 42;
	prop->node_count = 1;
	prop->mass_kg = 30.0f;
	prop->local_center.z = 0.3f;
	prop->half_extents.i = 0.3f; prop->half_extents.j = 0.3f; prop->half_extents.k = 0.3f;
	prop->radius = 0.3f;
	prop->pos = start_pos;
	prop->init_pos = start_pos;
	prop->rot.forward.i = 1.0f; prop->rot.left.j = 1.0f; prop->rot.up.k = 1.0f;
	prop->init_rot = prop->rot;
	prop->vel.i = 1.0f;

	/* 1. Normal tick calls object_set_position() and keeps real object_datum synced */
	spv3_ragdoll_scenery_tick();
	if (mock_set_pos_calls != 1 || prop->pos.x <= 0.01f ||
		!assert_near(mock_last_set_pos.x, prop->pos.x, 1.0e-5f, "last_set_pos x") ||
		!assert_near(mock_last_set_fwd.i, prop->rot.forward.i, 1.0e-5f, "last_set_fwd i") ||
		!assert_near(mock_last_set_up.k, prop->rot.up.k, 1.0e-5f, "last_set_up k") ||
		!assert_near(mock_objects[0].object.position.x, prop->pos.x, 1.0e-5f, "synced obj x") ||
		!assert_near(mock_objects[0].object.position.z, prop->pos.z, 1.0e-5f, "synced obj z"))
		return 1;

	/* 2. Out-of-map rollback: if object_set_position sets _object_outside_of_map_bit, roll back & zero lateral vel */
	prev_pos = prop->pos;
	mock_force_outside_once = TRUE;
	spv3_ragdoll_scenery_tick();
	if (!assert_near(prop->pos.x, prev_pos.x, 1.0e-5f, "rollback pos.x") ||
		!assert_near(prop->pos.z, prev_pos.z, 1.0e-5f, "rollback pos.z") ||
		!assert_near(prop->vel.i, 0.0f, 1.0e-5f, "rollback zeroes lateral vel") ||
		TEST_FLAG(mock_objects[0].object.flags, _object_outside_of_map_bit) ||
		!prop->awake)
	{
		fprintf(stderr, "FAIL out-of-map rollback failed (awake=%d flags=0x%lx)\n",
			(int)prop->awake, mock_objects[0].object.flags);
		return 1;
	}

	/* 3. Disconnected object pre-commit guard: skip object_set_position and revert solver step */
	mock_objects[0].object.flags &= ~FLAG(_object_connected_to_map_bit);
	prev_pos = prop->pos;
	mock_set_pos_calls = 0;
	spv3_ragdoll_scenery_tick();
	if (mock_set_pos_calls != 0 || !assert_near(prop->pos.z, prev_pos.z, 1.0e-5f, "disconnected rollback"))
	{
		fprintf(stderr, "FAIL pre-commit connected check did not block object_set_position\n");
		return 1;
	}
	return 0;
}

static int test_scenery_coop_client_and_stack_wake(void)
{
	real_point3d low_pos = { 0.0f, 0.0f, 0.0f };
	real_point3d high_pos = { 0.05f, 0.0f, 0.60f };
	real_point3d side_pos = { 3.0f, 0.0f, 0.0f };
	real_point3d item_pos = { 1.0f, 1.0f, 0.5f };
	real_point3d center = { 0.0f, 0.0f, 0.0f };
	real rad = 0.1f;
	struct spv3_loose_prop *low;
	struct spv3_loose_prop *high;
	struct spv3_loose_prop *side;
	struct spv3_loose_prop *item;
	int tick;

	/* 1. Scenery props vs item props: matrix override + client non-authority */
	reset_scenery_fixture();
	init_mock_scenery_object(0, low_pos);
	low = &spv3_loose_prop_pool[0];
	low->active = TRUE; low->awake = TRUE; low->grounded = TRUE; low->is_item = FALSE;
	low->object_index = 0; low->definition_index = 42; low->node_count = 1;
	low->mass_kg = 25.0f;
	low->local_center.z = 0.30f;
	low->half_extents.i = 0.40f; low->half_extents.j = 0.40f; low->half_extents.k = 0.30f;
	low->pos = low_pos; low->init_pos = low_pos;
	low->rot.forward.i = 1.0f; low->rot.left.j = 1.0f; low->rot.up.k = 1.0f; low->init_rot = low->rot;
	low->vel.i = 4.0f;

	item = &spv3_loose_prop_pool[3];
	item->active = TRUE; item->awake = TRUE; item->is_item = TRUE;
	item->object_index = 3; item->definition_index = 42; item->node_count = 1;
	item->bounds_center = item_pos; item->bounds_radius = 0.4f;

	if (spv3_ragdoll_node_matrices(0) != NULL ||
		spv3_ragdoll_adjust_bounding_sphere(0, &center, &rad))
	{
		fprintf(stderr, "FAIL scenery prop must not override node_matrices or adjust_bounding_sphere\n");
		return 1;
	}
	if (spv3_ragdoll_node_matrices(3) == NULL ||
		!spv3_ragdoll_adjust_bounding_sphere(3, &center, &rad))
	{
		fprintf(stderr, "FAIL is_item prop lost node_matrices or bounding_sphere override\n");
		return 1;
	}

	mock_connection = _game_connection_network_client;
	spv3_ragdoll_scenery_tick();
	if (mock_set_pos_calls != 0 || !assert_near(low->pos.x, 0.0f, 1.0e-5f, "client must not step scenery"))
		return 1;

	/* 2. Co-op host / solo: moving lower prop wakes stacked upper prop while distant side prop sleeps */
	mock_connection = _game_connection_network_server;
	init_mock_scenery_object(1, high_pos);
	high = &spv3_loose_prop_pool[1];
	*high = *low;
	high->awake = FALSE; high->grounded = TRUE;
	high->object_index = 1;
	high->pos = high_pos; high->init_pos = high_pos;
	high->vel.i = high->vel.j = high->vel.k = 0.0f;

	init_mock_scenery_object(2, side_pos);
	side = &spv3_loose_prop_pool[2];
	*side = *high;
	side->object_index = 2;
	side->pos = side_pos; side->init_pos = side_pos;

	spv3_ragdoll_scenery_tick();
	if (!high->awake || high->grounded || side->awake)
	{
		fprintf(stderr, "FAIL stack wake (high.awake=%d high.grounded=%d side.awake=%d)\n",
			(int)high->awake, (int)high->grounded, (int)side->awake);
		return 1;
	}

	/* Disable lateral velocity on lower crate? No, low already moved; let upper crate fall onto z=0 floor */
	for (tick = 0; tick < 180 && high->awake; ++tick)
		spv3_ragdoll_scenery_tick();
	if (!assert_near(high->pos.z, 0.0f, 0.005f, "woken stacked prop falls to floor") ||
		!assert_near(mock_objects[1].object.position.z, 0.0f, 0.005f, "woken object_set_position z") ||
		mock_acquire_calls != 0)
		return 1;
	return 0;
}

static int test_plant_spring_and_transform_fix(void)
{
	struct spv3_swaying_plant plant;
	real_point3d blast;
	int step;
	real peak_tilt;

	if (!spv3_scenery_is_plant("scenery\\flora\\palm_tree\\palm_tree") ||
		!spv3_scenery_is_plant("scenery\\bush\\bush_a\\bush_a") ||
		!spv3_scenery_is_plant("scenery\\fern\\fern_small\\fern_small")) {
		fprintf(stderr, "FAIL plant accept check\n");
		return 1;
	}
	if (spv3_scenery_is_plant("scenery\\trees\\stump\\stump") ||
		spv3_scenery_is_plant("scenery\\trees\\dead_tree\\dead_tree") ||
		spv3_scenery_is_plant("scenery\\trees\\log\\log") ||
		spv3_scenery_is_plant("scenery\\rocks\\rock\\rock")) {
		fprintf(stderr, "FAIL plant reject check\n");
		return 1;
	}

	memset(&plant, 0, sizeof(plant));
	plant.active = TRUE;
	plant.awake = FALSE;
	plant.object_index = 20;
	plant.node_count = 1;
	plant.pivot.x = 0.0f; plant.pivot.y = 0.0f; plant.pivot.z = 0.0f;
	plant.bounds_center.x = 0.0f; plant.bounds_center.y = 0.0f; plant.bounds_center.z = 0.5f;
	plant.height = 1.0f;
	plant.omega = 2.4f * 2.0f * PI;
	plant.max_tilt_rad = 10.0f * PI / 180.0f;
	plant.damping_ratio = 0.2f;
	set_identity_mat4x3(&plant.init_mats[0]);
	plant.out_matrices[0] = plant.init_mats[0];

	blast.x = -1.0f;
	blast.y = 0.0f;
	blast.z = 0.5f;
	spv3_plant_apply_blast(&plant, &blast, 1.0f, 4.0f, 3.0f);
	if (!plant.awake || plant.vel_x <= 0.0f) {
		fprintf(stderr, "FAIL blast did not wake plant and push away (+x)\n");
		return 1;
	}

	peak_tilt = 0.0f;
	for (step = 0; step < 600 && plant.awake; ++step) {
		spv3_plant_step_spring(&plant, SPV3_RAGDOLL_FIXED_DT);
		if (fabsf(plant.tilt_x) > peak_tilt) {
			peak_tilt = fabsf(plant.tilt_x);
		}
	}
	if (peak_tilt <= 0.001f || peak_tilt > plant.max_tilt_rad + 0.0005f) {
		fprintf(stderr, "FAIL plant tilt bound invalid (peak=%.4f max=%.4f)\n",
			peak_tilt, plant.max_tilt_rad);
		return 1;
	}
	if (plant.awake) {
		fprintf(stderr, "FAIL plant spring did not damp to sleep\n");
		return 1;
	}

	/* Clamped plant tilt keeps orthonormal rotation matrix (det(rot) ~ +1.0) and rejects NaN dt */
	plant.awake = TRUE;
	plant.tilt_x = plant.max_tilt_rad * 2.5f;
	plant.tilt_y = plant.max_tilt_rad * 2.5f;
	plant.vel_x = 0.5f;
	plant.vel_y = 0.5f;
	spv3_plant_step_spring(&plant, SPV3_RAGDOLL_FIXED_DT);
	{
		real_vector3d const *f = &plant.out_matrices[0].forward;
		real_vector3d const *l = &plant.out_matrices[0].left;
		real_vector3d const *u = &plant.out_matrices[0].up;
		real det =
			f->i * (l->j * u->k - l->k * u->j) -
			f->j * (l->i * u->k - l->k * u->i) +
			f->k * (l->i * u->j - l->j * u->i);
		volatile float zero_v = 0.0f;
		real nan_dt = zero_v / zero_v;
		real saved_tx = plant.tilt_x;

		if (!assert_near(det, 1.0f, 0.002f, "clamped plant orthonormal det"))
			return 1;
		spv3_plant_step_spring(&plant, nan_dt);
		if (plant.tilt_x != saved_tx) {
			fprintf(stderr, "FAIL plant solver corrupted tilt on NaN dt\n");
			return 1;
		}
	}

	if (opensauce_transform_fix_should_release(599, 600) != FALSE ||
		opensauce_transform_fix_should_release(600, 600) != TRUE) {
		fprintf(stderr, "FAIL transform_fix 20s (600 ticks) threshold check\n");
		return 1;
	}
	return 0;
}

static int test_freefall_antipop_antiworm(void)
{
	struct spv3_ragdoll_body body;
	int step;
	int i;
	real max_z;

	/* 1. High-altitude freefall: drop unpinned body from z=12.0; must NOT sleep mid-air and must reach floor */
	init_test_chain_body(&body, 1.6f, 0);
	for (i = 0; i < 3; ++i) {
		body.inv_mass[i] = 1.0f;
		body.pos[i].z = 12.0f + 0.4f * (real)i;
		body.prev_pos[i] = body.pos[i];
	}
	for (step = 0; step < 360; ++step) {
		spv3_ragdoll_solve_body(&body, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
		if (body.pos[0].z > 1.0f && body.sleeping) {
			fprintf(stderr, "FAIL body slept mid-air at z=%.3f (step=%d)\n", body.pos[0].z, step);
			return 1;
		}
	}
	if (body.pos[0].z > 0.35f) {
		fprintf(stderr, "FAIL freefall body stalled at z=%.3f above floor\n", body.pos[0].z);
		return 1;
	}
	for (step = 0; step < 360 && !body.sleeping; ++step) {
		spv3_ragdoll_solve_body(&body, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
	}
	if (!body.sleeping) {
		fprintf(stderr, "FAIL landed body did not sleep after reaching floor\n");
		return 1;
	}

	/* 2. Anti-sky-launch: penetrating floor must depenetrate without catapulting upward */
	init_test_chain_body(&body, 1.6f, 0);
	for (i = 0; i < 3; ++i) {
		body.inv_mass[i] = 1.0f;
		body.pos[i].z = -0.06f + 0.08f * (real)i;
		body.prev_pos[i] = body.pos[i];
	}
	max_z = 0.0f;
	for (step = 0; step < 60; ++step) {
		spv3_ragdoll_solve_body(&body, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
		if (body.pos[0].z > max_z)
			max_z = body.pos[0].z;
	}
	if (max_z > 0.30f) {
		fprintf(stderr, "FAIL depenetration launched body upward (max_z=%.4f)\n", max_z);
		return 1;
	}

	/* 3. Anti-worming: horizontal body resting on floor with small nudge stops cleanly */
	init_test_chain_body(&body, 1.6f, 0);
	for (i = 0; i < 3; ++i) {
		body.inv_mass[i] = 1.0f;
		body.pos[i].x = 0.4f * (real)i;
		body.pos[i].y = 0.0f;
		body.pos[i].z = 0.08f;
		body.prev_pos[i] = body.pos[i];
		body.prev_pos[i].x -= 0.20f * SPV3_RAGDOLL_FIXED_DT;
	}
	for (step = 0; step < 180; ++step) {
		spv3_ragdoll_solve_body(&body, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
	}
	if (fabsf(body.pos[0].x) >= 0.08f || !body.sleeping) {
		fprintf(stderr, "FAIL body wormed/failed to settle on flat floor (x=%.4f sleeping=%d)\n",
			body.pos[0].x, (int)body.sleeping);
		return 1;
	}
	return 0;
}

static int test_nan_safety(void)
{
	real_vector3d v;
	struct spv3_swaying_plant plant;
	struct spv3_loose_prop prop;
	volatile float zero_f = 0.0f;
	real nan_val = zero_f / zero_f;
	real inf_val = 1.0f / zero_f;

	v.i = nan_val;
	v.j = 1.0f;
	v.k = 0.0f;
	if (spv3_rd_vec_norm(&v)) {
		fprintf(stderr, "FAIL spv3_rd_vec_norm accepted NaN\n");
		return 1;
	}

	memset(&plant, 0, sizeof(plant));
	plant.active = TRUE;
	plant.awake = TRUE;
	plant.node_count = 1;
	plant.omega = 6.0f;
	plant.damping_ratio = 0.25f;
	plant.max_tilt_rad = 0.4f;
	plant.vel_x = inf_val;
	set_identity_mat4x3(&plant.init_mats[0]);
	plant.out_matrices[0] = plant.init_mats[0];
	spv3_plant_step_spring(&plant, SPV3_RAGDOLL_FIXED_DT);
	if (!spv3_rd_finite_float(plant.tilt_x) || !spv3_rd_finite_float(plant.vel_x) ||
		!spv3_rd_finite_float(plant.tilt_y) || !spv3_rd_finite_float(plant.vel_y)) {
		fprintf(stderr, "FAIL spv3_plant_step_spring left non-finite state on Inf vel\n");
		return 1;
	}

	memset(&prop, 0, sizeof(prop));
	prop.active = TRUE;
	prop.awake = TRUE;
	prop.node_count = 1;
	prop.mass_kg = 20.0f;
	prop.rot.forward.i = 1.0f;
	prop.rot.left.j = 1.0f;
	prop.rot.up.k = 1.0f;
	prop.ang_vel.i = nan_val;
	spv3_prop_solve_step(&prop, SPV3_RAGDOLL_FIXED_DT, 3.20866f, floor_collide, NULL);
	if (!spv3_rd_finite_float(prop.pos.x) || !spv3_rd_finite_float(prop.ang_vel.i)) {
		fprintf(stderr, "FAIL spv3_prop_solve_step left non-finite state on NaN ang_vel\n");
		return 1;
	}
	return 0;
}

static boolean test_unmarked(long object_index)
{
	if (object_index < 0 || object_index >= 32)
		return FALSE;
	return (mock_marked_bits & (1u << object_index)) == 0;
}

static boolean test_mark(long object_index)
{
	if (object_index < 0 || object_index >= 32)
		return FALSE;
	mock_marked_bits |= (1u << object_index);
	return TRUE;
}

static boolean dynamic_actor_only_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal)
{
	(void)ctx;
	(void)ignore_object_index;
	if (start->z > 0.5f && start->z + delta->k <= 0.8f)
	{
		hit_point->x = start->x;
		hit_point->y = start->y;
		hit_point->z = 0.8f;
		hit_normal->i = 0.60f;
		hit_normal->j = 0.0f;
		hit_normal->k = 0.80f;
		return TRUE;
	}
	return FALSE;
}

static boolean air_floor_false_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal)
{
	(void)ctx; (void)ignore_object_index; (void)start; (void)delta;
	(void)hit_point; (void)hit_normal;
	return FALSE;
}

static int test_scenery_antifreeze_and_eviction(void)
{
	struct spv3_loose_prop crate;
	short i;
	short slot;

	/* 1. Swept dynamic actor impact (k > 0.35) must NEVER latch grounded when ground_fn sees open air */
	memset(&crate, 0, sizeof(crate));
	crate.active = TRUE;
	crate.awake = TRUE;
	crate.grounded = FALSE;
	crate.object_index = 1;
	crate.node_count = 1;
	crate.mass_kg = 25.0f;
	crate.local_center.z = 0.30f;
	crate.half_extents.i = 0.30f;
	crate.half_extents.j = 0.30f;
	crate.half_extents.k = 0.30f;
	crate.radius = 0.30f;
	crate.pos.z = 0.90f;
	crate.init_pos = crate.pos;
	crate.rot.forward.i = 1.0f; crate.rot.left.j = 1.0f; crate.rot.up.k = 1.0f;
	crate.init_rot = crate.rot;
	crate.vel.k = -2.0f;

	spv3_prop_solve_step_ex(&crate, SPV3_RAGDOLL_FIXED_DT, 3.20866f,
		dynamic_actor_only_collide, NULL, air_floor_false_collide);
	if (crate.grounded || !crate.awake)
	{
		fprintf(stderr, "FAIL swept dynamic impact latched grounded mid-air (grounded=%d awake=%d)\n",
			(int)crate.grounded, (int)crate.awake);
		return 1;
	}

	/* 2. Pool eviction protection: never evict awake or !grounded scenery props */
	spv3_ragdoll_reset();
	for (i = 0; i < SPV3_LOOSE_PROP_MAX; i++)
	{
		spv3_loose_prop_pool[i].active = TRUE;
		spv3_loose_prop_pool[i].is_item = FALSE;
		spv3_loose_prop_pool[i].awake = TRUE;
		spv3_loose_prop_pool[i].grounded = FALSE;
	}
	if (spv3_loose_prop_select_eviction_slot() != NONE)
	{
		fprintf(stderr, "FAIL eviction picked an airborne/awake scenery prop\n");
		return 1;
	}
	/* Sleeping !grounded scenery must also NEVER be evicted */
	spv3_loose_prop_pool[5].awake = FALSE;
	spv3_loose_prop_pool[5].grounded = FALSE;
	if (spv3_loose_prop_select_eviction_slot() != NONE)
	{
		fprintf(stderr, "FAIL eviction picked a sleeping airborne scenery prop\n");
		return 1;
	}
	/* Sleeping grounded scenery is evictable, but sleeping item takes priority */
	spv3_loose_prop_pool[10].awake = FALSE;
	spv3_loose_prop_pool[10].grounded = TRUE;
	spv3_loose_prop_pool[20].is_item = TRUE;
	spv3_loose_prop_pool[20].awake = FALSE;
	slot = spv3_loose_prop_select_eviction_slot();
	if (slot != 20)
	{
		fprintf(stderr, "FAIL expected sleeping item slot 20, got %d\n", (int)slot);
		return 1;
	}

	/* 3. Sleeping-prop round-robin watchdog wakes displaced sleeping prop when floor disappears */
	reset_scenery_fixture();
	mock_ground_floor_enabled = FALSE;
	mock_ground_floor_z = -2.0f;
	{
		real_point3d high_start = { 0.0f, 0.0f, 1.5f };
		init_mock_scenery_object(0, high_start);
		spv3_loose_prop_pool[3] = crate;
		spv3_loose_prop_pool[3].active = TRUE;
		spv3_loose_prop_pool[3].awake = FALSE;
		spv3_loose_prop_pool[3].grounded = TRUE;
		spv3_loose_prop_pool[3].is_item = FALSE;
		spv3_loose_prop_pool[3].object_index = 0;
		spv3_loose_prop_pool[3].definition_index = 42;
		spv3_loose_prop_pool[3].pos = high_start;
		spv3_loose_prop_pool[3].init_pos = high_start;
		spv3_loose_prop_pool[3].vel.k = 0.0f;
	}
	spv3_ragdoll_scenery_tick();
	if (!spv3_loose_prop_pool[3].awake || spv3_loose_prop_pool[3].grounded)
	{
		fprintf(stderr, "FAIL sleeping watchdog did not wake unsupported crate (awake=%d grounded=%d)\n",
			(int)spv3_loose_prop_pool[3].awake, (int)spv3_loose_prop_pool[3].grounded);
		mock_ground_floor_enabled = TRUE;
		mock_ground_floor_z = 0.0f;
		return 1;
	}
	mock_ground_floor_enabled = TRUE;
	mock_ground_floor_z = 0.0f;
	for (i = 0; i < 240 && spv3_loose_prop_pool[3].awake; i++)
		spv3_ragdoll_scenery_tick();
	if (spv3_loose_prop_pool[3].awake || !spv3_loose_prop_pool[3].grounded ||
		!assert_near(spv3_loose_prop_pool[3].pos.z, 0.0f, 0.02f, "watchdog woke & landed crate at z=0"))
		return 1;
	return 0;
}

static int test_ragdoll_cross_cluster_visibility(void)
{
	long rendered[16];
	short count = 0;

	spv3_ragdoll_reset();
	memset(mock_objects, 0, sizeof(mock_objects));
	memset(mock_object_present, 0, sizeof(mock_object_present));
	mock_marked_bits = 0;
	mock_physics_active = TRUE;
	mock_frustum_visible = TRUE;
	mock_local_player_index = 0;
	mock_local_player.dead_unit_index = 2;

	/* Object 1: dead ragdoll whose bounds moved to rendered cluster 4 */
	mock_object_present[1] = TRUE;
	mock_objects[1].definition_index = 77;
	mock_objects[1].object.damage_flags = FLAG(_object_dead_bit);
	mock_objects[1].object.parent_object_index = NONE;
	spv3_ragdoll_pool[0].active = TRUE;
	spv3_ragdoll_pool[0].object_index = 1;
	spv3_ragdoll_pool[0].definition_index = 77;
	spv3_ragdoll_pool[0].bounds_center.x = 5.0f;
	spv3_ragdoll_pool[0].bounds_radius = 0.8f;

	render.cluster_index = 0;
	render.rendered_cluster_count = 2;
	mock_rendered_clusters[0].cluster_index = 0;
	mock_rendered_clusters[1].cluster_index = 4;
	mock_point_cluster = 4;

	count = spv3_ragdoll_include_rendered_objects(rendered, 0, 16, test_unmarked, test_mark);
	if (count != 1 || rendered[0] != 1)
	{
		fprintf(stderr, "FAIL moved ragdoll in visible cluster 4 not included (count=%d)\n", (int)count);
		return 1;
	}
	/* Second call must not duplicate already-marked object */
	count = spv3_ragdoll_include_rendered_objects(rendered, count, 16, test_unmarked, test_mark);
	if (count != 1)
	{
		fprintf(stderr, "FAIL unmarked check duplicated ragdoll\n");
		return 1;
	}
	/* Non-visible cluster is excluded for non-local dead units, EXCEPT local player's dead_unit_index in frustum */
	mock_marked_bits = 0;
	mock_point_cluster = 9;
	count = spv3_ragdoll_include_rendered_objects(rendered, 0, 16, test_unmarked, test_mark);
	if (count != 0)
	{
		fprintf(stderr, "FAIL non-visible cluster 9 included for remote ragdoll\n");
		return 1;
	}
	spv3_ragdoll_pool[0].object_index = 2;
	mock_object_present[2] = TRUE;
	mock_objects[2] = mock_objects[1];
	count = spv3_ragdoll_include_rendered_objects(rendered, 0, 16, test_unmarked, test_mark);
	if (count != 1 || rendered[0] != 2)
	{
		fprintf(stderr, "FAIL local dead unit ragdoll not kept visible inside camera frustum\n");
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "missing subtest name\n");
		return 2;
	}
	if (strcmp(argv[1], "canonical-rigs-and-bones") == 0) {
		return test_canonical_rigs_and_bones();
	}
	if (strcmp(argv[1], "looseness-and-sleep") == 0) {
		return test_looseness_and_sleep();
	}
	if (strcmp(argv[1], "death-anim-and-explosion-mult") == 0) {
		return test_death_anim_and_explosion_mult();
	}
	if (strcmp(argv[1], "loose-scenery-and-prop-solver") == 0) {
		return test_loose_scenery_and_prop_solver();
	}
	if (strcmp(argv[1], "plant-spring-and-transform-fix") == 0) {
		return test_plant_spring_and_transform_fix();
	}
	if (strcmp(argv[1], "freefall-antipop-antiworm") == 0) {
		return test_freefall_antipop_antiworm();
	}
	if (strcmp(argv[1], "nan-safety") == 0) {
		return test_nan_safety();
	}
	if (strcmp(argv[1], "scenery-flush-and-airborne-nosleep") == 0) {
		return test_scenery_flush_and_airborne_nosleep();
	}
	if (strcmp(argv[1], "scenery-tick-sync-and-rollback") == 0) {
		return test_scenery_tick_sync_and_rollback();
	}
	if (strcmp(argv[1], "scenery-coop-client-and-stack-wake") == 0) {
		return test_scenery_coop_client_and_stack_wake();
	}
	if (strcmp(argv[1], "scenery-antifreeze-and-eviction") == 0) {
		return test_scenery_antifreeze_and_eviction();
	}
	if (strcmp(argv[1], "ragdoll-cross-cluster-visibility") == 0) {
		return test_ragdoll_cross_cluster_visibility();
	}
	fprintf(stderr, "unknown subtest: %s\n", argv[1]);
	return 2;
}
