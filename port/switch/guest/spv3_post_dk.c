/*
SPV3_POST_DK.C

SPV3's post-processing for the deko3d renderer, as d3d8_vk.c's halo_screen_spv3_postprocess is for the Vulkan one: what the
game asks for a window's 3D view (render.c, before the HUD and the menus are drawn over it) goes to the host in one command
(DK_COMMAND_SPV3_POST, dk_commands.h), which draws it (port/switch/host/host_dk_spv3.inl).

The fragment shaders are the other renderers' (port/linux/include/spv3_post_glsl.h) with UAM's declarations: every uniform in
a block, every texture at an explicit binding. They are compiled as the game's own are, in the background by the host's
shader service, and kept on the card by the hash of their text: the first time a console plays an SPV3 map each effect
appears when its shader is ready, after that at once.
*/

#include "xgpu.h"
#include "dk_commands.h"
#include "dk_shaders.h"
#include "dk_textures.h"
#include "spv3_post_glsl.h"
#include "spv3_post_fill.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

uint32_t host_dk_shader_find(uint32_t stage, uint64_t hash, uint32_t state_out);
void host_dk_shader_compile(uint32_t stage, uint64_t hash, uint32_t glsl, uint32_t glsl_size, uint32_t priority);
void platform_log(const char *format, ...);

extern BOOL xgpu_reversed_depth;

/* ---------- the shaders */

/* one triangle over the whole viewport */
static const char vertex_source[] =
	"#version 460\n"
	"void main()\n"
	"{\n"
	"\tgl_Position = vec4(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0, 0.0, 1.0);\n"
	"}\n";

/* a fragment shader's textures by binding, and its uniforms after metrics and bounds (the block has no instance name: its
members are the names the shaders' bodies use). struct spv3_pass_constants, or the composite's struct
spv3_composite_uniforms */
#define SOURCE(textures, uniforms) \
	"#version 460\n" \
	textures \
	"layout(std140, binding = 0) uniform pass_constants\n" \
	"{\n" \
	"\tvec4 metrics;\n" \
	"\tvec4 bounds;\n" \
	uniforms \
	"};\n" \
	"layout(location = 0) out vec4 result;\n"
#define TEXTURE(binding, name) "layout(binding = " #binding ") uniform sampler2D " #name ";\n"
#define UNIFORM(name) "\tvec4 " #name ";\n"

static const char visor_source[] = SOURCE(TEXTURE(0, color_texture),
	UNIFORM(spv3_visor_rect) UNIFORM(spv3_visor_tint) UNIFORM(spv3_visor_fx));
static const char boot_source[] = SOURCE(TEXTURE(0, color_texture) TEXTURE(1, bloom_texture),
	UNIFORM(spv3_visor_rect) UNIFORM(spv3_visor_tint) UNIFORM(spv3_visor_fx));
static const char composite_source[] = SOURCE(TEXTURE(0, color_texture) TEXTURE(1, bloom_texture) TEXTURE(2, ao_texture)
	TEXTURE(3, depth_texture) TEXTURE(4, vol_texture) TEXTURE(5, ssr_texture) TEXTURE(6, luma_texture)
	TEXTURE(7, dirt_texture) TEXTURE(8, noise_texture),
	UNIFORM(spv3_params) UNIFORM(spv3_extra) UNIFORM(spv3_extra_b) UNIFORM(spv3_post_a) UNIFORM(spv3_post_b)
	UNIFORM(spv3_post_c) UNIFORM(spv3_post_d) "\tmat4 spv3_prev_clip;\n")
	/* (the depth buffer's stencil, VISR's classes in its bits 4 and 5: host_dk_spv3.inl binds it after the composite's
	textures) */
	"layout(binding = 9) uniform usampler2D class_texture;\n"
	"int visr_class_at(vec2 uv)\n"
	"{\n"
	"\tivec2 size = textureSize(class_texture, 0);\n"
	"\treturn int((texelFetch(class_texture, clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1), 0).r >> 4) & 3u);\n"
	"}\n";
/* (the bright pass and the bloom's blur) */
static const char bloom_source[] = SOURCE(TEXTURE(0, color_texture), UNIFORM(spv3_post_a));
static const char occlusion_source[] = SOURCE(TEXTURE(2, depth_texture), UNIFORM(spv3_post_b));
static const char occlusion_blur_source[] = SOURCE(TEXTURE(0, ao_texture), "");
static const char shafts_source[] = SOURCE(TEXTURE(0, color_texture) TEXTURE(1, bloom_texture) TEXTURE(2, depth_texture),
	UNIFORM(spv3_post_b) UNIFORM(spv3_sun) UNIFORM(spv3_sun_color));
static const char reflections_source[] = SOURCE(TEXTURE(0, color_texture) TEXTURE(2, depth_texture),
	UNIFORM(spv3_post_b) UNIFORM(spv3_post_d));
