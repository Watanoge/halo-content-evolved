/*
HOST_DK_SPV3.INL

SPV3's post-processing for the deko3d renderer (port/switch/guest/spv3_post_dk.c, dk_commands.h's DK_COMMAND_SPV3_POST),
included by host_dk.c, whose state it shares: over the rectangle of a window's 3D view in the screen's color target, before
the HUD and the menus are drawn over it, as port/android/host/host_vk_spv3.c draws it for the Vulkan renderer, with the same
shaders (port/linux/include/spv3_post_glsl.h), which the guest has had compiled.

The composite (VISR, thermal, reflex and sprint, the color modes, sharpening, grain, and, from the view's depth, VISR's
outlines, depth of field and motion blur) reads the view from a copy of it, made by the 2D engine. What needs passes of its
own is drawn before it, from the same copy, at half its size: the copy's bright parts, blurred, for bloom, lens flare and lens
dirt; light shafts; ambient occlusion; reflections. Adaptive HDR's is one texel, the view's brightness, kept from frame to
frame. The texture of one that is not drawn is the view's copy, which the shader then does not read. The overlays (the visor's
layers, the armor ability's icon, the boot-up) are blended onto the view, each where it is.

The copy and the half-size images hold nothing from one view to the next, so those of every size of the screen (docked,
handheld, display.dynamic_resolution's step down) share one block of memory, as big as the biggest needs: a change of size
makes nothing again, and waits for nothing. Each size has its images and their descriptor slots in it; the GPU runs the
views in order, so one size's passes are done before another's are drawn over them (the barriers here).

Only color is written: the game keeps values of its own in destination alpha. The queue's state is put back as after a shadow
cube (shadow_game_state_restore).
*/

/* the images the passes draw into, by the size of the screen's target; the first is the view's copy, the rest half its size */
enum
{
	SPV3_IMAGE_VIEW = 0,
	SPV3_IMAGE_BLOOM,
	SPV3_IMAGE_BLOOM_ACROSS, /* between its blur's passes */
	SPV3_IMAGE_OCCLUSION_RAW,
	SPV3_IMAGE_OCCLUSION,
	SPV3_IMAGE_SHAFTS,
	SPV3_IMAGE_REFLECTIONS,
	NUMBER_OF_SPV3_IMAGES
};

/* the sizes of the screen kept (1080, 900, 720 and 480 lines, and display.resolution_limit's own) */
#define SPV3_SIZES 6
/* blocks let go for a bigger one, waiting for the GPU */
#define SPV3_GRAVEYARD 4

/* the uniforms: the passes' and overlays', then the composite's, written by the command stream in order with the draws */
#define SPV3_UNIFORM_PASS 0
#define SPV3_UNIFORM_COMPOSITE DK_UNIFORM_BUF_ALIGNMENT
#define SPV3_UNIFORM_BYTES (DK_UNIFORM_BUF_ALIGNMENT * 2)

struct spv3_image
{
	DkImage image;
	uint32_t slot;
	uint32_t width, height;
};

static struct
{
	/* the brightness' texels, a pair for each window (the last frame's is read as this one's is drawn), and the uniforms */
	int parts_made, parts_failed;
	DkMemBlock uniform_memory, brightness_memory;
	struct spv3_image brightness[SPV3_WINDOWS * 2];
	int brightness_latest[SPV3_WINDOWS], brightness_kept[SPV3_WINDOWS];
	uint32_t resets;
	uint32_t linear, nearest, repeat;
	/* the sizes' shared memory, and each size's images in it */
	DkMemBlock memory;
	void *storage;
	uint32_t memory_size;
	struct spv3_size
	{
		uint32_t width, height;
		int made;
		struct spv3_image images[NUMBER_OF_SPV3_IMAGES];
	} sizes[SPV3_SIZES];
	struct
	{
		DkMemBlock memory;
		void *storage;
		uint32_t slots[SPV3_SIZES * NUMBER_OF_SPV3_IMAGES];
		uint32_t slot_count;
		uint32_t serial;
	} graveyard[SPV3_GRAVEYARD];
	uint32_t graveyard_count;
	/* a size there was no memory for: not tried again */
	uint32_t failed_size;
	int said_ready, said_problem;
} spv3;

static void spv3_problem(const char *what)
{
	if (spv3.said_problem < 4)
	{
		spv3.said_problem++;
		host_logf(HOST_LOG_ERROR, "deko3d: SPV3's post-processing: %s", what);
	}
}

/* ---------- the images */

/* a slot of the descriptors' for an image: 0 if there is none */
static int spv3_slot_make(struct spv3_image *image)
{
	DkImageDescriptor *descriptors = (DkImageDescriptor *)dkMemBlockGetCpuAddr(tex.image_descriptors);
	DkImageView view;

	if (!slot_take(&image->slot))
		return 0;
	slot_claim(image->slot, SLOT_OWNER_DUMMY);
	dkImageViewDefaults(&view, &image->image);
	dkImageDescriptorInitialize(&descriptors[image->slot], &view, false, false);
	return 1;
}

static void spv3_slot_free(uint32_t slot)
{
	slot_unclaim(slot);
	if (tex.slots_free_count < IMAGE_SLOTS)
		tex.slots_free[tex.slots_free_count++] = slot;
}

/* blocks let go whose submissions the GPU has finished */
static void spv3_graveyard_collect(void)
{
	uint32_t retired = host_dk_retired();
	uint32_t index, slot, kept = 0;

	for (index = 0; index < spv3.graveyard_count; index++)
	{
		if (spv3.graveyard[index].serial > retired)
		{
			if (kept != index)
				spv3.graveyard[kept] = spv3.graveyard[index];
			kept++;
			continue;
		}
		for (slot = 0; slot < spv3.graveyard[index].slot_count; slot++)
			spv3_slot_free(spv3.graveyard[index].slots[slot]);
		dkMemBlockDestroy(spv3.graveyard[index].memory);
		free(spv3.graveyard[index].storage);
	}
	spv3.graveyard_count = kept;
}

