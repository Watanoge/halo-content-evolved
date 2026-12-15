/*
HOST_VK_SPV3.C

SPV3's post-processing in the Vulkan renderer: VK_COMMAND_SPV3_POST (port/android/guest/vk_commands.h), over the rectangle of
a window's 3D view in a colour target, before the HUD and the menus are drawn over it, as port/linux/src/xgpu_post.c's
xgpu_post_spv3 draws it for the OpenGL renderers, with the same shaders (port/linux/include/spv3_post_glsl.h).

The composite (VISR, thermal, reflex and sprint, the colour modes, sharpening, grain, and, where the view's depth can be
sampled, VISR's outlines, depth of field and motion blur) reads the view from a copy of it (host_vk_post_copy). What needs
passes of its own is drawn before it, from the same copy, at half its size: the copy's bright parts, blurred, for bloom, lens
flare and lens dirt; light shafts; and, where the depth buffer can be sampled, ambient occlusion and reflections. Adaptive
HDR's is one texel, the view's brightness, kept from frame to frame. The texture of one that is not drawn is the view's copy,
which the shader then does not read.
The overlays (the visor's layers, the armor ability's icon, the boot-up) are blended onto the view, each where it is.

Only colour is written: the game keeps values of its own in destination alpha.
*/

#include "host.h"
#include "host_vk.h"
#include "../../linux/include/spv3_post_glsl.h"

#include <math.h>
#include <string.h>

#define B host_vkb

/* the pipelines: one for each kind of overlay, and the composite's */
enum
{
	PIPELINE_COMPOSITE = NUMBER_OF_SPV3_OVERLAYS,
	/* (into the passes' images: one sample a pixel whatever the target has) */
	PIPELINE_BRIGHT,
	PIPELINE_BLUR,
	PIPELINE_OCCLUSION,
	PIPELINE_OCCLUSION_BLUR,
	PIPELINE_SHAFTS,
	PIPELINE_REFLECTIONS,
	PIPELINE_BRIGHTNESS,
	NUMBER_OF_PIPELINES
};

/* (the uniforms' binding: after the textures; then the depth buffer's stencil, VISR's classes, which an unsigned sampler
reads) */
#define COMPOSITE_UNIFORMS SPV3_COMPOSITE_TEXTURES
#define COMPOSITE_STENCIL (COMPOSITE_UNIFORMS + 1)

/* a pass's textures: two, and the depth buffer */
#define PASS_TEXTURES 3

/* the images the passes before the composite draw into */
enum
{
	IMAGE_BLOOM,
	IMAGE_BLOOM_ACROSS, /* between its blur's passes */
	IMAGE_OCCLUSION_RAW,
	IMAGE_OCCLUSION,
	IMAGE_SHAFTS,
	IMAGE_REFLECTIONS,
	/* one texel each, a pair for each window: the last frame's is read as this one's is drawn */
	IMAGE_BRIGHTNESS,
	NUMBER_OF_IMAGES = IMAGE_BRIGHTNESS + SPV3_WINDOWS * 2
};

/* (an attachment and filtered on every device; in eight bits, a brightness would stop short of what it follows) */
#define BRIGHTNESS_FORMAT VK_FORMAT_R16G16B16A16_SFLOAT

struct pass_image
{
	VkImage image;
	VkDeviceMemory memory;
	VkImageView view;
	VkImageLayout layout;
	uint32_t width, height;
};

static struct
{
	int made, failed;
	VkShaderModule vertex;
	VkShaderModule fragments[NUMBER_OF_PIPELINES];
	VkDescriptorSetLayout composite_set, pass_set;
	VkPipelineLayout composite_layout, pass_layout;
	VkSampler linear, nearest, repeat;
	/* by the samples a pixel of what they draw into: 1, 2, 4, 8 */
	VkPipeline pipelines[4][NUMBER_OF_PIPELINES];
	int pipelines_failed[4];
	struct pass_image images[NUMBER_OF_IMAGES];
	int images_failed[NUMBER_OF_IMAGES];
	uint32_t half_width, half_height;
	/* each window's brightness: which of its pair is the latest, whether it is the last frame's, and the guest's resets seen */
	int brightness_latest[SPV3_WINDOWS], brightness_kept[SPV3_WINDOWS];
	uint32_t resets;
} spv3;

/* one triangle over the whole viewport */
static const char vertex_source[] =
	"#version 450\n"
	"void main()\n"
	"{\n"
	"\tgl_Position = vec4(float((gl_VertexIndex & 1) << 2) - 1.0, float((gl_VertexIndex & 2) << 1) - 1.0, 0.0, 1.0);\n"
	"}\n";

/* (each block has no instance name: its members are the names the shaders' bodies use) */
static const char composite_source[] =
	"#version 450\n"
	"layout(set = 0, binding = 0) uniform sampler2D color_texture;\n"
	"layout(set = 0, binding = 1) uniform sampler2D bloom_texture;\n"
	"layout(set = 0, binding = 2) uniform sampler2D ao_texture;\n"
	"layout(set = 0, binding = 3) uniform sampler2D depth_texture;\n"
	"layout(set = 0, binding = 4) uniform sampler2D vol_texture;\n"
	"layout(set = 0, binding = 5) uniform sampler2D ssr_texture;\n"
	"layout(set = 0, binding = 6) uniform sampler2D luma_texture;\n"
	"layout(set = 0, binding = 7) uniform sampler2D dirt_texture;\n"
	"layout(set = 0, binding = 8) uniform sampler2D noise_texture;\n"
	"layout(std140, set = 0, binding = 9) uniform composite_uniforms\n"
	"{\n"
	"\tvec4 metrics;\n"
	"\tvec4 bounds;\n"
	"\tvec4 spv3_params;\n"
	"\tvec4 spv3_extra;\n"
	"\tvec4 spv3_extra_b;\n"
	"\tvec4 spv3_post_a;\n"
	"\tvec4 spv3_post_b;\n"
	"\tvec4 spv3_post_c;\n"
	"\tvec4 spv3_post_d;\n"
	"\tmat4 spv3_prev_clip;\n"
	"};\n"
	"layout(set = 0, binding = 10) uniform usampler2D class_texture;\n"
	"layout(location = 0) out vec4 result;\n"
	"\n"
	"int visr_class_at(vec2 uv)\n"
	"{\n"
	"\tivec2 size = textureSize(class_texture, 0);\n"
	"\treturn int((texelFetch(class_texture, clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1), 0).r >> 4) & 3u);\n"
	"}\n";

