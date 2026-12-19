/*
CE_LUA.C

Dual sandboxed Lua 5.4.9 (LUA_COMPAT_5_3) scripting engine for OpenCE:
- Multi-VM isolated execution (16 MiB per-VM cap, 250k instruction watchdog)
- Chimera 2.042/2.056 compatibility routed strictly through ce_lua_vmem
- Portable opence.* API (map, events, timers, console, hs, players,
  objects, tags, opensauce, sandbox)
*/

#include "ce_lua.h"
#include "ce_lua_vmem.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* port/linux/game C files compile with -std=gnu89 -D__STRICT_ANSI__, whereas
port/third_party/lua54 C files compile with -std=gnu99 where <limits.h> defines
LLONG_MAX and selects 64-bit long long for lua_Integer; match that ABI. */
#ifndef LLONG_MAX
#define LLONG_MAX 9223372036854775807LL
#endif
#ifndef LLONG_MIN
#define LLONG_MIN (-LLONG_MAX - 1LL)
#endif
#ifndef ULLONG_MAX
#define ULLONG_MAX 18446744073709551615ULL
#endif

#include "../../third_party/lua54/lua.h"
#include "../../third_party/lua54/lualib.h"
#include "../../third_party/lua54/lauxlib.h"

#ifndef CE_LUA_STANDALONE_TEST
#include "cache/cache_files.h"
#include "errors.h"
#include "game/game.h"
#include "game/game_engine.h"
#include "game/players.h"
#include "hs/hs.h"
#include "hs/hs_scenario_definitions.h"
#include "interface/hud_messaging.h"
#include "interface/terminal.h"
#include "main/console.h"
#include "main/main.h"
#include "memory/data.h"
#include "networking/network_game_globals.h"
#include "objects/objects.h"
#include "objects/object_types.h"
#include "tag_files/tag_groups.h"
#include "units/units.h"
#include "cache_subengine.h"
#include "opensauce_hs.h"

#include "../src/port_config.h"

extern void platform_log(char const *format, ...);
extern char const *platform_data_root(void);
extern char const *platform_save_root(void);
extern int platform_enum_host_files(char const *host_dir,
	void (*callback)(char const *name, void *context), void *context);
extern char *platform_read_host_file(char const *host_path, size_t max_bytes, size_t *out_size);
extern void platform_free_host_buffer(void *buffer);

extern struct data_array *player_data;
extern short hs_runtime_port_scenario_boolean(char const *name);
#else
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#endif
#endif

enum
{
	CE_LUA_MAX_SCRIPTS = 16,
	CE_LUA_MAX_CALLBACKS = 64,
	CE_LUA_MAX_TIMERS = 64,
	CE_LUA_MEM_LIMIT = 16 * 1024 * 1024,
	CE_LUA_MAX_INSTRUCTIONS = 250000,
	CE_LUA_MAX_CONSECUTIVE_TIMEOUTS = 3,
	CE_LUA_MAX_SPAWNS_PER_TICK = 8,
	CE_LUA_PATH_CAP = 512
};

enum ce_lua_event_kind
{
	CE_LUA_EVT_MAP_LOAD = 0,
	CE_LUA_EVT_UNLOAD,
	CE_LUA_EVT_PRETICK,
	CE_LUA_EVT_TICK,
	CE_LUA_EVT_PREFRAME,
	CE_LUA_EVT_FRAME,
	CE_LUA_EVT_COMMAND,
	CE_LUA_EVT_COUNT
};

struct ce_lua_callback_slot
{
	boolean used;
	long handle;
	int event;
	int priority;
	int fn_ref;
	char global_name[96];
};

struct ce_lua_timer_slot
{
	boolean used;
	long id;
	long interval_ticks;
	long remaining_ticks;
	boolean repeating;
	int fn_ref;
	char global_name[96];
	int arg_refs[4];
	int arg_count;
};

struct ce_lua_script_vm
{
	boolean active;
	boolean disabled;
	lua_State *L;
	size_t mem_used;
	boolean watchdog_tripped;
	int call_depth;
	int consecutive_timeouts;
	char name[128];
	char root_dir[CE_LUA_PATH_CAP];
	struct ce_lua_callback_slot callbacks[CE_LUA_MAX_CALLBACKS];
	struct ce_lua_timer_slot timers[CE_LUA_MAX_TIMERS];
	long next_cb_handle;
	long next_timer_id;
	char last_err[256];
	unsigned long last_err_repeat;
};

struct ce_lua_manager_state
{
	struct ce_lua_script_vm scripts[CE_LUA_MAX_SCRIPTS];
	boolean is_opensauce;
	boolean is_downloaded;
	char map_full[256];
	char map_leaf[128];
	long spawns_this_tick;
	long active_script_idx;
};

static struct ce_lua_manager_state g_lua_mgr;

/* ---------- host bridge shims for standalone tests */

#ifdef CE_LUA_STANDALONE_TEST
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
static struct ce_lua_test_hooks g_test_hooks;
void ce_lua_set_test_hooks(struct ce_lua_test_hooks const *hooks)
{
	if (hooks)
		g_test_hooks = *hooks;
	else
		memset(&g_test_hooks, 0, sizeof(g_test_hooks));
}
#endif

static void lua_host_log(char const *fmt, ...)
{
	char buf[1024];
	va_list args;

	va_start(args, fmt);
	vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);
	buf[sizeof(buf) - 1] = '\0';
#ifndef CE_LUA_STANDALONE_TEST
	platform_log("%s", buf);
	error(_error_silent, "%s", buf);
#else
	if (g_test_hooks.on_log)
		g_test_hooks.on_log(buf);
#endif
}

static void lua_host_console_print(char const *msg, float r, float g, float b)
{
#ifndef CE_LUA_STANDALONE_TEST
	real_argb_color color;
	color.alpha = 1.0f;
	color.red = (r >= 0.0f && r <= 1.0f) ? r : 1.0f;
	color.green = (g >= 0.0f && g <= 1.0f) ? g : 1.0f;
	color.blue = (b >= 0.0f && b <= 1.0f) ? b : 1.0f;
	terminal_printf(&color, "%s", msg ? msg : "");
#else
	(void)r; (void)g; (void)b;
	if (g_test_hooks.on_log)
		g_test_hooks.on_log(msg ? msg : "");
#endif
}

static void lua_host_hud_print(char const *msg)
{
#ifndef CE_LUA_STANDALONE_TEST
	wchar_t wbuf[256];
	size_t i;
	if (!msg)
		return;
	for (i = 0; i + 1 < 256 && msg[i]; i++)
		wbuf[i] = (wchar_t)(unsigned char)msg[i];
	wbuf[i] = L'\0';
	hud_print_message(0, wbuf);
#else
	if (g_test_hooks.on_hud)
		g_test_hooks.on_hud(msg ? msg : "");
#endif
}

/* ---------- string & path sandbox helpers */

static int lua_stricmp(char const *a, char const *b)
{
	unsigned char ca;
	unsigned char cb;

	if (!a && !b) return 0;
	if (!a) return -1;
	if (!b) return 1;
	while (*a && *b)
	{
		ca = (unsigned char)tolower((unsigned char)*a++);
		cb = (unsigned char)tolower((unsigned char)*b++);
		if (ca != cb)
			return (int)ca - (int)cb;
	}
	return (int)(unsigned char)tolower((unsigned char)*a) -
		(int)(unsigned char)tolower((unsigned char)*b);
}

static int lua_strnicmp(char const *a, char const *b, size_t n)
{
	size_t i;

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

static void extract_map_leaf(char const *scenario_name, char *out_leaf, size_t out_size)
{
	char const *leaf = scenario_name ? scenario_name : "";
	char const *p;
	size_t len;

	for (p = leaf; *p; p++)
	{
		if (*p == '\\' || *p == '/')
			leaf = p + 1;
	}
	len = strlen(leaf);
	if (len > 5 && lua_stricmp(leaf + len - 5, ".yelo") == 0)
		len -= 5;
	else if (len > 4 && lua_stricmp(leaf + len - 4, ".map") == 0)
		len -= 4;
	if (len >= out_size)
		len = out_size - 1;
	{
		size_t i;
		for (i = 0; i < len; i++)
			out_leaf[i] = (char)tolower((unsigned char)leaf[i]);
		out_leaf[len] = '\0';
	}
}

static int sanitize_relative_path(char const *raw, char *out_clean, size_t out_size)
{
	size_t i;
	size_t o = 0;

	if (!raw || !raw[0] || !out_clean || out_size < 4)
		return 0;
	if (raw[0] == '/' || raw[0] == '\\')
		return 0;
	if (strchr(raw, ':') != NULL)
		return 0;
	if (strstr(raw, "..") != NULL)
		return 0;

	for (i = 0; raw[i]; i++)
	{
		char c = raw[i];
		if ((unsigned char)c < 0x20U)
			return 0;
		if (c == '\\')
			c = '/';
		if (o + 1 >= out_size)
			return 0;
		out_clean[o++] = c;
	}
	out_clean[o] = '\0';
	return o > 0;
}

static int ends_with_ci(char const *s, char const *suffix)
{
	size_t slen;
	size_t flen;

	if (!s || !suffix)
		return 0;
	slen = strlen(s);
	flen = strlen(suffix);
	if (slen < flen)
		return 0;
	return lua_stricmp(s + slen - flen, suffix) == 0;
}

struct enum_match_ctx
{
	char const *target;
	char matched[256];
	int found;
};

static void enum_match_cb(char const *name, void *ctx_ptr)
{
	struct enum_match_ctx *ctx = (struct enum_match_ctx *)ctx_ptr;
	if (!ctx->found && lua_stricmp(name, ctx->target) == 0)
	{
		ctx->found = 1;
		snprintf(ctx->matched, sizeof(ctx->matched), "%s", name);
		ctx->matched[sizeof(ctx->matched) - 1] = '\0';
	}
}

static int enum_dir_files(char const *dir, void (*cb)(char const *, void *), void *ctx)
{
#ifndef CE_LUA_STANDALONE_TEST
	return platform_enum_host_files(dir, cb, ctx);
#elif defined(_WIN32)
	char pat[CE_LUA_PATH_CAP];
	WIN32_FIND_DATAA fd;
	HANDLE h;
	snprintf(pat, sizeof(pat), "%s\\*", dir);
	h = FindFirstFileA(pat, &fd);
	if (h == INVALID_HANDLE_VALUE)
		return 0;
	do
	{
		if (strcmp(fd.cFileName, ".") != 0 && strcmp(fd.cFileName, "..") != 0)
			cb(fd.cFileName, ctx);
	}
	while (FindNextFileA(h, &fd));
	FindClose(h);
	return 1;
#else
	DIR *d = opendir(dir);
	struct dirent *ent;
	if (!d)
		return 0;
	while ((ent = readdir(d)) != NULL)
	{
		if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0)
			cb(ent->d_name, ctx);
	}
	closedir(d);
	return 1;
#endif
}

/* Case-insensitive segment-by-segment resolution under a trusted root directory. */
static int resolve_ci_under_root(char const *root, char const *rel, char *out_path, size_t out_size)
{
	char cur[CE_LUA_PATH_CAP];
	char clean[CE_LUA_PATH_CAP];
	char const *p;

	if (!root || !root[0] || !sanitize_relative_path(rel, clean, sizeof(clean)))
		return 0;
	snprintf(cur, sizeof(cur), "%s", root);
	cur[sizeof(cur) - 1] = '\0';

	p = clean;
	while (*p)
	{
		char seg[256];
		char const *slash = strchr(p, '/');
		size_t seglen = slash ? (size_t)(slash - p) : strlen(p);
		struct enum_match_ctx mctx;
		size_t curlen;

		if (seglen == 0 || seglen >= sizeof(seg))
			return 0;
		memcpy(seg, p, seglen);
		seg[seglen] = '\0';

		mctx.target = seg;
		mctx.matched[0] = '\0';
		mctx.found = 0;
		enum_dir_files(cur, enum_match_cb, &mctx);
		if (!mctx.found)
			return 0;

		curlen = strlen(cur);
		if (curlen + 1 + strlen(mctx.matched) + 1 > sizeof(cur))
			return 0;
		cur[curlen] = '/';
		snprintf(cur + curlen + 1, sizeof(cur) - curlen - 1, "%s", mctx.matched);
		p = slash ? (slash + 1) : (p + seglen);
	}

	if (strlen(cur) >= out_size)
		return 0;
	snprintf(out_path, out_size, "%s", cur);
	return 1;
}

static char *read_entire_text_file(char const *path, size_t *out_len)
{
#ifndef CE_LUA_STANDALONE_TEST
	return platform_read_host_file(path, 2U * 1024U * 1024U, out_len);
#else
	FILE *f;
	long sz;
	char *buf;
	size_t n;

	if (!path || !path[0])
		return NULL;
	f = fopen(path, "rb");
	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) != 0)
	{
		fclose(f);
		return NULL;
	}
	sz = ftell(f);
	if (sz < 0 || sz > 2 * 1024 * 1024L || fseek(f, 0, SEEK_SET) != 0)
	{
		fclose(f);
		return NULL;
	}
	buf = (char *)malloc((size_t)sz + 1);
	if (!buf)
	{
		fclose(f);
		return NULL;
	}
	n = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;
	fclose(f);
	buf[n] = '\0';
	if (out_len)
		*out_len = n;
	return buf;
#endif
}

static void free_entire_text_file(char *buf)
{
#ifndef CE_LUA_STANDALONE_TEST
	platform_free_host_buffer(buf);
#else
	free(buf);
#endif
}

/* ---------- vm allocator, watchdog & error guard */

static struct ce_lua_script_vm *vm_from_state(lua_State *L)
{
	struct ce_lua_script_vm *ud = NULL;
	lua_getallocf(L, (void **)&ud);
	return ud;
}

static void *ce_lua_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
	struct ce_lua_script_vm *vm = (struct ce_lua_script_vm *)ud;
	size_t prev = ptr ? osize : 0;

	if (nsize == 0)
	{
		if (ptr)
		{
			if (vm)
			{
				if (vm->mem_used >= prev)
					vm->mem_used -= prev;
				else
					vm->mem_used = 0;
			}
			free(ptr);
		}
		return NULL;
	}
	if (vm && nsize > prev)
	{
		size_t delta = nsize - prev;
		if (delta > CE_LUA_MEM_LIMIT || vm->mem_used > CE_LUA_MEM_LIMIT - delta)
			return NULL;
	}
	{
		void *next = realloc(ptr, nsize);
		if (next && vm)
		{
			if (nsize >= prev)
				vm->mem_used += (nsize - prev);
			else if (vm->mem_used >= (prev - nsize))
				vm->mem_used -= (prev - nsize);
			else
				vm->mem_used = 0;
		}
		return next;
	}
}

