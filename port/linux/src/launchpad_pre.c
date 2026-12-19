/*
LAUNCHPAD_PRE.C

Pre-engine SDL3 Launchpad for zero-data first launch (Desktop only).
Displays the 3-card OpenCE Launchpad (Original Xbox, OpenCE, Halo SPV3)
and handles Xbox .iso extraction + SPV3 import/linking before launching
into the full Halo engine.
*/

#include "launchpad_pre.h"
#include "launchpad_art.h"
#include "launchpad_bridge.h"
#include "platform.h"
#include "port_config.h"
#include "spv3_extractor.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int lp_pre_initial_title = _launchpad_title_none;

int launchpad_pre_initial_title(void)
{
	return lp_pre_initial_title;
}

/* (macOS: its guest has no SDL renderer of the host's for this window yet;
the Launchpad menu of the game's own is there: launchpad_mode.c) */
#if defined(HALO_ANDROID) || defined(HALO_WEB) || defined(HALO_MACOS)

int launchpad_pre_run(const char *destination, int *chosen_title_out)
{
	(void)destination;
	if (chosen_title_out)
		*chosen_title_out = _launchpad_title_none;
	lp_pre_initial_title = _launchpad_title_none;
	return 0;
}

#else

enum lp_pre_focus
{
	LP_PRE_XBOX = 0,
	LP_PRE_OPENCE = 1,
	LP_PRE_SPV3 = 2,
	LP_PRE_SETUP = 3,
	LP_PRE_QUIT = 4,
	LP_PRE_FOCUS_COUNT = 5
};

enum lp_pre_screen
{
	LP_SCREEN_MAIN = 0,
	LP_SCREEN_XISO_PROGRESS = 1,
	LP_SCREEN_SETUP = 2
};

struct lp_pre_textures
{
	SDL_Texture *header;
	SDL_Texture *footer;
	SDL_Texture *xbox[2];
	SDL_Texture *opence[2];
	SDL_Texture *spv3[2];
	SDL_Texture *btn_setup[2];
	SDL_Texture *btn_quit[2];
};

static SDL_Texture *lp_pre_make_tex(SDL_Renderer *renderer, const char *spec, const char *data_root)
{
	unsigned long w = 0, h = 0;
	unsigned char *rgba = launchpad_art_render_rgba(spec, data_root, &w, &h);
	SDL_Texture *tex;

	if (!rgba)
		return NULL;
	tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
		(int)w, (int)h);
	if (tex)
	{
		SDL_UpdateTexture(tex, NULL, rgba, (int)(w * 4UL));
		SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
		SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
	}
	free(rgba);
	return tex;
}

static void lp_pre_destroy_tex_set(struct lp_pre_textures *t)
{
	int i;

	if (t->header) SDL_DestroyTexture(t->header);
	if (t->footer) SDL_DestroyTexture(t->footer);
	for (i = 0; i < 2; i++)
	{
		if (t->xbox[i]) SDL_DestroyTexture(t->xbox[i]);
		if (t->opence[i]) SDL_DestroyTexture(t->opence[i]);
		if (t->spv3[i]) SDL_DestroyTexture(t->spv3[i]);
		if (t->btn_setup[i]) SDL_DestroyTexture(t->btn_setup[i]);
		if (t->btn_quit[i]) SDL_DestroyTexture(t->btn_quit[i]);
	}
	memset(t, 0, sizeof(*t));
}

static void lp_pre_build_tex_set(SDL_Renderer *renderer, const char *data_root, struct lp_pre_textures *t)
{
	lp_pre_destroy_tex_set(t);
	t->header = lp_pre_make_tex(renderer, "header", data_root);
	t->footer = lp_pre_make_tex(renderer, "footer", data_root);
	t->xbox[0] = lp_pre_make_tex(renderer, "xbox_0", data_root);
	t->xbox[1] = lp_pre_make_tex(renderer, "xbox_1", data_root);
	t->opence[0] = lp_pre_make_tex(renderer, "opence_0", data_root);
	t->opence[1] = lp_pre_make_tex(renderer, "opence_1", data_root);
	t->spv3[0] = lp_pre_make_tex(renderer, "spv3_0", data_root);
	t->spv3[1] = lp_pre_make_tex(renderer, "spv3_1", data_root);
	t->btn_setup[0] = lp_pre_make_tex(renderer, "btn_setup_0", data_root);
	t->btn_setup[1] = lp_pre_make_tex(renderer, "btn_setup_1", data_root);
	t->btn_quit[0] = lp_pre_make_tex(renderer, "btn_quit_0", data_root);
	t->btn_quit[1] = lp_pre_make_tex(renderer, "btn_quit_1", data_root);
}