static const char overlay_source[] =
	"#version 450\n"
	"layout(set = 0, binding = 0) uniform sampler2D color_texture;\n"
	"layout(set = 0, binding = 1) uniform sampler2D bloom_texture;\n"
	"layout(push_constant) uniform pass_constants\n"
	"{\n"
	"\tvec4 metrics;\n"
	"\tvec4 bounds;\n"
	"\tvec4 spv3_visor_rect;\n"
	"\tvec4 spv3_visor_tint;\n"
	"\tvec4 spv3_visor_fx;\n"
	"};\n"
	"layout(location = 0) out vec4 result;\n";

/* a pass's before the composite: its textures' names by binding, and its uniforms' after metrics and bounds */
#define PASS_SOURCE(textures, uniforms) \
	"#version 450\n" \
	textures \
	"layout(push_constant) uniform pass_constants\n" \
	"{\n" \
	"\tvec4 metrics;\n" \
	"\tvec4 bounds;\n" \
	uniforms \
	"};\n" \
	"layout(location = 0) out vec4 result;\n"
#define PASS_TEXTURE(binding, name) "layout(set = 0, binding = " #binding ") uniform sampler2D " #name ";\n"
#define PASS_UNIFORM(name) "\tvec4 " #name ";\n"

/* (the bright pass and the bloom's blur) */
static const char bloom_source[] = PASS_SOURCE(PASS_TEXTURE(0, color_texture), PASS_UNIFORM(spv3_post_a));
static const char occlusion_source[] = PASS_SOURCE(PASS_TEXTURE(2, depth_texture), PASS_UNIFORM(spv3_post_b));
static const char occlusion_blur_source[] = PASS_SOURCE(PASS_TEXTURE(0, ao_texture), "");
static const char shafts_source[] = PASS_SOURCE(PASS_TEXTURE(0, color_texture) PASS_TEXTURE(1, bloom_texture)
	PASS_TEXTURE(2, depth_texture), PASS_UNIFORM(spv3_post_b) PASS_UNIFORM(spv3_sun) PASS_UNIFORM(spv3_sun_color));
static const char reflections_source[] = PASS_SOURCE(PASS_TEXTURE(0, color_texture) PASS_TEXTURE(2, depth_texture),
	PASS_UNIFORM(spv3_post_b) PASS_UNIFORM(spv3_post_d));
static const char brightness_source[] = PASS_SOURCE(PASS_TEXTURE(0, color_texture) PASS_TEXTURE(1, luma_texture),
	PASS_UNIFORM(spv3_extra_b));

static VkShaderModule fragment_make(const char *declarations, const char *body, const char *what)
{
	char source[32768];

	if (strlen(declarations) + strlen(body) >= sizeof(source))
		return VK_NULL_HANDLE;
	strcpy(source, declarations);
	strcat(source, body);
	return host_vk_shader_module(source, 1, what);
}

static VkSampler sampler_make(uint32_t filter, uint32_t address)
{
	struct vk_sampler_state state;

	memset(&state, 0, sizeof(state));
	state.min_filter = state.mag_filter = filter;
	state.address[0] = state.address[1] = state.address[2] = address;
	return host_vk_sampler_get(&state);
}

/* a set's layout of textures, then a uniform block if it has one and textures after it (extra), and the pipelines' of it */
static int layouts_make(uint32_t textures, int uniforms, uint32_t extra, uint32_t constants, VkDescriptorSetLayout *set,
	VkPipelineLayout *layout)
{
	VkDescriptorSetLayoutBinding bindings[SPV3_COMPOSITE_TEXTURES + 2];
	VkDescriptorSetLayoutCreateInfo set_info = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	VkPushConstantRange range;
	VkPipelineLayoutCreateInfo info = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	uint32_t index, count = textures + (uniforms ? 1 : 0) + extra;

	memset(bindings, 0, sizeof(bindings));
	for (index = 0; index < count; index++)
	{
		bindings[index].binding = index;
		bindings[index].descriptorType = index < textures || (uniforms && index > textures) ?
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
		bindings[index].descriptorCount = 1;
		bindings[index].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	}
	set_info.bindingCount = count;
	set_info.pBindings = bindings;
	if (!HOST_VK_CHECK(vkCreateDescriptorSetLayout(B.device, &set_info, NULL, set)))
		return 0;
	range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	range.offset = 0;
	range.size = constants;
	info.setLayoutCount = 1;
	info.pSetLayouts = set;
	info.pushConstantRangeCount = constants ? 1 : 0;
	info.pPushConstantRanges = &range;
	return HOST_VK_CHECK(vkCreatePipelineLayout(B.device, &info, NULL, layout));
}

