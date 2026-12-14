/*
HOST_VK_SPV3.C

SPV3's post-processing in the Vulkan renderer: VK_COMMAND_SPV3_POST (port/android/guest/vk_commands.h), over the rectangle of
a window's 3D view in a colour target, before the HUD and the menus are drawn over it, as port/linux/src/xgpu_post.c's
xgpu_post_spv3 draws it for the OpenGL renderers, with the same shaders (port/linux/include/spv3_post_glsl.h).

The composite (VISR, thermal, reflex and sprint, the colour modes, sharpening, grain, and, where the view's depth can be
sampled, VISR's outlines, depth of field and motion blur) reads the view from a copy of it (host_vk_post_copy). What needs
passes of its own before it - bloom and what is made of it, ambient occlusion, reflections, light shafts, adaptive HDR - is
not drawn here: the guest asks for none of them, and their textures are the view's copy, which the shader then does not read.
The overlays (the visor's layers, the armor ability's icon, the boot-up) are blended onto the view, each where it is.

Only colour is written: the game keeps values of its own in destination alpha.
*/

#include "host.h"
#include "host_vk.h"
#include "../../linux/include/spv3_post_glsl.h"

#include <math.h>
#include <string.h>

#define B host_vkb

/* the composite's textures, by binding (xgpu_post.c's units) */
enum
{
	TEXTURE_COLOR = 0,
	TEXTURE_DEPTH = 3,
	TEXTURE_NOISE = 8,
	COMPOSITE_TEXTURES = 9,
	COMPOSITE_UNIFORMS = COMPOSITE_TEXTURES /* (the uniforms' binding) */
};

/* the pipelines: one for each kind of overlay, and the composite's */
enum
{
	PIPELINE_COMPOSITE = NUMBER_OF_VK_SPV3_OVERLAYS,
	NUMBER_OF_PIPELINES
};

/* the composite's uniforms, as std140 lays them out */
struct composite_uniforms
{
	float metrics[4], bounds[4];
	float params[4], extra[4], extra_b[4], post_a[4], post_b[4], post_c[4], post_d[4];
	float prev_clip[16];
};

/* an overlay's push constants */
struct overlay_constants
{
	float metrics[4], bounds[4];
	float rect[4], tint[4], fx[4];
};