static int lp_pre_find_nearby_iso(const char *directory, char *out_path, size_t cap)
{
	static const char *const patterns[] = { "*.iso", "*.xiso" };
	int p;

	if (!directory || !directory[0])
		return 0;
	for (p = 0; p < 2; p++)
	{
		int count = 0;
		char **files = SDL_GlobDirectory(directory, patterns[p], SDL_GLOB_CASEINSENSITIVE, &count);
		if (files && count > 0)
		{
			snprintf(out_path, cap, "%s/%s", directory, files[0]);
			SDL_free(files);
			return 1;
		}
		SDL_free(files);
	}
	return 0;
}

static int lp_point_in_rect(float x, float y, const SDL_FRect *r)
{
	return x >= r->x && x < (r->x + r->w) && y >= r->y && y < (r->y + r->h);
}

static void lp_draw_button_pill(SDL_Renderer *r, const SDL_FRect *rect, const char *label,
	int focused, int enabled)
{
	if (!enabled)
		SDL_SetRenderDrawColor(r, 24, 30, 40, 220);
	else if (focused)
		SDL_SetRenderDrawColor(r, 24, 68, 122, 245);
	else
		SDL_SetRenderDrawColor(r, 14, 34, 62, 220);
	SDL_RenderFillRect(r, rect);

	if (!enabled)
		SDL_SetRenderDrawColor(r, 70, 82, 98, 255);
	else if (focused)
		SDL_SetRenderDrawColor(r, 120, 218, 255, 255);
	else
		SDL_SetRenderDrawColor(r, 64, 124, 178, 255);
	SDL_RenderRect(r, rect);

	if (enabled)
		SDL_SetRenderDrawColor(r, 242, 248, 255, 255);
	else
		SDL_SetRenderDrawColor(r, 140, 152, 168, 255);
	SDL_RenderDebugText(r, rect->x + 12.0f, rect->y + (rect->h - 8.0f) * 0.5f, label);
}

static void lp_draw_background(SDL_Renderer *r)
{
	int y;

	SDL_SetRenderDrawColor(r, 6, 12, 22, 255);
	SDL_RenderClear(r);
	for (y = 0; y < 480; y += 4)
	{
		float ny = (float)y / 480.0f;
		SDL_FRect strip = { 0.0f, (float)y, 640.0f, 4.0f };
		Uint8 cr = (Uint8)(6.0f + 10.0f * (1.0f - ny));
		Uint8 cg = (Uint8)(14.0f + 24.0f * (1.0f - ny));
		Uint8 cb = (Uint8)(26.0f + 42.0f * (1.0f - ny));
		SDL_SetRenderDrawColor(r, cr, cg, cb, 255);
		SDL_RenderFillRect(r, &strip);
	}
}

