/*
RENDER.C

symbols in this file:
001743B0 0020:
	_render_effects (0000)
001743D0 0010:
	_render_initialize (0000)
001743E0 0010:
	_render_initialize_for_new_map (0000)
001743F0 0010:
	_render_dispose_from_old_map (0000)
00174400 0010:
	_render_dispose (0000)
00174410 0110:
	_render_nonplayer_frame (0000)
00174520 00f0:
	_render_frame_pregame (0000)
00174610 0020:
	_render_frame_present (0000)
00174630 0070:
	_render_location_visible (0000)
001746A0 0050:
	_rendered_cluster_get (0000)
001746F0 03f0:
	_render_window (0000)
00174AE0 03f0:
	_render_player_frame (0000)
00174ED0 00f0:
	_render_frame (0000)
0029F44C 001f:
	??_C@_0BP@JNDFGHKA@c?3?2halo?2SOURCE?2render?2render?4c?$AA@ (0000)
0029F470 0061:
	??_C@_0GB@NHJDHKGO@location?9?$DOcluster_index?$DO?$DN0?5?$CG?$CG?5lo@ (0000)
0029F4D8 0052:
	??_C@_0FC@DLFICDJP@rendered_cluster_index?$DO?$DN0?5?$CG?$CG?5ren@ (0000)
0029F530 0052:
	??_C@_0FC@NBMIPGBN@window?9?$DOrender_camera?4viewport_b@ (0000)
0029F588 0051:
	??_C@_0FB@IDPOBHAJ@window?9?$DOrender_camera?4viewport_b@ (0000)
0029F5DC 002c:
	??_C@_0CM@LKHLGDKF@window?9?$DOrender_camera?4viewport_b@ (0000)
0029F608 002c:
	??_C@_0CM@HBCHLAAA@window?9?$DOrender_camera?4viewport_b@ (0000)
0029F638 006d:
	??_C@_0GN@PKELCNNH@?$CBmemcmp?$CI?$CGwindow?9?$DOrender_camera?4w@ (0000)
0029F6A8 0071:
	??_C@_0HB@BCLIBPGM@?$CBmemcmp?$CI?$CGwindow?9?$DOrender_camera?4v@ (0000)
0029F720 0048:
	??_C@_0EI@NGOLLMDP@?$CD?$CD?$CD?5ERROR?5something?5is?5wrong?5wit@ (0000)
0030D4D2 0004:
	_render_contrails_enabled (0000)
	_render_particles_enabled (0001)
	_render_particle_systems_enabled (0002)
	_render_weather_particle_systems_enabled (0003)
004B8B22 0001:
	_render_invalid_fog_warning_displayed (0000)
*/

/* ---------- headers */

#include "cseries.h"
#include "opence_features.h" /* port: OPENCE_ENABLE_FORGE */
#include "cseries/cseries_windows.h"
#include "cseries/errors.h"
#include "render.h"
#include "render_cameras_internal.h"
#include "render_particles.h"
#include "objects.h"
#include "render_sprite.h"
#include "scenario.h"
#include "structure_bsp_definitions.h"
#include "effects/player_effects.h"
#include "structures/structure_visibility.h"
#include "rasterizer.h"
#include "network_replay.h" /* port: port/linux/game/network_replay_playback.c */
#include "rasterizer/rasterizer_lights.h"
#include "profile.h"
#include "progress_bar.h"
#include "ui_widget.h"
#include "bink_playback.h"
#include "game.h"
#include "game_engine.h"
#include "interface/first_person_weapons.h"
#include "interface/interface.h"
#include "editor_stubs.h"
#include "render_debug.h"
#include "objects/object_lights_rendering.h"
#include "effects/particle_systems.h"
#include "effects/weather_particle_systems.h"
#include "main/main.h"
#include "structures/structures.h"
#include "bitmaps/bitmap_group.h"
#include "cache/texture_cache.h"
#include "camera/director.h"
#include "cutscene/cinematics.h"
#include "game/players.h"
#include "interface/hud.h"
#include "units/units.h"
/* port: static transparent part links for the newly loaded model tags. */
#include "models/models.h"
#include "structure_culling.h" /* port: port/linux/game/structure_culling.c */
#include "infection.h" /* port: port/linux/game/infection.c */
#include "network_chat.h" /* port: port/linux/game/network_chat.c */
#include "opensauce_hs.h" /* port: port/linux/game/opensauce_hs.h */
#include "spv3_viewmodels.h" /* port: port/linux/game/spv3_viewmodels.h */
#include "spv3_ragdolls.h" /* port: port/linux/game/spv3_ragdolls.h */
#include "xgpu_spv3_post.h" /* port: port/linux/include/xgpu_spv3_post.h */
#include "profile_sections.h" /* port: the slow frames' render parts (port/linux/game/frame_stall.c) */

#include <math.h>

extern void halo_screen_spv3_postprocess(short x0, short y0, short x1, short y1,
	struct xgpu_spv3_post_params const *params);
extern void halo_screen_spv3_postprocess_reset(void);
extern boolean render_sky_sun(short sky_index, real_vector3d *direction, real_rgb_color *color, real *power);

struct spv3_prev_camera_state
{
	boolean valid;
	real vp[16];
	real_point3d pos;
	real_vector3d fwd;
	short w, h;
};

static struct spv3_prev_camera_state spv3_prev_cameras[4];

struct spv3_visor_sway_state
{
	boolean valid;
	real_vector3d prev_fwd;
	float sway_x, sway_y;
	float bob_phase;
	unsigned long last_msec;
};

static struct spv3_visor_sway_state spv3_visor_sways[4];

