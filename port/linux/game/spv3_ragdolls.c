/*
SPV3_RAGDOLLS.C

Clean-room client-side articulated PBD ragdoll physics solver with per-faction
body weight scaling for SPV3.4 (strictly isolated to SPV3 mode).
*/

#include "cseries.h"
#include "game/game.h"
#include "game/players.h"
#include "interface/ui_widget.h"
#include "main/main.h"
#include "math/real_math.h"
#include "models/model_animation_definitions.h"
#include "models/model_definitions.h"
#include "models/models.h"
#include "objects/object_definitions.h"
#include "objects/objects.h"
#include "physics/collision_bsp_definitions.h"
#include "physics/collision_model_definitions.h"
#include "physics/collisions.h"
#include "render/render.h"
#include "render/render_cameras_internal.h"
#include "scenario/scenario.h"
#include "structures/structure_bsp_definitions.h"
#include "tag_files/tag_groups.h"
#include "units/units.h"

#include "cache_subengine.h"
#include "launchpad_mode.h"
#include "opensauce_hs.h"
#include "spv3_ragdolls.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

extern int config_boolean(char const *name);
extern long config_integer(char const *name);
extern unsigned long config_changes(void);
extern real global_gravity;

enum
{
	SPV3_RAGDOLL_SOLVER_ITERS = 6,
	SPV3_RAGDOLL_IMPULSE_RING = 16
};

/* 1 Halo world unit ~= 3.048 m; global_gravity = 0.0035651792 wu/tick^2 @ 30 Hz = 3.2087 wu/s^2. */
#define SPV3_RAGDOLL_GRAVITY_WU 3.20866f
#define SPV3_RAGDOLL_DEFAULT_LOOSENESS 1.6f
#define SPV3_RAGDOLL_BODY_FRICTION 0.8f
#define SPV3_RAGDOLL_MAX_MOVING_SECONDS 6.0f
#define SPV3_RAGDOLL_DEATH_ANIM_PORTION 0.7f
#define SPV3_RAGDOLL_DEATH_ANIM_MAX_SECONDS 4.0f
#define SPV3_RAGDOLL_AIRBORNE_FALL_SPEED 0.03f
#define SPV3_SCENERY_MAX_SIZE 2.0f
#define SPV3_SCENERY_EXPLOSION_PUSH 3.2f
#define SPV3_PLANT_SWAY_STRENGTH 1.0f
#define SPV3_PLANT_MAX_TILT_DEG 10.0f
#define SPV3_PLANT_SWAY_SPEED 2.4f
#define SPV3_PLANT_DAMPING 0.2f

struct spv3_ragdoll_rig_desc
{
	char const *tag_path;
	real torso_r;
	real limb_r;
	real head_r;
	real ext_r;
	real brace_stiffness;
};

static struct spv3_ragdoll_rig_desc const spv3_ragdoll_rigs[SPV3_RAGDOLL_RIG_COUNT] =
{
	{ "characters\\crewman\\crewman",                          0.10f, 0.055f, 0.085f, 0.045f, 0.85f },
	{ "characters\\cyborg\\cyborg",                            0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "characters\\cyborg\\cyborg_unarmed",                    0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "characters\\cyborg_mp\\cyborg_mp",                      0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "characters\\elite\\elite",                              0.13f, 0.068f, 0.095f, 0.055f, 0.88f },
	{ "characters\\elite\\elite special",                      0.13f, 0.068f, 0.095f, 0.055f, 0.88f },
	{ "characters\\elite\\elite special cinematic",            0.13f, 0.068f, 0.095f, 0.055f, 0.88f },
	{ "characters\\floodcarrier\\floodcarrier",                0.15f, 0.075f, 0.110f, 0.055f, 0.82f },
	{ "characters\\floodcombat elite\\floodcombat elite",      0.13f, 0.065f, 0.095f, 0.055f, 0.84f },
	{ "characters\\floodcombat_human\\floodcombat_human",      0.11f, 0.060f, 0.090f, 0.050f, 0.84f },
	{ "characters\\grunt\\grunt",                              0.11f, 0.055f, 0.085f, 0.045f, 0.86f },
	{ "characters\\grunt\\grunt specops",                      0.11f, 0.055f, 0.085f, 0.045f, 0.86f },
	{ "characters\\hunter\\hunter",                            0.18f, 0.095f, 0.120f, 0.070f, 0.94f },
	{ "characters\\jackal\\jackal",                            0.10f, 0.052f, 0.085f, 0.045f, 0.86f },
	{ "characters\\jackal\\jackal major",                      0.10f, 0.052f, 0.085f, 0.045f, 0.86f },
	{ "characters\\marine\\marine",                            0.11f, 0.058f, 0.088f, 0.048f, 0.88f },
	{ "characters\\marine_armored\\marine_armored",            0.11f, 0.058f, 0.088f, 0.048f, 0.88f },
	{ "characters\\marine_armored\\marine_armored_sniper",     0.11f, 0.058f, 0.088f, 0.048f, 0.88f },
	{ "characters\\marine_armored\\marine_armored_unarmed",    0.11f, 0.058f, 0.088f, 0.048f, 0.88f },
	{ "digsite\\characters\\cyborg\\00_e3\\cyborg_00_e3",      0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "digsite\\characters\\cyborg\\00_mac\\cyborg_00_mac",    0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "digsite\\characters\\cyborg\\00_mac\\cyborg_00_mac_mp", 0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "digsite\\characters\\cyborg\\01_e3\\cyborg_01_e3",      0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "digsite\\characters\\cyborg\\99_e3\\cyborg_99_e3",      0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "digsite\\characters\\cyborg\\99_e3\\cyborg_99_e3_mp",   0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "digsite\\characters\\cyborg\\99_mac\\_h2\\cyborg_99_mac_h2",    0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "digsite\\characters\\cyborg\\99_mac\\_h2\\cyborg_99_mac_h2_mp", 0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "digsite\\characters\\cyborg\\99_mac\\cyborg_99_mac",    0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "digsite\\characters\\cyborg\\99_mac\\cyborg_99_mac_mp", 0.12f, 0.065f, 0.095f, 0.052f, 0.90f },
	{ "digsite\\characters\\drinol\\00_mac\\drinol",           0.16f, 0.085f, 0.110f, 0.065f, 0.92f },
	{ "digsite\\characters\\elite\\99_mac\\elite_99",          0.13f, 0.068f, 0.095f, 0.055f, 0.88f },
	{ "digsite\\characters\\slug_man\\slug_man",               0.12f, 0.062f, 0.092f, 0.050f, 0.85f }
};

struct spv3_ragdoll_impulse_entry
{
	long object_index;
	short node_index;
	long tick;
	boolean explosive;
	real_vector3d velocity_delta;
};

static struct spv3_ragdoll_body spv3_ragdoll_pool[SPV3_RAGDOLL_MAX_ACTIVE];
static struct spv3_loose_prop spv3_loose_prop_pool[SPV3_LOOSE_PROP_MAX];
static struct spv3_swaying_plant spv3_plant_pool[SPV3_PLANT_MAX];
static struct spv3_ragdoll_impulse_entry spv3_ragdoll_impulses[SPV3_RAGDOLL_IMPULSE_RING];
static short spv3_ragdoll_impulse_cursor = 0;
static long spv3_ragdoll_evicted[SPV3_RAGDOLL_MAX_ACTIVE];
static short spv3_ragdoll_evicted_cursor = 0;
static boolean spv3_ragdoll_rendering = FALSE;
static real spv3_ragdoll_last_game_time = -1.0f;
static real spv3_ragdoll_accum_sec = 0.0f;
static short spv3_ragdoll_last_bsp = NONE;
static short spv3_prop_watchdog_cursor = 0;
static boolean spv3_world_physics_enabled = TRUE;
static boolean spv3_ragdoll_death_anim_enabled = FALSE;

#define SPV3_RAGDOLL_FIXED_DT (1.0f / 60.0f)

static int spv3_ragdoll_cached_weights[SPV3_RAGDOLL_FACTION_COUNT] =
{
	60, 90, 90, 42, 42, 42, 60, 60, 60
};

/* ---------- pure classification & weight helpers */

