/*
CE_LUA.H

Dual Lua 5.4.9 scripting engine (with LUA_COMPAT_5_3) supporting:
1. Sandboxed Chimera 2.042/2.056 compatibility via virtualized memory/structs
   (ce_lua_vmem.c) and safe I/O/OS stubs.
2. Modern portable opence.* API for new maps, gametypes, and mods.
*/

#ifndef __CE_LUA_H
#define __CE_LUA_H
#pragma once

#ifndef CE_LUA_STANDALONE_TEST
#include "cseries.h"
#else
#include <stddef.h>
typedef unsigned char boolean;
typedef float real;
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

void ce_lua_initialize(void);
void ce_lua_dispose(void);

void ce_lua_on_map_load(char const *scenario_name);
void ce_lua_on_map_unload(void);

void ce_lua_on_pre_tick(void);
void ce_lua_on_tick(void);
void ce_lua_on_pre_frame(real dt);
void ce_lua_on_frame(real dt);

/* Returns TRUE if Lua handled/consumed the console command. */
boolean ce_lua_on_console_command(char const *command);

/* Load and run a script chunk directly in an isolated sandbox (testing & API). */
boolean ce_lua_load_buffer(
	char const *name,
	char const *lua_source,
	size_t length,
	char const *script_root,
	char const *map_name);

long ce_lua_active_script_count(void);

#ifdef __cplusplus
}
#endif

#endif /* __CE_LUA_H */
