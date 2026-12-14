/*
CACHE_SUBENGINE.H

Unified cache sub-engine lifecycle interface separating Xbox, MCC, Halo
Custom Edition (609), generic OpenSauce (.yelo), and SPV3 (d:\spv34_maps\)
runtime behavior behind a single dispatch table.
Strict C89 (gnu89) across Windows, Linux, Android, and Web.
*/

#ifndef __CACHE_SUBENGINE_H
#define __CACHE_SUBENGINE_H

#include "cseries.h"

#ifdef __cplusplus
extern "C" {
#endif

enum cache_subengine_kind
{
	_cache_subengine_none = 0,
	_cache_subengine_xbox,
	_cache_subengine_mcc,
	_cache_subengine_custom_edition,
	_cache_subengine_opensauce,
	_cache_subengine_spv3,

	NUMBER_OF_CACHE_SUBENGINES
};

struct cache_subengine_ops
{
	enum cache_subengine_kind kind;
	char const *name;
	void (*on_tags_loaded)(byte const *tag_cache, unsigned long loaded_bytes, char const *map_path);
	void (*on_tags_unloaded)(void);
	void (*on_map_initialize)(void);
	void (*on_map_started)(char const *map_name);
	void (*on_map_dispose)(void);
	void (*on_pre_tick)(void);
	void (*on_post_hs_tick)(void);
	void (*on_pre_frame)(real dt);
	void (*on_post_frame)(real dt);
};

/* Active sub-engine queries. */
enum cache_subengine_kind cache_subengine_active(void);
char const *cache_subengine_name(enum cache_subengine_kind kind);
char const *cache_subengine_loaded_path(void);
boolean cache_subengine_is_custom_edition_family(void);
boolean cache_subengine_is_opensauce(void);
boolean cache_subengine_is_spv3(void);

/* Session / cache lifecycle hooks called by core game & cache modules. */
void cache_subengine_initialize(void);
void cache_subengine_dispose(void);
void cache_subengine_activate(
	enum cache_subengine_kind kind,
	byte const *tag_cache,
	unsigned long loaded_bytes,
	char const *map_path);
void cache_subengine_deactivate(void);

void cache_subengine_on_map_initialize(void);
void cache_subengine_on_map_started(char const *map_name);
void cache_subengine_on_map_dispose(void);
void cache_subengine_on_pre_tick(void);
void cache_subengine_on_post_hs_tick(void);
void cache_subengine_on_pre_frame(real dt);
void cache_subengine_on_post_frame(real dt);
void cache_subengine_on_mode_switch(void);

#ifdef __cplusplus
}
#endif

#endif /* __CACHE_SUBENGINE_H */
