/*
OPENSAUCE_CACHE.C

Isolated OpenSauce (.yelo) and SPV3 cache classification, memory sizing,
and Launchpad SPV3 scenario routing policy for OpenCE.
*/

#include "cseries.h"
#include "errors.h"
#include "cache_file_formats.h"
#include "custom_edition_cache.h"
#include "launchpad_mode.h"
#include "opensauce_cache.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

enum
{
	OPENSAUCE_MARKER_YELO = 'yelo',
	OPENSAUCE_MARKER_AVTC = 'avtc',
	OPENSAUCE_MARKER_EFPC = 'efpc',
	OPENSAUCE_MARKER_SCNR = 'scnr',
	OPENSAUCE_MARKER_SCNR_BSP_MOD_OFFSET = 0x508U
};

static int os_cache_stricmp(char const *a, char const *b)
{
	unsigned char ca;
	unsigned char cb;

	if (!a || !b)
		return (a != b) ? (a ? 1 : -1) : 0;
	while (*a && *b)
	{
		ca = (unsigned char)tolower((unsigned char)*a);
		cb = (unsigned char)tolower((unsigned char)*b);
		if (ca != cb)
			return (int)ca - (int)cb;
		a++;
		b++;
	}
	ca = (unsigned char)tolower((unsigned char)*a);
	cb = (unsigned char)tolower((unsigned char)*b);
	return (int)ca - (int)cb;
}

static int os_cache_strnicmp(char const *a, char const *b, size_t n)
{
	size_t i;

	if (!a || !b)
		return (a != b) ? (a ? 1 : -1) : 0;
	for (i = 0; i < n; i++)
	{
		unsigned char ca = (unsigned char)tolower((unsigned char)a[i]);
		unsigned char cb = (unsigned char)tolower((unsigned char)b[i]);
		if (ca != cb)
			return (int)ca - (int)cb;
		if (ca == 0)
			return 0;
	}
	return 0;
}

boolean opensauce_path_is_yelo(char const *path)
{
	size_t len;

	if (!path)
		return FALSE;
	len = strlen(path);
	return len > 5 && os_cache_stricmp(path + len - 5, ".yelo") == 0;
}

boolean opensauce_path_is_spv3(char const *path)
{
	size_t prefix_len;

	if (!path)
		return FALSE;
	prefix_len = strlen(SPV3_MAP_DIRECTORY);
	return os_cache_strnicmp(path, SPV3_MAP_DIRECTORY, prefix_len) == 0;
}

boolean opensauce_level_is_yelo(char const *level_name)
{
	size_t prefix_len;

	if (!level_name)
		return FALSE;
	prefix_len = strlen(YELO_LEVEL_NAME_PREFIX);
	return strlen(level_name) >= prefix_len &&
		os_cache_strnicmp(level_name, YELO_LEVEL_NAME_PREFIX, prefix_len - 1) == 0 &&
		(level_name[prefix_len - 1] == '\\' || level_name[prefix_len - 1] == '/');
}

boolean opensauce_level_is_spv3(char const *level_name)
{
	size_t prefix_len;

	if (!level_name)
		return FALSE;
	prefix_len = strlen(SPV3_LEVEL_NAME_PREFIX);
	return strlen(level_name) >= prefix_len &&
		os_cache_strnicmp(level_name, SPV3_LEVEL_NAME_PREFIX, prefix_len - 1) == 0 &&
		(level_name[prefix_len - 1] == '\\' || level_name[prefix_len - 1] == '/');
}

unsigned long opensauce_cache_commit_bytes(
	struct cache_file_identity const *identity,
	char const *path,
	unsigned long capacity)
{
	if ((identity && (identity->opensauce_flags & 1U)) || opensauce_path_is_yelo(path))
		return capacity;
	return capacity < STOCK_CUSTOM_EDITION_TAG_CACHE_BYTES ? capacity : STOCK_CUSTOM_EDITION_TAG_CACHE_BYTES;
}