static void ce_lua_watchdog(lua_State *L, lua_Debug *ar)
{
	struct ce_lua_script_vm *vm = vm_from_state(L);
	(void)ar;
	if (vm)
		vm->watchdog_tripped = TRUE;
	lua_sethook(L, ce_lua_watchdog, LUA_MASKCOUNT, 1);
	luaL_error(L, "script exceeded %d VM instructions (infinite loop protection)", CE_LUA_MAX_INSTRUCTIONS);
}

static int ce_lua_pcall_guarded(struct ce_lua_script_vm *vm, int nargs, int nresults, char const *where)
{
	int rc;
	boolean outer;

	if (!vm || !vm->L)
		return LUA_ERRRUN;
	if (vm->disabled)
	{
		int top = lua_gettop(vm->L);
		int drop = nargs + 1;
		if (drop > 0 && top > 0)
			lua_pop(vm->L, drop <= top ? drop : top);
		return LUA_ERRRUN;
	}

	outer = (vm->call_depth == 0);
	if (outer)
	{
		vm->watchdog_tripped = FALSE;
		lua_sethook(vm->L, ce_lua_watchdog, LUA_MASKCOUNT, CE_LUA_MAX_INSTRUCTIONS);
	}
	vm->call_depth++;
	rc = lua_pcall(vm->L, nargs, nresults, 0);
	vm->call_depth--;
	if (outer)
		lua_sethook(vm->L, NULL, 0, 0);

	if (rc != LUA_OK)
	{
		char const *err = lua_tostring(vm->L, -1);
		char const *msg = err ? err : "unknown error";
		char cur_err[256];

		snprintf(cur_err, sizeof(cur_err), "%s", msg);
		cur_err[sizeof(cur_err) - 1] = '\0';
		if (strcmp(vm->last_err, cur_err) == 0)
		{
			vm->last_err_repeat++;
			if (vm->last_err_repeat <= 2UL)
				lua_host_log("[ce_lua:%s] %s: %s", vm->name, where ? where : "error", msg);
			else if (vm->last_err_repeat == 3UL)
				lua_host_log("[ce_lua:%s] suppressing repeated %s error: %s",
					vm->name, where ? where : "error", msg);
		}
		else
		{
			snprintf(vm->last_err, sizeof(vm->last_err), "%s", cur_err);
			vm->last_err_repeat = 1UL;
			lua_host_log("[ce_lua:%s] %s: %s", vm->name, where ? where : "error", msg);
		}
		lua_pop(vm->L, 1);
	}
	if (outer)
	{
		if (vm->watchdog_tripped)
		{
			vm->consecutive_timeouts++;
			if (vm->consecutive_timeouts >= CE_LUA_MAX_CONSECUTIVE_TIMEOUTS)
			{
				vm->disabled = TRUE;
				lua_host_log("[ce_lua:%s] disabled after %d consecutive timeouts",
					vm->name, CE_LUA_MAX_CONSECUTIVE_TIMEOUTS);
			}
		}
		else if (rc == LUA_OK)
		{
			vm->consecutive_timeouts = 0;
		}
	}
	return rc;
}

static void ce_lua_sync_globals(struct ce_lua_script_vm *vm)
{
	lua_State *L;

	if (!vm || !vm->L)
		return;
	L = vm->L;
	lua_pushstring(L, g_lua_mgr.map_leaf);
	lua_setglobal(L, "map");
	lua_pushboolean(L, 1);
	lua_setglobal(L, "GAME_CE");
#ifndef CE_LUA_STANDALONE_TEST
	lua_pushstring(L, game_connection() == _game_connection_local ? "local" :
		(game_connection() == _game_connection_network_server ? "dedicated" : "client"));
	lua_setglobal(L, "server_type");
	lua_pushboolean(L, game_time_get_paused() ? 1 : 0);
	lua_setglobal(L, "game_is_paused");
	lua_pushinteger(L, 0);
	lua_setglobal(L, "local_player_index");
#else
	lua_pushstring(L, "local");
	lua_setglobal(L, "server_type");
	lua_pushboolean(L, 0);
	lua_setglobal(L, "game_is_paused");
	lua_pushinteger(L, 0);
	lua_setglobal(L, "local_player_index");
#endif
}

/* ---------- pure c bit32 library (lua 5.2/5.3 back-compat) */

static unsigned long bit32_arg(lua_State *L, int idx)
{
	lua_Integer v = luaL_checkinteger(L, idx);
	return (unsigned long)(v & 0xFFFFFFFFUL);
}

static int l_bit32_band(lua_State *L)
{
	int n = lua_gettop(L);
	unsigned long res = 0xFFFFFFFFUL;
	int i;
	for (i = 1; i <= n; i++)
		res &= bit32_arg(L, i);
	lua_pushinteger(L, (lua_Integer)res);
	return 1;
}

static int l_bit32_bor(lua_State *L)
{
	int n = lua_gettop(L);
	unsigned long res = 0UL;
	int i;
	for (i = 1; i <= n; i++)
		res |= bit32_arg(L, i);
	lua_pushinteger(L, (lua_Integer)res);
	return 1;
}

static int l_bit32_bxor(lua_State *L)
{
	int n = lua_gettop(L);
	unsigned long res = 0UL;
	int i;
	for (i = 1; i <= n; i++)
		res ^= bit32_arg(L, i);
	lua_pushinteger(L, (lua_Integer)res);
	return 1;
}

static int l_bit32_bnot(lua_State *L)
{
	unsigned long res = (~bit32_arg(L, 1)) & 0xFFFFFFFFUL;
	lua_pushinteger(L, (lua_Integer)res);
	return 1;
}

static int l_bit32_btest(lua_State *L)
{
	int n = lua_gettop(L);
	unsigned long res = 0xFFFFFFFFUL;
	int i;
	for (i = 1; i <= n; i++)
		res &= bit32_arg(L, i);
	lua_pushboolean(L, res != 0UL);
	return 1;
}

static int l_bit32_lshift(lua_State *L)
{
	unsigned long v = bit32_arg(L, 1);
	lua_Integer d = luaL_checkinteger(L, 2);
	unsigned long res = 0UL;
	if (d >= 0 && d < 32) res = (v << (unsigned int)d) & 0xFFFFFFFFUL;
	else if (d < 0 && d > -32) res = v >> (unsigned int)(-d);
	lua_pushinteger(L, (lua_Integer)res);
	return 1;
}

static int l_bit32_rshift(lua_State *L)
{
	unsigned long v = bit32_arg(L, 1);
	lua_Integer d = luaL_checkinteger(L, 2);
	unsigned long res = 0UL;
	if (d >= 0 && d < 32) res = v >> (unsigned int)d;
	else if (d < 0 && d > -32) res = (v << (unsigned int)(-d)) & 0xFFFFFFFFUL;
	lua_pushinteger(L, (lua_Integer)res);
	return 1;
}

static int l_bit32_arshift(lua_State *L)
{
	unsigned long v = bit32_arg(L, 1);
	lua_Integer d = luaL_checkinteger(L, 2);
	unsigned long res;
	if (d < 0)
	{
		res = (d > -32) ? ((v << (unsigned int)(-d)) & 0xFFFFFFFFUL) : 0UL;
	}
	else if (d >= 32)
	{
		res = (v & 0x80000000UL) ? 0xFFFFFFFFUL : 0UL;
	}
	else
	{
		if (v & 0x80000000UL)
			res = (v >> (unsigned int)d) | (~(0xFFFFFFFFUL >> (unsigned int)d));
		else
			res = v >> (unsigned int)d;
		res &= 0xFFFFFFFFUL;
	}
	lua_pushinteger(L, (lua_Integer)res);
	return 1;
}

static void register_bit32_lib(lua_State *L)
{
	static luaL_Reg const regs[] = {
		{ "band", l_bit32_band },
		{ "bor", l_bit32_bor },
		{ "bxor", l_bit32_bxor },
		{ "bnot", l_bit32_bnot },
		{ "btest", l_bit32_btest },
		{ "lshift", l_bit32_lshift },
		{ "rshift", l_bit32_rshift },
		{ "arshift", l_bit32_arshift },
		{ NULL, NULL }
	};
	luaL_newlib(L, regs);
	lua_setglobal(L, "bit32");
}

/* ---------- sandboxed os, io, require, loadfile, dofile */

static int l_os_clock(lua_State *L)
{
	lua_pushnumber(L, (lua_Number)clock() / (lua_Number)CLOCKS_PER_SEC);
	return 1;
}

static int l_os_time(lua_State *L)
{
	lua_pushinteger(L, (lua_Integer)time(NULL));
	return 1;
}

static int l_os_difftime(lua_State *L)
{
	lua_Integer t2 = luaL_checkinteger(L, 1);
	lua_Integer t1 = luaL_optinteger(L, 2, 0);
	lua_pushnumber(L, difftime((time_t)t2, (time_t)t1));
	return 1;
}

static int l_os_date(lua_State *L)
{
	char const *fmt = luaL_optstring(L, 1, "%c");
	time_t t = (time_t)luaL_optinteger(L, 2, (lua_Integer)time(NULL));
	struct tm *tm_ptr;
	char buf[128];

	if (fmt[0] == '!')
	{
		tm_ptr = gmtime(&t);
		fmt++;
	}
	else
	{
		tm_ptr = localtime(&t);
	}
	{
		static char const allowed[] = "aAbBcdHIjmMpSUwWxXyYZ%";
		char const *p = fmt;
		while (*p)
		{
			if (*p == '%')
			{
				p++;
				if (!*p || strchr(allowed, (unsigned char)*p) == NULL)
					return luaL_argerror(L, 1, "invalid conversion specifier");
			}
			p++;
		}
	}
	if (!tm_ptr || !fmt[0] || strftime(buf, sizeof(buf), fmt, tm_ptr) == 0)
		snprintf(buf, sizeof(buf), "%ld", (long)t);
	lua_pushstring(L, buf);
	return 1;
}

static int l_os_getenv(lua_State *L)
{
	(void)luaL_optstring(L, 1, "");
	lua_pushstring(L, "");
	return 1;
}

static int l_sandbox_denied_nil(lua_State *L)
{
	lua_pushnil(L);
	lua_pushstring(L, "blocked in Content Evolved Lua sandbox");
	return 2;
}

static int l_io_null_write(lua_State *L)
{
	lua_pushvalue(L, 1);
	return 1;
}

static int l_io_null_noop_true(lua_State *L)
{
	lua_pushboolean(L, 1);
	return 1;
}

static int l_io_null_read(lua_State *L)
{
	lua_pushnil(L);
	return 1;
}

static int l_io_handle_read(lua_State *L)
{
	char const *data;
	size_t len;
	lua_Integer pos;
	char const *mode;
	int data_idx;

	lua_getfield(L, 1, "_data");
	data_idx = lua_gettop(L);
	data = lua_tolstring(L, data_idx, &len);
	lua_getfield(L, 1, "_pos");
	pos = lua_tointeger(L, -1);
	lua_pop(L, 1);

	if (!data || pos < 0 || (lua_Unsigned)pos >= (lua_Unsigned)len)
	{
		lua_pop(L, 1);
		lua_pushnil(L);
		return 1;
	}
	mode = luaL_optstring(L, 2, "*l");
	if (strcmp(mode, "*a") == 0 || strcmp(mode, "a") == 0)
	{
		lua_pushlstring(L, data + (size_t)pos, len - (size_t)pos);
		lua_remove(L, data_idx);
		lua_pushinteger(L, (lua_Integer)len);
		lua_setfield(L, 1, "_pos");
		return 1;
	}
	{
		size_t start = (size_t)pos;
		size_t end = start;
		while (end < len && data[end] != '\n' && data[end] != '\r')
			end++;
		lua_pushlstring(L, data + start, end - start);
		lua_remove(L, data_idx);
		if (end < len && data[end] == '\r')
			end++;
		if (end < len && data[end] == '\n')
			end++;
		lua_pushinteger(L, (lua_Integer)end);
		lua_setfield(L, 1, "_pos");
		return 1;
	}
}

static void push_virtual_null_file(lua_State *L)
{
	lua_newtable(L);
	lua_pushcfunction(L, l_io_null_write); lua_setfield(L, -2, "write");
	lua_pushcfunction(L, l_io_null_noop_true); lua_setfield(L, -2, "flush");
	lua_pushcfunction(L, l_io_null_noop_true); lua_setfield(L, -2, "close");
	lua_pushcfunction(L, l_io_null_read); lua_setfield(L, -2, "read");
}

static int l_io_open(lua_State *L)
{
	char const *path = luaL_checkstring(L, 1);
	char const *mode = luaL_optstring(L, 2, "r");
	struct ce_lua_script_vm *vm = vm_from_state(L);
	char resolved[CE_LUA_PATH_CAP];
	char const *rel = path;

	/* Block path traversal or device paths outright unless harmless legacy append/write log */
	if (strchr(mode, 'w') != NULL || strchr(mode, 'a') != NULL || strchr(mode, '+') != NULL)
	{
		/* Legacy global scripts like SPV3 log to USERPROFILE\Documents\...; give virtual sink without disk write. */
		if (strstr(path, "..") != NULL)
			return l_sandbox_denied_nil(L);
		push_virtual_null_file(L);
		return 1;
	}

	if (lua_strnicmp(rel, "lua/", 4) == 0 || lua_strnicmp(rel, "lua\\", 4) == 0)
		rel += 4;
	if (!vm || !vm->root_dir[0])
		return l_sandbox_denied_nil(L);
	if (!ends_with_ci(rel, ".lua") && !ends_with_ci(rel, ".json") && !ends_with_ci(rel, ".txt"))
		return l_sandbox_denied_nil(L);
	if (!resolve_ci_under_root(vm->root_dir, rel, resolved, sizeof(resolved)))
		return l_sandbox_denied_nil(L);

	{
		size_t flen = 0;
		char *text = read_entire_text_file(resolved, &flen);
		if (!text)
			return l_sandbox_denied_nil(L);
		if (flen > (size_t)CE_LUA_MEM_LIMIT ||
			vm->mem_used + flen + 4096UL > (size_t)CE_LUA_MEM_LIMIT)
		{
			free_entire_text_file(text);
			return l_sandbox_denied_nil(L);
		}
		lua_newtable(L);
		lua_pushlstring(L, text, flen);
		lua_setfield(L, -2, "_data");
		lua_pushinteger(L, 0);
		lua_setfield(L, -2, "_pos");
		lua_pushcfunction(L, l_io_handle_read); lua_setfield(L, -2, "read");
		lua_pushcfunction(L, l_io_null_noop_true); lua_setfield(L, -2, "close");
		lua_pushcfunction(L, l_io_null_noop_true); lua_setfield(L, -2, "flush");
		lua_pushcfunction(L, l_sandbox_denied_nil); lua_setfield(L, -2, "write");
		free_entire_text_file(text);
		return 1;
	}
}

