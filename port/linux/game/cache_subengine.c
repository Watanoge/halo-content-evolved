/*
CACHE_SUBENGINE.C

Central lifecycle dispatch for Xbox, MCC, Halo Custom Edition, generic
OpenSauce (.yelo), and SPV3 sub-engines. Guarantees that OpenSauce and
SPV3 systems initialize only when their corresponding cache tier is active
and tear down cleanly on unload or mode transitions.
*/

#include "cseries.h"
#include "cache_subengine.h"
#include "ce_lua.h"
#include "opensauce_hs.h"
#include "spv3_coop.h"
#include "spv3_ragdolls.h"

#include <stdio.h>
#include <string.h>

extern void xgpu_spv3_texture_reset(void);
extern void text_hires_invalidate_fonts(void);
extern void halo_menus_art_invalidate_themed(void);
extern void spv3_menu_reset_for_mode_switch(void);

/* ---------- private state */

static struct
{
	enum cache_subengine_kind active;
	char loaded_path[256];
} g_cache_subengine;

/* ---------- sub-engine callbacks */

static void subengine_opensauce_on_tags_loaded(
	byte const *tag_cache,
	unsigned long loaded_bytes,
	char const *map_path)
{
	(void)map_path;
	opensauce_map_on_load(tag_cache, loaded_bytes);
}

static void subengine_opensauce_on_tags_unloaded(void)
{
	xgpu_spv3_texture_reset();
	opensauce_map_dispose();
}

static void subengine_opensauce_on_map_dispose(void)
{
	ce_lua_on_map_unload();
	opensauce_map_reset_for_restart();
}

static void subengine_opensauce_on_post_hs_tick(void)
{
	opensauce_hs_tick();
	ce_lua_on_tick();
}

static void subengine_spv3_on_tags_unloaded(void)
{
	spv3_ragdoll_reset();
	xgpu_spv3_texture_reset();
	opensauce_map_dispose();
}

static void subengine_spv3_on_map_initialize(void)
{
	spv3_ragdoll_reset();
	spv3_coop_initialize_for_new_map();
}

static void subengine_spv3_on_map_dispose(void)
{
	ce_lua_on_map_unload();
	spv3_coop_dispose_from_old_map();
	spv3_ragdoll_reset();
	opensauce_map_reset_for_restart();
}

static void subengine_spv3_on_post_hs_tick(void)
{
	opensauce_hs_tick();
	spv3_coop_post_hs_tick();
	spv3_ragdoll_scenery_tick();
	ce_lua_on_tick();
}

/* ---------- dispatch table (C89 positional order matching enum cache_subengine_kind) */

static struct cache_subengine_ops const cache_subengine_table[NUMBER_OF_CACHE_SUBENGINES] =
{
	{
		_cache_subengine_none,
		"none",
		NULL,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL
	},
	{
		_cache_subengine_xbox,
		"xbox",
		NULL,
		NULL,
		NULL,
		ce_lua_on_map_load,
		ce_lua_on_map_unload,
		ce_lua_on_pre_tick,
		ce_lua_on_tick,
		ce_lua_on_pre_frame,
		ce_lua_on_frame
	},
	{
		_cache_subengine_mcc,
		"mcc",
		NULL,
		NULL,
		NULL,
		ce_lua_on_map_load,
		ce_lua_on_map_unload,
		ce_lua_on_pre_tick,
		ce_lua_on_tick,
		ce_lua_on_pre_frame,
		ce_lua_on_frame
	},
	{
		_cache_subengine_custom_edition,
		"custom_edition",
		NULL,
		NULL,
		NULL,
		ce_lua_on_map_load,
		ce_lua_on_map_unload,
		ce_lua_on_pre_tick,
		ce_lua_on_tick,
		ce_lua_on_pre_frame,
		ce_lua_on_frame
	},
	{
		_cache_subengine_opensauce,
		"opensauce",
		subengine_opensauce_on_tags_loaded,
		subengine_opensauce_on_tags_unloaded,
		NULL,
		ce_lua_on_map_load,
		subengine_opensauce_on_map_dispose,
		ce_lua_on_pre_tick,
		subengine_opensauce_on_post_hs_tick,
		ce_lua_on_pre_frame,
		ce_lua_on_frame
	},
	{
		_cache_subengine_spv3,
		"spv3",
		subengine_opensauce_on_tags_loaded,
		subengine_spv3_on_tags_unloaded,
		subengine_spv3_on_map_initialize,
		ce_lua_on_map_load,
		subengine_spv3_on_map_dispose,
		ce_lua_on_pre_tick,
		subengine_spv3_on_post_hs_tick,
		ce_lua_on_pre_frame,
		ce_lua_on_frame
	}
};