static boolean spv3_ragdoll_contains_ci(
	char const *haystack,
	char const *needle)
{
	size_t nlen;
	char const *p;

	if (!haystack || !needle || !needle[0])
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

short spv3_ragdoll_classify_faction(
	char const *tag_name)
{
	if (!tag_name || !tag_name[0])
		return SPV3_RAGDOLL_FACTION_OTHER;

	/* Check Flood first so flood_elite / flood_brute / flood_human classify as Flood. */
	if (spv3_ragdoll_contains_ci(tag_name, "flood"))
		return SPV3_RAGDOLL_FACTION_FLOOD;
	if (spv3_ragdoll_contains_ci(tag_name, "crewman") ||
		spv3_ragdoll_contains_ci(tag_name, "scientist") ||
		spv3_ragdoll_contains_ci(tag_name, "captain") ||
		spv3_ragdoll_contains_ci(tag_name, "cortana"))
		return SPV3_RAGDOLL_FACTION_CREWMEN;
	if (spv3_ragdoll_contains_ci(tag_name, "marine") ||
		spv3_ragdoll_contains_ci(tag_name, "odst") ||
		spv3_ragdoll_contains_ci(tag_name, "johnson") ||
		spv3_ragdoll_contains_ci(tag_name, "stacker"))
		return SPV3_RAGDOLL_FACTION_MARINES;
	if (spv3_ragdoll_contains_ci(tag_name, "elite") ||
		spv3_ragdoll_contains_ci(tag_name, "arbiter") ||
		spv3_ragdoll_contains_ci(tag_name, "zealot") ||
		spv3_ragdoll_contains_ci(tag_name, "honor_guard"))
		return SPV3_RAGDOLL_FACTION_ELITES;
	if (spv3_ragdoll_contains_ci(tag_name, "brute"))
		return SPV3_RAGDOLL_FACTION_BRUTES;
	if (spv3_ragdoll_contains_ci(tag_name, "jackal") ||
		spv3_ragdoll_contains_ci(tag_name, "skirmisher"))
		return SPV3_RAGDOLL_FACTION_JACKALS;
	if (spv3_ragdoll_contains_ci(tag_name, "grunt"))
		return SPV3_RAGDOLL_FACTION_GRUNTS;
	if (spv3_ragdoll_contains_ci(tag_name, "hunter"))
		return SPV3_RAGDOLL_FACTION_HUNTERS;
	return SPV3_RAGDOLL_FACTION_OTHER;
}

boolean spv3_ragdoll_tag_is_excluded(
	char const *tag_name)
{
	if (!tag_name || !tag_name[0])
		return TRUE;
	if (spv3_ragdoll_contains_ci(tag_name, "cannon") ||
		spv3_ragdoll_contains_ci(tag_name, "turret") ||
		spv3_ragdoll_contains_ci(tag_name, "monitor") ||
		spv3_ragdoll_contains_ci(tag_name, "cortana") ||
		spv3_ragdoll_contains_ci(tag_name, "biomass") ||
		spv3_ragdoll_contains_ci(tag_name, "fish") ||
		spv3_ragdoll_contains_ci(tag_name, "dummy") ||
		spv3_ragdoll_contains_ci(tag_name, "flood_infection") ||
		spv3_ragdoll_contains_ci(tag_name, "flood_spider") ||
		spv3_ragdoll_contains_ci(tag_name, "sentinel") ||
		spv3_ragdoll_contains_ci(tag_name, "sparrowhawk") ||
		spv3_ragdoll_contains_ci(tag_name, "pelican"))
		return TRUE;
	return FALSE;
}

static boolean spv3_ragdoll_path_equal_ci(
	char const *a,
	char const *b)
{
	if (!a || !b)
		return FALSE;
	while (*a && *b)
	{
		unsigned char ca = (unsigned char)tolower((unsigned char)*a++);
		unsigned char cb = (unsigned char)tolower((unsigned char)*b++);
		if (ca == '/') ca = '\\';
		if (cb == '/') cb = '\\';
		if (ca != cb)
			return FALSE;
	}
	return *a == '\0' && *b == '\0';
}

short spv3_ragdoll_find_rig(
	char const *tag_name)
{
	short i;

	if (!tag_name || !tag_name[0])
		return -1;
	for (i = 0; i < SPV3_RAGDOLL_RIG_COUNT; i++)
	{
		if (spv3_ragdoll_path_equal_ci(tag_name, spv3_ragdoll_rigs[i].tag_path))
			return i;
	}
	return -1;
}

char const *spv3_ragdoll_rig_name(
	short rig_index)
{
	if (rig_index >= 0 && rig_index < SPV3_RAGDOLL_RIG_COUNT)
		return spv3_ragdoll_rigs[rig_index].tag_path;
	return "auto_rig";
}

boolean spv3_ragdoll_node_is_simulated(
	short node_index,
	char const *node_name)
{
	if (node_index == 0)
		return TRUE;
	if (!node_name || !node_name[0])
		return FALSE;

	/* Secondary / decorative / finger bones stay rigidly parented to their simulated parent. */
	if (spv3_ragdoll_contains_ci(node_name, "mandible") ||
		spv3_ragdoll_contains_ci(node_name, "jaw") ||
		spv3_ragdoll_contains_ci(node_name, "antenna") ||
		spv3_ragdoll_contains_ci(node_name, "spike") ||
		spv3_ragdoll_contains_ci(node_name, "ponytail") ||
		spv3_ragdoll_contains_ci(node_name, "grip") ||
		spv3_ragdoll_contains_ci(node_name, "toe") ||
		spv3_ragdoll_contains_ci(node_name, "sack") ||
		spv3_ragdoll_contains_ci(node_name, "flap") ||
		spv3_ragdoll_contains_ci(node_name, "shield") ||
		spv3_ragdoll_contains_ci(node_name, "index") ||
		spv3_ragdoll_contains_ci(node_name, "ring") ||
		spv3_ragdoll_contains_ci(node_name, "thumb"))
		return FALSE;

	if (spv3_ragdoll_contains_ci(node_name, "pelvis") ||
		spv3_ragdoll_contains_ci(node_name, "root") ||
		spv3_ragdoll_contains_ci(node_name, "spine") ||
		spv3_ragdoll_contains_ci(node_name, "chest") ||
		spv3_ragdoll_contains_ci(node_name, "torso") ||
		spv3_ragdoll_contains_ci(node_name, "neck") ||
		spv3_ragdoll_contains_ci(node_name, "head") ||
		spv3_ragdoll_contains_ci(node_name, "clavicle") ||
		spv3_ragdoll_contains_ci(node_name, "shoulder") ||
		spv3_ragdoll_contains_ci(node_name, "upperarm") ||
		spv3_ragdoll_contains_ci(node_name, "upper arm") ||
		spv3_ragdoll_contains_ci(node_name, "bicep") ||
		spv3_ragdoll_contains_ci(node_name, "forearm") ||
		spv3_ragdoll_contains_ci(node_name, "fore arm") ||
		spv3_ragdoll_contains_ci(node_name, "hand") ||
		spv3_ragdoll_contains_ci(node_name, "thigh") ||
		spv3_ragdoll_contains_ci(node_name, "calf") ||
		spv3_ragdoll_contains_ci(node_name, "shin") ||
		spv3_ragdoll_contains_ci(node_name, "knee") ||
		spv3_ragdoll_contains_ci(node_name, "horselink") ||
		spv3_ragdoll_contains_ci(node_name, "foot"))
		return TRUE;

	return FALSE;
}

real spv3_ragdoll_weight_scale(
	int weight_percent)
{
	int clamped = PIN(weight_percent, 10, 200);
	return (real)clamped / 100.0f;
}

real spv3_ragdoll_impulse_multiplier(
	int weight_percent)
{
	real w = spv3_ragdoll_weight_scale(weight_percent);
	real inv = (w > 0.05f) ? (1.0f / w) : 4.0f;
	return PIN(inv, 0.5f, 4.0f);
}

real spv3_ragdoll_explosion_strength_multiplier(
	char const *damage_tag_name)
{
	if (damage_tag_name && spv3_ragdoll_contains_ci(damage_tag_name, "brute_shot"))
		return 2.0f;
	return 1.0f;
}

boolean spv3_ragdoll_should_take_over(
	boolean play_death_anim,
	boolean player_at_once,
	boolean is_player,
	boolean is_airborne,
	real vert_speed_wu_per_tick,
	real anim_fraction,
	real dead_seconds)
{
	if (!play_death_anim)
		return TRUE;
	if (player_at_once && is_player)
		return TRUE;
	if (is_airborne || (real)fabs((double)vert_speed_wu_per_tick) >= 0.03f)
		return TRUE;
	if (anim_fraction >= 0.7f)
		return TRUE;
	if (dead_seconds >= 4.0f)
		return TRUE;
	return FALSE;
}

boolean spv3_scenery_is_plant(
	char const *tag_name)
{
	static char const *const includes[] = {
		"tree", "bush", "shrub", "plant", "fern", "palm", "foliage",
		"leaf", "leaves", "flora", "vine", "reed", "grass", "sapling", "pine"
	};
	static char const *const ignores[] = {
		"stump", "log", "dead", "rock", "boulder", "street", "lamp", "light", "trunk_base", "root"
	};
	int i;
	boolean matched = FALSE;

	if (!tag_name || !tag_name[0])
		return FALSE;
	for (i = 0; i < (int)(sizeof(includes) / sizeof(includes[0])); i++)
	{
		if (spv3_ragdoll_contains_ci(tag_name, includes[i]))
		{
			matched = TRUE;
			break;
		}
	}
	if (!matched)
		return FALSE;
	for (i = 0; i < (int)(sizeof(ignores) / sizeof(ignores[0])); i++)
	{
		if (spv3_ragdoll_contains_ci(tag_name, ignores[i]))
			return FALSE;
	}
	return TRUE;
}

boolean spv3_scenery_is_loose(
	char const *tag_name,
	real bounding_diameter,
	boolean has_collision_model,
	short coll_node_count)
{
	static char const *const ignores[] = {
		"generator", "shield", "tree", "rock", "boulder", "cliff", "stump",
		"pillar", "door", "bridge", "wall", "terrain", "column", "light", "sky"
	};
	int i;

	if (!tag_name || !tag_name[0] || !has_collision_model)
		return FALSE;
	if (bounding_diameter <= 0.01f || bounding_diameter > 2.0f)
		return FALSE;
	for (i = 0; i < (int)(sizeof(ignores) / sizeof(ignores[0])); i++)
	{
		if (spv3_ragdoll_contains_ci(tag_name, ignores[i]))
			return FALSE;
	}
	if (coll_node_count > 1)
	{
		if (!spv3_ragdoll_contains_ci(tag_name, "c_storage") &&
			!spv3_ragdoll_contains_ci(tag_name, "c_uplink"))
			return FALSE;
	}
	return TRUE;
}

real spv3_scenery_mass_kg(
	char const *tag_name,
	real bounding_diameter)
{
	real d;

	if (tag_name && spv3_ragdoll_contains_ci(tag_name, "oxygen_tank"))
		return 1000.0f;
	d = MAX(bounding_diameter, 0.1f);
	return PIN(d * d * d * 45.0f, 8.0f, 350.0f);
}

/* ---------- pure vector / rotation helpers */

static boolean spv3_rd_finite_float(real v)
{
	return (v == v) && v > -1.0e5f && v < 1.0e5f;
}

static boolean spv3_rd_finite_matrix4x3(real_matrix4x3 const *m)
{
	int r, c;

	if (!m || !spv3_rd_finite_float(m->scale))
		return FALSE;
	for (r = 0; r < 4; r++)
	{
		for (c = 0; c < 3; c++)
		{
			if (!spv3_rd_finite_float(m->n[r][c]))
				return FALSE;
		}
	}
	return TRUE;
}

static real spv3_rd_vec_len(real_vector3d const *v)
{
	return (real)sqrt((double)(v->i * v->i + v->j * v->j + v->k * v->k));
}

static boolean spv3_rd_vec_norm(real_vector3d *v)
{
	real l = spv3_rd_vec_len(v);

	if (!(l >= 1.0e-5f) || !spv3_rd_finite_float(l))
		return FALSE;
	v->i /= l;
	v->j /= l;
	v->k /= l;
	return TRUE;
}

static real_vector3d spv3_rd_cross(real_vector3d const *a, real_vector3d const *b)
{
	real_vector3d r;
	r.i = a->j * b->k - a->k * b->j;
	r.j = a->k * b->i - a->i * b->k;
	r.k = a->i * b->j - a->j * b->i;
	return r;
}

static real spv3_rd_dot(real_vector3d const *a, real_vector3d const *b)
{
	return a->i * b->i + a->j * b->j + a->k * b->k;
}

static real_vector3d spv3_rd_rot3_vec(real_matrix3x3 const *m, real_vector3d const *v)
{
	real_vector3d out;
	out.i = m->forward.i * v->i + m->left.i * v->j + m->up.i * v->k;
	out.j = m->forward.j * v->i + m->left.j * v->j + m->up.j * v->k;
	out.k = m->forward.k * v->i + m->left.k * v->j + m->up.k * v->k;
	return out;
}

static real_vector3d spv3_rd_rot4_vec(real_matrix4x3 const *m, real_vector3d const *v)
{
	real_vector3d out;
	out.i = m->forward.i * v->i + m->left.i * v->j + m->up.i * v->k;
	out.j = m->forward.j * v->i + m->left.j * v->j + m->up.j * v->k;
	out.k = m->forward.k * v->i + m->left.k * v->j + m->up.k * v->k;
	return out;
}

static real_vector3d spv3_rd_rot4_transpose_vec(real_matrix4x3 const *m, real_vector3d const *v)
{
	real_vector3d out;
	out.i = m->forward.i * v->i + m->forward.j * v->j + m->forward.k * v->k;
	out.j = m->left.i * v->i + m->left.j * v->j + m->left.k * v->k;
	out.k = m->up.i * v->i + m->up.j * v->j + m->up.k * v->k;
	return out;
}

static void spv3_rd_orthonormalize(real_matrix3x3 *m)
{
	real d;

	if (!spv3_rd_vec_norm(&m->forward))
	{
		m->forward.i = 1.0f; m->forward.j = 0.0f; m->forward.k = 0.0f;
	}
	d = spv3_rd_dot(&m->left, &m->forward);
	m->left.i -= d * m->forward.i;
	m->left.j -= d * m->forward.j;
	m->left.k -= d * m->forward.k;
	if (!spv3_rd_vec_norm(&m->left))
	{
		real_vector3d ref;
		if (fabs((double)m->forward.k) > 0.9)
		{
			ref.i = 0.0f; ref.j = 1.0f; ref.k = 0.0f;
		}
		else
		{
			ref.i = 0.0f; ref.j = 0.0f; ref.k = 1.0f;
		}
		m->left = spv3_rd_cross(&ref, &m->forward);
		spv3_rd_vec_norm(&m->left);
	}
	m->up = spv3_rd_cross(&m->forward, &m->left);
	spv3_rd_vec_norm(&m->up);
}

static void spv3_rd_rot_between_vectors(
	real_vector3d const *from_unit,
	real_vector3d const *to_unit,
	real_matrix3x3 *out)
{
	real_vector3d v = spv3_rd_cross(from_unit, to_unit);
	real c = spv3_rd_dot(from_unit, to_unit);

	if (c < -0.9995f)
	{
		real_vector3d axis;
		real_vector3d t;
		real x, y, z;

		if (fabs((double)from_unit->i) > 0.9)
		{
			axis.i = 0.0f; axis.j = 1.0f; axis.k = 0.0f;
		}
		else
		{
			axis.i = 1.0f; axis.j = 0.0f; axis.k = 0.0f;
		}
		t = spv3_rd_cross(from_unit, &axis);
		spv3_rd_vec_norm(&t);
		x = t.i; y = t.j; z = t.k;
		out->forward.i = 2.0f * x * x - 1.0f; out->forward.j = 2.0f * x * y;        out->forward.k = 2.0f * x * z;
		out->left.i    = 2.0f * x * y;        out->left.j    = 2.0f * y * y - 1.0f; out->left.k    = 2.0f * y * z;
		out->up.i      = 2.0f * x * z;        out->up.j      = 2.0f * y * z;        out->up.k      = 2.0f * z * z - 1.0f;
		return;
	}
	else if (c > 0.99995f)
	{
		out->forward.i = 1.0f; out->forward.j = 0.0f; out->forward.k = 0.0f;
		out->left.i    = 0.0f; out->left.j    = 1.0f; out->left.k    = 0.0f;
		out->up.i      = 0.0f; out->up.j      = 0.0f; out->up.k      = 1.0f;
		return;
	}
	else
	{
		real k = 1.0f / (1.0f + c);
		real vx = v.i, vy = v.j, vz = v.k;

		out->forward.i = c + vx * vx * k;
		out->forward.j = vx * vy * k + vz;
		out->forward.k = vx * vz * k - vy;

		out->left.i = vx * vy * k - vz;
		out->left.j = c + vy * vy * k;
		out->left.k = vy * vz * k + vx;

		out->up.i = vx * vz * k + vy;
		out->up.j = vy * vz * k - vx;
		out->up.k = c + vz * vz * k;
	}
}

static real_matrix3x3 spv3_rd_mul_rot3(real_matrix3x3 const *a, real_matrix3x3 const *b)
{
	real_matrix3x3 out;
	out.forward = spv3_rd_rot3_vec(a, &b->forward);
	out.left = spv3_rd_rot3_vec(a, &b->left);
	out.up = spv3_rd_rot3_vec(a, &b->up);
	return out;
}

static real_matrix3x3 spv3_rd_basis_from_two_axes(
	real_vector3d const *up_axis,
	real_vector3d const *left_hint)
{
	real_matrix3x3 m;
	real_vector3d u = *up_axis;
	real_vector3d f;

	if (!spv3_rd_vec_norm(&u))
	{
		u.i = 0.0f; u.j = 0.0f; u.k = 1.0f;
	}
	f = spv3_rd_cross(left_hint, &u);
	if (!spv3_rd_vec_norm(&f))
	{
		real_vector3d alt;
		if (fabs((double)u.j) > 0.9)
		{
			alt.i = 1.0f; alt.j = 0.0f; alt.k = 0.0f;
		}
		else
		{
			alt.i = 0.0f; alt.j = 1.0f; alt.k = 0.0f;
		}
		f = spv3_rd_cross(&alt, &u);
		spv3_rd_vec_norm(&f);
	}
	m.forward = f;
	m.up = u;
	m.left = spv3_rd_cross(&m.up, &m.forward);
	spv3_rd_vec_norm(&m.left);
	return m;
}

static real_matrix3x3 spv3_rd_transpose3(real_matrix3x3 const *m)
{
	real_matrix3x3 t;
	t.forward.i = m->forward.i; t.forward.j = m->left.i; t.forward.k = m->up.i;
	t.left.i    = m->forward.j; t.left.j    = m->left.j; t.left.k    = m->up.j;
	t.up.i      = m->forward.k; t.up.j      = m->left.k; t.up.k      = m->up.k;
	return t;
}

static void spv3_rd_invert_rigid4x3(
	real_matrix4x3 const *in,
	real_matrix4x3 *out)
{
	real s = (in->scale > 1.0e-4f) ? in->scale : 1.0f;
	real inv_s = 1.0f / s;
	real px = in->position.x, py = in->position.y, pz = in->position.z;

	out->scale = inv_s;
	out->forward.i = in->forward.i; out->forward.j = in->left.i; out->forward.k = in->up.i;
	out->left.i    = in->forward.j; out->left.j    = in->left.j; out->left.k    = in->up.j;
	out->up.i      = in->forward.k; out->up.j      = in->left.k; out->up.k      = in->up.k;
	out->position.x = -(out->forward.i * px + out->left.i * py + out->up.i * pz) * inv_s;
	out->position.y = -(out->forward.j * px + out->left.j * py + out->up.j * pz) * inv_s;
	out->position.z = -(out->forward.k * px + out->left.k * py + out->up.k * pz) * inv_s;
}

static void spv3_rd_mul4x3(
	real_matrix4x3 const *a,
	real_matrix4x3 const *b,
	real_matrix4x3 *out)
{
	real sa = (a->scale > 1.0e-4f) ? a->scale : 1.0f;
	real_matrix3x3 ar, br, rr;

	ar.forward = a->forward; ar.left = a->left; ar.up = a->up;
	br.forward = b->forward; br.left = b->left; br.up = b->up;
	rr = spv3_rd_mul_rot3(&ar, &br);

	out->scale = sa * ((b->scale > 1.0e-4f) ? b->scale : 1.0f);
	out->forward = rr.forward;
	out->left = rr.left;
	out->up = rr.up;
	out->position.x = a->position.x + sa * (a->forward.i * b->position.x + a->left.i * b->position.y + a->up.i * b->position.z);
	out->position.y = a->position.y + sa * (a->forward.j * b->position.x + a->left.j * b->position.y + a->up.j * b->position.z);
	out->position.z = a->position.z + sa * (a->forward.k * b->position.x + a->left.k * b->position.y + a->up.k * b->position.z);
}

/* ---------- pure constraint & matrix reconstruction */

static void spv3_rd_solve_distance(
	real_point3d *a,
	real_point3d *b,
	real inv_ma,
	real inv_mb,
	real target_dist,
	real stiffness)
{
	real dx = b->x - a->x;
	real dy = b->y - a->y;
	real dz = b->z - a->z;
	real dist = (real)sqrt((double)(dx * dx + dy * dy + dz * dz));
	real w_sum = inv_ma + inv_mb;
	real diff;

	if (!(dist >= 1.0e-5f) || !spv3_rd_finite_float(dist) || !(w_sum >= 1.0e-6f) || !spv3_rd_finite_float(w_sum))
		return;
	diff = ((dist - target_dist) / dist) * stiffness / w_sum;
	a->x += dx * diff * inv_ma;
	a->y += dy * diff * inv_ma;
	a->z += dz * diff * inv_ma;
	b->x -= dx * diff * inv_mb;
	b->y -= dy * diff * inv_mb;
	b->z -= dz * diff * inv_mb;
}

static void spv3_rd_enforce_cone(
	struct spv3_ragdoll_body *body,
	short child_idx,
	real min_cos)
{
	short p;
	short gp;
	real_vector3d parent_dir;
	real_vector3d cur_dir;
	real len, dot_val;

	if (child_idx < 0 || child_idx >= body->node_count)
		return;
	p = body->parent[child_idx];
	if (p < 0 || p >= body->node_count || !body->is_sim[p])
		return;
	gp = body->parent[p];
	if (gp < 0 || gp >= body->node_count || !body->is_sim[gp])
		return;

	parent_dir.i = body->pos[p].x - body->pos[gp].x;
	parent_dir.j = body->pos[p].y - body->pos[gp].y;
	parent_dir.k = body->pos[p].z - body->pos[gp].z;
	if (!spv3_rd_vec_norm(&parent_dir))
		return;

	cur_dir.i = body->pos[child_idx].x - body->pos[p].x;
	cur_dir.j = body->pos[child_idx].y - body->pos[p].y;
	cur_dir.k = body->pos[child_idx].z - body->pos[p].z;
	len = spv3_rd_vec_len(&cur_dir);
	if (!(len >= 1.0e-4f) || !spv3_rd_finite_float(len))
		return;
	cur_dir.i /= len; cur_dir.j /= len; cur_dir.k /= len;

	dot_val = spv3_rd_dot(&cur_dir, &parent_dir);
	if (dot_val < min_cos)
	{
		/* Project cur_dir back onto the allowed cone around parent_dir. */
		real_vector3d perp;
		real sin_cone = (real)sqrt((double)MAX(0.0f, 1.0f - min_cos * min_cos));
		real_vector3d corrected;
		real nx, ny, nz;

		perp.i = cur_dir.i - dot_val * parent_dir.i;
		perp.j = cur_dir.j - dot_val * parent_dir.j;
		perp.k = cur_dir.k - dot_val * parent_dir.k;
		if (!spv3_rd_vec_norm(&perp))
		{
			real_vector3d ref;
			if (fabs((double)parent_dir.j) > 0.9)
			{
				ref.i = 1.0f; ref.j = 0.0f; ref.k = 0.0f;
			}
			else
			{
				ref.i = 0.0f; ref.j = 1.0f; ref.k = 0.0f;
			}
			perp = spv3_rd_cross(&ref, &parent_dir);
			if (!spv3_rd_vec_norm(&perp))
				return;
		}
		/* Project 45% toward the allowed cone so joints bend smoothly without ringing. */
		corrected.i = cur_dir.i + (min_cos * parent_dir.i + sin_cone * perp.i - cur_dir.i) * 0.45f;
		corrected.j = cur_dir.j + (min_cos * parent_dir.j + sin_cone * perp.j - cur_dir.j) * 0.45f;
		corrected.k = cur_dir.k + (min_cos * parent_dir.k + sin_cone * perp.k - cur_dir.k) * 0.45f;
		if (!spv3_rd_vec_norm(&corrected))
			return;

		nx = body->pos[p].x + corrected.i * len;
		ny = body->pos[p].y + corrected.j * len;
		nz = body->pos[p].z + corrected.k * len;

		/* Strictly positional cone limit projection; post-solver velocity derivation handles damping. */
		body->pos[child_idx].x = nx;
		body->pos[child_idx].y = ny;
		body->pos[child_idx].z = nz;
	}
}

void spv3_ragdoll_rebuild_matrices(
	struct spv3_ragdoll_body *body)
{
	short i;
	real_matrix3x3 pelvis_rot;
	real_point3d min_pt, max_pt;
	boolean any_finite = TRUE;

	if (!body || !body->active || body->node_count <= 0 || body->node_count > SPV3_RAGDOLL_MAX_NODES)
		return;

	/* Reconstruct pelvis rotation from torso triad (pelvis->spine_top & hip_l->hip_r). */
	pelvis_rot = body->init_pelvis_rot;
	if (body->node_spine_top >= 0 && body->node_spine_top < body->node_count)
	{
		real_vector3d cur_up;
		cur_up.i = body->pos[body->node_spine_top].x - body->pos[0].x;
		cur_up.j = body->pos[body->node_spine_top].y - body->pos[0].y;
		cur_up.k = body->pos[body->node_spine_top].z - body->pos[0].z;

		if (spv3_rd_vec_norm(&cur_up))
		{
			if (body->node_hip_l >= 0 && body->node_hip_l < body->node_count &&
				body->node_hip_r >= 0 && body->node_hip_r < body->node_count)
			{
				real_vector3d cur_left;
				real_matrix3x3 init_basis, cur_basis, inv_init, delta;

				cur_left.i = body->pos[body->node_hip_l].x - body->pos[body->node_hip_r].x;
				cur_left.j = body->pos[body->node_hip_l].y - body->pos[body->node_hip_r].y;
				cur_left.k = body->pos[body->node_hip_l].z - body->pos[body->node_hip_r].z;
				if (!spv3_rd_vec_norm(&cur_left))
				{
					cur_left = body->init_torso_left;
				}
				init_basis = spv3_rd_basis_from_two_axes(&body->init_torso_up, &body->init_torso_left);
				cur_basis = spv3_rd_basis_from_two_axes(&cur_up, &cur_left);
				inv_init = spv3_rd_transpose3(&init_basis);
				delta = spv3_rd_mul_rot3(&cur_basis, &inv_init);
				pelvis_rot = spv3_rd_mul_rot3(&delta, &body->init_pelvis_rot);
			}
			else
			{
				real_matrix3x3 delta;
				spv3_rd_rot_between_vectors(&body->init_torso_up, &cur_up, &delta);
				pelvis_rot = spv3_rd_mul_rot3(&delta, &body->init_pelvis_rot);
			}
			spv3_rd_orthonormalize(&pelvis_rot);
		}
	}

	body->out_matrices[0].scale = (body->node_scale[0] > 0.01f) ? body->node_scale[0] : 1.0f;
	body->out_matrices[0].forward = pelvis_rot.forward;
	body->out_matrices[0].left = pelvis_rot.left;
	body->out_matrices[0].up = pelvis_rot.up;
	body->out_matrices[0].position = body->pos[0];

	/* Propagate child matrices in topological order (parents always precede children in mod2). */
	min_pt = body->pos[0];
	max_pt = body->pos[0];
	for (i = 1; i < body->node_count; i++)
	{
		short p = body->parent[i];

		if (p < 0 || p >= i)
			p = 0;

		if (body->is_sim[i])
		{
			real_matrix4x3 const *pm = &body->out_matrices[p];
			real_matrix3x3 prot, local_r, base_rot, delta, rot;
			short c_idx = body->primary_child[i];
			real_vector3d ref_dir, cur_dir;

			prot.forward = pm->forward;
			prot.left = pm->left;
			prot.up = pm->up;
			local_r.forward = body->rest_local[i].forward;
			local_r.left = body->rest_local[i].left;
			local_r.up = body->rest_local[i].up;
			base_rot = spv3_rd_mul_rot3(&prot, &local_r);

			if (c_idx > 0 && c_idx < body->node_count && body->is_sim[c_idx])
			{
				ref_dir = spv3_rd_rot3_vec(&base_rot, &body->rest_child_dir[i]);
				cur_dir.i = body->pos[c_idx].x - body->pos[i].x;
				cur_dir.j = body->pos[c_idx].y - body->pos[i].y;
				cur_dir.k = body->pos[c_idx].z - body->pos[i].z;
			}
			else
			{
				ref_dir = spv3_rd_rot4_vec(pm, &body->rest_dir_in_parent[i]);
				cur_dir.i = body->pos[i].x - body->pos[p].x;
				cur_dir.j = body->pos[i].y - body->pos[p].y;
				cur_dir.k = body->pos[i].z - body->pos[p].z;
			}

			if (spv3_rd_vec_norm(&ref_dir) && spv3_rd_vec_norm(&cur_dir))
			{
				spv3_rd_rot_between_vectors(&ref_dir, &cur_dir, &delta);
				rot = spv3_rd_mul_rot3(&delta, &base_rot);
				spv3_rd_orthonormalize(&rot);
			}
			else
			{
				rot = base_rot;
			}

			body->out_matrices[i].scale = (body->node_scale[i] > 0.01f) ? body->node_scale[i] : 1.0f;
			body->out_matrices[i].forward = rot.forward;
			body->out_matrices[i].left = rot.left;
			body->out_matrices[i].up = rot.up;
			body->out_matrices[i].position = body->pos[i];
		}
		else
		{
			/* Rigid decorative child: parent_world * rest_local. */
			spv3_rd_mul4x3(&body->out_matrices[p], &body->rest_local[i], &body->out_matrices[i]);
			body->pos[i] = body->out_matrices[i].position;
		}

		if (!spv3_rd_finite_matrix4x3(&body->out_matrices[i]))
		{
			any_finite = FALSE;
			break;
		}

		if (body->pos[i].x < min_pt.x) min_pt.x = body->pos[i].x;
		if (body->pos[i].y < min_pt.y) min_pt.y = body->pos[i].y;
		if (body->pos[i].z < min_pt.z) min_pt.z = body->pos[i].z;
		if (body->pos[i].x > max_pt.x) max_pt.x = body->pos[i].x;
		if (body->pos[i].y > max_pt.y) max_pt.y = body->pos[i].y;
		if (body->pos[i].z > max_pt.z) max_pt.z = body->pos[i].z;
	}

	if (!any_finite || !spv3_rd_finite_matrix4x3(&body->out_matrices[0]))
	{
		body->active = FALSE;
		return;
	}

	{
		real_vector3d half;
		body->bounds_center.x = 0.5f * (min_pt.x + max_pt.x);
		body->bounds_center.y = 0.5f * (min_pt.y + max_pt.y);
		body->bounds_center.z = 0.5f * (min_pt.z + max_pt.z);
		half.i = 0.5f * (max_pt.x - min_pt.x);
		half.j = 0.5f * (max_pt.y - min_pt.y);
		half.k = 0.5f * (max_pt.z - min_pt.z);
		body->bounds_radius = spv3_rd_vec_len(&half) + 0.35f;
	}
}

void spv3_ragdoll_solve_body(
	struct spv3_ragdoll_body *body,
	real dt,
	real gravity_wu_per_sec2,
	spv3_ragdoll_collide_fn collide_fn,
	void *collide_ctx)
{
	real_point3d old_pos[SPV3_RAGDOLL_MAX_NODES];
	real_vector3d pre_vel[SPV3_RAGDOLL_MAX_NODES];
	real_vector3d hit_normal[SPV3_RAGDOLL_MAX_NODES];
	byte hit_flags[SPV3_RAGDOLL_MAX_NODES];
	short i, iter;
	short grounded_nodes = 0;
	real looseness;
	real torso_cone_cos;
	real air_drag;
	real body_max_pre_spd = 0.0f;
	real max_allowed_spd;
	real max_speed = 0.0f;
	real move_cap;

	if (!body || !body->active || body->sleeping ||
		body->node_count <= 0 || body->node_count > SPV3_RAGDOLL_MAX_NODES)
		return;
	if (!(dt > 0.0001f))
		return;
	if (dt > 0.05f)
		dt = 0.05f;

	looseness = (body->looseness >= 0.5f && body->looseness <= 4.0f) ?
		body->looseness : 1.6f;
	torso_cone_cos = PIN(0.32f - (looseness - 1.0f) * 0.14f, -0.15f, 0.45f);

	/* Realistic gentle air drag so falling bodies accelerate naturally instead of stalling in mid-air. */
	air_drag = 0.996f - 0.002f * PIN(body->weight_scale, 0.2f, 2.0f);
	air_drag = PIN(air_drag, 0.992f, 0.996f);

	/* Predict positions using explicit pre-step velocities (prev_pos untouched during constraints). */
	for (i = 0; i < body->node_count; i++)
	{
		real vx, vy, vz, vlen;

		old_pos[i] = body->pos[i];
		hit_flags[i] = 0;
		hit_normal[i].i = 0.0f;
		hit_normal[i].j = 0.0f;
		hit_normal[i].k = 0.0f;
		pre_vel[i].i = 0.0f;
		pre_vel[i].j = 0.0f;
		pre_vel[i].k = 0.0f;

		if (!body->is_sim[i])
			continue;
		vx = (body->pos[i].x - body->prev_pos[i].x) / dt;
		vy = (body->pos[i].y - body->prev_pos[i].y) / dt;
		vz = (body->pos[i].z - body->prev_pos[i].z) / dt;
		vlen = (real)sqrt((double)(vx * vx + vy * vy + vz * vz));
		if (vlen > 18.0f)
		{
			real s = 18.0f / vlen;
			vx *= s; vy *= s; vz *= s;
		}
		vx *= air_drag;
		vy *= air_drag;
		vz = vz * air_drag - gravity_wu_per_sec2 * dt;
		vlen = (real)sqrt((double)(vx * vx + vy * vy + vz * vz));
		if (vlen > 18.0f)
		{
			real s = 18.0f / vlen;
			vx *= s; vy *= s; vz *= s;
			vlen = 18.0f;
		}
		if (vlen > body_max_pre_spd)
			body_max_pre_spd = vlen;

		pre_vel[i].i = vx;
		pre_vel[i].j = vy;
		pre_vel[i].k = vz;
		body->pos[i].x = old_pos[i].x + vx * dt;
		body->pos[i].y = old_pos[i].y + vy * dt;
		body->pos[i].z = old_pos[i].z + vz * dt;
	}

	/* Apply anatomical joint cone limits once before PBD projection (knees/elbows stay strict). */
	for (i = 1; i < body->node_count; i++)
	{
		if (!body->is_sim[i])
			continue;
		if (body->joint_kind[i] == 2)
			spv3_rd_enforce_cone(body, i, -0.35f);
		else if (body->joint_kind[i] == 0)
			spv3_rd_enforce_cone(body, i, torso_cone_cos);
	}

	/* Position-only PBD distance & collision iterations (never mutate prev_pos inside loop). */
	for (iter = 0; iter < SPV3_RAGDOLL_SOLVER_ITERS; iter++)
	{
		for (i = 1; i < body->node_count; i++)
		{
			short p = body->parent[i];
			if (!body->is_sim[i] || p < 0 || p >= body->node_count || !body->is_sim[p])
				continue;
			spv3_rd_solve_distance(&body->pos[p], &body->pos[i],
				body->inv_mass[p], body->inv_mass[i], body->rest_len[i], 0.96f);
		}

		for (i = 0; i < body->brace_count && i < SPV3_RAGDOLL_MAX_BRACES; i++)
		{
			struct spv3_ragdoll_brace const *br = &body->braces[i];
			if (br->a < 0 || br->a >= body->node_count || br->b < 0 || br->b >= body->node_count)
				continue;
			spv3_rd_solve_distance(&body->pos[br->a], &body->pos[br->b],
				body->inv_mass[br->a], body->inv_mass[br->b], br->rest_dist, br->stiffness);
		}

		if (collide_fn)
		{
			for (i = 0; i < body->node_count; i++)
			{
				real_vector3d delta;
				real_point3d hit_pt;
				real_vector3d hit_n;
				real r;

				if (!body->is_sim[i])
					continue;
				r = body->radius[i];
				delta.i = body->pos[i].x - old_pos[i].x;
				delta.j = body->pos[i].y - old_pos[i].y;
				delta.k = body->pos[i].z - old_pos[i].z;
				if ((delta.i * delta.i + delta.j * delta.j + delta.k * delta.k) > 1.0e-7f)
				{
					real_vector3d swept = delta;
					real dlen = spv3_rd_vec_len(&delta);

					if (dlen > 1.0e-5f)
					{
						real extend = (dlen + r) / dlen;
						real true_spd = dlen / dt;
						void *knock_ctx = (iter == 0 && true_spd >= 0.35f) ? collide_ctx : NULL;
						if (knock_ctx)
							*(real *)knock_ctx = true_spd;
						swept.i *= extend; swept.j *= extend; swept.k *= extend;
						if (collide_fn(knock_ctx, body->object_index, &old_pos[i], &swept, &hit_pt, &hit_n))
						{
							real tx = hit_pt.x + hit_n.i * r;
							real ty = hit_pt.y + hit_n.j * r;
							real tz = hit_pt.z + hit_n.k * r;
							real pdx = tx - old_pos[i].x;
							real pdy = ty - old_pos[i].y;
							real pdz = tz - old_pos[i].z;
							real pdlen = (real)sqrt((double)(pdx * pdx + pdy * pdy + pdz * pdz));
							real max_disp = dlen + r * 1.5f;

							if (pdlen > max_disp && pdlen > 1.0e-5f)
							{
								real s = max_disp / pdlen;
								tx = old_pos[i].x + pdx * s;
								ty = old_pos[i].y + pdy * s;
								tz = old_pos[i].z + pdz * s;
							}
							body->pos[i].x = tx;
							body->pos[i].y = ty;
							body->pos[i].z = tz;
							hit_flags[i] |= 1;
							if (hit_n.k > 0.35f)
								hit_flags[i] |= 2;
							hit_normal[i] = hit_n;
						}
					}
				}

				/* Vertical ground-support guard prevents floor sinking or micro-bobbing. */
				{
					real_point3d above = body->pos[i];
					real_vector3d down;
					down.i = 0.0f;
					down.j = 0.0f;
					down.k = -(0.10f + r * 1.35f);
					above.z += 0.08f;
					if (collide_fn(NULL, body->object_index, &above, &down, &hit_pt, &hit_n) &&
						hit_n.k > 0.35f)
					{
						real min_z = hit_pt.z + r;
						if (body->pos[i].z <= min_z + 0.015f)
						{
							if (!(hit_flags[i] & 1) || hit_n.k >= hit_normal[i].k)
								hit_normal[i] = hit_n;
							hit_flags[i] |= 3;
						}
						if (body->pos[i].z < min_z)
							body->pos[i].z = min_z;
					}
				}
			}
		}
	}

	/* Derive post-constraint velocities safely (no depenetration sky-launch, no floor worming). */
	max_allowed_spd = body_max_pre_spd + gravity_wu_per_sec2 * dt * 2.5f;
	max_allowed_spd = PIN(max_allowed_spd, 0.40f, 18.0f);

	for (i = 0; i < body->node_count; i++)
	{
		real_vector3d nv;
		real spd;

		if (!body->is_sim[i])
			continue;
		if (hit_flags[i] & 2)
			grounded_nodes++;

		nv.i = (body->pos[i].x - old_pos[i].x) / dt;
		nv.j = (body->pos[i].y - old_pos[i].y) / dt;
		nv.k = (body->pos[i].z - old_pos[i].z) / dt;
		spd = spv3_rd_vec_len(&nv);
		if (spd > max_allowed_spd && spd > 1.0e-5f)
		{
			real s = max_allowed_spd / spd;
			nv.i *= s; nv.j *= s; nv.k *= s;
		}

		if (hit_flags[i] != 0)
		{
			real_vector3d n = hit_normal[i];
			real pre_vn, vn, target_vn, vn_after;
			real_vector3d vt;
			real vt_len;

			if (!spv3_rd_vec_norm(&n))
			{
				n.i = 0.0f; n.j = 0.0f; n.k = 1.0f;
			}
			pre_vn = spv3_rd_dot(&pre_vel[i], &n);
			vn = spv3_rd_dot(&nv, &n);
			target_vn = (pre_vn < -1.8f) ? MIN(-pre_vn * 0.12f, 1.1f) : 0.0f;
			if (vn < 0.0f || vn > target_vn)
			{
				real corr = vn - target_vn;
				nv.i -= corr * n.i;
				nv.j -= corr * n.j;
				nv.k -= corr * n.k;
			}

			vn_after = spv3_rd_dot(&nv, &n);
			vt.i = nv.i - vn_after * n.i;
			vt.j = nv.j - vn_after * n.j;
			vt.k = nv.k - vn_after * n.k;
			vt_len = spv3_rd_vec_len(&vt);
			if (vt_len < 0.35f)
			{
				real stic = (body->age_sec > 0.12f) ? 0.0f : 0.25f;
				vt.i *= stic; vt.j *= stic; vt.k *= stic;
			}
			else
			{
				real fric = (hit_flags[i] & 2) ? 0.80f : 0.88f;
				vt.i *= fric; vt.j *= fric; vt.k *= fric;
			}
			nv.i = vt.i + vn_after * n.i;
			nv.j = vt.j + vn_after * n.j;
			nv.k = vt.k + vn_after * n.k;
		}

		spd = spv3_rd_vec_len(&nv);
		if ((hit_flags[i] & 2) && body->age_sec > 0.25f && spd < 0.18f)
		{
			nv.i = 0.0f; nv.j = 0.0f; nv.k = 0.0f;
			spd = 0.0f;
		}

		body->prev_pos[i].x = body->pos[i].x - nv.i * dt;
		body->prev_pos[i].y = body->pos[i].y - nv.j * dt;
		body->prev_pos[i].z = body->pos[i].z - nv.k * dt;
		if (spd > max_speed)
			max_speed = spd;
	}

	body->age_sec += dt;
	body->moving_sec += dt;
	/* Guard against out-of-world ragdoll falls leaving attached armor lights floating alone. */
	if (body->node_count > 0 &&
		(!spv3_rd_finite_float(body->pos[0].x) ||
		 !spv3_rd_finite_float(body->pos[0].y) ||
		 !spv3_rd_finite_float(body->pos[0].z) ||
		 body->pos[0].z < body->init_pelvis_z - 30.0f))
	{
		for (i = 0; i < body->node_count; i++)
		{
			if (spv3_rd_finite_float(old_pos[i].x) &&
				spv3_rd_finite_float(old_pos[i].y) &&
				spv3_rd_finite_float(old_pos[i].z))
			{
				body->pos[i] = old_pos[i];
				body->prev_pos[i] = old_pos[i];
			}
			else
			{
				body->active = FALSE;
				return;
			}
		}
		body->sleeping = TRUE;
		spv3_ragdoll_rebuild_matrices(body);
		return;
	}
	if ((grounded_nodes > 0 || gravity_wu_per_sec2 <= 0.01f) &&
		body->age_sec > 0.50f && max_speed < 0.28f)
	{
		for (i = 0; i < body->node_count; i++)
		{
			if (!body->is_sim[i])
				continue;
			body->prev_pos[i].x = body->pos[i].x - (body->pos[i].x - body->prev_pos[i].x) * 0.70f;
			body->prev_pos[i].y = body->pos[i].y - (body->pos[i].y - body->prev_pos[i].y) * 0.70f;
			body->prev_pos[i].z = body->pos[i].z - (body->pos[i].z - body->prev_pos[i].z) * 0.70f;
		}
	}

	move_cap = (grounded_nodes > 0 || gravity_wu_per_sec2 <= 0.01f) ? 6.0f : 20.0f;
	if (body->moving_sec >= move_cap)
	{
		body->sleeping = TRUE;
	}
	else if ((grounded_nodes > 0 || gravity_wu_per_sec2 <= 0.01f) &&
		body->age_sec > 0.45f && max_speed < 0.16f)
	{
		body->sleep_timer += dt;
		if (body->sleep_timer >= 0.50f)
			body->sleeping = TRUE;
	}
	else if (max_speed < 0.25f && (grounded_nodes > 0 || gravity_wu_per_sec2 <= 0.01f))
	{
		body->sleep_timer = MAX(0.0f, body->sleep_timer - dt * 0.5f);
	}
	else
	{
		body->sleep_timer = 0.0f;
	}

	spv3_ragdoll_rebuild_matrices(body);
}

static void spv3_rd_rot_from_axis_angle(
	real_vector3d const *axis_unit,
	real angle_rad,
	real_matrix3x3 *out)
{
	real c = (real)cos((double)angle_rad);
	real s = (real)sin((double)angle_rad);
	real t = 1.0f - c;
	real x = axis_unit->i, y = axis_unit->j, z = axis_unit->k;

	out->forward.i = t * x * x + c;
	out->forward.j = t * x * y + s * z;
	out->forward.k = t * x * z - s * y;

	out->left.i = t * x * y - s * z;
	out->left.j = t * y * y + c;
	out->left.k = t * y * z + s * x;

	out->up.i = t * x * z + s * y;
	out->up.j = t * y * z - s * x;
	out->up.k = t * z * z + c;
}

static real spv3_explosion_falloff(
	real_point3d const *target,
	real_point3d const *origin,
	real extra_radius,
	real falloff_radius,
	real cutoff_radius,
	real_vector3d *out_dir_unit,
	real *out_dist)
{
	real dx = target->x - origin->x;
	real dy = target->y - origin->y;
	real dz = target->z - origin->z;
	real dist = (real)sqrt((double)(dx * dx + dy * dy + dz * dz));
	real reach = cutoff_radius + MAX(extra_radius, 0.0f);
	real denom;
	real f;

	if (out_dist)
		*out_dist = dist;
	if (!spv3_rd_finite_float(dist) || !spv3_rd_finite_float(cutoff_radius) ||
		!spv3_rd_finite_float(falloff_radius) || !(cutoff_radius > 0.01f) || !(dist <= reach))
		return 0.0f;
	if (dist <= falloff_radius)
	{
		f = 1.0f;
	}
	else
	{
		denom = reach - falloff_radius;
		if (denom < 0.01f) denom = 0.01f;
		f = 1.0f - (dist - falloff_radius) / denom;
		f = PIN(f, 0.0f, 1.0f);
	}
	if (out_dir_unit)
	{
		if (dist > 0.0001f)
		{
			out_dir_unit->i = dx / dist;
			out_dir_unit->j = dy / dist;
			out_dir_unit->k = dz / dist + 0.25f;
		}
		else
		{
			out_dir_unit->i = 0.0f;
			out_dir_unit->j = 0.0f;
			out_dir_unit->k = 1.25f;
		}
		spv3_rd_vec_norm(out_dir_unit);
	}
	return f;
}

void spv3_plant_apply_blast(
	struct spv3_swaying_plant *plant,
	real_point3d const *origin,
	real falloff_radius,
	real cutoff_radius,
	real strength)
{
	real dx, dy, dz, dist, hdist, reach, falloff, push;

	if (!plant || !plant->active || !origin || !spv3_rd_finite_float(cutoff_radius) ||
		!spv3_rd_finite_float(strength) || !(cutoff_radius > 0.01f) ||
		!spv3_rd_finite_float(origin->x) || !spv3_rd_finite_float(origin->y) || !spv3_rd_finite_float(origin->z))
		return;
	dx = plant->bounds_center.x - origin->x;
	dy = plant->bounds_center.y - origin->y;
	dz = plant->bounds_center.z - origin->z;
	dist = (real)sqrt((double)(dx * dx + dy * dy + dz * dz));
	reach = cutoff_radius + plant->height * 0.5f;
	if (!spv3_rd_finite_float(dist) || !(dist <= reach))
		return;
	if (dist <= falloff_radius)
	{
		falloff = 1.0f;
	}
	else
	{
		real span = MAX(reach - falloff_radius, 0.01f);
		falloff = PIN(1.0f - (dist - falloff_radius) / span, 0.0f, 1.0f);
	}
	if (!(falloff > 0.0f))
		return;
	hdist = (real)sqrt((double)(dx * dx + dy * dy));
	if (!(hdist >= 0.0001f) || !spv3_rd_finite_float(hdist))
		return;
	{
		real h_eff = MAX(plant->height, 0.5f);
		real nx = dx / hdist;
		real ny = dy / hdist;
		real max_vel = plant->max_tilt_rad * MAX(plant->omega, 1.0f) * 2.4f;
		real vlen;

		/* Tilting away from explosion (+X leans +Y axis, +Y leans -X axis -> push tilt vector (nx, ny)). */
		push = (strength * 1.4f * falloff) / h_eff;
		plant->vel_x += nx * push;
		plant->vel_y += ny * push;
		vlen = (real)sqrt((double)(plant->vel_x * plant->vel_x + plant->vel_y * plant->vel_y));
		if (vlen > max_vel && vlen > 0.0001f)
		{
			real sc = max_vel / vlen;
			plant->vel_x *= sc;
			plant->vel_y *= sc;
		}
		plant->awake = TRUE;
	}
}

void spv3_plant_step_spring(
	struct spv3_swaying_plant *plant,
	real dt)
{
	real w, w2, zc, ax, ay, mag;
	real_matrix3x3 tilt_rot;
	short i;

	if (!plant || !plant->active || !plant->awake)
		return;
	if (!spv3_rd_finite_float(dt) || !(dt > 0.0001f))
		return;
	if (!spv3_rd_finite_float(plant->tilt_x) || !spv3_rd_finite_float(plant->tilt_y) ||
		!spv3_rd_finite_float(plant->vel_x) || !spv3_rd_finite_float(plant->vel_y) ||
		!spv3_rd_finite_float(plant->max_tilt_rad) || !(plant->max_tilt_rad > 0.0f))
	{
		plant->tilt_x = 0.0f;
		plant->tilt_y = 0.0f;
		plant->vel_x = 0.0f;
		plant->vel_y = 0.0f;
		for (i = 0; i < plant->node_count && i < SPV3_PROP_MAX_NODES; i++)
			plant->out_matrices[i] = plant->init_mats[i];
		plant->awake = FALSE;
		return;
	}
	if (dt > 0.05f)
		dt = 0.05f;

	w = MAX(plant->omega, 1.0f);
	w2 = w * w;
	zc = 2.0f * PIN(plant->damping_ratio, 0.05f, 1.0f) * w;
	ax = -w2 * plant->tilt_x - zc * plant->vel_x;
	ay = -w2 * plant->tilt_y - zc * plant->vel_y;
	plant->vel_x += ax * dt;
	plant->vel_y += ay * dt;
	plant->tilt_x += plant->vel_x * dt;
	plant->tilt_y += plant->vel_y * dt;

	mag = (real)sqrt((double)(plant->tilt_x * plant->tilt_x + plant->tilt_y * plant->tilt_y));
	if (mag > plant->max_tilt_rad && mag > 1.0e-5f)
	{
		real sc = plant->max_tilt_rad / mag;
		plant->tilt_x *= sc;
		plant->tilt_y *= sc;
		plant->vel_x *= 0.5f;
		plant->vel_y *= 0.5f;
		mag = plant->max_tilt_rad;
	}

	/* Tilt direction (tilt_x, tilt_y, 0) corresponds to rotation around (-tilt_y, tilt_x, 0) by angle mag. */
	if (mag > 1.0e-5f)
	{
		real_vector3d axis;
		axis.i = -plant->tilt_y / mag;
		axis.j = plant->tilt_x / mag;
		axis.k = 0.0f;
		spv3_rd_rot_from_axis_angle(&axis, mag, &tilt_rot);
	}
	else
	{
		tilt_rot.forward.i = 1.0f; tilt_rot.forward.j = 0.0f; tilt_rot.forward.k = 0.0f;
		tilt_rot.left.i    = 0.0f; tilt_rot.left.j    = 1.0f; tilt_rot.left.k    = 0.0f;
		tilt_rot.up.i      = 0.0f; tilt_rot.up.j      = 0.0f; tilt_rot.up.k      = 1.0f;
	}

	for (i = 0; i < plant->node_count && i < SPV3_PROP_MAX_NODES; i++)
	{
		real_matrix3x3 src_r, dst_r;
		real_vector3d rel, rotated;

		src_r.forward = plant->init_mats[i].forward;
		src_r.left = plant->init_mats[i].left;
		src_r.up = plant->init_mats[i].up;
		dst_r = spv3_rd_mul_rot3(&tilt_rot, &src_r);
		rel.i = plant->init_mats[i].position.x - plant->pivot.x;
		rel.j = plant->init_mats[i].position.y - plant->pivot.y;
		rel.k = plant->init_mats[i].position.z - plant->pivot.z;
		rotated = spv3_rd_rot3_vec(&tilt_rot, &rel);

		plant->out_matrices[i].scale = plant->init_mats[i].scale;
		plant->out_matrices[i].forward = dst_r.forward;
		plant->out_matrices[i].left = dst_r.left;
		plant->out_matrices[i].up = dst_r.up;
		plant->out_matrices[i].position.x = plant->pivot.x + rotated.i;
		plant->out_matrices[i].position.y = plant->pivot.y + rotated.j;
		plant->out_matrices[i].position.z = plant->pivot.z + rotated.k;
	}

	{
		real vmag = (real)sqrt((double)(plant->vel_x * plant->vel_x + plant->vel_y * plant->vel_y));
		if (mag < 0.002f && vmag < 0.005f)
		{
			plant->tilt_x = 0.0f;
			plant->tilt_y = 0.0f;
			plant->vel_x = 0.0f;
			plant->vel_y = 0.0f;
			for (i = 0; i < plant->node_count && i < SPV3_PROP_MAX_NODES; i++)
				plant->out_matrices[i] = plant->init_mats[i];
			plant->awake = FALSE;
		}
	}
}

real spv3_prop_support_distance(
	struct spv3_loose_prop const *prop,
	real_vector3d const *normal)
{
	real hx;
	real hy;
	real hz;

	if (!prop || !normal)
		return 0.0f;
	hx = prop->half_extents.i > 0.001f ? prop->half_extents.i : prop->radius;
	hy = prop->half_extents.j > 0.001f ? prop->half_extents.j : prop->radius;
	hz = prop->half_extents.k > 0.001f ? prop->half_extents.k : prop->radius;
	return (real)fabs((double)spv3_rd_dot(&prop->rot.forward, normal)) * hx +
		(real)fabs((double)spv3_rd_dot(&prop->rot.left, normal)) * hy +
		(real)fabs((double)spv3_rd_dot(&prop->rot.up, normal)) * hz;
}

void spv3_prop_world_aabb(
	struct spv3_loose_prop const *prop,
	real_point3d *out_com,
	real_vector3d *out_extents)
{
	real_vector3d lc_vec;
	real_vector3d com_off;

	if (!prop)
		return;
	lc_vec.i = prop->local_center.x;
	lc_vec.j = prop->local_center.y;
	lc_vec.k = prop->local_center.z;
	com_off = spv3_rd_rot3_vec(&prop->rot, &lc_vec);
	if (out_com)
	{
		out_com->x = prop->pos.x + com_off.i;
		out_com->y = prop->pos.y + com_off.j;
		out_com->z = prop->pos.z + com_off.k;
	}
	if (out_extents)
	{
		real hx = prop->half_extents.i > 0.001f ? prop->half_extents.i : prop->radius;
		real hy = prop->half_extents.j > 0.001f ? prop->half_extents.j : prop->radius;
		real hz = prop->half_extents.k > 0.001f ? prop->half_extents.k : prop->radius;

		out_extents->i = (real)fabs((double)prop->rot.forward.i) * hx +
			(real)fabs((double)prop->rot.left.i) * hy +
			(real)fabs((double)prop->rot.up.i) * hz;
		out_extents->j = (real)fabs((double)prop->rot.forward.j) * hx +
			(real)fabs((double)prop->rot.left.j) * hy +
			(real)fabs((double)prop->rot.up.j) * hz;
		out_extents->k = (real)fabs((double)prop->rot.forward.k) * hx +
			(real)fabs((double)prop->rot.left.k) * hy +
			(real)fabs((double)prop->rot.up.k) * hz;
	}
}

boolean spv3_prop_is_stacked_above(
	real_point3d const *cand_com,
	real_vector3d const *cand_extents,
	real_point3d const *moved_prev_com,
	real_vector3d const *moved_prev_extents)
{
	real cand_bottom;
	real prev_top;

	if (!cand_com || !cand_extents || !moved_prev_com || !moved_prev_extents)
		return FALSE;
	if (cand_com->x + cand_extents->i < moved_prev_com->x - moved_prev_extents->i ||
		cand_com->x - cand_extents->i > moved_prev_com->x + moved_prev_extents->i ||
		cand_com->y + cand_extents->j < moved_prev_com->y - moved_prev_extents->j ||
		cand_com->y - cand_extents->j > moved_prev_com->y + moved_prev_extents->j)
	{
		return FALSE;
	}
	cand_bottom = cand_com->z - cand_extents->k;
	prev_top = moved_prev_com->z + moved_prev_extents->k;
	return cand_bottom >= prev_top - 0.12f && cand_bottom <= prev_top + 0.25f;
}

static void spv3_prop_rebuild_matrices(
	struct spv3_loose_prop *prop)
{
	real_point3d com;
	short i;

	if (!prop || prop->node_count <= 0)
		return;
	spv3_prop_world_aabb(prop, &com, NULL);
	prop->bounds_center = com;
	if (!prop->is_item)
		return;
	prop->out_matrices[0].scale = (prop->node_scale[0] > 0.01f) ? prop->node_scale[0] : 1.0f;
	prop->out_matrices[0].forward = prop->rot.forward;
	prop->out_matrices[0].left = prop->rot.left;
	prop->out_matrices[0].up = prop->rot.up;
	prop->out_matrices[0].position = prop->pos;
	for (i = 1; i < prop->node_count && i < SPV3_PROP_MAX_NODES; i++)
		spv3_rd_mul4x3(&prop->out_matrices[0], &prop->rest_local[i], &prop->out_matrices[i]);
}

void spv3_prop_apply_blast(
	struct spv3_loose_prop *prop,
	real_point3d const *origin,
	real falloff_radius,
	real cutoff_radius,
	real strength)
{
	real_point3d com;
	real_vector3d dir;
	real falloff, mass, mass_factor, dv;

	if (!prop || !prop->active || !origin)
		return;
	spv3_prop_world_aabb(prop, &com, NULL);
	falloff = spv3_explosion_falloff(&com, origin, prop->radius, falloff_radius, cutoff_radius, &dir, NULL);
	if (falloff <= 0.0f)
		return;
	mass = MAX(prop->mass_kg, 2.0f);
	mass_factor = (mass > 150.0f) ? (150.0f / mass) : (1.0f / (real)sqrt((double)MAX(mass / 25.0f, 0.35f)));
	dv = PIN(strength * falloff * mass_factor, 0.15f, 14.0f);
	prop->vel.i += dir.i * dv;
	prop->vel.j += dir.j * dv;
	prop->vel.k += dir.k * dv;
	prop->ang_vel.i += dir.j * dv * 0.85f;
	prop->ang_vel.j -= dir.i * dv * 0.85f;
	prop->ang_vel.k += (dir.i - dir.j) * dv * 0.45f;
	if (prop->vel.k > 0.05f)
		prop->grounded = FALSE;
	prop->awake = TRUE;
	prop->sleep_timer = 0.0f;
	prop->moving_sec = 0.0f;
}

void spv3_prop_solve_step_ex(
	struct spv3_loose_prop *prop,
	real dt,
	real gravity_wu_per_sec2,
	spv3_ragdoll_collide_fn collide_fn,
	void *collide_ctx,
	spv3_ragdoll_collide_fn ground_fn)
{
	real_vector3d delta;
	real_vector3d lc_vec;
	real_vector3d com_off;
	real_point3d com;
	real_point3d hit_pt;
	real_vector3d hit_n;
	real dlen, spd, ang_spd;
	boolean grounded = FALSE;
	spv3_ragdoll_collide_fn floor_fn = ground_fn ? ground_fn : collide_fn;

	if (!prop || !prop->active || !prop->awake || prop->node_count <= 0 || prop->node_count > SPV3_PROP_MAX_NODES)
		return;
	if (!(dt > 0.0001f))
		return;
	if (dt > 0.05f)
		dt = 0.05f;

	prop->vel.i *= 0.992f;
	prop->vel.j *= 0.992f;
	prop->vel.k = prop->vel.k * 0.992f - gravity_wu_per_sec2 * dt;
	prop->ang_vel.i *= 0.96f;
	prop->ang_vel.j *= 0.96f;
	prop->ang_vel.k *= 0.96f;

	lc_vec.i = prop->local_center.x;
	lc_vec.j = prop->local_center.y;
	lc_vec.k = prop->local_center.z;
	com_off = spv3_rd_rot3_vec(&prop->rot, &lc_vec);
	com.x = prop->pos.x + com_off.i;
	com.y = prop->pos.y + com_off.j;
	com.z = prop->pos.z + com_off.k;

	delta.i = prop->vel.i * dt;
	delta.j = prop->vel.j * dt;
	delta.k = prop->vel.k * dt;
	dlen = spv3_rd_vec_len(&delta);

	if (collide_fn && dlen > 1.0e-5f)
	{
		real_vector3d travel_dir = delta;
		real_vector3d swept = delta;
		real move_support;
		real extend;

		spv3_rd_vec_norm(&travel_dir);
		move_support = spv3_prop_support_distance(prop, &travel_dir);
		extend = (dlen + move_support) / dlen;
		swept.i *= extend; swept.j *= extend; swept.k *= extend;
		if (collide_ctx)
			*(real *)collide_ctx = dlen / dt;
		if (collide_fn(collide_ctx, prop->object_index, &com, &swept, &hit_pt, &hit_n))
		{
			real hit_support = spv3_prop_support_distance(prop, &hit_n);
			real vn = spv3_rd_dot(&prop->vel, &hit_n);

			com.x = hit_pt.x + hit_n.i * hit_support;
			com.y = hit_pt.y + hit_n.j * hit_support;
			com.z = hit_pt.z + hit_n.k * hit_support;
			if (vn < 0.0f)
			{
				real bounce = (vn < -0.65f) ? 1.22f : 1.0f;
				prop->vel.i -= vn * bounce * hit_n.i;
				prop->vel.j -= vn * bounce * hit_n.j;
				prop->vel.k -= vn * bounce * hit_n.k;
			}
			prop->vel.i *= 0.84f;
			prop->vel.j *= 0.84f;
			prop->vel.k *= 0.84f;
			prop->ang_vel.i *= 0.72f;
			prop->ang_vel.j *= 0.72f;
			prop->ang_vel.k *= 0.72f;
		}
		else
		{
			com.x += delta.i;
			com.y += delta.j;
			com.z += delta.k;
		}
	}
	else
	{
		com.x += delta.i;
		com.y += delta.j;
		com.z += delta.k;
	}

	ang_spd = spv3_rd_vec_len(&prop->ang_vel);
	if (ang_spd > 0.005f)
	{
		real_vector3d axis;
		real_matrix3x3 dr;
		axis.i = prop->ang_vel.i / ang_spd;
		axis.j = prop->ang_vel.j / ang_spd;
		axis.k = prop->ang_vel.k / ang_spd;
		spv3_rd_rot_from_axis_angle(&axis, PIN(ang_spd * dt, 0.0f, 0.5f), &dr);
		prop->rot = spv3_rd_mul_rot3(&dr, &prop->rot);
		spv3_rd_orthonormalize(&prop->rot);
	}

	/* Only static floor probes (never swept dynamic impacts) may latch grounded. */
	if (floor_fn)
	{
		real_vector3d world_up = { 0.0f, 0.0f, 1.0f };
		real down_support = spv3_prop_support_distance(prop, &world_up);
		real_point3d above = com;
		real_vector3d down;

		down.i = 0.0f; down.j = 0.0f;
		down.k = -(0.05f + down_support * 1.6f + 0.08f);
		above.z += 0.05f;
		if (floor_fn(NULL, prop->object_index, &above, &down, &hit_pt, &hit_n) &&
			hit_n.k > 0.55f)
		{
			real inv_nk = MIN(1.0f / hit_n.k, 1.45f);
			real min_com_z = hit_pt.z + spv3_prop_support_distance(prop, &hit_n) * inv_nk;
			if (com.z < min_com_z)
			{
				com.z = min_com_z;
				if (prop->vel.k < 0.0f)
					prop->vel.k = 0.0f;
				prop->vel.i *= 0.82f;
				prop->vel.j *= 0.82f;
				prop->ang_vel.i *= 0.80f;
				prop->ang_vel.j *= 0.80f;
				prop->ang_vel.k *= 0.80f;
				grounded = TRUE;
			}
			else if (com.z <= min_com_z + 0.025f && prop->vel.k <= 0.05f)
			{
				grounded = TRUE;
			}
		}
	}

	com_off = spv3_rd_rot3_vec(&prop->rot, &lc_vec);
	prop->pos.x = com.x - com_off.i;
	prop->pos.y = com.y - com_off.j;
	prop->pos.z = com.z - com_off.k;
	prop->grounded = grounded;

	/* Out-of-level safety guard: restore to initial placement if prop falls below map bounds or becomes NaN. */
	if (prop->pos.z < prop->init_pos.z - 25.0f ||
		!spv3_rd_finite_float(prop->pos.x) || !spv3_rd_finite_float(prop->pos.y) || !spv3_rd_finite_float(prop->pos.z) ||
		!spv3_rd_finite_float(prop->vel.i) || !spv3_rd_finite_float(prop->vel.j) || !spv3_rd_finite_float(prop->vel.k) ||
		!spv3_rd_finite_float(prop->ang_vel.i) || !spv3_rd_finite_float(prop->ang_vel.j) || !spv3_rd_finite_float(prop->ang_vel.k))
	{
		prop->pos = prop->init_pos;
		prop->rot = prop->init_rot;
		prop->vel.i = prop->vel.j = prop->vel.k = 0.0f;
		prop->ang_vel.i = prop->ang_vel.j = prop->ang_vel.k = 0.0f;
		prop->moving_sec = 0.0f;
		prop->sleep_timer = 0.0f;
		prop->grounded = TRUE;
		prop->awake = FALSE;
		spv3_prop_rebuild_matrices(prop);
		return;
	}

	spv3_prop_rebuild_matrices(prop);

	/* never put an airborne prop to sleep */
	if (!prop->grounded)
	{
		prop->sleep_timer = 0.0f;
		return;
	}

	prop->moving_sec += dt;
	spd = spv3_rd_vec_len(&prop->vel);
	if (prop->moving_sec >= SPV3_RAGDOLL_MAX_MOVING_SECONDS)
	{
		prop->vel.i = prop->vel.j = prop->vel.k = 0.0f;
		prop->ang_vel.i = prop->ang_vel.j = prop->ang_vel.k = 0.0f;
		prop->awake = FALSE;
	}
	else if (spd < 0.08f && ang_spd < 0.15f)
	{
		prop->sleep_timer += dt;
		if (prop->sleep_timer >= 0.45f)
		{
			prop->vel.i = prop->vel.j = prop->vel.k = 0.0f;
			prop->ang_vel.i = prop->ang_vel.j = prop->ang_vel.k = 0.0f;
			prop->awake = FALSE;
		}
	}
	else
	{
		prop->sleep_timer = 0.0f;
	}
}

void spv3_prop_solve_step(
	struct spv3_loose_prop *prop,
	real dt,
	real gravity_wu_per_sec2,
	spv3_ragdoll_collide_fn collide_fn,
	void *collide_ctx)
{
	spv3_prop_solve_step_ex(prop, dt, gravity_wu_per_sec2, collide_fn, collide_ctx, collide_fn);
}

static boolean spv3_prop_check_static_ground(
	struct spv3_loose_prop const *prop,
	spv3_ragdoll_collide_fn ground_fn)
{
	real_vector3d world_up = { 0.0f, 0.0f, 1.0f };
	real_vector3d lc_vec;
	real_vector3d com_off;
	real_point3d com;
	real_point3d above;
	real_vector3d down;
	real_point3d hit_pt;
	real_vector3d hit_n;
	real down_support;
	real inv_nk;
	real min_com_z;

	if (!prop || !ground_fn)
		return TRUE;
	lc_vec.i = prop->local_center.x;
	lc_vec.j = prop->local_center.y;
	lc_vec.k = prop->local_center.z;
	com_off = spv3_rd_rot3_vec(&prop->rot, &lc_vec);
	com.x = prop->pos.x + com_off.i;
	com.y = prop->pos.y + com_off.j;
	com.z = prop->pos.z + com_off.k;
	down_support = spv3_prop_support_distance(prop, &world_up);
	above = com;
	above.z += 0.05f;
	down.i = 0.0f;
	down.j = 0.0f;
	down.k = -(0.05f + down_support * 1.6f + 0.08f);
	if (!ground_fn(NULL, prop->object_index, &above, &down, &hit_pt, &hit_n))
		return FALSE;
	if (hit_n.k <= 0.55f)
		return FALSE;
	inv_nk = MIN(1.0f / hit_n.k, 1.45f);
	min_com_z = hit_pt.z + spv3_prop_support_distance(prop, &hit_n) * inv_nk;
	return com.z <= min_com_z + 0.03f;
}

/* ---------- engine integration */

static void spv3_ragdoll_sync_config(
	boolean *out_enabled)
{
	static boolean initialized = FALSE;
	static unsigned long last_changes = 0;
	static boolean cached_enabled = TRUE;
	unsigned long cur_changes = config_changes();

	if (!initialized || last_changes != cur_changes)
	{
		cached_enabled = config_boolean("spv3.ragdolls") != 0;
		spv3_world_physics_enabled = config_boolean("spv3.world_physics") != 0;
		spv3_ragdoll_death_anim_enabled = config_boolean("spv3.ragdoll_death_anim") != 0;
		spv3_ragdoll_cached_weights[SPV3_RAGDOLL_FACTION_FLOOD]   = PIN((int)config_integer("spv3.bw_flood"),   10, 200);
		spv3_ragdoll_cached_weights[SPV3_RAGDOLL_FACTION_MARINES] = PIN((int)config_integer("spv3.bw_marines"), 10, 200);
		spv3_ragdoll_cached_weights[SPV3_RAGDOLL_FACTION_CREWMEN] = PIN((int)config_integer("spv3.bw_crewmen"), 10, 200);
		spv3_ragdoll_cached_weights[SPV3_RAGDOLL_FACTION_ELITES]  = PIN((int)config_integer("spv3.bw_elites"),  10, 200);
		spv3_ragdoll_cached_weights[SPV3_RAGDOLL_FACTION_BRUTES]  = PIN((int)config_integer("spv3.bw_brutes"),  10, 200);
		spv3_ragdoll_cached_weights[SPV3_RAGDOLL_FACTION_JACKALS] = PIN((int)config_integer("spv3.bw_jackals"), 10, 200);
		spv3_ragdoll_cached_weights[SPV3_RAGDOLL_FACTION_GRUNTS]  = PIN((int)config_integer("spv3.bw_grunts"),  10, 200);
		spv3_ragdoll_cached_weights[SPV3_RAGDOLL_FACTION_HUNTERS] = PIN((int)config_integer("spv3.bw_hunters"), 10, 200);
		spv3_ragdoll_cached_weights[SPV3_RAGDOLL_FACTION_OTHER]   = PIN((int)config_integer("spv3.bw_other"),   10, 200);
		last_changes = cur_changes;
		initialized = TRUE;
	}
	if (out_enabled)
		*out_enabled = cached_enabled;
}

static boolean spv3_physics_mode_active(void)
{
	if (!cache_subengine_is_spv3())
		return FALSE;
	if (!launchpad_is_spv3_theme_active())
		return FALSE;
	if (main_menu_is_active())
		return FALSE;
	return TRUE;
}

boolean spv3_ragdolls_active(void)
{
	boolean enabled = FALSE;

	if (!spv3_physics_mode_active())
		return FALSE;
	spv3_ragdoll_sync_config(&enabled);
	return enabled;
}

void spv3_ragdoll_reset(void)
{
	short i;

	memset(spv3_ragdoll_pool, 0, sizeof(spv3_ragdoll_pool));
	memset(spv3_loose_prop_pool, 0, sizeof(spv3_loose_prop_pool));
	memset(spv3_plant_pool, 0, sizeof(spv3_plant_pool));
	memset(spv3_ragdoll_impulses, 0, sizeof(spv3_ragdoll_impulses));
	for (i = 0; i < SPV3_RAGDOLL_MAX_ACTIVE; i++)
		spv3_ragdoll_evicted[i] = NONE;
	spv3_ragdoll_evicted_cursor = 0;
	spv3_ragdoll_impulse_cursor = 0;
	spv3_ragdoll_rendering = FALSE;
	spv3_ragdoll_last_game_time = -1.0f;
	spv3_ragdoll_accum_sec = 0.0f;
	spv3_ragdoll_last_bsp = NONE;
	spv3_prop_watchdog_cursor = 0;
}

static boolean spv3_ragdoll_was_evicted(long object_index)
{
	short i;

	if (object_index == NONE)
		return FALSE;
	for (i = 0; i < SPV3_RAGDOLL_MAX_ACTIVE; i++)
	{
		if (spv3_ragdoll_evicted[i] == object_index)
			return TRUE;
	}
	return FALSE;
}

static void spv3_ragdoll_mark_evicted(long object_index)
{
	if (object_index == NONE)
		return;
	spv3_ragdoll_evicted[spv3_ragdoll_evicted_cursor] = object_index;
	spv3_ragdoll_evicted_cursor = (short)((spv3_ragdoll_evicted_cursor + 1) % SPV3_RAGDOLL_MAX_ACTIVE);
}

static struct spv3_ragdoll_body *spv3_ragdoll_find_slot(long object_index)
{
	short i;

	if (object_index == NONE)
		return NULL;
	for (i = 0; i < SPV3_RAGDOLL_MAX_ACTIVE; i++)
	{
		if (spv3_ragdoll_pool[i].active && spv3_ragdoll_pool[i].object_index == object_index)
			return &spv3_ragdoll_pool[i];
	}
	return NULL;
}

static struct spv3_loose_prop *spv3_loose_prop_find_slot(long object_index)
{
	short i;

	if (object_index == NONE)
		return NULL;
	for (i = 0; i < SPV3_LOOSE_PROP_MAX; i++)
	{
		if (spv3_loose_prop_pool[i].active && spv3_loose_prop_pool[i].object_index == object_index)
			return &spv3_loose_prop_pool[i];
	}
	return NULL;
}

static struct spv3_swaying_plant *spv3_plant_find_slot(long object_index)
{
	short i;

	if (object_index == NONE)
		return NULL;
	for (i = 0; i < SPV3_PLANT_MAX; i++)
	{
		if (spv3_plant_pool[i].active && spv3_plant_pool[i].object_index == object_index)
			return &spv3_plant_pool[i];
	}
	return NULL;
}

void spv3_ragdoll_object_deleted(long object_index)
{
	struct spv3_ragdoll_body *b = spv3_ragdoll_find_slot(object_index);
	struct spv3_loose_prop *p = spv3_loose_prop_find_slot(object_index);
	struct spv3_swaying_plant *pl = spv3_plant_find_slot(object_index);
	if (b) b->active = FALSE;
	if (p) p->active = FALSE;
	if (pl) pl->active = FALSE;
}

static void spv3_ragdoll_enforce_moving_cap(void)
{
	short i;
	short moving_count = 0;
	short oldest_idx = NONE;
	real max_moving = -1.0f;

	for (i = 0; i < SPV3_RAGDOLL_MAX_ACTIVE; i++)
	{
		if (spv3_ragdoll_pool[i].active && !spv3_ragdoll_pool[i].sleeping)
		{
			moving_count++;
			if (spv3_ragdoll_pool[i].moving_sec > max_moving)
			{
				max_moving = spv3_ragdoll_pool[i].moving_sec;
				oldest_idx = i;
			}
		}
	}
	if (moving_count >= SPV3_RAGDOLL_MAX_MOVING && oldest_idx != NONE)
		spv3_ragdoll_pool[oldest_idx].sleeping = TRUE;
}

static void spv3_ragdoll_apply_impulse(
	struct spv3_ragdoll_body *body,
	real_vector3d const *vel_wu_per_sec,
	short hit_node,
	boolean explosive)
{
	short faction;
	real mult;
	real step_dt = SPV3_RAGDOLL_FIXED_DT;
	short i;

	if (!body || !vel_wu_per_sec)
		return;
	faction = (body->faction >= 0 && body->faction < SPV3_RAGDOLL_FACTION_COUNT) ?
		body->faction : SPV3_RAGDOLL_FACTION_OTHER;
	mult = spv3_ragdoll_impulse_multiplier(spv3_ragdoll_cached_weights[faction]);
	if (body->sleeping)
		spv3_ragdoll_enforce_moving_cap();
	body->sleeping = FALSE;
	body->sleep_timer = 0.0f;
	body->moving_sec = 0.0f;
	if (explosive)
		body->last_blast_tick = game_time_get();
	for (i = 0; i < body->node_count && i < SPV3_RAGDOLL_MAX_NODES; i++)
	{
		real w = 0.55f;
		real max_vz = explosive ? 6.0f : 2.8f;
		real max_spd = explosive ? 12.5f : 6.5f;
		real nvx, nvy, nvz, nspd;

		if (!body->is_sim[i])
			continue;
		if (explosive)
			w = 1.0f + 0.15f * ((i & 1) ? 1.0f : -1.0f);
		else if (hit_node >= 0 && hit_node == i)
			w = 1.35f;
		else if (hit_node >= 0 && body->parent[i] == hit_node)
			w = 0.85f;

		body->prev_pos[i].x -= vel_wu_per_sec->i * mult * w * step_dt;
		body->prev_pos[i].y -= vel_wu_per_sec->j * mult * w * step_dt;
		body->prev_pos[i].z -= vel_wu_per_sec->k * mult * w * step_dt;

		nvx = (body->pos[i].x - body->prev_pos[i].x) / step_dt;
		nvy = (body->pos[i].y - body->prev_pos[i].y) / step_dt;
		nvz = (body->pos[i].z - body->prev_pos[i].z) / step_dt;
		if (nvz > max_vz)
			nvz = max_vz;
		nspd = (real)sqrt((double)(nvx * nvx + nvy * nvy + nvz * nvz));
		if (nspd > max_spd && nspd > 1.0e-5f)
		{
			real s = max_spd / nspd;
			nvx *= s; nvy *= s; nvz *= s;
		}
		body->prev_pos[i].x = body->pos[i].x - nvx * step_dt;
		body->prev_pos[i].y = body->pos[i].y - nvy * step_dt;
		body->prev_pos[i].z = body->pos[i].z - nvz * step_dt;
	}
}

void spv3_ragdoll_note_damage(
	long object_index,
	real_vector3d const *direction,
	real acceleration_scale,
	short node_index,
	boolean explosive)
{
	real_vector3d vel;
	real mag;
	struct spv3_ragdoll_body *active_body;
	struct spv3_ragdoll_impulse_entry *slot;

	if (!spv3_ragdolls_active() || object_index == NONE || !direction ||
		!spv3_rd_finite_float(acceleration_scale) ||
		!spv3_rd_finite_float(direction->i) || !spv3_rd_finite_float(direction->j) || !spv3_rd_finite_float(direction->k))
		return;

	mag = acceleration_scale * 14.0f;
	if (explosive && mag < 3.2f)
		mag = 3.2f;
	mag = PIN(mag, 0.20f, explosive ? 7.5f : 4.2f);
	vel.i = direction->i * mag;
	vel.j = direction->j * mag;
	vel.k = direction->k * mag + (explosive ? 1.1f : 0.15f);

	active_body = spv3_ragdoll_find_slot(object_index);
	if (active_body)
	{
		spv3_ragdoll_apply_impulse(active_body, &vel, node_index, explosive);
		return;
	}

	slot = &spv3_ragdoll_impulses[spv3_ragdoll_impulse_cursor];
	spv3_ragdoll_impulse_cursor = (short)((spv3_ragdoll_impulse_cursor + 1) % SPV3_RAGDOLL_IMPULSE_RING);
	slot->object_index = object_index;
	slot->node_index = node_index;
	slot->tick = game_time_get();
	slot->explosive = explosive;
	slot->velocity_delta = vel;
}

static void spv3_ragdoll_add_brace(
	struct spv3_ragdoll_body *body,
	short a,
	short b,
	real stiffness)
{
	real dx, dy, dz;
	struct spv3_ragdoll_brace *br;

	if (a < 0 || b < 0 || a == b || a >= body->node_count || b >= body->node_count)
		return;
	if (!body->is_sim[a] || !body->is_sim[b])
		return;
	if (body->brace_count >= SPV3_RAGDOLL_MAX_BRACES)
		return;
	dx = body->pos[b].x - body->pos[a].x;
	dy = body->pos[b].y - body->pos[a].y;
	dz = body->pos[b].z - body->pos[a].z;
	br = &body->braces[body->brace_count++];
	br->a = a;
	br->b = b;
	br->rest_dist = (real)sqrt((double)(dx * dx + dy * dy + dz * dz));
	if (br->rest_dist < 0.01f)
	{
		body->brace_count--;
		return;
	}
	br->stiffness = stiffness;
}

static void spv3_ragdoll_spawn_from_unit(long unit_index)
{
	struct object_datum *obj;
	struct object_definition *odef;
	struct model const *model;
	struct model_node const *nodes;
	struct object_header_block_reference mats_ref;
	real_matrix4x3 const *live_mats;
	char const *tag_name;
	struct spv3_ragdoll_rig_desc const *rig_desc = NULL;
	real brace_mul = 1.0f;
	struct spv3_ragdoll_body *body = NULL;
	short slot_idx = NONE;
	real oldest_age = -1.0f;
	short i;
	long cur_tick = game_time_get();
	real init_vx, init_vy, init_vz;
	real step_dt = SPV3_RAGDOLL_FIXED_DT;
	short node_sh_l = NONE, node_sh_r = NONE;

	struct unit_datum const *unit;

	if (!spv3_ragdolls_active() || unit_index == NONE)
		return;
	if (spv3_ragdoll_find_slot(unit_index))
		return;
	obj = object_try_and_get_and_verify_type(unit_index, _object_mask_biped);
	unit = (struct unit_datum const *)obj;
	if (!obj || obj->object.parent_object_index != NONE)
		return;
	if (TEST_FLAG(obj->object.flags, _object_invisible_bit) ||
		TEST_FLAG(obj->object.flags, _object_outside_of_map_bit) ||
		TEST_FLAG(unit->unit.flags, _unit_placed_here_dead_bit) ||
		obj->object.animation.state.index == NONE)
		return;

	tag_name = tag_get_name(obj->definition_index);
	if (spv3_ragdoll_tag_is_excluded(tag_name))
		return;

	odef = object_definition_get(obj->definition_index);
	if (!odef || odef->object.model.index == NONE)
		return;
	model = model_definition_get(odef->object.model.index);
	if (!model || model->nodes.count < 6 || model->nodes.count > SPV3_RAGDOLL_MAX_NODES)
		return;
	mats_ref = obj->object.node_matrices;
	if (mats_ref.offset <= 0 || mats_ref.size < (short)(model->nodes.count * (long)sizeof(real_matrix4x3)))
		return;
	nodes = (struct model_node const *)model->nodes.address;
	live_mats = (real_matrix4x3 const *)object_header_block_get(unit_index, &mats_ref);
	if (!nodes || !live_mats)
		return;

	for (i = 0; i < SPV3_RAGDOLL_MAX_ACTIVE; i++)
	{
		if (!spv3_ragdoll_pool[i].active)
		{
			slot_idx = i;
			break;
		}
		if (spv3_ragdoll_pool[i].age_sec > oldest_age)
		{
			oldest_age = spv3_ragdoll_pool[i].age_sec;
			slot_idx = i;
		}
	}
	if (slot_idx == NONE)
		return;

	if (spv3_ragdoll_pool[slot_idx].active)
		spv3_ragdoll_mark_evicted(spv3_ragdoll_pool[slot_idx].object_index);
	spv3_ragdoll_enforce_moving_cap();
	body = &spv3_ragdoll_pool[slot_idx];
	memset(body, 0, sizeof(*body));
	body->active = TRUE;
	body->object_index = unit_index;
	body->definition_index = obj->definition_index;
	body->model_index = odef->object.model.index;
	body->node_count = (short)model->nodes.count;
	body->faction = spv3_ragdoll_classify_faction(tag_name);
	body->rig_index = spv3_ragdoll_find_rig(tag_name);
	if (body->rig_index >= 0)
	{
		rig_desc = &spv3_ragdoll_rigs[body->rig_index];
		brace_mul = rig_desc->brace_stiffness;
	}
	body->looseness = SPV3_RAGDOLL_DEFAULT_LOOSENESS;
	body->weight_scale = spv3_ragdoll_weight_scale(spv3_ragdoll_cached_weights[body->faction]);
	body->node_pelvis = 0;
	body->node_spine_top = NONE;
	body->node_hip_l = NONE;
	body->node_hip_r = NONE;

	init_vx = obj->object.translational_velocity.i * 30.0f;
	init_vy = obj->object.translational_velocity.j * 30.0f;
	init_vz = obj->object.translational_velocity.k * 30.0f;
	{
		real init_spd = (real)sqrt((double)(init_vx * init_vx + init_vy * init_vy + init_vz * init_vz));
		if (init_spd > 8.0f && init_spd > 1.0e-5f)
		{
			real s = 8.0f / init_spd;
			init_vx *= s; init_vy *= s; init_vz *= s;
		}
		if (init_vz > 4.0f)
			init_vz = 4.0f;
	}

	for (i = 0; i < body->node_count; i++)
	{
		struct model_node const *mn = &nodes[i];
		short p = mn->parent_node_index;

		if (i == 0)
			p = -1;
		else if (p < 0 || p >= i)
			p = 0;
		body->parent[i] = p;
		body->primary_child[i] = -1;
		body->is_sim[i] = spv3_ragdoll_node_is_simulated(i, mn->name) ? 1 : 0;
	}
	/* Promote intermediate non-simulated ancestors (e.g. flood_wolf body, flood_captain center, mantis midleg)
	   so simulated child bones never detach from the torso during distance solves. */
	for (i = body->node_count - 1; i >= 1; i--)
	{
		short p = body->parent[i];
		if (body->is_sim[i] && p >= 0 && p < body->node_count)
			body->is_sim[p] = 1;
	}

	for (i = 0; i < body->node_count; i++)
	{
		struct model_node const *mn = &nodes[i];
		real_matrix4x3 inv_parent;
		short p = body->parent[i];
		real mass = 1.2f;

		body->out_matrices[i] = live_mats[i];
		if (!spv3_rd_finite_matrix4x3(&body->out_matrices[i]))
		{
			body->active = FALSE;
			return;
		}
		body->node_scale[i] = (live_mats[i].scale > 0.01f && live_mats[i].scale < 100.0f) ? live_mats[i].scale : 1.0f;

		body->pos[i] = live_mats[i].position;
		body->prev_pos[i].x = body->pos[i].x - init_vx * step_dt;
		body->prev_pos[i].y = body->pos[i].y - init_vy * step_dt;
		body->prev_pos[i].z = body->pos[i].z - init_vz * step_dt;

		if (p >= 0)
		{
			real dx = body->pos[i].x - body->pos[p].x;
			real dy = body->pos[i].y - body->pos[p].y;
			real dz = body->pos[i].z - body->pos[p].z;
			real_vector3d wdir;

			body->rest_len[i] = (real)sqrt((double)(dx * dx + dy * dy + dz * dz));
			if (body->rest_len[i] < 0.005f)
				body->rest_len[i] = 0.005f;
			wdir.i = dx / body->rest_len[i];
			wdir.j = dy / body->rest_len[i];
			wdir.k = dz / body->rest_len[i];
			body->rest_dir_in_parent[i] = spv3_rd_rot4_transpose_vec(&live_mats[p], &wdir);
			spv3_rd_vec_norm(&body->rest_dir_in_parent[i]);

			spv3_rd_invert_rigid4x3(&live_mats[p], &inv_parent);
			spv3_rd_mul4x3(&inv_parent, &live_mats[i], &body->rest_local[i]);
		}
		else
		{
			body->rest_local[i].scale = 1.0f;
		}

		/* Per-node anatomical role, rig capsule radius, mass, and landmarks. */
		body->joint_kind[i] = 1;
		body->radius[i] = rig_desc ? rig_desc->limb_r : 0.06f;
		if (i == 0 || spv3_ragdoll_contains_ci(mn->name, "pelvis") ||
			spv3_ragdoll_contains_ci(mn->name, "spine"))
		{
			mass = 2.8f;
			body->radius[i] = rig_desc ? rig_desc->torso_r : 0.11f;
			body->joint_kind[i] = 0;
			if (i != 0 && body->is_sim[i])
				body->node_spine_top = i;
		}
		else if (spv3_ragdoll_contains_ci(mn->name, "head"))
		{
			mass = 1.4f;
			body->radius[i] = rig_desc ? rig_desc->head_r : 0.09f;
			body->joint_kind[i] = 2;
		}
		else if (spv3_ragdoll_contains_ci(mn->name, "calf") ||
			spv3_ragdoll_contains_ci(mn->name, "knee") ||
			spv3_ragdoll_contains_ci(mn->name, "forearm") ||
			spv3_ragdoll_contains_ci(mn->name, "horselink"))
		{
			mass = 1.0f;
			body->radius[i] = rig_desc ? rig_desc->limb_r : 0.055f;
			body->joint_kind[i] = 2;
		}
		else if (spv3_ragdoll_contains_ci(mn->name, "hand") ||
			spv3_ragdoll_contains_ci(mn->name, "foot"))
		{
			mass = 0.65f;
			body->radius[i] = rig_desc ? rig_desc->ext_r : 0.05f;
			body->joint_kind[i] = 3;
		}
		else if (spv3_ragdoll_contains_ci(mn->name, "thigh") ||
			spv3_ragdoll_contains_ci(mn->name, "clavicle") ||
			spv3_ragdoll_contains_ci(mn->name, "shoulder"))
		{
			mass = 1.6f;
			body->radius[i] = rig_desc ? (rig_desc->limb_r * 1.18f) : 0.075f;
			body->joint_kind[i] = 1;
		}
		body->inv_mass[i] = 1.0f / (mass * MAX(body->weight_scale, 0.15f));

		if (body->is_sim[i] && spv3_ragdoll_contains_ci(mn->name, "thigh"))
		{
			if (spv3_ragdoll_contains_ci(mn->name, " l ") || spv3_ragdoll_contains_ci(mn->name, "left"))
				body->node_hip_l = i;
			else if (spv3_ragdoll_contains_ci(mn->name, " r ") || spv3_ragdoll_contains_ci(mn->name, "right"))
				body->node_hip_r = i;
		}
		if (body->is_sim[i] &&
			(spv3_ragdoll_contains_ci(mn->name, "clavicle") || spv3_ragdoll_contains_ci(mn->name, "shoulder")))
		{
			if (spv3_ragdoll_contains_ci(mn->name, " l ") || spv3_ragdoll_contains_ci(mn->name, "left"))
				node_sh_l = i;
			else if (spv3_ragdoll_contains_ci(mn->name, " r ") || spv3_ragdoll_contains_ci(mn->name, "right"))
				node_sh_r = i;
		}
	}

	if (body->node_spine_top == NONE)
		body->node_spine_top = (body->node_count > 1 && body->is_sim[1]) ? 1 : 0;

	/* Record each simulated non-pelvis bone's primary simulated child so limbs orient cleanly along segments. */
	for (i = 1; i < body->node_count; i++)
	{
		short p = body->parent[i];
		if (p > 0 && body->is_sim[i] && body->is_sim[p] &&
			body->rest_len[i] >= 0.015f && body->primary_child[p] < 0)
		{
			real_vector3d cdir;
			cdir.i = (body->pos[i].x - body->pos[p].x) / body->rest_len[i];
			cdir.j = (body->pos[i].y - body->pos[p].y) / body->rest_len[i];
			cdir.k = (body->pos[i].z - body->pos[p].z) / body->rest_len[i];
			body->primary_child[p] = i;
			body->rest_child_dir[p] = spv3_rd_rot4_transpose_vec(&live_mats[p], &cdir);
			spv3_rd_vec_norm(&body->rest_child_dir[p]);
		}
	}

	/* Torso cross-braces keep chest/pelvis rigid against folding flat (scaled slightly by looseness). */
	{
		real loose_brace = PIN(brace_mul - (SPV3_RAGDOLL_DEFAULT_LOOSENESS - 1.0f) * 0.08f, 0.65f, 0.96f);
		spv3_ragdoll_add_brace(body, 0, body->node_spine_top, loose_brace);
		spv3_ragdoll_add_brace(body, body->node_hip_l, body->node_hip_r, loose_brace);
		spv3_ragdoll_add_brace(body, body->node_hip_l, body->node_spine_top, loose_brace * 0.90f);
		spv3_ragdoll_add_brace(body, body->node_hip_r, body->node_spine_top, loose_brace * 0.90f);
		spv3_ragdoll_add_brace(body, node_sh_l, node_sh_r, loose_brace * 0.95f);
		spv3_ragdoll_add_brace(body, node_sh_l, 0, loose_brace * 0.85f);
		spv3_ragdoll_add_brace(body, node_sh_r, 0, loose_brace * 0.85f);
	}

	body->init_pelvis_rot.forward = live_mats[0].forward;
	body->init_pelvis_rot.left = live_mats[0].left;
	body->init_pelvis_rot.up = live_mats[0].up;
	body->init_pelvis_z = live_mats[0].position.z;
	spv3_rd_orthonormalize(&body->init_pelvis_rot);

	if (body->node_spine_top > 0)
	{
		body->init_torso_up.i = body->pos[body->node_spine_top].x - body->pos[0].x;
		body->init_torso_up.j = body->pos[body->node_spine_top].y - body->pos[0].y;
		body->init_torso_up.k = body->pos[body->node_spine_top].z - body->pos[0].z;
		if (!spv3_rd_vec_norm(&body->init_torso_up))
			body->init_torso_up = body->init_pelvis_rot.up;
	}
	else
	{
		body->init_torso_up = body->init_pelvis_rot.up;
	}

	if (body->node_hip_l >= 0 && body->node_hip_r >= 0)
	{
		body->init_torso_left.i = body->pos[body->node_hip_l].x - body->pos[body->node_hip_r].x;
		body->init_torso_left.j = body->pos[body->node_hip_l].y - body->pos[body->node_hip_r].y;
		body->init_torso_left.k = body->pos[body->node_hip_l].z - body->pos[body->node_hip_r].z;
		if (!spv3_rd_vec_norm(&body->init_torso_left))
			body->init_torso_left = body->init_pelvis_rot.left;
	}
	else
	{
		body->init_torso_left = body->init_pelvis_rot.left;
	}

	/* Apply matching cached killing impulse if recorded within the last 3 ticks. */
	{
		real init_spd = (real)sqrt((double)(init_vx * init_vx + init_vy * init_vy + init_vz * init_vz));
		for (i = 0; i < SPV3_RAGDOLL_IMPULSE_RING; i++)
		{
			struct spv3_ragdoll_impulse_entry *imp = &spv3_ragdoll_impulses[i];
			if (imp->object_index == unit_index && cur_tick - imp->tick >= 0 && cur_tick - imp->tick <= 3)
			{
				real_vector3d delta = imp->velocity_delta;
				if (init_spd > 1.5f)
				{
					delta.i *= 0.5f;
					delta.j *= 0.5f;
					delta.k *= 0.5f;
				}
				spv3_ragdoll_apply_impulse(body, &delta, imp->node_index, imp->explosive);
				if (imp->explosive)
					body->last_blast_tick = cur_tick;
				imp->object_index = NONE;
			}
		}
	}

	spv3_ragdoll_rebuild_matrices(body);
}

static real spv3_unit_anim_fraction(
	struct unit_datum const *unit,
	struct object_definition const *odef)
{
	struct animation_graph const *ag;
	struct animation const *anim;

	if (!unit || !odef || odef->object.animation_graph.index == NONE)
		return 1.0f;
	if (unit->object.animation.state.index < 0)
		return 1.0f;
	ag = animation_graph_definition_get(odef->object.animation_graph.index);
	if (!ag || unit->object.animation.state.index >= ag->animations.count)
		return 1.0f;
	anim = TAG_BLOCK_GET_ELEMENT(&ag->animations, unit->object.animation.state.index, struct animation);
	if (!anim || anim->frame_count <= 1)
		return 1.0f;
	return PIN((real)unit->object.animation.state.frame_index / (real)(anim->frame_count - 1), 0.0f, 1.0f);
}

static boolean spv3_unit_ready_for_ragdoll(
	struct unit_datum const *unit,
	long cur_tick)
{
	struct object_definition const *odef;
	boolean is_player;
	boolean is_airborne;
	real anim_frac;
	real dead_sec;

	if (!unit)
		return FALSE;
	/* Never convert pre-placed scenario corpses, startup silent kills, or unposed bind poses. */
	if (TEST_FLAG(unit->unit.flags, _unit_placed_here_dead_bit) ||
		unit->object.animation.state.index == NONE ||
		TEST_FLAG(unit->object.flags, _object_invisible_bit) ||
		TEST_FLAG(unit->object.flags, _object_outside_of_map_bit) ||
		unit->unit.time_of_death <= 2)
		return FALSE;
	is_player = (unit->unit.player_index != NONE);
	is_airborne = (unit->unit.animation.state == _unit_state_dying_airborne);
	odef = object_definition_get(unit->definition_index);
	anim_frac = spv3_unit_anim_fraction(unit, odef);
	dead_sec = (cur_tick >= unit->unit.time_of_death) ? ((real)(cur_tick - unit->unit.time_of_death) / 30.0f) : 0.0f;
	return spv3_ragdoll_should_take_over(
		spv3_ragdoll_death_anim_enabled,
		TRUE,
		is_player,
		is_airborne,
		unit->object.translational_velocity.k,
		anim_frac,
		dead_sec);
}

void spv3_ragdoll_on_unit_died(long unit_index)
{
	/* Deferred to spv3_ragdoll_step() so node_matrices reflect post-death animation & objects_update. */
	(void)unit_index;
}

static boolean spv3_scenery_physics_authoritative(void)
{
	return game_connection() != _game_connection_network_client;
}

static void spv3_prop_compute_local_bounds(
	struct spv3_loose_prop *prop,
	struct object_datum const *obj,
	struct object_definition const *odef,
	real_matrix4x3 const *live_mats,
	boolean is_item)
{
	real sc = (obj->object.scale > 0.01f && obj->object.scale < 100.0f) ? obj->object.scale : 1.0f;
	boolean found_verts = FALSE;
	real_point3d lmin = { 0.0f, 0.0f, 0.0f };
	real_point3d lmax = { 0.0f, 0.0f, 0.0f };

	if (!is_item && odef->object.collision_model.index != NONE)
	{
		struct collision_model const *coll = collision_model_definition_get(odef->object.collision_model.index);
		if (coll && coll->nodes.count > 0)
		{
			short max_nodes = (short)MIN(coll->nodes.count, (long)prop->node_count);
			short n;

			for (n = 0; n < max_nodes; n++)
			{
				struct collision_node const *cnode = TAG_BLOCK_GET_ELEMENT(
					&coll->nodes, n, struct collision_node);
				byte perm_b;
				short perm;
				struct collision_bsp const *bsp;
				long v;

				if (!cnode || cnode->region_index < 0 ||
					cnode->region_index >= MAXIMUM_REGIONS_PER_OBJECT)
					continue;
				perm_b = obj->object.region_permutations[cnode->region_index];
				perm = (perm_b == 0xFF) ? NONE : (short)perm_b;
				if (perm == NONE || cnode->bsps.count <= 0)
					continue;
				perm = PIN(perm, 0, (short)(cnode->bsps.count - 1));
				bsp = TAG_BLOCK_GET_ELEMENT(&cnode->bsps, perm, struct collision_bsp);
				if (!bsp || bsp->vertices.count <= 0)
					continue;

				for (v = 0; v < bsp->vertices.count; v++)
				{
					struct collision_vertex const *cv = TAG_BLOCK_GET_ELEMENT(
						&bsp->vertices, v, struct collision_vertex);
					real_point3d world_pt;
					real_vector3d rel;
					real lx, ly, lz;

					if (!cv || !spv3_rd_finite_float(cv->point.x) ||
						!spv3_rd_finite_float(cv->point.y) ||
						!spv3_rd_finite_float(cv->point.z))
						continue;
					matrix4x3_transform_point(&live_mats[n], &cv->point, &world_pt);
					rel.i = world_pt.x - prop->pos.x;
					rel.j = world_pt.y - prop->pos.y;
					rel.k = world_pt.z - prop->pos.z;
					lx = spv3_rd_dot(&rel, &prop->rot.forward);
					ly = spv3_rd_dot(&rel, &prop->rot.left);
					lz = spv3_rd_dot(&rel, &prop->rot.up);
					if (!spv3_rd_finite_float(lx) || !spv3_rd_finite_float(ly) || !spv3_rd_finite_float(lz))
						continue;
					if (!found_verts)
					{
						lmin.x = lmax.x = lx;
						lmin.y = lmax.y = ly;
						lmin.z = lmax.z = lz;
						found_verts = TRUE;
					}
					else
					{
						if (lx < lmin.x) lmin.x = lx;
						if (lx > lmax.x) lmax.x = lx;
						if (ly < lmin.y) lmin.y = ly;
						if (ly > lmax.y) lmax.y = ly;
						if (lz < lmin.z) lmin.z = lz;
						if (lz > lmax.z) lmax.z = lz;
					}
				}
			}
		}
	}

	if (found_verts)
	{
		real hx = MAX(0.5f * (lmax.x - lmin.x), 0.03f);
		real hy = MAX(0.5f * (lmax.y - lmin.y), 0.03f);
		real hz = MAX(0.5f * (lmax.z - lmin.z), 0.03f);

		prop->local_center.x = 0.5f * (lmin.x + lmax.x);
		prop->local_center.y = 0.5f * (lmin.y + lmax.y);
		prop->local_center.z = 0.5f * (lmin.z + lmax.z);
		prop->half_extents.i = hx;
		prop->half_extents.j = hy;
		prop->half_extents.k = hz;
		prop->radius = MAX(MIN(hx, MIN(hy, hz)), 0.04f);
	}
	else
	{
		real r = PIN(odef->object.bounding_radius * sc * 0.5f, 0.05f, 0.45f);
		if (!is_item &&
			spv3_rd_finite_float(odef->object.bounding_offset.x) &&
			spv3_rd_finite_float(odef->object.bounding_offset.y) &&
			spv3_rd_finite_float(odef->object.bounding_offset.z))
		{
			prop->local_center.x = odef->object.bounding_offset.x * sc;
			prop->local_center.y = odef->object.bounding_offset.y * sc;
			prop->local_center.z = odef->object.bounding_offset.z * sc;
		}
		else
		{
			prop->local_center.x = 0.0f;
			prop->local_center.y = 0.0f;
			prop->local_center.z = 0.0f;
		}
		prop->half_extents.i = r;
		prop->half_extents.j = r;
		prop->half_extents.k = r;
		prop->radius = r;
	}
}

static short spv3_loose_prop_select_eviction_slot(void)
{
	short i;
	short sleep_item = NONE;
	short awake_item = NONE;
	real oldest_item_age = -1.0f;
	short sleep_scenery = NONE;

	for (i = 0; i < SPV3_LOOSE_PROP_MAX; i++)
	{
		struct spv3_loose_prop const *p = &spv3_loose_prop_pool[i];

		if (!p->active)
			return i;
		if (p->is_item)
		{
			if (!p->awake)
			{
				if (sleep_item == NONE)
					sleep_item = i;
			}
			else if (p->moving_sec > oldest_item_age)
			{
				oldest_item_age = p->moving_sec;
				awake_item = i;
			}
		}
		else if (!p->awake && p->grounded)
		{
			if (sleep_scenery == NONE)
				sleep_scenery = i;
		}
	}
	if (sleep_item != NONE)
		return sleep_item;
	if (awake_item != NONE)
		return awake_item;
	return sleep_scenery;
}

static boolean spv3_prop_candidate_world_aabb(
	long object_index,
	struct object_datum const *obj,
	real_point3d *out_com,
	real_vector3d *out_ext)
{
	struct object_definition const *odef;
	struct model const *model;
	real_matrix4x3 const *live_mats;
	struct spv3_loose_prop tmp;
	real diam;

	if (!obj || !out_com || !out_ext)
		return FALSE;
	odef = object_definition_get(obj->definition_index);
	if (!odef || odef->object.model.index == NONE)
		return FALSE;
	model = model_definition_get(odef->object.model.index);
	if (!model || model->nodes.count <= 0 || model->nodes.count > SPV3_PROP_MAX_NODES)
		return FALSE;
	if (obj->object.node_matrices.offset <= 0 ||
		obj->object.node_matrices.size < (short)(model->nodes.count * (long)sizeof(real_matrix4x3)))
		return FALSE;
	live_mats = (real_matrix4x3 const *)object_header_block_get(object_index, &obj->object.node_matrices);
	if (!live_mats)
		return FALSE;
	memset(&tmp, 0, sizeof(tmp));
	tmp.active = TRUE;
	tmp.object_index = object_index;
	tmp.definition_index = obj->definition_index;
	tmp.node_count = (short)model->nodes.count;
	diam = MAX(odef->object.bounding_radius * 2.0f * (obj->object.scale > 0.01f ? obj->object.scale : 1.0f), 0.12f);
	tmp.radius = PIN(diam * 0.25f, 0.05f, 0.45f);
	tmp.bounds_radius = MAX(odef->object.bounding_radius, 0.25f);
	tmp.pos = obj->object.position;
	tmp.rot.forward = obj->object.forward;
	tmp.rot.up = obj->object.up;
	tmp.rot.left = spv3_rd_cross(&tmp.rot.up, &tmp.rot.forward);
	spv3_rd_orthonormalize(&tmp.rot);
	spv3_prop_compute_local_bounds(&tmp, obj, odef, live_mats, FALSE);
	spv3_prop_world_aabb(&tmp, out_com, out_ext);
	return TRUE;
}

static struct spv3_loose_prop *spv3_loose_prop_acquire(
	long object_index,
	struct object_datum const *obj,
	boolean is_item)
{
	struct object_definition const *odef;
	struct model const *model;
	real_matrix4x3 const *live_mats;
	char const *tag_name;
	real diam;
	short coll_nodes = 1;
	struct spv3_loose_prop *existing;
	struct spv3_loose_prop *prop = NULL;
	short slot = NONE;
	short i;

	if (!is_item && !spv3_scenery_physics_authoritative())
		return NULL;
	if (!obj || obj->object.parent_object_index != NONE)
		return NULL;
	if (TEST_FLAG(obj->object.flags, _object_invisible_bit))
		return NULL;
	existing = spv3_loose_prop_find_slot(object_index);
	if (existing)
		return existing;

	odef = object_definition_get(obj->definition_index);
	if (!odef || odef->object.model.index == NONE)
		return NULL;
	tag_name = tag_get_name(obj->definition_index);
	diam = MAX(odef->object.bounding_radius * 2.0f * (obj->object.scale > 0.01f ? obj->object.scale : 1.0f), 0.12f);

	if (!is_item)
	{
		boolean has_coll = (odef->object.collision_model.index != NONE);
		if (has_coll)
		{
			struct collision_model const *coll = collision_model_definition_get(odef->object.collision_model.index);
			if (coll)
				coll_nodes = (short)coll->nodes.count;
		}
		if (!spv3_scenery_is_loose(tag_name, diam, has_coll, coll_nodes))
			return NULL;
	}

	model = model_definition_get(odef->object.model.index);
	if (!model || model->nodes.count <= 0 || model->nodes.count > SPV3_PROP_MAX_NODES)
		return NULL;
	{
		struct object_header_block_reference mats_ref = obj->object.node_matrices;
		if (mats_ref.offset <= 0 || mats_ref.size < (short)(model->nodes.count * (long)sizeof(real_matrix4x3)))
			return NULL;
		live_mats = (real_matrix4x3 const *)object_header_block_get(object_index, &mats_ref);
	}
	if (!live_mats)
		return NULL;

	slot = spv3_loose_prop_select_eviction_slot();
	if (slot == NONE)
		return NULL;

	prop = &spv3_loose_prop_pool[slot];
	memset(prop, 0, sizeof(*prop));
	prop->active = TRUE;
	prop->grounded = TRUE;
	prop->is_item = is_item;
	prop->object_index = object_index;
	prop->definition_index = obj->definition_index;
	prop->node_count = (short)model->nodes.count;
	prop->mass_kg = is_item ? 6.0f : spv3_scenery_mass_kg(tag_name, diam);
	prop->radius = PIN(diam * 0.25f, 0.05f, 0.45f);
	prop->bounds_radius = MAX(odef->object.bounding_radius, 0.25f);
	if (!is_item)
	{
		prop->pos = obj->object.position;
		prop->rot.forward = obj->object.forward;
		prop->rot.up = obj->object.up;
		prop->rot.left = spv3_rd_cross(&prop->rot.up, &prop->rot.forward);
		spv3_rd_orthonormalize(&prop->rot);
		if (!spv3_rd_finite_float(prop->pos.x) || !spv3_rd_finite_float(prop->pos.y) ||
			!spv3_rd_finite_float(prop->pos.z) || !spv3_rd_finite_matrix4x3(&live_mats[0]))
		{
			prop->active = FALSE;
			return NULL;
		}
	}
	else
	{
		prop->pos = live_mats[0].position;
		prop->rot.forward = live_mats[0].forward;
		prop->rot.left = live_mats[0].left;
		prop->rot.up = live_mats[0].up;
		spv3_rd_orthonormalize(&prop->rot);
		for (i = 0; i < prop->node_count; i++)
		{
			prop->out_matrices[i] = live_mats[i];
			if (!spv3_rd_finite_matrix4x3(&prop->out_matrices[i]))
			{
				prop->active = FALSE;
				return NULL;
			}
			prop->node_scale[i] = (live_mats[i].scale > 0.01f && live_mats[i].scale < 100.0f) ? live_mats[i].scale : 1.0f;
			if (i > 0)
			{
				real_matrix4x3 inv_root;
				spv3_rd_invert_rigid4x3(&live_mats[0], &inv_root);
				spv3_rd_mul4x3(&inv_root, &live_mats[i], &prop->rest_local[i]);
			}
			else
			{
				prop->rest_local[0].scale = 1.0f;
			}
		}
	}
	prop->init_pos = prop->pos;
	prop->init_rot = prop->rot;
	spv3_prop_compute_local_bounds(prop, obj, odef, live_mats, is_item);
	spv3_prop_rebuild_matrices(prop);
	return prop;
}

static struct spv3_swaying_plant *spv3_plant_acquire(
	long object_index,
	struct object_datum const *obj)
{
	struct object_definition const *odef;
	struct model const *model;
	real_matrix4x3 const *live_mats;
	char const *tag_name;
	struct spv3_swaying_plant *existing;
	struct spv3_swaying_plant *plant = NULL;
	short slot = NONE;
	real h_eff;
	short i;

	if (!obj || obj->object.parent_object_index != NONE)
		return NULL;
	if (TEST_FLAG(obj->object.flags, _object_invisible_bit))
		return NULL;
	existing = spv3_plant_find_slot(object_index);
	if (existing)
		return existing;

	tag_name = tag_get_name(obj->definition_index);
	if (!spv3_scenery_is_plant(tag_name))
		return NULL;
	odef = object_definition_get(obj->definition_index);
	if (!odef || odef->object.model.index == NONE)
		return NULL;
	model = model_definition_get(odef->object.model.index);
	if (!model || model->nodes.count <= 0 || model->nodes.count > SPV3_PROP_MAX_NODES)
		return NULL;
	{
		struct object_header_block_reference mats_ref = obj->object.node_matrices;
		if (mats_ref.offset <= 0 || mats_ref.size < (short)(model->nodes.count * (long)sizeof(real_matrix4x3)))
			return NULL;
		live_mats = (real_matrix4x3 const *)object_header_block_get(object_index, &mats_ref);
	}
	if (!live_mats)
		return NULL;

	for (i = 0; i < SPV3_PLANT_MAX; i++)
	{
		if (!spv3_plant_pool[i].active)
		{
			slot = i;
			break;
		}
		if (!spv3_plant_pool[i].awake)
			slot = i;
	}
	if (slot == NONE)
		return NULL;

	plant = &spv3_plant_pool[slot];
	memset(plant, 0, sizeof(*plant));
	plant->active = TRUE;
	plant->object_index = object_index;
	plant->definition_index = obj->definition_index;
	plant->node_count = (short)model->nodes.count;
	plant->height = MAX(odef->object.bounding_radius * 2.0f * (obj->object.scale > 0.01f ? obj->object.scale : 1.0f), 0.5f);
	h_eff = MAX(plant->height, 1.0f);
	plant->max_tilt_rad = (SPV3_PLANT_MAX_TILT_DEG * (3.14159265f / 180.0f)) / (real)sqrt((double)h_eff);
	plant->omega = (SPV3_PLANT_SWAY_SPEED * 6.2831853f) / (real)sqrt((double)h_eff);
	plant->damping_ratio = SPV3_PLANT_DAMPING;
	plant->pivot = live_mats[0].position;
	plant->bounds_center = obj->object.bounding_sphere_center;
	plant->bounds_radius = MAX(odef->object.bounding_radius, 0.5f);

	for (i = 0; i < plant->node_count; i++)
	{
		plant->init_mats[i] = live_mats[i];
		if (!spv3_rd_finite_matrix4x3(&plant->init_mats[i]))
		{
			plant->active = FALSE;
			return NULL;
		}
		plant->out_matrices[i] = live_mats[i];
	}
	return plant;
}

static void spv3_prop_knock_on_hit(
	long object_index,
	real_vector3d const *step_delta,
	real spd)
{
	struct object_datum const *obj;
	struct spv3_loose_prop *prop;
	real_vector3d dir;

	if (!spv3_world_physics_enabled || !spv3_scenery_physics_authoritative() ||
		object_index == NONE || !step_delta ||
		!spv3_rd_finite_float(spd) || !(spd >= 0.35f))
		return;
	obj = object_try_and_get_and_verify_type(object_index, _object_mask_scenery);
	if (!obj)
		return;
	dir = *step_delta;
	prop = spv3_loose_prop_acquire(object_index, obj, FALSE);
	if (!prop)
		return;
	if (spv3_rd_vec_norm(&dir))
	{
		real mass = MAX(prop->mass_kg, 5.0f);
		real dv = PIN(spd * 0.45f * (40.0f / mass), 0.15f, 4.0f);
		prop->vel.i += dir.i * dv;
		prop->vel.j += dir.j * dv;
		prop->vel.k += dir.k * dv + 0.18f;
		prop->ang_vel.i += dir.j * dv * 0.6f;
		prop->ang_vel.j -= dir.i * dv * 0.6f;
		prop->grounded = FALSE;
		prop->awake = TRUE;
		prop->sleep_timer = 0.0f;
		prop->moving_sec = 0.0f;
	}
}

static boolean spv3_ragdoll_engine_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal)
{
	struct collision_result hit;
	unsigned long flags;
	boolean allow_prop_knock = (ctx != NULL);

	if (!global_structure_bsp_get())
		return FALSE;

	flags = FLAG(_collision_test_structure_bit) |
		FLAG(_collision_test_front_facing_surfaces_bit) |
		FLAG(_collision_test_objects_bit) |
		FLAG(_collision_test_objects_scenery_bit) |
		FLAG(_collision_test_objects_machines_bit) |
		FLAG(_collision_test_objects_vehicles_bit);

	if (!collision_test_vector(flags, start, delta, ignore_object_index, &hit))
		return FALSE;

	if (allow_prop_knock && hit.type == _collision_result_object &&
		hit.object_index != NONE && hit.object_index != ignore_object_index)
	{
		real true_spd = *(real const *)ctx;
		spv3_prop_knock_on_hit(hit.object_index, delta, true_spd);
	}

	*hit_point = hit.point;
	*hit_normal = hit.plane.n;
	if (!spv3_rd_vec_norm(hit_normal))
	{
		hit_normal->i = 0.0f; hit_normal->j = 0.0f; hit_normal->k = 1.0f;
	}
	return TRUE;
}

