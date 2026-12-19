#include "harness.h"
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#endif

#define STOCK_CUSTOM_EDITION_TAG_CACHE_BYTES 0x01700000UL
#define CUSTOM_EDITION_TAG_CACHE_ADDRESS 0x40440000UL
#define CUSTOM_EDITION_LEVEL_NAME_PREFIX "custom_maps\\"
#define YELO_LEVEL_NAME_PREFIX "yelo_maps\\"
#define SPV3_LEVEL_NAME_PREFIX "spv34\\"
#define SPV3_MAP_DIRECTORY "d:\\spv34_maps\\"

enum cache_file_format
{
	_cache_file_format_unrecognized,
	_cache_file_format_xbox_cache,
	_cache_file_format_other_cache,
	_cache_file_format_custom_edition_cache,
	_cache_file_format_opensauce_cache,
	_cache_file_format_resource_map,
	NUMBER_OF_CACHE_FILE_FORMATS
};

struct cache_file_identity
{
	enum cache_file_format format;
	uint16_t opensauce_flags;
};

static int test_full_ui = 0;
static int test_spv3_ui_present = 0;
static char test_spv3_present_map[64] = "";

static int test_os_on_load_calls = 0;
static int test_os_dispose_calls = 0;
static int test_os_restart_reset_calls = 0;
static int test_os_tick_calls = 0;
static int test_spv3_coop_init_calls = 0;
static int test_spv3_coop_dispose_calls = 0;
static int test_spv3_coop_tick_calls = 0;
static int test_spv3_ragdoll_reset_calls = 0;
static int test_xgpu_spv3_reset_calls = 0;
static int test_lua_load_calls = 0;
static int test_lua_unload_calls = 0;
static int test_lua_pre_tick_calls = 0;
static int test_lua_tick_calls = 0;
static int test_lua_pre_frame_calls = 0;
static int test_lua_frame_calls = 0;
static int test_text_invalidate_calls = 0;
static int test_art_invalidate_calls = 0;
static int test_menu_reset_calls = 0;

static void reset_counters(void)
{
	test_os_on_load_calls = 0;
	test_os_dispose_calls = 0;
	test_os_restart_reset_calls = 0;
	test_os_tick_calls = 0;
	test_spv3_coop_init_calls = 0;
	test_spv3_coop_dispose_calls = 0;
	test_spv3_coop_tick_calls = 0;
	test_spv3_ragdoll_reset_calls = 0;
	test_xgpu_spv3_reset_calls = 0;
	test_lua_load_calls = 0;
	test_lua_unload_calls = 0;
	test_lua_pre_tick_calls = 0;
	test_lua_tick_calls = 0;
	test_lua_pre_frame_calls = 0;
	test_lua_frame_calls = 0;
	test_text_invalidate_calls = 0;
	test_art_invalidate_calls = 0;
	test_menu_reset_calls = 0;
}

static boolean launchpad_spv3_full_ui_active(void) { return test_full_ui ? TRUE : FALSE; }
static boolean custom_edition_spv3_ui_present(void) { return test_spv3_ui_present ? TRUE : FALSE; }
static boolean custom_edition_spv3_map_present(char const *name)
{
	return name && test_spv3_present_map[0] && !_stricmp(name, test_spv3_present_map);
}
static boolean custom_edition_level_name(char const *level_name)
{
	if (!level_name)
		return FALSE;
	return !_strnicmp(level_name, CUSTOM_EDITION_LEVEL_NAME_PREFIX, strlen(CUSTOM_EDITION_LEVEL_NAME_PREFIX)) ||
		!_strnicmp(level_name, YELO_LEVEL_NAME_PREFIX, strlen(YELO_LEVEL_NAME_PREFIX)) ||
		!_strnicmp(level_name, SPV3_LEVEL_NAME_PREFIX, strlen(SPV3_LEVEL_NAME_PREFIX));
}

