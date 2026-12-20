/*
SPV3_UPDATE.H

Whether this install's SPV3.4 is SPV3.4's newest (spv3_update.c): its own
update list (the news.json its launcher reads) against the maps in
spv34_maps. SPV3 online play (hosting on the internet or the LAN, and
joining) waits for it: a player whose maps are not the newest is told to
update them first (the web launcher's SPV3.4 page does it).

A map that is not here at all does not count (a level left out for room,
or one the list has a player download by hand): only maps here that are not
the list's do.
*/

#ifndef SPV3_UPDATE_H
#define SPV3_UPDATE_H

#include "cseries.h"

/* each frame (community.c's community_update): the list asked for once at
the menus, then the maps compared with it, a few MB of them a frame */
void spv3_update_poll(boolean main_menu);

/* whether SPV3 may be played online now: TRUE, else FALSE and why (for the
player) in why */
boolean spv3_update_online_allowed(char *why, int size);

#endif