static int l_sandbox_loadfile(lua_State *L)
{
	char const *path = luaL_checkstring(L, 1);
	struct ce_lua_script_vm *vm = vm_from_state(L);
	char const *rel = path;
	char resolved[CE_LUA_PATH_CAP];
	char *text;
	size_t len = 0;
	int rc;

	if (lua_strnicmp(rel, "lua/", 4) == 0 || lua_strnicmp(rel, "lua\\", 4) == 0)
		rel += 4;
	if (!vm || !vm->root_dir[0] || !ends_with_ci(rel, ".lua"))
		return l_sandbox_denied_nil(L);
	if (!resolve_ci_under_root(vm->root_dir, rel, resolved, sizeof(resolved)))
		return l_sandbox_denied_nil(L);

	text = read_entire_text_file(resolved, &len);
	if (!text)
		return l_sandbox_denied_nil(L);
	rc = luaL_loadbufferx(L, text, len, path, "t");
	free_entire_text_file(text);
	if (rc != LUA_OK)
	{
		lua_pushnil(L);
		lua_insert(L, -2);
		return 2;
	}
	return 1;
}

static char const *sandbox_load_reader(lua_State *L, void *ud, size_t *size)
{
	(void)ud;
	if (!lua_checkstack(L, 2))
	{
		*size = 0;
		return NULL;
	}
	lua_pushvalue(L, 1);
	lua_call(L, 0, 1);
	if (lua_isnil(L, -1))
	{
		lua_pop(L, 1);
		*size = 0;
		return NULL;
	}
	if (!lua_isstring(L, -1))
		luaL_error(L, "reader function must return a string");
	lua_replace(L, 5);
	return lua_tolstring(L, 5, size);
}

static int l_sandbox_load(lua_State *L)
{
	size_t len = 0;
	char const *s = lua_tolstring(L, 1, &len);
	char const *mode = luaL_optstring(L, 3, "t");
	int has_env = !lua_isnone(L, 4);
	int rc;

	if (strchr(mode, 'b') != NULL)
	{
		lua_pushnil(L);
		lua_pushstring(L, "binary bytecode is blocked in OpenCE Lua sandbox");
		return 2;
	}
	if (s != NULL)
	{
		char const *chunkname = luaL_optstring(L, 2, s);
		rc = luaL_loadbufferx(L, s, len, chunkname, "t");
	}
	else
	{
		char const *chunkname = luaL_optstring(L, 2, "=(load)");
		luaL_checktype(L, 1, LUA_TFUNCTION);
		lua_settop(L, 5);
		rc = lua_load(L, sandbox_load_reader, NULL, chunkname, "t");
	}
	if (rc != LUA_OK)
	{
		lua_pushnil(L);
		lua_insert(L, -2);
		return 2;
	}
	if (has_env)
	{
		lua_pushvalue(L, 4);
		if (!lua_setupvalue(L, -2, 1))
			lua_pop(L, 1);
	}
	return 1;
}

static int l_sandbox_setmetatable(lua_State *L)
{
	int mt_type;

	luaL_checktype(L, 1, LUA_TTABLE);
	mt_type = lua_type(L, 2);
	if (mt_type != LUA_TNIL)
		luaL_checktype(L, 2, LUA_TTABLE);
	if (luaL_getmetafield(L, 1, "__metatable") != LUA_TNIL)
		return luaL_error(L, "cannot change a protected metatable");
	if (mt_type == LUA_TTABLE)
	{
		lua_pushliteral(L, "__gc");
		lua_rawget(L, 2);
		if (!lua_isnil(L, -1))
			return luaL_error(L, "__gc metamethod is blocked in OpenCE Lua sandbox");
		lua_pop(L, 1);
	}
	lua_settop(L, 2);
	lua_setmetatable(L, 1);
	return 1;
}

static int l_sandbox_dofile(lua_State *L)
{
	int top_before = lua_gettop(L);
	if (l_sandbox_loadfile(L) != 1)
		return luaL_error(L, "%s", lua_tostring(L, -1));
	lua_call(L, 0, LUA_MULTRET);
	return lua_gettop(L) - top_before;
}

static int l_sandbox_require(lua_State *L)
{
	char const *mod = luaL_checkstring(L, 1);
	struct ce_lua_script_vm *vm = vm_from_state(L);
	char rel[CE_LUA_PATH_CAP];
	char clean[CE_LUA_PATH_CAP];
	char cand[CE_LUA_PATH_CAP];
	char resolved[CE_LUA_PATH_CAP];
	char *text;
	size_t len = 0;
	size_t i;
	int loaded_idx;
	int loading_idx;

	luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE);
	loaded_idx = lua_gettop(L);
	lua_getfield(L, loaded_idx, mod);
	if (!lua_isnil(L, -1))
		return 1;
	lua_pop(L, 1);

	luaL_getsubtable(L, LUA_REGISTRYINDEX, "_OPENCE_LOADING");
	loading_idx = lua_gettop(L);
	lua_getfield(L, loading_idx, mod);
	if (!lua_isnil(L, -1))
		return luaL_error(L, "circular require detected for module '%s'", mod);
	lua_pop(L, 1);

	if (!vm || !vm->root_dir[0])
		return luaL_error(L, "module '%s' not found (no script root)", mod);

	if (strlen(mod) + 16 >= sizeof(rel))
		return luaL_error(L, "module name too long: '%s'", mod);
	for (i = 0; mod[i]; i++)
		rel[i] = (mod[i] == '.') ? '/' : mod[i];
	rel[i] = '\0';

	if (!sanitize_relative_path(rel, clean, sizeof(clean)))
		return luaL_error(L, "module path rejected by sandbox: '%s'", mod);

	resolved[0] = '\0';
	snprintf(cand, sizeof(cand), "%s.lua", clean);
	if (!resolve_ci_under_root(vm->root_dir, cand, resolved, sizeof(resolved)))
	{
		snprintf(cand, sizeof(cand), "%s/init.lua", clean);
		if (!resolve_ci_under_root(vm->root_dir, cand, resolved, sizeof(resolved)))
			return luaL_error(L, "module '%s' not found under script root", mod);
	}

	text = read_entire_text_file(resolved, &len);
	if (!text)
		return luaL_error(L, "failed to read module '%s'", mod);
	if (luaL_loadbufferx(L, text, len, mod, "t") != LUA_OK)
	{
		free_entire_text_file(text);
		return lua_error(L);
	}
	free_entire_text_file(text);
	lua_pushboolean(L, 1);
	lua_setfield(L, loading_idx, mod);
	lua_pushstring(L, mod);
	if (lua_pcall(L, 1, 1, 0) != LUA_OK)
	{
		lua_pushnil(L);
		lua_setfield(L, loading_idx, mod);
		return lua_error(L);
	}
	if (lua_isnil(L, -1))
	{
		lua_pop(L, 1);
		lua_pushboolean(L, 1);
	}
	lua_pushnil(L);
	lua_setfield(L, loading_idx, mod);
	lua_pushvalue(L, -1);
	lua_setfield(L, loaded_idx, mod);
	return 1;
}

static void register_sandbox_stdlibs(lua_State *L)
{
	luaL_requiref(L, LUA_GNAME, luaopen_base, 1);
	lua_pop(L, 1);
	luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
	lua_pop(L, 1);
	luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1);
	lua_pop(L, 1);
	luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
	lua_pop(L, 1);
	luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1);
	lua_pop(L, 1);
	register_bit32_lib(L);

	/* Ensure removed/unsafe globals stay nil and block bytecode / __gc */
	lua_pushnil(L); lua_setglobal(L, "coroutine");
	lua_pushnil(L); lua_setglobal(L, "debug");
	lua_pushnil(L); lua_setglobal(L, "collectgarbage");
	lua_getglobal(L, "string");
	if (lua_istable(L, -1))
	{
		lua_pushnil(L);
		lua_setfield(L, -2, "dump");
	}
	lua_pop(L, 1);
	lua_pushcfunction(L, l_sandbox_load); lua_setglobal(L, "load");
	lua_pushcfunction(L, l_sandbox_setmetatable); lua_setglobal(L, "setmetatable");

	lua_newtable(L);
	luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE);
	lua_setfield(L, -2, "loaded");
	lua_setglobal(L, "package");
	lua_pushcfunction(L, l_sandbox_require); lua_setglobal(L, "require");
	lua_pushcfunction(L, l_sandbox_loadfile); lua_setglobal(L, "loadfile");
	lua_pushcfunction(L, l_sandbox_dofile); lua_setglobal(L, "dofile");

	lua_newtable(L);
	lua_pushcfunction(L, l_os_clock); lua_setfield(L, -2, "clock");
	lua_pushcfunction(L, l_os_time); lua_setfield(L, -2, "time");
	lua_pushcfunction(L, l_os_difftime); lua_setfield(L, -2, "difftime");
	lua_pushcfunction(L, l_os_date); lua_setfield(L, -2, "date");
	lua_pushcfunction(L, l_os_getenv); lua_setfield(L, -2, "getenv");
	lua_pushcfunction(L, l_sandbox_denied_nil); lua_setfield(L, -2, "execute");
	lua_pushcfunction(L, l_sandbox_denied_nil); lua_setfield(L, -2, "remove");
	lua_pushcfunction(L, l_sandbox_denied_nil); lua_setfield(L, -2, "rename");
	lua_pushcfunction(L, l_sandbox_denied_nil); lua_setfield(L, -2, "exit");
	lua_pushcfunction(L, l_sandbox_denied_nil); lua_setfield(L, -2, "tmpname");
	lua_pushcfunction(L, l_sandbox_denied_nil); lua_setfield(L, -2, "setlocale");
	lua_setglobal(L, "os");

	lua_newtable(L);
	lua_pushcfunction(L, l_io_open); lua_setfield(L, -2, "open");
	lua_pushcfunction(L, l_sandbox_denied_nil); lua_setfield(L, -2, "popen");
	lua_pushcfunction(L, l_sandbox_denied_nil); lua_setfield(L, -2, "tmpfile");
	lua_setglobal(L, "io");
}

/* ---------- chimera virtual memory & entity bindings */

static unsigned long vaddr_arg(lua_State *L, int idx)
{
	lua_Integer v = luaL_checkinteger(L, idx);
	if (v < 0 || v > (lua_Integer)0xFFFFFFFFUL)
		return 0UL;
	return (unsigned long)v;
}

static int l_read_u8(lua_State *L)
{
	unsigned char v = 0;
	if (!ce_lua_vmem_read_u8(vaddr_arg(L, 1), &v))
		return 0;
	lua_pushinteger(L, (lua_Integer)v);
	return 1;
}

static int l_read_i8(lua_State *L)
{
	signed char v = 0;
	if (!ce_lua_vmem_read_i8(vaddr_arg(L, 1), &v))
		return 0;
	lua_pushinteger(L, (lua_Integer)v);
	return 1;
}

static int l_read_u16(lua_State *L)
{
	unsigned short v = 0;
	if (!ce_lua_vmem_read_u16(vaddr_arg(L, 1), &v))
		return 0;
	lua_pushinteger(L, (lua_Integer)v);
	return 1;
}

static int l_read_i16(lua_State *L)
{
	short v = 0;
	if (!ce_lua_vmem_read_i16(vaddr_arg(L, 1), &v))
		return 0;
	lua_pushinteger(L, (lua_Integer)v);
	return 1;
}

static int l_read_u32(lua_State *L)
{
	unsigned long v = 0;
	if (!ce_lua_vmem_read_u32(vaddr_arg(L, 1), &v))
		return 0;
	lua_pushinteger(L, (lua_Integer)v);
	return 1;
}

static int l_read_i32(lua_State *L)
{
	long v = 0;
	if (!ce_lua_vmem_read_i32(vaddr_arg(L, 1), &v))
		return 0;
	lua_pushinteger(L, (lua_Integer)v);
	return 1;
}

static int l_read_f32(lua_State *L)
{
	float v = 0.0f;
	if (!ce_lua_vmem_read_f32(vaddr_arg(L, 1), &v))
		return 0;
	lua_pushnumber(L, (lua_Number)v);
	return 1;
}

static int l_read_bit(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	lua_Integer bit = luaL_checkinteger(L, 2);
	int v = 0;
	if (bit < 0 || bit >= 32 || !ce_lua_vmem_read_bit(addr, (unsigned int)bit, &v))
		return 0;
	lua_pushinteger(L, (lua_Integer)v);
	return 1;
}

static int l_read_string8(lua_State *L)
{
	char buf[512];
	if (!ce_lua_vmem_read_string8(vaddr_arg(L, 1), buf, sizeof(buf)))
		return 0;
	lua_pushstring(L, buf);
	return 1;
}

static int l_write_u8(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	unsigned char v = (unsigned char)(luaL_checkinteger(L, 2) & 0xFF);
	lua_pushboolean(L, ce_lua_vmem_write_u8(addr, v));
	return 1;
}

static int l_write_i8(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	signed char v = (signed char)luaL_checkinteger(L, 2);
	lua_pushboolean(L, ce_lua_vmem_write_i8(addr, v));
	return 1;
}

static int l_write_u16(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	unsigned short v = (unsigned short)(luaL_checkinteger(L, 2) & 0xFFFF);
	lua_pushboolean(L, ce_lua_vmem_write_u16(addr, v));
	return 1;
}

static int l_write_i16(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	short v = (short)luaL_checkinteger(L, 2);
	lua_pushboolean(L, ce_lua_vmem_write_i16(addr, v));
	return 1;
}

static int l_write_u32(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	unsigned long v = (unsigned long)(luaL_checkinteger(L, 2) & 0xFFFFFFFFUL);
	lua_pushboolean(L, ce_lua_vmem_write_u32(addr, v));
	return 1;
}

static int l_write_i32(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	long v = (long)luaL_checkinteger(L, 2);
	lua_pushboolean(L, ce_lua_vmem_write_i32(addr, v));
	return 1;
}

static int l_write_f32(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	float v = (float)luaL_checknumber(L, 2);
	lua_pushboolean(L, ce_lua_vmem_write_f32(addr, v));
	return 1;
}

static int l_write_bit(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	lua_Integer bit = luaL_checkinteger(L, 2);
	int v = lua_isboolean(L, 3) ? lua_toboolean(L, 3) : (luaL_checkinteger(L, 3) != 0);
	if (bit < 0 || bit >= 32)
	{
		lua_pushboolean(L, 0);
		return 1;
	}
	lua_pushboolean(L, ce_lua_vmem_write_bit(addr, (unsigned int)bit, v));
	return 1;
}

static int l_write_string8(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	char const *s = luaL_checkstring(L, 2);
	lua_pushboolean(L, ce_lua_vmem_write_string8(addr, s));
	return 1;
}

static int l_read_vector3d(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	float x = 0.0f, y = 0.0f, z = 0.0f;
	if (!ce_lua_vmem_read_f32(addr + 0x00UL, &x) ||
		!ce_lua_vmem_read_f32(addr + 0x04UL, &y) ||
		!ce_lua_vmem_read_f32(addr + 0x08UL, &z))
	{
		return 0;
	}
	lua_pushnumber(L, (lua_Number)x);
	lua_pushnumber(L, (lua_Number)y);
	lua_pushnumber(L, (lua_Number)z);
	return 3;
}