static void opensauce_map_on_load(byte const *tag_cache, unsigned long loaded_bytes)
{
	(void)tag_cache;
	(void)loaded_bytes;
	test_os_on_load_calls++;
}
static void opensauce_map_dispose(void) { test_os_dispose_calls++; }
static void opensauce_map_reset_for_restart(void) { test_os_restart_reset_calls++; }
static void opensauce_hs_tick(void) { test_os_tick_calls++; }
static void spv3_coop_initialize_for_new_map(void) { test_spv3_coop_init_calls++; }
static void spv3_coop_dispose_from_old_map(void) { test_spv3_coop_dispose_calls++; }
static void spv3_coop_post_hs_tick(void) { test_spv3_coop_tick_calls++; }
static void spv3_ragdoll_scenery_tick(void) {}
static void spv3_ragdoll_reset(void) { test_spv3_ragdoll_reset_calls++; }
static void xgpu_spv3_texture_reset(void) { test_xgpu_spv3_reset_calls++; }
static void ce_lua_initialize(void) {}
static void ce_lua_dispose(void) {}
static void ce_lua_on_map_load(char const *name) { (void)name; test_lua_load_calls++; }
static void ce_lua_on_map_unload(void) { test_lua_unload_calls++; }
static void ce_lua_on_pre_tick(void) { test_lua_pre_tick_calls++; }
static void ce_lua_on_tick(void) { test_lua_tick_calls++; }
static void ce_lua_on_pre_frame(real dt) { (void)dt; test_lua_pre_frame_calls++; }
static void ce_lua_on_frame(real dt) { (void)dt; test_lua_frame_calls++; }
static void text_hires_invalidate_fonts(void) { test_text_invalidate_calls++; }
static void halo_menus_art_invalidate_themed(void) { test_art_invalidate_calls++; }
static void spv3_menu_reset_for_mode_switch(void) { test_menu_reset_calls++; }

#include "under_test.inc"

static void build_fake_tag_cache(byte *buf, size_t buf_size, uint32_t group_tag, uint32_t bsp_mod_count)
{
	uint32_t instances_addr = (uint32_t)CUSTOM_EDITION_TAG_CACHE_ADDRESS + 0x40U;
	int32_t tag_count = 1;
	uint32_t data_addr = (uint32_t)CUSTOM_EDITION_TAG_CACHE_ADDRESS + 0x80U;

	memset(buf, 0, buf_size);
	memcpy(buf + 0x00, &instances_addr, sizeof(instances_addr));
	memcpy(buf + 0x0C, &tag_count, sizeof(tag_count));
	memcpy(buf + 0x40 + 0x00, &group_tag, sizeof(group_tag));
	memcpy(buf + 0x40 + 0x14, &data_addr, sizeof(data_addr));
	if (group_tag == 'scnr')
		memcpy(buf + 0x80 + 0x508U, &bsp_mod_count, sizeof(bsp_mod_count));
}