static boolean spv3_prop_ground_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal)
{
	struct collision_result hit;
	unsigned long flags;

	(void)ctx;
	if (!global_structure_bsp_get())
		return FALSE;

	/* Exclude bipeds and vehicles so crates never latch onto actors as permanent floor. */
	flags = FLAG(_collision_test_structure_bit) |
		FLAG(_collision_test_front_facing_surfaces_bit) |
		FLAG(_collision_test_objects_bit) |
		FLAG(_collision_test_objects_scenery_bit) |
		FLAG(_collision_test_objects_machines_bit);

	if (!collision_test_vector(flags, start, delta, ignore_object_index, &hit))
		return FALSE;

	*hit_point = hit.point;
	*hit_normal = hit.plane.n;
	if (!spv3_rd_vec_norm(hit_normal))
	{
		hit_normal->i = 0.0f; hit_normal->j = 0.0f; hit_normal->k = 1.0f;
	}
	return TRUE;
}

static boolean spv3_prop_engine_collide(
	void *ctx,
	long ignore_object_index,
	real_point3d const *start,
	real_vector3d const *delta,
	real_point3d *hit_point,
	real_vector3d *hit_normal)
{
	struct collision_result hit;
	unsigned long flags;

	if (!global_structure_bsp_get())
		return FALSE;

	flags = FLAG(_collision_test_structure_bit) |
		FLAG(_collision_test_front_facing_surfaces_bit) |
		FLAG(_collision_test_objects_bit) |
		FLAG(_collision_test_objects_bipeds_bit) |
		FLAG(_collision_test_objects_scenery_bit) |
		FLAG(_collision_test_objects_machines_bit) |
		FLAG(_collision_test_objects_vehicles_bit);

	if (!collision_test_vector(flags, start, delta, ignore_object_index, &hit))
		return FALSE;

	if (ctx != NULL && hit.type == _collision_result_object &&
		hit.object_index != NONE && hit.object_index != ignore_object_index)
	{
		real hit_spd = *(real const *)ctx;
		if (hit_spd >= 0.55f)
			spv3_prop_knock_on_hit(hit.object_index, delta, hit_spd);
	}

	*hit_point = hit.point;
	*hit_normal = hit.plane.n;
	if (!spv3_rd_vec_norm(hit_normal))
	{
		hit_normal->i = 0.0f; hit_normal->j = 0.0f; hit_normal->k = 1.0f;
	}
	return TRUE;
}