static void spv3_build_curr_vp(
	struct render_camera const *cam,
	struct render_frustum const *frustum,
	float out_vp[16])
{
	float w2v[4][4];
	float proj[4][4];
	float zn = cam->z_near > 0.01f ? cam->z_near : 0.01f;
	float zf = cam->z_far > zn + 1.0f ? cam->z_far : zn + 1.0f;
	int r, c, k;

	csmemset(w2v, 0, sizeof(w2v));
	w2v[0][0] = frustum->world_to_view.forward.i;
	w2v[0][1] = frustum->world_to_view.left.i;
	w2v[0][2] = frustum->world_to_view.up.i;
	w2v[0][3] = frustum->world_to_view.position.x;
	w2v[1][0] = frustum->world_to_view.forward.j;
	w2v[1][1] = frustum->world_to_view.left.j;
	w2v[1][2] = frustum->world_to_view.up.j;
	w2v[1][3] = frustum->world_to_view.position.y;
	w2v[2][0] = frustum->world_to_view.forward.k;
	w2v[2][1] = frustum->world_to_view.left.k;
	w2v[2][2] = frustum->world_to_view.up.k;
	w2v[2][3] = frustum->world_to_view.position.z;
	w2v[3][3] = 1.0f;

	csmemset(proj, 0, sizeof(proj));
	proj[0][0] = frustum->projection_matrix[0][0];
	proj[0][2] = frustum->projection_matrix[2][0];
	proj[1][1] = -frustum->projection_matrix[1][1];
	proj[1][2] = -frustum->projection_matrix[2][1];
	proj[2][2] = -zf / (zf - zn);
	proj[2][3] = -(zf * zn) / (zf - zn);
	proj[3][2] = -1.0f;

	for (r = 0; r < 4; r++)
	{
		for (c = 0; c < 4; c++)
		{
			float s = 0.0f;
			for (k = 0; k < 4; k++)
				s += proj[r][k] * w2v[k][c];
			out_vp[c * 4 + r] = s;
		}
	}
}

static boolean spv3_mat4_invert(
	float const m[16],
	float inv_out[16])
{
	float inv[16];
	float det;
	int i;

	inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
	inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
	inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
	inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
	inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
	inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
	inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
	inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
	inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
	inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
	inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
	inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
	inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
	inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
	inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
	inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];

	det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
	if (det > -1e-9f && det < 1e-9f)
		return FALSE;
	det = 1.0f / det;
	for (i = 0; i < 16; i++)
		inv_out[i] = inv[i] * det;
	return TRUE;
}

static void spv3_mat4_mul(
	float const a[16],
	float const b[16],
	float out[16])
{
	int c, r, k;

	for (c = 0; c < 4; c++)
	{
		for (r = 0; r < 4; r++)
		{
			float s = 0.0f;
			for (k = 0; k < 4; k++)
				s += a[k * 4 + r] * b[c * 4 + k];
			out[c * 4 + r] = s;
		}
	}
}

/* ---------- constants */

enum
{
	_render_target_primary = 0,
	_render_target_secondary,
};

enum
{
	_decal_layer_primary = 0,
	_decal_layer_secondary,
	_decal_layer_light,
	_decal_layer_alpha_tested,
	_decal_layer_water,
};

enum
{
	_render_planar_fog_mode_fully_fogged = 2,
};

/* ---------- macros */

#define RASTERIZER_TARGET_RENDER_PRIMARY_WIDTH halo_screen_width()
#define RASTERIZER_TARGET_RENDER_PRIMARY_HEIGHT 480

/* ---------- structures */

/* ---------- prototypes */

static void render_nonplayer_frame(
	const struct render_window *window,
	long window_type);
static void render_window(
	short local_player_index,
	const struct render_camera *camera,
	const struct render_frustum *frustum,
	const struct render_camera *rasterizer_camera,
	const struct render_frustum *rasterizer_frustum,
	short rasterizer_target,
	boolean has_mirror);
static void render_player_frame(
	struct render_window *window,
	const point2d *screenshot_combined_index);

void render_sky(
	void);

/* ---------- globals */

struct render_globals render;

static boolean render_invalid_fog_warning_displayed;

extern short global_screenshot_count;

boolean render_contrails_enabled = TRUE;
boolean render_particles_enabled = TRUE;
boolean render_particle_systems_enabled = TRUE;
boolean render_weather_particle_systems_enabled = TRUE;

/* ---------- public code */

void render_effects(
	boolean enable)
{
	render_weather_particle_systems_enabled = enable;
	render_particle_systems_enabled = enable;
	render_particles_enabled = enable;
	render_contrails_enabled = enable;
}

void render_initialize(
	void)
{
	render_objects_initialize();
	/* port: the structure culling tests display.structure_culling asks for */
	structure_culling_initialize();
}

void render_initialize_for_new_map(
	void)
{
	csmemset(spv3_prev_cameras, 0, sizeof(spv3_prev_cameras));
	csmemset(spv3_visor_sways, 0, sizeof(spv3_visor_sways));
	halo_screen_spv3_postprocess_reset();
	/* port: preserve retail's energy-then-two-sided-glass compositing. */
	models_fix_transparent_part_links();
	render_objects_initialize_for_new_map();
}

void render_dispose_from_old_map(
	void)
{
	render_objects_dispose_from_old_map();
}

void render_dispose(
	void)
{
	render_objects_dispose();
}

static void render_nonplayer_frame(
	const struct render_window *window,
	long window_type)
{
	struct rasterizer_window_begin_parameters parameters;

	profile_render_window_start(FALSE);
	memset(&parameters, 0, sizeof(parameters));

	render.camera = window->render_camera;
	render_camera_build_frustum(&render.camera, NULL, &render.frustum, TRUE);

	parameters.camera = window->rasterizer_camera;
	render_camera_build_frustum(&parameters.camera, NULL, &parameters.frustum, TRUE);

	parameters.rasterizer_target = _render_target_primary;
	parameters.suppress_clear = window_type == 0;
	parameters.window_index = NONE;
	rasterizer_window_begin(&parameters);

	switch (window_type)
	{
	case 0:
		/* letterbox bars and split screen dividers: laid out from the
		viewport, so not centered like the menus on a wide screen */
		interface_draw_fullscreen_overlays();
		rasterizer_debug_draw();
		break;

	case 1:
		halo_screen_ui_offset(TRUE);
		game_engine_nonplayer_post_rasterize();
		/* port: a network game's text chat over its carnage report */
		network_chat_draw_screen();
		halo_screen_ui_offset(FALSE);
		break;

	default:
		match_assert("c:\\halo\\SOURCE\\render\\render.c", 287, !"unreachable");
		break;
	}

	rasterizer_window_end();
	profile_render_window_end();

	return;
}

void render_frame_pregame(
	struct render_window const *window,
	struct bitmap_data *bitmap)
{
	struct rasterizer_frame_begin_parameters parameters;
	struct rasterizer_window_begin_parameters rasterizer_parameters;

	render.frame_index++;

	rasterizer_frame_begin(&parameters);
	halo_render_marker("frame");
	rasterizer_windows_begin();
	profile_render_window_start(FALSE);

	memset(&rasterizer_parameters, 0, sizeof(rasterizer_parameters));

	render.camera = window->render_camera;
	render_camera_build_frustum(&render.camera, NULL, &render.frustum, TRUE);

