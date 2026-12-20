/*
MENU_SWITCH.C

The main menu's switch between the Xbox's menus and the PC version's
(display.menus, the PC version's by default). ui.map gets the menus
display.menus chooses as its tags load (menu_tags.c), so switching loads
ui.map again, as coming back from a game does.

- The PC version's menus choose with Video Setup > User Interface > Main Menu
  (tools/port_settings.py). OK writes display.menus, and the menus switch
  once the main menu's own screen has the focus again: not while Settings
  is open, whose profile changes are kept only by its own OK.
- The Xbox's menus have no settings screen of the port's, and nothing is
  added to their tags: on their main menu's screen, Y (the keyboard's Tab)
  switches to the PC version's, as does a click or tap on the line drawn at
  its bottom left that says so. The line shows for five seconds each time
  that screen has the focus, then fades; it stays on a touchscreen.

Not while a network game is on (its lobby is at the main menu too), nor
in a game, whose Video Setup (the pause menu's SETTINGS) writes the choice
for the next main menu.

The Xbox's main menu has no way out of the game of its own: B (the
keyboard's Escape) there, or a click or tap on QUIT in the line, opens a
box drawn here with QUIT (the game closes), LAUNCHPAD and BACK, chosen with
the pad's left and right and A, or a click or tap; B closes it. The line
stays up while the Xbox's main menu has the focus.
*/

#include "cseries.h"
#include "bink/bink_playback.h"
#include "input/input.h"
#include "interface/ui_widget.h"
#include "main/main.h"
#include "rasterizer/rasterizer.h"
#include "tag_files/tag_groups.h"
#include "text/draw_string.h"
#include "menu_switch.h"
#include "custom_edition_cache.h"
#include "launchpad_mode.h"

/* ---------- constants */

enum
{
	FONT_GROUP_TAG = 'font',
	UI_WIDGET_DEFINITION_TAG = 'DeLa',
	/* draw_string.c's left-justified text (its enum is its own) */
	_menu_switch_text_left = 0,
	/* how long the line shows once the main menu's screen has the focus,
	the last of it fading */
	MENU_SWITCH_LINE_MILLISECONDS = 5000,
	MENU_SWITCH_LINE_FADE_MILLISECONDS = 500,
	/* draw_string.c's centred text */
	_menu_switch_text_centred = 2,
	/* the quit box's buttons */
	_menu_switch_quit_quit = 0,
	_menu_switch_quit_launchpad,
	_menu_switch_quit_back,
	NUMBER_OF_MENU_SWITCH_QUIT_BUTTONS,
	/* ui_widget.c's feedback sounds (menu_functions.c's) */
	_menu_switch_sound_cursor = 1,
	_menu_switch_sound_forward = 2,
	_menu_switch_sound_back = 3,
};

/* the line, in the menus' 640 by 480: at the bottom left, level with the
build's number at the bottom right; a click or tap anywhere on it (and a
little around it, for a finger) takes it (y0, x0, y1, x1) */
static rectangle2d const menu_switch_line_bounds = { { 403, 64, 421, 400 } };
/* its LAUNCHPAD's part, and its QUIT's */
static rectangle2d const menu_switch_click_bounds = { { 395, 56, 431, 220 } };
static rectangle2d const menu_switch_quit_click_bounds = { { 395, 220, 431, 400 } };
/* (a touchscreen's words, shorter: QUIT drawn on its own, at its part) */
static rectangle2d const menu_switch_quit_word_bounds = { { 403, 230, 421, 400 } };

#ifdef HALO_ANDROID
static char const menu_switch_line[] = "Y: LAUNCHPAD      B: QUIT";
#else
static char const menu_switch_line[] = "Y (TAB) / F9: LAUNCHPAD      B (ESC): QUIT";
#endif

/* the quit box, in the middle of the menus' 640 by 480 (y0, x0, y1, x1),
its buttons side by side along its bottom */
static rectangle2d const menu_switch_quit_box = { { 170, 140, 310, 500 } };
static char const *const menu_switch_quit_labels[NUMBER_OF_MENU_SWITCH_QUIT_BUTTONS] =
	{ "QUIT", "LAUNCHPAD", "BACK" };

/* ---------- prototypes */

/* port_config.c's, menu_tags.c's, network_game_globals.c's, cseries_windows.c's */
void platform_log(char const *format, ...);
void platform_request_quit(void);
void draw_quad(rectangle2d *rectangle, pixel32 color);
int config_write(char const *name, char const *value);
unsigned long config_changes(void);
boolean menu_tags_pc_chosen(void);
int platform_menu_has_touchscreen(void);
char const *menu_tags_main_menu_name(void);
boolean network_game_is_active(void);
unsigned long system_milliseconds(void);