static boolean spv3_prop_commit_scenery_transform(
	struct spv3_loose_prop *prop,
	real_point3d const *prev_pos,
	real_matrix3x3 const *prev_rot)
{
	struct object_datum const *obj = object_try_and_get_and_verify_type(prop->object_index, _object_mask_scenery);

	if (!obj || obj->object.parent_object_index != NONE ||
		!TEST_FLAG(obj->object.flags, _object_connected_to_map_bit))
	{
		prop->pos = *prev_pos;
		prop->rot = *prev_rot;
		spv3_prop_rebuild_matrices(prop);
		return FALSE;
	}

	object_set_position(prop->object_index, &prop->pos, &prop->rot.forward, &prop->rot.up);
	obj = object_try_and_get_and_verify_type(prop->object_index, _object_mask_scenery);
	if (!obj)
	{
		prop->active = FALSE;
		return FALSE;
	}
	if (TEST_FLAG(obj->object.flags, _object_outside_of_map_bit))
	{
		prop->pos = *prev_pos;
		prop->rot = *prev_rot;
		object_set_position(prop->object_index, &prop->pos, &prop->rot.forward, &prop->rot.up);
		prop->vel.i = 0.0f;
		prop->vel.j = 0.0f;
		if (prop->vel.k > 0.0f)
			prop->vel.k = 0.0f;
		prop->ang_vel.i *= 0.35f;
		prop->ang_vel.j *= 0.35f;
		prop->ang_vel.k *= 0.35f;
		obj = object_try_and_get_and_verify_type(prop->object_index, _object_mask_scenery);
		if (!obj || TEST_FLAG(obj->object.flags, _object_outside_of_map_bit))
		{
			prop->pos = prop->init_pos;
			prop->rot = prop->init_rot;
			if (obj)
				object_set_position(prop->object_index, &prop->pos, &prop->rot.forward, &prop->rot.up);
			prop->vel.i = prop->vel.j = prop->vel.k = 0.0f;
			prop->ang_vel.i = prop->ang_vel.j = prop->ang_vel.k = 0.0f;
			prop->grounded = TRUE;
			prop->awake = FALSE;
		}
		else if (spv3_prop_check_static_ground(prop, spv3_prop_ground_collide))
		{
			prop->vel.k = 0.0f;
			prop->ang_vel.i = prop->ang_vel.j = prop->ang_vel.k = 0.0f;
			prop->grounded = TRUE;
			prop->awake = FALSE;
		}
		else
		{
			prop->grounded = FALSE;
			prop->awake = TRUE;
			prop->sleep_timer = 0.0f;
		}
		spv3_prop_rebuild_matrices(prop);
		return FALSE;
	}
	return TRUE;
}