/* what every pipeline is made of; 0 if it cannot be made (said once) */
static int parts_make(void)
{
	int which, shaders = 1;

	if (spv3.made)
		return 1;
	if (spv3.failed)
		return 0;
	spv3.failed = 1;
	spv3.vertex = host_vk_shader_module(vertex_source, 0, "SPV3 passes' vertex shader");
	for (which = 0; which < NUMBER_OF_PIPELINES; which++)
	{
		const char *declarations = overlay_source, *body = spv3_visor_body;

		switch (which)
		{
		case SPV3_OVERLAY_BOOT: body = spv3_ctn_body; break;
		case PIPELINE_COMPOSITE: declarations = composite_source; body = spv3_composite_body; break;
		case PIPELINE_BRIGHT: declarations = bloom_source; body = spv3_bright_body; break;
		case PIPELINE_BLUR: declarations = bloom_source; body = spv3_blur_body; break;
		case PIPELINE_OCCLUSION: declarations = occlusion_source; body = spv3_mxao_body; break;
		case PIPELINE_OCCLUSION_BLUR: declarations = occlusion_blur_source; body = spv3_ao_blur_body; break;
		case PIPELINE_SHAFTS: declarations = shafts_source; body = spv3_volumetric_body; break;
		case PIPELINE_REFLECTIONS: declarations = reflections_source; body = spv3_ssr_body; break;
		case PIPELINE_BRIGHTNESS: declarations = brightness_source; body = spv3_luma_body; break;
		default: break;
		}
		/* (the visor's kinds of overlay differ in their blending alone) */
		if (which > 0 && which < SPV3_OVERLAY_BOOT)
			spv3.fragments[which] = spv3.fragments[0];
		else
			spv3.fragments[which] = fragment_make(declarations, body, "an SPV3 pass's fragment shader");
		if (!spv3.fragments[which])
			shaders = 0;
	}
	/* (VkSamplerAddressMode: 0 repeat, 2 clamp to edge) */
	spv3.linear = sampler_make(1, 2);
	spv3.nearest = sampler_make(0, 2);
	spv3.repeat = sampler_make(1, 0);
	if (!spv3.vertex || !shaders || !spv3.linear || !spv3.nearest || !spv3.repeat ||
		!layouts_make(SPV3_COMPOSITE_TEXTURES, 1, 1, 0, &spv3.composite_set, &spv3.composite_layout) ||
		!layouts_make(PASS_TEXTURES, 0, 0, sizeof(struct spv3_pass_constants), &spv3.pass_set, &spv3.pass_layout))
	{
		host_logf(HOST_LOG_ERROR, "vk: SPV3's post-processing cannot be made; its maps are drawn without it");
		return 0;
	}
	spv3.made = 1;
	spv3.failed = 0;
	return 1;
}

