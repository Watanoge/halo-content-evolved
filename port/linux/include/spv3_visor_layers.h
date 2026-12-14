#ifndef __SPV3_VISOR_LAYERS_H
#define __SPV3_VISOR_LAYERS_H

/*
SPV3_VISOR_LAYERS.H

Where each layer of SPV3's visor is drawn and how, shared by the OpenGL renderers (port/linux/src/xgpu_post.c) and Vulkan's
guest (port/android/guest/d3d8_vk.c): what spv3_post_glsl.h's spv3_visor_body takes as spv3_visor_rect, _tint and _fx.
*/

#include <math.h>

#include "xgpu_spv3_post.h"

/* how a layer is blended onto the view */
enum
{
	SPV3_VISOR_HIDDEN = 0, /* it is not drawn now */
	SPV3_VISOR_BLENDED, /* over it, by its alpha */
	SPV3_VISOR_ADDED, /* added to it, times its alpha */
};

static int spv3_visor_layer(int layer, struct xgpu_spv3_post_params const *params, float rect[4], float tint[4], float fx[4])
{
	/* x0, y0, x1, y1 of the window's view, and the alpha */
	static const float layout[XGPU_SPV3_VISOR_LAYERS][5] =
	{
		{ 0.00f, 0.00f, 1.00f, 1.00f, 0.72f }, /* 0: centralhelmetbit */
		{ 0.00f, 0.50f, 0.36f, 1.00f, 0.85f }, /* 1: buttomlefthelmetbit */
		{ 0.64f, 0.50f, 1.00f, 1.00f, 0.85f }, /* 2: buttomrighthelmetbit */
		{ 0.00f, 0.75f, 1.00f, 1.00f, 0.80f }, /* 3: buttomhelmetbit (1,4) */
		{ 0.00f, 0.00f, 1.00f, 0.24f, 0.75f }, /* 4: topvisorlines (1,4) */
		{ 0.00f, 0.50f, 0.38f, 1.00f, 0.70f }, /* 5: buttomleftvisorlines (2,2) */
		{ 0.62f, 0.50f, 1.00f, 1.00f, 0.70f }, /* 6: buttomrightvisorlines (2,2) */
		{ 0.25f, 0.72f, 0.75f, 1.00f, 0.70f }, /* 7: buttomvisorlines (3,4) */
		{ 0.00f, 0.00f, 1.00f, 0.22f, 0.62f }, /* 8: topvisorholo (1,4) */
		{ 0.00f, 0.50f, 0.38f, 1.00f, 0.58f }, /* 9: buttomleftvisorholo (2,2) */
		{ 0.62f, 0.50f, 1.00f, 1.00f, 0.58f }, /* 10: buttomrightvisorholo (2,2) */
		{ 0.05f, 0.86f, 0.95f, 1.00f, 0.68f }, /* 11: buttomvisorholo (1,8) */
		{ 0.00f, 0.00f, 1.00f, 0.20f, 0.95f }, /* 12: alert */
	};
	const float *place = layout[layer];
	int helmet = layer <= 3, lines = layer >= 4 && layer <= 7, holo = layer >= 8 && layer <= 11;
	int alert = layer == XGPU_SPV3_VISOR_LAYERS - 1;
	float sway = helmet ? 1.0f : holo ? 1.35f : 0.65f;
	float bob = helmet ? 1.0f : holo ? 0.80f : 0.50f;

	if (alert)
	{
		float pulse;

		if (params->visor_alert <= 0.01f)
			return SPV3_VISOR_HIDDEN;
		pulse = params->visor_alert * (0.4f + 0.6f * (0.5f + 0.5f * (float)sin((double)params->time_sec * 7.5)));
		tint[0] = 0.90f * pulse;
		tint[1] = 0.22f * pulse;
		tint[2] = 0.16f * pulse;
	}
	else
	{
		tint[0] = tint[1] = tint[2] = 1.0f;
	}
	tint[3] = place[4] * params->visor;
	/* (past the view's edges by what the sway may move it) */
	rect[0] = place[0] <= 0.001f ? place[0] - 0.018f : place[0];
	rect[1] = place[1] <= 0.001f ? place[1] - 0.018f : place[1];
	rect[2] = place[2] >= 0.999f ? place[2] + 0.018f : place[2];
	rect[3] = place[3] >= 0.999f ? place[3] + 0.018f : place[3];
	fx[0] = params->visor_sway[0] * sway + params->visor_sway[2] * bob;
	fx[1] = params->visor_sway[1] * sway + params->visor_sway[3] * bob;
	fx[2] = holo ? 0.004f : lines ? 0.0025f : 0.0f;
	fx[3] = lines ? params->time_sec : 0.0f;
	return alert ? SPV3_VISOR_ADDED : SPV3_VISOR_BLENDED;
}

/* the armor ability's icon, at the top of the view (added to it as it is) */
static void spv3_visor_icon(struct xgpu_spv3_post_params const *params, float aspect, float rect[4], float tint[4], float fx[4])
{
	float width = 1.0f / (8.0f * aspect);

	rect[0] = 0.5f - width * 0.5f;
	rect[1] = 0.0f;
	rect[2] = 0.5f + width * 0.5f;
	rect[3] = 1.0f / 6.0f;
	tint[0] = tint[1] = tint[2] = 1.0f;
	tint[3] = params->aa_icon_alpha;
	fx[0] = fx[1] = fx[2] = 0.0f;
	fx[3] = -1.0f;
}

#endif
