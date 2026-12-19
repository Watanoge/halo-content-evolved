/*
OPENSAUCE_BSP_SETS.C

OpenSauce scenario BSP modifier lightmap & sky set switching
for OpenCE.
*/

#include "cseries.h"
#include "errors.h"

#include "bitmaps/bitmap_group.h"
#include "cache/cache_files.h"
#include "memory/data.h"
#include "scenario/scenario.h"
#include "structures/structure_bsp_definitions.h"
#include "tag_files/tag_groups.h"

#include "cache_file_formats.h"
#include "opensauce_bsp_sets.h"

#include <ctype.h>
#include <string.h>

extern struct data_array *cached_object_render_states;
extern boolean tag_index_is_group(long tag_index, long group_tag);

/* ---------- constants */

enum
{
	OS_TAG_GROUP_SCNR = 'scnr',
	OS_TAG_GROUP_BITM = 'bitm',
	OS_TAG_GROUP_SKY = 'sky ',

	OS_SCNR_BSP_MODIFIERS_OFFSET = 0x508,
	OS_BSP_MODIFIER_STRIDE = 0x40,
	OS_BSP_MOD_BSP_INDEX_OFFSET = 0x02,
	OS_BSP_MOD_LIGHTMAP_SETS_OFFSET = 0x04,
	OS_BSP_MOD_SKY_SETS_OFFSET = 0x10,

	OS_LIGHTMAP_SET_STRIDE = 0x7C,
	OS_LIGHTMAP_SET_REF_OFFSET = 0x24,

	OS_SKY_SET_STRIDE = 0x2C,
	OS_SKY_SET_SKIES_OFFSET = 0x20,
	OS_SKY_SET_SKY_ENTRY_STRIDE = 0x14,
	OS_SKY_SET_SKY_INDEX_OFFSET = 0x02,
	OS_SKY_SET_SKY_REF_OFFSET = 0x04,

	OS_MAX_BSPS = 16,
	OS_MAX_LIGHTMAP_SETS = 32,
	OS_MAX_SKY_SETS = 32,
	OS_MAX_SKY_SET_ENTRIES = 16,
};

/* ---------- structures */

struct os_lightmap_set
{
	char name[32];
	long bitm_tag_index;
};

struct os_sky_set_entry
{
	short sky_index;
	long sky_tag_index;
};

struct os_sky_set
{
	char name[32];
	long entry_count;
	struct os_sky_set_entry entries[OS_MAX_SKY_SET_ENTRIES];
};

struct os_bsp_modifier_state
{
	boolean present;
	boolean original_lightmap_saved;
	long original_lightmap_index;
	long active_lightmap_set_index;
	long active_lightmap_tag_index;
	long active_sky_set_index;
	long lightmap_set_count;
	struct os_lightmap_set lightmap_sets[OS_MAX_LIGHTMAP_SETS];
	long sky_set_count;
	struct os_sky_set sky_sets[OS_MAX_SKY_SETS];
};

/* ---------- globals */

static struct os_bsp_modifier_state os_bsp_modifiers[OS_MAX_BSPS];

/* ---------- private helpers */