static int l_write_vector3d(lua_State *L)
{
	unsigned long addr = vaddr_arg(L, 1);
	float x = (float)luaL_checknumber(L, 2);
	float y = (float)luaL_checknumber(L, 3);
	float z = (float)luaL_checknumber(L, 4);
	int ok = 0;

	if ((x == x && (x - x) == 0.0f && fabs((double)x) <= 5000.0) &&
		(y == y && (y - y) == 0.0f && fabs((double)y) <= 5000.0) &&
		(z == z && (z - z) == 0.0f && fabs((double)z) <= 5000.0))
	{
		ok = ce_lua_vmem_write_f32(addr + 0x00UL, x) &&
			ce_lua_vmem_write_f32(addr + 0x04UL, y) &&
			ce_lua_vmem_write_f32(addr + 0x08UL, z);
	}
	lua_pushboolean(L, ok);
	return 1;
}

static unsigned long parse_fourcc(char const *s)
{
	if (!s || strlen(s) < 4)
		return 0UL;
	return ((unsigned long)(unsigned char)s[0] << 24) |
		((unsigned long)(unsigned char)s[1] << 16) |
		((unsigned long)(unsigned char)s[2] << 8) |
		(unsigned long)(unsigned char)s[3];
}

static int tag_entry_matches_group(
	unsigned long entry,
	unsigned long req_group,
	unsigned long g0)
{
	unsigned long p0 = 0;
	unsigned long p1 = 0;

	if (req_group == 0UL || g0 == req_group)
		return 1;
	/* Custom Edition converts gbxmodel ('mod2') to Xbox model ('mode') on load. */
	if ((req_group == 0x6D6F6432UL || req_group == 0x6D6F6465UL) &&
		(g0 == 0x6D6F6432UL || g0 == 0x6D6F6465UL))
		return 1;
	if (ce_lua_vmem_read_u32(entry + 0x04UL, &p0) && p0 == req_group)
		return 1;
	if (ce_lua_vmem_read_u32(entry + 0x08UL, &p1) && p1 == req_group)
		return 1;
	return 0;
}

static long find_tag_index_by_class_and_name(unsigned long group_tag, char const *name)
{
	unsigned long count = 0;
	unsigned long i;

	if (!name || !name[0])
		return -1L;
	if (!ce_lua_vmem_read_u32(CE_LUA_VADDR_TAG_BASE + 0x0C, &count))
		return -1L;
	for (i = 0; i < count && i < 65535UL; i++)
	{
		unsigned long entry = CE_LUA_VADDR_TAG_TABLE_BASE + i * 0x20UL;
		unsigned long g0 = 0;
		unsigned long name_addr = 0;
		unsigned long tid = 0;
		char tname[256];

		if (!ce_lua_vmem_read_u32(entry + 0x00, &g0))
			continue;
		if (!tag_entry_matches_group(entry, group_tag, g0))
			continue;
		if (!ce_lua_vmem_read_u32(entry + 0x10, &name_addr))
			continue;
		if (!ce_lua_vmem_read_string8(name_addr, tname, sizeof(tname)))
			continue;
		if (lua_stricmp(tname, name) == 0)
		{
			if (ce_lua_vmem_read_u32(entry + 0x0C, &tid))
				return (long)tid;
		}
	}
	return -1L;
}

static int l_get_tag(lua_State *L)
{
	unsigned long vaddr = 0;

	if (lua_gettop(L) == 1 && lua_isinteger(L, 1))
	{
		long id = (long)lua_tointeger(L, 1);
		vaddr = ce_lua_vmem_get_tag_vaddr(id);
	}
	else if (lua_gettop(L) >= 2 && lua_isstring(L, 1) && lua_isstring(L, 2))
	{
		unsigned long group_tag = parse_fourcc(lua_tostring(L, 1));
		char const *path = lua_tostring(L, 2);
		long tid = find_tag_index_by_class_and_name(group_tag, path);
		if (tid != -1L)
			vaddr = ce_lua_vmem_get_tag_vaddr(tid);
	}
	if (!vaddr)
		return 0;
	lua_pushinteger(L, (lua_Integer)vaddr);
	return 1;
}

static int l_get_object(lua_State *L)
{
	lua_Integer id = luaL_checkinteger(L, 1);
	unsigned long vaddr = ce_lua_vmem_get_object_vaddr((long)id);
	if (!vaddr)
		return 0;
	lua_pushinteger(L, (lua_Integer)vaddr);
	return 1;
}

static int l_get_player(lua_State *L)
{
	lua_Integer idx = luaL_optinteger(L, 1, 0);
	unsigned long vaddr = ce_lua_vmem_get_player_vaddr((long)idx);
	if (!vaddr)
		return 0;
	lua_pushinteger(L, (lua_Integer)vaddr);
	return 1;
}

static int l_get_dynamic_player(lua_State *L)
{
	lua_Integer idx = luaL_optinteger(L, 1, 0);
	unsigned long pv = ce_lua_vmem_get_player_vaddr((long)idx);
	unsigned long uid = 0;
	unsigned long ov;

	if (!pv || !ce_lua_vmem_read_u32(pv + 0x34UL, &uid))
		return 0;
	if (uid == 0xFFFFFFFFUL)
		return 0;
	ov = ce_lua_vmem_get_object_vaddr((long)uid);
	if (!ov)
		return 0;
	lua_pushinteger(L, (lua_Integer)ov);
	return 1;
}

static int l_player_present(lua_State *L)
{
	lua_Integer idx = luaL_optinteger(L, 1, 0);
	lua_pushboolean(L, ce_lua_vmem_get_player_vaddr((long)idx) != 0);
	return 1;
}

static int l_ticks(lua_State *L)
{
	lua_pushinteger(L, (lua_Integer)ce_lua_vmem_get_ticks());
	return 1;
}

static int l_console_out(lua_State *L)
{
	int n = lua_gettop(L);
	char const *msg;
	float r = 1.0f, g = 1.0f, b = 1.0f;

	if (n < 1)
		return 0;
	msg = luaL_tolstring(L, 1, NULL);
	if (n == 4 && lua_isnumber(L, 2) && lua_isnumber(L, 3) && lua_isnumber(L, 4))
	{
		r = (float)lua_tonumber(L, 2);
		g = (float)lua_tonumber(L, 3);
		b = (float)lua_tonumber(L, 4);
	}
	else if (n >= 5 && lua_isnumber(L, 3) && lua_isnumber(L, 4) && lua_isnumber(L, 5))
	{
		r = (float)lua_tonumber(L, 3);
		g = (float)lua_tonumber(L, 4);
		b = (float)lua_tonumber(L, 5);
	}
	lua_host_console_print(msg, r, g, b);
	lua_pop(L, 1); /* tolstring */
	return 0;
}

static int l_sandbox_print(lua_State *L)
{
	int n = lua_gettop(L);
	char buf[512];
	size_t used = 0;
	int i;

	buf[0] = '\0';
	for (i = 1; i <= n; i++)
	{
		size_t slen = 0;
		char const *s = luaL_tolstring(L, i, &slen);
		if (i > 1 && used + 1 < sizeof(buf))
			buf[used++] = '\t';
		if (s && used + 1 < sizeof(buf))
		{
			size_t copy = slen;
			if (copy > sizeof(buf) - 1 - used)
				copy = sizeof(buf) - 1 - used;
			memcpy(buf + used, s, copy);
			used += copy;
		}
		buf[used] = '\0';
		lua_pop(L, 1);
	}
	lua_host_console_print(buf, 1.0f, 1.0f, 1.0f);
	lua_host_log("[ce_lua] %s", buf);
	return 0;
}

static int l_hud_message(lua_State *L)
{
	char const *msg = luaL_checkstring(L, 1);
	lua_host_hud_print(msg);
	return 0;
}

/* Handle Chimera's legacy (set_digital_forward_throttle <idx> <val>) in C without console noise */
static int try_handle_legacy_throttle_script(char const *expr)
{
	char const *tok;

	if (!expr)
		return 0;
	tok = strstr(expr, "set_digital_forward_throttle");
	if (!tok)
		return 0;

	/* Fast evaluate SPV3 rocket_launcher pattern:
	   if (and (= (unit_data_get_integer ... current_weapon_index) N) (< (... zoom_level) 255)) (set_digital_forward_throttle P V1) (set_digital_forward_throttle P V2) */
	if (strstr(expr, "current_weapon_index") && strstr(expr, "zoom_level"))
	{
		unsigned long pv = ce_lua_vmem_get_player_vaddr(0);
		unsigned long uid = 0;
		unsigned long ov = 0;
		long target_idx = 0;
		float v_true = 0.1f;
		float v_false = 0.0f;
		long p_slot = 3;
		short cur_weap = -1;
		unsigned char cur_zoom = 255;
		char const *eq = strstr(expr, "current_weapon_index)");

		if (eq)
			sscanf(eq + strlen("current_weapon_index)"), " %ld", &target_idx);
		sscanf(tok, "set_digital_forward_throttle %ld %f", &p_slot, &v_true);
		{
			char const *tok2 = strstr(tok + 28, "set_digital_forward_throttle");
			if (tok2)
				sscanf(tok2, "set_digital_forward_throttle %*ld %f", &v_false);
		}
		if (pv && ce_lua_vmem_read_u32(pv + 0x34UL, &uid) && uid != 0xFFFFFFFFUL)
		{
			ov = ce_lua_vmem_get_object_vaddr((long)uid);
			if (ov)
			{
#ifndef CE_LUA_STANDALONE_TEST
				struct unit_datum const *unit = (struct unit_datum const *)object_try_and_get_and_verify_type((long)uid, _object_mask_unit);
				if (unit)
				{
					cur_weap = unit->unit.current_weapon_index;
					cur_zoom = (unsigned char)unit->unit.current_zoom_level;
				}
#else
				(void)ov;
#endif
			}
		}
		ce_lua_vmem_set_digital_forward_throttle(p_slot,
			(cur_weap == (short)target_idx && cur_zoom < 255U) ? v_true : v_false);
		return 1;
	}

	{
		long p_slot = 0;
		float val = 0.0f;
		if (sscanf(tok, "set_digital_forward_throttle %ld %f", &p_slot, &val) == 2)
		{
			ce_lua_vmem_set_digital_forward_throttle(p_slot, val);
			return 1;
		}
	}
	return 0;
}

#ifndef CE_LUA_STANDALONE_TEST
static boolean hs_command_blocked_in_lua(char const *expr)
{
	static char const *const blocked_cmds[] = {
		"profile_reset_campaign",
		"quit",
		"ban",
		"kick",
		"votekick",
		"core_save",
		"core_load",
		"mods_enable",
		"mods_disable",
		"xbox_set_machine_name",
		"player0_look_invert_pitch"
	};
	char const *p = expr;
	boolean in_quotes = FALSE;

	if (!expr)
		return TRUE;
	while (*p)
	{
		if (*p == '"')
		{
			in_quotes = !in_quotes;
			p++;
			continue;
		}
		if (in_quotes || *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '(' || *p == ')')
		{
			p++;
			continue;
		}
		{
			char const *start = p;
			size_t tok_len = 0;
			size_t i;

			while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '(' && *p != ')' && *p != '"')
				p++;
			tok_len = (size_t)(p - start);
			if (tok_len >= 3 && lua_strnicmp(start, "sv_", 3) == 0)
				return TRUE;
			for (i = 0; i < sizeof(blocked_cmds) / sizeof(blocked_cmds[0]); i++)
			{
				size_t blen = strlen(blocked_cmds[i]);
				if (tok_len == blen && lua_strnicmp(start, blocked_cmds[i], blen) == 0)
					return TRUE;
			}
		}
	}
	return FALSE;
}
#endif

static int l_execute_script(lua_State *L)
{
	char const *expr = luaL_checkstring(L, 1);

	if (g_lua_mgr.is_downloaded)
	{
		lua_pushboolean(L, 0);
		return 1;
	}
	if (try_handle_legacy_throttle_script(expr))
	{
		lua_pushboolean(L, 1);
		return 1;
	}
#ifndef CE_LUA_STANDALONE_TEST
	if (network_game_distributed_client() || hs_command_blocked_in_lua(expr))
	{
		lua_pushboolean(L, 0);
		return 1;
	}
	lua_pushboolean(L, hs_compile_and_evaluate(expr) ? 1 : 0);
#else
	lua_pushboolean(L, g_test_hooks.on_hs_eval ? g_test_hooks.on_hs_eval(expr) : 0);
#endif
	return 1;
}

static int l_get_global(lua_State *L)
{
	char const *name = luaL_checkstring(L, 1);
	short gtype = -1;
	long gval = 0;
	int ok = 0;

#ifndef CE_LUA_STANDALONE_TEST
	ok = hs_runtime_port_global_get(name, &gtype, &gval) ? 1 : 0;
#else
	ok = g_test_hooks.on_hs_get ? g_test_hooks.on_hs_get(name, &gtype, &gval) : 0;
#endif
	if (!ok)
		return 0;
	switch (gtype)
	{
	case 5: /* _hs_type_boolean */
		lua_pushboolean(L, (gval & 0xFFL) != 0);
		return 1;
	case 6: /* _hs_type_real */
	{
		float f = 0.0f;
		memcpy(&f, &gval, sizeof(float));
		lua_pushnumber(L, (lua_Number)f);
		return 1;
	}
	case 7: /* _hs_type_short_integer */
		lua_pushinteger(L, (lua_Integer)(short)gval);
		return 1;
	case 8: /* _hs_type_long_integer */
		lua_pushinteger(L, (lua_Integer)gval);
		return 1;
	default:
		return 0;
	}
}

static int l_set_global(lua_State *L)
{
	char const *name = luaL_checkstring(L, 1);
	short gtype = -1;
	long dummy = 0;
	long new_val = 0;
	int ok = 0;

	if (g_lua_mgr.is_downloaded)
	{
		lua_pushboolean(L, 0);
		return 1;
	}
#ifndef CE_LUA_STANDALONE_TEST
	ok = hs_runtime_port_global_get(name, &gtype, &dummy) ? 1 : 0;
#else
	ok = g_test_hooks.on_hs_get ? g_test_hooks.on_hs_get(name, &gtype, &dummy) : 0;
#endif
	if (!ok)
	{
		lua_pushboolean(L, 0);
		return 1;
	}
	switch (gtype)
	{
	case 5:
		new_val = lua_toboolean(L, 2) ? 1L : 0L;
		break;
	case 6:
	{
		float f = (float)luaL_checknumber(L, 2);
		if (f != f || (f - f) != 0.0f)
		{
			lua_pushboolean(L, 0);
			return 1;
		}
		memcpy(&new_val, &f, sizeof(float));
		break;
	}
	case 7:
		new_val = (long)(short)luaL_checkinteger(L, 2);
		break;
	case 8:
		new_val = (long)luaL_checkinteger(L, 2);
		break;
	default:
		lua_pushboolean(L, 0);
		return 1;
	}

#ifndef CE_LUA_STANDALONE_TEST
	ok = hs_runtime_port_global_set(name, gtype, new_val, g_lua_mgr.is_opensauce) ? 1 : 0;
#else
	ok = g_test_hooks.on_hs_set ? g_test_hooks.on_hs_set(name, gtype, new_val, g_lua_mgr.is_opensauce) : 0;
#endif
	lua_pushboolean(L, ok);
	return 1;
}