	rasterizer_parameters.camera = window->rasterizer_camera;
	render_camera_build_frustum(&rasterizer_parameters.camera, NULL, &rasterizer_parameters.frustum, TRUE);

	rasterizer_parameters.rasterizer_target = 0;
	rasterizer_window_begin(&rasterizer_parameters);

	halo_screen_ui_offset(TRUE);
	render_ui_widgets(0, &window->rasterizer_camera.viewport_bounds);
	/* port: a network game's text chat over its lobby's menus */
	network_chat_draw_screen();
	halo_screen_ui_offset(FALSE);
	/* port: hosting from the menus, the host's screen here too, between
	maps (port/linux/game/host_dashboard.c) */
	host_dashboard_draw();
	bink_playback_render();

	{
		real progress;
		if (game_map_loading_in_progress(&progress))
		{
			progress_bar_display(progress);
		}
	}

	rasterizer_window_end();
	profile_render_window_end();
	halo_render_marker("frame end");
	rasterizer_windows_end();
	rasterizer_frame_end();

	return;
}

void render_frame_present(
	const point2d *screenshot_index,
	struct bitmap_data *bitmap)
{
	rasterizer_present(bitmap, screenshot_index);

	return;
}

boolean render_location_visible(
	struct location *location)
{
	match_assert("c:\\halo\\SOURCE\\render\\render.c", 584, location->cluster_index>=0 && location->cluster_index<global_structure_bsp_get()->clusters.count);
	return TEST_FLAG(render.visible_cluster_flags[location->cluster_index>>5], location->cluster_index&31);
}

struct rendered_cluster *rendered_cluster_get(
	short rendered_cluster_index)
{
	match_assert("c:\\halo\\SOURCE\\render\\render.c", 592, rendered_cluster_index>=0 && rendered_cluster_index<render.rendered_cluster_count);
	return &render.rendered_clusters[rendered_cluster_index];
}