static void spv3_prop_wake_supported_above(
	long moved_object_index,
	real_point3d const *prev_com,
	real_vector3d const *prev_ext)
{
	short i;
	struct object_iterator iter;
	real xy_reach;

	if (!prev_com || !prev_ext || !spv3_scenery_physics_authoritative())
		return;

	for (i = 0; i < SPV3_LOOSE_PROP_MAX; i++)
	{
		struct spv3_loose_prop *cand = &spv3_loose_prop_pool[i];
		real_point3d cand_com;
		real_vector3d cand_ext;

		if (!cand->active || cand->awake || cand->is_item || cand->object_index == moved_object_index)
			continue;
		spv3_prop_world_aabb(cand, &cand_com, &cand_ext);
		if (spv3_prop_is_stacked_above(&cand_com, &cand_ext, prev_com, prev_ext))
		{
			cand->awake = TRUE;
			cand->grounded = FALSE;
			cand->sleep_timer = 0.0f;
			cand->moving_sec = 0.0f;
		}
	}

	xy_reach = MAX(prev_ext->i, prev_ext->j) + prev_ext->k + 2.5f;
	object_iterator_new(&iter, _object_mask_scenery, 0);
	while (object_iterator_next(&iter))
	{
		struct object_datum const *obj;
		real dx, dy, dz;
		struct spv3_loose_prop *cand;
		real_point3d cand_com;
		real_vector3d cand_ext;

		if (iter.index == moved_object_index || spv3_loose_prop_find_slot(iter.index))
			continue;
		obj = object_try_and_get_and_verify_type(iter.index, _object_mask_scenery);
		if (!obj || obj->object.parent_object_index != NONE)
			continue;
		dx = obj->object.bounding_sphere_center.x - prev_com->x;
		dy = obj->object.bounding_sphere_center.y - prev_com->y;
		dz = obj->object.bounding_sphere_center.z - prev_com->z;
		if ((dx * dx + dy * dy + dz * dz) > (xy_reach * xy_reach + 9.0f))
			continue;
		if (!spv3_prop_candidate_world_aabb(iter.index, obj, &cand_com, &cand_ext))
			continue;
		if (!spv3_prop_is_stacked_above(&cand_com, &cand_ext, prev_com, prev_ext))
			continue;
		cand = spv3_loose_prop_acquire(iter.index, obj, FALSE);
		if (!cand)
			continue;
		cand->awake = TRUE;
		cand->grounded = FALSE;
		cand->sleep_timer = 0.0f;
		cand->moving_sec = 0.0f;
	}
}