/* the sizes' memory and slots let go; 0 if there is no room to note them (tried again at the next view) */
static int spv3_sizes_retire(void)
{
	uint32_t size, image, count = 0;

	if (!spv3.memory)
		return 1;
	if (spv3.graveyard_count == SPV3_GRAVEYARD)
		return 0;
	for (size = 0; size < SPV3_SIZES; size++)
	{
		for (image = 0; spv3.sizes[size].made && image < NUMBER_OF_SPV3_IMAGES; image++)
			spv3.graveyard[spv3.graveyard_count].slots[count++] = spv3.sizes[size].images[image].slot;
	}
	spv3.graveyard[spv3.graveyard_count].slot_count = count;
	spv3.graveyard[spv3.graveyard_count].memory = spv3.memory;
	spv3.graveyard[spv3.graveyard_count].storage = spv3.storage;
	spv3.graveyard[spv3.graveyard_count].serial = dk.serial;
	spv3.graveyard_count++;
	memset(spv3.sizes, 0, sizeof(spv3.sizes));
	spv3.memory = NULL;
	spv3.storage = NULL;
	spv3.memory_size = 0;
	return 1;
}

/* the layouts of a size's images, where each goes in the shared memory, and the bytes they take in all */
static uint32_t spv3_size_layouts(uint32_t width, uint32_t height, DkImageLayout layouts[NUMBER_OF_SPV3_IMAGES],
	uint32_t offsets[NUMBER_OF_SPV3_IMAGES])
{
	uint32_t image, at = 0;

	for (image = 0; image < NUMBER_OF_SPV3_IMAGES; image++)
	{
		int half = image != SPV3_IMAGE_VIEW;
		uint32_t alignment;

		layout_make(&layouts[image], DkImageFormat_RGBA8_Unorm, DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine,
			half ? (width + 1) / 2 : width, half ? (height + 1) / 2 : height);
		alignment = dkImageLayoutGetAlignment(&layouts[image]);
		at = (at + alignment - 1) & ~(alignment - 1);
		offsets[image] = at;
		at += (uint32_t)dkImageLayoutGetSize(&layouts[image]);
	}
	return at;
}

/* the images for a target of width by height pixels; NULL if they cannot be had now */
static struct spv3_size *spv3_size_get(uint32_t width, uint32_t height)
{
	DkImageLayout layouts[NUMBER_OF_SPV3_IMAGES];
	uint32_t offsets[NUMBER_OF_SPV3_IMAGES];
	struct spv3_size *size = NULL;
	uint32_t index, bytes;
	DkGpuAddr gpu;

	for (index = 0; index < SPV3_SIZES; index++)
	{
		if (spv3.sizes[index].made && spv3.sizes[index].width == width && spv3.sizes[index].height == height)
			return &spv3.sizes[index];
		if (!size && !spv3.sizes[index].made)
			size = &spv3.sizes[index];
	}
	bytes = spv3_size_layouts(width, height, layouts, offsets);
	if (spv3.failed_size && bytes >= spv3.failed_size)
		return NULL;
	if (!spv3.memory || bytes > spv3.memory_size || !size)
	{
		/* (an image's alignment is at most the big pages' 128 KB: the block's own start is only at 4 KB) */
		uint32_t wanted = bytes > spv3.memory_size ? bytes : spv3.memory_size;
		uint32_t block = (wanted + 0x20000 + DK_MEMBLOCK_ALIGNMENT - 1) & ~(uint32_t)(DK_MEMBLOCK_ALIGNMENT - 1);
		void *storage;

		if (!spv3_sizes_retire())
			return NULL;
		/* (deko3d ends the program at a block it cannot make: the memory is asked for first) */
		storage = aligned_alloc(DK_MEMBLOCK_ALIGNMENT, block);
		if (!storage)
		{
			spv3.failed_size = bytes;
			host_logf(HOST_LOG_ERROR, "deko3d: no %u KB for SPV3's post-processing at %ux%u: only the visor is drawn",
				(unsigned)(block / 1024), (unsigned)width, (unsigned)height);
			return NULL;
		}
		/* (nothing of the CPU's is to be written back over what the GPU draws) */
		armDCacheFlush(storage, block);
		spv3.memory = memory_block(block, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image, storage);
		spv3.storage = storage;
		spv3.memory_size = wanted;
		size = &spv3.sizes[0];
	}
	gpu = dkMemBlockGetGpuAddr(spv3.memory);
	for (index = 0; index < NUMBER_OF_SPV3_IMAGES; index++)
	{
		struct spv3_image *image = &size->images[index];
		uint32_t alignment = dkImageLayoutGetAlignment(&layouts[index]);
		uint32_t start = (uint32_t)(((gpu + 0x1ffff) & ~(DkGpuAddr)0x1ffff) - gpu);

		image->width = index == SPV3_IMAGE_VIEW ? width : (width + 1) / 2;
		image->height = index == SPV3_IMAGE_VIEW ? height : (height + 1) / 2;
		if (alignment > 0x20000)
			start = UINT32_MAX;
		if (start != UINT32_MAX)
			dkImageInitialize(&image->image, &layouts[index], spv3.memory, start + offsets[index]);
		if (start == UINT32_MAX || !spv3_slot_make(image))
		{
			/* (those made before it were in no draw yet) */
			while (index--)
				spv3_slot_free(size->images[index].slot);
			memset(size, 0, sizeof(*size));
			spv3.failed_size = bytes;
			spv3_problem("its images could not be made; only the visor is drawn");
			return NULL;
		}
	}
	barrier(DkBarrier_None, DkInvalidateFlags_Descriptors);
	size->width = width;
	size->height = height;
	size->made = 1;
	host_logf(HOST_LOG_INFO, "deko3d: SPV3's post-processing at %ux%u (%u KB of images, %u KB held)", (unsigned)width,
		(unsigned)height, (unsigned)(bytes / 1024), (unsigned)(spv3.memory_size / 1024));
	return size;
}

