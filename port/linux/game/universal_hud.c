/* universal_hud.c

The universal weapon HUD (universal_hud.h): a Tag Injector weapon's
ammunition, battery and heat as words at the top left of the player's view,
where the base game's weapon HUD has them, instead of its own HUD's meters,
numbers, overlays and backgrounds. hud_weapon.c draws it in their place for a
weapon whose profile's "hud" setting is UNIVERSAL (the default, "" or
"universal": tag_injector_weapon_hud_mode); its crosshairs stay its own.

	32 / 288          the magazine's rounds loaded, and those left to load
	RELOAD            loaded at a quarter or less; RELOADING, NO AMMO
	BATTERY 84%       a weapon whose firing wears it (a plasma weapon)
	HEAT 40%          one that heats; OVERHEATED once it has
	2nd: 4 / 8        a second magazine's

Lines are in the HUD's font, in a 640x480 view scaled to the player's
viewport (a split screen's own), as Firefight's HUD text is. */

#include <stdio.h>
#include <string.h>

#include "cseries/cseries.h"
#include "game/players.h"
#include "interface/hud.h"
#include "interface/hud_messaging.h"
#include "rasterizer/rasterizer.h"
#include "render/render.h"
#include "text/draw_string.h"
#include "text/font_group.h"
#include "text/unicode.h"
#include "items/weapon_definitions.h"
#include "tag_files/tag_groups.h"

#include "tag_injector.h"
#include "universal_hud.h"

/* (its place in the 640x480 view: the stock weapon HUD's corner) */
#define UNIVERSAL_HUD_LEFT 24.0f
#define UNIVERSAL_HUD_TOP 18.0f
#define UNIVERSAL_HUD_WIDTH 200.0f
#define UNIVERSAL_HUD_LINE 15.0f
/* (a quarter of a magazine or less: RELOAD) */
#define UNIVERSAL_HUD_LOW_FRACTION 0.25f

extern unsigned long system_milliseconds(void);

enum
{
	_universal_text_left = 0,
};

/* (under a borrowed box: where the clip's count is, below the box) */
#define UNIVERSAL_HUD_CLIP_TOP 46.0f

short universal_hud_parts = _universal_hud_parts_all;

boolean universal_hud_weapon_energy(
	struct weapon_definition const *weapon)
{
	struct weapon_magazine_definition const *magazine;

	if (!weapon || weapon->weapon.magazines.count <= 0)
		return TRUE;
	magazine = TAG_BLOCK_GET_ELEMENT(&weapon->weapon.magazines, 0, struct weapon_magazine_definition);
	return magazine->rounds_loaded_maximum <= 0;
}

long universal_hud_stock(
	boolean energy)
{
	return tag_loaded('wphi', energy ? "weapons\\plasma rifle\\plasma rifle" :
		"weapons\\assault rifle\\assault rifle");
}

boolean universal_hud_static_left_out(
	long bitmap_index)
{
	char const *bitmap_name = bitmap_index == NONE ? NULL : tag_get_name(bitmap_index);

	return bitmap_name && (strstr(bitmap_name, "outline") || strstr(bitmap_name, "meter"));
}

boolean universal_hud_weapon_uses(
	long weapon_definition_index)
{
	return weapon_definition_index != NONE &&
		tag_injector_weapon_hud_mode(weapon_definition_index) == _tag_injector_hud_universal;
}

/* a line of words at (x, y) of the 640x480 view, `text_scale` of the font's
size, in its color, with a shadow under it */
static void universal_hud_text(
	long font_index,
	short line_height,
	real vx0,
	real vy0,
	real scale,
	char const *ascii_text,
	real x,
	real y,
	real text_scale,
	real_argb_color const *color)
{
	real_argb_color shadow = { 0.0f, 0.0f, 0.0f, 0.0f };
	wchar_t wide[64];
	rectangle2d bounds;
	long index;
	short pass;

	if (!ascii_text || !ascii_text[0])
		return;
	for (index = 0; index < (long)NUMBEROF(wide) - 1 && ascii_text[index]; index++)
		wide[index] = (wchar_t)(unsigned char)ascii_text[index];
	wide[index] = 0;
	shadow.alpha = color->alpha * 0.8f;
	for (pass = 0; pass < 2; pass++)
	{
		real offset = pass ? 0.0f : 1.0f;
		real ox = vx0 + (x + offset) * scale;
		real oy = vy0 + (y + offset) * scale;

		draw_string_set_draw_mode(font_index, NONE, _universal_text_left, 0, pass ? color : &shadow);
		bounds.x0 = (short)ox;
		bounds.y0 = (short)oy;
		bounds.x1 = (short)(ox + UNIVERSAL_HUD_WIDTH * scale * 2.0f);
		bounds.y1 = (short)(oy + line_height * 2);
		rasterizer_text_set_scale(scale * text_scale, ox, oy);
		rasterizer_draw_unicode_string(&bounds, NULL, NULL, 0, wide);
	}
	rasterizer_text_set_scale(1.0f, 0.0f, 0.0f);
}

/* a percentage of a 0-1 fraction, kept in 0-100 */
static long universal_hud_percent(
	real fraction)
{
	long percent = (long)(fraction * 100.0f + 0.5f);

	return percent < 0 ? 0 : percent > 100 ? 100 : percent;
}

