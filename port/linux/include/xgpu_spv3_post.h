#ifndef __XGPU_SPV3_POST_H
#define __XGPU_SPV3_POST_H
#pragma once

#define XGPU_SPV3_VISOR_LAYERS 13

/* OpenSauce/SPV3 post-process configuration shared between render.c and xgpu */
struct xgpu_spv3_post_params
{
	float visr;
	float visr_flare;
	float thermal;
	float reflex;
	float sprint;
	float bloom;
	float bloom_exposure;
	float lens_flare;
	float lens_dirt;
	float visor;
	float film_grain;
	float sharpening;
	float gamma;
	float adaptive_hdr;
	float deband;
	float volumetric;
	float ssr;
	int mxao_level;
	int dof_level;
	int motion_blur_level;
	int colorblind_mode;
	int gbuffer_enabled;
	int reversed_depth;
	float z_near;
	float z_far;
	float tan_half_fov_x;
	float tan_half_fov_y;
	float sun_screen[4]; /* sun_u, sun_v, sun_facing, has_sun */
	float sun_color[3];
	float visor_alert;
	float time_sec;
	float curr_to_prev_clip[16];
	int has_prev_camera;
	void const *visor_textures[XGPU_SPV3_VISOR_LAYERS];
	float visor_sway[4]; /* sway_x, sway_y, bob_x, bob_y in normalized viewport UV units */
	float aa_icon_alpha;
	float ctn_alpha;
	float ctn_time;
	float rain;
	float vignette;
	void const *aa_icon_texture;
	void const *ctn_textures[2];
	void const *lens_dirt_texture;
	void const *noise_texture;
	int window_index;
	/* VISR's classes were written into the stencil as the view was drawn (rasterizer_port_visr_class) */
	int visr_classes;
};

#endif /* __XGPU_SPV3_POST_H */