/* what does not depend on the size: the uniforms, the brightness' texels, the samplers. 0 if they cannot be had */
static int spv3_parts_make(void)
{
	struct dk_sampler sampler;
	DkImageLayout layout;
	uint32_t index, stride, alignment, start;
	DkGpuAddr gpu;

	if (spv3.parts_made)
		return 1;
	if (spv3.parts_failed || !tex.image_descriptors || !tex.sampler_descriptors)
		return 0;
	spv3.parts_failed = 1;
	spv3.uniform_memory = memory_block(SPV3_UNIFORM_BYTES, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached, NULL);
	/* (filtered, and drawn into; in eight bits, a brightness would stop short of what it follows) */
	layout_make(&layout, DkImageFormat_RGBA16_Float, DkImageFlags_UsageRender, 1, 1);
	alignment = dkImageLayoutGetAlignment(&layout);
	stride = ((uint32_t)dkImageLayoutGetSize(&layout) + alignment - 1) & ~(alignment - 1);
	spv3.brightness_memory = memory_block(stride * SPV3_WINDOWS * 2 + alignment,
		DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image, NULL);
	if (!spv3.uniform_memory || !spv3.brightness_memory)
	{
		spv3_problem("no memory for it; it is not drawn");
		return 0;
	}
	gpu = dkMemBlockGetGpuAddr(spv3.brightness_memory);
	start = (uint32_t)(((gpu + alignment - 1) & ~(DkGpuAddr)(alignment - 1)) - gpu);
	for (index = 0; index < SPV3_WINDOWS * 2; index++)
	{
		spv3.brightness[index].width = spv3.brightness[index].height = 1;
		dkImageInitialize(&spv3.brightness[index].image, &layout, spv3.brightness_memory, start + stride * index);
		if (!spv3_slot_make(&spv3.brightness[index]))
		{
			spv3_problem("no descriptor slots for it; it is not drawn");
			return 0;
		}
	}
	barrier(DkBarrier_None, DkInvalidateFlags_Descriptors);
	memset(&sampler, 0, sizeof(sampler));
	sampler.min_linear = sampler.mag_linear = 1;
	sampler.mip_filter = DK_MIP_NONE;
	sampler.wrap[0] = sampler.wrap[1] = sampler.wrap[2] = DK_WRAP_CLAMP;
	sampler.anisotropy = 1.0f;
	spv3.linear = sampler_slot(&sampler);
	sampler.min_linear = sampler.mag_linear = 0;
	spv3.nearest = sampler_slot(&sampler);
	sampler.min_linear = sampler.mag_linear = 1;
	sampler.wrap[0] = sampler.wrap[1] = sampler.wrap[2] = DK_WRAP_REPEAT;
	spv3.repeat = sampler_slot(&sampler);
	spv3.parts_made = 1;
	spv3.parts_failed = 0;
	return 1;
}

/* ---------- drawing */

/* a texture as the draws bind it (0: none) */
typedef uint32_t spv3_texture;

/* (slot 0 is a texture like another's: one more than the slot) */
#define SPV3_TEXTURE_OF(image_slot) ((spv3_texture)(image_slot) + 1)

static DkResHandle spv3_handle(spv3_texture texture, uint32_t sampler)
{
	return dkMakeTextureHandle(texture - 1, sampler);
}

/* the guest's 2D image of this number, or 0 */
static spv3_texture spv3_guest_texture(uint32_t id)
{
	return id && id < DK_TEXTURE_LIMIT && tex.table[id].present && tex.table[id].kind == DK_TEXTURE_2D ?
		SPV3_TEXTURE_OF(tex.table[id].slot) : 0;
}

/* the state every pass is drawn with: no vertex data, no culling, no depth */
static void spv3_state_bind(void)
{
	DkVtxAttribState attributes[DK_ATTRIBUTE_COUNT];
	DkRasterizerState rasterizer;
	DkDepthStencilState depth_stencil;
	DkGpuAddr uniforms = dkMemBlockGetGpuAddr(spv3.uniform_memory);
	uint32_t index;

	/* (the game's streams stay bound, with nothing reading them: every attribute a constant) */
	memset(attributes, 0, sizeof(attributes));
	for (index = 0; index < DK_ATTRIBUTE_COUNT; index++)
	{
		attributes[index].isFixed = 1;
		attributes[index].size = DkVtxAttribSize_4x32;
		attributes[index].type = DkVtxAttribType_Float;
	}
	dkCmdBufBindVtxAttribState(dk.commands, attributes, DK_ATTRIBUTE_COUNT);
	dkRasterizerStateDefaults(&rasterizer);
	rasterizer.cullMode = DkFace_None;
	dkCmdBufBindRasterizerState(dk.commands, &rasterizer);
	dkDepthStencilStateDefaults(&depth_stencil);
	depth_stencil.depthTestEnable = 0;
	depth_stencil.depthWriteEnable = 0;
	dkCmdBufBindDepthStencilState(dk.commands, &depth_stencil);
	dkCmdBufBindUniformBuffer(dk.commands, DkStage_Fragment, 0, uniforms + SPV3_UNIFORM_PASS, DK_UNIFORM_BUF_ALIGNMENT);
}

