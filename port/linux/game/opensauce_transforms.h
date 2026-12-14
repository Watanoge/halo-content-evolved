/*
OPENSAUCE_TRANSFORMS.H

OpenSauce actor variant transform runtime (avtc/avti/avto)
for OpenCE.
*/

#ifndef __OPENSAUCE_TRANSFORMS_H
#define __OPENSAUCE_TRANSFORMS_H
#pragma once

#include "cseries.h"

#ifdef __cplusplus
extern "C" {
#endif

void opensauce_transforms_on_load(
	byte const *tag_cache,
	unsigned long loaded_bytes);

void opensauce_transforms_dispose(
	void);

void opensauce_transforms_reset_runtime(
	void);

void opensauce_transforms_update(
	void);

boolean opensauce_transforms_transform_actor(
	long unit_index,
	char const *transform_name,
	char const *target_name);

boolean opensauce_transforms_transform_actors(
	long ai_index,
	char const *transform_name,
	char const *target_name);

boolean opensauce_transforms_transform_actors_by_type(
	long ai_index,
	long source_variant_index,
	char const *transform_name,
	char const *target_name);

boolean opensauce_transforms_actor_is_transforming(
	long unit_index);

boolean opensauce_transform_fix_should_release(
	long stuck_ticks,
	long max_ticks);

#ifdef __cplusplus
}
#endif

#endif /* __OPENSAUCE_TRANSFORMS_H */