static int l_spawn_object_common(lua_State *L)
{
	unsigned long group_tag = 0UL;
	char const *path;
	float x, y, z, yaw;

	if (g_lua_mgr.is_downloaded)
		return 0;
	if (lua_isstring(L, 1))
		group_tag = parse_fourcc(lua_tostring(L, 1));
	else if (lua_isinteger(L, 1))
	{
		static unsigned long const type_to_group[10] = {
			'bipd', 'vehi', 'weap', 'eqip', 'garb', 'proj', 'scen', 'mach', 'ctrl', 'lifi'
		};
		lua_Integer ot = lua_tointeger(L, 1);
		if (ot >= 0 && ot < 10)
			group_tag = type_to_group[ot];
	}
	path = luaL_checkstring(L, 2);
	x = (float)luaL_checknumber(L, 3);
	y = (float)luaL_checknumber(L, 4);
	z = (float)luaL_checknumber(L, 5);
	yaw = (float)luaL_optnumber(L, 6, 0.0);

	if (group_tag == 0UL ||
		x != x || (x - x) != 0.0f ||
		y != y || (y - y) != 0.0f ||
		z != z || (z - z) != 0.0f ||
		yaw != yaw || (yaw - yaw) != 0.0f ||
		fabs((double)x) > 5000.0 || fabs((double)y) > 5000.0 || fabs((double)z) > 5000.0)
	{
		return 0;
	}
	if (g_lua_mgr.spawns_this_tick >= CE_LUA_MAX_SPAWNS_PER_TICK)
		return 0;

#ifndef CE_LUA_STANDALONE_TEST
	if (network_game_distributed_client() || !object_header_data || !object_header_data->valid)
		return 0;
	{
		long tag_idx = find_tag_index_by_class_and_name(group_tag, path);
		struct object_placement_data data;
		long obj;

		if (tag_idx == NONE || object_definition_index_to_object_type(tag_idx) == NONE)
			return 0;
		object_placement_data_new(&data, tag_idx, NONE);
		data.position.x = x;
		data.position.y = y;
		data.position.z = z;
		if (yaw != 0.0f)
		{
			data.forward.i = (real)cos((double)yaw);
			data.forward.j = (real)sin((double)yaw);
			data.forward.k = 0.0f;
		}
		obj = object_new(&data);
		if (obj == NONE)
			return 0;
		g_lua_mgr.spawns_this_tick++;
		lua_pushinteger(L, (lua_Integer)obj);
		return 1;
	}
#else
	if (g_test_hooks.on_spawn)
	{
		long obj = g_test_hooks.on_spawn(group_tag, path, x, y, z, yaw);
		if (obj != -1L)
		{
			g_lua_mgr.spawns_this_tick++;
			lua_pushinteger(L, (lua_Integer)obj);
			return 1;
		}
	}
	return 0;
#endif
}

#ifndef CE_LUA_STANDALONE_TEST
static boolean ce_lua_object_contains_player(long obj_id)
{
	struct data_iterator iterator;
	struct player_datum const *p;

	if (!player_data || obj_id == NONE)
		return FALSE;
	data_iterator_new(&iterator, player_data);
	while ((p = (struct player_datum const *)data_iterator_next(&iterator)) != NULL)
	{
		if (p->unit_index != NONE &&
			(p->unit_index == obj_id || object_get_ultimate_parent(p->unit_index) == obj_id))
		{
			return TRUE;
		}
	}
	return FALSE;
}
#endif

static int l_delete_object_common(lua_State *L)
{
	long obj_id = (long)luaL_checkinteger(L, 1);
	if (g_lua_mgr.is_downloaded || obj_id == -1L)
	{
		lua_pushboolean(L, 0);
		return 1;
	}
#ifndef CE_LUA_STANDALONE_TEST
	if (network_game_distributed_client() ||
		!object_header_data || !object_header_data->valid ||
		!object_try_and_get(obj_id) || ce_lua_object_contains_player(obj_id))
	{
		lua_pushboolean(L, 0);
		return 1;
	}
	object_delete(obj_id);
	lua_pushboolean(L, 1);
	return 1;
#else
	lua_pushboolean(L, g_test_hooks.on_delete ? g_test_hooks.on_delete(obj_id) : 0);
	return 1;
#endif
}

/* ---------- callback & timer registration */

static int parse_event_name(char const *name)
{
	if (!name) return -1;
	if (lua_stricmp(name, "map load") == 0 || lua_stricmp(name, "map_load") == 0) return CE_LUA_EVT_MAP_LOAD;
	if (lua_stricmp(name, "unload") == 0 || lua_stricmp(name, "map_unload") == 0) return CE_LUA_EVT_UNLOAD;
	if (lua_stricmp(name, "pretick") == 0 || lua_stricmp(name, "pre_tick") == 0) return CE_LUA_EVT_PRETICK;
	if (lua_stricmp(name, "tick") == 0) return CE_LUA_EVT_TICK;
	if (lua_stricmp(name, "preframe") == 0 || lua_stricmp(name, "pre_frame") == 0) return CE_LUA_EVT_PREFRAME;
	if (lua_stricmp(name, "frame") == 0) return CE_LUA_EVT_FRAME;
	if (lua_stricmp(name, "command") == 0) return CE_LUA_EVT_COMMAND;
	return -1;
}

static long register_callback_common(lua_State *L, int evt, int fn_arg, int prio)
{
	struct ce_lua_script_vm *vm = vm_from_state(L);
	int i;
	int existing = -1;
	int free_idx = -1;
	char const *gname = NULL;

	if (!vm || evt < 0 || evt >= CE_LUA_EVT_COUNT)
		return 0;
	if (lua_isstring(L, fn_arg))
	{
		gname = lua_tostring(L, fn_arg);
		if (!gname || !gname[0])
		{
			/* Empty/cleared callback removes previous string-registered handlers for that event */
			for (i = 0; i < CE_LUA_MAX_CALLBACKS; i++)
			{
				if (vm->callbacks[i].used && vm->callbacks[i].event == evt)
				{
					if (vm->callbacks[i].fn_ref != LUA_NOREF)
						luaL_unref(L, LUA_REGISTRYINDEX, vm->callbacks[i].fn_ref);
					memset(&vm->callbacks[i], 0, sizeof(vm->callbacks[i]));
					vm->callbacks[i].fn_ref = LUA_NOREF;
				}
			}
			return 0;
		}
	}
	else if (!lua_isfunction(L, fn_arg))
	{
		return 0;
	}

	/* In Chimera set_callback(event, fn_name), re-registering an event replaces prior handler for same fn or event */
	for (i = 0; i < CE_LUA_MAX_CALLBACKS; i++)
	{
		if (vm->callbacks[i].used)
		{
			if (gname && vm->callbacks[i].event == evt && vm->callbacks[i].global_name[0])
				existing = i;
		}
		else if (free_idx < 0)
		{
			free_idx = i;
		}
	}
	if (existing >= 0)
		free_idx = existing;
	if (free_idx < 0)
		return 0;

	if (vm->callbacks[free_idx].used && vm->callbacks[free_idx].fn_ref != LUA_NOREF)
		luaL_unref(L, LUA_REGISTRYINDEX, vm->callbacks[free_idx].fn_ref);
	memset(&vm->callbacks[free_idx], 0, sizeof(vm->callbacks[free_idx]));
	vm->callbacks[free_idx].used = TRUE;
	vm->callbacks[free_idx].handle = ++vm->next_cb_handle;
	vm->callbacks[free_idx].event = evt;
	vm->callbacks[free_idx].priority = prio;
	if (gname)
	{
		vm->callbacks[free_idx].fn_ref = LUA_NOREF;
		snprintf(vm->callbacks[free_idx].global_name, sizeof(vm->callbacks[free_idx].global_name), "%s", gname);
	}
	else
	{
		lua_pushvalue(L, fn_arg);
		vm->callbacks[free_idx].fn_ref = luaL_ref(L, LUA_REGISTRYINDEX);
		vm->callbacks[free_idx].global_name[0] = '\0';
	}
	return vm->callbacks[free_idx].handle;
}

static int l_set_callback(lua_State *L)
{
	char const *ename = luaL_checkstring(L, 1);
	int evt = parse_event_name(ename);
	int prio = (int)luaL_optinteger(L, 3, 0);
	long h = register_callback_common(L, evt, 2, prio);
	lua_pushinteger(L, (lua_Integer)h);
	return 1;
}

static void release_timer_slot(lua_State *L, struct ce_lua_timer_slot *tm)
{
	int j;

	if (!tm)
		return;
	if (L && tm->fn_ref != LUA_NOREF)
		luaL_unref(L, LUA_REGISTRYINDEX, tm->fn_ref);
	for (j = 0; j < 4; j++)
	{
		if (L && tm->arg_refs[j] != LUA_NOREF)
			luaL_unref(L, LUA_REGISTRYINDEX, tm->arg_refs[j]);
		tm->arg_refs[j] = LUA_NOREF;
	}
	tm->fn_ref = LUA_NOREF;
	tm->id = 0;
	tm->arg_count = 0;
	tm->global_name[0] = '\0';
	tm->used = FALSE;
}

static long register_timer_common(lua_State *L, long interval_ticks, boolean repeating, int fn_arg, int first_extra)
{
	struct ce_lua_script_vm *vm = vm_from_state(L);
	int free_idx = -1;
	int i;
	int nargs;

	if (!vm)
		return 0;
	if (interval_ticks < 1)
		interval_ticks = 1;
	for (i = 0; i < CE_LUA_MAX_TIMERS; i++)
	{
		if (!vm->timers[i].used)
		{
			free_idx = i;
			break;
		}
	}
	if (free_idx < 0)
		return 0;

	memset(&vm->timers[free_idx], 0, sizeof(vm->timers[free_idx]));
	for (i = 0; i < 4; i++)
		vm->timers[free_idx].arg_refs[i] = LUA_NOREF;
	vm->timers[free_idx].fn_ref = LUA_NOREF;

	if (lua_isstring(L, fn_arg))
	{
		snprintf(vm->timers[free_idx].global_name, sizeof(vm->timers[free_idx].global_name),
			"%s", lua_tostring(L, fn_arg));
	}
	else if (lua_isfunction(L, fn_arg))
	{
		lua_pushvalue(L, fn_arg);
		vm->timers[free_idx].fn_ref = luaL_ref(L, LUA_REGISTRYINDEX);
	}
	else
	{
		return 0;
	}

	nargs = lua_gettop(L) - first_extra + 1;
	if (nargs < 0) nargs = 0;
	if (nargs > 4) nargs = 4;
	for (i = 0; i < nargs; i++)
	{
		lua_pushvalue(L, first_extra + i);
		vm->timers[free_idx].arg_refs[i] = luaL_ref(L, LUA_REGISTRYINDEX);
	}
	vm->timers[free_idx].arg_count = nargs;
	vm->timers[free_idx].used = TRUE;
	vm->timers[free_idx].id = ++vm->next_timer_id;
	vm->timers[free_idx].interval_ticks = interval_ticks;
	vm->timers[free_idx].remaining_ticks = interval_ticks;
	vm->timers[free_idx].repeating = repeating;
	return vm->timers[free_idx].id;
}

static int l_set_timer(lua_State *L)
{
	lua_Number ms = luaL_checknumber(L, 1);
	double raw_ticks;
	long ticks;
	long id;

	if (!(ms == ms) || (ms - ms) != 0.0 || ms < 0.0)
	{
		lua_pushinteger(L, 0);
		return 1;
	}
	raw_ticks = ms / (1000.0 / 30.0) + 0.5;
	if (raw_ticks < 1.0)
		ticks = 1;
	else if (raw_ticks > 2147483647.0)
		ticks = 2147483647L;
	else
		ticks = (long)raw_ticks;
	id = register_timer_common(L, ticks, TRUE, 2, 3);
	lua_pushinteger(L, (lua_Integer)id);
	return 1;
}

static int l_stop_timer(lua_State *L)
{
	struct ce_lua_script_vm *vm = vm_from_state(L);
	long id = (long)luaL_checkinteger(L, 1);
	int i;

	if (!vm || id <= 0)
		return 0;
	for (i = 0; i < CE_LUA_MAX_TIMERS; i++)
	{
		if (vm->timers[i].used && vm->timers[i].id == id)
		{
			release_timer_slot(L, &vm->timers[i]);
			break;
		}
	}
	return 0;
}

/* ---------- modern opence.* lua api */

static int l_opence_map_name(lua_State *L) { lua_pushstring(L, g_lua_mgr.map_leaf); return 1; }
static int l_opence_map_full_name(lua_State *L) { lua_pushstring(L, g_lua_mgr.map_full); return 1; }
static int l_opence_map_is_opensauce(lua_State *L) { lua_pushboolean(L, g_lua_mgr.is_opensauce); return 1; }
static int l_opence_map_is_downloaded(lua_State *L) { lua_pushboolean(L, g_lua_mgr.is_downloaded); return 1; }

static int l_opence_map_difficulty(lua_State *L)
{
	unsigned short d = 1;
	ce_lua_vmem_read_u16(0x006C7B26UL, &d);
	lua_pushinteger(L, (lua_Integer)d);
	return 1;
}

static int l_opence_map_is_paused(lua_State *L)
{
#ifndef CE_LUA_STANDALONE_TEST
	lua_pushboolean(L, game_time_get_paused() ? 1 : 0);
#else
	lua_pushboolean(L, 0);
#endif
	return 1;
}

static int l_opence_events_on(lua_State *L)
{
	char const *ename = luaL_checkstring(L, 1);
	int evt = parse_event_name(ename);
	int prio = (int)luaL_optinteger(L, 3, 0);
	long h = register_callback_common(L, evt, 2, prio);
	if (h == 0)
		return 0;
	lua_pushinteger(L, (lua_Integer)h);
	return 1;
}

static int l_opence_events_off(lua_State *L)
{
	struct ce_lua_script_vm *vm = vm_from_state(L);
	long h = (long)luaL_checkinteger(L, 1);
	int i;

	if (!vm || h <= 0)
	{
		lua_pushboolean(L, 0);
		return 1;
	}
	for (i = 0; i < CE_LUA_MAX_CALLBACKS; i++)
	{
		if (vm->callbacks[i].used && vm->callbacks[i].handle == h)
		{
			if (vm->callbacks[i].fn_ref != LUA_NOREF)
				luaL_unref(L, LUA_REGISTRYINDEX, vm->callbacks[i].fn_ref);
			memset(&vm->callbacks[i], 0, sizeof(vm->callbacks[i]));
			vm->callbacks[i].fn_ref = LUA_NOREF;
			lua_pushboolean(L, 1);
			return 1;
		}
	}
	lua_pushboolean(L, 0);
	return 1;
}