/* how what follows is written: kind is an overlay's (SPV3_OVERLAY_*), or -1 to replace what is there */
static void spv3_blend_bind(int kind, uint32_t mask)
{
	DkColorState color;
	DkBlendState blend;
	DkColorWriteState color_write;

	dkColorStateDefaults(&color);
	dkColorStateSetBlendEnable(&color, 0, kind >= 0);
	dkCmdBufBindColorState(dk.commands, &color);
	dkBlendStateDefaults(&blend);
	if (kind >= 0)
	{
		int by_alpha = kind == SPV3_OVERLAY_BLENDED || kind == SPV3_OVERLAY_ADDED;

		dkBlendStateSetOps(&blend, DkBlendOp_Add, DkBlendOp_Add);
		dkBlendStateSetFactors(&blend, by_alpha ? DkBlendFactor_SrcAlpha : DkBlendFactor_One,
			kind == SPV3_OVERLAY_BLENDED ? DkBlendFactor_InvSrcAlpha : DkBlendFactor_One, DkBlendFactor_One, DkBlendFactor_Zero);
	}
	dkCmdBufBindBlendStates(dk.commands, 0, &blend, 1);
	dkColorWriteStateDefaults(&color_write);
	dkColorWriteStateSetMask(&color_write, 0, mask);
	dkCmdBufBindColorWriteState(dk.commands, &color_write);
}

static void spv3_target_bind(const DkImage *image, int32_t x, int32_t y, uint32_t width, uint32_t height)
{
	DkImageView view;
	DkImageView const *colors[1] = { &view };
	DkViewport viewport = { (float)x, (float)y, (float)width, (float)height, 0.0f, 1.0f };
	DkScissor scissor = { (uint32_t)x, (uint32_t)y, width, height };

	dkImageViewDefaults(&view, image);
	dkCmdBufBindRenderTargets(dk.commands, colors, 1, NULL);
	dkCmdBufSetViewports(dk.commands, 0, &viewport, 1);
	dkCmdBufSetScissors(dk.commands, 0, &scissor, 1);
}

/* the shaders a pass is drawn with; 0 if its own is not ready */
static int spv3_shader_bind(const struct dk_command_spv3_post *command, int which)
{
	const DkShader *shaders[2];

	shaders[0] = (const DkShader *)host_dk_shader(command->shaders[DK_SPV3_VERTEX]);
	shaders[1] = (const DkShader *)host_dk_shader(command->shaders[which]);
	if (!shaders[0] || !shaders[1])
		return 0;
	dkCmdBufBindShaders(dk.commands, DkStageFlag_GraphicsMask, shaders, 2);
	return 1;
}

/* a view's rectangle in a target, in its pixels */
struct spv3_area
{
	int32_t x, y;
	uint32_t width, height;
};

/* what the composite reads: each a texture, or 0 where it is not asked for or cannot be had */
struct spv3_views
{
	spv3_texture view, depth, bloom, occlusion, shafts, reflections, brightness;
	/* the depth buffer's stencil (VISR's classes) */
	spv3_texture stencil;
};

static void spv3_metrics(float metrics[4], uint32_t width, uint32_t height)
{
	metrics[0] = 1.0f / (float)width;
	metrics[1] = 1.0f / (float)height;
	metrics[2] = (float)width;
	metrics[3] = (float)height;
}

/* a pass into an image over area, readable afterwards, its constants' metrics put here (second and depth: 0 where it reads
none). 0 if it was not drawn */
static int spv3_pass_draw(const struct dk_command_spv3_post *command, int which, struct spv3_image *into,
	const struct spv3_area *area, struct spv3_pass_constants *constants, spv3_texture first, spv3_texture second,
	spv3_texture depth)
{
	DkResHandle handles[3];

	if (!spv3_shader_bind(command, which))
		return 0;
	spv3_metrics(constants->metrics, into->width, into->height);
	handles[0] = spv3_handle(first, spv3.linear);
	handles[1] = spv3_handle(second ? second : first, spv3.linear);
	handles[2] = spv3_handle(depth ? depth : first, depth ? spv3.nearest : spv3.linear);
	spv3_target_bind(&into->image, area->x, area->y, area->width, area->height);
	dkCmdBufBindTextures(dk.commands, DkStage_Fragment, 0, handles, 3);
	dkCmdBufPushConstants(dk.commands, dkMemBlockGetGpuAddr(spv3.uniform_memory) + SPV3_UNIFORM_PASS,
		DK_UNIFORM_BUF_ALIGNMENT, 0, sizeof(*constants), constants);
	dkCmdBufDraw(dk.commands, DkPrimitive_Triangles, 3, 1, 0, 0);
	/* (drawn before anything reads it, and not read from what the cache had of it) */
	barrier(DkBarrier_Fragments, DkInvalidateFlags_Image);
	return 1;
}

/* the view's brightness, one texel a window that follows it from frame to frame (adaptive HDR's) */
static spv3_texture spv3_brightness_draw(const struct dk_command_spv3_post *command, const float bounds[4], spv3_texture view)
{
	static const struct spv3_area area = { 0, 0, 1, 1 };
	const struct spv3_post *post = &command->post;
	uint32_t window = post->window < SPV3_WINDOWS ? post->window : 0;
	int next = !spv3.brightness_latest[window];
	struct spv3_image *into = &spv3.brightness[window * 2 + next], *last = &spv3.brightness[window * 2 + !next];
	struct spv3_pass_constants constants;

	memset(&constants, 0, sizeof(constants));
	memcpy(constants.bounds, bounds, sizeof(constants.bounds));
	constants.a[2] = post->extra_b[2];
	constants.a[3] = spv3.brightness_kept[window] ? 1.0f : 0.0f;
	if (!spv3_pass_draw(command, DK_SPV3_BRIGHTNESS, into, &area, &constants, view,
		spv3.brightness_kept[window] ? SPV3_TEXTURE_OF(last->slot) : 0, 0))
		return 0;
	spv3.brightness_latest[window] = next;
	spv3.brightness_kept[window] = 1;
	return SPV3_TEXTURE_OF(into->slot);
}

