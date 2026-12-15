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
/* Firefight's steps on the co-op Map screen (menu_functions.c), after the
map: its faction, the gamemode (type), the main variant, the sub variant,
then the difficulty. The variant numbers are those the maps' set_modes
script reads, rasterizer_effects_level 1-12 (a main variant's base and a sub
variant), and the gamemode local_player_update_rate (opensauce_hs.c). The
map rows are the Firefight maps by name (Engine, Rockslide...), each
spv3_<name>_<faction>.yelo a faction of it. */
#define SPV3_FF_VARIANT_DISPLAY_BASE    0x6710
#define SPV3_FF_VARIANT_COUNT           4
#define SPV3_FF_SUBVARIANT_DISPLAY_BASE 0x6720
#define SPV3_FF_SUBVARIANT_COUNT        3
#define SPV3_FF_GAMEMODE_DISPLAY_BASE   0x6730
#define SPV3_FF_GAMEMODE_COUNT          3
#define SPV3_FF_MAP_DISPLAY_BASE        0x6740
#define SPV3_FF_MAP_MAXIMUM             24
#define SPV3_FF_FACTION_DISPLAY_BASE    0x6760
/* UNSC vs Covenant (_spartan), UNSC vs Flood (_flood), Covenant vs Flood
(_covenant), and a map of no faction known (its file's own) */
#define SPV3_FF_FACTION_KINDS           4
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

/* the variant number of a main variant row and a sub variant row, and back */
short spv3_ff_variant_value(short variant_row, short subvariant_row);
void spv3_ff_variant_rows(short value, short *variant_row, short *subvariant_row);
/* a gamemode row's local_player_update_rate, and back */
long spv3_ff_gamemode_value(short row);
short spv3_ff_gamemode_row(long value);
/* the Firefight maps by name: how many, a map row's display index (its
name, words and picture), its factions, a faction row's display index and
its entry in the Firefight list (spv3_maps_display_index's); and an entry's
map and faction rows (NONE, NONE if none) */
short spv3_ff_map_count(void);
short spv3_ff_map_display_index(short map);
short spv3_ff_faction_count(short map);
short spv3_ff_faction_display_index(short map, short row);
short spv3_ff_faction_entry(short map, short row);
void spv3_ff_entry_rows(short entry, short *map, short *row);
/* the map whose picture the faction, gamemode and variant rows show */
void spv3_ff_options_map_set(short display_index);

#endif /* __SPV3_MAPS_H */
