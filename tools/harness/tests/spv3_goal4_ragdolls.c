#include "harness.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef PIN
#define PIN(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))
#endif

typedef struct real_matrix3x3
{
	real_vector3d forward;
	real_vector3d left;
	real_vector3d up;
} real_matrix3x3;

typedef struct real_matrix4x3
{
	real scale;
	union
	{
		real n[4][3];
		struct
		{
			real_vector3d forward;
			real_vector3d left;
			real_vector3d up;
			real_point3d position;
		};
	};
} real_matrix4x3;

#define SPV3_RAGDOLL_FIXED_DT (1.0f / 60.0f)

#include "under_test.inc"

static boolean test_floor_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal)
{
	real z0 = start->z;
	real z1 = start->z + delta->k;

	(void)ctx;
	(void)ignore_object_index;
	if (z0 >= 0.0f && z1 <= 0.0f && delta->k < -1.0e-5f)
	{
		real t = (0.0f - z0) / delta->k;
		if (t < 0.0f) t = 0.0f;
		if (t > 1.0f) t = 1.0f;
		hit_point->x = start->x + delta->i * t;
		hit_point->y = start->y + delta->j * t;
		hit_point->z = 0.0f;
		hit_normal->i = 0.0f;
		hit_normal->j = 0.0f;
		hit_normal->k = 1.0f;
		return TRUE;
	}
	return FALSE;
}

static void init_humanoid_body(
	struct spv3_ragdoll_body *body,
	int weight_percent,
	real base_z,
	real vx,
	real vy,
	real vz)
{
	/* 15-node humanoid hierarchy (pelvis + spine + head + L/R arms + L/R legs) */
	static short const parents[15] = {
		-1,  0,  1,   1,  3,  4,   1,  6,  7,   0,  9, 10,   0, 12, 13
	};
	static byte const kinds[15] = {
		 0,  0,  2,   1,  2,  3,   1,  2,  3,   1,  2,  3,   1,  2,  3
	};
	static real const offsets[15][3] = {
		{  0.00f,  0.00f,  0.90f }, /* 0 pelvis */
		{  0.00f,  0.00f,  1.28f }, /* 1 spine */
		{  0.00f,  0.00f,  1.58f }, /* 2 head */
		{  0.00f,  0.18f,  1.28f }, /* 3 L upperarm */
		{  0.00f,  0.42f,  1.28f }, /* 4 L forearm */
		{  0.00f,  0.64f,  1.28f }, /* 5 L hand */
		{  0.00f, -0.18f,  1.28f }, /* 6 R upperarm */
		{  0.00f, -0.42f,  1.28f }, /* 7 R forearm */
		{  0.00f, -0.64f,  1.28f }, /* 8 R hand */
		{  0.00f,  0.12f,  0.86f }, /* 9 L thigh */
		{  0.00f,  0.12f,  0.48f }, /* 10 L calf */
		{  0.00f,  0.12f,  0.10f }, /* 11 L foot */
		{  0.00f, -0.12f,  0.86f }, /* 12 R thigh */
		{  0.00f, -0.12f,  0.48f }, /* 13 R calf */
		{  0.00f, -0.12f,  0.10f }, /* 14 R foot */
	};
	short i;
	real dt = SPV3_RAGDOLL_FIXED_DT;

	memset(body, 0, sizeof(*body));
	body->active = TRUE;
	body->object_index = 42;
	body->node_count = 15;
	body->weight_scale = spv3_ragdoll_weight_scale(weight_percent);
	body->node_pelvis = 0;
	body->node_spine_top = 1;
	body->node_hip_l = 9;
	body->node_hip_r = 12;
	body->init_pelvis_rot.forward.i = 1.0f;
	body->init_pelvis_rot.left.j = 1.0f;
	body->init_pelvis_rot.up.k = 1.0f;
	body->init_torso_up.k = 1.0f;
	body->init_torso_left.j = 1.0f;

	for (i = 0; i < 15; i++)
	{
		body->parent[i] = parents[i];
		body->primary_child[i] = -1;
		body->is_sim[i] = 1;
		body->joint_kind[i] = kinds[i];
		body->node_scale[i] = 1.0f;
		body->radius[i] = (i <= 1) ? 0.11f : 0.06f;
		body->inv_mass[i] = 1.0f / MAX(body->weight_scale, 0.15f);
		body->pos[i].x = offsets[i][0];
		body->pos[i].y = offsets[i][1];
		body->pos[i].z = offsets[i][2] + base_z;
		body->prev_pos[i].x = body->pos[i].x - vx * dt;
		body->prev_pos[i].y = body->pos[i].y - vy * dt;
		body->prev_pos[i].z = body->pos[i].z - vz * dt;
		body->rest_local[i].scale = 1.0f;
		body->rest_local[i].forward.i = 1.0f;
		body->rest_local[i].left.j = 1.0f;
		body->rest_local[i].up.k = 1.0f;
	}
	for (i = 1; i < 15; i++)
	{
		short p = body->parent[i];
		real dx = body->pos[i].x - body->pos[p].x;
		real dy = body->pos[i].y - body->pos[p].y;
		real dz = body->pos[i].z - body->pos[p].z;
		body->rest_len[i] = (real)sqrt((double)(dx * dx + dy * dy + dz * dz));
		body->rest_dir_in_parent[i].i = dx / body->rest_len[i];
		body->rest_dir_in_parent[i].j = dy / body->rest_len[i];
		body->rest_dir_in_parent[i].k = dz / body->rest_len[i];
		if (p > 0 && body->primary_child[p] < 0)
		{
			body->primary_child[p] = i;
			body->rest_child_dir[p] = body->rest_dir_in_parent[i];
		}
	}
	body->brace_count = 0;
	body->braces[body->brace_count].a = 9;
	body->braces[body->brace_count].b = 12;
	body->braces[body->brace_count].rest_dist = 0.24f;
	body->braces[body->brace_count].stiffness = 0.90f;
	body->brace_count++;
	spv3_ragdoll_rebuild_matrices(body);
}