/* everything the composite asks for, made from the view's copy and its depth buffer (readable already). As
host_vk_spv3.c's passes_draw */
static void spv3_passes_draw(const struct dk_command_spv3_post *command, struct spv3_size *size, const struct spv3_area *view,
	const float bounds[4], struct spv3_views *views)
{
	const struct spv3_post *post = &command->post;
	int shafts = (post->flags & SPV3_FLAG_SHAFTS) != 0;
	int bloom = shafts || post->post_a[0] > 0.001f || post->post_a[1] > 0.001f || post->post_a[2] > 0.001f;
	struct spv3_image *images = size->images;
	float half_width = (float)images[SPV3_IMAGE_BLOOM].width, half_height = (float)images[SPV3_IMAGE_BLOOM].height;
	struct spv3_pass_constants constants;
	struct spv3_area area;
	float half_bounds[4], deep[4];
	uint32_t x1, y1;

	if (spv3.resets != post->resets)
	{
		memset(spv3.brightness_kept, 0, sizeof(spv3.brightness_kept));
		spv3.resets = post->resets;
	}
	if (post->flags & SPV3_FLAG_BRIGHTNESS)
		views->brightness = spv3_brightness_draw(command, bounds, views->view);
	else
		spv3.brightness_kept[post->window < SPV3_WINDOWS ? post->window : 0] = 0;

	area.x = view->x / 2;
	area.y = view->y / 2;
	x1 = ((uint32_t)view->x + view->width + 1) / 2;
	y1 = ((uint32_t)view->y + view->height + 1) / 2;
	area.width = x1 - (uint32_t)area.x;
	area.height = y1 - (uint32_t)area.y;
	half_bounds[0] = ((float)area.x + 0.5f) / half_width;
	half_bounds[1] = ((float)area.y + 0.5f) / half_height;
	half_bounds[2] = ((float)x1 - 0.5f) / half_width;
	half_bounds[3] = ((float)y1 - 0.5f) / half_height;
	/* (near, far, reversed, whether there is depth) */
	memcpy(deep, post->post_b, sizeof(deep));
	deep[3] = views->depth ? 1.0f : 0.0f;

	if (bloom)
	{
		spv3_texture into = SPV3_TEXTURE_OF(images[SPV3_IMAGE_BLOOM].slot);
		spv3_texture between = SPV3_TEXTURE_OF(images[SPV3_IMAGE_BLOOM_ACROSS].slot);
		int drawn;

		memset(&constants, 0, sizeof(constants));
		memcpy(constants.bounds, bounds, sizeof(constants.bounds));
		constants.a[0] = post->post_c[3];
		drawn = spv3_pass_draw(command, DK_SPV3_BRIGHT, &images[SPV3_IMAGE_BLOOM], &area, &constants, views->view, 0, 0);
		memcpy(constants.bounds, half_bounds, sizeof(constants.bounds));
		constants.a[0] = 1.0f;
		drawn = drawn && spv3_pass_draw(command, DK_SPV3_BLUR, &images[SPV3_IMAGE_BLOOM_ACROSS], &area, &constants, into, 0, 0);
		constants.a[0] = 0.0f;
		constants.a[1] = 1.0f;
		drawn = drawn && spv3_pass_draw(command, DK_SPV3_BLUR, &images[SPV3_IMAGE_BLOOM], &area, &constants, between, 0, 0);
		if (drawn)
			views->bloom = into;
	}
	if (views->depth && (post->flags & SPV3_FLAGS_OCCLUSION))
	{
		memset(&constants, 0, sizeof(constants));
		memcpy(constants.bounds, bounds, sizeof(constants.bounds));
		memcpy(constants.a, deep, sizeof(constants.a));
		constants.a[3] = (float)(post->flags & SPV3_FLAGS_OCCLUSION);
		if (spv3_pass_draw(command, DK_SPV3_OCCLUSION, &images[SPV3_IMAGE_OCCLUSION_RAW], &area, &constants, views->view, 0,
			views->depth))
		{
			memcpy(constants.bounds, half_bounds, sizeof(constants.bounds));
			if (spv3_pass_draw(command, DK_SPV3_OCCLUSION_BLUR, &images[SPV3_IMAGE_OCCLUSION], &area, &constants,
				SPV3_TEXTURE_OF(images[SPV3_IMAGE_OCCLUSION_RAW].slot), 0, 0))
				views->occlusion = SPV3_TEXTURE_OF(images[SPV3_IMAGE_OCCLUSION].slot);
		}
	}
	if (shafts)
	{
		memset(&constants, 0, sizeof(constants));
		memcpy(constants.bounds, bounds, sizeof(constants.bounds));
		memcpy(constants.a, deep, sizeof(constants.a));
		memcpy(constants.b, post->sun, sizeof(constants.b));
		memcpy(constants.c, post->sun_color, sizeof(constants.c));
		if (spv3_pass_draw(command, DK_SPV3_SHAFTS, &images[SPV3_IMAGE_SHAFTS], &area, &constants, views->view, views->bloom,
			views->depth))
			views->shafts = SPV3_TEXTURE_OF(images[SPV3_IMAGE_SHAFTS].slot);
	}
	if (views->depth && (post->flags & SPV3_FLAG_REFLECTIONS))
	{
		memset(&constants, 0, sizeof(constants));
		memcpy(constants.bounds, bounds, sizeof(constants.bounds));
		memcpy(constants.a, deep, sizeof(constants.a));
		memcpy(constants.b, post->post_d, sizeof(constants.b));
		if (spv3_pass_draw(command, DK_SPV3_REFLECTIONS, &images[SPV3_IMAGE_REFLECTIONS], &area, &constants, views->view, 0,
			views->depth))
			views->reflections = SPV3_TEXTURE_OF(images[SPV3_IMAGE_REFLECTIONS].slot);
	}
}

