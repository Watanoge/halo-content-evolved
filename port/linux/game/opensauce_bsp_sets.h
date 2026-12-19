/*
OPENSAUCE_BSP_SETS.H

OpenSauce scenario BSP modifier lightmap & sky set switching
for OpenCE.
*/

#ifndef __OPENSAUCE_BSP_SETS_H
#define __OPENSAUCE_BSP_SETS_H
#pragma once

#include "cseries.h"

#ifdef __cplusplus
extern "C" {
#endif

void opensauce_bsp_sets_on_load(
	byte const *tag_cache,
	unsigned long loaded_bytes);

void opensauce_bsp_sets_dispose(
	void);

void opensauce_bsp_sets_reset_runtime(
	void);

boolean opensauce_bsp_sets_set_lightmap_set(
	short bsp_index,
	char const *set_name);

boolean opensauce_bsp_sets_set_sky_set(
	short bsp_index,
	char const *set_name);

long opensauce_bsp_sets_sky_override(
	short bsp_index,
	short sky_index);

void opensauce_bsp_sets_apply_bsp(
	short bsp_index);

short opensauce_bsp_sets_get_lightmap_index(
	short bsp_index);

short opensauce_bsp_sets_get_sky_index(
	short bsp_index);

void opensauce_bsp_sets_apply_indices(
	short bsp_index,
	short lightmap_index,
	short sky_index);

#ifdef __cplusplus
}
#endif

#endif /* __OPENSAUCE_BSP_SETS_H */