static struct cache_subengine_ops const *active_ops(void)
{
	if (g_cache_subengine.active < _cache_subengine_none ||
		g_cache_subengine.active >= NUMBER_OF_CACHE_SUBENGINES)
	{
		return &cache_subengine_table[_cache_subengine_none];
	}
	return &cache_subengine_table[g_cache_subengine.active];
}

/* ---------- public API */

enum cache_subengine_kind cache_subengine_active(void)
{
	return g_cache_subengine.active;
}

char const *cache_subengine_name(enum cache_subengine_kind kind)
{
	if (kind < _cache_subengine_none || kind >= NUMBER_OF_CACHE_SUBENGINES)
		return "unknown";
	return cache_subengine_table[kind].name;
}

char const *cache_subengine_loaded_path(void)
{
	return g_cache_subengine.loaded_path;
}

boolean cache_subengine_is_custom_edition_family(void)
{
	return g_cache_subengine.active == _cache_subengine_custom_edition ||
		g_cache_subengine.active == _cache_subengine_opensauce ||
		g_cache_subengine.active == _cache_subengine_spv3;
}

boolean cache_subengine_is_opensauce(void)
{
	return g_cache_subengine.active == _cache_subengine_opensauce ||
		g_cache_subengine.active == _cache_subengine_spv3;
}

boolean cache_subengine_is_spv3(void)
{
	return g_cache_subengine.active == _cache_subengine_spv3;
}

void cache_subengine_initialize(void)
{
	memset(&g_cache_subengine, 0, sizeof(g_cache_subengine));
	g_cache_subengine.active = _cache_subengine_none;
	ce_lua_initialize();
}

void cache_subengine_dispose(void)
{
	cache_subengine_deactivate();
	ce_lua_dispose();
}

void cache_subengine_activate(
	enum cache_subengine_kind kind,
	byte const *tag_cache,
	unsigned long loaded_bytes,
	char const *map_path)
{
	struct cache_subengine_ops const *ops;

	if (g_cache_subengine.active != _cache_subengine_none)
		cache_subengine_deactivate();

	if (kind < _cache_subengine_none || kind >= NUMBER_OF_CACHE_SUBENGINES)
		kind = _cache_subengine_none;

	g_cache_subengine.active = kind;
	if (map_path && map_path[0])
		snprintf(g_cache_subengine.loaded_path, sizeof(g_cache_subengine.loaded_path), "%s", map_path);
	else
		g_cache_subengine.loaded_path[0] = '\0';

	ops = active_ops();
	if (ops->on_tags_loaded)
		ops->on_tags_loaded(tag_cache, loaded_bytes, g_cache_subengine.loaded_path);
}

void cache_subengine_deactivate(void)
{
	enum cache_subengine_kind prev = g_cache_subengine.active;

	if (prev == _cache_subengine_none)
		return;
	if (prev > _cache_subengine_none && prev < NUMBER_OF_CACHE_SUBENGINES)
	{
		if (cache_subengine_table[prev].on_tags_unloaded)
			cache_subengine_table[prev].on_tags_unloaded();
	}
	g_cache_subengine.active = _cache_subengine_none;
	g_cache_subengine.loaded_path[0] = '\0';
}

void cache_subengine_on_map_initialize(void)
{
	struct cache_subengine_ops const *ops = active_ops();

	if (ops->on_map_initialize)
		ops->on_map_initialize();
}

void cache_subengine_on_map_started(char const *map_name)
{
	struct cache_subengine_ops const *ops = active_ops();

	if (ops->on_map_started)
		ops->on_map_started(map_name);
}

void cache_subengine_on_map_dispose(void)
{
	struct cache_subengine_ops const *ops = active_ops();

	if (ops->on_map_dispose)
		ops->on_map_dispose();
}

void cache_subengine_on_pre_tick(void)
{
	struct cache_subengine_ops const *ops = active_ops();

	if (ops->on_pre_tick)
		ops->on_pre_tick();
}

void cache_subengine_on_post_hs_tick(void)
{
	struct cache_subengine_ops const *ops = active_ops();

	if (ops->on_post_hs_tick)
		ops->on_post_hs_tick();
}

void cache_subengine_on_pre_frame(real dt)
{
	struct cache_subengine_ops const *ops = active_ops();

	if (ops->on_pre_frame)
		ops->on_pre_frame(dt);
}

void cache_subengine_on_post_frame(real dt)
{
	struct cache_subengine_ops const *ops = active_ops();

	if (ops->on_post_frame)
		ops->on_post_frame(dt);
}

void cache_subengine_on_mode_switch(void)
{
	ce_lua_on_map_unload();
	text_hires_invalidate_fonts();
	halo_menus_art_invalidate_themed();
	spv3_menu_reset_for_mode_switch();
	spv3_ragdoll_reset();
}