static int l_opence_timers_after(lua_State *L)
{
	long ticks = (long)luaL_checkinteger(L, 1);
	long id = register_timer_common(L, ticks, FALSE, 2, 3);
	lua_pushinteger(L, (lua_Integer)id);
	return 1;
}

static int l_opence_timers_every(lua_State *L)
{
	long ticks = (long)luaL_checkinteger(L, 1);
	long id = register_timer_common(L, ticks, TRUE, 2, 3);
	lua_pushinteger(L, (lua_Integer)id);
	return 1;
}

static int l_opence_players_count(lua_State *L)
{
	long n = 0;
	long i;
	for (i = 0; i < CE_LUA_MAX_VPLAYER_SLOTS; i++)
	{
		if (ce_lua_vmem_get_player_vaddr(i) != 0)
			n++;
	}
	lua_pushinteger(L, (lua_Integer)n);
	return 1;
}

static int l_opence_players_local_index(lua_State *L)
{
	lua_pushinteger(L, 0);
	return 1;
}

static int l_opence_players_get(lua_State *L)
{
	lua_Integer slot = luaL_optinteger(L, 1, 0);
	unsigned long pv = ce_lua_vmem_get_player_vaddr((long)slot);
	unsigned long team = 0, unit_id = 0xFFFFFFFFUL;
	unsigned short kills = 0, deaths = 0;
	float speed = 1.0f, x = 0.0f, y = 0.0f, z = 0.0f;
	char name_buf[32];
	int i;

	if (!pv)
		return 0;
	ce_lua_vmem_read_u32(pv + 0x20UL, &team);
	ce_lua_vmem_read_u32(pv + 0x34UL, &unit_id);
	ce_lua_vmem_read_f32(pv + 0x6CUL, &speed);
	ce_lua_vmem_read_u16(pv + 0x9CUL, &kills);
	ce_lua_vmem_read_u16(pv + 0xAEUL, &deaths);
	ce_lua_vmem_read_f32(pv + 0xF8UL, &x);
	ce_lua_vmem_read_f32(pv + 0xFCUL, &y);
	ce_lua_vmem_read_f32(pv + 0x100UL, &z);
	for (i = 0; i < 12; i++)
	{
		unsigned short ch = 0;
		ce_lua_vmem_read_u16(pv + 0x04UL + (unsigned long)i * 2UL, &ch);
		name_buf[i] = (ch > 0 && ch < 128) ? (char)ch : '\0';
	}
	name_buf[12] = '\0';

	lua_newtable(L);
	lua_pushinteger(L, slot); lua_setfield(L, -2, "slot");
	lua_pushstring(L, name_buf); lua_setfield(L, -2, "name");
	lua_pushinteger(L, (lua_Integer)(long)team); lua_setfield(L, -2, "team");
	lua_pushinteger(L, (lua_Integer)(long)unit_id); lua_setfield(L, -2, "unit_id");
	lua_pushnumber(L, (lua_Number)speed); lua_setfield(L, -2, "speed");
	lua_pushinteger(L, (lua_Integer)kills); lua_setfield(L, -2, "kills");
	lua_pushinteger(L, (lua_Integer)deaths); lua_setfield(L, -2, "deaths");
	lua_pushboolean(L, unit_id != 0xFFFFFFFFUL); lua_setfield(L, -2, "alive");
	lua_pushnumber(L, (lua_Number)x); lua_setfield(L, -2, "x");
	lua_pushnumber(L, (lua_Number)y); lua_setfield(L, -2, "y");
	lua_pushnumber(L, (lua_Number)z); lua_setfield(L, -2, "z");
	return 1;
}

static int l_opence_players_set_speed(lua_State *L)
{
	lua_Integer slot = luaL_checkinteger(L, 1);
	float speed = (float)luaL_checknumber(L, 2);
	unsigned long pv = ce_lua_vmem_get_player_vaddr((long)slot);
	if (!pv)
	{
		lua_pushboolean(L, 0);
		return 1;
	}
	lua_pushboolean(L, ce_lua_vmem_write_f32(pv + 0x6CUL, speed));
	return 1;
}

static int l_opence_objects_exists(lua_State *L)
{
	long id = (long)luaL_checkinteger(L, 1);
	lua_pushboolean(L, ce_lua_vmem_get_object_vaddr(id) != 0);
	return 1;
}

static int l_opence_objects_get(lua_State *L)
{
	long id = (long)luaL_checkinteger(L, 1);
	unsigned long ov = ce_lua_vmem_get_object_vaddr(id);
	float x = 0.0f, y = 0.0f, z = 0.0f, vx = 0.0f, vy = 0.0f, vz = 0.0f, hp = 0.0f, sh = 0.0f;
	unsigned long def_idx = 0xFFFFFFFFUL;
	unsigned short otype = 0;

	if (!ov)
		return 0;
	ce_lua_vmem_read_u32(ov + 0x00UL, &def_idx);
	ce_lua_vmem_read_f32(ov + 0x5CUL, &x);
	ce_lua_vmem_read_f32(ov + 0x60UL, &y);
	ce_lua_vmem_read_f32(ov + 0x64UL, &z);
	ce_lua_vmem_read_f32(ov + 0x68UL, &vx);
	ce_lua_vmem_read_f32(ov + 0x6CUL, &vy);
	ce_lua_vmem_read_f32(ov + 0x70UL, &vz);
	ce_lua_vmem_read_u16(ov + 0xB4UL, &otype);
	ce_lua_vmem_read_f32(ov + 0xE0UL, &hp);
	ce_lua_vmem_read_f32(ov + 0xE4UL, &sh);

	lua_newtable(L);
	lua_pushinteger(L, (lua_Integer)id); lua_setfield(L, -2, "id");
	lua_pushinteger(L, (lua_Integer)(long)def_idx); lua_setfield(L, -2, "tag_id");
	lua_pushinteger(L, (lua_Integer)otype); lua_setfield(L, -2, "type");
	lua_pushnumber(L, (lua_Number)x); lua_setfield(L, -2, "x");
	lua_pushnumber(L, (lua_Number)y); lua_setfield(L, -2, "y");
	lua_pushnumber(L, (lua_Number)z); lua_setfield(L, -2, "z");
	lua_pushnumber(L, (lua_Number)vx); lua_setfield(L, -2, "vx");
	lua_pushnumber(L, (lua_Number)vy); lua_setfield(L, -2, "vy");
	lua_pushnumber(L, (lua_Number)vz); lua_setfield(L, -2, "vz");
	lua_pushnumber(L, (lua_Number)hp); lua_setfield(L, -2, "health");
	lua_pushnumber(L, (lua_Number)sh); lua_setfield(L, -2, "shield");
	return 1;
}

static int l_opence_objects_set_position(lua_State *L)
{
	long id = (long)luaL_checkinteger(L, 1);
	unsigned long ov = ce_lua_vmem_get_object_vaddr(id);
	float x = (float)luaL_checknumber(L, 2);
	float y = (float)luaL_checknumber(L, 3);
	float z = (float)luaL_checknumber(L, 4);
	int ok = 0;
	if (ov &&
		(x == x && (x - x) == 0.0f && fabs((double)x) <= 5000.0) &&
		(y == y && (y - y) == 0.0f && fabs((double)y) <= 5000.0) &&
		(z == z && (z - z) == 0.0f && fabs((double)z) <= 5000.0))
	{
		ok = ce_lua_vmem_write_f32(ov + 0x5CUL, x) &&
			ce_lua_vmem_write_f32(ov + 0x60UL, y) &&
			ce_lua_vmem_write_f32(ov + 0x64UL, z);
	}
	lua_pushboolean(L, ok);
	return 1;
}

static int l_opence_objects_set_velocity(lua_State *L)
{
	long id = (long)luaL_checkinteger(L, 1);
	unsigned long ov = ce_lua_vmem_get_object_vaddr(id);
	float vx = (float)luaL_checknumber(L, 2);
	float vy = (float)luaL_checknumber(L, 3);
	float vz = (float)luaL_checknumber(L, 4);
	int ok = 0;
	if (ov &&
		(vx == vx && (vx - vx) == 0.0f && fabs((double)vx) <= 5000.0) &&
		(vy == vy && (vy - vy) == 0.0f && fabs((double)vy) <= 5000.0) &&
		(vz == vz && (vz - vz) == 0.0f && fabs((double)vz) <= 5000.0))
	{
		ok = ce_lua_vmem_write_f32(ov + 0x68UL, vx) &&
			ce_lua_vmem_write_f32(ov + 0x6CUL, vy) &&
			ce_lua_vmem_write_f32(ov + 0x70UL, vz);
	}
	lua_pushboolean(L, ok);
	return 1;
}

static int l_opence_objects_find_by_tag(lua_State *L)
{
	unsigned long group_tag = parse_fourcc(luaL_checkstring(L, 1));
	char const *path = luaL_checkstring(L, 2);
	long target_tag = find_tag_index_by_class_and_name(group_tag, path);
	unsigned long ot_ptr1 = 0, ot_ptr2 = 0, first_hdr = 0;
	unsigned short max_objs = 0;
	unsigned long i;
	int n = 0;

	lua_newtable(L);
	if (target_tag == -1L)
		return 1;
	if (!ce_lua_vmem_read_u32(CE_LUA_VADDR_OBJ_TABLE_PTR, &ot_ptr1) ||
		!ce_lua_vmem_read_u32(ot_ptr1, &ot_ptr2) ||
		!ce_lua_vmem_read_u16(ot_ptr2 + 0x2EUL, &max_objs) ||
		!ce_lua_vmem_read_u32(ot_ptr2 + 0x34UL, &first_hdr))
	{
		return 1;
	}
	for (i = 0; i < (unsigned long)max_objs && i < (unsigned long)CE_LUA_MAX_VOBJ_SLOTS; i++)
	{
		unsigned short salt = 0;
		unsigned long ov = 0, def_idx = 0;
		if (!ce_lua_vmem_read_u16(first_hdr + i * 12UL, &salt) || salt == 0)
			continue;
		if (!ce_lua_vmem_read_u32(first_hdr + i * 12UL + 0x08UL, &ov) || !ov)
			continue;
		if (ce_lua_vmem_read_u32(ov + 0x00UL, &def_idx) && (long)def_idx == target_tag)
		{
			long full_id = (long)(((unsigned long)salt << 16) | i);
			lua_pushinteger(L, (lua_Integer)full_id);
			lua_rawseti(L, -2, ++n);
		}
	}
	return 1;
}

static int l_opence_tags_count(lua_State *L)
{
	unsigned long count = 0;
	ce_lua_vmem_read_u32(CE_LUA_VADDR_TAG_BASE + 0x0C, &count);
	lua_pushinteger(L, (lua_Integer)count);
	return 1;
}

static int l_opence_tags_find(lua_State *L)
{
	unsigned long group_tag = parse_fourcc(luaL_checkstring(L, 1));
	char const *path = luaL_checkstring(L, 2);
	long tid = find_tag_index_by_class_and_name(group_tag, path);
	unsigned long vaddr;
	unsigned long data_vaddr = 0;

	if (tid == -1L)
		return 0;
	vaddr = ce_lua_vmem_get_tag_vaddr(tid);
	if (!vaddr)
		return 0;
	ce_lua_vmem_read_u32(vaddr + 0x14UL, &data_vaddr);

	lua_newtable(L);
	lua_pushinteger(L, (lua_Integer)tid); lua_setfield(L, -2, "id");
	lua_pushstring(L, path); lua_setfield(L, -2, "path");
	lua_pushinteger(L, (lua_Integer)vaddr); lua_setfield(L, -2, "vaddr");
	lua_pushinteger(L, (lua_Integer)data_vaddr); lua_setfield(L, -2, "data_vaddr");
	return 1;
}

static int l_opence_tags_list(lua_State *L)
{
	unsigned long filter = lua_isstring(L, 1) ? parse_fourcc(lua_tostring(L, 1)) : 0UL;
	unsigned long count = 0;
	unsigned long i;
	int out_i = 0;

	lua_newtable(L);
	if (!ce_lua_vmem_read_u32(CE_LUA_VADDR_TAG_BASE + 0x0C, &count))
		return 1;
	for (i = 0; i < count && i < 65535UL && out_i < 4096; i++)
	{
		unsigned long entry = CE_LUA_VADDR_TAG_TABLE_BASE + i * 0x20UL;
		unsigned long g0 = 0, name_addr = 0, tid = 0;
		char tname[256];
		char gstr[5];

		if (!ce_lua_vmem_read_u32(entry + 0x00, &g0))
			continue;
		if (!tag_entry_matches_group(entry, filter, g0))
			continue;
		if (!ce_lua_vmem_read_u32(entry + 0x10, &name_addr) ||
			!ce_lua_vmem_read_string8(name_addr, tname, sizeof(tname)) ||
			!ce_lua_vmem_read_u32(entry + 0x0C, &tid))
			continue;
		gstr[0] = (char)((g0 >> 24) & 0xFFU);
		gstr[1] = (char)((g0 >> 16) & 0xFFU);
		gstr[2] = (char)((g0 >> 8) & 0xFFU);
		gstr[3] = (char)(g0 & 0xFFU);
		gstr[4] = '\0';

		lua_newtable(L);
		lua_pushinteger(L, (lua_Integer)(long)tid); lua_setfield(L, -2, "id");
		lua_pushstring(L, gstr); lua_setfield(L, -2, "group");
		lua_pushstring(L, tname); lua_setfield(L, -2, "path");
		lua_rawseti(L, -2, ++out_i);
	}
	return 1;
}

static int set_opensauce_pp_kind(lua_State *L, short kind)
{
	float v = (float)luaL_optnumber(L, 1, 1.0);
	if (v != v)
	{
		lua_pushboolean(L, 0);
		return 1;
	}
#ifndef CE_LUA_STANDALONE_TEST
	if (g_lua_mgr.is_downloaded || network_game_distributed_client())
	{
		lua_pushboolean(L, 0);
		return 1;
	}
	opensauce_hs_lua_set_postprocess(kind, v);
#else
	if (g_test_hooks.on_os_pp)
		g_test_hooks.on_os_pp(kind, v);
#endif
	lua_pushboolean(L, 1);
	return 1;
}

static int l_opence_os_visr(lua_State *L) { return set_opensauce_pp_kind(L, 1); }
static int l_opence_os_thermal(lua_State *L) { return set_opensauce_pp_kind(L, 3); }
static int l_opence_os_reflex(lua_State *L) { return set_opensauce_pp_kind(L, 4); }
static int l_opence_os_sprint(lua_State *L) { return set_opensauce_pp_kind(L, 5); }

