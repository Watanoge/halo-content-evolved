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

#include "cseries/errors.h"
#include "scenario/scenario.h"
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

/* (each local player's boxes: their rectangles, and whether noted) */
#define UNIVERSAL_HUD_PLAYERS 4

static struct
{
	real_rectangle2d rectangle;
	boolean noted;
} universal_hud_boxes[UNIVERSAL_HUD_PLAYERS][NUMBER_OF_UNIVERSAL_HUD_BOXES];

void universal_hud_box_note(
	short local_player_index,
	short box,
	real_rectangle2d const *rectangle)
{
	if (local_player_index < 0 || local_player_index >= UNIVERSAL_HUD_PLAYERS || box < 0 ||
		box >= NUMBER_OF_UNIVERSAL_HUD_BOXES)
	{
		return;
	}
	/* (the ammunition's first background drawn: the box) */
	if (rectangle && box == _universal_hud_box_ammo && universal_hud_boxes[local_player_index][box].noted)
		return;
	universal_hud_boxes[local_player_index][box].noted = rectangle != NULL;
	if (rectangle)
		universal_hud_boxes[local_player_index][box].rectangle = *rectangle;
}

boolean universal_hud_static_left_out(
	long bitmap_index)
{
	char const *bitmap_name = bitmap_index == NONE ? NULL : tag_get_name(bitmap_index);

	return !bitmap_name || !strstr(bitmap_name, "background");
}

boolean universal_hud_weapon_uses(
	long weapon_definition_index)
{
	return weapon_definition_index != NONE &&
		tag_injector_weapon_hud_mode(weapon_definition_index) == _tag_injector_hud_universal;
}

/* a line of words at (x, y) of the 640x480 view, `text_scale` of the font's
size, in its color, with a shadow under it */
static void universal_hud_text_at(
	long font_index,
	short line_height,
	real vx0,
	real vy0,
	real scale,
	char const *ascii_text,
	real x,
	real y,
	real text_scale,
	real_argb_color const *color,
	boolean centered)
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
	/* (centered on x: its ink's width taken off half) */
	if (centered)
	{
		rectangle2d measure;
		rectangle2d ink;
		rectangle2d cursor;

		draw_string_set_draw_mode(font_index, NONE, _universal_text_left, 0, color);
		measure.x0 = 0;
		measure.y0 = 0;
		measure.x1 = 4096;
		measure.y1 = (short)(line_height * 2);
		draw_unicode_string_compute_bounds(&measure, wide, &ink, &cursor);
		x -= (real)(ink.x1 > ink.x0 ? ink.x1 - ink.x0 : 0) * text_scale / 2.0f;
	}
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
	universal_hud_text_at(font_index, line_height, vx0, vy0, scale, ascii_text, x, y, text_scale, color, FALSE);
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
		real middle = UNIVERSAL_HUD_LEFT + 40.0f;
		real top = UNIVERSAL_HUD_CLIP_TOP;
		short player = local_player_index >= 0 && local_player_index < UNIVERSAL_HUD_PLAYERS ? local_player_index : 0;

		/* (below the ammunition's box and the grenades', centered between
		them: the left of the one to the right of the other) */
		if (universal_hud_boxes[player][_universal_hud_box_ammo].noted)
		{
			real_rectangle2d const *ammo = &universal_hud_boxes[player][_universal_hud_box_ammo].rectangle;
			real right = ammo->x1;
			real bottom = ammo->y1;

			if (universal_hud_boxes[player][_universal_hud_box_grenades].noted)
			{
				real_rectangle2d const *grenades = &universal_hud_boxes[player][_universal_hud_box_grenades].rectangle;

				right = MAX(right, grenades->x1);
				bottom = MAX(bottom, grenades->y1);
				middle = (MIN(ammo->x0, grenades->x0) + right) / 2.0f / scale;
			}
			else
				middle = (ammo->x0 + right) / 2.0f / scale;
			top = bottom / scale + 2.0f;
		}
		/* (where it went, once a level: debug.txt, for a layout that misses) */
		{
			static long logged_level = NONE;
			long level = global_scenario_index;

			if (level != logged_level)
			{
				logged_level = level;
				error(_error_silent, "universal hud: ammo box %s %.0f,%.0f-%.0f,%.0f, grenades %s %.0f,%.0f-%.0f,%.0f, "
					"clip count at %.0f,%.0f (x%.2f)", universal_hud_boxes[player][_universal_hud_box_ammo].noted ? "at" :
					"none", (double)universal_hud_boxes[player][_universal_hud_box_ammo].rectangle.x0,
					(double)universal_hud_boxes[player][_universal_hud_box_ammo].rectangle.y0,
					(double)universal_hud_boxes[player][_universal_hud_box_ammo].rectangle.x1,
					(double)universal_hud_boxes[player][_universal_hud_box_ammo].rectangle.y1,
					universal_hud_boxes[player][_universal_hud_box_grenades].noted ? "at" : "none",
					(double)universal_hud_boxes[player][_universal_hud_box_grenades].rectangle.x0,
					(double)universal_hud_boxes[player][_universal_hud_box_grenades].rectangle.y0,
					(double)universal_hud_boxes[player][_universal_hud_box_grenades].rectangle.x1,
					(double)universal_hud_boxes[player][_universal_hud_box_grenades].rectangle.y1,
					(double)(middle * scale), (double)(top * scale), (double)scale);
			}
		}
		/* (low: yellow; empty: red) */
		low = state->rounds_loaded <= (short)(state->rounds_loaded_maximum * UNIVERSAL_HUD_LOW_FRACTION);
		snprintf(line, sizeof(line), "%d / %d", (int)state->rounds_loaded, (int)state->rounds_loaded_maximum);
		universal_hud_text_at(font_index, line_height, vx0, vy0, scale, line, middle, top, 0.8f,
			state->rounds_loaded <= 0 ? &red : low ? &amber : &blue, TRUE);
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
