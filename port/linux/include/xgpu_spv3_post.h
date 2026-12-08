#ifndef __XGPU_SPV3_POST_H
#define __XGPU_SPV3_POST_H
#pragma once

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
	int mxao_level;
	int dof_level;
	int motion_blur_level;
	int colorblind_mode;
	int gbuffer_enabled;
	int reversed_depth;
	float z_near;
	float z_far;
	float time_sec;
	float curr_to_prev_clip[16];
	int has_prev_camera;
};

#endif /* __XGPU_SPV3_POST_H */
