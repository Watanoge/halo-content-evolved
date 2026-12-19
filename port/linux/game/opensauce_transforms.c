/*
OPENSAUCE_TRANSFORMS.C

OpenSauce actor variant transform runtime (avtc/avti/avto)
for OpenCE.
*/

#include "cseries.h"
#include "errors.h"

#include "ai/actor_definitions.h"
#include "ai/actors.h"
#include "ai/ai_script.h"
#include "cache/cache_files.h"
#include "cutscene/cinematics.h"
#include "math/real_math.h"
#include "memory/data.h"
#include "objects/objects.h"
#include "tag_files/tag_groups.h"
#include "units/units.h"

extern boolean tag_index_is_group(long tag_index, long group_tag);

#include "cache_file_formats.h"
#include "opensauce_transforms.h"

#include <ctype.h>
#include <string.h>

/* ---------- constants */

enum
{
	OS_TAG_GROUP_AVTC = 'avtc',
	OS_TAG_GROUP_AVTI = 'avti',
	OS_TAG_GROUP_AVTO = 'avto',
	OS_TAG_GROUP_ACTV = 'actv',

	OS_AVTC_LIST_OFFSET = 0x00,
	OS_AVTC_ENTRY_STRIDE = 0x34,
	OS_AVTC_ENTRY_ACTV_OFFSET = 0x00,
	OS_AVTC_ENTRY_TRANSFORMS_OFFSET = 0x10,

	OS_AVTC_TRANSFORM_STRIDE = 0x74,
	OS_AVTC_TRANSFORM_NAME_OFFSET = 0x04,
	OS_AVTC_TRANSFORM_AVTO_OFFSET = 0x34,
	OS_AVTC_TRANSFORM_AVTI_OFFSET = 0x48,

	OS_AVTI_TARGETS_OFFSET = 0x00,
	OS_AVTI_TARGET_ACTV_OFFSET = 0x34,
	OS_AVTI_TARGET_MIN_STRIDE = 0x4C,
	OS_AVTI_TARGET_MAX_STRIDE = 0x180,

	OS_MAX_TRANSFORM_RULES = 256,
	OS_MAX_ACTIVE_TRANSFORMS = 64,
	OS_MAX_STUCK_WATCH = 64,
	OS_TRANSFORM_STUCK_MAX_TICKS = 600
};

/* ---------- structures */

struct os_transform_rule
{
	long source_actv_index;
	char transform_name[32];
	char target_name[32];
	long target_actv_index;
};

struct os_pending_transform
{
	boolean active;
	long unit_index;
	long actor_index;
	long target_actv_index;
	short delay_ticks;
	short elapsed_ticks;
};

struct os_stuck_unit_watch
{
	boolean active;
	long unit_index;
	short stuck_ticks;
};

/* ---------- globals */

static struct os_transform_rule os_transform_rules[OS_MAX_TRANSFORM_RULES];
static long os_transform_rule_count = 0;

static struct os_pending_transform os_pending_transforms[OS_MAX_ACTIVE_TRANSFORMS];
static struct os_stuck_unit_watch os_stuck_watch[OS_MAX_STUCK_WATCH];

/* ---------- private helpers */