static struct
{
	int made, failed;
	VkShaderModule vertex, composite, visor, boot;
	VkDescriptorSetLayout composite_set, overlay_set;
	VkPipelineLayout composite_layout, overlay_layout;
	VkSampler linear, nearest, repeat;
	/* by the samples a pixel of what they draw into: 1, 2, 4, 8 */
	VkPipeline pipelines[4][NUMBER_OF_PIPELINES];
	int pipelines_failed[4];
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
	"layout(location = 0) out vec4 result;\n";

static const char overlay_source[] =
	"#version 450\n"
	"layout(set = 0, binding = 0) uniform sampler2D color_texture;\n"
	"layout(set = 0, binding = 1) uniform sampler2D bloom_texture;\n"
	"layout(push_constant) uniform overlay_constants\n"
	"{\n"
	"\tvec4 metrics;\n"
	"\tvec4 bounds;\n"
	"\tvec4 spv3_visor_rect;\n"
	"\tvec4 spv3_visor_tint;\n"
	"\tvec4 spv3_visor_fx;\n"
	"};\n"
	"layout(location = 0) out vec4 result;\n";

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

/* a set's layout of textures, then a uniform block if it has one, and the pipelines' of it */
static int layouts_make(uint32_t textures, int uniforms, uint32_t constants, VkDescriptorSetLayout *set, VkPipelineLayout *layout)
{
	VkDescriptorSetLayoutBinding bindings[COMPOSITE_TEXTURES + 1];
	VkDescriptorSetLayoutCreateInfo set_info = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	VkPushConstantRange range;
	VkPipelineLayoutCreateInfo info = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	uint32_t index, count = textures + (uniforms ? 1 : 0);

	memset(bindings, 0, sizeof(bindings));
	for (index = 0; index < count; index++)
	{
		bindings[index].binding = index;
		bindings[index].descriptorType = index < textures ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER :
			VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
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
	if (spv3.made)
		return 1;
	if (spv3.failed)
		return 0;
	spv3.failed = 1;
	spv3.vertex = host_vk_shader_module(vertex_source, 0, "SPV3 passes' vertex shader");
	spv3.composite = fragment_make(composite_source, spv3_composite_body, "SPV3 composite's fragment shader");
	spv3.visor = fragment_make(overlay_source, spv3_visor_body, "SPV3 visor's fragment shader");
	spv3.boot = fragment_make(overlay_source, spv3_ctn_body, "SPV3 boot-up's fragment shader");
	/* (VkSamplerAddressMode: 0 repeat, 2 clamp to edge) */
	spv3.linear = sampler_make(1, 2);
	spv3.nearest = sampler_make(0, 2);
	spv3.repeat = sampler_make(1, 0);
	if (!spv3.vertex || !spv3.composite || !spv3.visor || !spv3.boot || !spv3.linear || !spv3.nearest || !spv3.repeat ||
		!layouts_make(COMPOSITE_TEXTURES, 1, 0, &spv3.composite_set, &spv3.composite_layout) ||
		!layouts_make(2, 0, sizeof(struct overlay_constants), &spv3.overlay_set, &spv3.overlay_layout))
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
	stages[1].module = which == PIPELINE_COMPOSITE ? spv3.composite : which == VK_SPV3_OVERLAY_BOOT ? spv3.boot : spv3.visor;
	stages[1].pName = "main";
	assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	viewport.viewportCount = 1;
	viewport.scissorCount = 1;
	raster.polygonMode = VK_POLYGON_MODE_FILL;
	raster.cullMode = VK_CULL_MODE_NONE;
	raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	raster.lineWidth = 1.0f;
	multisample.rasterizationSamples = (VkSampleCountFlagBits)samples;
	memset(&attachment, 0, sizeof(attachment));
	attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
	if (which != PIPELINE_COMPOSITE)
	{
		int by_alpha = which == VK_SPV3_OVERLAY_BLENDED || which == VK_SPV3_OVERLAY_ADDED;

		attachment.blendEnable = VK_TRUE;
		attachment.srcColorBlendFactor = by_alpha ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
		attachment.dstColorBlendFactor = which == VK_SPV3_OVERLAY_BLENDED ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA :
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
	rendering.pColorAttachmentFormats = &B.color_format;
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
	info.layout = which == PIPELINE_COMPOSITE ? spv3.composite_layout : spv3.overlay_layout;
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

/* the composite's set; VK_NULL_HANDLE if there is no room for it */
static VkDescriptorSet composite_set_make(const struct vk_command_spv3_post *command, const float metrics[4],
	const float bounds[4], VkImageView view, VkImageView depth)
{
	struct composite_uniforms uniforms;
	VkDescriptorImageInfo images[COMPOSITE_TEXTURES];
	VkDescriptorBufferInfo block;
	VkWriteDescriptorSet writes[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
	VkImageView noise = image_view(command->noise);
	VkDescriptorSet set;
	uint32_t index, flags = command->flags;
	unsigned char *place;

	if (!depth)
		flags &= ~(uint32_t)(VK_SPV3_FLAG_DEPTH | VK_SPV3_FLAG_PREVIOUS_CAMERA);
	memcpy(uniforms.metrics, metrics, sizeof(uniforms.metrics));
	memcpy(uniforms.bounds, bounds, sizeof(uniforms.bounds));
	memcpy(uniforms.params, command->params, sizeof(uniforms.params));
	memcpy(uniforms.extra, command->extra, sizeof(uniforms.extra));
	memcpy(uniforms.extra_b, command->extra_b, sizeof(uniforms.extra_b));
	memcpy(uniforms.post_a, command->post_a, sizeof(uniforms.post_a));
	memcpy(uniforms.post_b, command->post_b, sizeof(uniforms.post_b));
	memcpy(uniforms.post_c, command->post_c, sizeof(uniforms.post_c));
	memcpy(uniforms.post_d, command->post_d, sizeof(uniforms.post_d));
	memcpy(uniforms.prev_clip, command->prev_clip, sizeof(uniforms.prev_clip));
	uniforms.post_b[3] = (float)flags;
	place = host_vk_data_place(sizeof(uniforms), &block.buffer, &block.offset);
	set = place ? host_vk_set_allocate(&B.frames[B.frame], spv3.composite_set) : VK_NULL_HANDLE;
	if (!set)
		return VK_NULL_HANDLE;
	memcpy(place, &uniforms, sizeof(uniforms));
	block.range = sizeof(uniforms);
	for (index = 0; index < COMPOSITE_TEXTURES; index++)
	{
		images[index].sampler = spv3.linear;
		images[index].imageView = view;
		images[index].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}
	if (depth)
	{
		images[TEXTURE_DEPTH].sampler = spv3.nearest;
		images[TEXTURE_DEPTH].imageView = depth;
	}
	if (noise)
	{
		images[TEXTURE_NOISE].sampler = spv3.repeat;
		images[TEXTURE_NOISE].imageView = noise;
	}
	writes[0].dstSet = set;
	writes[0].dstBinding = TEXTURE_COLOR;
	writes[0].descriptorCount = 1;
	writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	writes[1].dstSet = set;
	writes[1].dstBinding = COMPOSITE_UNIFORMS;
	writes[1].descriptorCount = 1;
	writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	writes[1].pBufferInfo = &block;
	for (index = 0; index < COMPOSITE_TEXTURES; index++)
	{
		writes[0].dstBinding = index;
		writes[0].pImageInfo = &images[index];
		vkUpdateDescriptorSets(B.device, index ? 1 : 2, writes, 0, NULL);
	}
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

static void overlay_draw(VkCommandBuffer cmd, const VkPipeline *pipelines, const struct vk_spv3_overlay *overlay,
	const float metrics[4], const float bounds[4], const VkRect2D *view)
{
	struct overlay_constants constants;
	VkDescriptorImageInfo images[2];
	VkWriteDescriptorSet writes[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
	VkDescriptorSet set;
	VkRect2D scissor = *view;
	int index;

	if (overlay->kind >= NUMBER_OF_VK_SPV3_OVERLAYS)
		return;
	images[0].imageView = image_view(overlay->images[0]);
	images[1].imageView = overlay->kind == VK_SPV3_OVERLAY_BOOT ? image_view(overlay->images[1]) : images[0].imageView;
	if (!images[0].imageView || !images[1].imageView)
		return;
	if (overlay->kind != VK_SPV3_OVERLAY_BOOT)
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
	set = host_vk_set_allocate(&B.frames[B.frame], spv3.overlay_set);
	if (!set)
		return;
	for (index = 0; index < 2; index++)
	{
		images[index].sampler = spv3.linear;
		images[index].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		writes[index].dstSet = set;
		writes[index].dstBinding = (uint32_t)index;
		writes[index].descriptorCount = 1;
		writes[index].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[index].pImageInfo = &images[index];
	}
	vkUpdateDescriptorSets(B.device, 2, writes, 0, NULL);
	memcpy(constants.metrics, metrics, sizeof(constants.metrics));
	memcpy(constants.bounds, bounds, sizeof(constants.bounds));
	memcpy(constants.rect, overlay->rect, sizeof(constants.rect));
	memcpy(constants.tint, overlay->tint, sizeof(constants.tint));
	memcpy(constants.fx, overlay->fx, sizeof(constants.fx));
	vkCmdSetScissor(cmd, 0, 1, &scissor);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[overlay->kind]);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, spv3.overlay_layout, 0, 1, &set, 0, NULL);
	vkCmdPushConstants(cmd, spv3.overlay_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
	vkCmdDraw(cmd, 3, 1, 0, 0);
}

void host_vk_spv3_post_command(const struct vk_command_spv3_post *command)
{
	struct host_vk_target *target, *depth_target = NULL;
	const VkPipeline *pipelines;
	VkCommandBuffer cmd;
	VkRenderingAttachmentInfo color;
	VkRenderingInfo info = { VK_STRUCTURE_TYPE_RENDERING_INFO };
	VkImageView copy = VK_NULL_HANDLE, depth = VK_NULL_HANDLE;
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
		return;
	width = target->key.pixel_width;
	height = target->key.pixel_height;
	x0 = command->rectangle[0];
	y0 = command->rectangle[1];
	x1 = x0 + command->rectangle[2];
	y1 = y0 + command->rectangle[3];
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
	if (command->composite)
	{
		copy = host_vk_post_copy(target, view.offset.x, view.offset.y, view.extent.width, view.extent.height);
		if (copy && command->depth.kind == VK_SURFACE_DEPTH && (command->flags & VK_SPV3_FLAG_DEPTH))
			depth_target = host_vk_target_get(&command->depth);
		if (depth_target && depth_target->key.pixel_width == width && depth_target->key.pixel_height == height)
			depth = host_vk_target_depth_view(depth_target);
		if (copy)
			set = composite_set_make(command, metrics, bounds, copy, depth);
	}
	cmd = host_vk_frame_command();
	if (set && depth)
		host_vk_target_transition(cmd, depth_target, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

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
	for (index = 0; index < command->overlay_count && index < VK_SPV3_OVERLAYS; index++)
		overlay_draw(cmd, pipelines, &command->overlays[index], metrics, bounds, &view);
	host_vk_cmd_end_rendering(cmd);
	host_vk_profile_rendering_end(cmd);
}
