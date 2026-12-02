/* universal_hud.h

The universal weapon HUD: a Tag Injector weapon's ammunition, battery and
heat drawn as words where the base game's weapon HUD has them (the top left),
in place of its own HUD's meters, numbers and backgrounds, which a Custom
Edition map's HUD often places wrong, breaks, or stretches badly. Its own
crosshairs are still drawn. The default of a profile's weapons ("hud" setting
"" or "universal": tag_injector_weapon_hud_mode) */

#ifndef __UNIVERSAL_HUD_H
#define __UNIVERSAL_HUD_H

#include "cseries/cseries.h"

/* what the HUD shows of a weapon (hud_weapon.c's weapon_interface_state's) */
struct universal_hud_magazine
{
	boolean reloading;
	short rounds_loaded;
	short rounds_loaded_maximum;
	short rounds_remaining;
	short rounds_remaining_maximum;
};

struct universal_hud_weapon
{
	real heat;
	real age;
	boolean overheated;
	/* whether it heats at all (a plasma weapon's, a flamethrower's), and
	whether its firing wears its battery (a plasma weapon's charge) */
	boolean heats;
	boolean has_battery;
	short magazine_count;
	struct universal_hud_magazine magazines[2];
};

/* whether the weapon of the definition is drawn with the universal HUD */
boolean universal_hud_weapon_uses(
	long weapon_definition_index);

/* the universal HUD of a local player's weapon, drawn */
void universal_hud_draw(
	short local_player_index,
	struct universal_hud_weapon const *weapon);

#endif