static const char brightness_source[] = SOURCE(TEXTURE(0, color_texture) TEXTURE(1, luma_texture), UNIFORM(spv3_extra_b));

/* (DK_SPV3_*'s order) */
static const struct
{
	const char *declarations, *body;
} sources[NUMBER_OF_DK_SPV3_SHADERS] =
{
	{ vertex_source, "" },
	{ visor_source, spv3_visor_body },
	{ boot_source, spv3_ctn_body },
	{ composite_source, spv3_composite_body },
	{ bloom_source, spv3_bright_body },
	{ bloom_source, spv3_blur_body },
	{ occlusion_source, spv3_mxao_body },
	{ occlusion_blur_source, spv3_ao_blur_body },
	{ shafts_source, spv3_volumetric_body },
	{ reflections_source, spv3_ssr_body },
	{ brightness_source, spv3_luma_body },
};

/* a compile that failed is asked for again this many times in all (the card may have refused the file) */
#define SHADER_TRIES 3

static struct
{
	uint64_t hash;
	uint32_t handle;
	int tries;
} shaders[NUMBER_OF_DK_SPV3_SHADERS];
static int shaders_said;

/* the shaders' handles, 0 for those not ready; those the host has never seen are handed to it to compile */
static void shaders_get(uint32_t handles[NUMBER_OF_DK_SPV3_SHADERS])
{
	int index, ready = 0;

	for (index = 0; index < NUMBER_OF_DK_SPV3_SHADERS; index++)
	{
		uint32_t stage = index == DK_SPV3_VERTEX ? DK_SHADER_STAGE_VERTEX : DK_SHADER_STAGE_PIXEL, state = 0;
		size_t declarations, body;
		char *glsl;

		if (!shaders[index].handle && shaders[index].tries <= SHADER_TRIES)
		{
			declarations = strlen(sources[index].declarations);
			body = strlen(sources[index].body);
			if (!shaders[index].hash)
				shaders[index].hash = dk_shader_hash_mix(dk_shader_hash_mix(dk_shader_hash_init(),
					sources[index].declarations, declarations), sources[index].body, body);
			shaders[index].handle = host_dk_shader_find(stage, shaders[index].hash, (uint32_t)(uintptr_t)&state);
			if (!shaders[index].handle && !state)
			{
				if (shaders[index].tries++ == SHADER_TRIES)
					platform_log("deko3d: SPV3's post-processing shader %d cannot be had; what it draws is left out", index);
				else if ((glsl = malloc(declarations + body + 1)) != NULL)
				{
					memcpy(glsl, sources[index].declarations, declarations);
					memcpy(glsl + declarations, sources[index].body, body + 1);
					/* (the host copies the text) */
					host_dk_shader_compile(stage, shaders[index].hash, (uint32_t)(uintptr_t)glsl,
						(uint32_t)(declarations + body), DK_SHADER_PRIORITY_DRAW);
					free(glsl);
				}
			}
		}
		handles[index] = shaders[index].handle;
		ready += handles[index] != 0;
	}
	if (ready == NUMBER_OF_DK_SPV3_SHADERS && !shaders_said)
	{
		shaders_said = 1;
		platform_log("deko3d: SPV3's post-processing has all its shaders");
	}
}

/* ---------- what the game asks for */

void halo_screen_spv3_postprocess_reset(void)
{
	spv3_post_forget();
}

/* the image of a bitmap of the visor's, by its texture header, or 0 (its texels may be sent: no command is open) */
static uint32_t image_get(const void *header)
{
	struct xgpu_texture_description description;
	int kind = 0;
	uint32_t id = header ? dk_texture_get((const DWORD *)header, NULL, &kind, &description) : 0;

	return kind == DK_TEXTURE_2D ? id : 0;
}

void halo_screen_spv3_postprocess(short x0, short y0, short x1, short y1, const struct xgpu_spv3_post_params *params)
{
	static struct dk_command_spv3_post post;
	const short rectangle[4] = { x0, y0, x1, y1 };
	struct dk_command_spv3_post *command;
	struct timespec now;
	long pixels[4];

	if (!params || !dk_screen_surfaces(rectangle, &post.target, &post.depth, pixels))
		return;
	clock_gettime(CLOCK_MONOTONIC, &now);
	if (!spv3_post_fill(&post.post, params, pixels[0], pixels[1], pixels[2], pixels[3],
		(float)(now.tv_sec % 3600) + (float)now.tv_nsec * 1e-9f, xgpu_reversed_depth, post.depth.kind == DK_SURFACE_DEPTH,
		image_get))
		return;
	if (!(post.post.flags & (SPV3_FLAG_DEPTH | SPV3_FLAG_CLASSES)))
		memset(&post.depth, 0, sizeof(post.depth));
	shaders_get(post.shaders);
	if (!post.shaders[DK_SPV3_VERTEX])
		return;
	command = dk_stream_command(DK_COMMAND_SPV3_POST, sizeof(*command));
	post.header = command->header;
	*command = post;
}
