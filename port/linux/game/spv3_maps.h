/*
SPV3_MAPS.H

Catalogs installed SPV3 (Campaign & Firefight) maps into isolated menu
display index ranges cleanly clear of vanilla OpenCE / Custom Edition
(0x4000-0x6400) and menu string tables (0x7000+).
*/

#ifndef __SPV3_MAPS_H
#define __SPV3_MAPS_H

#include "cseries.h"

enum spv3_map_list_kind
{
	_spv3_list_campaign = 0,
	_spv3_list_firefight = 1,
	_spv3_list_count = 2
};

#define SPV3_DIFFICULTY_DISPLAY_BASE 0x6700
#define SPV3_DIFFICULTY_COUNT        4
#define SPV3_CAMPAIGN_DISPLAY_BASE   0x6800
#define SPV3_FIREFIGHT_DISPLAY_BASE  0x6A00
#define SPV3_MAPS_PER_LIST           256

void spv3_maps_scan(void);

short spv3_maps_count(enum spv3_map_list_kind list_kind);
short spv3_maps_display_index(enum spv3_map_list_kind list_kind, short entry);
boolean spv3_maps_is_display_index(short display_index);
short spv3_maps_find_display_index(char const *level_name);

char const *spv3_maps_level_name(short display_index);
wchar_t *spv3_maps_name(short display_index);
wchar_t *spv3_maps_description(short display_index);
boolean spv3_maps_is_campaign_display_index(short display_index);
short spv3_maps_preview_frame(short display_index);

#endif /* __SPV3_MAPS_H */
