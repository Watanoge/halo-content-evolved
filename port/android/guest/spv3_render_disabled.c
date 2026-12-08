/*
SPV3_RENDER_DISABLED.C

The OpenSauce and SPV3 renderer hooks (launchpad's: the direct-upload texture
cache of xbox_textures.c and the full-screen post-processing of d3d8_gl.c),
which only the OpenGL renderers have so far, answered for the renderers that
have none yet: Vulkan (Android's and macOS's Vulkan image, xbox_textures_vk.c
and d3d8_vk.c) and deko3d (the Switch). Their maps' bitmaps go through the
texture cache as any Custom Edition map's do, and the screen is drawn without
SPV3's post-processing.
*/

#include <stddef.h>

#include "xgpu_spv3_post.h"

/* (xgpu.h's, without the renderer's headers) */
typedef unsigned long DWORD;

/* (none here: the texture cache loads an OpenSauce map's bitmaps as it does
any Custom Edition map's. Without this, the texture cache would read each
bitmap from the map's file, uploading it to nothing, every time it was drawn) */
int xgpu_spv3_texture_supported(void)
{
	return 0;
}

void *xgpu_spv3_texture_find(void const *bitmap)
{
	(void)bitmap;
	return NULL;
}

void *xgpu_spv3_texture_upload_pc(void const *bitmap, DWORD format_word, DWORD size_word,
	unsigned char channel_order, void const *raw_pixels, unsigned long raw_bytes,
	unsigned char const *cpu_sample_pixels, unsigned long cpu_sample_bytes,
	short cpu_w, short cpu_h, int cpu_is_rgba16)
{
	(void)bitmap; (void)format_word; (void)size_word; (void)channel_order; (void)raw_pixels; (void)raw_bytes;
	(void)cpu_sample_pixels; (void)cpu_sample_bytes; (void)cpu_w; (void)cpu_h; (void)cpu_is_rgba16;
	return NULL;
}

void xgpu_spv3_texture_idle(void)
{
}

void xgpu_spv3_texture_delete(void const *bitmap)
{
	(void)bitmap;
}

void xgpu_spv3_texture_reset(void)
{
}

int xgpu_spv3_texture_cpu_sample_info(void const *bitmap, void const **out_pixels,
	unsigned long *out_bytes, short *out_w, short *out_h, int *out_rgba16)
{
	(void)bitmap; (void)out_pixels; (void)out_bytes; (void)out_w; (void)out_h; (void)out_rgba16;
	return 0;
}

void halo_screen_spv3_postprocess(short x0, short y0, short x1, short y1,
	struct xgpu_spv3_post_params const *params)
{
	(void)x0; (void)y0; (void)x1; (void)y1; (void)params;
}
