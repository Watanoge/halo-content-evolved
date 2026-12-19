/*
LAUNCHPAD_MODE.H

Session Launchpad state & title switching (Original Xbox, OpenCE, Halo SPV3)
for OpenCE (port/linux/game).
*/

#ifndef __LAUNCHPAD_MODE_H
#define __LAUNCHPAD_MODE_H

#include "launchpad_bridge.h"

void launchpad_mode_initialize(void);
boolean launchpad_is_at_screen(void);
boolean launchpad_spv3_full_ui_active(void);
enum launchpad_title launchpad_active_title(void);
void launchpad_select_title(enum launchpad_title title);
void launchpad_return_to_screen(void);
void spv3_menu_reset_for_mode_switch(void);
void main_reset_solo_map_name(char const *map_name);

#endif /* __LAUNCHPAD_MODE_H */