/* the composite over the view, its target bound: with what there is of what it asks for */
static void spv3_composite_draw(const struct dk_command_spv3_post *command, const float metrics[4], const float bounds[4],
	const struct spv3_views *views)
{
	const struct spv3_post *post = &command->post;
	struct spv3_composite_uniforms uniforms;
	/* (the composite's textures, then the stencil's: spv3_post_dk.c's binding 9) */
	DkResHandle handles[SPV3_COMPOSITE_TEXTURES + 1];
	spv3_texture noise = spv3_guest_texture(post->noise), dirt = spv3_guest_texture(post->dirt);
	DkGpuAddr gpu = dkMemBlockGetGpuAddr(spv3.uniform_memory) + SPV3_UNIFORM_COMPOSITE;
	uint32_t index, flags = post->flags;

	if (!spv3_shader_bind(command, DK_SPV3_COMPOSITE))
		return;
	if (!views->depth)
		flags &= ~(uint32_t)(SPV3_FLAG_DEPTH | SPV3_FLAG_PREVIOUS_CAMERA);
	if (!views->stencil)
		flags &= ~(uint32_t)SPV3_FLAG_CLASSES;
	if (!views->occlusion)
		flags &= ~(uint32_t)SPV3_FLAGS_OCCLUSION;
	if (!views->shafts)
		flags &= ~(uint32_t)SPV3_FLAG_SHAFTS;
	if (!views->reflections)
		flags &= ~(uint32_t)SPV3_FLAG_REFLECTIONS;
	if (!views->brightness)
		flags &= ~(uint32_t)SPV3_FLAG_BRIGHTNESS;
	if (!dirt)
		flags &= ~(uint32_t)SPV3_FLAG_DIRT;
	if (!noise)
		flags &= ~(uint32_t)SPV3_FLAG_NOISE;
	memcpy(uniforms.metrics, metrics, sizeof(uniforms.metrics));
	memcpy(uniforms.bounds, bounds, sizeof(uniforms.bounds));
	memcpy(uniforms.params, post->params, sizeof(uniforms.params));
	memcpy(uniforms.extra, post->extra, sizeof(uniforms.extra));
	memcpy(uniforms.extra_b, post->extra_b, sizeof(uniforms.extra_b));
	memcpy(uniforms.post_a, post->post_a, sizeof(uniforms.post_a));
	memcpy(uniforms.post_b, post->post_b, sizeof(uniforms.post_b));
	memcpy(uniforms.post_c, post->post_c, sizeof(uniforms.post_c));
	memcpy(uniforms.post_d, post->post_d, sizeof(uniforms.post_d));
	memcpy(uniforms.prev_clip, post->prev_clip, sizeof(uniforms.prev_clip));
	uniforms.post_b[3] = (float)flags;
	if (!views->bloom)
		uniforms.post_a[0] = uniforms.post_a[1] = uniforms.post_a[2] = 0.0f;
	for (index = 0; index < SPV3_COMPOSITE_TEXTURES; index++)
		handles[index] = spv3_handle(views->view, spv3.linear);
	/* (without the stencil, the view's copy, which the shader then does not read) */
	handles[SPV3_COMPOSITE_TEXTURES] = views->stencil ? spv3_handle(views->stencil, spv3.nearest) :
		spv3_handle(views->view, spv3.nearest);
	if (views->depth)
		handles[SPV3_TEXTURE_DEPTH] = spv3_handle(views->depth, spv3.nearest);
	if (views->bloom)
		handles[SPV3_TEXTURE_BLOOM] = spv3_handle(views->bloom, spv3.linear);
	if (views->occlusion)
		handles[SPV3_TEXTURE_OCCLUSION] = spv3_handle(views->occlusion, spv3.linear);
	if (views->shafts)
		handles[SPV3_TEXTURE_SHAFTS] = spv3_handle(views->shafts, spv3.linear);
	if (views->reflections)
		handles[SPV3_TEXTURE_REFLECTIONS] = spv3_handle(views->reflections, spv3.linear);
	if (views->brightness)
		handles[SPV3_TEXTURE_BRIGHTNESS] = spv3_handle(views->brightness, spv3.linear);
	if (dirt)
		handles[SPV3_TEXTURE_DIRT] = spv3_handle(dirt, spv3.linear);
	if (noise)
		handles[SPV3_TEXTURE_NOISE] = spv3_handle(noise, spv3.repeat);
	spv3_blend_bind(-1, DkColorMask_RGB);
	dkCmdBufBindUniformBuffer(dk.commands, DkStage_Fragment, 0, gpu, DK_UNIFORM_BUF_ALIGNMENT);
	dkCmdBufPushConstants(dk.commands, gpu, DK_UNIFORM_BUF_ALIGNMENT, 0, sizeof(uniforms), &uniforms);
	dkCmdBufBindTextures(dk.commands, DkStage_Fragment, 0, handles, SPV3_COMPOSITE_TEXTURES + 1);
	dkCmdBufDraw(dk.commands, DkPrimitive_Triangles, 3, 1, 0, 0);
	dkCmdBufBindUniformBuffer(dk.commands, DkStage_Fragment, 0, dkMemBlockGetGpuAddr(spv3.uniform_memory) + SPV3_UNIFORM_PASS,
		DK_UNIFORM_BUF_ALIGNMENT);
}