static void render_window(
	short local_player_index,
	const struct render_camera *camera,
	const struct render_frustum *frustum,
	const struct render_camera *rasterizer_camera,
	const struct render_frustum *rasterizer_frustum,
	short rasterizer_target,
	boolean has_mirror)
{
	struct rasterizer_window_begin_parameters parameters;
	short rendered_cluster_index;
	/* port: VISR's classes written as this view is drawn (rasterizer_port_visr_class) */
	boolean visr_classes = FALSE;

	profile_render_window_start(TRUE);
	render.scene_index++;
	render.first_person_legs_unit_index = NONE; /* port: a new view, including mirrors and split screen */
	memset(&parameters, 0, sizeof(parameters));

	render.local_player_index = local_player_index;
	render.camera = *camera;
	render.frustum = *frustum;
	object_functions_set_for_render(TRUE);
	parameters.camera = *rasterizer_camera;
	parameters.frustum = *rasterizer_frustum;
	parameters.rasterizer_target = rasterizer_target;
	parameters.has_mirror = has_mirror;
	parameters.window_index = render.window_index;
	parameters.fog = render.fog;

	structure_visibility_compute();
	player_effect_get_screen_flash(local_player_index, &parameters.screen_flash);
	rasterizer_window_begin(&parameters);
	halo_render_marker("window");

	/* port: a replay's skip ahead: its held frame in place of the view, the
	replay's lines drawn over it after (port/linux/game/network_replay_playback.c) */
	if (rasterizer_target == _render_target_primary && network_replay_frozen())
	{
		rasterizer_port_hold_draw();
		/* (the planar fog's offset set for this view, which the structure's
		preprocess forgets, else the next view's asserts: none drawn here) */
		structure_render_port_forget_fog_offset();
	}
	else if (!bink_playback_in_progress())
	{
		build_sprite_prepare_for_window();
		halo_render_marker("sky");
		render_sky();
		first_person_weapon_render_update();
		lights_preprocess_scene();
		/* port: feature-owned depth maps after submission, before lighting.
		The original Classic shadow passes remain unchanged. */
		modern_shadows_prepare(rasterizer_target == _render_target_primary);
		/* port: SPV3's VISR, seen in this view: each model's class into the stencil (opensauce_hs.c), which its outlines
		are coloured by */
		if (rasterizer_target == _render_target_primary)
		{
			struct opensauce_spv3_postprocess_config visr_cfg;

			opensauce_hs_get_postprocess_config(&visr_cfg);
			visr_classes = visr_cfg.visr > 0.001f;
		}
		opensauce_hs_visr_window(local_player_index, visr_classes);
		halo_render_marker("objects");
		render_objects();
		structure_render_preprocess();
		/* port: identify world receivers without modifying model lighting. */
		modern_shadows_environment_receivers(rasterizer_target == _render_target_primary);
		halo_render_marker("lightmaps");
		/* port: the level's class, over the objects it hides (they are drawn first) */
		if (visr_classes)
			rasterizer_port_visr_class(_visr_class_world);
		structure_render_lightmaps();
		rasterizer_port_visr_class(NONE);
		modern_shadows_environment_receivers(FALSE);
		halo_render_marker("lens flare tests");
		rasterizer_lens_flares_submit_occlusion_tests();
		halo_render_marker("object shadows");
		render_object_shadows();
		halo_render_marker("diffuse lights");
		lights_render_diffuse();

		halo_render_marker("decals light");
		rasterizer_decals_begin(_decal_layer_light);
		for (rendered_cluster_index = 0;
			rendered_cluster_index < render.rendered_cluster_count;
			rendered_cluster_index++)
		{
			rasterizer_decals_draw(rendered_cluster_get(rendered_cluster_index)->cluster_index);
		}
		rasterizer_decals_end();

		halo_render_marker("decals alpha tested");
		rasterizer_decals_begin(_decal_layer_alpha_tested);
		for (rendered_cluster_index = 0;
			rendered_cluster_index < render.rendered_cluster_count;
			rendered_cluster_index++)
		{
			rasterizer_decals_draw(rendered_cluster_get(rendered_cluster_index)->cluster_index);
		}
		rasterizer_decals_end();

		halo_render_marker("diffuse texture");
		structure_render_diffuse_texture();

		halo_render_marker("decals primary");
		rasterizer_decals_begin(_decal_layer_primary);
		for (rendered_cluster_index = 0;
			rendered_cluster_index < render.rendered_cluster_count;
			rendered_cluster_index++)
		{
			rasterizer_decals_draw(rendered_cluster_get(rendered_cluster_index)->cluster_index);
		}
		rasterizer_decals_end();

		halo_render_marker("decals secondary");
		rasterizer_decals_begin(_decal_layer_secondary);
		for (rendered_cluster_index = 0;
			rendered_cluster_index < render.rendered_cluster_count;
			rendered_cluster_index++)
		{
			rasterizer_decals_draw(rendered_cluster_get(rendered_cluster_index)->cluster_index);
		}
		rasterizer_decals_end();

		halo_render_marker("specular lights");
		lights_render_specular();
		halo_render_marker("specular lightmaps");
		structure_render_specular_lightmaps();
		halo_render_marker("reflection masks");
		structure_render_reflection_lightmap_masks();
		halo_render_marker("mirrors");
		structure_render_reflection_mirrors();
		halo_render_marker("reflections");
		structure_render_reflections();
		halo_render_marker("transparent structure");
		structure_render_transparent_geometry();
		halo_render_marker("planar fog");
		structure_render_fog();
		halo_render_marker("game engine objects");
		game_engine_post_rasterize_objects();
		halo_render_marker("weather");
		weather_particle_systems_render();
		halo_render_marker("particles");
		render_particles();
		halo_render_marker("particle systems");
		particle_systems_render();
		halo_render_marker("contrails");
		render_contrails_normal();
		halo_render_marker("transparent");
		rasterizer_transparent_geometry_draw(TRUE);

		halo_render_marker("decals water");
		rasterizer_decals_begin(_decal_layer_water);
		for (rendered_cluster_index = 0;
			rendered_cluster_index < render.rendered_cluster_count;
			rendered_cluster_index++)
		{
			rasterizer_decals_draw(rendered_cluster_get(rendered_cluster_index)->cluster_index);
		}
		rasterizer_decals_end();

		halo_render_marker("detail objects");
		structure_render_detail_objects();
		halo_render_marker("transparent late");
		rasterizer_transparent_geometry_draw(FALSE);
		rasterizer_transparent_geometry_stop();
		halo_render_marker("fog screen");
		structure_render_fog_screen();
		halo_render_marker("lens flares");
		rasterizer_lens_flares_draw();
		/* port: the 3D view tone mapped (display.hdr) and antialiased
		(display.anti_aliasing), before the HUD and menus are drawn over it */
		if (rasterizer_target == _render_target_primary)
		{
			/* port: bloom on the world's highlights before drawing the HUD */
			halo_screen_bloom(
				rasterizer_camera->viewport_bounds.x0,
				rasterizer_camera->viewport_bounds.y0,
				rasterizer_camera->viewport_bounds.x1,
				rasterizer_camera->viewport_bounds.y1);
			halo_screen_tone_map(
				rasterizer_camera->viewport_bounds.x0,
				rasterizer_camera->viewport_bounds.y0,
				rasterizer_camera->viewport_bounds.x1,
				rasterizer_camera->viewport_bounds.y1);
			halo_screen_anti_alias(
				rasterizer_camera->viewport_bounds.x0,
				rasterizer_camera->viewport_bounds.y0,
				rasterizer_camera->viewport_bounds.x1,
				rasterizer_camera->viewport_bounds.y1);
			/* port: a replay's skip ahead asked for this frame: its view held
			(port/linux/game/network_replay_playback.c) */
			if (network_replay_hold_wanted())
				network_replay_hold_taken(rasterizer_port_hold_capture());
			/* port: SPV3 full-screen post-process pipeline (Bloom, MXAO, DoF, Motion Blur, VISR, Colorblind, etc.) */
			{
				struct opensauce_spv3_postprocess_config pp_cfg;
				boolean active;

				opensauce_hs_get_postprocess_config(&pp_cfg);
				active = (pp_cfg.visr > 0.001f || pp_cfg.visr_flare > 0.001f ||
					pp_cfg.thermal > 0.001f || pp_cfg.reflex > 0.001f || pp_cfg.sprint > 0.001f ||
					pp_cfg.bloom > 0.001f || pp_cfg.lens_flare > 0.001f || pp_cfg.lens_dirt > 0.001f ||
					pp_cfg.visor > 0.001f || pp_cfg.film_grain > 0.001f || pp_cfg.sharpening > 0.001f ||
					pp_cfg.adaptive_hdr > 0.001f || pp_cfg.deband > 0.001f ||
					pp_cfg.volumetric > 0.001f || pp_cfg.ssr > 0.001f ||
					pp_cfg.aa_icon_alpha > 0.001f || pp_cfg.ctn_alpha > 0.001f ||
					pp_cfg.rain > 0.001f || pp_cfg.vignette > 0.001f ||
					pp_cfg.mxao_level > 0 || pp_cfg.dof_level > 0 || pp_cfg.motion_blur_level > 0 ||
					pp_cfg.colorblind_mode > 0 || (pp_cfg.gamma - 1.0f) > 0.005f || (1.0f - pp_cfg.gamma) > 0.005f);
				/* port: debug.txt says when SPV3's post-processing starts or stops being asked for, and why not (a stock
				map, which is no OpenSauce map, says nothing until an OpenSauce map has said something) */
				{
					static char const *spv3_post_said = NULL;
					char const *reason = opensauce_hs_postprocess_off_reason();

					if (!reason)
						reason = active ? "asked for" : "every effect is off";
					if (reason != spv3_post_said && (spv3_post_said || reason != opensauce_hs_not_opensauce_reason))
					{
						if (active)
							error(_error_silent, "spv3 post-processing: asked for (visor %.2f, VISR %.2f, bloom %.2f, gamma %.2f, deband %.2f)",
								pp_cfg.visor, pp_cfg.visr, pp_cfg.bloom, pp_cfg.gamma, pp_cfg.deband);
						else
							error(_error_silent, "spv3 post-processing: not drawn: %s", reason);
						spv3_post_said = reason;
					}
				}
				if (active)
				{
					struct xgpu_spv3_post_params pp_params;
					short widx = render.window_index >= 0 && render.window_index < 4 ? render.window_index : 0;
					struct spv3_prev_camera_state *prev = &spv3_prev_cameras[widx];
					short vw = (short)(rasterizer_camera->viewport_bounds.x1 - rasterizer_camera->viewport_bounds.x0);
					short vh = (short)(rasterizer_camera->viewport_bounds.y1 - rasterizer_camera->viewport_bounds.y0);
					boolean need_mb_vp, need_sun_vp;
					float curr_vp[16];
					float tan_hy, tan_hx;
					float aspect;

					csmemset(&pp_params, 0, sizeof(pp_params));
					pp_params.window_index = (int)widx;
					pp_params.visr_classes = visr_classes;
					pp_params.visr = pp_cfg.visr;
					pp_params.visr_flare = pp_cfg.visr_flare;
					pp_params.thermal = pp_cfg.thermal;
					pp_params.reflex = pp_cfg.reflex;
					pp_params.sprint = pp_cfg.sprint;
					pp_params.bloom = pp_cfg.bloom;
					pp_params.bloom_exposure = pp_cfg.bloom_exposure;
					pp_params.lens_flare = pp_cfg.lens_flare;
					pp_params.lens_dirt = pp_cfg.lens_dirt;
					pp_params.visor = pp_cfg.visor;
					pp_params.film_grain = pp_cfg.film_grain;
					pp_params.sharpening = pp_cfg.sharpening;
					pp_params.gamma = pp_cfg.gamma;
					pp_params.adaptive_hdr = pp_cfg.adaptive_hdr;
					pp_params.deband = pp_cfg.deband;
					pp_params.volumetric = pp_cfg.volumetric;
					pp_params.ssr = pp_cfg.ssr;
					pp_params.rain = pp_cfg.rain;
					pp_params.vignette = pp_cfg.vignette;
					pp_params.sun_color[0] = 1.0f;
					pp_params.sun_color[1] = 0.9f;
					pp_params.sun_color[2] = 0.9f;
					pp_params.mxao_level = (int)pp_cfg.mxao_level;
					pp_params.dof_level = (int)pp_cfg.dof_level;
					pp_params.motion_blur_level = (int)pp_cfg.motion_blur_level;
					pp_params.colorblind_mode = (int)pp_cfg.colorblind_mode;
					pp_params.gbuffer_enabled = pp_cfg.gbuffer_enabled ? 1 : 0;
					pp_params.z_near = rasterizer_camera->z_near > 0.01f ? rasterizer_camera->z_near : 0.01f;
					pp_params.z_far = rasterizer_camera->z_far > pp_params.z_near + 1.0f ?
						rasterizer_camera->z_far : pp_params.z_near + 1.0f;

					tan_hy = (float)tan((double)rasterizer_camera->vertical_field_of_view * 0.5);
					if (!(tan_hy >= 0.05f && tan_hy <= 4.0f))
						tan_hy = 0.55f;
					aspect = (vh > 0) ? ((float)vw / (float)vh) : (16.0f / 9.0f);
					tan_hx = tan_hy * aspect;
					if (rasterizer_frustum->projection_valid &&
						fabs((double)rasterizer_frustum->projection_matrix[0][0]) > 0.05 &&
						fabs((double)rasterizer_frustum->projection_matrix[1][1]) > 0.05)
					{
						float px = 1.0f / (float)fabs((double)rasterizer_frustum->projection_matrix[0][0]);
						float py = 1.0f / (float)fabs((double)rasterizer_frustum->projection_matrix[1][1]);
						if (px >= 0.05f && px <= 4.0f && py >= 0.05f && py <= 4.0f)
						{
							tan_hx = px;
							tan_hy = py;
						}
					}
					pp_params.tan_half_fov_y = tan_hy;
					pp_params.tan_half_fov_x = tan_hx;

					/* port: Gate native 13-bitmap visor overlay, sway, AA icons, and CTN bootup to living first-person SPV3 gameplay only. */
					{
						boolean allow_visor = FALSE;
						struct unit_datum const *visor_unit = NULL;

						if (!main_menu_is_active() &&
							!cinematic_in_progress() &&
							!spv3_photo_mode_active() &&
							hud_scripted_globals && hud_scripted_globals->show_hud &&
							render.local_player_index >= 0 &&
							render.local_player_index < MAXIMUM_NUMBER_OF_LOCAL_PLAYERS &&
							director_get_perspective(render.local_player_index) == _director_perspective_first_person)
						{
							long p_idx = local_player_get_player_index(render.local_player_index);
							if (p_idx != NONE)
							{
								struct player_datum const *p_dat = player_get(p_idx);
								if (p_dat->unit_index != NONE)
								{
									visor_unit = unit_try_and_get(p_dat->unit_index);
									if (visor_unit)
									{
										allow_visor = TRUE;
										if (visor_unit->object.shield_vitality <= 0.15f ||
											visor_unit->object.body_vitality <= 0.35f)
											pp_params.visor_alert = 1.0f;
									}
								}
							}
						}
						if (!allow_visor)
						{
							pp_params.visor = 0.0f;
							pp_params.aa_icon_alpha = 0.0f;
							pp_params.ctn_alpha = 0.0f;
							spv3_visor_sways[widx].valid = FALSE;
						}
						else
						{
							struct spv3_visor_sway_state *sw = &spv3_visor_sways[widx];
							real_vector3d cf = rasterizer_camera->forward;
							real_vector3d cu = rasterizer_camera->up;
							real_vector3d cr;
							unsigned long now_ms = system_milliseconds();
							float frame_dt = sw->valid ? ((float)(now_ms - sw->last_msec) * 0.001f) : (1.0f / 60.0f);
							float vx = visor_unit->object.translational_velocity.i;
							float vy = visor_unit->object.translational_velocity.j;
							float vz = visor_unit->object.translational_velocity.k;
							float hspeed = (float)sqrt((double)vx * (double)vx + (double)vy * (double)vy);
							float walk_amp = hspeed > 0.005f ? MIN(hspeed, 0.2f) : (pp_cfg.hud_walk * 0.12f);
							float vz_dip = vz * 0.12f;

							if (!(frame_dt > 0.0005f && frame_dt <= 0.1f))
								frame_dt = (frame_dt > 0.1f) ? 0.1f : (1.0f / 60.0f);
							sw->last_msec = now_ms;

							cr.i = cf.j * cu.k - cf.k * cu.j;
							cr.j = cf.k * cu.i - cf.i * cu.k;
							cr.k = cf.i * cu.j - cf.j * cu.i;

							if (sw->valid)
							{
								float fwd_dot = cf.i * sw->prev_fwd.i + cf.j * sw->prev_fwd.j + cf.k * sw->prev_fwd.k;
								if (fwd_dot < 0.7f)
								{
									sw->sway_x = 0.0f;
									sw->sway_y = 0.0f;
								}
								else
								{
									float dfx = cf.i - sw->prev_fwd.i;
									float dfy = cf.j - sw->prev_fwd.j;
									float dfz = cf.k - sw->prev_fwd.k;
									float rate_scale = (1.0f / 60.0f) / frame_dt;
									float tx = -(dfx * cr.i + dfy * cr.j + dfz * cr.k) * 0.22f * rate_scale;
									float ty = (dfx * cu.i + dfy * cu.j + dfz * cu.k) * 0.22f * rate_scale;
									float smooth = 1.0f - (float)exp((double)(-frame_dt * 14.0f));

									tx = PIN(tx, -0.015f, 0.015f);
									ty = PIN(ty, -0.015f, 0.015f);
									sw->sway_x += (tx - sw->sway_x) * smooth;
									sw->sway_y += (ty - sw->sway_y) * smooth;
								}
							}
							else
							{
								sw->sway_x = 0.0f;
								sw->sway_y = 0.0f;
								sw->valid = TRUE;
							}
							sw->prev_fwd = cf;
							sw->bob_phase += 0.15f * (0.25f + walk_amp * 4.0f) * (frame_dt * 60.0f);
							if (sw->bob_phase > 62.831853f)
								sw->bob_phase = (float)fmod((double)sw->bob_phase, 6.283185307179586);
							vz_dip = PIN(vz_dip, -0.01f, 0.01f);
							/* port: lock SPV3 helmet visor overlay flush to the viewport (matches official SPV3.4) */
							pp_params.visor_sway[0] = 0.0f;
							pp_params.visor_sway[1] = 0.0f;
							pp_params.visor_sway[2] = 0.0f;
							pp_params.visor_sway[3] = 0.0f;

							if (pp_params.visor > 0.001f && opensauce_hs_has_visor_bitmaps())
							{
								int slot;
								for (slot = 0; slot < XGPU_SPV3_VISOR_LAYERS; slot++)
								{
									long btag = opensauce_hs_get_visor_bitmap_tag(slot);
									if (btag != NONE)
									{
										struct bitmap_group const *bgrp = bitmap_group_get(btag);
										if (bgrp && bgrp->bitmaps.count > 0)
										{
											struct bitmap_data *bdat = TAG_BLOCK_GET_ELEMENT(
												&bgrp->bitmaps, 0, struct bitmap_data);
											pp_params.visor_textures[slot] =
												_texture_cache_bitmap_get_hardware_format(bdat, TRUE, TRUE);
										}
									}
								}
							}

							if (pp_cfg.aa_icon_alpha > 0.001f &&
								pp_cfg.aa_icon_index >= 1L && pp_cfg.aa_icon_index <= 7L)
							{
								long atag = opensauce_hs_get_aa_icons_bitmap_tag();
								if (atag != NONE)
								{
									struct bitmap_group const *agrp = bitmap_group_get(atag);
									if (agrp && pp_cfg.aa_icon_index < agrp->bitmaps.count)
									{
										struct bitmap_data *adat = TAG_BLOCK_GET_ELEMENT(
											&agrp->bitmaps, (short)pp_cfg.aa_icon_index, struct bitmap_data);
										pp_params.aa_icon_texture =
											_texture_cache_bitmap_get_hardware_format(adat, TRUE, TRUE);
										pp_params.aa_icon_alpha = pp_cfg.aa_icon_alpha;
									}
								}
							}

							if (pp_cfg.ctn_alpha > 0.001f)
							{
								long ctag = opensauce_hs_get_ctn_bitmap_tag();
								if (ctag != NONE)
								{
									struct bitmap_group const *cgrp = bitmap_group_get(ctag);
									if (cgrp && cgrp->bitmaps.count >= 2)
									{
										struct bitmap_data *c0 = TAG_BLOCK_GET_ELEMENT(&cgrp->bitmaps, 0, struct bitmap_data);
										struct bitmap_data *c1 = TAG_BLOCK_GET_ELEMENT(&cgrp->bitmaps, 1, struct bitmap_data);
										pp_params.ctn_textures[0] = _texture_cache_bitmap_get_hardware_format(c0, TRUE, TRUE);
										pp_params.ctn_textures[1] = _texture_cache_bitmap_get_hardware_format(c1, TRUE, TRUE);
										pp_params.ctn_alpha = pp_cfg.ctn_alpha;
										pp_params.ctn_time = pp_cfg.ctn_time;
									}
								}
							}
						}
					}

					if (pp_params.lens_dirt > 0.001f)
					{
						long dtag = opensauce_hs_get_lens_dirt_bitmap_tag();
						if (dtag != NONE)
						{
							struct bitmap_group const *dgrp = bitmap_group_get(dtag);
							if (dgrp && dgrp->bitmaps.count > 0)
							{
								struct bitmap_data *ddat = TAG_BLOCK_GET_ELEMENT(&dgrp->bitmaps, 0, struct bitmap_data);
								pp_params.lens_dirt_texture = _texture_cache_bitmap_get_hardware_format(ddat, TRUE, TRUE);
							}
						}
					}
					if (pp_params.rain > 0.001f || pp_params.film_grain > 0.001f)
					{
						long ntag = opensauce_hs_get_noise_bitmap_tag();
						if (ntag != NONE)
						{
							struct bitmap_group const *ngrp = bitmap_group_get(ntag);
							if (ngrp && ngrp->bitmaps.count > 0)
							{
								struct bitmap_data *ndat = TAG_BLOCK_GET_ELEMENT(&ngrp->bitmaps, 0, struct bitmap_data);
								pp_params.noise_texture = _texture_cache_bitmap_get_hardware_format(ndat, TRUE, TRUE);
							}
						}
					}

					need_mb_vp = (pp_params.motion_blur_level > 0 && pp_params.gbuffer_enabled && rasterizer_frustum->projection_valid);
					need_sun_vp = (pp_params.volumetric > 0.001f && rasterizer_frustum->projection_valid);
					if (need_mb_vp || need_sun_vp)
						spv3_build_curr_vp(rasterizer_camera, rasterizer_frustum, curr_vp);

					if (need_sun_vp && render.visible_sky_index != NONE)
					{
						real_vector3d sun_dir;
						real_rgb_color sun_col;
						real sun_power;
						if (render_sky_sun((short)render.visible_sky_index, &sun_dir, &sun_col, &sun_power))
						{
							float facing = sun_dir.i * rasterizer_camera->forward.i +
								sun_dir.j * rasterizer_camera->forward.j +
								sun_dir.k * rasterizer_camera->forward.k;
							float px = rasterizer_camera->position.x + sun_dir.i * 500.0f;
							float py = rasterizer_camera->position.y + sun_dir.j * 500.0f;
							float pz = rasterizer_camera->position.z + sun_dir.k * 500.0f;
							float cx = curr_vp[0] * px + curr_vp[4] * py + curr_vp[8] * pz + curr_vp[12];
							float cy = curr_vp[1] * px + curr_vp[5] * py + curr_vp[9] * pz + curr_vp[13];
							float cw = curr_vp[3] * px + curr_vp[7] * py + curr_vp[11] * pz + curr_vp[15];

							if (facing > 0.15f && cw > 0.05f)
							{
								pp_params.sun_screen[0] = (cx / cw) * 0.5f + 0.5f;
								pp_params.sun_screen[1] = (cy / cw) * 0.5f + 0.5f;
								pp_params.sun_screen[2] = facing > 1.0f ? 1.0f : facing;
								pp_params.sun_screen[3] = 1.0f;
								if (sun_col.red + sun_col.green + sun_col.blue > 0.05f)
								{
									pp_params.sun_color[0] = sun_col.red;
									pp_params.sun_color[1] = sun_col.green;
									pp_params.sun_color[2] = sun_col.blue;
								}
							}
						}
					}

					if (need_mb_vp)
					{
						float inv_curr[16];

						if (prev->valid && prev->w == vw && prev->h == vh)
						{
							real dx = rasterizer_camera->position.x - prev->pos.x;
							real dy = rasterizer_camera->position.y - prev->pos.y;
							real dz = rasterizer_camera->position.z - prev->pos.z;
							real dist2 = dx * dx + dy * dy + dz * dz;
							real fwd_dot = rasterizer_camera->forward.i * prev->fwd.i +
								rasterizer_camera->forward.j * prev->fwd.j +
								rasterizer_camera->forward.k * prev->fwd.k;
							if (dist2 <= 4.0f && fwd_dot >= 0.5f && spv3_mat4_invert(curr_vp, inv_curr))
							{
								spv3_mat4_mul(prev->vp, inv_curr, pp_params.curr_to_prev_clip);
								pp_params.has_prev_camera = 1;
							}
						}
						csmemcpy(prev->vp, curr_vp, sizeof(curr_vp));
						prev->pos = rasterizer_camera->position;
						prev->fwd = rasterizer_camera->forward;
						prev->w = vw;
						prev->h = vh;
						prev->valid = TRUE;
					}
					else
					{
						prev->valid = FALSE;
					}

					halo_screen_spv3_postprocess(
						rasterizer_camera->viewport_bounds.x0,
						rasterizer_camera->viewport_bounds.y0,
						rasterizer_camera->viewport_bounds.x1,
						rasterizer_camera->viewport_bounds.y1,
						&pp_params);
				}
				else
				{
					short widx = render.window_index >= 0 && render.window_index < 4 ? render.window_index : 0;
					spv3_prev_cameras[widx].valid = FALSE;
					spv3_visor_sways[widx].valid = FALSE;
				}
			}
		}
		halo_render_marker("screen effect");
		interface_draw_screen();
		halo_render_marker("screen flash");
		rasterizer_screen_flash();
		/* port: the view's menus centred in it (a quarter's are 320 wide) */
		halo_screen_ui_offset_view(rasterizer_camera->viewport_bounds.x1 - rasterizer_camera->viewport_bounds.x0);
		halo_render_marker("ui widgets");
		render_ui_widgets(local_player_index, &rasterizer_camera->viewport_bounds);
		/* port: a network game's text chat over its lobby's menus */
		network_chat_draw_screen();
		halo_screen_ui_offset(FALSE);
	}

	halo_render_marker("debug and end");
	/* port: the sun's glow the window drew from the frame before's, made for the next (rasterizer_xbox_lights.c) */
	rasterizer_sun_glow_frame_end();
	rasterizer_water_frame_end();
	bink_playback_render();
	render_camera_debug_frustum(&render.camera, &render.frustum);
	render_debug();
	editor_render();
	rasterizer_debug_draw();
	rasterizer_window_end();
	opensauce_hs_visr_window(NONE, FALSE); /* port: no class after the view */
	profile_render_window_end();
	object_functions_set_for_render(FALSE);

	return;
}