static int l_opence_sandbox_stats(lua_State *L)
{
	struct ce_lua_script_vm *vm = vm_from_state(L);
	lua_newtable(L);
	lua_pushinteger(L, (lua_Integer)(vm ? vm->mem_used : 0)); lua_setfield(L, -2, "mem_used");
	lua_pushinteger(L, (lua_Integer)CE_LUA_MEM_LIMIT); lua_setfield(L, -2, "mem_limit");
	lua_pushinteger(L, (lua_Integer)CE_LUA_MAX_INSTRUCTIONS); lua_setfield(L, -2, "instruction_limit");
	lua_pushinteger(L, (lua_Integer)ce_lua_vmem_get_denied_ops()); lua_setfield(L, -2, "denied_vmem_ops");
	lua_pushinteger(L, (lua_Integer)ce_lua_active_script_count()); lua_setfield(L, -2, "script_count");
	return 1;
}

static void register_dual_apis(lua_State *L)
{
	/* Chimera 2.042/2.056 compatibility globals */
	lua_pushnumber(L, 2.056); lua_setglobal(L, "clua_version");
	lua_pushcfunction(L, l_read_u8); lua_setglobal(L, "read_u8");
	lua_pushcfunction(L, l_read_u8); lua_setglobal(L, "read_byte");
	lua_pushcfunction(L, l_read_i8); lua_setglobal(L, "read_i8");
	lua_pushcfunction(L, l_read_i8); lua_setglobal(L, "read_char");
	lua_pushcfunction(L, l_read_u16); lua_setglobal(L, "read_u16");
	lua_pushcfunction(L, l_read_u16); lua_setglobal(L, "read_word");
	lua_pushcfunction(L, l_read_i16); lua_setglobal(L, "read_i16");
	lua_pushcfunction(L, l_read_i16); lua_setglobal(L, "read_short");
	lua_pushcfunction(L, l_read_u32); lua_setglobal(L, "read_u32");
	lua_pushcfunction(L, l_read_u32); lua_setglobal(L, "read_dword");
	lua_pushcfunction(L, l_read_i32); lua_setglobal(L, "read_i32");
	lua_pushcfunction(L, l_read_i32); lua_setglobal(L, "read_int");
	lua_pushcfunction(L, l_read_f32); lua_setglobal(L, "read_f32");
	lua_pushcfunction(L, l_read_f32); lua_setglobal(L, "read_float");
	lua_pushcfunction(L, l_read_bit); lua_setglobal(L, "read_bit");
	lua_pushcfunction(L, l_read_string8); lua_setglobal(L, "read_string8");
	lua_pushcfunction(L, l_read_string8); lua_setglobal(L, "read_string");

	lua_pushcfunction(L, l_write_u8); lua_setglobal(L, "write_u8");
	lua_pushcfunction(L, l_write_u8); lua_setglobal(L, "write_byte");
	lua_pushcfunction(L, l_write_i8); lua_setglobal(L, "write_i8");
	lua_pushcfunction(L, l_write_i8); lua_setglobal(L, "write_char");
	lua_pushcfunction(L, l_write_u16); lua_setglobal(L, "write_u16");
	lua_pushcfunction(L, l_write_u16); lua_setglobal(L, "write_word");
	lua_pushcfunction(L, l_write_i16); lua_setglobal(L, "write_i16");
	lua_pushcfunction(L, l_write_i16); lua_setglobal(L, "write_short");
	lua_pushcfunction(L, l_write_u32); lua_setglobal(L, "write_u32");
	lua_pushcfunction(L, l_write_u32); lua_setglobal(L, "write_dword");
	lua_pushcfunction(L, l_write_i32); lua_setglobal(L, "write_i32");
	lua_pushcfunction(L, l_write_i32); lua_setglobal(L, "write_int");
	lua_pushcfunction(L, l_write_f32); lua_setglobal(L, "write_f32");
	lua_pushcfunction(L, l_write_f32); lua_setglobal(L, "write_float");
	lua_pushcfunction(L, l_write_bit); lua_setglobal(L, "write_bit");
	lua_pushcfunction(L, l_write_string8); lua_setglobal(L, "write_string8");
	lua_pushcfunction(L, l_write_string8); lua_setglobal(L, "write_string");
	lua_pushcfunction(L, l_read_vector3d); lua_setglobal(L, "read_vector3d");
	lua_pushcfunction(L, l_write_vector3d); lua_setglobal(L, "write_vector3d");

	lua_pushcfunction(L, l_get_tag); lua_setglobal(L, "get_tag");
	lua_pushcfunction(L, l_get_object); lua_setglobal(L, "get_object");
	lua_pushcfunction(L, l_get_player); lua_setglobal(L, "get_player");
	lua_pushcfunction(L, l_get_dynamic_player); lua_setglobal(L, "get_dynamic_player");
	lua_pushcfunction(L, l_player_present); lua_setglobal(L, "player_present");
	lua_pushcfunction(L, l_ticks); lua_setglobal(L, "ticks");

	lua_pushcfunction(L, l_console_out); lua_setglobal(L, "console_out");
	lua_pushcfunction(L, l_console_out); lua_setglobal(L, "cout");
	lua_pushcfunction(L, l_sandbox_print); lua_setglobal(L, "print");
	lua_pushcfunction(L, l_hud_message); lua_setglobal(L, "hud_message");
	lua_pushcfunction(L, l_execute_script); lua_setglobal(L, "execute_script");
	lua_pushcfunction(L, l_get_global); lua_setglobal(L, "get_global");
	lua_pushcfunction(L, l_set_global); lua_setglobal(L, "set_global");
	lua_pushcfunction(L, l_spawn_object_common); lua_setglobal(L, "spawn_object");
	lua_pushcfunction(L, l_delete_object_common); lua_setglobal(L, "delete_object");
	lua_pushcfunction(L, l_set_callback); lua_setglobal(L, "set_callback");
	lua_pushcfunction(L, l_set_timer); lua_setglobal(L, "set_timer");
	lua_pushcfunction(L, l_stop_timer); lua_setglobal(L, "stop_timer");

	/* opence.* API table */
	lua_newtable(L);
	lua_pushinteger(L, 1); lua_setfield(L, -2, "api_version");
	lua_pushstring(L, "5.4.9"); lua_setfield(L, -2, "lua_version");
	lua_pushboolean(L, 1); lua_setfield(L, -2, "compat_5_3");
	lua_pushboolean(L, 1); lua_setfield(L, -2, "sandboxed");

	lua_newtable(L);
	lua_pushcfunction(L, l_opence_map_name); lua_setfield(L, -2, "name");
	lua_pushcfunction(L, l_opence_map_full_name); lua_setfield(L, -2, "full_name");
	lua_pushcfunction(L, l_opence_map_is_opensauce); lua_setfield(L, -2, "is_opensauce");
	lua_pushcfunction(L, l_opence_map_is_downloaded); lua_setfield(L, -2, "is_downloaded");
	lua_pushcfunction(L, l_opence_map_difficulty); lua_setfield(L, -2, "difficulty");
	lua_pushcfunction(L, l_ticks); lua_setfield(L, -2, "tick");
	lua_pushcfunction(L, l_opence_map_is_paused); lua_setfield(L, -2, "is_paused");
	lua_setfield(L, -2, "map");

	lua_newtable(L);
	lua_pushcfunction(L, l_opence_events_on); lua_setfield(L, -2, "on");
	lua_pushcfunction(L, l_opence_events_off); lua_setfield(L, -2, "off");
	lua_setfield(L, -2, "events");

	lua_newtable(L);
	lua_pushcfunction(L, l_opence_timers_after); lua_setfield(L, -2, "after");
	lua_pushcfunction(L, l_opence_timers_every); lua_setfield(L, -2, "every");
	lua_pushcfunction(L, l_stop_timer); lua_setfield(L, -2, "cancel");
	lua_setfield(L, -2, "timers");

	lua_newtable(L);
	lua_pushcfunction(L, l_sandbox_print); lua_setfield(L, -2, "log");
	lua_pushcfunction(L, l_console_out); lua_setfield(L, -2, "print");
	lua_pushcfunction(L, l_hud_message); lua_setfield(L, -2, "hud");
	lua_pushcfunction(L, l_execute_script); lua_setfield(L, -2, "exec");
	lua_setfield(L, -2, "console");

	lua_newtable(L);
	lua_pushcfunction(L, l_execute_script); lua_setfield(L, -2, "eval");
	lua_pushcfunction(L, l_get_global); lua_setfield(L, -2, "get_global");
	lua_pushcfunction(L, l_set_global); lua_setfield(L, -2, "set_global");
	lua_setfield(L, -2, "hs");

	lua_newtable(L);
	lua_pushcfunction(L, l_opence_players_count); lua_setfield(L, -2, "count");
	lua_pushcfunction(L, l_opence_players_local_index); lua_setfield(L, -2, "local_index");
	lua_pushcfunction(L, l_opence_players_get); lua_setfield(L, -2, "get");
	lua_pushcfunction(L, l_opence_players_set_speed); lua_setfield(L, -2, "set_speed");
	lua_setfield(L, -2, "players");

	lua_newtable(L);
	lua_pushcfunction(L, l_opence_objects_exists); lua_setfield(L, -2, "exists");
	lua_pushcfunction(L, l_opence_objects_get); lua_setfield(L, -2, "get");
	lua_pushcfunction(L, l_opence_objects_set_position); lua_setfield(L, -2, "set_position");
	lua_pushcfunction(L, l_opence_objects_set_velocity); lua_setfield(L, -2, "set_velocity");
	lua_pushcfunction(L, l_spawn_object_common); lua_setfield(L, -2, "spawn");
	lua_pushcfunction(L, l_delete_object_common); lua_setfield(L, -2, "delete");
	lua_pushcfunction(L, l_opence_objects_find_by_tag); lua_setfield(L, -2, "find_by_tag");
	lua_setfield(L, -2, "objects");

	lua_newtable(L);
	lua_pushcfunction(L, l_opence_tags_count); lua_setfield(L, -2, "count");
	lua_pushcfunction(L, l_opence_tags_find); lua_setfield(L, -2, "find");
	lua_pushcfunction(L, l_opence_tags_list); lua_setfield(L, -2, "list");
	lua_setfield(L, -2, "tags");

	lua_newtable(L);
	lua_pushcfunction(L, l_opence_os_visr); lua_setfield(L, -2, "set_visr");
	lua_pushcfunction(L, l_opence_os_thermal); lua_setfield(L, -2, "set_thermal");
	lua_pushcfunction(L, l_opence_os_reflex); lua_setfield(L, -2, "set_reflex");
	lua_pushcfunction(L, l_opence_os_sprint); lua_setfield(L, -2, "set_sprint");
	lua_setfield(L, -2, "opensauce");

	lua_newtable(L);
	lua_pushcfunction(L, l_opence_sandbox_stats); lua_setfield(L, -2, "stats");
	lua_setfield(L, -2, "sandbox");

	lua_setglobal(L, "opence");
}

/* ---------- vm lifecycle & event dispatch */

static void destroy_script_vm(struct ce_lua_script_vm *vm)
{
	if (!vm)
		return;
	vm->disabled = TRUE;
	if (vm->L)
	{
		lua_sethook(vm->L, ce_lua_watchdog, LUA_MASKCOUNT, 1);
		lua_close(vm->L);
		vm->L = NULL;
	}
	memset(vm, 0, sizeof(*vm));
}

static int push_callback_callable(lua_State *L, struct ce_lua_callback_slot const *cb)
{
	if (cb->fn_ref != LUA_NOREF)
	{
		lua_rawgeti(L, LUA_REGISTRYINDEX, cb->fn_ref);
		if (lua_isfunction(L, -1))
			return 1;
		lua_pop(L, 1);
		return 0;
	}
	if (cb->global_name[0])
	{
		lua_getglobal(L, cb->global_name);
		if (lua_isfunction(L, -1))
			return 1;
		lua_pop(L, 1);
		return 0;
	}
	return 0;
}

struct ce_lua_cb_snap
{
	int slot;
	long handle;
	int priority;
};

static int collect_sorted_callbacks(
	struct ce_lua_script_vm const *vm,
	int evt,
	struct ce_lua_cb_snap *out_snap)
{
	int count = 0;
	int c;
	int i;

	for (c = 0; c < CE_LUA_MAX_CALLBACKS; c++)
	{
		if (vm->callbacks[c].used && vm->callbacks[c].event == evt)
		{
			out_snap[count].slot = c;
			out_snap[count].handle = vm->callbacks[c].handle;
			out_snap[count].priority = vm->callbacks[c].priority;
			count++;
		}
	}
	for (i = 1; i < count; i++)
	{
		struct ce_lua_cb_snap key = out_snap[i];
		int j = i - 1;
		while (j >= 0 && out_snap[j].priority > key.priority)
		{
			out_snap[j + 1] = out_snap[j];
			j--;
		}
		out_snap[j + 1] = key;
	}
	return count;
}

static void dispatch_event(int evt, int has_num_arg, lua_Number num_arg)
{
	int s;

	for (s = 0; s < CE_LUA_MAX_SCRIPTS; s++)
	{
		struct ce_lua_script_vm *vm = &g_lua_mgr.scripts[s];
		struct ce_lua_cb_snap snap[CE_LUA_MAX_CALLBACKS];
		int count;
		int i;

		if (!vm->active || !vm->L || vm->disabled)
			continue;
		ce_lua_sync_globals(vm);
		count = collect_sorted_callbacks(vm, evt, snap);
		for (i = 0; i < count; i++)
		{
			struct ce_lua_callback_slot *cb = &vm->callbacks[snap[i].slot];
			if (vm->disabled)
				break;
			if (!cb->used || cb->handle != snap[i].handle || cb->event != evt)
				continue;
			if (!lua_checkstack(vm->L, 4))
				break;
			if (!push_callback_callable(vm->L, cb))
				continue;
			if (has_num_arg)
				lua_pushnumber(vm->L, num_arg);
			ce_lua_pcall_guarded(vm, has_num_arg ? 1 : 0, 0, "callback");
			if (vm->disabled)
				break;
		}
	}
}

static void tick_all_timers(void)
{
	int s;

	for (s = 0; s < CE_LUA_MAX_SCRIPTS; s++)
	{
		struct ce_lua_script_vm *vm = &g_lua_mgr.scripts[s];
		long max_id;
		int t;

		if (!vm->active || !vm->L || vm->disabled)
			continue;
		max_id = vm->next_timer_id;
		for (t = 0; t < CE_LUA_MAX_TIMERS; t++)
		{
			struct ce_lua_timer_slot *tm = &vm->timers[t];
			long expected_id;
			int argc;
			int j;
			boolean keep;

			if (vm->disabled)
				break;
			if (!tm->used || tm->id > max_id)
				continue;
			if (--tm->remaining_ticks > 0)
				continue;

			argc = tm->arg_count;
			if (argc < 0) argc = 0;
			if (argc > 4) argc = 4;
			if (!lua_checkstack(vm->L, argc + 3))
				break;

			if (tm->fn_ref != LUA_NOREF)
				lua_rawgeti(vm->L, LUA_REGISTRYINDEX, tm->fn_ref);
			else
				lua_getglobal(vm->L, tm->global_name);

			if (!lua_isfunction(vm->L, -1))
			{
				lua_pop(vm->L, 1);
				release_timer_slot(vm->L, tm);
				continue;
			}
			expected_id = tm->id;
			for (j = 0; j < argc; j++)
				lua_rawgeti(vm->L, LUA_REGISTRYINDEX, tm->arg_refs[j]);
			keep = tm->repeating;
			if (ce_lua_pcall_guarded(vm, argc, 1, "timer") == LUA_OK)
			{
				if (lua_isboolean(vm->L, -1) && !lua_toboolean(vm->L, -1))
					keep = FALSE;
				lua_pop(vm->L, 1);
			}
			if (tm->used && tm->id == expected_id)
			{
				if (keep && !vm->disabled)
					tm->remaining_ticks = tm->interval_ticks;
				else
					release_timer_slot(vm->L, tm);
			}
		}
	}
}