/* an edge of an overlay (0 to 1 across the view's length pixels from low), as a pixel of the target; up: rounded up */
static int32_t spv3_overlay_edge(float at, int32_t low, int32_t length, int up)
{
	float pixel = at * (float)length + (up ? 2.0f : -1.0f);

	if (!(pixel > 0.0f))
		return low;
	return low + (pixel < (float)length ? (int32_t)pixel : length);
}

/* an overlay blended onto the view, its target and the view's viewport bound */
static void spv3_overlay_draw(const struct dk_command_spv3_post *command, const struct spv3_overlay *overlay,
	const float metrics[4], const float bounds[4], const struct spv3_area *view, int *blended)
{
	struct spv3_pass_constants constants;
	DkResHandle handles[2];
	DkScissor scissor = { (uint32_t)view->x, (uint32_t)view->y, view->width, view->height };
	spv3_texture first, second;

	if (overlay->kind >= NUMBER_OF_SPV3_OVERLAYS)
		return;
	first = spv3_guest_texture(overlay->images[0]);
	second = overlay->kind == SPV3_OVERLAY_BOOT ? spv3_guest_texture(overlay->images[1]) : first;
	if (!first || !second)
		return;
	if (overlay->kind != SPV3_OVERLAY_BOOT)
	{
		/* (only the pixels it can be on are shaded) */
		int32_t x0 = spv3_overlay_edge(overlay->rect[0] + overlay->fx[0], view->x, (int32_t)view->width, 0);
		int32_t y0 = spv3_overlay_edge(overlay->rect[1] + overlay->fx[1], view->y, (int32_t)view->height, 0);
		int32_t x1 = spv3_overlay_edge(overlay->rect[2] + overlay->fx[0], view->x, (int32_t)view->width, 1);
		int32_t y1 = spv3_overlay_edge(overlay->rect[3] + overlay->fx[1], view->y, (int32_t)view->height, 1);

		if (x0 >= x1 || y0 >= y1)
			return;
		scissor.x = (uint32_t)x0;
		scissor.y = (uint32_t)y0;
		scissor.width = (uint32_t)(x1 - x0);
		scissor.height = (uint32_t)(y1 - y0);
	}
	if (!spv3_shader_bind(command, overlay->kind == SPV3_OVERLAY_BOOT ? DK_SPV3_BOOT : DK_SPV3_VISOR))
		return;
	if (*blended != (int)overlay->kind)
	{
		spv3_blend_bind((int)overlay->kind, DkColorMask_RGB);
		*blended = (int)overlay->kind;
	}
	memcpy(constants.metrics, metrics, sizeof(constants.metrics));
	memcpy(constants.bounds, bounds, sizeof(constants.bounds));
	memcpy(constants.a, overlay->rect, sizeof(constants.a));
	memcpy(constants.b, overlay->tint, sizeof(constants.b));
	memcpy(constants.c, overlay->fx, sizeof(constants.c));
	handles[0] = spv3_handle(first, spv3.linear);
	handles[1] = spv3_handle(second, spv3.linear);
	dkCmdBufSetScissors(dk.commands, 0, &scissor, 1);
	dkCmdBufBindTextures(dk.commands, DkStage_Fragment, 0, handles, 2);
	dkCmdBufPushConstants(dk.commands, dkMemBlockGetGpuAddr(spv3.uniform_memory) + SPV3_UNIFORM_PASS,
		DK_UNIFORM_BUF_ALIGNMENT, 0, sizeof(constants), &constants);
	dkCmdBufDraw(dk.commands, DkPrimitive_Triangles, 3, 1, 0, 0);
}

/* the depth buffer's texture, made the first time it is read (its descriptor reads the depth, not the stencil), or 0 */
static spv3_texture spv3_depth_texture(struct target *depth)
{
	if (!depth->has_slot)
	{
		DkImageDescriptor *descriptors = (DkImageDescriptor *)dkMemBlockGetCpuAddr(tex.image_descriptors);
		DkImageView view;

		if (!slot_take(&depth->slot))
			return 0;
		slot_claim(depth->slot, SLOT_OWNER_TARGET | (uint32_t)(depth - dk.targets));
		dkImageViewDefaults(&view, &depth->image);
		view.dsSource = DkDsSource_Depth;
		dkImageDescriptorInitialize(&descriptors[depth->slot], &view, false, false);
		depth->has_slot = 1;
		barrier(DkBarrier_None, DkInvalidateFlags_Descriptors);
	}
	return SPV3_TEXTURE_OF(depth->slot);
}

/* the depth buffer's stencil as a texture (VISR's classes, in its bits 4 and 5: rasterizer_port_visr_class), made the first
time it is read, or 0 */
static spv3_texture spv3_stencil_texture(struct target *depth)
{
	if (!depth->has_stencil_slot)
	{
		DkImageDescriptor *descriptors = (DkImageDescriptor *)dkMemBlockGetCpuAddr(tex.image_descriptors);
		DkImageView view;

		if (!slot_take(&depth->stencil_slot))
			return 0;
		slot_claim(depth->stencil_slot, SLOT_OWNER_TARGET | (uint32_t)(depth - dk.targets));
		dkImageViewDefaults(&view, &depth->image);
		view.dsSource = DkDsSource_Stencil;
		dkImageDescriptorInitialize(&descriptors[depth->stencil_slot], &view, false, false);
		depth->has_stencil_slot = 1;
		barrier(DkBarrier_None, DkInvalidateFlags_Descriptors);
	}
	return SPV3_TEXTURE_OF(depth->stencil_slot);
}