int main(int argc, char **argv)
{
	char const *case_name = argc > 1 ? argv[1] : "";
	CHECK(argc == 2, "case required");

	CASE("classify-ce-opensauce-spv3")
	{
		struct cache_file_identity id;
		byte tag_cache[0x800];

		memset(&id, 0, sizeof(id));
		id.format = _cache_file_format_custom_edition_cache;
		id.opensauce_flags = 0;
		build_fake_tag_cache(tag_cache, sizeof(tag_cache), 'bitm', 0);

		CHECK(opensauce_cache_commit_bytes(&id, "d:\\custom_maps\\bloodgulch.map", 0x04000000UL) ==
			STOCK_CUSTOM_EDITION_TAG_CACHE_BYTES, "stock CE uses 23 MiB");
		CHECK(opensauce_cache_classify_loaded(&id, "d:\\custom_maps\\bloodgulch.map", tag_cache, sizeof(tag_cache)) ==
			_cache_subengine_custom_edition, "plain CE classifies as _cache_subengine_custom_edition");

		id.format = _cache_file_format_opensauce_cache;
		id.opensauce_flags = 1;
		CHECK(opensauce_cache_commit_bytes(&id, "d:\\yelo_maps\\old_lords.yelo", 0x04000000UL) ==
			0x04000000UL, ".yelo gets 64 MiB tag cache");
		CHECK(opensauce_cache_commit_bytes(&id, "d:\\custom_maps\\small_cap.map", 0x00800000UL) ==
			0x00800000UL, "small capacity clamps plain CE commit bytes");
		CHECK(opensauce_cache_classify_loaded(&id, "d:\\yelo_maps\\old_lords.yelo", tag_cache, sizeof(tag_cache)) ==
			_cache_subengine_opensauce, "generic .yelo classifies as _cache_subengine_opensauce (NOT spv3)");

		/* Backwards-compatible .map that has opensauce_flags=0 and OS tags classifies as OpenSauce, not CE or SPV3. */
		id.format = _cache_file_format_custom_edition_cache;
		id.opensauce_flags = 0;
		build_fake_tag_cache(tag_cache, sizeof(tag_cache), 'yelo', 0);
		CHECK(opensauce_tag_cache_has_markers(tag_cache, sizeof(tag_cache)), "yelo tag detected");
		CHECK(opensauce_cache_classify_loaded(&id, "d:\\custom_maps\\os_test.map", tag_cache, sizeof(tag_cache)) ==
			_cache_subengine_opensauce, "yelo marker promotes to _cache_subengine_opensauce");

		build_fake_tag_cache(tag_cache, sizeof(tag_cache), 'scnr', 2);
		CHECK(opensauce_tag_cache_has_markers(tag_cache, sizeof(tag_cache)), "scnr bsp modifier detected");

		build_fake_tag_cache(tag_cache, sizeof(tag_cache), 'bitm', 0);
		CHECK(opensauce_cache_classify_loaded(&id, "d:\\spv34_maps\\spv3a10.yelo", tag_cache, sizeof(tag_cache)) ==
			_cache_subengine_spv3, "spv34_maps file classifies as _cache_subengine_spv3");
	}

	CASE("subengine-lifecycle-isolation")
	{
		byte dummy[16];
		memset(dummy, 0, sizeof(dummy));
		cache_subengine_initialize();

		/* Generic .yelo runs OpenSauce hooks, NEVER SPV3 co-op or ragdolls */
		reset_counters();
		cache_subengine_activate(_cache_subengine_opensauce, dummy, sizeof(dummy), "d:\\yelo_maps\\old_lords.yelo");
		CHECK(cache_subengine_is_opensauce(), "opensauce active");
		CHECK(!cache_subengine_is_spv3(), "opensauce must NOT set spv3 active");
		cache_subengine_on_map_initialize();
		cache_subengine_on_map_started("yelo_maps\\old_lords");
		cache_subengine_on_pre_tick();
		cache_subengine_on_post_hs_tick();
		cache_subengine_on_pre_frame(0.016f);
		cache_subengine_on_post_frame(0.016f);
		CHECK(test_os_on_load_calls == 1 && test_os_tick_calls == 1, "opensauce hooks ran");
		CHECK(test_lua_load_calls == 1 && test_lua_pre_tick_calls == 1 && test_lua_tick_calls == 1 &&
			test_lua_pre_frame_calls == 1 && test_lua_frame_calls == 1, "opensauce drives Lua lifecycle");
		CHECK(test_spv3_coop_init_calls == 0 && test_spv3_coop_tick_calls == 0 &&
			test_spv3_ragdoll_reset_calls == 0, "no SPV3 hooks ran for generic .yelo");
		cache_subengine_on_map_dispose();
		CHECK(test_lua_unload_calls == 1 && test_spv3_coop_dispose_calls == 0 &&
			test_os_restart_reset_calls == 1,
			"generic .yelo map dispose unloads Lua and resets OpenSauce per-run state");

		/* Activating SPV3 cleanly tears down previous OpenSauce tier first */
		reset_counters();
		cache_subengine_activate(_cache_subengine_spv3, dummy, sizeof(dummy), "d:\\spv34_maps\\spv3a10.yelo");
		CHECK(test_os_dispose_calls == 1 && test_xgpu_spv3_reset_calls == 1, "previous opensauce tier deactivated");
		CHECK(cache_subengine_is_opensauce() && cache_subengine_is_spv3(), "spv3 tier active");
		cache_subengine_on_map_initialize();
		cache_subengine_on_post_hs_tick();
		CHECK(test_spv3_coop_init_calls == 1 && test_spv3_coop_tick_calls == 1 &&
			test_spv3_ragdoll_reset_calls == 1, "SPV3 hooks ran on SPV3 tier");
		cache_subengine_on_map_dispose();
		CHECK(test_lua_unload_calls == 1 && test_spv3_coop_dispose_calls == 1 &&
			test_spv3_ragdoll_reset_calls == 2 && test_os_restart_reset_calls == 1,
			"SPV3 map dispose tears down Lua + co-op + ragdolls + OS runtime");

		/* Switching back to Xbox tears down SPV3 cleanly and never fires OS/SPV3 again */
		reset_counters();
		cache_subengine_activate(_cache_subengine_xbox, dummy, sizeof(dummy), "levels\\test\\bloodgulch\\bloodgulch");
		CHECK(test_os_dispose_calls == 1 && test_spv3_ragdoll_reset_calls == 1, "SPV3 torn down on Xbox load");
		CHECK(!cache_subengine_is_opensauce() && !cache_subengine_is_spv3(), "Xbox tier clears OS & SPV3");
		cache_subengine_on_map_initialize();
		cache_subengine_on_post_hs_tick();
		CHECK(test_os_tick_calls == 0 && test_spv3_coop_tick_calls == 0, "Xbox tier runs zero OS/SPV3 tick hooks");
		CHECK(test_lua_tick_calls == 1, "Xbox tier still drives Lua tick");

		reset_counters();
		cache_subengine_on_mode_switch();
		CHECK(test_lua_unload_calls == 1 && test_text_invalidate_calls == 1 &&
			test_art_invalidate_calls == 1 && test_menu_reset_calls == 1 &&
			test_spv3_ragdoll_reset_calls == 1,
			"mode switch unloads Lua, invalidates caches, and resets SPV3 transient state");
	}

	CASE("spv3-scenario-routing")
	{
		char routed[128];
		boolean is_ui = TRUE;

		/* Outside SPV3 mode, bare ui/a10 must NEVER route to spv34\ */
		test_full_ui = 0;
		test_spv3_ui_present = 1;
		snprintf(test_spv3_present_map, sizeof(test_spv3_present_map), "spv3a10");
		CHECK(!opensauce_cache_route_scenario("levels\\ui\\ui", "ui", routed, sizeof(routed), &is_ui),
			"non-SPV3 mode never routes ui");
		CHECK(!is_ui, "is_ui reset to FALSE");
		CHECK(!opensauce_cache_route_scenario("levels\\a10\\a10", "a10", routed, sizeof(routed), &is_ui),
			"non-SPV3 mode never routes campaign map");

		/* Inside SPV3 mode, bare ui and present spv3 maps route cleanly */
		test_full_ui = 1;
		CHECK(opensauce_cache_route_scenario("levels\\ui\\ui", "ui", routed, sizeof(routed), &is_ui),
			"SPV3 mode routes ui");
		CHECK(is_ui && !_stricmp(routed, "spv34\\ui"), "ui routed to spv34\\ui");

		snprintf(test_spv3_present_map, sizeof(test_spv3_present_map), "spv3a10");
		CHECK(opensauce_cache_route_scenario("levels\\a10\\spv3a10", "spv3a10", routed, sizeof(routed), &is_ui),
			"SPV3 mode routes bare SPV3 map");
		CHECK(!is_ui && !_stricmp(routed, "spv34\\spv3a10"), "spv3a10 routed to spv34\\spv3a10");

		/* Already-prefixed custom_maps\ or yelo_maps\ never double-routes */
		CHECK(!opensauce_cache_route_scenario("yelo_maps\\old_lords", "old_lords", routed, sizeof(routed), &is_ui),
			"yelo_maps\\ never reroutes to spv34\\");
	}

	return 0;
}
