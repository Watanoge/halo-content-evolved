/*
CE_LUA_TEST.C

Standalone test suite for the Dual Lua 5.4.9 (LUA_COMPAT_5_3) engine
and its sandboxed virtual-address Chimera translation layer.
Compile with -DCE_LUA_STANDALONE_TEST.
*/

#include "port/linux/game/ce_lua.h"
#include "port/linux/game/ce_lua_vmem.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
#error C test harness
#endif

/* Forward declaration of internal test hook setter compiled in ce_lua.c */
struct ce_lua_test_hooks
{
	void (*on_log)(char const *msg);
	void (*on_hud)(char const *msg);
	int (*on_hs_eval)(char const *expr);
	int (*on_hs_get)(char const *name, short *out_type, long *out_val);
	int (*on_hs_set)(char const *name, short vtype, long val, int allow_ext);
	int (*on_os_pp)(short kind, float val);
	long (*on_spawn)(unsigned long group, char const *path, float x, float y, float z, float yaw);
	int (*on_delete)(long obj_id);
};
void ce_lua_set_test_hooks(struct ce_lua_test_hooks const *hooks);

#define ASSERT_TRUE(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); \
		exit(1); \
	} \
} while (0)

static void put_le16(unsigned char *dst, unsigned short v)
{
	dst[0] = (unsigned char)(v & 0xFFU);
	dst[1] = (unsigned char)((v >> 8) & 0xFFU);
}

static void put_le32(unsigned char *dst, unsigned long v)
{
	dst[0] = (unsigned char)(v & 0xFFUL);
	dst[1] = (unsigned char)((v >> 8) & 0xFFUL);
	dst[2] = (unsigned char)((v >> 16) & 0xFFUL);
	dst[3] = (unsigned char)((v >> 24) & 0xFFUL);
}

static void put_f32(unsigned char *dst, float f)
{
	unsigned long bits = 0;
	memcpy(&bits, &f, 4);
	put_le32(dst, bits);
}

static float get_f32(unsigned char const *src)
{
	unsigned long bits = (unsigned long)src[0] |
		((unsigned long)src[1] << 8) |
		((unsigned long)src[2] << 16) |
		((unsigned long)src[3] << 24);
	float f = 0.0f;
	memcpy(&f, &bits, 4);
	return f;
}

/* ---------- Mock Halo engine state ---------- */

enum
{
	MOCK_TAG_CACHE_SIZE = 4096,
	MOCK_OBJ_SIZE = 0x300
};

static unsigned char g_tag_cache[MOCK_TAG_CACHE_SIZE];
static unsigned char g_obj_buf[MOCK_OBJ_SIZE];
static int g_obj_alive = 1;
static unsigned short g_obj_salt = 0x1234U;
static float g_player_speed = 1.0f;
static float g_devgrp0 = 0.25f;
static long g_ticks = 120;
static short g_difficulty = 2;
static short g_camera_mode = 0;

static long g_hs_bool = 1;
static long g_hs_int = 42;
static long g_hs_real_bits = 0;
static float g_os_pp[6];
static long g_spawned_count = 0;
static long g_deleted_last = -1;
static char g_last_hud[256];

static long g_mock_tag_count = 3;
static long g_mock_header_tag_count = 3;

static struct
{
	unsigned long group_tag;
	char const *name;
	long tag_index;
	unsigned long data_off;
	unsigned long name_off;
} const g_mock_tags[5] = {
	{ 0x73636E72UL, "levels\\a10\\a10", 0xE1000000L, 0x200UL, 0xFFFFFFFFUL },
	{ 0x68756467UL, "ui\\hud\\default", 0xE1010001L, 0x400UL, 0x180UL },
	{ 0x77656170UL, "weapons\\pistol\\pistol", 0xE1020002L, 0x800UL, 0xFFFFFFFFUL },
	{ 0x6D6F6465UL, "characters\\cyborg\\cyborg", 0xE1030003L, 0x900UL, 0xA8UL }, /* at table_end for header_tag_count=4 */
	{ 0x44654C61UL, "ui\\shell\\main", 0xE1040004L, 0xA00UL, 0xFFFFFFFFUL } /* simulated menu_tag beyond header_tag_count */
};