static VkPipeline pipeline_make(int which, uint32_t samples)
{
	VkPipelineShaderStageCreateInfo stages[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
		{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
	VkPipelineVertexInputStateCreateInfo vertex_input = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	VkPipelineInputAssemblyStateCreateInfo assembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
	VkPipelineViewportStateCreateInfo viewport = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	VkPipelineRasterizationStateCreateInfo raster = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	VkPipelineMultisampleStateCreateInfo multisample = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	VkPipelineDepthStencilStateCreateInfo depth_stencil = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
	VkFormat format = which == PIPELINE_BRIGHTNESS ? BRIGHTNESS_FORMAT : B.color_format;
	VkPipelineColorBlendAttachmentState attachment;
	VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	VkDynamicState dynamic_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dynamic = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	VkPipelineRenderingCreateInfo rendering = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
	VkGraphicsPipelineCreateInfo info = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
	VkPipeline pipeline;

	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = spv3.vertex;
	stages[0].pName = "main";
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = spv3.fragments[which];
	stages[1].pName = "main";
	assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	viewport.viewportCount = 1;
	viewport.scissorCount = 1;
	raster.polygonMode = VK_POLYGON_MODE_FILL;
	raster.cullMode = VK_CULL_MODE_NONE;
	raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	raster.lineWidth = 1.0f;
	multisample.rasterizationSamples = which > PIPELINE_COMPOSITE ? VK_SAMPLE_COUNT_1_BIT :
		(VkSampleCountFlagBits)samples;
	memset(&attachment, 0, sizeof(attachment));
	attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
	if (which > PIPELINE_COMPOSITE)
		attachment.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
	if (which < NUMBER_OF_SPV3_OVERLAYS)
	{
		int by_alpha = which == SPV3_OVERLAY_BLENDED || which == SPV3_OVERLAY_ADDED;

		attachment.blendEnable = VK_TRUE;
		attachment.srcColorBlendFactor = by_alpha ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
		attachment.dstColorBlendFactor = which == SPV3_OVERLAY_BLENDED ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA :
			VK_BLEND_FACTOR_ONE;
		attachment.colorBlendOp = VK_BLEND_OP_ADD;
		attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
		attachment.alphaBlendOp = VK_BLEND_OP_ADD;
	}
	blend.attachmentCount = 1;
	blend.pAttachments = &attachment;
	dynamic.dynamicStateCount = 2;
	dynamic.pDynamicStates = dynamic_states;
	rendering.colorAttachmentCount = 1;
	rendering.pColorAttachmentFormats = &format;
	info.pNext = &rendering;
	info.stageCount = 2;
	info.pStages = stages;
	info.pVertexInputState = &vertex_input;
	info.pInputAssemblyState = &assembly;
	info.pViewportState = &viewport;
	info.pRasterizationState = &raster;
	info.pMultisampleState = &multisample;
	info.pDepthStencilState = &depth_stencil;
	info.pColorBlendState = &blend;
	info.pDynamicState = &dynamic;
	info.layout = which == PIPELINE_COMPOSITE ? spv3.composite_layout : spv3.pass_layout;
	info.basePipelineIndex = -1;
	/* (a driver without dynamic rendering: a render pass of the renderings' formats and samples, host_vk_passes.c) */
	info.renderPass = host_vk_pass_for_pipeline(&rendering, multisample.rasterizationSamples, 1);
	if (info.renderPass)
		info.pNext = rendering.pNext;
	if (!HOST_VK_CHECK(vkCreateGraphicsPipelines(B.device, B.pipeline_cache, 1, &info, NULL, &pipeline)))
		return VK_NULL_HANDLE;
	return pipeline;
}

/* the pipelines for a target of samples a pixel, all made the first time one is wanted (as the level starts, with the visor,
rather than at the first VISR); NULL if they cannot be */
static const VkPipeline *pipelines_get(uint32_t samples)
{
	int slot = samples >= 8 ? 3 : samples >= 4 ? 2 : samples >= 2 ? 1 : 0, which;

	if (!parts_make() || spv3.pipelines_failed[slot])
		return NULL;
	if (spv3.pipelines[slot][0])
		return spv3.pipelines[slot];
	for (which = NUMBER_OF_PIPELINES - 1; which >= 0; which--)
	{
		if (!(spv3.pipelines[slot][which] = pipeline_make(which, samples)))
		{
			spv3.pipelines_failed[slot] = 1;
			host_logf(HOST_LOG_ERROR, "vk: SPV3's post-processing has no pipelines for %u samples a pixel; it is not drawn",
				(unsigned)samples);
			return NULL;
		}
	}
	host_logf(HOST_LOG_INFO, "vk: SPV3's post-processing is ready (%u samples a pixel)", (unsigned)samples);
	return spv3.pipelines[slot];
}

/* the view of a guest's 2D image, or VK_NULL_HANDLE */
static VkImageView image_view(uint32_t id)
{
	const struct host_vk_image *image = id ? host_vk_image_get(id) : NULL;

	return image && image->kind == VK_IMAGE_2D ? image->view : VK_NULL_HANDLE;
}

/* a set of the passes' layout: two textures, and the depth buffer's view or VK_NULL_HANDLE; VK_NULL_HANDLE if there is no
room for it */
static VkDescriptorSet pass_set_make(VkImageView first, VkImageView second, VkImageView depth)
{
	VkDescriptorImageInfo images[PASS_TEXTURES];
	VkWriteDescriptorSet writes[PASS_TEXTURES];
	VkDescriptorSet set = host_vk_set_allocate(&B.frames[B.frame], spv3.pass_set);
	uint32_t index;

	if (!set)
		return VK_NULL_HANDLE;
	memset(writes, 0, sizeof(writes));
	for (index = 0; index < PASS_TEXTURES; index++)
	{
		images[index].sampler = index == 2 && depth ? spv3.nearest : spv3.linear;
		images[index].imageView = index == 2 && depth ? depth : index == 1 ? second : first;
		images[index].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		writes[index].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[index].dstSet = set;
		writes[index].dstBinding = index;
		writes[index].descriptorCount = 1;
		writes[index].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[index].pImageInfo = &images[index];
	}
	vkUpdateDescriptorSets(B.device, PASS_TEXTURES, writes, 0, NULL);
	return set;
}

/* ---------- the passes before the composite */

static void pass_image_release(struct pass_image *image)
{
	if (image->view)
	{
		host_vk_pass_view_forget(image->view);
		vkDestroyImageView(B.device, image->view, NULL);
	}
	if (image->image)
		vkDestroyImage(B.device, image->image, NULL);
	if (image->memory)
		vkFreeMemory(B.device, image->memory, NULL);
	memset(image, 0, sizeof(*image));
}

static int pass_image_create(struct pass_image *image, uint32_t width, uint32_t height, VkFormat format)
{
	VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	VkImageViewCreateInfo view = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	VkMemoryRequirements requirements;
	VkMemoryAllocateInfo allocation = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };

	info.imageType = VK_IMAGE_TYPE_2D;
	info.format = format;
	info.extent.width = width;
	info.extent.height = height;
	info.extent.depth = 1;
	info.mipLevels = 1;
	info.arrayLayers = 1;
	info.samples = VK_SAMPLE_COUNT_1_BIT;
	info.tiling = VK_IMAGE_TILING_OPTIMAL;
	info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (!HOST_VK_CHECK(vkCreateImage(B.device, &info, NULL, &image->image)))
		return 0;
	vkGetImageMemoryRequirements(B.device, image->image, &requirements);
	allocation.allocationSize = requirements.size;
	allocation.memoryTypeIndex = host_vk_memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	if (allocation.memoryTypeIndex == UINT32_MAX ||
		!HOST_VK_CHECK(vkAllocateMemory(B.device, &allocation, NULL, &image->memory)) ||
		!HOST_VK_CHECK(vkBindImageMemory(B.device, image->image, image->memory, 0)))
		return 0;
	view.image = image->image;
	view.viewType = VK_IMAGE_VIEW_TYPE_2D;
	view.format = format;
	view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	view.subresourceRange.levelCount = 1;
	view.subresourceRange.layerCount = 1;
	if (!HOST_VK_CHECK(vkCreateImageView(B.device, &view, NULL, &image->view)))
		return 0;
	host_vk_pass_view_note(image->view, format, VK_SAMPLE_COUNT_1_BIT);
	image->layout = VK_IMAGE_LAYOUT_UNDEFINED;
	image->width = width;
	image->height = height;
	return 1;
}

/* an image of the passes', made the first time it is wanted; NULL if it cannot be (said once, until the size changes) */
static struct pass_image *pass_image_get(int index)
{
	struct pass_image *image = &spv3.images[index];
	int half = index < IMAGE_BRIGHTNESS;

	if (image->view)
		return image;
	if (spv3.images_failed[index])
		return NULL;
	if (pass_image_create(image, half ? spv3.half_width : 1, half ? spv3.half_height : 1,
		half ? B.color_format : BRIGHTNESS_FORMAT))
		return image;
	pass_image_release(image);
	spv3.images_failed[index] = 1;
	host_logf(HOST_LOG_ERROR, "vk: no image %d for SPV3's post-processing; what it is for is not drawn", index);
	return NULL;
}

/* the size of the half-size images, half a target's; those of another are let go */
static void half_fit(uint32_t width, uint32_t height)
{
	int index;

	width = (width + 1) / 2;
	height = (height + 1) / 2;
	if (spv3.half_width == width && spv3.half_height == height)
		return;
	/* (a new size comes with a new screen: what used the old images has only to finish) */
	if (spv3.half_width)
		HOST_VK_CHECK(vkDeviceWaitIdle(B.device));
	for (index = 0; index < IMAGE_BRIGHTNESS; index++)
	{
		pass_image_release(&spv3.images[index]);
		spv3.images_failed[index] = 0;
	}
	spv3.half_width = width;
	spv3.half_height = height;
}

static void pass_image_transition(VkCommandBuffer cmd, struct pass_image *image, VkImageLayout layout)
{
	VkImageMemoryBarrier barrier = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
	VkPipelineStageFlags source_stage, destination_stage;

	host_vk_barrier_scope(image->layout, layout, &source_stage, &barrier.srcAccessMask, &destination_stage,
		&barrier.dstAccessMask);
	barrier.oldLayout = image->layout;
	barrier.newLayout = layout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image->image;
	barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	barrier.subresourceRange.levelCount = 1;
	barrier.subresourceRange.layerCount = 1;
	vkCmdPipelineBarrier(cmd, source_stage, destination_stage, 0, 0, NULL, 0, NULL, 1, &barrier);
	image->layout = layout;
}

/* a pass into an image over area, readable afterwards, its constants' metrics put here; 0 if it was not drawn. Outside a
rendering */
static int pass_draw(VkCommandBuffer cmd, VkPipeline pipeline, struct pass_image *into, const VkRect2D *area,
	struct spv3_pass_constants *constants, VkImageView first, VkImageView second, VkImageView depth)
{
	VkRenderingAttachmentInfo color = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
	VkRenderingInfo info = { VK_STRUCTURE_TYPE_RENDERING_INFO };
	VkDescriptorSet set = pass_set_make(first, second, depth);
	VkViewport viewport;

	if (!set)
		return 0;
	constants->metrics[0] = 1.0f / (float)into->width;
	constants->metrics[1] = 1.0f / (float)into->height;
	constants->metrics[2] = (float)into->width;
	constants->metrics[3] = (float)into->height;
	pass_image_transition(cmd, into, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	color.imageView = into->view;
	color.imageLayout = into->layout;
	/* (what is read of it is what this draws) */
	color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	info.renderArea.extent.width = into->width;
	info.renderArea.extent.height = into->height;
	info.layerCount = 1;
	info.colorAttachmentCount = 1;
	info.pColorAttachments = &color;
	host_vk_profile_rendering_begin(cmd, "SPV3 passes");
	host_vk_cmd_begin_rendering(cmd, &info);
	viewport.x = (float)area->offset.x;
	viewport.y = (float)area->offset.y;
	viewport.width = (float)area->extent.width;
	viewport.height = (float)area->extent.height;
	viewport.minDepth = 0.0f;
	viewport.maxDepth = 1.0f;
	vkCmdSetViewport(cmd, 0, 1, &viewport);
	vkCmdSetScissor(cmd, 0, 1, area);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, spv3.pass_layout, 0, 1, &set, 0, NULL);
	vkCmdPushConstants(cmd, spv3.pass_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(*constants), constants);
	vkCmdDraw(cmd, 3, 1, 0, 0);
	host_vk_cmd_end_rendering(cmd);
	host_vk_profile_rendering_end(cmd);
	pass_image_transition(cmd, into, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	return 1;
}

/* what the composite reads: each a view, or VK_NULL_HANDLE where it is not asked for or cannot be had */
struct composite_views
{
	VkImageView view, depth, bloom, occlusion, shafts, reflections, brightness;
	/* the depth buffer's stencil (VISR's classes) */
	VkImageView stencil;
};

/* the view's brightness, one texel a window that follows it from frame to frame (adaptive HDR's) */
static VkImageView brightness_draw(VkCommandBuffer cmd, VkPipeline pipeline, const struct spv3_post *post,
	const float bounds[4], VkImageView view)
{
	static const VkRect2D area = { { 0, 0 }, { 1, 1 } };
	uint32_t window = post->window < SPV3_WINDOWS ? post->window : 0;
	int next = !spv3.brightness_latest[window];
	struct pass_image *into = pass_image_get(IMAGE_BRIGHTNESS + (int)window * 2 + next);
	struct pass_image *last = &spv3.images[IMAGE_BRIGHTNESS + (int)window * 2 + !next];
	struct spv3_pass_constants constants;

	if (!into)
		return VK_NULL_HANDLE;
	memset(&constants, 0, sizeof(constants));
	memcpy(constants.bounds, bounds, sizeof(constants.bounds));
	constants.a[2] = post->extra_b[2];
	constants.a[3] = spv3.brightness_kept[window] ? 1.0f : 0.0f;
	if (!pass_draw(cmd, pipeline, into, &area, &constants, view, spv3.brightness_kept[window] ? last->view : view,
		VK_NULL_HANDLE))
		return VK_NULL_HANDLE;
	spv3.brightness_latest[window] = next;
	spv3.brightness_kept[window] = 1;
	return into->view;
}

/* everything the composite asks for, made from the view's copy and its depth buffer (readable already). As xgpu_post.c's
xgpu_post_spv3. Outside a rendering */
static void passes_draw(VkCommandBuffer cmd, const VkPipeline *pipelines, const struct spv3_post *post,
	uint32_t width, uint32_t height, const VkRect2D *view, const float bounds[4], struct composite_views *views)
{
	int shafts = (post->flags & SPV3_FLAG_SHAFTS) != 0;
	int bloom = shafts || post->post_a[0] > 0.001f || post->post_a[1] > 0.001f || post->post_a[2] > 0.001f;
	struct spv3_pass_constants constants;
	struct pass_image *into, *between;
	VkRect2D area;
	float half_bounds[4], deep[4];
	uint32_t window, x1, y1;

	if (spv3.resets != post->resets)
	{
		memset(spv3.brightness_kept, 0, sizeof(spv3.brightness_kept));
		spv3.resets = post->resets;
	}
	if (post->flags & SPV3_FLAG_BRIGHTNESS)
		views->brightness = brightness_draw(cmd, pipelines[PIPELINE_BRIGHTNESS], post, bounds, views->view);
	else
	{
		window = post->window < SPV3_WINDOWS ? post->window : 0;
		spv3.brightness_kept[window] = 0;
	}

	half_fit(width, height);
	area.offset.x = view->offset.x / 2;
	area.offset.y = view->offset.y / 2;
	x1 = ((uint32_t)view->offset.x + view->extent.width + 1) / 2;
	y1 = ((uint32_t)view->offset.y + view->extent.height + 1) / 2;
	area.extent.width = x1 - (uint32_t)area.offset.x;
	area.extent.height = y1 - (uint32_t)area.offset.y;
	half_bounds[0] = ((float)area.offset.x + 0.5f) / (float)spv3.half_width;
	half_bounds[1] = ((float)area.offset.y + 0.5f) / (float)spv3.half_height;
	half_bounds[2] = ((float)x1 - 0.5f) / (float)spv3.half_width;
	half_bounds[3] = ((float)y1 - 0.5f) / (float)spv3.half_height;
	/* (near, far, reversed, whether there is depth) */
	memcpy(deep, post->post_b, sizeof(deep));
	deep[3] = views->depth ? 1.0f : 0.0f;

	if (bloom && (into = pass_image_get(IMAGE_BLOOM)) != NULL && (between = pass_image_get(IMAGE_BLOOM_ACROSS)) != NULL)
	{
		int drawn;

		memset(&constants, 0, sizeof(constants));
		memcpy(constants.bounds, bounds, sizeof(constants.bounds));
		constants.a[0] = post->post_c[3];
		drawn = pass_draw(cmd, pipelines[PIPELINE_BRIGHT], into, &area, &constants, views->view, views->view, VK_NULL_HANDLE);
		memcpy(constants.bounds, half_bounds, sizeof(constants.bounds));
		constants.a[0] = 1.0f;
		drawn = drawn && pass_draw(cmd, pipelines[PIPELINE_BLUR], between, &area, &constants, into->view, into->view,
			VK_NULL_HANDLE);
		constants.a[0] = 0.0f;
		constants.a[1] = 1.0f;
		drawn = drawn && pass_draw(cmd, pipelines[PIPELINE_BLUR], into, &area, &constants, between->view, between->view,
			VK_NULL_HANDLE);
		if (drawn)
			views->bloom = into->view;
	}
	if (views->depth && (post->flags & SPV3_FLAGS_OCCLUSION) && (into = pass_image_get(IMAGE_OCCLUSION)) != NULL &&
		(between = pass_image_get(IMAGE_OCCLUSION_RAW)) != NULL)
	{
		memset(&constants, 0, sizeof(constants));
		memcpy(constants.bounds, bounds, sizeof(constants.bounds));
		memcpy(constants.a, deep, sizeof(constants.a));
		constants.a[3] = (float)(post->flags & SPV3_FLAGS_OCCLUSION);
		if (pass_draw(cmd, pipelines[PIPELINE_OCCLUSION], between, &area, &constants, views->view, views->view, views->depth))
		{
			memcpy(constants.bounds, half_bounds, sizeof(constants.bounds));
			if (pass_draw(cmd, pipelines[PIPELINE_OCCLUSION_BLUR], into, &area, &constants, between->view, between->view,
				VK_NULL_HANDLE))
				views->occlusion = into->view;
		}
	}
	if (shafts && (into = pass_image_get(IMAGE_SHAFTS)) != NULL)
	{
		memset(&constants, 0, sizeof(constants));
		memcpy(constants.bounds, bounds, sizeof(constants.bounds));
		memcpy(constants.a, deep, sizeof(constants.a));
		memcpy(constants.b, post->sun, sizeof(constants.b));
		memcpy(constants.c, post->sun_color, sizeof(constants.c));
		if (pass_draw(cmd, pipelines[PIPELINE_SHAFTS], into, &area, &constants, views->view,
			views->bloom ? views->bloom : views->view, views->depth))
			views->shafts = into->view;
	}
	if (views->depth && (post->flags & SPV3_FLAG_REFLECTIONS) && (into = pass_image_get(IMAGE_REFLECTIONS)) != NULL)
	{
		memset(&constants, 0, sizeof(constants));
		memcpy(constants.bounds, bounds, sizeof(constants.bounds));
		memcpy(constants.a, deep, sizeof(constants.a));
		memcpy(constants.b, post->post_d, sizeof(constants.b));
		if (pass_draw(cmd, pipelines[PIPELINE_REFLECTIONS], into, &area, &constants, views->view, views->view, views->depth))
			views->reflections = into->view;
	}
}

/* ---------- the composite and the overlays */

/* the composite's set; VK_NULL_HANDLE if there is no room for it */
static VkDescriptorSet composite_set_make(const struct spv3_post *post, const float metrics[4],
	const float bounds[4], const struct composite_views *views)
{
	struct spv3_composite_uniforms uniforms;
	VkDescriptorImageInfo images[SPV3_COMPOSITE_TEXTURES], stencil;
	VkDescriptorBufferInfo block;
	VkWriteDescriptorSet writes[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
	VkImageView noise = image_view(post->noise), dirt = image_view(post->dirt);
	VkDescriptorSet set;
	uint32_t index, flags = post->flags;
	unsigned char *place;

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
	place = host_vk_data_place(sizeof(uniforms), &block.buffer, &block.offset);
	set = place ? host_vk_set_allocate(&B.frames[B.frame], spv3.composite_set) : VK_NULL_HANDLE;
	if (!set)
		return VK_NULL_HANDLE;
	memcpy(place, &uniforms, sizeof(uniforms));
	block.range = sizeof(uniforms);
	for (index = 0; index < SPV3_COMPOSITE_TEXTURES; index++)
	{
		images[index].sampler = spv3.linear;
		images[index].imageView = views->view;
		images[index].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}
	if (views->depth)
	{
		images[SPV3_TEXTURE_DEPTH].sampler = spv3.nearest;
		images[SPV3_TEXTURE_DEPTH].imageView = views->depth;
	}
	if (views->bloom)
		images[SPV3_TEXTURE_BLOOM].imageView = views->bloom;
	if (views->occlusion)
		images[SPV3_TEXTURE_OCCLUSION].imageView = views->occlusion;
	if (views->shafts)
		images[SPV3_TEXTURE_SHAFTS].imageView = views->shafts;
	if (views->reflections)
		images[SPV3_TEXTURE_REFLECTIONS].imageView = views->reflections;
	if (views->brightness)
		images[SPV3_TEXTURE_BRIGHTNESS].imageView = views->brightness;
	if (dirt)
		images[SPV3_TEXTURE_DIRT].imageView = dirt;
	if (noise)
	{
		images[SPV3_TEXTURE_NOISE].sampler = spv3.repeat;
		images[SPV3_TEXTURE_NOISE].imageView = noise;
	}
	writes[0].dstSet = set;
	writes[0].dstBinding = SPV3_TEXTURE_COLOR;
	writes[0].descriptorCount = 1;
	writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	writes[1].dstSet = set;
	writes[1].dstBinding = COMPOSITE_UNIFORMS;
	writes[1].descriptorCount = 1;
	writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	writes[1].pBufferInfo = &block;
	for (index = 0; index < SPV3_COMPOSITE_TEXTURES; index++)
	{
		writes[0].dstBinding = index;
		writes[0].pImageInfo = &images[index];
		vkUpdateDescriptorSets(B.device, index ? 1 : 2, writes, 0, NULL);
	}
	/* (without the stencil, the view's copy, which the shader then does not read) */
	stencil.sampler = spv3.nearest;
	stencil.imageView = views->stencil ? views->stencil : views->view;
	stencil.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	writes[0].dstBinding = COMPOSITE_STENCIL;
	writes[0].pImageInfo = &stencil;
	vkUpdateDescriptorSets(B.device, 1, writes, 0, NULL);
	return set;
}

/* an edge of an overlay (0 to 1 across the view's length pixels from low), as a pixel of the target */
static int32_t overlay_edge(float at, int32_t low, int32_t length, int up)
{
	float pixel = up ? ceilf(at * (float)length) + 1.0f : floorf(at * (float)length) - 1.0f;

	if (!(pixel > 0.0f))
		return low;
	return low + (pixel < (float)length ? (int32_t)pixel : length);
}

static void overlay_draw(VkCommandBuffer cmd, const VkPipeline *pipelines, const struct spv3_overlay *overlay,
	const float metrics[4], const float bounds[4], const VkRect2D *view)
{
	struct spv3_pass_constants constants;
	VkImageView first, second;
	VkDescriptorSet set;
	VkRect2D scissor = *view;

	if (overlay->kind >= NUMBER_OF_SPV3_OVERLAYS)
		return;
	first = image_view(overlay->images[0]);
	second = overlay->kind == SPV3_OVERLAY_BOOT ? image_view(overlay->images[1]) : first;
	if (!first || !second)
		return;
	if (overlay->kind != SPV3_OVERLAY_BOOT)
	{
		/* (only the pixels it can be on are shaded) */
		int32_t x0 = overlay_edge(overlay->rect[0] + overlay->fx[0], view->offset.x, (int32_t)view->extent.width, 0);
		int32_t y0 = overlay_edge(overlay->rect[1] + overlay->fx[1], view->offset.y, (int32_t)view->extent.height, 0);
		int32_t x1 = overlay_edge(overlay->rect[2] + overlay->fx[0], view->offset.x, (int32_t)view->extent.width, 1);
		int32_t y1 = overlay_edge(overlay->rect[3] + overlay->fx[1], view->offset.y, (int32_t)view->extent.height, 1);

		if (x0 >= x1 || y0 >= y1)
			return;
		scissor.offset.x = x0;
		scissor.offset.y = y0;
		scissor.extent.width = (uint32_t)(x1 - x0);
		scissor.extent.height = (uint32_t)(y1 - y0);
	}
	set = pass_set_make(first, second, VK_NULL_HANDLE);
	if (!set)
		return;
	memcpy(constants.metrics, metrics, sizeof(constants.metrics));
	memcpy(constants.bounds, bounds, sizeof(constants.bounds));
	memcpy(constants.a, overlay->rect, sizeof(constants.a));
	memcpy(constants.b, overlay->tint, sizeof(constants.b));
	memcpy(constants.c, overlay->fx, sizeof(constants.c));
	vkCmdSetScissor(cmd, 0, 1, &scissor);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[overlay->kind]);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, spv3.pass_layout, 0, 1, &set, 0, NULL);
	vkCmdPushConstants(cmd, spv3.pass_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
	vkCmdDraw(cmd, 3, 1, 0, 0);
}

void host_vk_spv3_post_command(const struct vk_command_spv3_post *command)
{
	const struct spv3_post *post = &command->post;
	struct host_vk_target *target, *depth_target = NULL;
	const VkPipeline *pipelines;
	VkCommandBuffer cmd;
	VkRenderingAttachmentInfo color;
	VkRenderingInfo info = { VK_STRUCTURE_TYPE_RENDERING_INFO };
	struct composite_views views;
	VkDescriptorSet set = VK_NULL_HANDLE;
	VkViewport viewport;
	VkRect2D view;
	float metrics[4], bounds[4];
	int64_t x0, y0, x1, y1;
	uint32_t index, width, height;

	if (command->target.kind != VK_SURFACE_COLOR)
		return;
	target = host_vk_target_get(&command->target);
	if (!target)
	{
		static int said;

		if (!said)
			host_logf(HOST_LOG_ERROR, "vk: SPV3's post-processing has no target at %08x (%ux%u); it is not drawn",
				(unsigned)command->target.data, (unsigned)command->target.pixel_width, (unsigned)command->target.pixel_height);
		said = 1;
		return;
	}
	width = target->key.pixel_width;
	height = target->key.pixel_height;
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
	pipelines = pipelines_get(target->samples && target->multisample_image ? target->samples : 1);
	if (!pipelines)
		return;
	view.offset.x = (int32_t)x0;
	view.offset.y = (int32_t)y0;
	view.extent.width = (uint32_t)(x1 - x0);
	view.extent.height = (uint32_t)(y1 - y0);
	metrics[0] = 1.0f / (float)width;
	metrics[1] = 1.0f / (float)height;
	metrics[2] = (float)width;
	metrics[3] = (float)height;
	/* the rectangle's outermost texel centres (split screen: no texel of the next window is read) */
	bounds[0] = ((float)x0 + 0.5f) / (float)width;
	bounds[1] = ((float)y0 + 0.5f) / (float)height;
	bounds[2] = ((float)x1 - 0.5f) / (float)width;
	bounds[3] = ((float)y1 - 0.5f) / (float)height;

	/* what the passes read, made readable between renderings */
	host_vk_rendering_end();
	host_vk_textures_flush();
	if (post->composite)
	{
		memset(&views, 0, sizeof(views));
		views.view = host_vk_post_copy(target, view.offset.x, view.offset.y, view.extent.width, view.extent.height);
		if (views.view && command->depth.kind == VK_SURFACE_DEPTH && (post->flags & (SPV3_FLAG_DEPTH | SPV3_FLAG_CLASSES)))
			depth_target = host_vk_target_get(&command->depth);
		if (depth_target && depth_target->key.pixel_width == width && depth_target->key.pixel_height == height)
		{
			if (post->flags & SPV3_FLAG_DEPTH)
				views.depth = host_vk_target_depth_view(depth_target);
			if (post->flags & SPV3_FLAG_CLASSES)
				views.stencil = host_vk_target_stencil_view(depth_target);
		}
		cmd = host_vk_frame_command();
		if (views.depth || views.stencil)
			host_vk_target_transition(cmd, depth_target, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		if (views.view)
		{
			passes_draw(cmd, pipelines, post, width, height, &view, bounds, &views);
			set = composite_set_make(post, metrics, bounds, &views);
		}
	}
	cmd = host_vk_frame_command();

	host_vk_target_attach(cmd, target, &color);
	info.renderArea.extent.width = width;
	info.renderArea.extent.height = height;
	info.layerCount = 1;
	info.colorAttachmentCount = 1;
	info.pColorAttachments = &color;
	host_vk_profile_rendering_begin(cmd, "SPV3 post-processing");
	host_vk_cmd_begin_rendering(cmd, &info);
	viewport.x = (float)x0;
	viewport.y = (float)y0;
	viewport.width = (float)view.extent.width;
	viewport.height = (float)view.extent.height;
	viewport.minDepth = 0.0f;
	viewport.maxDepth = 1.0f;
	vkCmdSetViewport(cmd, 0, 1, &viewport);
	if (set)
	{
		vkCmdSetScissor(cmd, 0, 1, &view);
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[PIPELINE_COMPOSITE]);
		vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, spv3.composite_layout, 0, 1, &set, 0, NULL);
		vkCmdDraw(cmd, 3, 1, 0, 0);
	}
	for (index = 0; index < post->overlay_count && index < SPV3_OVERLAYS; index++)
		overlay_draw(cmd, pipelines, &post->overlays[index], metrics, bounds, &view);
	host_vk_cmd_end_rendering(cmd);
	host_vk_profile_rendering_end(cmd);
}