int main(int argc, char **argv)
{
	char const *case_name = argc > 1 ? argv[1] : "";

	CASE("faction-classify-and-exclude")
	{
		CHECK(spv3_ragdoll_classify_faction("characters\\flood\\flood_elite\\flood_elite") == SPV3_RAGDOLL_FACTION_FLOOD,
			"flood_elite -> FLOOD");
		CHECK(spv3_ragdoll_classify_faction("characters\\marine_armored\\odst\\odst") == SPV3_RAGDOLL_FACTION_MARINES,
			"odst -> MARINES");
		CHECK(spv3_ragdoll_classify_faction("characters\\oni_scientist\\captain") == SPV3_RAGDOLL_FACTION_CREWMEN,
			"oni_scientist/captain -> CREWMEN");
		CHECK(spv3_ragdoll_classify_faction("characters\\elite\\elite_commander") == SPV3_RAGDOLL_FACTION_ELITES,
			"elite -> ELITES");
		CHECK(spv3_ragdoll_classify_faction("characters\\brute\\brute_major") == SPV3_RAGDOLL_FACTION_BRUTES,
			"brute -> BRUTES");
		CHECK(spv3_ragdoll_classify_faction("characters\\jackal_ss\\skirmisher") == SPV3_RAGDOLL_FACTION_JACKALS,
			"jackal_ss/skirmisher -> JACKALS");
		CHECK(spv3_ragdoll_classify_faction("characters\\grunt\\grunt_heavy") == SPV3_RAGDOLL_FACTION_GRUNTS,
			"grunt -> GRUNTS");
		CHECK(spv3_ragdoll_classify_faction("characters\\hunter\\hunter") == SPV3_RAGDOLL_FACTION_HUNTERS,
			"hunter -> HUNTERS");
		CHECK(spv3_ragdoll_classify_faction("characters\\cyborg\\cyborg") == SPV3_RAGDOLL_FACTION_OTHER,
			"cyborg -> OTHER");

		CHECK(spv3_ragdoll_tag_is_excluded("vehicles\\c_turret\\c_turret_mp"), "turret excluded");
		CHECK(spv3_ragdoll_tag_is_excluded("characters\\monitor\\monitor"), "monitor excluded");
		CHECK(spv3_ragdoll_tag_is_excluded("characters\\flood_infection\\flood_infection"), "infection form excluded");
		CHECK(!spv3_ragdoll_tag_is_excluded("characters\\elite\\elite_minor"), "elite not excluded");

		CHECK(!spv3_ragdoll_node_is_simulated(3, "bip01_mandible_l"), "mandible excluded");
		CHECK(!spv3_ragdoll_node_is_simulated(4, "bip01_antenna"), "antenna excluded");
		CHECK(!spv3_ragdoll_node_is_simulated(5, "bip01_spike"), "spike excluded");
		CHECK(!spv3_ragdoll_node_is_simulated(6, "bip01_ponytail"), "ponytail excluded");
		CHECK(!spv3_ragdoll_node_is_simulated(7, "bip01_grip_r"), "grip excluded");
		CHECK(!spv3_ragdoll_node_is_simulated(8, "bip01_toe_l"), "toe excluded");
		CHECK(!spv3_ragdoll_node_is_simulated(9, "bip01_sack"), "sack excluded");
		CHECK(spv3_ragdoll_node_is_simulated(0, "bip01_arbitrary_root"), "node 0 always simulated");
		CHECK(spv3_ragdoll_node_is_simulated(2, "bip01_l_thigh"), "thigh simulated");

		CHECK(fabsf(spv3_ragdoll_weight_scale(42) - 0.42f) < 0.001f, "weight_scale 42 pct");
		CHECK(spv3_ragdoll_impulse_multiplier(42) > spv3_ragdoll_impulse_multiplier(100),
			"42 pct impulse multiplier > 100 pct");
		return 0;
	}

	CASE("pbd-drop-skinning-weight-and-sleep")
	{
		struct spv3_ragdoll_body settled;
		struct spv3_ragdoll_body light_b, heavy_b;
		real init_vx_light, init_vx_heavy;
		int step;
		short i;

		/* 1. Drop onto floor z=0 and verify constraint preservation, floor contact, matrix validity, and sleep */
		init_humanoid_body(&settled, 60, 0.25f, 0.4f, 0.0f, 0.0f);
		for (step = 0; step < 510; step++)
			spv3_ragdoll_solve_body(&settled, SPV3_RAGDOLL_FIXED_DT, 3.20866f, test_floor_collide, NULL);

		CHECK(settled.active, "settled body remains active");
		{
			short worst_i = 0;
			real worst_spd = 0.0f;
			for (i = 0; i < settled.node_count; i++)
			{
				real_vector3d dv;
				real s;
				dv.i = settled.pos[i].x - settled.prev_pos[i].x;
				dv.j = settled.pos[i].y - settled.prev_pos[i].y;
				dv.k = settled.pos[i].z - settled.prev_pos[i].z;
				s = spv3_rd_vec_len(&dv) / SPV3_RAGDOLL_FIXED_DT;
				if (s > worst_spd) { worst_spd = s; worst_i = i; }
			}
			CHECK(settled.sleeping, "settled body enters sleep (timer=%.3f worst_node=%d spd=%.4f z=%.3f)",
				(double)settled.sleep_timer, (int)worst_i, (double)worst_spd, (double)settled.pos[worst_i].z);
		}
		for (i = 0; i < settled.node_count; i++)
		{
			CHECK(spv3_rd_finite_matrix4x3(&settled.out_matrices[i]), "output matrix finite");
			CHECK(settled.pos[i].z >= settled.radius[i] - 0.02f, "node stays above floor z=0");
			{
				real fn = spv3_rd_vec_len(&settled.out_matrices[i].forward);
				real ln = spv3_rd_vec_len(&settled.out_matrices[i].left);
				real un = spv3_rd_vec_len(&settled.out_matrices[i].up);
				CHECK(fabsf(fn - 1.0f) < 0.01f && fabsf(ln - 1.0f) < 0.01f && fabsf(un - 1.0f) < 0.01f,
					"matrix axes orthonormal");
			}
			if (i > 0)
			{
				short p = settled.parent[i];
				real dx = settled.pos[i].x - settled.pos[p].x;
				real dy = settled.pos[i].y - settled.pos[p].y;
				real dz = settled.pos[i].z - settled.pos[p].z;
				real dist = (real)sqrt((double)(dx * dx + dy * dy + dz * dz));
				real drift = fabsf(dist - settled.rest_len[i]) / settled.rest_len[i];
				CHECK(drift < 0.015f, "bone length drift < 1.5 pct");
			}
			if (i > 0 && settled.primary_child[i] > 0)
			{
				short c = settled.primary_child[i];
				real_vector3d bone_dir;
				real_vector3d mat_dir;
				real_matrix3x3 r3;
				bone_dir.i = settled.pos[c].x - settled.pos[i].x;
				bone_dir.j = settled.pos[c].y - settled.pos[i].y;
				bone_dir.k = settled.pos[c].z - settled.pos[i].z;
				spv3_rd_vec_norm(&bone_dir);
				r3.forward = settled.out_matrices[i].forward;
				r3.left = settled.out_matrices[i].left;
				r3.up = settled.out_matrices[i].up;
				mat_dir = spv3_rd_rot3_vec(&r3, &settled.rest_child_dir[i]);
				CHECK(spv3_rd_dot(&bone_dir, &mat_dir) > 0.98f, "limb matrix oriented along child bone");
			}
		}

		/* 2. Lighter 42% weight throws farther than 100% weight under identical scaled explosive impulse */
		init_vx_light = 3.0f * spv3_ragdoll_impulse_multiplier(42);
		init_vx_heavy = 3.0f * spv3_ragdoll_impulse_multiplier(100);
		init_humanoid_body(&light_b, 42, 0.50f, init_vx_light, 0.0f, 1.5f * spv3_ragdoll_impulse_multiplier(42));
		init_humanoid_body(&heavy_b, 100, 0.50f, init_vx_heavy, 0.0f, 1.5f * spv3_ragdoll_impulse_multiplier(100));
		for (step = 0; step < 90; step++)
		{
			spv3_ragdoll_solve_body(&light_b, SPV3_RAGDOLL_FIXED_DT, 3.20866f, test_floor_collide, NULL);
			spv3_ragdoll_solve_body(&heavy_b, SPV3_RAGDOLL_FIXED_DT, 3.20866f, test_floor_collide, NULL);
		}
		CHECK(light_b.pos[0].x > heavy_b.pos[0].x + 0.5f, "lighter 42 pct ragdoll thrown farther than 100 pct");
		return 0;
	}

	CHECK(0, "unknown case");
}