static int mock_get_tag_space(
	unsigned char **base_bytes,
	unsigned long *size_bytes,
	unsigned long *host_base_u32,
	unsigned long *scenario_tag_index,
	unsigned long *checksum,
	long *tag_count,
	long *header_tag_count)
{
	if (base_bytes) *base_bytes = g_tag_cache;
	if (size_bytes) *size_bytes = MOCK_TAG_CACHE_SIZE;
	if (host_base_u32) *host_base_u32 = 0x40440000UL;
	if (scenario_tag_index) *scenario_tag_index = (unsigned long)g_mock_tags[0].tag_index;
	if (checksum) *checksum = 0xCAFEBABEUL;
	if (tag_count) *tag_count = g_mock_tag_count;
	if (header_tag_count) *header_tag_count = g_mock_header_tag_count;
	return 1;
}

static int mock_get_tag_entry(long index, struct ce_lua_vmem_tag_view *out_view)
{
	if (!out_view || index < 0 || index >= g_mock_tag_count || index >= 5)
		return 0;
	out_view->group_tag = g_mock_tags[index].group_tag;
	out_view->parent_group_tags[0] = 0xFFFFFFFFUL;
	out_view->parent_group_tags[1] = 0xFFFFFFFFUL;
	out_view->tag_index = g_mock_tags[index].tag_index;
	out_view->name = g_mock_tags[index].name;
	out_view->name_cache_offset = g_mock_tags[index].name_off;
	out_view->data_cache_offset = g_mock_tags[index].data_off;
	return 1;
}

static long mock_get_obj_cap(void) { return 8; }

static int mock_get_obj_slot(long slot, struct ce_lua_vmem_object_view *out_view)
{
	if (!out_view || slot < 0 || slot >= 8)
		return 0;
	memset(out_view, 0, sizeof(*out_view));
	if (slot == 3 && g_obj_alive)
	{
		out_view->salt = g_obj_salt;
		out_view->flags = 1;
		out_view->type = 0; /* biped */
		out_view->cluster_index = 2;
		out_view->data_size = MOCK_OBJ_SIZE;
		out_view->datum_bytes = g_obj_buf;
	}
	return 1;
}

static long mock_get_player_cap(void) { return 4; }

static int mock_get_player_slot(long slot, struct ce_lua_vmem_player_view *out_view)
{
	static char const *pname = "Chief";
	size_t i;

	if (!out_view || slot != 0)
		return 0;
	memset(out_view, 0, sizeof(*out_view));
	out_view->salt = 0x7777U;
	out_view->local_player_index = 0;
	for (i = 0; pname[i]; i++)
		out_view->name_utf16[i] = (unsigned short)(unsigned char)pname[i];
	out_view->team_index = 0;
	out_view->action_object_index = -1L;
	out_view->unit_index = (long)(((unsigned long)g_obj_salt << 16) | 3UL);
	out_view->dead_unit_index = -1L;
	out_view->speed_multiplier = g_player_speed;
	out_view->kills = 7;
	out_view->deaths = 2;
	out_view->pos_x = get_f32(g_obj_buf + 0x0C);
	out_view->pos_y = get_f32(g_obj_buf + 0x10);
	out_view->pos_z = get_f32(g_obj_buf + 0x14);
	return 1;
}

static int mock_set_player_speed(long slot, float speed)
{
	if (slot != 0 || speed != speed || speed < 0.0f || speed > 10.0f)
		return 0;
	g_player_speed = speed;
	return 1;
}

static short mock_get_difficulty(void) { return g_difficulty; }
static short mock_get_camera_mode(void) { return g_camera_mode; }
static long mock_get_ticks(void) { return g_ticks; }
static float mock_get_devgrp(short idx) { return idx == 0 ? g_devgrp0 : 0.0f; }
static int mock_set_devgrp(short idx, float v)
{
	if (idx == 0 && v == v)
	{
		g_devgrp0 = v;
		return 1;
	}
	return 0;
}

static struct ce_lua_vmem_host const g_mock_vmem_host = {
	mock_get_tag_space,
	mock_get_tag_entry,
	mock_get_obj_cap,
	mock_get_obj_slot,
	mock_get_player_cap,
	mock_get_player_slot,
	mock_set_player_speed,
	mock_get_difficulty,
	mock_get_camera_mode,
	mock_get_ticks,
	mock_get_devgrp,
	mock_set_devgrp
};

static char g_last_log[512];
static unsigned long g_log_count = 0;
static void mock_on_log(char const *msg)
{
	g_log_count++;
	if (msg)
		snprintf(g_last_log, sizeof(g_last_log), "%s", msg);
}

static void mock_on_hud(char const *msg)
{
	if (msg)
		snprintf(g_last_hud, sizeof(g_last_hud), "%s", msg);
}