void spv3_ragdoll_note_explosion(
	real_point3d const *origin,
	real falloff_radius,
	real cutoff_radius,
	real force_scale,
	char const *damage_tag_name)
{
	real eff_force;
	short i;
	long cur_tick;
	boolean rag_enabled = FALSE;
	struct object_iterator iter;

	if (!spv3_physics_mode_active() || !origin ||
		!spv3_rd_finite_float(origin->x) || !spv3_rd_finite_float(origin->y) || !spv3_rd_finite_float(origin->z) ||
		!spv3_rd_finite_float(falloff_radius) || !spv3_rd_finite_float(cutoff_radius) ||
		!spv3_rd_finite_float(force_scale) || !(cutoff_radius > 0.05f))
		return;
	spv3_ragdoll_sync_config(&rag_enabled);
	if (!rag_enabled && !spv3_world_physics_enabled)
		return;

	eff_force = PIN(force_scale, 0.25f, 8.0f) *
		spv3_ragdoll_explosion_strength_multiplier(damage_tag_name);
	cur_tick = game_time_get();

	if (rag_enabled)
	{
		for (i = 0; i < SPV3_RAGDOLL_MAX_ACTIVE; i++)
		{
			struct spv3_ragdoll_body *b = &spv3_ragdoll_pool[i];
			real_vector3d dir, vel;
			real falloff;

			if (!b->active || b->last_blast_tick == cur_tick)
				continue;
			falloff = spv3_explosion_falloff(&b->bounds_center, origin, b->bounds_radius,
				falloff_radius, cutoff_radius, &dir, NULL);
			if (falloff <= 0.0f)
				continue;
			vel.i = dir.i * (eff_force * falloff * 0.95f);
			vel.j = dir.j * (eff_force * falloff * 0.95f);
			vel.k = dir.k * (eff_force * falloff * 0.95f) + 0.65f * falloff;
			spv3_ragdoll_apply_impulse(b, &vel, NONE, TRUE);
		}
	}

	if (!spv3_world_physics_enabled)
		return;

	/* Blast already-active loose props at their live displaced positions. */
	{
		boolean authoritative_scenery = spv3_scenery_physics_authoritative();

		for (i = 0; i < SPV3_LOOSE_PROP_MAX; i++)
		{
			struct spv3_loose_prop *prop = &spv3_loose_prop_pool[i];
			if (!prop->active || (!prop->is_item && !authoritative_scenery))
				continue;
			spv3_prop_apply_blast(prop, origin, falloff_radius, cutoff_radius,
				eff_force * (prop->is_item ? 2.2f : SPV3_SCENERY_EXPLOSION_PUSH));
		}
	}

	object_iterator_new(&iter, _object_mask_scenery, 0);
	while (object_iterator_next(&iter))
	{
		struct object_datum const *obj = object_try_and_get_and_verify_type(iter.index, _object_mask_scenery);
		char const *tag_name;
		real reach = cutoff_radius + (obj ? MAX(obj->object.bounding_sphere_radius, 0.5f) : 0.5f);
		real dx, dy, dz;

		if (!obj)
			continue;
		dx = obj->object.bounding_sphere_center.x - origin->x;
		dy = obj->object.bounding_sphere_center.y - origin->y;
		dz = obj->object.bounding_sphere_center.z - origin->z;
		if ((dx * dx + dy * dy + dz * dz) > (reach * reach))
			continue;
		tag_name = tag_get_name(obj->definition_index);
		if (spv3_scenery_is_plant(tag_name))
		{
			struct spv3_swaying_plant *plant = spv3_plant_acquire(iter.index, obj);
			if (plant)
				spv3_plant_apply_blast(plant, origin, falloff_radius, cutoff_radius,
					eff_force * SPV3_PLANT_SWAY_STRENGTH);
		}
		else if (spv3_scenery_physics_authoritative() && !spv3_loose_prop_find_slot(iter.index))
		{
			struct spv3_loose_prop *prop = spv3_loose_prop_acquire(iter.index, obj, FALSE);
			if (prop)
				spv3_prop_apply_blast(prop, origin, falloff_radius, cutoff_radius,
					eff_force * SPV3_SCENERY_EXPLOSION_PUSH);
		}
	}

	object_iterator_new(&iter, _object_mask_equipment | _object_mask_garbage, 0);
	while (object_iterator_next(&iter))
	{
		struct object_datum const *obj = object_try_and_get_and_verify_type(
			iter.index, _object_mask_equipment | _object_mask_garbage);
		real reach = cutoff_radius + 0.6f;
		real dx, dy, dz;
		struct spv3_loose_prop *item_prop;

		if (!obj || obj->object.parent_object_index != NONE || spv3_loose_prop_find_slot(iter.index))
			continue;
		dx = obj->object.bounding_sphere_center.x - origin->x;
		dy = obj->object.bounding_sphere_center.y - origin->y;
		dz = obj->object.bounding_sphere_center.z - origin->z;
		if ((dx * dx + dy * dy + dz * dz) > (reach * reach))
			continue;
		item_prop = spv3_loose_prop_acquire(iter.index, obj, TRUE);
		if (item_prop)
			spv3_prop_apply_blast(item_prop, origin, falloff_radius, cutoff_radius, eff_force * 2.2f);
	}
}