/* DK_COMMAND_SPV3_POST */
static void spv3_post_receive(const struct dk_command_spv3_post *command)
{
	const struct spv3_post *post = &command->post;
	struct trace_event *event = trace_add(DK_COMMAND_SPV3_POST);
	struct target *target, *depth = NULL;
	struct spv3_size *size = NULL;
	struct spv3_views views;
	struct spv3_area view;
	float metrics[4], bounds[4];
	int64_t x0, y0, x1, y1;
	uint32_t index, width, height;
	int blended = -1;

	event->a[0] = command->target.data;
	event->a[1] = (uint32_t)post->rectangle[0];
	event->a[2] = (uint32_t)post->rectangle[1];
	event->a[3] = (uint32_t)post->rectangle[2];
	event->a[4] = (uint32_t)post->rectangle[3];
	event->a[5] = command->depth.data;
	event->a[6] = post->composite;
	event->a[7] = post->flags;
	event->a[8] = post->overlay_count;
	if (command->target.kind != DK_SURFACE_COLOR || !command->shaders[DK_SPV3_VERTEX] || !spv3_parts_make())
		return;
	target = target_get(&command->target);
	if (!target)
		return;
	width = SURFACE_PIXEL_WIDTH(&target->surface);
	height = SURFACE_PIXEL_HEIGHT(&target->surface);
	x0 = post->rectangle[0];
	y0 = post->rectangle[1];
	x1 = x0 + post->rectangle[2];
	y1 = y0 + post->rectangle[3];
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > (int64_t)width)
		x1 = width;
	if (y1 > (int64_t)height)
		y1 = height;
	if (x0 >= x1 || y0 >= y1)
		return;
	view.x = (int32_t)x0;
	view.y = (int32_t)y0;
	view.width = (uint32_t)(x1 - x0);
	view.height = (uint32_t)(y1 - y0);
	spv3_metrics(metrics, width, height);
	/* the rectangle's outermost texel centres (split screen: no texel of the next window is read) */
	bounds[0] = ((float)x0 + 0.5f) / (float)width;
	bounds[1] = ((float)y0 + 0.5f) / (float)height;
	bounds[2] = ((float)x1 - 0.5f) / (float)width;
	bounds[3] = ((float)y1 - 0.5f) / (float)height;

	spv3_graveyard_collect();
	if (!tex.descriptors_bound)
	{
		dkCmdBufBindImageDescriptorSet(dk.commands, tex.image_descriptors_gpu, IMAGE_SLOTS);
		dkCmdBufBindSamplerDescriptorSet(dk.commands, tex.sampler_descriptors_gpu, SAMPLER_SLOTS);
		tex.descriptors_bound = 1;
	}
	/* (texels written since the last barrier made visible) */
	textures_fence(0);
	memset(&views, 0, sizeof(views));
	/* (no copy is made for a composite whose shader is not ready) */
	if (post->composite && host_dk_shader(command->shaders[DK_SPV3_COMPOSITE]))
		size = spv3_size_get(width, height);
	if (size)
	{
		DkImageView from, to;
		DkImageRect rectangle = { (uint32_t)view.x, (uint32_t)view.y, 0, view.width, view.height, 1 };

		dkImageViewDefaults(&from, &target->image);
		dkImageViewDefaults(&to, &size->images[SPV3_IMAGE_VIEW].image);
		/* the view drawn before it is copied (and what read the images done, whichever size's they are), and the copy made
		before it is read; the depth buffer with it */
		barrier(DkBarrier_Full, 0);
		dkCmdBufBlitImage(dk.commands, &from, &rectangle, &to, &rectangle, 0, 0);
		barrier(DkBarrier_Full, DkInvalidateFlags_Image);
		tex.targets_copied = 0;
		targets_sampled_forget();
		views.view = SPV3_TEXTURE_OF(size->images[SPV3_IMAGE_VIEW].slot);
		if (command->depth.kind == DK_SURFACE_DEPTH && (post->flags & (SPV3_FLAG_DEPTH | SPV3_FLAG_CLASSES)))
			depth = target_get(&command->depth);
		if (depth && SURFACE_PIXEL_WIDTH(&depth->surface) == width && SURFACE_PIXEL_HEIGHT(&depth->surface) == height)
		{
			if (post->flags & SPV3_FLAG_DEPTH)
				views.depth = spv3_depth_texture(depth);
			if (post->flags & SPV3_FLAG_CLASSES)
				views.stencil = spv3_stencil_texture(depth);
		}
	}
	spv3_state_bind();
	if (size)
	{
		spv3_blend_bind(-1, DkColorMask_RGBA);
		spv3_passes_draw(command, size, &view, bounds, &views);
	}
	spv3_target_bind(&target->image, view.x, view.y, view.width, view.height);
	if (size)
		spv3_composite_draw(command, metrics, bounds, &views);
	for (index = 0; index < post->overlay_count && index < SPV3_OVERLAYS; index++)
		spv3_overlay_draw(command, &post->overlays[index], metrics, bounds, &view, &blended);
	/* (the passes' reads of the depth buffer done before the game draws into it again) */
	if (views.depth || views.stencil)
		barrier(DkBarrier_Fragments, 0);
	/* (a stage that samples the target waits for this: target_sampled) */
	target->drawn = 1;
	if (!spv3.said_ready && size)
	{
		spv3.said_ready = 1;
		host_logf(HOST_LOG_INFO, "deko3d: SPV3's post-processing is drawn");
	}
	shadow_game_state_restore();
	dk.recorded = 1;
	tex.draws_unfenced = 1;
	command_done(event);
}