static void render_player_frame(
	struct render_window *window,
	const point2d *screenshot_combined_index)
{
	struct render_camera *camera;
	boolean has_mirror;
	real_rectangle2d frustum_bounds;
	struct render_frustum frustum;
	struct render_frustum rasterizer_frustum;
	struct render_mirror mirror;

	camera = &window->render_camera;
	has_mirror = FALSE;

	structure_visibility_find_camera(camera);
	render.fog.runtime_flags = 0;
	scenario_get_atmospheric_fog(
		window->local_player_index,
		(word)render.visible_sky_index,
		&camera->position,
		&render.fog);
	structure_get_planar_fog((short)render.cluster_index, &render.fog);
	/* port: Floodfection's fog over every map, which hides the sky
	(port/linux/game/infection.c), closer in a cluster with none */
#if OPENCE_ENABLE_FORGE
	/* port: a Forge map's atmosphere, over the map's own fog and under
	Floodfection's (port/forge/src/forge_map_settings.c) */
	{
		extern int forge_map_settings_fog(short local_player_index, int indoors, struct render_fog *fog);

		if (forge_map_settings_fog(window->local_player_index, render.visible_sky_index == NONE, &render.fog))
			render.visible_sky_model = FALSE;
	}
#endif
	if (infection_fog(window->local_player_index, render.visible_sky_index == NONE, &render.fog))
		render.visible_sky_model = FALSE;

	if (render.fog.atmospheric_maximum_distance != 0.0f &&
		render.visible_sky_index == NONE &&
		render.fog.planar_maximum_distance > render.fog.atmospheric_maximum_distance)
	{
		render.fog.planar_maximum_distance = render.fog.atmospheric_maximum_distance;
	}

	if (render.fog.atmospheric_maximum_density == 1.0f &&
		render.fog.atmospheric_maximum_distance != 0.0f)
	{
		window->render_camera.z_far = MIN(
			window->render_camera.z_far,
			render.fog.atmospheric_maximum_distance);
	}

	if (render.fog.planar_mode == _render_planar_fog_mode_fully_fogged &&
		render.fog.planar_maximum_distance != 0.0f)
	{
		window->render_camera.z_far = MIN(
			window->render_camera.z_far,
			render.fog.planar_maximum_distance);
	}

	if (window->render_camera.z_far <= window->render_camera.z_near)
	{
		if (!render_invalid_fog_warning_displayed)
		{
			error(2, "### ERROR something is wrong with the fog in the sky tag or the fog tag");
			render_invalid_fog_warning_displayed = TRUE;
		}

		window->render_camera.z_far = window->render_camera.z_near + 0.01f;
	}

	match_assert(
		"c:\\halo\\SOURCE\\render\\render.c",
		187,
		!memcmp(&window->render_camera.viewport_bounds,
			&window->rasterizer_camera.viewport_bounds,
			sizeof(rectangle2d)));
	match_assert(
		"c:\\halo\\SOURCE\\render\\render.c",
		188,
		!memcmp(&window->render_camera.window_bounds,
			&window->rasterizer_camera.window_bounds,
			sizeof(rectangle2d)));

	render_camera_build_frustum_bounds(camera, &frustum_bounds);

	if (screenshot_combined_index != NULL)
	{
		long tile_count;

		tile_count = global_screenshot_count * global_screenshot_size;
		if (tile_count > 0)
		{
			real tile_width;
			real tile_height;
			real_rectangle2d adjusted_bounds;

			tile_width = (frustum_bounds.x1 - frustum_bounds.x0) / (real)tile_count;
			tile_height = (frustum_bounds.y1 - frustum_bounds.y0) / (real)tile_count;
			adjusted_bounds.x0 =
				(real)screenshot_combined_index->x * tile_width + frustum_bounds.x0;
			adjusted_bounds.y0 =
				(real)(tile_count - screenshot_combined_index->y - 1) * tile_height + frustum_bounds.y0;
			adjusted_bounds.x1 = adjusted_bounds.x0 + tile_width;
			adjusted_bounds.y1 = adjusted_bounds.y0 + tile_height;
			frustum_bounds = adjusted_bounds;
		}
	}

	render_camera_build_frustum(camera, &frustum_bounds, &frustum, TRUE);
	render_camera_build_frustum(
		&window->rasterizer_camera,
		&frustum_bounds,
		&rasterizer_frustum,
		TRUE);

	if (main_get_window_count() == 1)
	{
		if (structure_visibility_find_mirror(camera, &frustum, &mirror))
		{
			short saved_cluster_index;
			struct render_camera mirror_camera;
			struct render_frustum mirror_frustum;

			saved_cluster_index = (short)render.cluster_index;
			match_assert("c:\\halo\\SOURCE\\render\\render.c", 225, window->render_camera.viewport_bounds.x0==0);
			match_assert("c:\\halo\\SOURCE\\render\\render.c", 226, window->render_camera.viewport_bounds.y0==0);
			match_assert("c:\\halo\\SOURCE\\render\\render.c", 227, window->render_camera.viewport_bounds.x1==RASTERIZER_TARGET_RENDER_PRIMARY_WIDTH);
			match_assert("c:\\halo\\SOURCE\\render\\render.c", 228, window->render_camera.viewport_bounds.y1==RASTERIZER_TARGET_RENDER_PRIMARY_HEIGHT);

			render_camera_mirror(camera, &mirror, &mirror_camera);
			render_camera_build_frustum(
				&mirror_camera,
				&frustum_bounds,
				&mirror_frustum,
				TRUE);

			rasterizer_profile_enable(FALSE);
			render.cluster_index = mirror.cluster_index;
			render_window(
				NONE,
				&mirror_camera,
				&mirror_frustum,
				&mirror_camera,
				&mirror_frustum,
				_render_target_secondary,
				FALSE);
			render.cluster_index = saved_cluster_index;
			rasterizer_profile_enable(TRUE);
			has_mirror = TRUE;
		}
	}

	render_window(
		window->local_player_index,
		camera,
		&frustum,
		&window->rasterizer_camera,
		&rasterizer_frustum,
		_render_target_primary,
		has_mirror);

	return;
}