/* ---------- globals */

static struct
{
	/* whether ui.map is loaded, and with which menus */
	boolean ui_loaded;
	boolean choice_initialized;
	boolean pc_menus;
	/* the main menu's own screen: NONE until looked up after ui.map loads */
	long main_menu_tag;
	/* display.menus' choice as config_changes last was */
	unsigned long read_at;
	boolean pc_chosen;
	/* whether the main menu's screen had the focus last frame, and since when */
	boolean main_menu_focused;
	unsigned long main_menu_since;
	/* the quit box up, and its button chosen */
	boolean quit_open;
	short quit_choice;
} menu_switch;

/* ---------- private code */

/* whether display.menus chooses the PC version's menus now, read when the
settings change */
static boolean menu_switch_pc_chosen(
	void)
{
	if (menu_switch.read_at != config_changes())
	{
		menu_switch.read_at = config_changes();
		menu_switch.pc_chosen = menu_tags_pc_chosen();
	}

	return menu_switch.pc_chosen;
}

/* whether the screen is the main menu's own (the one main_screen_shell_load
opens), with nothing on top of it, a movie or a network game */
static boolean menu_switch_at_main_menu(
	long definition_tag_index)
{
	if (!menu_switch.ui_loaded || !main_menu_is_active() || bink_playback_active() ||
		network_game_is_active() || definition_tag_index == NONE)
	{
		return FALSE;
	}
	if (menu_switch.main_menu_tag == NONE)
		menu_switch.main_menu_tag = tag_loaded(UI_WIDGET_DEFINITION_TAG, menu_tags_main_menu_name());

	return definition_tag_index == menu_switch.main_menu_tag;
}

/* whether the Xbox's main menu is up, with its line */
static boolean menu_switch_line_shown(
	long definition_tag_index)
{
	return !menu_switch.pc_menus && !launchpad_is_at_screen() &&
		launchpad_active_title() != _launchpad_title_spv3 &&
		menu_switch_at_main_menu(definition_tag_index);
}

/* how much of the line is drawn, 0 to 1: all of it for its first seconds
on the Xbox's main menu, then less, then none */
static real menu_switch_line_alpha(
	long definition_tag_index)
{
	unsigned long elapsed;

	if (!menu_switch.main_menu_focused || !menu_switch_line_shown(definition_tag_index))
		return 0.0f;
	/* (it stays: the way out of the game, and to the Launchpad) */
	if (platform_menu_has_touchscreen() || menu_switch_line_shown(definition_tag_index))
		return 1.0f;
	elapsed = system_milliseconds() - menu_switch.main_menu_since;
	if (elapsed >= MENU_SWITCH_LINE_MILLISECONDS)
		return 0.0f;
	if (elapsed <= MENU_SWITCH_LINE_MILLISECONDS - MENU_SWITCH_LINE_FADE_MILLISECONDS)
		return 1.0f;

	return (real)(MENU_SWITCH_LINE_MILLISECONDS - elapsed) / MENU_SWITCH_LINE_FADE_MILLISECONDS;
}

/* a quit box's button's bounds */
static void menu_switch_quit_button_bounds(
	short button,
	rectangle2d *bounds)
{
	short width = 100;
	short gap = 15;
	short left = (short)((menu_switch_quit_box.x0 + menu_switch_quit_box.x1 -
		NUMBER_OF_MENU_SWITCH_QUIT_BUTTONS * width - (NUMBER_OF_MENU_SWITCH_QUIT_BUTTONS - 1) * gap) / 2);

	bounds->x0 = (short)(left + button * (width + gap));
	bounds->x1 = (short)(bounds->x0 + width);
	bounds->y1 = (short)(menu_switch_quit_box.y1 - 16);
	bounds->y0 = (short)(bounds->y1 - 26);
}

/* the quit box's button chosen: the game closed, the Launchpad, or the box
closed */
static void menu_switch_quit_choose(
	short button)
{
	menu_switch.quit_open = FALSE;
	switch (button)
	{
	case _menu_switch_quit_quit:
		ui_play_audio_feedback_sound(_menu_switch_sound_forward);
		platform_log("menus: quit from the Xbox's main menu");
		platform_request_quit();
		break;
	case _menu_switch_quit_launchpad:
		ui_play_audio_feedback_sound(_menu_switch_sound_forward);
		menu_switch.ui_loaded = FALSE;
		launchpad_return_to_screen();
		break;
	default:
		ui_play_audio_feedback_sound(_menu_switch_sound_back);
		break;
	}
}

static void menu_switch_quit_open(
	void)
{
	ui_play_audio_feedback_sound(_menu_switch_sound_forward);
	menu_switch.quit_open = TRUE;
	menu_switch.quit_choice = _menu_switch_quit_back;
}