boolean ce_lua_load_buffer(
	char const *name,
	char const *lua_source,
	size_t length,
	char const *script_root,
	char const *map_name)
{
	int free_slot = -1;
	int i;
	struct ce_lua_script_vm *vm;

	if (!lua_source || length == 0)
		return FALSE;
	if (map_name && map_name[0])
	{
		snprintf(g_lua_mgr.map_full, sizeof(g_lua_mgr.map_full), "%s", map_name);
		extract_map_leaf(map_name, g_lua_mgr.map_leaf, sizeof(g_lua_mgr.map_leaf));
	}

	for (i = 0; i < CE_LUA_MAX_SCRIPTS; i++)
	{
		if (!g_lua_mgr.scripts[i].active)
		{
			free_slot = i;
			break;
		}
	}
	if (free_slot < 0)
		return FALSE;

	vm = &g_lua_mgr.scripts[free_slot];
	memset(vm, 0, sizeof(*vm));
	for (i = 0; i < CE_LUA_MAX_CALLBACKS; i++)
		vm->callbacks[i].fn_ref = LUA_NOREF;
	for (i = 0; i < CE_LUA_MAX_TIMERS; i++)
	{
		int j;
		vm->timers[i].fn_ref = LUA_NOREF;
		for (j = 0; j < 4; j++)
			vm->timers[i].arg_refs[j] = LUA_NOREF;
	}
	snprintf(vm->name, sizeof(vm->name), "%s", name ? name : "script");
	if (script_root && script_root[0])
		snprintf(vm->root_dir, sizeof(vm->root_dir), "%s", script_root);

	vm->L = lua_newstate(ce_lua_alloc, vm);
	if (!vm->L)
	{
		destroy_script_vm(vm);
		return FALSE;
	}
	vm->active = TRUE;

	register_sandbox_stdlibs(vm->L);
	register_dual_apis(vm->L);
	ce_lua_sync_globals(vm);

	if (luaL_loadbufferx(vm->L, lua_source, length, vm->name, "t") != LUA_OK)
	{
		lua_host_log("[ce_lua:%s] compile error: %s", vm->name, lua_tostring(vm->L, -1));
		destroy_script_vm(vm);
		return FALSE;
	}
	if (ce_lua_pcall_guarded(vm, 0, 0, "load") != LUA_OK)
	{
		destroy_script_vm(vm);
		return FALSE;
	}

	/* fire map_load callbacks registered during top-level script init */
	{
		struct ce_lua_cb_snap snap[CE_LUA_MAX_CALLBACKS];
		int count = collect_sorted_callbacks(vm, CE_LUA_EVT_MAP_LOAD, snap);
		int k;
		for (k = 0; k < count; k++)
		{
			struct ce_lua_callback_slot *cb = &vm->callbacks[snap[k].slot];
			if (vm->disabled)
				break;
			if (!cb->used || cb->handle != snap[k].handle || cb->event != CE_LUA_EVT_MAP_LOAD)
				continue;
			if (!lua_checkstack(vm->L, 4))
				break;
			if (push_callback_callable(vm->L, cb))
				ce_lua_pcall_guarded(vm, 0, 0, "map_load");
		}
	}
	lua_host_log("[ce_lua] loaded '%s'", vm->name);
	return TRUE;
}

#ifndef CE_LUA_STANDALONE_TEST
static boolean ce_lua_load_file_into_vm(char const *file_path, char const *label, char const *script_root)
{
	size_t len = 0;
	char *src = read_entire_text_file(file_path, &len);
	boolean ok;

	if (!src)
	{
		lua_host_log("[ce_lua] failed to read '%s'", file_path);
		return FALSE;
	}
	ok = ce_lua_load_buffer(label, src, len, script_root, NULL);
	free_entire_text_file(src);
	return ok;
}

struct script_file_list
{
	char names[CE_LUA_MAX_SCRIPTS][128];
	int count;
};

static void collect_lua_files_cb(char const *name, void *ctx_ptr)
{
	struct script_file_list *list = (struct script_file_list *)ctx_ptr;
	if (!ends_with_ci(name, ".lua") || list->count >= CE_LUA_MAX_SCRIPTS)
		return;
	snprintf(list->names[list->count], sizeof(list->names[list->count]), "%s", name);
	list->names[list->count][sizeof(list->names[list->count]) - 1] = '\0';
	list->count++;
}

static void load_scripts_from_root(char const *lua_root)
{
	char global_dir[CE_LUA_PATH_CAP];
	char map_dir[CE_LUA_PATH_CAP];
	char resolved[CE_LUA_PATH_CAP];
	struct script_file_list flist;
	int i;

	if (!lua_root || !lua_root[0])
		return;

	if (resolve_ci_under_root(lua_root, "scripts/global", global_dir, sizeof(global_dir)))
	{
		memset(&flist, 0, sizeof(flist));
		enum_dir_files(global_dir, collect_lua_files_cb, &flist);
		for (i = 0; i < flist.count; i++)
		{
			char fpath[CE_LUA_PATH_CAP];
			snprintf(fpath, sizeof(fpath), "%s/%s", global_dir, flist.names[i]);
			ce_lua_load_file_into_vm(fpath, flist.names[i], lua_root);
		}
	}

	if (g_lua_mgr.map_leaf[0] &&
		resolve_ci_under_root(lua_root, "scripts/map", map_dir, sizeof(map_dir)))
	{
		char mrel[256];
		snprintf(mrel, sizeof(mrel), "%s.lua", g_lua_mgr.map_leaf);
		if (resolve_ci_under_root(map_dir, mrel, resolved, sizeof(resolved)))
			ce_lua_load_file_into_vm(resolved, mrel, lua_root);
	}
}
#endif

/* ---------- public c api */

void ce_lua_initialize(void)
{
	memset(&g_lua_mgr, 0, sizeof(g_lua_mgr));
}

void ce_lua_dispose(void)
{
	ce_lua_on_map_unload();
}

void ce_lua_on_map_load(char const *scenario_name)
{
	char const *roots[8];
	char root_bufs[8][CE_LUA_PATH_CAP];
	int root_count = 0;
	int i;

	ce_lua_on_map_unload();

	snprintf(g_lua_mgr.map_full, sizeof(g_lua_mgr.map_full), "%s", scenario_name ? scenario_name : "");
	extract_map_leaf(scenario_name, g_lua_mgr.map_leaf, sizeof(g_lua_mgr.map_leaf));

#ifndef CE_LUA_STANDALONE_TEST
	g_lua_mgr.is_opensauce = opensauce_map_active();
	g_lua_mgr.is_downloaded = map_share_map_downloaded(scenario_name) ||
		map_share_map_downloaded(g_lua_mgr.map_leaf);
#else
	g_lua_mgr.is_opensauce = FALSE;
	g_lua_mgr.is_downloaded = FALSE;
#endif
	ce_lua_vmem_reset_for_map(g_lua_mgr.is_downloaded ? 1 : 0);

#ifndef CE_LUA_STANDALONE_TEST
	if (!config_boolean("game.lua_scripts"))
		return;
	memset(root_bufs, 0, sizeof(root_bufs));

	if (*config_string("paths.lua_scripts"))
	{
		snprintf(root_bufs[root_count], CE_LUA_PATH_CAP, "%s", config_string("paths.lua_scripts"));
		roots[root_count] = root_bufs[root_count];
		root_count++;
	}
	if (cache_subengine_is_spv3() ||
		(scenario_name && (lua_strnicmp(scenario_name, "spv34\\", 6) == 0 ||
			lua_strnicmp(scenario_name, "spv34/", 6) == 0)))
	{
		char const *spv34 = config_string("paths.spv34");
		if (spv34 && spv34[0])
		{
			snprintf(root_bufs[root_count], CE_LUA_PATH_CAP, "%s/lua", spv34);
			roots[root_count] = root_bufs[root_count];
			root_count++;
			snprintf(root_bufs[root_count], CE_LUA_PATH_CAP, "%s/../lua", spv34);
			roots[root_count] = root_bufs[root_count];
			root_count++;
			snprintf(root_bufs[root_count], CE_LUA_PATH_CAP, "%s/../chimera/lua", spv34);
			roots[root_count] = root_bufs[root_count];
			root_count++;
		}
		else
		{
			snprintf(root_bufs[root_count], CE_LUA_PATH_CAP, "%s/spv34_maps/lua", platform_data_root());
			roots[root_count] = root_bufs[root_count];
			root_count++;
		}
	}
	else if (scenario_name && lua_strnicmp(scenario_name, "custom_maps\\", 12) == 0)
	{
		if (*config_string("paths.custom_maps"))
			snprintf(root_bufs[root_count], CE_LUA_PATH_CAP, "%s/lua", config_string("paths.custom_maps"));
		else
			snprintf(root_bufs[root_count], CE_LUA_PATH_CAP, "%s/custom_maps/lua", platform_data_root());
		roots[root_count] = root_bufs[root_count];
		root_count++;
	}
	snprintf(root_bufs[root_count], CE_LUA_PATH_CAP, "%s/lua", platform_data_root());
	roots[root_count] = root_bufs[root_count];
	root_count++;

	if (platform_save_root()[0])
	{
		snprintf(root_bufs[root_count], CE_LUA_PATH_CAP, "%s/lua", platform_save_root());
		roots[root_count] = root_bufs[root_count];
		root_count++;
	}

	for (i = 0; i < root_count; i++)
	{
		int j;
		boolean dup = FALSE;
		for (j = 0; j < i; j++)
		{
			if (lua_stricmp(roots[i], roots[j]) == 0)
			{
				dup = TRUE;
				break;
			}
		}
		if (!dup)
			load_scripts_from_root(roots[i]);
	}
#else
	(void)roots;
	(void)root_bufs;
	(void)root_count;
	(void)i;
#endif
}

void ce_lua_on_map_unload(void)
{
	int i;

	dispatch_event(CE_LUA_EVT_UNLOAD, 0, 0.0);
	for (i = 0; i < CE_LUA_MAX_SCRIPTS; i++)
		destroy_script_vm(&g_lua_mgr.scripts[i]);
	g_lua_mgr.spawns_this_tick = 0;
	g_lua_mgr.map_full[0] = '\0';
	g_lua_mgr.map_leaf[0] = '\0';
	g_lua_mgr.is_opensauce = FALSE;
	g_lua_mgr.is_downloaded = FALSE;
	ce_lua_vmem_reset_for_map(1);
#ifndef CE_LUA_STANDALONE_TEST
	opensauce_hs_lua_reset_postprocess();
#endif
}

void ce_lua_on_pre_tick(void)
{
	dispatch_event(CE_LUA_EVT_PRETICK, 0, 0.0);
}

void ce_lua_on_tick(void)
{
	g_lua_mgr.spawns_this_tick = 0;
	tick_all_timers();
	dispatch_event(CE_LUA_EVT_TICK, 0, 0.0);
}

void ce_lua_on_pre_frame(real dt)
{
	dispatch_event(CE_LUA_EVT_PREFRAME, 1, (lua_Number)dt);
}

void ce_lua_on_frame(real dt)
{
	dispatch_event(CE_LUA_EVT_FRAME, 1, (lua_Number)dt);
}

boolean ce_lua_on_console_command(char const *command)
{
	int s;

	if (!command || !command[0])
		return FALSE;
	if (lua_stricmp(command, "lua_status") == 0)
	{
		lua_host_console_print("Content Evolved Lua 5.4.9 (compat 5.3) status:", 0.4f, 0.9f, 1.0f);
		for (s = 0; s < CE_LUA_MAX_SCRIPTS; s++)
		{
			if (g_lua_mgr.scripts[s].active)
			{
				char line[256];
				snprintf(line, sizeof(line), "  [%d] %s (%lu KB, %s)",
					s, g_lua_mgr.scripts[s].name,
					(unsigned long)(g_lua_mgr.scripts[s].mem_used / 1024UL),
					g_lua_mgr.scripts[s].disabled ? "disabled" : "active");
				lua_host_console_print(line, 0.85f, 0.95f, 0.85f);
			}
		}
		return TRUE;
	}
	if (lua_stricmp(command, "lua_reload") == 0)
	{
		char saved_map[256];
		if (!g_lua_mgr.map_full[0])
		{
			lua_host_console_print("No active map for lua_reload.", 1.0f, 0.7f, 0.4f);
			return TRUE;
		}
		snprintf(saved_map, sizeof(saved_map), "%s", g_lua_mgr.map_full);
		ce_lua_on_map_load(saved_map);
		lua_host_console_print("Reloaded Lua scripts for current map.", 0.4f, 1.0f, 0.6f);
		return TRUE;
	}

	for (s = 0; s < CE_LUA_MAX_SCRIPTS; s++)
	{
		struct ce_lua_script_vm *vm = &g_lua_mgr.scripts[s];
		struct ce_lua_cb_snap snap[CE_LUA_MAX_CALLBACKS];
		int count;
		int i;

		if (!vm->active || !vm->L || vm->disabled)
			continue;
		count = collect_sorted_callbacks(vm, CE_LUA_EVT_COMMAND, snap);
		for (i = 0; i < count; i++)
		{
			struct ce_lua_callback_slot *cb = &vm->callbacks[snap[i].slot];
			if (vm->disabled)
				break;
			if (!cb->used || cb->handle != snap[i].handle || cb->event != CE_LUA_EVT_COMMAND)
				continue;
			if (!lua_checkstack(vm->L, 4))
				break;
			if (!push_callback_callable(vm->L, cb))
				continue;
			lua_pushstring(vm->L, command);
			if (ce_lua_pcall_guarded(vm, 1, 1, "command") == LUA_OK)
			{
				if (lua_isboolean(vm->L, -1) && !lua_toboolean(vm->L, -1))
				{
					lua_pop(vm->L, 1);
					return TRUE;
				}
				lua_pop(vm->L, 1);
			}
		}
	}
	return FALSE;
}

long ce_lua_active_script_count(void)
{
	long n = 0;
	int i;
	for (i = 0; i < CE_LUA_MAX_SCRIPTS; i++)
	{
		if (g_lua_mgr.scripts[i].active && !g_lua_mgr.scripts[i].disabled)
			n++;
	}
	return n;
}