/* port: the slow frames' parts of a frame's drawing (frame_stall.c): its
begin, the players' views, the menus and HUD-only windows, and its end (the
GPU's submission and the present) */
PROFILE_SECTION(render_frame_begin_section, "render.frame_begin")
PROFILE_SECTION(render_player_frame_section, "render.player_frame")
PROFILE_SECTION(render_nonplayer_frame_section, "render.nonplayer_frame")
PROFILE_SECTION(render_frame_end_section, "render.frame_end")

void render_frame(
	struct render_window *windoze,
	short window_count,
	const point2d *screenshot_page_index,
	const point2d *screenshot_index,
	struct bitmap_data *screenshot_bitmap,
	real time_delta_since_tick_sec)
{
	struct rasterizer_frame_begin_parameters parameters;
	short window_index;
	struct render_window *window;
	point2d screenshot_combined_index;

	render.frame_index++;
	render.time_delta_since_tick_sec = time_delta_since_tick_sec;
	memset(&parameters, 0, sizeof(parameters));
	/* continuous between ticks (render_interpolation.c) */
	parameters.game_time_sec = render_interpolation_game_time_sec(game_time_get());
	spv3_ragdoll_step(parameters.game_time_sec);
	spv3_ragdoll_set_rendering(TRUE);
	profile_scope(render_frame_begin_section, rasterizer_frame_begin(&parameters);)
	halo_render_marker("frame");
	rasterizer_windows_begin();

	for (window_index = 0; window_index < window_count; window_index++)
	{
		long window_type;

		window = &windoze[window_index];
		render.window_index = window_index;
		if (window->console_window)
		{
			window_type = 0;
		}
		else if (window->local_player_index != NONE)
		{
			if (screenshot_index != NULL && screenshot_page_index != NULL)
			{
				screenshot_combined_index.x =
					screenshot_page_index->x * global_screenshot_size + screenshot_index->x;
				screenshot_combined_index.y =
					screenshot_page_index->y * global_screenshot_size + screenshot_index->y;
			}

			profile_scope_enter(render_player_frame_section)
			render_player_frame(
				window,
				screenshot_index != NULL ? &screenshot_combined_index : NULL);
			profile_scope_exit(render_player_frame_section)
			continue;
		}
		else
		{
			window_type = 1;
		}

		profile_scope(render_nonplayer_frame_section, render_nonplayer_frame(window, window_type);)
	}

	halo_screen_ui_offset(TRUE);
	progress_bar_eachframe();
	halo_screen_ui_offset(FALSE);
	/* port: the pause screen and the settings it opens are the full frame;
	a pane would show half of them */
	render_ui_widgets_over_split_screen();
	halo_render_marker("frame end");
	rasterizer_windows_end();
	spv3_ragdoll_set_rendering(FALSE);
	profile_scope(render_frame_end_section, rasterizer_frame_end();)

	return;
}

/* ---------- private code */