static int os_tr_stricmp(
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

static boolean os_tr_cache_slice(
	byte const *tag_cache,
	unsigned long loaded_bytes,
	unsigned long address,
	unsigned long size,
	byte const **out_ptr)
{
	unsigned long rel;

	if (!tag_cache || address < CUSTOM_EDITION_TAG_CACHE_ADDRESS)
		return FALSE;
	rel = address - CUSTOM_EDITION_TAG_CACHE_ADDRESS;
	if (rel > loaded_bytes || size > loaded_bytes - rel)
		return FALSE;
	*out_ptr = tag_cache + rel;
	return TRUE;
}

static boolean os_tr_variant_matches(
	long a,
	long b)
{
	if (a == NONE || b == NONE)
		return FALSE;
	return a == b || (a & 0xFFFFL) == (b & 0xFFFFL);
}

static unsigned long os_tr_detect_avti_stride(
	byte const *tag_cache,
	unsigned long loaded_bytes,
	unsigned long target_addr,
	unsigned long target_count)
{
	unsigned long stride;

	if (target_count <= 1)
		return OS_AVTI_TARGET_MIN_STRIDE;

	for (stride = OS_AVTI_TARGET_MIN_STRIDE; stride <= OS_AVTI_TARGET_MAX_STRIDE; stride += 4UL)
	{
		byte const *targets = NULL;
		unsigned long ti;
		boolean match = TRUE;

		if (!os_tr_cache_slice(tag_cache, loaded_bytes, target_addr, target_count * stride, &targets))
			break;

		for (ti = 0; ti < target_count; ti++)
		{
			byte const *elem = targets + ti * stride;
			unsigned long group = 0;

			memcpy(&group, elem + OS_AVTI_TARGET_ACTV_OFFSET, 4);
			if (group != OS_TAG_GROUP_ACTV)
			{
				match = FALSE;
				break;
			}
			if (elem[0] != '\0' && (unsigned char)elem[0] < 0x20U)
			{
				match = FALSE;
				break;
			}
		}
		if (match)
			return stride;
	}

	return 0;
}

static struct os_transform_rule const *os_tr_find_rule(
	long source_actv_index,
	char const *transform_name,
	char const *target_name)
{
	long i;

	for (i = 0; i < os_transform_rule_count; i++)
	{
		struct os_transform_rule const *rule = &os_transform_rules[i];

		if (!os_tr_variant_matches(rule->source_actv_index, source_actv_index))
			continue;
		if (transform_name && transform_name[0] && os_tr_stricmp(rule->transform_name, transform_name) != 0)
			continue;
		if (target_name && target_name[0] && os_tr_stricmp(rule->target_name, target_name) != 0)
			continue;
		return rule;
	}
	return NULL;
}

static long os_tr_find_actor_for_unit(
	long unit_index)
{
	struct unit_datum const *unit = unit_try_and_get(unit_index);
	struct data_iterator iter;
	struct actor_datum const *actor;

	if (!unit)
		return NONE;
	if (unit->unit.actor_index != NONE && actor_try_and_get(unit->unit.actor_index) != NULL)
		return unit->unit.actor_index;
	if (!actor_data || !actor_data->valid)
		return NONE;

	data_iterator_new(&iter, actor_data);
	while ((actor = (struct actor_datum const *)data_iterator_next(&iter)) != NULL)
	{
		if (actor->meta.unit_index == unit_index)
			return iter.datum_index;
	}
	return NONE;
}

static void os_tr_execute_swap(
	struct os_pending_transform *slot)
{
	struct unit_datum *old_unit = unit_try_and_get(slot->unit_index);
	struct actor_datum *old_actor = actor_try_and_get(slot->actor_index);
	struct actor_variant_definition const *target_actv;
	struct actor_definition const *target_actor_def;
	struct object_placement_data placement;
	long encounter_index;
	short squad_index;
	short team_index;
	short initial_state;
	short default_state;
	short command_list_index;
	char noncombat_sequence_id;
	long new_unit;
	long new_actor;

	if (!old_unit || !old_actor || old_actor->meta.erase_next_tick ||
		TEST_FLAG(old_unit->object.damage_flags, _object_dead_bit))
		return;
	if (old_actor->meta.unit_index != slot->unit_index)
		return;

	if (!tag_index_is_group(slot->target_actv_index, OS_TAG_GROUP_ACTV))
		return;
	target_actv = (struct actor_variant_definition const *)tag_get(
		OS_TAG_GROUP_ACTV, slot->target_actv_index);
	if (!target_actv ||
		target_actv->unit_reference.index == NONE ||
		!tag_index_is_group(target_actv->unit_reference.index, 'bipd') ||
		target_actv->actor_reference.index == NONE ||
		!tag_index_is_group(target_actv->actor_reference.index, ACTOR_DEFINITION_TAG))
	{
		return;
	}
	target_actor_def = (struct actor_definition const *)tag_get(
		ACTOR_DEFINITION_TAG, target_actv->actor_reference.index);
	if (!target_actor_def || TEST_FLAG(target_actor_def->flags, _actor_definition_swarm_actor_bit))
		return;

	encounter_index = old_actor->meta.encounter_index;
	squad_index = old_actor->meta.squad_index;
	team_index = old_actor->meta.team_index;
	initial_state = old_actor->state.initial_state;
	default_state = old_actor->state.default_state;
	command_list_index = old_actor->state.command_list_index;
	noncombat_sequence_id = old_actor->state.noncombat_sequence_id;

	object_placement_data_new(&placement, target_actv->unit_reference.index, NONE);
	object_get_origin(slot->unit_index, &placement.position);
	object_get_orientation(slot->unit_index, &placement.forward, &placement.up);
	if (old_unit->object.parent_object_index != NONE)
	{
		placement.translational_velocity.i = 0.0f;
		placement.translational_velocity.j = 0.0f;
		placement.translational_velocity.k = 0.0f;
	}
	else
	{
		placement.translational_velocity = old_unit->object.translational_velocity;
	}
	placement.owner_team_index = team_index;

	new_unit = object_new(&placement);
	if (new_unit == NONE)
		return;

	actor_customize_unit(slot->target_actv_index, new_unit);
	actor_delete(slot->actor_index, FALSE);
	object_delete_immediately(slot->unit_index);

	new_actor = actor_create_for_unit(
		FALSE,
		new_unit,
		slot->target_actv_index,
		encounter_index,
		squad_index,
		TRUE,
		NONE,
		FALSE,
		initial_state,
		default_state,
		command_list_index,
		(short)noncombat_sequence_id);
	if (new_actor != NONE)
		actor_set_team(new_actor, team_index);
	else
		object_delete_immediately(new_unit);
}

/* ---------- public code */

boolean opensauce_transform_fix_should_release(
	long stuck_ticks,
	long max_ticks)
{
	return stuck_ticks >= max_ticks;
}

static void os_tr_release_unit_invincibility(
	struct unit_datum *unit)
{
	if (!unit)
		return;
	SET_FLAG(unit->object.damage_flags, _object_cannot_take_damage_bit, FALSE);
	SET_FLAG(unit->unit.flags, _unit_impervious_bit, FALSE);
	SET_FLAG(unit->unit.flags, _unit_suspended_bit, FALSE);
}

void opensauce_transforms_reset_runtime(
	void)
{
	memset(os_pending_transforms, 0, sizeof(os_pending_transforms));
	memset(os_stuck_watch, 0, sizeof(os_stuck_watch));
}

void opensauce_transforms_dispose(
	void)
{
	os_transform_rule_count = 0;
	memset(os_transform_rules, 0, sizeof(os_transform_rules));
	opensauce_transforms_reset_runtime();
}

void opensauce_transforms_on_load(
	byte const *tag_cache,
	unsigned long loaded_bytes)
{
	long tag_count = 0;
	unsigned long instances_addr = 0;
	byte const *instances = NULL;
	long tag_i;

	opensauce_transforms_dispose();
	if (!tag_cache || loaded_bytes < 0x28UL)
		return;
	memcpy(&instances_addr, tag_cache + 0x00, 4);
	memcpy(&tag_count, tag_cache + 0x0C, 4);
	if (tag_count <= 0 || tag_count > 65535)
		return;
	if (!os_tr_cache_slice(tag_cache, loaded_bytes, instances_addr, (unsigned long)tag_count * 0x20UL, &instances))
		return;

	for (tag_i = 0; tag_i < tag_count; tag_i++)
	{
		byte const *entry = instances + (unsigned long)tag_i * 0x20UL;
		unsigned long group_tag = 0;
		unsigned long avtc_addr = 0;
		byte const *avtc = NULL;
		unsigned long av_count = 0;
		unsigned long av_addr = 0;
		byte const *av_entries = NULL;
		unsigned long ai;

		memcpy(&group_tag, entry + 0x00, 4);
		if (group_tag != OS_TAG_GROUP_AVTC)
			continue;
		memcpy(&avtc_addr, entry + 0x14, 4);
		if (!os_tr_cache_slice(tag_cache, loaded_bytes, avtc_addr, 0x24UL, &avtc))
			continue;

		memcpy(&av_count, avtc + OS_AVTC_LIST_OFFSET, 4);
		memcpy(&av_addr, avtc + OS_AVTC_LIST_OFFSET + 4U, 4);
		if (av_count == 0 || av_count > 512UL ||
			!os_tr_cache_slice(tag_cache, loaded_bytes, av_addr, av_count * OS_AVTC_ENTRY_STRIDE, &av_entries))
		{
			continue;
		}

		for (ai = 0; ai < av_count; ai++)
		{
			byte const *av = av_entries + ai * OS_AVTC_ENTRY_STRIDE;
			unsigned long src_group = 0;
			long src_actv = NONE;
			unsigned long tr_count = 0;
			unsigned long tr_addr = 0;
			byte const *trs = NULL;
			unsigned long ti;

			memcpy(&src_group, av + OS_AVTC_ENTRY_ACTV_OFFSET, 4);
			memcpy(&src_actv, av + OS_AVTC_ENTRY_ACTV_OFFSET + 0x0C, 4);
			if (src_actv == NONE || (src_group != 0 && src_group != OS_TAG_GROUP_ACTV))
				continue;

			memcpy(&tr_count, av + OS_AVTC_ENTRY_TRANSFORMS_OFFSET, 4);
			memcpy(&tr_addr, av + OS_AVTC_ENTRY_TRANSFORMS_OFFSET + 4U, 4);
			if (tr_count == 0 || tr_count > 256UL ||
				!os_tr_cache_slice(tag_cache, loaded_bytes, tr_addr, tr_count * OS_AVTC_TRANSFORM_STRIDE, &trs))
			{
				continue;
			}

			for (ti = 0; ti < tr_count; ti++)
			{
				byte const *tr = trs + ti * OS_AVTC_TRANSFORM_STRIDE;
				unsigned long avti_group = 0;
				long avti_datum = NONE;
				unsigned long avti_idx;
				byte const *avti_entry;
				unsigned long g = 0;
				unsigned long avti_addr = 0;
				byte const *avti = NULL;
				unsigned long tgt_count = 0;
				unsigned long tgt_addr = 0;
				unsigned long tgt_stride;
				byte const *tgts = NULL;
				unsigned long ki;

				memcpy(&avti_group, tr + OS_AVTC_TRANSFORM_AVTI_OFFSET, 4);
				memcpy(&avti_datum, tr + OS_AVTC_TRANSFORM_AVTI_OFFSET + 0x0C, 4);
				if (avti_datum == NONE || (avti_group != 0 && avti_group != OS_TAG_GROUP_AVTI))
					continue;
				avti_idx = (unsigned long)avti_datum & 0xFFFFUL;
				if (avti_idx >= (unsigned long)tag_count)
					continue;

				avti_entry = instances + avti_idx * 0x20UL;
				memcpy(&g, avti_entry + 0x00, 4);
				memcpy(&avti_addr, avti_entry + 0x14, 4);
				if (g != OS_TAG_GROUP_AVTI ||
					!os_tr_cache_slice(tag_cache, loaded_bytes, avti_addr, 0x24UL, &avti))
				{
					continue;
				}

				memcpy(&tgt_count, avti + OS_AVTI_TARGETS_OFFSET, 4);
				memcpy(&tgt_addr, avti + OS_AVTI_TARGETS_OFFSET + 4U, 4);
				if (tgt_count == 0 || tgt_count > 64UL)
					continue;
				tgt_stride = os_tr_detect_avti_stride(tag_cache, loaded_bytes, tgt_addr, tgt_count);
				if (tgt_stride == 0 ||
					!os_tr_cache_slice(tag_cache, loaded_bytes, tgt_addr, tgt_count * tgt_stride, &tgts))
				{
					continue;
				}

				for (ki = 0; ki < tgt_count && os_transform_rule_count < OS_MAX_TRANSFORM_RULES; ki++)
				{
					byte const *tgt = tgts + ki * tgt_stride;
					unsigned long t_group = 0;
					long t_actv = NONE;
					struct os_transform_rule *rule;

					memcpy(&t_group, tgt + OS_AVTI_TARGET_ACTV_OFFSET, 4);
					memcpy(&t_actv, tgt + OS_AVTI_TARGET_ACTV_OFFSET + 0x0C, 4);
					if (t_actv == NONE || t_actv == 0 || t_group != OS_TAG_GROUP_ACTV)
						continue;

					rule = &os_transform_rules[os_transform_rule_count++];
					rule->source_actv_index = src_actv;
					memcpy(rule->transform_name, tr + OS_AVTC_TRANSFORM_NAME_OFFSET, 31);
					rule->transform_name[31] = '\0';
					memcpy(rule->target_name, tgt, 31);
					rule->target_name[31] = '\0';
					rule->target_actv_index = t_actv;
				}
			}
		}
	}
}

static boolean os_tr_unit_def_is_transformable(
	long unit_def_index)
{
	long i;

	if (unit_def_index == NONE)
		return FALSE;
	for (i = 0; i < os_transform_rule_count; i++)
	{
		struct actor_variant_definition const *src;
		struct actor_variant_definition const *tgt;

		if (os_transform_rules[i].source_actv_index != NONE &&
			tag_index_is_group(os_transform_rules[i].source_actv_index, OS_TAG_GROUP_ACTV))
		{
			src = (struct actor_variant_definition const *)tag_get(
				OS_TAG_GROUP_ACTV, os_transform_rules[i].source_actv_index);
			if (src && src->unit_reference.index == unit_def_index)
				return TRUE;
		}
		if (os_transform_rules[i].target_actv_index != NONE &&
			tag_index_is_group(os_transform_rules[i].target_actv_index, OS_TAG_GROUP_ACTV))
		{
			tgt = (struct actor_variant_definition const *)tag_get(
				OS_TAG_GROUP_ACTV, os_transform_rules[i].target_actv_index);
			if (tgt && tgt->unit_reference.index == unit_def_index)
				return TRUE;
		}
	}
	return FALSE;
}

void opensauce_transforms_update(
	void)
{
	long i;
	struct object_iterator oiter;

	for (i = 0; i < OS_MAX_ACTIVE_TRANSFORMS; i++)
	{
		struct os_pending_transform *slot = &os_pending_transforms[i];

		if (!slot->active)
			continue;
		slot->elapsed_ticks++;
		if (opensauce_transform_fix_should_release(slot->elapsed_ticks, OS_TRANSFORM_STUCK_MAX_TICKS))
		{
			struct unit_datum *u = unit_try_and_get(slot->unit_index);
			if (u)
			{
				os_tr_release_unit_invincibility(u);
				error(_error_silent, "transform fix: released stuck pending unit 0x%lx", (unsigned long)slot->unit_index);
			}
			slot->active = FALSE;
			slot->unit_index = NONE;
			slot->actor_index = NONE;
			slot->target_actv_index = NONE;
			continue;
		}
		if (slot->delay_ticks > 0)
		{
			slot->delay_ticks--;
			if (slot->delay_ticks > 0)
				continue;
		}
		os_tr_execute_swap(slot);
		if (slot->unit_index != NONE)
		{
			struct unit_datum *u = unit_try_and_get(slot->unit_index);
			if (u && !TEST_FLAG(u->object.damage_flags, _object_dead_bit) &&
				(TEST_FLAG(u->object.damage_flags, _object_cannot_take_damage_bit) ||
					TEST_FLAG(u->unit.flags, _unit_impervious_bit)))
			{
				struct actor_datum const *act = u->unit.actor_index != NONE ?
					actor_try_and_get(u->unit.actor_index) : NULL;
				if (!act || act->meta.erase_next_tick || act->meta.unit_index != slot->unit_index)
					os_tr_release_unit_invincibility(u);
			}
		}
		slot->active = FALSE;
		slot->unit_index = NONE;
		slot->actor_index = NONE;
		slot->target_actv_index = NONE;
	}

	if (os_transform_rule_count <= 0 || cinematic_in_progress())
		return;

	for (i = 0; i < OS_MAX_STUCK_WATCH; i++)
	{
		if (os_stuck_watch[i].active)
		{
			struct unit_datum *u = unit_try_and_get(os_stuck_watch[i].unit_index);
			boolean still_stuck;

			if (!u || TEST_FLAG(u->object.damage_flags, _object_dead_bit) ||
				u->unit.player_index != NONE || u->object.parent_object_index != NONE ||
				!os_tr_unit_def_is_transformable(u->definition_index))
			{
				os_stuck_watch[i].active = FALSE;
				continue;
			}
			still_stuck = (TEST_FLAG(u->object.damage_flags, _object_cannot_take_damage_bit) ||
				TEST_FLAG(u->unit.flags, _unit_impervious_bit)) &&
				(TEST_FLAG(u->unit.flags, _unit_suspended_bit) ||
					u->unit.actor_index == NONE ||
					actor_try_and_get(u->unit.actor_index) == NULL);
			if (!still_stuck)
			{
				os_stuck_watch[i].active = FALSE;
				continue;
			}
			os_stuck_watch[i].stuck_ticks++;
			if (opensauce_transform_fix_should_release(os_stuck_watch[i].stuck_ticks, OS_TRANSFORM_STUCK_MAX_TICKS))
			{
				os_tr_release_unit_invincibility(u);
				error(_error_silent, "transform fix: unit lost AI/suspended >20s; restored vulnerability (0x%lx)",
					(unsigned long)os_stuck_watch[i].unit_index);
				os_stuck_watch[i].active = FALSE;
			}
		}
	}

	object_iterator_new(&oiter, _object_mask_biped, 0);
	while (object_iterator_next(&oiter))
	{
		struct unit_datum const *u = (struct unit_datum const *)object_try_and_get_and_verify_type(
			oiter.index, _object_mask_biped);
		boolean suspect;
		long free_slot = NONE;
		boolean tracked = FALSE;

		if (!u || u->unit.player_index != NONE || u->object.parent_object_index != NONE ||
			TEST_FLAG(u->object.damage_flags, _object_dead_bit) ||
			!os_tr_unit_def_is_transformable(u->definition_index))
			continue;
		suspect = (TEST_FLAG(u->object.damage_flags, _object_cannot_take_damage_bit) ||
			TEST_FLAG(u->unit.flags, _unit_impervious_bit)) &&
			(TEST_FLAG(u->unit.flags, _unit_suspended_bit) ||
				u->unit.actor_index == NONE ||
				actor_try_and_get(u->unit.actor_index) == NULL);
		if (!suspect)
			continue;
		for (i = 0; i < OS_MAX_STUCK_WATCH; i++)
		{
			if (os_stuck_watch[i].active && os_stuck_watch[i].unit_index == oiter.index)
			{
				tracked = TRUE;
				break;
			}
			if (!os_stuck_watch[i].active && free_slot == NONE)
				free_slot = i;
		}
		if (!tracked && free_slot != NONE)
		{
			os_stuck_watch[free_slot].active = TRUE;
			os_stuck_watch[free_slot].unit_index = oiter.index;
			os_stuck_watch[free_slot].stuck_ticks = 1;
		}
	}
}

boolean opensauce_transforms_transform_actor(
	long unit_index,
	char const *transform_name,
	char const *target_name)
{
	long actor_index;
	struct actor_datum const *actor;
	struct os_transform_rule const *rule;
	long i;
	long free_slot = NONE;

	if (os_transform_rule_count == 0 || unit_index == NONE)
		return FALSE;
	actor_index = os_tr_find_actor_for_unit(unit_index);
	if (actor_index == NONE)
		return FALSE;
	actor = actor_try_and_get(actor_index);
	if (!actor || actor->meta.erase_next_tick)
		return FALSE;

	rule = os_tr_find_rule(actor->meta.variant_definition_index, transform_name, target_name);
	if (!rule || rule->target_actv_index == NONE)
		return FALSE;

	for (i = 0; i < OS_MAX_ACTIVE_TRANSFORMS; i++)
	{
		if (os_pending_transforms[i].active)
		{
			if (os_pending_transforms[i].unit_index == unit_index)
				return TRUE;
		}
		else if (free_slot == NONE)
		{
			free_slot = i;
		}
	}
	if (free_slot == NONE)
		return FALSE;

	os_pending_transforms[free_slot].active = TRUE;
	os_pending_transforms[free_slot].unit_index = unit_index;
	os_pending_transforms[free_slot].actor_index = actor_index;
	os_pending_transforms[free_slot].target_actv_index = rule->target_actv_index;
	os_pending_transforms[free_slot].delay_ticks = 1;
	os_pending_transforms[free_slot].elapsed_ticks = 0;
	return TRUE;
}

boolean opensauce_transforms_transform_actors(
	long ai_index,
	char const *transform_name,
	char const *target_name)
{
	struct ai_script_actor_reference_iterator iter;
	struct actor_datum *actor;
	boolean any = FALSE;

	if (os_transform_rule_count == 0)
		return FALSE;
	ai_index_actor_iterator_new(ai_index, &iter);
	while ((actor = ai_index_actor_iterator_next(&iter)) != NULL)
	{
		if (actor->meta.unit_index != NONE &&
			opensauce_transforms_transform_actor(actor->meta.unit_index, transform_name, target_name))
		{
			any = TRUE;
		}
	}
	return any;
}

boolean opensauce_transforms_transform_actors_by_type(
	long ai_index,
	long source_variant_index,
	char const *transform_name,
	char const *target_name)
{
	struct ai_script_actor_reference_iterator iter;
	struct actor_datum *actor;
	boolean any = FALSE;

	if (os_transform_rule_count == 0 || source_variant_index == NONE)
		return FALSE;
	ai_index_actor_iterator_new(ai_index, &iter);
	while ((actor = ai_index_actor_iterator_next(&iter)) != NULL)
	{
		if (actor->meta.unit_index != NONE &&
			os_tr_variant_matches(actor->meta.variant_definition_index, source_variant_index) &&
			opensauce_transforms_transform_actor(actor->meta.unit_index, transform_name, target_name))
		{
			any = TRUE;
		}
	}
	return any;
}

boolean opensauce_transforms_actor_is_transforming(
	long unit_index)
{
	long i;

	if (unit_index == NONE)
		return FALSE;
	for (i = 0; i < OS_MAX_ACTIVE_TRANSFORMS; i++)
	{
		if (os_pending_transforms[i].active && os_pending_transforms[i].unit_index == unit_index)
			return TRUE;
	}
	return FALSE;
}