boolean opensauce_tag_cache_has_markers(
	byte const *tag_cache,
	unsigned long loaded_bytes)
{
	uint32_t instances_addr = 0;
	int32_t tag_count = 0;
	uint32_t table_offset;
	uint32_t table_bytes;
	byte const *instances;
	int32_t i;

	if (!tag_cache || loaded_bytes < 0x28UL)
		return FALSE;

	memcpy(&instances_addr, tag_cache + 0x00, sizeof(instances_addr));
	memcpy(&tag_count, tag_cache + 0x0C, sizeof(tag_count));
	if (tag_count <= 0 || tag_count > 65535)
		return FALSE;
	if (instances_addr < CUSTOM_EDITION_TAG_CACHE_ADDRESS)
		return FALSE;

	table_offset = instances_addr - (uint32_t)CUSTOM_EDITION_TAG_CACHE_ADDRESS;
	table_bytes = (uint32_t)tag_count * 0x20U;
	if (table_offset > loaded_bytes || table_bytes > loaded_bytes - table_offset)
		return FALSE;

	instances = tag_cache + table_offset;
	for (i = 0; i < tag_count; i++)
	{
		byte const *entry = instances + (size_t)i * 0x20U;
		uint32_t group_tag = 0;
		uint32_t data_addr = 0;

		memcpy(&group_tag, entry + 0x00, sizeof(group_tag));
		memcpy(&data_addr, entry + 0x14, sizeof(data_addr));

		if (group_tag == OPENSAUCE_MARKER_YELO ||
			group_tag == OPENSAUCE_MARKER_AVTC ||
			group_tag == OPENSAUCE_MARKER_EFPC)
		{
			return TRUE;
		}
		if (group_tag == OPENSAUCE_MARKER_SCNR &&
			data_addr >= CUSTOM_EDITION_TAG_CACHE_ADDRESS)
		{
			uint32_t data_offset = data_addr - (uint32_t)CUSTOM_EDITION_TAG_CACHE_ADDRESS;

			if (data_offset <= loaded_bytes &&
				loaded_bytes - data_offset >= 0x514U)
			{
				uint32_t bsp_mod_count = 0;

				memcpy(&bsp_mod_count,
					tag_cache + data_offset + OPENSAUCE_MARKER_SCNR_BSP_MOD_OFFSET,
					sizeof(bsp_mod_count));
				if (bsp_mod_count > 0)
					return TRUE;
			}
		}
	}

	return FALSE;
}

enum cache_subengine_kind opensauce_cache_classify_loaded(
	struct cache_file_identity const *identity,
	char const *path,
	byte const *tag_cache,
	unsigned long loaded_bytes)
{
	if (opensauce_path_is_spv3(path))
		return _cache_subengine_spv3;

	if ((identity && (identity->format == _cache_file_format_opensauce_cache ||
		identity->opensauce_flags != 0U)) ||
		opensauce_path_is_yelo(path) ||
		opensauce_tag_cache_has_markers(tag_cache, loaded_bytes))
	{
		return _cache_subengine_opensauce;
	}

	return _cache_subengine_custom_edition;
}

boolean opensauce_cache_loaded(void)
{
	return custom_edition_cache_tags_loaded() && cache_subengine_is_opensauce();
}

boolean opensauce_cache_spv3_loaded(void)
{
	return custom_edition_cache_tags_loaded() && cache_subengine_is_spv3();
}

boolean opensauce_cache_route_scenario(
	char const *scenario_name,
	char const *stripped_scenario_name,
	char *routed_name,
	size_t routed_size,
	boolean *out_is_spv3_ui)
{
	if (out_is_spv3_ui)
		*out_is_spv3_ui = FALSE;
	if (!scenario_name || !stripped_scenario_name || !routed_name || routed_size == 0)
		return FALSE;
	routed_name[0] = '\0';

	if (custom_edition_level_name(scenario_name) || !launchpad_spv3_full_ui_active())
		return FALSE;

	if (!os_cache_stricmp(stripped_scenario_name, "ui") && custom_edition_spv3_ui_present())
	{
		snprintf(routed_name, routed_size, "%sui", SPV3_LEVEL_NAME_PREFIX);
		if (out_is_spv3_ui)
			*out_is_spv3_ui = TRUE;
		return TRUE;
	}
	if (custom_edition_spv3_map_present(stripped_scenario_name))
	{
		snprintf(routed_name, routed_size, "%s%s", SPV3_LEVEL_NAME_PREFIX, stripped_scenario_name);
		return TRUE;
	}

	return FALSE;
}

void opensauce_cache_spv3_ui_load_failed(void)
{
	error(_error_silent, "spv3.4 ui: failed to load spv34\\ui; returning to Launchpad");
	launchpad_return_to_screen();
}