static int os_bsp_stricmp(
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

static boolean os_bsp_cache_slice(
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

static void os_bsp_flush_render_states(
	void)
{
	if (cached_object_render_states && cached_object_render_states->valid)
		data_delete_all(cached_object_render_states);
}

static void os_bsp_apply_lightmap_tag(
	long bitm_tag_index)
{
	struct structure_bsp *bsp = global_structure_bsp_get();

	if (!bsp)
		return;
	if (bitm_tag_index == NONE || tag_index_is_group(bitm_tag_index, BITMAP_GROUP_TAG))
	{
		bsp->lightmap_group.index = bitm_tag_index;
		os_bsp_flush_render_states();
	}
}

/* ---------- public code */

void opensauce_bsp_sets_dispose(
	void)
{
	long i;

	memset(os_bsp_modifiers, 0, sizeof(os_bsp_modifiers));
	for (i = 0; i < OS_MAX_BSPS; i++)
	{
		os_bsp_modifiers[i].original_lightmap_index = NONE;
		os_bsp_modifiers[i].active_lightmap_set_index = NONE;
		os_bsp_modifiers[i].active_lightmap_tag_index = NONE;
		os_bsp_modifiers[i].active_sky_set_index = NONE;
	}
}

void opensauce_bsp_sets_reset_runtime(
	void)
{
	short cur_bsp = global_structure_bsp_index_get();
	long i;

	for (i = 0; i < OS_MAX_BSPS; i++)
	{
		struct os_bsp_modifier_state *state = &os_bsp_modifiers[i];

		if (!state->present)
			continue;
		state->active_lightmap_set_index = NONE;
		state->active_sky_set_index = NONE;
		state->active_lightmap_tag_index = NONE;
		if (i == cur_bsp && state->original_lightmap_saved && global_structure_bsp_get() != NULL)
			os_bsp_apply_lightmap_tag(state->original_lightmap_index);
	}
}

void opensauce_bsp_sets_on_load(
	byte const *tag_cache,
	unsigned long loaded_bytes)
{
	long tag_count = 0;
	unsigned long instances_addr = 0;
	byte const *instances = NULL;
	long tag_i;

	opensauce_bsp_sets_dispose();
	if (!tag_cache || loaded_bytes < 0x28UL)
		return;
	memcpy(&instances_addr, tag_cache + 0x00, 4);
	memcpy(&tag_count, tag_cache + 0x0C, 4);
	if (tag_count <= 0 || tag_count > 65535)
		return;
	if (!os_bsp_cache_slice(tag_cache, loaded_bytes, instances_addr, (unsigned long)tag_count * 0x20UL, &instances))
		return;

	for (tag_i = 0; tag_i < tag_count; tag_i++)
	{
		byte const *entry = instances + (unsigned long)tag_i * 0x20UL;
		unsigned long group_tag = 0;
		unsigned long scnr_addr = 0;
		byte const *scnr = NULL;
		unsigned long mod_count = 0;
		unsigned long mod_addr = 0;
		byte const *mods = NULL;
		unsigned long mi;

		memcpy(&group_tag, entry + 0x00, 4);
		if (group_tag != OS_TAG_GROUP_SCNR)
			continue;
		memcpy(&scnr_addr, entry + 0x14, 4);
		if (!os_bsp_cache_slice(tag_cache, loaded_bytes, scnr_addr, 0x514UL, &scnr))
			break;

		memcpy(&mod_count, scnr + OS_SCNR_BSP_MODIFIERS_OFFSET, 4);
		memcpy(&mod_addr, scnr + OS_SCNR_BSP_MODIFIERS_OFFSET + 4U, 4);
		if (mod_count == 0 || mod_count > OS_MAX_BSPS)
			break;
		if (!os_bsp_cache_slice(tag_cache, loaded_bytes, mod_addr, mod_count * OS_BSP_MODIFIER_STRIDE, &mods))
			break;

		for (mi = 0; mi < mod_count; mi++)
		{
			byte const *mod = mods + mi * OS_BSP_MODIFIER_STRIDE;
			short bsp_index = NONE;
			struct os_bsp_modifier_state *dst;
			unsigned long lm_count = 0;
			unsigned long lm_addr = 0;
			byte const *lms = NULL;
			unsigned long ss_count = 0;
			unsigned long ss_addr = 0;
			byte const *sss = NULL;
			unsigned long li;
			unsigned long si;

			memcpy(&bsp_index, mod + OS_BSP_MOD_BSP_INDEX_OFFSET, 2);
			if (bsp_index < 0 || bsp_index >= OS_MAX_BSPS)
				continue;

			dst = &os_bsp_modifiers[bsp_index];
			dst->present = TRUE;

			memcpy(&lm_count, mod + OS_BSP_MOD_LIGHTMAP_SETS_OFFSET, 4);
			memcpy(&lm_addr, mod + OS_BSP_MOD_LIGHTMAP_SETS_OFFSET + 4U, 4);
			if (lm_count > 0 && lm_count <= 256 &&
				os_bsp_cache_slice(tag_cache, loaded_bytes, lm_addr, lm_count * OS_LIGHTMAP_SET_STRIDE, &lms))
			{
				for (li = 0; li < lm_count && dst->lightmap_set_count < OS_MAX_LIGHTMAP_SETS; li++)
				{
					byte const *lm = lms + li * OS_LIGHTMAP_SET_STRIDE;
					unsigned long ref_group = 0;
					long ref_index = NONE;
					struct os_lightmap_set *lset;

					memcpy(&ref_group, lm + OS_LIGHTMAP_SET_REF_OFFSET, 4);
					memcpy(&ref_index, lm + OS_LIGHTMAP_SET_REF_OFFSET + 0x0C, 4);
					if (lm[0] && (!ref_group || ref_group == OS_TAG_GROUP_BITM))
					{
						lset = &dst->lightmap_sets[dst->lightmap_set_count++];
						memcpy(lset->name, lm, 31);
						lset->name[31] = '\0';
						lset->bitm_tag_index = ref_index;
					}
				}
			}

			memcpy(&ss_count, mod + OS_BSP_MOD_SKY_SETS_OFFSET, 4);
			memcpy(&ss_addr, mod + OS_BSP_MOD_SKY_SETS_OFFSET + 4U, 4);
			if (ss_count > 0 && ss_count <= 256 &&
				os_bsp_cache_slice(tag_cache, loaded_bytes, ss_addr, ss_count * OS_SKY_SET_STRIDE, &sss))
			{
				for (si = 0; si < ss_count && dst->sky_set_count < OS_MAX_SKY_SETS; si++)
				{
					byte const *ss = sss + si * OS_SKY_SET_STRIDE;
					unsigned long skies_count = 0;
					unsigned long skies_addr = 0;
					byte const *skies = NULL;
					struct os_sky_set *sset;
					unsigned long ki;

					if (!ss[0])
						continue;
					sset = &dst->sky_sets[dst->sky_set_count++];
					memcpy(sset->name, ss, 31);
					sset->name[31] = '\0';
					sset->entry_count = 0;

					memcpy(&skies_count, ss + OS_SKY_SET_SKIES_OFFSET, 4);
					memcpy(&skies_addr, ss + OS_SKY_SET_SKIES_OFFSET + 4U, 4);
					if (skies_count > 0 && skies_count <= 64 &&
						os_bsp_cache_slice(tag_cache, loaded_bytes, skies_addr, skies_count * OS_SKY_SET_SKY_ENTRY_STRIDE, &skies))
					{
						for (ki = 0; ki < skies_count && sset->entry_count < OS_MAX_SKY_SET_ENTRIES; ki++)
						{
							byte const *se = skies + ki * OS_SKY_SET_SKY_ENTRY_STRIDE;
							short sky_index = NONE;
							unsigned long s_group = 0;
							long s_tag = NONE;

							memcpy(&sky_index, se + OS_SKY_SET_SKY_INDEX_OFFSET, 2);
							memcpy(&s_group, se + OS_SKY_SET_SKY_REF_OFFSET, 4);
							memcpy(&s_tag, se + OS_SKY_SET_SKY_REF_OFFSET + 0x0C, 4);
							if (sky_index >= 0 && (!s_group || s_group == OS_TAG_GROUP_SKY))
							{
								sset->entries[sset->entry_count].sky_index = sky_index;
								sset->entries[sset->entry_count].sky_tag_index = s_tag;
								sset->entry_count++;
							}
						}
					}
				}
			}
		}
		break;
	}
}

void opensauce_bsp_sets_apply_bsp(
	short bsp_index)
{
	struct os_bsp_modifier_state *state;
	struct structure_bsp *bsp;

	if (bsp_index < 0 || bsp_index >= OS_MAX_BSPS)
		return;
	state = &os_bsp_modifiers[bsp_index];
	if (!state->present)
		return;
	bsp = global_structure_bsp_get();
	if (!bsp)
		return;

	if (!state->original_lightmap_saved)
	{
		state->original_lightmap_saved = TRUE;
		state->original_lightmap_index = bsp->lightmap_group.index;
	}
	if (state->active_lightmap_tag_index != NONE)
		os_bsp_apply_lightmap_tag(state->active_lightmap_tag_index);
}

static boolean os_bsp_apply_lightmap_index(
	short bsp_index,
	long set_index)
{
	struct os_bsp_modifier_state *state;
	long target_tag;

	if (bsp_index < 0 || bsp_index >= OS_MAX_BSPS)
		return FALSE;
	state = &os_bsp_modifiers[bsp_index];
	if (!state->present)
		return FALSE;

	if (set_index < 0)
	{
		state->active_lightmap_set_index = NONE;
		state->active_lightmap_tag_index = NONE;
		if (bsp_index == global_structure_bsp_index_get() && state->original_lightmap_saved)
			os_bsp_apply_lightmap_tag(state->original_lightmap_index);
		return TRUE;
	}
	if (set_index >= state->lightmap_set_count)
		return FALSE;
	target_tag = state->lightmap_sets[set_index].bitm_tag_index;
	if (!tag_index_is_group(target_tag, BITMAP_GROUP_TAG))
		return FALSE;

	state->active_lightmap_set_index = set_index;
	state->active_lightmap_tag_index = target_tag;
	if (bsp_index == global_structure_bsp_index_get())
	{
		struct structure_bsp *bsp = global_structure_bsp_get();
		if (bsp && !state->original_lightmap_saved)
		{
			state->original_lightmap_saved = TRUE;
			state->original_lightmap_index = bsp->lightmap_group.index;
		}
		os_bsp_apply_lightmap_tag(target_tag);
	}
	return TRUE;
}

boolean opensauce_bsp_sets_set_lightmap_set(
	short bsp_index,
	char const *set_name)
{
	struct os_bsp_modifier_state *state;
	long i;

	if (bsp_index < 0 || bsp_index >= OS_MAX_BSPS)
		return FALSE;
	state = &os_bsp_modifiers[bsp_index];
	if (!state->present)
		return FALSE;

	if (!set_name || !set_name[0] || os_bsp_stricmp(set_name, "default") == 0)
		return os_bsp_apply_lightmap_index(bsp_index, NONE);

	for (i = 0; i < state->lightmap_set_count; i++)
	{
		if (os_bsp_stricmp(state->lightmap_sets[i].name, set_name) == 0)
			return os_bsp_apply_lightmap_index(bsp_index, i);
	}
	return FALSE;
}

boolean opensauce_bsp_sets_set_sky_set(
	short bsp_index,
	char const *set_name)
{
	struct os_bsp_modifier_state *state;
	long i;

	if (bsp_index < 0 || bsp_index >= OS_MAX_BSPS)
		return FALSE;
	state = &os_bsp_modifiers[bsp_index];
	if (!state->present)
		return FALSE;

	if (!set_name || !set_name[0] || os_bsp_stricmp(set_name, "default") == 0)
	{
		state->active_sky_set_index = NONE;
		return TRUE;
	}

	for (i = 0; i < state->sky_set_count; i++)
	{
		if (os_bsp_stricmp(state->sky_sets[i].name, set_name) == 0)
		{
			state->active_sky_set_index = i;
			return TRUE;
		}
	}
	return FALSE;
}

long opensauce_bsp_sets_sky_override(
	short bsp_index,
	short sky_index)
{
	struct os_bsp_modifier_state const *state;
	struct os_sky_set const *sset;
	long i;

	if (bsp_index < 0 || bsp_index >= OS_MAX_BSPS || sky_index < 0)
		return NONE;
	state = &os_bsp_modifiers[bsp_index];
	if (!state->present || state->active_sky_set_index < 0 ||
		state->active_sky_set_index >= state->sky_set_count)
		return NONE;

	sset = &state->sky_sets[state->active_sky_set_index];
	for (i = 0; i < sset->entry_count; i++)
	{
		if (sset->entries[i].sky_index == sky_index &&
			tag_index_is_group(sset->entries[i].sky_tag_index, OS_TAG_GROUP_SKY))
			return sset->entries[i].sky_tag_index;
	}
	return NONE;
}

short opensauce_bsp_sets_get_lightmap_index(
	short bsp_index)
{
	if (bsp_index < 0 || bsp_index >= OS_MAX_BSPS || !os_bsp_modifiers[bsp_index].present)
		return NONE;
	return (short)os_bsp_modifiers[bsp_index].active_lightmap_set_index;
}

short opensauce_bsp_sets_get_sky_index(
	short bsp_index)
{
	if (bsp_index < 0 || bsp_index >= OS_MAX_BSPS || !os_bsp_modifiers[bsp_index].present)
		return NONE;
	return (short)os_bsp_modifiers[bsp_index].active_sky_set_index;
}

void opensauce_bsp_sets_apply_indices(
	short bsp_index,
	short lightmap_index,
	short sky_index)
{
	struct os_bsp_modifier_state *state;

	if (bsp_index < 0 || bsp_index >= OS_MAX_BSPS)
		return;
	state = &os_bsp_modifiers[bsp_index];
	if (!state->present)
		return;

	if (lightmap_index < 0)
	{
		if (state->active_lightmap_set_index != NONE)
			os_bsp_apply_lightmap_index(bsp_index, NONE);
	}
	else if (lightmap_index < state->lightmap_set_count && state->active_lightmap_set_index != lightmap_index)
	{
		os_bsp_apply_lightmap_index(bsp_index, lightmap_index);
	}

	if (sky_index < 0)
	{
		state->active_sky_set_index = NONE;
	}
	else if (sky_index < state->sky_set_count)
	{
		state->active_sky_set_index = sky_index;
	}
}
