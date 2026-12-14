/*
SPV3_VIEWMODELS.H

SPV3-only DOOM Mode (centered viewmodels from doom.bin), Photo Mode
(hidden viewmodel, HUD, and visor), and Cinematic Bars gating.
Strict C89 (gnu89) for compatibility across Windows, Linux, Android, and Web.
*/

#ifndef __SPV3_VIEWMODELS_H
#define __SPV3_VIEWMODELS_H
#pragma once

#include "cseries.h"
#include "real_math.h"

#ifdef __cplusplus
extern "C" {
#endif

enum
{
	SPV3_VIEWMODEL_MAX_ENTRIES = 128,
	SPV3_VIEWMODEL_NAME_MAX = 96,
};

struct spv3_viewmodel_entry
{
	char name[SPV3_VIEWMODEL_NAME_MAX];
	real i;
	real j;
	real k;
};

struct spv3_viewmodel_table
{
	struct spv3_viewmodel_entry entries[SPV3_VIEWMODEL_MAX_ENTRIES];
	short count;
};

boolean spv3_viewmodels_parse_xml(
	char const *xml_ascii,
	size_t len,
	struct spv3_viewmodel_table *out);

boolean spv3_viewmodels_parse_compressed(
	unsigned char const *data,
	size_t len,
	struct spv3_viewmodel_table *out);

boolean spv3_viewmodels_lookup(
	struct spv3_viewmodel_table const *table,
	char const *name,
	real *out_i,
	real *out_j,
	real *out_k);

boolean spv3_doom_mode_active(void);
boolean spv3_photo_mode_active(void);
boolean spv3_cinematic_bars_hidden(void);

boolean spv3_viewmodels_get_offset(
	long weapon_definition_index,
	real_vector3d *out_offset);

#ifdef __cplusplus
}
#endif

#endif /* __SPV3_VIEWMODELS_H */