static int mock_on_hs_eval(char const *expr)
{
	return expr && strcmp(expr, "cls") == 0;
}

static int mock_on_hs_get(char const *name, short *out_type, long *out_val)
{
	if (strcmp(name, "test_bool") == 0) { *out_type = 5; *out_val = g_hs_bool; return 1; }
	if (strcmp(name, "test_real") == 0) { *out_type = 6; *out_val = g_hs_real_bits; return 1; }
	if (strcmp(name, "test_int") == 0) { *out_type = 8; *out_val = g_hs_int; return 1; }
	return 0;
}

static int mock_on_hs_set(char const *name, short vtype, long val, int allow_ext)
{
	(void)vtype; (void)allow_ext;
	if (strcmp(name, "test_bool") == 0) { g_hs_bool = val; return 1; }
	if (strcmp(name, "test_real") == 0) { g_hs_real_bits = val; return 1; }
	if (strcmp(name, "test_int") == 0) { g_hs_int = val; return 1; }
	return 0;
}

static int mock_on_os_pp(short kind, float val)
{
	if (kind >= 1 && kind <= 5) { g_os_pp[kind] = val; return 1; }
	return 0;
}

static long mock_on_spawn(unsigned long group, char const *path, float x, float y, float z, float yaw)
{
	(void)group; (void)path; (void)x; (void)y; (void)z; (void)yaw;
	g_spawned_count++;
	return 0x55550004L;
}

static int mock_on_delete(long id)
{
	g_deleted_last = id;
	return 1;
}

static struct ce_lua_test_hooks const g_mock_hooks = {
	mock_on_log,
	mock_on_hud,
	mock_on_hs_eval,
	mock_on_hs_get,
	mock_on_hs_set,
	mock_on_os_pp,
	mock_on_spawn,
	mock_on_delete
};

static void reset_mock_state(void)
{
	float r = 2.5f;
	memset(g_tag_cache, 0, sizeof(g_tag_cache));
	strcpy((char *)(g_tag_cache + 0xA8), "characters\\cyborg\\cyborg");
	strcpy((char *)(g_tag_cache + 0x180), "ui\\hud\\default");
	put_f32(g_tag_cache + 0x400 + 0x2D0, 32.0f); /* mock motion sensor range */

	memset(g_obj_buf, 0, sizeof(g_obj_buf));
	put_le32(g_obj_buf + 0x00, (unsigned long)g_mock_tags[2].tag_index); /* weap/bipd tag_index */
	put_le32(g_obj_buf + 0x04, 0x00000003UL); /* flags */
	put_f32(g_obj_buf + 0x0C, 10.0f); /* Xbox pos.x (PC 0x5C) */
	put_f32(g_obj_buf + 0x10, 20.0f); /* Xbox pos.y (PC 0x60) */
	put_f32(g_obj_buf + 0x14, 5.5f);  /* Xbox pos.z (PC 0x64) */
	put_f32(g_obj_buf + 0x18, 1.25f); /* Xbox vel.x (PC 0x68) */
	put_le16(g_obj_buf + 0x64, 0);    /* Xbox object.type (PC 0xB4) = biped */
	put_f32(g_obj_buf + 0x90, 1.0f);  /* Xbox body_vitality (PC 0xE0) */
	put_f32(g_obj_buf + 0x94, 0.75f); /* Xbox shield_vitality (PC 0xE4) */
	put_le32(g_obj_buf + 0x1A4, 77UL); /* Xbox unit.actor_index (PC 0x1F4) */
	put_le32(g_obj_buf + 0x2A8, 0x55550004UL); /* Xbox unit.weapon_object_indices[0] (PC 0x2F8) */

	g_obj_alive = 1;
	g_player_speed = 1.0f;
	g_devgrp0 = 0.25f;
	g_hs_bool = 1;
	g_hs_int = 42;
	memcpy(&g_hs_real_bits, &r, 4);
	memset(g_os_pp, 0, sizeof(g_os_pp));
	g_spawned_count = 0;
	g_deleted_last = -1;
	g_last_hud[0] = '\0';
	g_last_log[0] = '\0';
}