/* chooses the PC version's menus, for menu_switch_update to load */
static void menu_switch_choose_pc(
	void)
{
	if (!config_write("display.menus", "pc"))
		platform_log("menus: could not write display.menus to config.toml");
}

/* ---------- public code */

boolean menu_switch_pc_for_map(
	boolean main_menu)
{
	launchpad_mode_initialize();

	/* A direct launch can start on a gameplay map. After that, only
	loading ui.map commits the title/menu style chosen at Launchpad. */
	if (main_menu || !menu_switch.choice_initialized)
	{
		if (launchpad_is_at_screen())
			menu_switch.pc_menus = TRUE;
		else if (launchpad_active_title() == _launchpad_title_spv3 && custom_edition_spv3_ui_present())
			menu_switch.pc_menus = FALSE;
		else if (launchpad_active_title() == _launchpad_title_xbox)
			menu_switch.pc_menus = FALSE;
		else
			menu_switch.pc_menus = TRUE;
		menu_switch.choice_initialized = TRUE;
	}
	menu_switch.ui_loaded = main_menu;
	menu_switch.main_menu_tag = NONE;
	menu_switch.main_menu_focused = FALSE;
	if (main_menu)
	{
		/* (display.menus as it is now: the menus switch only when it changes,
		so the Launchpad's choice of title, Original Xbox's or Content
		Evolved's, holds whatever else is written to config.toml) */
		menu_switch.read_at = config_changes();
		menu_switch.pc_chosen = menu_tags_pc_chosen();
	}
	return menu_switch.pc_menus;
}

boolean menu_switch_update(
	long definition_tag_index)
{
	short gamepad_index;

	if (!menu_switch_at_main_menu(definition_tag_index))
	{
		menu_switch.main_menu_focused = FALSE;
		menu_switch.quit_open = FALSE;
		return FALSE;
	}
	if (!menu_switch.main_menu_focused)
	{
		menu_switch.main_menu_focused = TRUE;
		menu_switch.main_menu_since = system_milliseconds();
	}
	if (!menu_switch_line_shown(definition_tag_index))
		menu_switch.quit_open = FALSE;
	/* (the quit box up: its buttons alone take the pads' presses, and the
	menu under it none) */
	if (menu_switch.quit_open)
	{
		for (gamepad_index = 0; gamepad_index < MAXIMUM_GAMEPADS && menu_switch.quit_open; gamepad_index++)
		{
			struct gamepad_state const *state = input_has_gamepad(gamepad_index) ?
				input_get_gamepad_state(gamepad_index) : NULL;

			if (!state)
				continue;
			if (state->buttons[_gamepad_analog_button_b] == 1 || state->buttons[_gamepad_binary_button_back] == 1)
				menu_switch_quit_choose(_menu_switch_quit_back);
			else if (state->buttons[_gamepad_analog_button_a] == 1 || state->buttons[_gamepad_binary_button_start] == 1)
				menu_switch_quit_choose(menu_switch.quit_choice);
			else if (state->buttons[_gamepad_binary_button_dpad_left] == 1 && menu_switch.quit_choice > 0)
			{
				menu_switch.quit_choice--;
				ui_play_audio_feedback_sound(_menu_switch_sound_cursor);
			}
			else if (state->buttons[_gamepad_binary_button_dpad_right] == 1 &&
				menu_switch.quit_choice < NUMBER_OF_MENU_SWITCH_QUIT_BUTTONS - 1)
			{
				menu_switch.quit_choice++;
				ui_play_audio_feedback_sound(_menu_switch_sound_cursor);
			}
		}
		return TRUE;
	}
	/* (Y pressed this frame, on any controller: returns from Original Xbox
	to Launchpad; B opens the quit box) */
	if (menu_switch_line_shown(definition_tag_index))
	{
		for (gamepad_index = 0; gamepad_index < MAXIMUM_GAMEPADS; gamepad_index++)
		{
			struct gamepad_state const *state = input_has_gamepad(gamepad_index) ?
				input_get_gamepad_state(gamepad_index) : NULL;

			if (state && state->buttons[_gamepad_analog_button_y] == 1)
			{
				menu_switch.ui_loaded = FALSE;
				launchpad_return_to_screen();
				return TRUE;
			}
			if (state && (state->buttons[_gamepad_analog_button_b] == 1 ||
				state->buttons[_gamepad_binary_button_back] == 1))
			{
				menu_switch_quit_open();
				return TRUE;
			}
		}
	}
	if (!launchpad_is_at_screen() && launchpad_active_title() != _launchpad_title_spv3 &&
		menu_switch.read_at != config_changes())
	{
		boolean before = menu_switch.pc_chosen;
		boolean chosen = menu_switch_pc_chosen();

		if (chosen != before && chosen != menu_switch.pc_menus)
		{
			if (chosen != menu_switch.pc_menus)
			{
				platform_log("menus: the main menu switches to the %s menus",
					menu_switch.pc_menus ? "Xbox's" : "PC version's");
				menu_switch.ui_loaded = FALSE;
				launchpad_select_title(chosen ? _launchpad_title_opence : _launchpad_title_xbox);
				return TRUE;
			}
		}
	}
	return FALSE;
}