void spv3_ragdoll_scenery_tick(void)
{
	short i;
	short cur_bsp;
	real grav_wu;
	real prop_spd = 0.0f;

	if (!spv3_physics_mode_active() || !game_in_progress() || !global_structure_bsp_get() ||
		!spv3_scenery_physics_authoritative())
		return;

	cur_bsp = global_structure_bsp_index_get();
	if (spv3_ragdoll_last_bsp != NONE && cur_bsp != spv3_ragdoll_last_bsp)
		spv3_ragdoll_reset();
	spv3_ragdoll_last_bsp = cur_bsp;
	spv3_ragdoll_sync_config(NULL);
	if (!spv3_world_physics_enabled)
		return;

	grav_wu = (global_gravity >= 0.0f && global_gravity < 0.1f) ?
		(global_gravity * 900.0f) : SPV3_RAGDOLL_GRAVITY_WU;

	for (i = 0; i < SPV3_LOOSE_PROP_MAX; i++)
	{
		struct spv3_loose_prop *prop = &spv3_loose_prop_pool[i];
		struct object_datum const *obj;
		real_point3d prev_pos;
		real_matrix3x3 prev_rot;
		real_point3d prev_com;
		real_vector3d prev_ext;
		real dx, dy, dz;

		if (!prop->active || prop->is_item)
			continue;
		obj = object_try_and_get_and_verify_type(prop->object_index, _object_mask_scenery);
		if (!obj || obj->definition_index != prop->definition_index ||
			TEST_FLAG(obj->object.flags, _object_outside_of_map_bit) ||
			obj->object.parent_object_index != NONE)
		{
			prop->active = FALSE;
			continue;
		}
		if (!prop->awake)
			continue;

		prev_pos = prop->pos;
		prev_rot = prop->rot;
		spv3_prop_world_aabb(prop, &prev_com, &prev_ext);

		spv3_prop_solve_step_ex(prop, SPV3_RAGDOLL_FIXED_DT, grav_wu,
			spv3_prop_engine_collide, &prop_spd, spv3_prop_ground_collide);
		if (prop->active && prop->awake)
		{
			spv3_prop_solve_step_ex(prop, SPV3_RAGDOLL_FIXED_DT, grav_wu,
				spv3_prop_engine_collide, &prop_spd, spv3_prop_ground_collide);
		}
		if (!prop->active)
			continue;

		if (spv3_prop_commit_scenery_transform(prop, &prev_pos, &prev_rot))
		{
			dx = prop->pos.x - prev_pos.x;
			dy = prop->pos.y - prev_pos.y;
			dz = prop->pos.z - prev_pos.z;
			if ((dx * dx + dy * dy + dz * dz) > 0.0004f)
				spv3_prop_wake_supported_above(prop->object_index, &prev_com, &prev_ext);
		}
	}

	/* Round-robin support watchdog wakes sleeping displaced scenery if a support moved away. */
	{
		short probed = 0;
		short checked;

		for (checked = 0; checked < SPV3_LOOSE_PROP_MAX && probed < 4; checked++)
		{
			short idx = (short)((spv3_prop_watchdog_cursor + checked) % SPV3_LOOSE_PROP_MAX);
			struct spv3_loose_prop *prop = &spv3_loose_prop_pool[idx];

			if (!prop->active || prop->is_item || prop->awake)
				continue;
			probed++;
			if (!spv3_prop_check_static_ground(prop, spv3_prop_ground_collide))
			{
				prop->awake = TRUE;
				prop->grounded = FALSE;
				prop->sleep_timer = 0.0f;
				prop->moving_sec = 0.0f;
			}
		}
		spv3_prop_watchdog_cursor = (short)((spv3_prop_watchdog_cursor + 4) % SPV3_LOOSE_PROP_MAX);
	}
}