int main(int argc, char **argv)
{
	char const *script_root = (argc > 1 && argv[1] && argv[1][0]) ? argv[1] : "";

	reset_mock_state();
	ce_lua_vmem_set_host(&g_mock_vmem_host);
	ce_lua_set_test_hooks(&g_mock_hooks);
	ce_lua_initialize();
	ce_lua_on_map_load("spv34\\spv3a10");
	ce_lua_vmem_reset_stats();

	/* 1. Lua 5.4.9 + 5.3 back-compat + Chimera virtual memory + Modern opence.* API */
	{
		static char const test_main[] =
			"assert(7 // 2 == 3)\n"
			"assert((0x0F & 0x33) == 0x03 and (0x01 | 0x04) == 5)\n"
			"assert(math.floor(math.pow(2, 5)) == 32)\n"
			"assert(math.atan2(0, 1) == 0)\n"
			"assert(math.floor(math.log10(1000) + 0.5) == 3)\n"
			"assert(bit32.band(0xFF, 0x0F) == 0x0F and bit32.lshift(1, 4) == 16)\n"
			"assert(table.unpack({10, 20}) == 10)\n"
			"assert(utf8.len('halo') == 4)\n"
			"assert(map == 'spv3a10')\n"
			"assert(clua_version >= 2.042)\n"
			"-- Virtual Tag Space 0x40440000\n"
			"assert(read_u32(0x4044000C) == 3)\n"
			"local hud_tag = get_tag('hudg', 'ui\\\\hud\\\\default')\n"
			"assert(hud_tag ~= nil)\n"
			"local hud_data = read_u32(hud_tag + 0x14)\n"
			"assert(math.abs(read_f32(hud_data + 0x2D0) - 32.0) < 0.01)\n"
			"assert(write_f32(hud_data + 0x2D0, 48.0))\n"
			"assert(math.abs(read_f32(hud_data + 0x2D0) - 48.0) < 0.01)\n"
			"-- Virtual Object Table + PC (+0x50) -> Xbox object translation\n"
			"local ot = read_u32(read_u32(0x401194))\n"
			"assert(read_u16(ot + 0x2E) == 8)\n"
			"local p = get_player(0)\n"
			"assert(p ~= nil)\n"
			"local uid = read_u32(p + 0x34)\n"
			"local obj = get_object(uid)\n"
			"assert(obj ~= nil and obj == get_dynamic_player(0))\n"
			"assert(read_u16(obj + 0xB4) == 0)\n"
			"assert(read_u32(obj + 0x1F4) == 77)\n"
			"local px, py, pz = read_vector3d(obj + 0x5C)\n"
			"assert(math.abs(px - 10.0) < 0.01 and math.abs(pz - 5.5) < 0.01)\n"
			"assert(write_vector3d(obj + 0x5C, 12.5, 22.0, 6.0))\n"
			"assert(write_f32(p + 0x6C, 1.5))\n"
			"-- Named Halo PC globals\n"
			"assert(read_u16(0x6C7B26) == 2)\n"
			"assert(read_i16(0x647498) == 0)\n"
			"local c0 = read_u32(0x0018DCC0)\n"
			"execute_script('set_digital_forward_throttle 3 0.25')\n"
			"assert(math.abs(read_f32(0x6AD44C) - 0.25) < 0.001)\n"
			"assert(write_f32(0x00624A24, 9.5) and math.abs(read_f32(0x00624A24) - 9.5) < 0.001)\n"
			"assert(write_f32(0x40036C0C, 0.8) and math.abs(read_f32(0x40036C0C) - 0.8) < 0.001)\n"
			"-- Sandbox denials & bounds\n"
			"assert(read_u32(0x0) == nil)\n"
			"assert(read_u32(0xDEADBEEF) == nil)\n"
			"assert(read_u32(0x7FFFFFFF) == nil)\n"
			"assert(write_u32(0x4044000C, 99) == false)\n"
			"assert(write_u32(obj + 0x10C, 0) == false)\n"
			"assert(write_u32(obj + 0x1E8, 0) == false)\n"
			"assert(write_f32(obj + 0x5C, 0/0) == false)\n"
			"assert(write_f32(obj + 0x5C, 1/0) == false)\n"
			"assert(write_f32(obj + 0x5C, 99999.0) == false)\n"
			"local r1, e1 = os.execute('echo pwn')\n"
			"assert(r1 == nil and e1 ~= nil)\n"
			"assert(os.remove('x') == nil and os.rename('a', 'b') == nil and io.popen('ls') == nil)\n"
			"assert(os.getenv('USERPROFILE') == '')\n"
			"assert(io.open('C:\\\\Windows\\\\win.ini', 'r') == nil)\n"
			"local sink = io.open('\\\\Documents\\\\My Games\\\\Halo CE\\\\test_file.txt', 'a+')\n"
			"assert(sink ~= nil) sink:write('safe') sink:flush() sink:close()\n"
			"-- Modern opence.* API\n"
			"assert(opence.api_version == 1 and opence.lua_version == '5.4.9')\n"
			"assert(opence.compat_5_3 == true and opence.sandboxed == true)\n"
			"assert(opence.map.name() == 'spv3a10' and opence.map.difficulty() == 2)\n"
			"assert(opence.tags.count() == 3)\n"
			"local tf = opence.tags.find('weap', 'weapons\\\\pistol\\\\pistol')\n"
			"assert(tf ~= nil and tf.vaddr ~= 0)\n"
			"assert(#opence.tags.list('hudg') == 1)\n"
			"local pl = opence.players.get(0)\n"
			"assert(pl ~= nil and pl.name == 'Chief' and pl.kills == 7)\n"
			"local oi = opence.objects.get(uid)\n"
			"assert(oi ~= nil and math.abs(oi.x - 12.5) < 0.01)\n"
			"assert(#opence.objects.find_by_tag('weap', 'weapons\\\\pistol\\\\pistol') == 1)\n"
			"assert(opence.hs.get_global('test_int') == 42)\n"
			"assert(opence.hs.set_global('test_int', 99) and opence.hs.get_global('test_int') == 99)\n"
			"opence.opensauce.set_visr(0.75)\n"
			"local sid = opence.objects.spawn('weap', 'weapons\\\\pistol\\\\pistol', 1.0, 2.0, 3.0)\n"
			"assert(sid ~= nil and opence.objects.delete(sid))\n"
			"local tick_n = 0\n"
			"local timer_n = 0\n"
			"opence.events.on('tick', function() tick_n = tick_n + 1 end)\n"
			"opence.timers.after(2, function() timer_n = timer_n + 1 end)\n"
			"set_callback('command', function(cmd) if cmd == 'testcmd' then opence.console.hud('CMD_OK') return false end end)\n"
			"GLOBAL_TICK_CHECK = function() return tick_n, timer_n end\n";

		ASSERT_TRUE(ce_lua_load_buffer("test_main", test_main, sizeof(test_main) - 1, script_root, "spv34\\spv3a10"));
		ASSERT_TRUE(ce_lua_vmem_get_denied_ops() > 0);
		ASSERT_TRUE(fabs(get_f32(g_tag_cache + 0x400 + 0x2D0) - 48.0f) < 0.01f);
		ASSERT_TRUE(fabs(get_f32(g_obj_buf + 0x0C) - 12.5f) < 0.01f);
		ASSERT_TRUE(fabs(g_player_speed - 1.5f) < 0.01f);
		ASSERT_TRUE(fabs(g_devgrp0 - 0.8f) < 0.01f);
		ASSERT_TRUE(g_hs_int == 99L);
		ASSERT_TRUE(fabs(g_os_pp[1] - 0.75f) < 0.01f);
		ASSERT_TRUE(g_spawned_count == 1L && g_deleted_last == 0x55550004L);

		ce_lua_on_tick();
		ce_lua_on_tick();
		ASSERT_TRUE(ce_lua_on_console_command("testcmd") == TRUE);
		ASSERT_TRUE(strcmp(g_last_hud, "CMD_OK") == 0);
		ce_lua_vmem_note_checkpoint();
		{
			unsigned long cg = 0;
			ASSERT_TRUE(ce_lua_vmem_read_u32(0x0018DCC0UL, &cg) && cg == 1UL);
		}
	}

	/* 2. Sandboxed require & loadfile + traversal rejection */
	if (script_root[0])
	{
		static char const test_require[] =
			"local m = require 'CMT'\n"
			"assert(m.ok == 42)\n"
			"local ok1 = pcall(function() require '../escape' end)\n"
			"assert(not ok1)\n"
			"local f, err = loadfile('../escape.lua')\n"
			"assert(f == nil and err ~= nil)\n";
		ASSERT_TRUE(ce_lua_load_buffer("test_req", test_require, sizeof(test_require) - 1, script_root, NULL));
	}

	/* 3. Infinite loop watchdog (bare AND wrapped in pcall) */
	{
		static char const test_loop[] =
			"local ok = pcall(function() while true do end end)\n"
			"assert(ok)\n";
		ASSERT_TRUE(!ce_lua_load_buffer("test_loop", test_loop, sizeof(test_loop) - 1, "", NULL));
	}

	/* 4. Memory bomb cap (>16 MiB rejected cleanly without crash) */
	{
		static char const test_mem[] =
			"local t = {}\n"
			"for i = 1, 20000 do t[i] = string.rep('x', 4096) end\n";
		ASSERT_TRUE(!ce_lua_load_buffer("test_mem", test_mem, sizeof(test_mem) - 1, "", NULL));
	}

	/* 5. Extended menu_tags boundary + mod2/mode alias + unit weapon offset 0x2F8 -> 0x2A8 */
	{
		static char const test_compat_reg[] =
			"assert(read_u32(0x4044000C) == 4)\n"
			"local tmode = get_tag('mode', 'characters\\\\cyborg\\\\cyborg')\n"
			"local tmod2 = get_tag('mod2', 'characters\\\\cyborg\\\\cyborg')\n"
			"assert(tmode ~= nil and tmode == tmod2)\n"
			"local p = get_player(0)\n"
			"local uid = read_u32(p + 0x34)\n"
			"local uobj = get_object(uid)\n"
			"assert(uobj ~= nil and read_u32(uobj + 0x2F8) == 0x55550004)\n";
		ce_lua_on_map_unload();
		g_mock_header_tag_count = 4;
		g_mock_tag_count = 5;
		ASSERT_TRUE(ce_lua_load_buffer("test_compat_reg", test_compat_reg, sizeof(test_compat_reg) - 1, "", NULL));
	}

	/* 6. Per-VM repeated error suppression (10 identical tick errors -> at most 3 error logs) */
	{
		static char const test_err_cap[] =
			"set_callback('tick', function() error('boom_repeat') end)\n";
		int k;
		unsigned long logs_before;
		ce_lua_on_map_unload();
		ASSERT_TRUE(ce_lua_load_buffer("test_err_cap", test_err_cap, sizeof(test_err_cap) - 1, "", NULL));
		logs_before = g_log_count;
		for (k = 0; k < 10; k++)
			ce_lua_on_tick();
		ASSERT_TRUE((g_log_count - logs_before) == 3UL);
		ASSERT_TRUE(strstr(g_last_log, "suppressing repeated") != NULL);
	}

	/* 7. Phase 1 security & stability regressions */
	{
		static char const test_sec[] =
			"assert(string.dump == nil)\n"
			"assert(collectgarbage == nil)\n"
			"local bf = load('\\27Lua\\0')\n"
			"assert(bf == nil)\n"
			"local ok_gc = pcall(function() setmetatable({}, { __gc = function() end }) end)\n"
			"assert(not ok_gc)\n"
			"local ok_date = pcall(function() return os.date('%Q') end)\n"
			"assert(not ok_date)\n"
			"local tid = nil\n"
			"tid = opence.timers.after(1, function()\n"
			"    opence.timers.cancel(tid)\n"
			"    opence.timers.after(1, function() opence.console.hud('TIMER_REALLOC_OK') end)\n"
			"end)\n"
			"local p = get_player(0)\n"
			"local uobj = get_object(read_u32(p + 0x34))\n"
			"assert(uobj ~= nil)\n"
			"write_u32(uobj + 0xB4, 1)\n"
			"write_u32(uobj + 0x10C, 0x1234)\n"
			"write_u32(uobj + 0x144, 0x5678)\n";
		unsigned long denied_before;

		ce_lua_on_map_unload();
		ASSERT_TRUE(ce_lua_active_script_count() == 0);
		ASSERT_TRUE(ce_lua_on_console_command("lua_reload") == TRUE);
		ASSERT_TRUE(strstr(g_last_log, "No active map") != NULL || g_last_hud[0] != '\0' || ce_lua_active_script_count() == 0);

		ce_lua_on_map_load("spv34\\spv3a10");
		denied_before = ce_lua_vmem_get_denied_ops();
		memset(g_last_hud, 0, sizeof(g_last_hud));
		ASSERT_TRUE(ce_lua_load_buffer("test_sec", test_sec, sizeof(test_sec) - 1, "", "spv34\\spv3a10"));
		ASSERT_TRUE(ce_lua_vmem_get_denied_ops() >= denied_before + 3UL);
		ce_lua_on_tick();
		ce_lua_on_tick();
		ASSERT_TRUE(strcmp(g_last_hud, "TIMER_REALLOC_OK") == 0);
	}

	ce_lua_dispose();
	ASSERT_TRUE(ce_lua_active_script_count() == 0);
	printf("ce_lua_test: ALL TESTS PASSED (denied_ops=%lu)\n", ce_lua_vmem_get_denied_ops());
	return 0;
}
