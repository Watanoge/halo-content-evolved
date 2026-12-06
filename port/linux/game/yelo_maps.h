/* OpenCE standalone .yelo map discovery (d:\yelo_maps\) for OpenCE mode menus. */
#ifndef __YELO_MAPS_H
#define __YELO_MAPS_H

#define YELO_MAPS_FIRST_DISPLAY_INDEX 0x6C00
#define YELO_MAPS_MAXIMUM 512
#define YELO_MAP_BROWSER_ROWS YELO_MAPS_MAXIMUM

boolean yelo_maps_is_display_index(short display_index);
boolean yelo_level_name(char const *level_name);
void yelo_maps_rescan(void);
short yelo_maps_count(void);
short yelo_maps_type_count(boolean campaign);
short yelo_maps_find(char const *level_name);
boolean yelo_maps_campaign(short index);
boolean yelo_maps_level_campaign(char const *level_name);
char const *yelo_maps_level_name(short index);
wchar_t const *yelo_maps_name(short index);
wchar_t const *yelo_maps_description(short index);

struct yelo_map_browser
{
	char folder[64], selected[64];
	short entries[YELO_MAP_BROWSER_ROWS];
	boolean folders[YELO_MAP_BROWSER_ROWS];
	short count, chosen;
	boolean campaign, selected_folder;
};

void yelo_map_browser_open(struct yelo_map_browser *browser, boolean campaign);
void yelo_map_browser_select(struct yelo_map_browser *browser, short row);
boolean yelo_map_browser_enter(struct yelo_map_browser *browser, short row);
boolean yelo_map_browser_back(struct yelo_map_browser *browser);
short yelo_map_browser_index(struct yelo_map_browser const *browser, short row);
void yelo_map_browser_text(struct yelo_map_browser const *browser, short row, wchar_t text[64]);

#endif