void spv3_ragdoll_step(real game_time_sec)
{
	short i;
	short cur_bsp;
	struct object_iterator iter;
	long cur_tick;
	real frame_dt = 0.0f;
	real grav_wu;
	real knock_speed = 0.0f;
	boolean rag_enabled = FALSE;

	if (!spv3_physics_mode_active() || !game_in_progress() || !global_structure_bsp_get() ||
		!spv3_rd_finite_float(game_time_sec))
	{
		spv3_ragdoll_rendering = FALSE;
		spv3_ragdoll_last_game_time = -1.0f;
		spv3_ragdoll_accum_sec = 0.0f;
		return;
	}
	cur_bsp = global_structure_bsp_index_get();
	if (spv3_ragdoll_last_bsp != NONE && cur_bsp != spv3_ragdoll_last_bsp)
		spv3_ragdoll_reset();
	spv3_ragdoll_last_bsp = cur_bsp;
	spv3_ragdoll_sync_config(&rag_enabled);
	if (!rag_enabled && !spv3_world_physics_enabled)
	{
		spv3_ragdoll_rendering = FALSE;
		spv3_ragdoll_last_game_time = -1.0f;
		spv3_ragdoll_accum_sec = 0.0f;
		return;
	}

	grav_wu = (global_gravity >= 0.0f && global_gravity < 0.1f) ?
		(global_gravity * 900.0f) : SPV3_RAGDOLL_GRAVITY_WU;

	if (spv3_ragdoll_last_game_time < 0.0f || game_time_sec < spv3_ragdoll_last_game_time)
	{
		spv3_ragdoll_last_game_time = game_time_sec;
		spv3_ragdoll_accum_sec = SPV3_RAGDOLL_FIXED_DT;
	}
	else
	{
		frame_dt = game_time_sec - spv3_ragdoll_last_game_time;
		spv3_ragdoll_last_game_time = game_time_sec;
		if (frame_dt > 0.05f)
			frame_dt = 0.05f;
		spv3_ragdoll_accum_sec += frame_dt;
	}

	cur_tick = game_time_get();

	/* Validate active slots every frame (even when >60Hz substeps do not tick). */
	if (rag_enabled)
	{
		for (i = 0; i < SPV3_RAGDOLL_MAX_ACTIVE; i++)
		{
			struct spv3_ragdoll_body *b = &spv3_ragdoll_pool[i];
			struct object_datum const *obj;

			if (!b->active)
				continue;
			obj = object_try_and_get_and_verify_type(b->object_index, _object_mask_biped);
			if (!obj || obj->definition_index != b->definition_index ||
				!TEST_FLAG(obj->object.damage_flags, _object_dead_bit) ||
				TEST_FLAG(obj->object.flags, _object_outside_of_map_bit) ||
				obj->object.parent_object_index != NONE)
			{
				b->active = FALSE;
			}
		}

		/* Lazily pick up dead active SPV3 bipeds once death-anim handoff condition completes. */
		object_iterator_new(&iter, _object_mask_biped, FLAG(_object_header_active_bit));
		while (object_iterator_next(&iter))
		{
			struct unit_datum const *unit = (struct unit_datum const *)object_try_and_get_and_verify_type(iter.index, _object_mask_biped);
			if (unit && TEST_FLAG(unit->object.damage_flags, _object_dead_bit) &&
				unit->object.parent_object_index == NONE &&
				!spv3_ragdoll_find_slot(iter.index) &&
				!spv3_ragdoll_was_evicted(iter.index) &&
				spv3_unit_ready_for_ragdoll(unit, cur_tick))
			{
				spv3_ragdoll_spawn_from_unit(iter.index);
			}
		}
	}

	if (spv3_world_physics_enabled)
	{
		for (i = 0; i < SPV3_LOOSE_PROP_MAX; i++)
		{
			struct spv3_loose_prop *prop = &spv3_loose_prop_pool[i];
			struct object_datum const *obj;

			if (!prop->active || !prop->is_item)
				continue;
			obj = object_try_and_get(prop->object_index);
			if (!obj || obj->definition_index != prop->definition_index ||
				TEST_FLAG(obj->object.flags, _object_outside_of_map_bit) ||
				obj->object.parent_object_index != NONE)
			{
				prop->active = FALSE;
			}
		}
		for (i = 0; i < SPV3_PLANT_MAX; i++)
		{
			struct spv3_swaying_plant *plant = &spv3_plant_pool[i];
			struct object_datum const *obj;

			if (!plant->active)
				continue;
			obj = object_try_and_get_and_verify_type(plant->object_index, _object_mask_scenery);
			if (!obj || obj->definition_index != plant->definition_index ||
				TEST_FLAG(obj->object.flags, _object_outside_of_map_bit))
				plant->active = FALSE;
		}
	}

	while (spv3_ragdoll_accum_sec >= SPV3_RAGDOLL_FIXED_DT)
	{
		spv3_ragdoll_accum_sec -= SPV3_RAGDOLL_FIXED_DT;
		if (rag_enabled)
		{
			for (i = 0; i < SPV3_RAGDOLL_MAX_ACTIVE; i++)
			{
				struct spv3_ragdoll_body *b = &spv3_ragdoll_pool[i];
				if (b->active)
				{
					spv3_ragdoll_solve_body(b, SPV3_RAGDOLL_FIXED_DT, grav_wu,
						spv3_ragdoll_engine_collide, &knock_speed);
				}
			}
		}

		if (spv3_world_physics_enabled)
		{
			for (i = 0; i < SPV3_LOOSE_PROP_MAX; i++)
			{
				if (spv3_loose_prop_pool[i].active && spv3_loose_prop_pool[i].is_item)
				{
					spv3_prop_solve_step_ex(&spv3_loose_prop_pool[i], SPV3_RAGDOLL_FIXED_DT, grav_wu,
						spv3_prop_engine_collide, NULL, spv3_prop_ground_collide);
				}
			}

			for (i = 0; i < SPV3_PLANT_MAX; i++)
			{
				if (spv3_plant_pool[i].active)
					spv3_plant_step_spring(&spv3_plant_pool[i], SPV3_RAGDOLL_FIXED_DT);
			}
		}
	}
}

void spv3_ragdoll_set_rendering(boolean rendering)
{
	spv3_ragdoll_rendering = rendering;
}

real_matrix4x3 *spv3_ragdoll_node_matrices(long object_index)
{
	boolean rag_enabled = FALSE;
	struct spv3_ragdoll_body *b;
	struct spv3_loose_prop *prop;
	struct spv3_swaying_plant *plant;

	if (!spv3_ragdoll_rendering || !spv3_physics_mode_active())
		return NULL;
	spv3_ragdoll_sync_config(&rag_enabled);
	if (rag_enabled)
	{
		b = spv3_ragdoll_find_slot(object_index);
		if (b && b->node_count > 0)
			return b->out_matrices;
	}
	if (spv3_world_physics_enabled)
	{
		prop = spv3_loose_prop_find_slot(object_index);
		if (prop && prop->is_item && prop->node_count > 0)
			return prop->out_matrices;
		plant = spv3_plant_find_slot(object_index);
		if (plant && plant->awake && plant->node_count > 0)
			return plant->out_matrices;
	}
	return NULL;
}

boolean spv3_ragdoll_adjust_bounding_sphere(
	long object_index,
	real_point3d *center,
	real *radius)
{
	boolean rag_enabled = FALSE;
	struct spv3_ragdoll_body *b;
	struct spv3_loose_prop *prop;
	struct spv3_swaying_plant *plant;

	if (!center || !radius || !spv3_physics_mode_active())
		return FALSE;
	spv3_ragdoll_sync_config(&rag_enabled);
	if (rag_enabled)
	{
		b = spv3_ragdoll_find_slot(object_index);
		if (b)
		{
			*center = b->bounds_center;
			if (b->bounds_radius > *radius)
				*radius = b->bounds_radius;
			return TRUE;
		}
	}
	if (spv3_world_physics_enabled)
	{
		prop = spv3_loose_prop_find_slot(object_index);
		if (prop && prop->is_item)
		{
			*center = prop->bounds_center;
			if (prop->bounds_radius > *radius)
				*radius = prop->bounds_radius;
			return TRUE;
		}
		plant = spv3_plant_find_slot(object_index);
		if (plant && plant->awake)
		{
			*center = plant->bounds_center;
			if (plant->bounds_radius > *radius)
				*radius = plant->bounds_radius;
			return TRUE;
		}
	}
	return FALSE;
}

short spv3_ragdoll_include_rendered_objects(
	long *result_indices,
	short current_count,
	short maximum_count,
	boolean (*unmarked)(long object_index),
	boolean (*mark)(long object_index))
{
	boolean rag_enabled = FALSE;
	long local_player_idx;
	long local_dead_unit = NONE;
	short i;

	if (!result_indices || !unmarked || !mark || current_count >= maximum_count)
		return current_count;
	if (!spv3_physics_mode_active())
		return current_count;
	spv3_ragdoll_sync_config(&rag_enabled);
	if (!rag_enabled)
		return current_count;

	local_player_idx = local_player_get_player_index(render.local_player_index);
	if (local_player_idx != NONE)
		local_dead_unit = player_get(local_player_idx)->dead_unit_index;

	for (i = 0; i < SPV3_RAGDOLL_MAX_ACTIVE && current_count < maximum_count; i++)
	{
		struct spv3_ragdoll_body const *b = &spv3_ragdoll_pool[i];
		struct object_datum const *obj;
		struct location loc;
		boolean visible = FALSE;

		if (!b->active || b->object_index == NONE)
			continue;
		obj = object_try_and_get_and_verify_type(b->object_index, _object_mask_biped);
		if (!obj || obj->definition_index != b->definition_index ||
			!TEST_FLAG(obj->object.damage_flags, _object_dead_bit) ||
			TEST_FLAG(obj->object.flags, _object_invisible_bit) ||
			TEST_FLAG(obj->object.flags, _object_outside_of_map_bit) ||
			obj->object.parent_object_index != NONE)
			continue;
		if (!unmarked(b->object_index))
			continue;
		if (!render_frustum_sphere_visible(&render.frustum, &b->bounds_center, MAX(b->bounds_radius, 0.5f)))
			continue;

		if (b->object_index == local_dead_unit || render.cluster_index == NONE)
		{
			visible = TRUE;
		}
		else
		{
			scenario_location_from_point(&loc, &b->bounds_center);
			if (loc.cluster_index == NONE)
			{
				visible = TRUE;
			}
			else
			{
				long rc;
				for (rc = 0; rc < render.rendered_cluster_count; rc++)
				{
					if (rendered_cluster_get(rc)->cluster_index == loc.cluster_index)
					{
						visible = TRUE;
						break;
					}
				}
			}
		}

		if (visible)
		{
			result_indices[current_count++] = b->object_index;
			mark(b->object_index);
		}
	}
	return current_count;
}
