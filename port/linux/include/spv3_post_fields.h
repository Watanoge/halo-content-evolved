#ifndef __SPV3_POST_FIELDS_H
#define __SPV3_POST_FIELDS_H

/*
SPV3_POST_FIELDS.H

What SPV3's post-processing of a view is asked for with, where the renderer is in two halves: Vulkan (port/android/guest/
vk_commands.h, port/android/host/host_vk_spv3.c) and deko3d (port/switch/guest/dk_commands.h, port/switch/host/
host_dk_spv3.inl). The guest fills it from the game's xgpu_spv3_post_params (spv3_post_fill.h). Every field is 32 bits, as the
halves are built for different ABIs.

The composite comes first, if it is asked for (what it reads made before it: the bloom where post_a asks for bloom, lens
flare or lens dirt, its x, y and z, and what the flags ask for), then the overlays in their order (the visor's layers, the
armor ability's icon, the boot-up), each blended onto the view. The shaders are the OpenGL renderers' (spv3_post_glsl.h).
*/

#include <stdint.h>

#define SPV3_OVERLAYS 16

/* the windows of a split screen */
#define SPV3_WINDOWS 4

/* the composite's flags (its spv3_post_b.w) that say it has the depth buffer, a texture of the guest's or one the host makes
(ambient occlusion, its level; light shafts; reflections; the view's brightness, for adaptive HDR), which the host takes away
if it has not */
#define SPV3_FLAGS_OCCLUSION 3
#define SPV3_FLAG_DEPTH 256
#define SPV3_FLAG_PREVIOUS_CAMERA 512
#define SPV3_FLAG_SHAFTS 8192
#define SPV3_FLAG_REFLECTIONS 16384
#define SPV3_FLAG_BRIGHTNESS 32768
#define SPV3_FLAG_DIRT 65536
#define SPV3_FLAG_NOISE 131072
/* VISR's classes are in the stencil of the depth buffer (rasterizer_port_visr_class) */
#define SPV3_FLAG_CLASSES 262144

enum
{
	SPV3_OVERLAY_BLENDED = 0, /* a visor layer, by its alpha */
	SPV3_OVERLAY_ADDED, /* a visor layer, added, times its alpha */
	SPV3_OVERLAY_ICON, /* added as it is */
	SPV3_OVERLAY_BOOT, /* the boot-up's crossfade from the first image to the second, added as it is */
	NUMBER_OF_SPV3_OVERLAYS
};

struct spv3_overlay
{
	uint32_t kind;
	/* the guest's images, 2D (the second the boot-up's alone) */
	uint32_t images[2];
	float rect[4], tint[4], fx[4];
};

struct spv3_post
{
	/* the view in its target's pixels: x, y, width, height */
	int32_t rectangle[4];
	uint32_t composite;
	uint32_t flags;
	/* the noise texture's image, and the lens dirt's, or 0 */
	uint32_t noise, dirt;
	/* the split screen's window, whose brightness is followed, and a number that changes when all of them are to be forgotten */
	uint32_t window, resets;
	/* where the sun is in the view, how far it is faced and whether there is one; its colour, and whether it has one */
	float sun[4], sun_color[4];
	/* the shader's uniforms of these names (the flags in post_b[3], and whether a brightness was kept in extra_b[3], are the
	host's to put) */
	float params[4], extra[4], extra_b[4], post_a[4], post_b[4], post_c[4], post_d[4], prev_clip[16];
	uint32_t overlay_count;
	struct spv3_overlay overlays[SPV3_OVERLAYS];
};

/* the composite's uniforms, as std140 lays them out */
struct spv3_composite_uniforms
{
	float metrics[4], bounds[4];
	float params[4], extra[4], extra_b[4], post_a[4], post_b[4], post_c[4], post_d[4];
	float prev_clip[16];
};

/* another pass's, an overlay's and those before the composite: after the first two, the uniforms its shader names, in order */
struct spv3_pass_constants
{
	float metrics[4], bounds[4];
	float a[4], b[4], c[4];
};

/* the composite's textures, by binding (xgpu_post.c's units) */
enum
{
	SPV3_TEXTURE_COLOR = 0,
	SPV3_TEXTURE_BLOOM,
	SPV3_TEXTURE_OCCLUSION,
	SPV3_TEXTURE_DEPTH,
	SPV3_TEXTURE_SHAFTS,
	SPV3_TEXTURE_REFLECTIONS,
	SPV3_TEXTURE_BRIGHTNESS,
	SPV3_TEXTURE_DIRT,
	SPV3_TEXTURE_NOISE,
	SPV3_COMPOSITE_TEXTURES
};

#endif