void menu_switch_render(
	long definition_tag_index)
{
	real_argb_color color = { 1.0f, 0.55f, 0.7f, 0.95f };

	long font = tag_loaded(FONT_GROUP_TAG, "ui\\small_ui");

	color.alpha = menu_switch_line_alpha(definition_tag_index);
	if (color.alpha <= 0.0f)
		return;
	draw_string_set_draw_mode(font, NONE, _menu_switch_text_left, 0, &color);
	rasterizer_draw_string(&menu_switch_line_bounds, NULL, NULL, 0,
		platform_menu_has_touchscreen() ? "LAUNCHPAD" : menu_switch_line);
	if (platform_menu_has_touchscreen())
		rasterizer_draw_string(&menu_switch_quit_word_bounds, NULL, NULL, 0, "QUIT");
	if (menu_switch.quit_open)
	{
		real_argb_color text_color = { 1.0f, 1.0f, 1.0f, 1.0f };
		real_argb_color title_color = { 1.0f, 0.16f, 0.59f, 1.0f };
		rectangle2d box = menu_switch_quit_box;
		rectangle2d edge;
		rectangle2d title;
		short button;

		draw_quad(&box, 0xE0101820UL);
		edge = box;
		edge.y1 = (short)(edge.y0 + 2);
		draw_quad(&edge, 0xFF2896FFUL);
		edge = box;
		edge.y0 = (short)(edge.y1 - 2);
		draw_quad(&edge, 0xFF2896FFUL);
		title = box;
		title.y0 = (short)(box.y0 + 24);
		title.y1 = (short)(title.y0 + 24);
		draw_string_set_draw_mode(tag_loaded(FONT_GROUP_TAG, "ui\\large_ui"), NONE, _menu_switch_text_centred, 0,
			&title_color);
		rasterizer_draw_string(&title, NULL, NULL, 0, "QUIT HALO?");
		title.y0 = (short)(title.y1 + 8);
		title.y1 = (short)(title.y0 + 18);
		draw_string_set_draw_mode(font, NONE, _menu_switch_text_centred, 0, &text_color);
		rasterizer_draw_string(&title, NULL, NULL, 0, "Close the game, or go back to the Launchpad.");
		for (button = 0; button < NUMBER_OF_MENU_SWITCH_QUIT_BUTTONS; button++)
		{
			rectangle2d bounds;
			rectangle2d words;

			menu_switch_quit_button_bounds(button, &bounds);
			draw_quad(&bounds, button == menu_switch.quit_choice ? 0xFF2896FFUL : 0xFF2A3440UL);
			words = bounds;
			words.y0 = (short)(bounds.y0 + 5);
			draw_string_set_draw_mode(font, NONE, _menu_switch_text_centred, 0, &text_color);
			rasterizer_draw_string(&words, NULL, NULL, 0, menu_switch_quit_labels[button]);
		}
	}

	return;
}

boolean menu_switch_click(
	long definition_tag_index,
	short x,
	short y)
{
	short button;

	if (menu_switch_line_alpha(definition_tag_index) <= 0.0f)
		return FALSE;
	/* (the quit box up: a click on a button chooses it, one elsewhere is its) */
	if (menu_switch.quit_open)
	{
		for (button = 0; button < NUMBER_OF_MENU_SWITCH_QUIT_BUTTONS; button++)
		{
			rectangle2d bounds;

			menu_switch_quit_button_bounds(button, &bounds);
			if (x >= bounds.x0 && x < bounds.x1 && y >= bounds.y0 && y < bounds.y1)
			{
				menu_switch_quit_choose(button);
				break;
			}
		}
		return TRUE;
	}
	if (x >= menu_switch_quit_click_bounds.x0 && x < menu_switch_quit_click_bounds.x1 &&
		y >= menu_switch_quit_click_bounds.y0 && y < menu_switch_quit_click_bounds.y1)
	{
		menu_switch_quit_open();
		return TRUE;
	}
	if (x < menu_switch_click_bounds.x0 || x >= menu_switch_click_bounds.x1 ||
		y < menu_switch_click_bounds.y0 || y >= menu_switch_click_bounds.y1)
	{
		return FALSE;
	}
	menu_switch.ui_loaded = FALSE;
	launchpad_return_to_screen();

	return TRUE;
}
