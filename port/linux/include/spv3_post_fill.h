#ifndef __SPV3_POST_FILL_H
#define __SPV3_POST_FILL_H

/*
SPV3_POST_FILL.H

A command's struct spv3_post (spv3_post_fields.h) from what the game asks for, shared by the guest halves of the Vulkan
renderer (port/android/guest/d3d8_vk.c) and the deko3d renderer (port/switch/guest/spv3_post_dk.c). As xgpu_post.c's
xgpu_post_spv3 reads it for the OpenGL renderers.
*/

#include <math.h>
#include <string.h>

#include "spv3_post_fields.h"
#include "spv3_visor_layers.h"

/* the time of each window's last frame, for adaptive HDR, and a number that changes when they are all forgotten */
static float spv3_post_times[SPV3_WINDOWS];
static uint32_t spv3_post_resets;

static void spv3_post_forget(void)
{
	memset(spv3_post_times, 0, sizeof(spv3_post_times));
	spv3_post_resets++;
}

/* post for a view of the pixels left, top to right, bottom of its target at time (seconds); has_depth: its depth buffer is one
the host can read (post's SPV3_FLAG_DEPTH says whether it is to be). image_get gives a bitmap's 2D image by its texture header,
or 0. 0 if there is nothing to draw */
static int spv3_post_fill(struct spv3_post *post, const struct xgpu_spv3_post_params *params, long left, long top, long right,
	long bottom, float time, int reversed_depth, int has_depth, uint32_t (*image_get)(const void *header))
{
	struct spv3_overlay *overlay;
	struct xgpu_spv3_post_params local;
	int has_visor = 0, deep, layer, window;
	uint32_t image, second;
	float aspect, elapsed;

	if (right <= left || bottom <= top)
		return 0;
	memset(post, 0, sizeof(*post));
	post->rectangle[0] = (int32_t)left;
	post->rectangle[1] = (int32_t)top;
	post->rectangle[2] = (int32_t)(right - left);
	post->rectangle[3] = (int32_t)(bottom - top);
	aspect = (float)(right - left) / (float)(bottom - top);
	local = *params;
	local.time_sec = time;

	/* the overlays */
	overlay = post->overlays;
	if (local.visor > 0.001f)
	{
		for (layer = 0; layer < XGPU_SPV3_VISOR_LAYERS; layer++)
		{
			int blend;

			if (!(image = image_get(local.visor_textures[layer])))
				continue;
			has_visor = 1;
			blend = spv3_visor_layer(layer, &local, overlay->rect, overlay->tint, overlay->fx);
			if (blend == SPV3_VISOR_HIDDEN)
				continue;
			overlay->kind = blend == SPV3_VISOR_ADDED ? SPV3_OVERLAY_ADDED : SPV3_OVERLAY_BLENDED;
			overlay->images[0] = image;
			overlay++;
		}
	}
	if (local.aa_icon_alpha > 0.001f && (image = image_get(local.aa_icon_texture)) != 0)
	{
		spv3_visor_icon(&local, aspect, overlay->rect, overlay->tint, overlay->fx);
		overlay->kind = SPV3_OVERLAY_ICON;
		overlay->images[0] = image;
		overlay++;
	}
	if (local.ctn_alpha > 0.001f && (image = image_get(local.ctn_textures[0])) != 0 &&
		(second = image_get(local.ctn_textures[1])) != 0)
	{
		overlay->kind = SPV3_OVERLAY_BOOT;
		overlay->images[0] = image;
		overlay->images[1] = second;
		overlay->rect[0] = 0.75f * aspect;
		overlay->tint[0] = local.ctn_time;
		overlay->tint[1] = local.ctn_alpha;
		overlay++;
	}
	post->overlay_count = (uint32_t)(overlay - post->overlays);

	/* the composite, where it changes anything: with the visor alone, the view is left as it is */
	deep = local.gbuffer_enabled && (local.visr > 0.001f || local.visr_flare > 0.001f || local.dof_level > 0 ||
		local.motion_blur_level > 0 || local.mxao_level > 0 || local.ssr > 0.001f || local.volumetric > 0.001f);
	post->composite = local.visr > 0.001f || local.visr_flare > 0.001f || local.thermal > 0.001f || local.reflex > 0.001f ||
		local.sprint > 0.001f || local.film_grain > 0.001f || local.sharpening > 0.001f || local.deband > 0.001f ||
		local.rain > 0.001f || local.vignette > 0.001f || local.bloom > 0.001f || local.lens_flare > 0.001f ||
		local.lens_dirt > 0.001f || local.volumetric > 0.001f || local.adaptive_hdr > 0.001f ||
		local.colorblind_mode > 0 || fabsf(local.gamma - 1.0f) > 0.005f ||
		(local.visor > 0.001f && !has_visor) || deep;
	if (!post->composite && !post->overlay_count)
		return 0;
	if (post->composite)
	{
		if (local.rain > 0.001f || local.film_grain > 0.001f)
			post->noise = image_get(local.noise_texture);
		if (local.lens_dirt > 0.001f)
			post->dirt = image_get(local.lens_dirt_texture);
		post->flags = (uint32_t)((local.mxao_level & SPV3_FLAGS_OCCLUSION) | ((local.dof_level & 3) << 2) |
			((local.motion_blur_level & 3) << 4) | ((local.colorblind_mode & 3) << 6) |
			(local.adaptive_hdr > 0.001f ? 1024 | SPV3_FLAG_BRIGHTNESS : 0) |
			(local.deband > 0.001f ? 2048 : 0) | (has_visor ? 4096 : 0) |
			(local.volumetric > 0.001f ? SPV3_FLAG_SHAFTS : 0) | (local.ssr > 0.001f ? SPV3_FLAG_REFLECTIONS : 0) |
			(post->dirt ? SPV3_FLAG_DIRT : 0) | (post->noise ? SPV3_FLAG_NOISE : 0));
		if (deep && has_depth)
			post->flags |= SPV3_FLAG_DEPTH | (local.has_prev_camera ? SPV3_FLAG_PREVIOUS_CAMERA : 0);
		if (local.visr_classes && local.visr > 0.001f && has_depth)
			post->flags |= SPV3_FLAG_CLASSES;
		window = local.window_index >= 0 && local.window_index < 4 ? local.window_index : 0;
		elapsed = spv3_post_times[window] > 0.0f ? local.time_sec - spv3_post_times[window] : 0.0f;
		spv3_post_times[window] = local.time_sec;
		post->window = (uint32_t)window;
		post->resets = spv3_post_resets;
		memcpy(post->sun, local.sun_screen, sizeof(post->sun));
		memcpy(post->sun_color, local.sun_color, sizeof(local.sun_color));
		post->sun_color[3] = local.sun_color[0] > 0.01f || local.sun_color[1] > 0.01f || local.sun_color[2] > 0.01f ? 1.0f : 0.0f;
		post->params[0] = local.visr;
		post->params[1] = local.visr_flare;
		post->params[2] = local.thermal;
		post->params[3] = local.reflex;
		post->extra[0] = local.sprint;
		post->extra[1] = local.time_sec;
		post->extra[2] = (float)(right - left);
		post->extra[3] = (float)(bottom - top);
		post->extra_b[0] = local.rain;
		post->extra_b[1] = local.vignette;
		post->extra_b[2] = elapsed > 0.0f && elapsed <= 1.0f ? elapsed : 1.0f / 60.0f;
		post->post_a[0] = local.bloom;
		post->post_a[1] = local.lens_flare;
		post->post_a[2] = local.lens_dirt;
		post->post_a[3] = local.visor;
		post->post_b[0] = local.z_near;
		post->post_b[1] = local.z_far;
		post->post_b[2] = reversed_depth ? 1.0f : 0.0f;
		post->post_c[0] = local.film_grain;
		post->post_c[1] = local.sharpening;
		post->post_c[2] = local.gamma;
		post->post_c[3] = local.bloom_exposure;
		post->post_d[0] = local.tan_half_fov_x > 0.05f ? local.tan_half_fov_x : 0.9f;
		post->post_d[1] = local.tan_half_fov_y > 0.05f ? local.tan_half_fov_y : 0.55f;
		post->post_d[2] = local.volumetric;
		post->post_d[3] = local.ssr;
		memcpy(post->prev_clip, local.curr_to_prev_clip, sizeof(post->prev_clip));
	}
	return 1;
}

#endif
