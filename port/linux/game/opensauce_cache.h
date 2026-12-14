/*
OPENSAUCE_CACHE.H

Isolated OpenSauce (.yelo) and SPV3 cache classification, memory commitment
sizing, capability queries, and scenario routing policy.
Keeps OpenSauce/SPV3 format policy separate from Halo Custom Edition (609)
and from the core engine loader.
Strict C89 (gnu89) across Windows, Linux, Android, and Web.
*/

#ifndef __OPENSAUCE_CACHE_H
#define __OPENSAUCE_CACHE_H

#include "cseries.h"
#include "cache_subengine.h"

#ifdef __cplusplus
extern "C" {
#endif

struct cache_file_identity;

/* Path / level-name classifiers. */
boolean opensauce_path_is_yelo(char const *path);
boolean opensauce_path_is_spv3(char const *path);
boolean opensauce_level_is_yelo(char const *level_name);
boolean opensauce_level_is_spv3(char const *level_name);

/* Tag cache memory commitment sizing (64 MiB for OpenSauce/.yelo vs 23 MiB for stock CE). */
unsigned long opensauce_cache_commit_bytes(
	struct cache_file_identity const *identity,
	char const *path,
	unsigned long capacity);

/* Inspects an already-loaded CE-family tag cache for OpenSauce tag groups/modifiers. */
boolean opensauce_tag_cache_has_markers(
	byte const *tag_cache,
	unsigned long loaded_bytes);

/* Classifies a loaded CE-family cache into Custom Edition, OpenSauce, or SPV3 sub-engine. */
enum cache_subengine_kind opensauce_cache_classify_loaded(
	struct cache_file_identity const *identity,
	char const *path,
	byte const *tag_cache,
	unsigned long loaded_bytes);

/* Active OpenSauce / SPV3 cache capability queries. */
boolean opensauce_cache_loaded(void);
boolean opensauce_cache_spv3_loaded(void);

/* Launchpad SPV3 scenario routing (ui.yelo & bare campaign/firefight level names). */
boolean opensauce_cache_route_scenario(
	char const *scenario_name,
	char const *stripped_scenario_name,
	char *routed_name,
	size_t routed_size,
	boolean *out_is_spv3_ui);

void opensauce_cache_spv3_ui_load_failed(void);

#ifdef __cplusplus
}
#endif

#endif /* __OPENSAUCE_CACHE_H */