int launchpad_pre_run(const char *destination, int *chosen_title_out)
{
	static const SDL_FRect r_header = { 90.0f, 4.0f, 460.0f, 54.0f };
	static const SDL_FRect r_cards[3] = {
		{ 57.0f, 58.0f, 526.0f, 120.0f },
		{ 57.0f, 176.0f, 526.0f, 120.0f },
		{ 57.0f, 294.0f, 526.0f, 120.0f }
	};
	static const SDL_FRect r_setup = { 83.0f, 417.0f, 144.0f, 26.0f };
	static const SDL_FRect r_quit = { 413.0f, 417.0f, 144.0f, 26.0f };
	static const SDL_FRect r_footer = { 80.0f, 454.0f, 480.0f, 18.0f };

	/* Content Setup buttons (DELETE XBOX, gap, DELETE SPV3, centered BACK) */
	static const SDL_FRect r_set_btns[3] = {
		{ 120.0f, 360.0f, 168.0f, 32.0f }, /* 3: Delete Xbox */
		{ 352.0f, 360.0f, 168.0f, 32.0f }, /* 5: Delete SPV3 */
		{ 236.0f, 408.0f, 168.0f, 32.0f } /* 6: Back */
	};
	static const int content_btn_ids[3] = { 3, 5, 6 };
	/* SPV3 Installer buttons (centered EXTRACT above, evenly centered ZIP / FOLDER / BACK below) */
	static const SDL_FRect r_spv3_btns[4] = {
		{ 74.0f, 406.0f, 152.0f, 30.0f }, /* 1: Pick SPV3 .ZIP */
		{ 244.0f, 406.0f, 152.0f, 30.0f }, /* 2: Pick SPV3 Folder */
		{ 226.0f, 358.0f, 188.0f, 32.0f }, /* 4: Extract / Link / Cancel */
		{ 414.0f, 406.0f, 152.0f, 30.0f } /* 6: Back */
	};

	SDL_Window *window;
	SDL_Renderer *renderer;
	struct lp_pre_textures tex;
	enum lp_pre_screen screen = LP_SCREEN_MAIN;
	int focus = LP_PRE_OPENCE;
	int setup_focus = 0;
	int setup_spv3_only = 0;
	int confirm_delete = 0; /* 0=none, 1=spv3, 2=xbox */
	int pending_title = _launchpad_title_opence;
	int from_card_click = 0;
	int result = 0;
	int done = 0;
	char status_banner[256] = "";
	SDL_Texture *banner_tex = NULL;
	char banner_cached[256] = "";
	struct spv3_extract_plan spv3_plan;
	int last_spv3_state = SPV3_EXTRACT_IDLE;

	lp_pre_initial_title = _launchpad_title_none;
	if (chosen_title_out)
		*chosen_title_out = _launchpad_title_none;
	memset(&tex, 0, sizeof(tex));
	memset(&spv3_plan, 0, sizeof(spv3_plan));

	window = SDL_CreateWindow("Content Evolved Launchpad", 1280, 720,
		SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
	if (!window)
		return 0;
	renderer = SDL_CreateRenderer(window, NULL);
	if (!renderer)
	{
		SDL_DestroyWindow(window);
		return 0;
	}
	SDL_SetRenderVSync(renderer, 1);
	SDL_SetRenderLogicalPresentation(renderer, 640, 480, SDL_LOGICAL_PRESENTATION_LETTERBOX);

	launchpad_art_clear_cached_sources();
	lp_pre_build_tex_set(renderer, destination, &tex);

	while (!done)
	{
		SDL_Event event;

		while (SDL_PollEvent(&event))
		{
			SDL_ConvertEventToRenderCoordinates(renderer, &event);
			if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
			{
				result = 0;
				done = 1;
				break;
			}
			if (screen == LP_SCREEN_MAIN)
			{
				int activate = 0;
				if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat)
				{
					SDL_Scancode sc = event.key.scancode;
					if (sc == SDL_SCANCODE_ESCAPE)
					{
						result = 0;
						done = 1;
						break;
					}
					else if (sc == SDL_SCANCODE_UP)
					{
						if (focus == LP_PRE_SETUP || focus == LP_PRE_QUIT)
							focus = LP_PRE_SPV3;
						else if (focus > LP_PRE_XBOX)
							focus--;
					}
					else if (sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_TAB)
					{
						if (focus < LP_PRE_QUIT)
							focus++;
						else
							focus = LP_PRE_XBOX;
					}
					else if (sc == SDL_SCANCODE_LEFT)
					{
						if (focus == LP_PRE_QUIT) focus = LP_PRE_SETUP;
					}
					else if (sc == SDL_SCANCODE_RIGHT)
					{
						if (focus == LP_PRE_SETUP) focus = LP_PRE_QUIT;
					}
					else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE)
					{
						activate = 1;
					}
				}
				else if (event.type == SDL_EVENT_MOUSE_MOTION)
				{
					float mx = event.motion.x;
					float my = event.motion.y;
					int i;
					for (i = 0; i < 3; i++)
					{
						if (lp_point_in_rect(mx, my, &r_cards[i]))
							focus = i;
					}
					if (lp_point_in_rect(mx, my, &r_setup)) focus = LP_PRE_SETUP;
					if (lp_point_in_rect(mx, my, &r_quit)) focus = LP_PRE_QUIT;
				}
				else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT)
				{
					float mx = event.button.x;
					float my = event.button.y;
					int i;
					for (i = 0; i < 3; i++)
					{
						if (lp_point_in_rect(mx, my, &r_cards[i]))
						{
							focus = i;
							activate = 1;
						}
					}
					if (lp_point_in_rect(mx, my, &r_setup))
					{
						focus = LP_PRE_SETUP;
						activate = 1;
					}
					if (lp_point_in_rect(mx, my, &r_quit))
					{
						focus = LP_PRE_QUIT;
						activate = 1;
					}
				}

				if (activate)
				{
					if (focus == LP_PRE_QUIT)
					{
						result = 0;
						done = 1;
						break;
					}
					else if (focus == LP_PRE_SETUP)
					{
						screen = LP_SCREEN_SETUP;
						setup_spv3_only = 0;
						setup_focus = platform_has_xbox_maps(destination) ? 3 : 6;
						confirm_delete = 0;
						memset(&spv3_plan, 0, sizeof(spv3_plan));
						spv3_extract_reset();
						last_spv3_state = SPV3_EXTRACT_IDLE;
						status_banner[0] = '\0';
					}
					else if (focus == LP_PRE_SPV3)
					{
						if (platform_has_spv3_maps(destination, NULL, 0))
						{
							if (platform_has_xbox_maps(destination))
							{
								lp_pre_initial_title = _launchpad_title_spv3;
								if (chosen_title_out) *chosen_title_out = _launchpad_title_spv3;
								result = 1;
								done = 1;
								break;
							}
							snprintf(status_banner, sizeof(status_banner),
								"SPV3.4 READY  |  IMPORT ORIGINAL HALO XBOX .ISO TO LAUNCH");
						}
						else
						{
							screen = LP_SCREEN_SETUP;
							setup_spv3_only = 1;
							setup_focus = 1;
							confirm_delete = 0;
							memset(&spv3_plan, 0, sizeof(spv3_plan));
							spv3_extract_reset();
							last_spv3_state = SPV3_EXTRACT_IDLE;
							status_banner[0] = '\0';
						}
					}
					else
					{
						pending_title = (focus == LP_PRE_XBOX) ?
							_launchpad_title_xbox : _launchpad_title_opence;
						if (platform_has_xbox_maps(destination))
						{
							lp_pre_initial_title = pending_title;
							if (chosen_title_out) *chosen_title_out = pending_title;
							result = 1;
							done = 1;
							break;
						}
						else
						{
							char iso_path[1024] = "";
							if (lp_pre_find_nearby_iso(destination, iso_path, sizeof(iso_path)) ||
								platform_pick_file("Xbox Disc Image", "iso;xiso", destination,
									iso_path, sizeof(iso_path)))
							{
								platform_extract_xbox_iso_reset();
								if (platform_extract_xbox_iso_start(iso_path, destination))
								{
									from_card_click = 1;
									screen = LP_SCREEN_XISO_PROGRESS;
									status_banner[0] = '\0';
								}
								else
								{
									snprintf(status_banner, sizeof(status_banner),
										"Could not start Xbox .ISO extraction.");
								}
							}
						}
					}
				}
			}
			else if (screen == LP_SCREEN_SETUP)
			{
				struct spv3_extract_progress sp;
				int activate = 0;
				static const int spv3_btn_ids[4] = { 1, 2, 4, 6 };

				spv3_extract_poll(&sp);
				if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat)
				{
					SDL_Scancode sc = event.key.scancode;
					if (sc == SDL_SCANCODE_ESCAPE)
					{
						if (sp.state == SPV3_EXTRACT_RUNNING)
							spv3_extract_cancel();
						else
						{
							confirm_delete = 0;
							screen = LP_SCREEN_MAIN;
						}
					}
					else if (sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_UP)
					{
						if (setup_spv3_only)
						{
							if (sp.state == SPV3_EXTRACT_RUNNING)
								setup_focus = 4;
							else
							{
								int idx = 0, k;
								for (k = 0; k < 4; k++) if (spv3_btn_ids[k] == setup_focus) idx = k;
								setup_focus = spv3_btn_ids[(idx + 3) % 4];
							}
						}
						else
						{
							int idx = 0, k;
							for (k = 0; k < 3; k++) if (content_btn_ids[k] == setup_focus) idx = k;
							setup_focus = content_btn_ids[(idx + 2) % 3];
						}
					}
					else if (sc == SDL_SCANCODE_RIGHT || sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_TAB)
					{
						if (setup_spv3_only)
						{
							if (sp.state == SPV3_EXTRACT_RUNNING)
								setup_focus = 4;
							else
							{
								int idx = 0, k;
								for (k = 0; k < 4; k++) if (spv3_btn_ids[k] == setup_focus) idx = k;
								setup_focus = spv3_btn_ids[(idx + 1) % 4];
							}
						}
						else
						{
							int idx = 0, k;
							for (k = 0; k < 3; k++) if (content_btn_ids[k] == setup_focus) idx = k;
							setup_focus = content_btn_ids[(idx + 1) % 3];
						}
					}
					else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE)
					{
						activate = 1;
					}
				}
				else if (event.type == SDL_EVENT_MOUSE_MOTION)
				{
					if (setup_spv3_only)
					{
						int k;
						for (k = 0; k < 4; k++)
						{
							if (sp.state == SPV3_EXTRACT_RUNNING && spv3_btn_ids[k] != 4)
								continue;
							if (lp_point_in_rect(event.motion.x, event.motion.y, &r_spv3_btns[k]))
								setup_focus = spv3_btn_ids[k];
						}
					}
					else
					{
						int i;
						for (i = 0; i < 3; i++)
						{
							if (lp_point_in_rect(event.motion.x, event.motion.y, &r_set_btns[i]))
								setup_focus = content_btn_ids[i];
						}
					}
				}
				else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT)
				{
					if (setup_spv3_only)
					{
						int k;
						for (k = 0; k < 4; k++)
						{
							if (sp.state == SPV3_EXTRACT_RUNNING && spv3_btn_ids[k] != 4)
								continue;
							if (lp_point_in_rect(event.button.x, event.button.y, &r_spv3_btns[k]))
							{
								setup_focus = spv3_btn_ids[k];
								activate = 1;
							}
						}
					}
					else
					{
						int i;
						for (i = 0; i < 3; i++)
						{
							if (lp_point_in_rect(event.button.x, event.button.y, &r_set_btns[i]))
							{
								setup_focus = content_btn_ids[i];
								activate = 1;
							}
						}
					}
				}

				if (activate)
				{
					if (setup_focus != 3 && setup_focus != 5)
						confirm_delete = 0;

					if (setup_focus == 0 && !setup_spv3_only && sp.state != SPV3_EXTRACT_RUNNING)
					{
						char iso_path[1024] = "";
						if (platform_pick_file("Xbox Disc Image", "iso;xiso", destination,
							iso_path, sizeof(iso_path)))
						{
							platform_extract_xbox_iso_reset();
							if (platform_extract_xbox_iso_start(iso_path, destination))
							{
								from_card_click = 0;
								pending_title = _launchpad_title_opence;
								screen = LP_SCREEN_XISO_PROGRESS;
							}
						}
					}
					else if (setup_focus == 1 && sp.state != SPV3_EXTRACT_RUNNING)
					{
						char zip_path[1024] = "";
						if (platform_pick_file("SPV3.4 Archive", "zip", destination,
							zip_path, sizeof(zip_path)))
						{
							char dest_spv3[512];
							spv3_extract_set_source_dir(zip_path);
							snprintf(dest_spv3, sizeof(dest_spv3), "%s/spv34_maps", destination);
							spv3_extract_probe(zip_path, dest_spv3, &spv3_plan);
						}
					}
					else if (setup_focus == 2 && sp.state != SPV3_EXTRACT_RUNNING)
					{
						char dir_path[1024] = "";
						if (platform_pick_folder(destination, dir_path, sizeof(dir_path)))
						{
							char dest_spv3[512];
							spv3_extract_set_source_dir(dir_path);
							snprintf(dest_spv3, sizeof(dest_spv3), "%s/spv34_maps", destination);
							spv3_extract_probe(dir_path, dest_spv3, &spv3_plan);
						}
					}
					else if (setup_focus == 3 && !setup_spv3_only && sp.state != SPV3_EXTRACT_RUNNING)
					{
						if (platform_has_xbox_maps(destination))
						{
							if (confirm_delete != 2)
							{
								confirm_delete = 2;
								snprintf(status_banner, sizeof(status_banner),
									"Click CONFIRM DEL again to delete extracted Xbox maps/.");
							}
							else
							{
								confirm_delete = 0;
								if (platform_delete_xbox_maps(destination, status_banner, (int)sizeof(status_banner)))
								{
									launchpad_art_clear_cached_sources();
									launchpad_art_clear_xbox_sources();
									lp_pre_build_tex_set(renderer, destination, &tex);
								}
							}
						}
					}
					else if (setup_focus == 4)
					{
						if (sp.state == SPV3_EXTRACT_RUNNING)
						{
							spv3_extract_cancel();
						}
						else if (!platform_has_spv3_maps(destination, NULL, 0) &&
							spv3_plan.valid && !spv3_plan.insufficient_space &&
							(spv3_plan.source_is_existing || spv3_plan.remaining_count > 0))
						{
							spv3_extract_start(&spv3_plan);
						}
					}
					else if (setup_focus == 5 && !setup_spv3_only && sp.state != SPV3_EXTRACT_RUNNING)
					{
						if (platform_has_spv3_maps(destination, NULL, 0))
						{
							if (confirm_delete != 1)
							{
								confirm_delete = 1;
								snprintf(status_banner, sizeof(status_banner),
									"Click CONFIRM DEL again to remove/unlink SPV3.4.");
							}
							else
							{
								confirm_delete = 0;
								if (platform_delete_spv3_maps(destination, status_banner, (int)sizeof(status_banner)))
								{
									memset(&spv3_plan, 0, sizeof(spv3_plan));
									spv3_extract_reset();
									last_spv3_state = SPV3_EXTRACT_IDLE;
									launchpad_art_clear_cached_sources();
									lp_pre_build_tex_set(renderer, destination, &tex);
								}
							}
						}
					}
					else if (setup_focus == 6)
					{
						confirm_delete = 0;
						if (sp.state == SPV3_EXTRACT_RUNNING)
							spv3_extract_cancel();
						launchpad_art_clear_cached_sources();
						lp_pre_build_tex_set(renderer, destination, &tex);
						screen = LP_SCREEN_MAIN;
					}
				}
			}
		}

		if (done)
			break;

		if (screen == LP_SCREEN_XISO_PROGRESS)
		{
			struct platform_xiso_progress xp;
			platform_extract_xbox_iso_poll(&xp);
			if (xp.state == 2)
			{
				launchpad_art_clear_cached_sources();
				launchpad_art_clear_xbox_sources();
				lp_pre_build_tex_set(renderer, destination, &tex);
				if (from_card_click && platform_has_xbox_maps(destination))
				{
					lp_pre_initial_title = pending_title;
					if (chosen_title_out) *chosen_title_out = pending_title;
					result = 1;
					done = 1;
					break;
				}
				snprintf(status_banner, sizeof(status_banner), "Xbox Halo maps extracted cleanly!");
				screen = LP_SCREEN_SETUP;
			}
			else if (xp.state == 3)
			{
				snprintf(status_banner, sizeof(status_banner), "Extraction error: %s",
					xp.error[0] ? xp.error : "unknown error");
				screen = LP_SCREEN_MAIN;
			}
		}
		else if (screen == LP_SCREEN_SETUP)
		{
			struct spv3_extract_progress sp;
			spv3_extract_poll(&sp);
			if (sp.state == SPV3_EXTRACT_DONE && last_spv3_state != SPV3_EXTRACT_DONE)
			{
				launchpad_art_clear_cached_sources();
				lp_pre_build_tex_set(renderer, destination, &tex);
				snprintf(status_banner, sizeof(status_banner),
					spv3_plan.source_is_existing ? "Linked existing SPV3.4 installation!" : "SPV3.4 extracted cleanly!");
			}
			else if (sp.state == SPV3_EXTRACT_ERROR && last_spv3_state != SPV3_EXTRACT_ERROR)
			{
				snprintf(status_banner, sizeof(status_banner), "%s",
					sp.error_message[0] ? sp.error_message : "SPV3.4 extraction failed.");
			}
			else if (sp.state == SPV3_EXTRACT_CANCELLED && last_spv3_state != SPV3_EXTRACT_CANCELLED)
			{
				snprintf(status_banner, sizeof(status_banner), "%s",
					sp.current_status[0] ? sp.current_status : "SPV3.4 extraction cancelled.");
			}
			last_spv3_state = sp.state;
		}

		lp_draw_background(renderer);

		if (screen == LP_SCREEN_MAIN)
		{
			SDL_Texture *card_tex[3];
			int i;

			card_tex[0] = (focus == LP_PRE_XBOX) ? tex.xbox[1] : tex.xbox[0];
			card_tex[1] = (focus == LP_PRE_OPENCE) ? tex.opence[1] : tex.opence[0];
			card_tex[2] = (focus == LP_PRE_SPV3) ? tex.spv3[1] : tex.spv3[0];

			if (tex.header) SDL_RenderTexture(renderer, tex.header, NULL, &r_header);
			for (i = 0; i < 3; i++)
			{
				if (card_tex[i])
					SDL_RenderTexture(renderer, card_tex[i], NULL, &r_cards[i]);
			}
			if (tex.btn_setup[focus == LP_PRE_SETUP ? 1 : 0])
				SDL_RenderTexture(renderer, tex.btn_setup[focus == LP_PRE_SETUP ? 1 : 0], NULL, &r_setup);
			if (tex.btn_quit[focus == LP_PRE_QUIT ? 1 : 0])
				SDL_RenderTexture(renderer, tex.btn_quit[focus == LP_PRE_QUIT ? 1 : 0], NULL, &r_quit);
			if (!status_banner[0] && tex.footer)
				SDL_RenderTexture(renderer, tex.footer, NULL, &r_footer);

			if (status_banner[0])
			{
				SDL_FRect msg_box = { 57.0f, 443.0f, 526.0f, 24.0f };
				if (strcmp(banner_cached, status_banner) != 0)
				{
					unsigned long bw = 0, bh = 0;
					unsigned char *rgba;

					if (banner_tex)
					{
						SDL_DestroyTexture(banner_tex);
						banner_tex = NULL;
					}
					rgba = launchpad_art_render_banner_rgba(status_banner, &bw, &bh);
					if (rgba)
					{
						banner_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
							SDL_TEXTUREACCESS_STATIC, (int)bw, (int)bh);
						if (banner_tex)
						{
							SDL_UpdateTexture(banner_tex, NULL, rgba, (int)(bw * 4UL));
							SDL_SetTextureScaleMode(banner_tex, SDL_SCALEMODE_LINEAR);
							SDL_SetTextureBlendMode(banner_tex, SDL_BLENDMODE_BLEND);
						}
						free(rgba);
					}
					snprintf(banner_cached, sizeof(banner_cached), "%s", status_banner);
				}
				if (banner_tex)
				{
					SDL_RenderTexture(renderer, banner_tex, NULL, &msg_box);
				}
				else
				{
					SDL_SetRenderDrawColor(renderer, 16, 28, 48, 235);
					SDL_RenderFillRect(renderer, &msg_box);
					SDL_SetRenderDrawColor(renderer, 120, 218, 255, 255);
					SDL_RenderRect(renderer, &msg_box);
					SDL_SetRenderDrawColor(renderer, 255, 240, 180, 255);
					SDL_RenderDebugText(renderer, msg_box.x + 10.0f, msg_box.y + 8.0f, status_banner);
				}
			}
		}
		else if (screen == LP_SCREEN_XISO_PROGRESS)
		{
			struct platform_xiso_progress xp;
			SDL_FRect panel = { 60.0f, 140.0f, 520.0f, 180.0f };
			SDL_FRect bar_bg = { 84.0f, 242.0f, 472.0f, 22.0f };
			SDL_FRect bar_fg = bar_bg;
			char line[256];
			float frac;

			platform_extract_xbox_iso_poll(&xp);
			frac = xp.total ? (float)((double)xp.done / (double)xp.total) : 0.0f;
			if (frac < 0.0f) frac = 0.0f;
			if (frac > 1.0f) frac = 1.0f;

			SDL_SetRenderDrawColor(renderer, 12, 24, 42, 245);
			SDL_RenderFillRect(renderer, &panel);
			SDL_SetRenderDrawColor(renderer, 100, 198, 245, 255);
			SDL_RenderRect(renderer, &panel);

			SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
			SDL_RenderDebugText(renderer, 84.0f, 166.0f, "EXTRACTING ORIGINAL XBOX HALO MAPS (.ISO)...");
			snprintf(line, sizeof(line), "File: %s", xp.current_file[0] ? xp.current_file : "Preparing...");
			SDL_SetRenderDrawColor(renderer, 196, 224, 245, 255);
			SDL_RenderDebugText(renderer, 84.0f, 196.0f, line);
			snprintf(line, sizeof(line), "%llu / %llu MB  (%.0f%%)",
				xp.done >> 20, xp.total >> 20, (double)(frac * 100.0f));
			SDL_RenderDebugText(renderer, 84.0f, 218.0f, line);

			SDL_SetRenderDrawColor(renderer, 36, 48, 64, 255);
			SDL_RenderFillRect(renderer, &bar_bg);
			bar_fg.w *= frac;
			SDL_SetRenderDrawColor(renderer, 88, 204, 255, 255);
			SDL_RenderFillRect(renderer, &bar_fg);
		}
		else /* LP_SCREEN_SETUP */
		{
			struct spv3_extract_progress sp;
			SDL_FRect panel = { 44.0f, 44.0f, 552.0f, 404.0f };
			SDL_FRect bar_bg = { 64.0f, 306.0f, 512.0f, 18.0f };
			SDL_FRect bar_fg = bar_bg;
			char line[256];
			const char *action_lbl;
			int action_enabled = 0;
			int xbox_ok = platform_has_xbox_maps(destination);
			int spv3_ok = platform_has_spv3_maps(destination, line, (int)sizeof(line));

			spv3_extract_poll(&sp);
			SDL_SetRenderDrawColor(renderer, 12, 24, 42, 245);
			SDL_RenderFillRect(renderer, &panel);
			SDL_SetRenderDrawColor(renderer, 100, 198, 245, 255);
			SDL_RenderRect(renderer, &panel);

			SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
			SDL_RenderDebugText(renderer, 64.0f, 64.0f,
				setup_spv3_only ? "HALO SPV3.4 INSTALLER" : "CONTENT EVOLVED SETUP & IMPORTER");

			if (!setup_spv3_only)
			{
				SDL_SetRenderDrawColor(renderer, xbox_ok ? 132 : 255, xbox_ok ? 245 : 112, xbox_ok ? 160 : 112, 255);
				SDL_RenderDebugText(renderer, 64.0f, 94.0f,
					xbox_ok ? "ORIGINAL XBOX / CONTENT EVOLVED: READY" :
						"ORIGINAL XBOX / CONTENT EVOLVED: NOT INSTALLED (Pick Xbox .ISO)");
			}

			SDL_SetRenderDrawColor(renderer, spv3_ok ? 132 : 220, spv3_ok ? 245 : 220, spv3_ok ? 160 : 228, 255);
			SDL_RenderDebugText(renderer, 64.0f, setup_spv3_only ? 94.0f : 114.0f,
				spv3_ok ? "HALO SPV3.4: READY" : "HALO SPV3.4: NOT INSTALLED (Pick SPV3.4 .ZIP or Folder)");

			SDL_SetRenderDrawColor(renderer, 196, 224, 245, 255);
			if (sp.state == SPV3_EXTRACT_RUNNING)
			{
				float frac = sp.bytes_total ? (float)((double)sp.bytes_done / (double)sp.bytes_total) : 0.0f;
				snprintf(line, sizeof(line), "SPV3.4: %s (%d/%d files, %.1f / %.1f GB)",
					sp.current_file[0] ? sp.current_file : "...",
					sp.files_done, sp.files_total,
					(double)sp.bytes_done / 1073741824.0,
					(double)sp.bytes_total / 1073741824.0);
				SDL_RenderDebugText(renderer, 64.0f, 152.0f, line);
				SDL_RenderDebugText(renderer, 64.0f, 174.0f, sp.current_status);

				SDL_SetRenderDrawColor(renderer, 36, 48, 64, 255);
				SDL_RenderFillRect(renderer, &bar_bg);
				bar_fg.w *= (frac > 1.0f ? 1.0f : (frac < 0.0f ? 0.0f : frac));
				SDL_SetRenderDrawColor(renderer, 88, 204, 255, 255);
				SDL_RenderFillRect(renderer, &bar_fg);
			}
			else if (spv3_plan.valid)
			{
				snprintf(line, sizeof(line), "Source: %.58s", spv3_plan.source_data_dir);
				SDL_RenderDebugText(renderer, 64.0f, 152.0f, line);
				if (spv3_ok)
				{
					SDL_SetRenderDrawColor(renderer, 255, 214, 132, 255);
					SDL_RenderDebugText(renderer, 64.0f, 174.0f,
						"SPV3.4 is already installed. Delete SPV3.4 in Content Setup to reinstall.");
				}
				else if (spv3_plan.source_is_existing)
				{
					SDL_SetRenderDrawColor(renderer, 132, 245, 160, 255);
					SDL_RenderDebugText(renderer, 64.0f, 174.0f,
						"Existing SPV3.4 folder detected - click LINK SPV3.4 to use in-place (0 bytes copied).");
				}
				else
				{
					snprintf(line, sizeof(line), "Plan: %d maps, %d shared, %d lua (%.2f GB to extract)",
						spv3_plan.maps_count, spv3_plan.resources_count, spv3_plan.lua_count,
						(double)spv3_plan.remaining_bytes / 1073741824.0);
					SDL_RenderDebugText(renderer, 64.0f, 174.0f, line);
				}
			}
			else if (setup_spv3_only)
			{
				SDL_RenderDebugText(renderer, 64.0f, 152.0f,
					spv3_plan.error_message[0] ? spv3_plan.error_message :
					"Pick your SPV3.4 .ZIP archive or an unpacked SPV3.4 directory.");
				SDL_RenderDebugText(renderer, 64.0f, 172.0f,
					"SPV3.3 archives/folders are rejected. EXTRACT unlocks once selected.");
			}
			else
			{
				SDL_RenderDebugText(renderer, 64.0f, 152.0f,
					"Manage installed Xbox and SPV3.4 content directories below.");
				SDL_RenderDebugText(renderer, 64.0f, 172.0f,
					"Use DELETE XBOX / DELETE SPV3.4 to remove or unlink an install.");
			}

			if (status_banner[0])
			{
				SDL_SetRenderDrawColor(renderer, 255, 240, 176, 255);
				SDL_RenderDebugText(renderer, 64.0f, 240.0f, status_banner);
			}

			if (sp.state == SPV3_EXTRACT_RUNNING)
			{
				action_lbl = "CANCEL";
				action_enabled = 1;
			}
			else if (spv3_ok)
			{
				action_lbl = "EXTRACT";
				action_enabled = 0;
			}
			else if (spv3_plan.valid && spv3_plan.source_is_existing)
			{
				action_lbl = "LINK SPV3.4";
				action_enabled = 1;
			}
			else if (spv3_plan.valid && !spv3_plan.insufficient_space && spv3_plan.remaining_count > 0)
			{
				action_lbl = "EXTRACT";
				action_enabled = 1;
			}
			else
			{
				action_lbl = "EXTRACT";
				action_enabled = 0;
			}

			if (setup_spv3_only)
			{
				lp_draw_button_pill(renderer, &r_spv3_btns[2], action_lbl, setup_focus == 4, action_enabled);
				if (sp.state != SPV3_EXTRACT_RUNNING)
				{
					lp_draw_button_pill(renderer, &r_spv3_btns[0], "PICK SPV3.4 .ZIP", setup_focus == 1, 1);
					lp_draw_button_pill(renderer, &r_spv3_btns[1], "PICK SPV3.4 DIR", setup_focus == 2, 1);
					lp_draw_button_pill(renderer, &r_spv3_btns[3], "BACK", setup_focus == 6, 1);
				}
			}
			else
			{
				lp_draw_button_pill(renderer, &r_set_btns[0],
					confirm_delete == 2 ? "CONFIRM DEL" : "DELETE XBOX",
					setup_focus == 3, xbox_ok && sp.state != SPV3_EXTRACT_RUNNING);
				lp_draw_button_pill(renderer, &r_set_btns[1],
					confirm_delete == 1 ? "CONFIRM DEL" : "DELETE SPV3.4",
					setup_focus == 5, spv3_ok && sp.state != SPV3_EXTRACT_RUNNING);
				lp_draw_button_pill(renderer, &r_set_btns[2], "BACK", setup_focus == 6, 1);
			}
		}

		SDL_RenderPresent(renderer);
		SDL_Delay(16);
	}

	{
		struct spv3_extract_progress sp;
		int wait_ms;

		spv3_extract_poll(&sp);
		if (sp.state == SPV3_EXTRACT_RUNNING)
		{
			spv3_extract_cancel();
			for (wait_ms = 0; wait_ms < 5000; wait_ms += 10)
			{
				spv3_extract_poll(&sp);
				if (sp.state != SPV3_EXTRACT_RUNNING)
					break;
				SDL_Delay(10);
			}
		}
	}

	if (banner_tex) SDL_DestroyTexture(banner_tex);
	lp_pre_destroy_tex_set(&tex);
	SDL_DestroyRenderer(renderer);
	SDL_DestroyWindow(window);
	return result;
}

#endif /* !HALO_ANDROID && !HALO_WEB && !HALO_MACOS */