void universal_hud_draw(
	short local_player_index,
	struct universal_hud_weapon const *weapon,
	boolean borrowed)
{
	real_argb_color blue = { 1.0f, 0.45f, 0.75f, 1.0f };
	real_argb_color amber = { 1.0f, 1.0f, 0.78f, 0.25f };
	real_argb_color red = { 1.0f, 1.0f, 0.3f, 0.3f };
	/* (a warning blinks: on two thirds of each half second) */
	boolean blink = (system_milliseconds() % 500) < 333;
	long font_index = hud_get_font_index();
	struct font_header *font;
	short line_height;
	real vx0, vy0, vh, scale;
	real y = UNIVERSAL_HUD_TOP;
	char line[64];
	short magazine;

	(void)local_player_index;
	if (!weapon || font_index == NONE)
		return;
	font = font_definition_get(font_index);
	if (!font)
		return;
	line_height = (short)(font->ascending_height + font->descending_height);
	if (line_height <= 0)
		return;
	vx0 = (real)render.camera.viewport_bounds.x0;
	vy0 = (real)render.camera.viewport_bounds.y0;
	vh = (real)(render.camera.viewport_bounds.y1 - render.camera.viewport_bounds.y0);
	scale = vh / 480.0f;
	if (scale <= 0.0f)
		return;

	/* a stock HUD's parts borrowed: its box has the ammunition left, its
	battery and heat theirs; under the box, the clip's rounds of its size */
	if (borrowed)
	{
		struct universal_hud_magazine const *state = &weapon->magazines[0];
		boolean low;

		if (weapon->magazine_count <= 0 || state->rounds_loaded_maximum <= 0)
			return;
		low = state->rounds_loaded <= (short)(state->rounds_loaded_maximum * UNIVERSAL_HUD_LOW_FRACTION);
		snprintf(line, sizeof(line), "%d / %d", (int)state->rounds_loaded, (int)state->rounds_loaded_maximum);
		universal_hud_text(font_index, line_height, vx0, vy0, scale, line, UNIVERSAL_HUD_LEFT, UNIVERSAL_HUD_CLIP_TOP,
			0.8f, state->rounds_loaded <= 0 ? &red : low ? &amber : &blue);
		if (state->reloading || (low && blink))
		{
			universal_hud_text(font_index, line_height, vx0, vy0, scale, state->reloading ? "RELOADING" :
				state->rounds_remaining > 0 ? "RELOAD" : "LOW AMMO", UNIVERSAL_HUD_LEFT,
				UNIVERSAL_HUD_CLIP_TOP + UNIVERSAL_HUD_LINE * 0.9f, 0.6f, &amber);
		}
		return;
	}

	/* the magazines: rounds loaded / left; the second one smaller */
	for (magazine = 0; magazine < weapon->magazine_count && magazine < 2; magazine++)
	{
		struct universal_hud_magazine const *state = &weapon->magazines[magazine];
		boolean empty = state->rounds_loaded <= 0 && state->rounds_remaining <= 0;
		boolean low = state->rounds_loaded_maximum > 0 &&
			state->rounds_loaded <= (short)(state->rounds_loaded_maximum * UNIVERSAL_HUD_LOW_FRACTION);

		/* (a battery's magazine of none: the battery line says it) */
		if (state->rounds_loaded_maximum <= 0 && state->rounds_remaining_maximum <= 0)
			continue;
		if (state->rounds_loaded_maximum > 0)
			snprintf(line, sizeof(line), "%s%d / %d", magazine ? "2ND: " : "", (int)state->rounds_loaded,
				(int)state->rounds_remaining);
		else
			snprintf(line, sizeof(line), "%s%d", magazine ? "2ND: " : "", (int)state->rounds_remaining);
		universal_hud_text(font_index, line_height, vx0, vy0, scale, line, UNIVERSAL_HUD_LEFT, y,
			magazine ? 0.7f : 1.0f, empty ? &red : &blue);
		y += magazine ? UNIVERSAL_HUD_LINE * 0.8f : UNIVERSAL_HUD_LINE * 1.15f;
		/* (the first magazine's state under it) */
		if (magazine == 0)
		{
			char const *status = state->reloading ? "RELOADING" : empty ? "NO AMMO" :
				low && state->rounds_remaining > 0 ? "RELOAD" : low ? "LOW AMMO" : NULL;

			if (status && (state->reloading || blink))
			{
				universal_hud_text(font_index, line_height, vx0, vy0, scale, status, UNIVERSAL_HUD_LEFT, y, 0.7f,
					empty ? &red : &amber);
			}
			if (status)
				y += UNIVERSAL_HUD_LINE * 0.8f;
		}
	}

	/* its battery (a plasma weapon's charge, worn by its firing) */
	if (weapon->has_battery)
	{
		long charge = universal_hud_percent(1.0f - weapon->age);

		snprintf(line, sizeof(line), "BATTERY %ld%%", charge);
		universal_hud_text(font_index, line_height, vx0, vy0, scale, line, UNIVERSAL_HUD_LEFT, y, 0.8f,
			charge <= 10 ? &red : charge <= 25 ? &amber : &blue);
		y += UNIVERSAL_HUD_LINE * 0.9f;
	}

	/* its heat */
	if (weapon->heats)
	{
		long heat = universal_hud_percent(weapon->heat);

		if (weapon->overheated)
			snprintf(line, sizeof(line), "OVERHEATED");
		else
			snprintf(line, sizeof(line), "HEAT %ld%%", heat);
		if (!weapon->overheated || blink)
		{
			universal_hud_text(font_index, line_height, vx0, vy0, scale, line, UNIVERSAL_HUD_LEFT, y, 0.8f,
				weapon->overheated ? &red : heat >= 75 ? &amber : &blue);
		}
	}
}
