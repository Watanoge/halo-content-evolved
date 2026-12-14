/*
XGPU_POST.C

The post-process passes of display.anti_aliasing (xgpu.h): FXAA and SMAA,
run on a render target in place, over the rectangle of a window's 3D view.
Each pass draws one triangle covering the rectangle (its corners from
gl_VertexID, with no vertex data) and finds its texels from gl_FragCoord: a
target's rows are the picture's from the top, as the passes' own textures'
are, so no coordinate is turned over. The target's pixels are copied first,
so that no pass reads what it writes, and only colour is written back: the
game keeps values of its own in destination alpha. The programs are built
when the setting is chosen (xgpu_post_prepare), not in the middle of a frame.

FXAA is written here, after Timothy Lottes' description: the direction of an
edge from the luma around a pixel, the edge's ends found by stepping along
it, and the pixel blended across it by where it lies between them, or by how
much it stands out from its neighbours. SMAA is port/third_party/smaa's,
compiled as GLSL at its HIGH preset: edges from luma, blending weights from
its lookup textures, then the blend. Android has FXAA only (d3d8_gl.c's
anti_aliasing_values).

display.hdr's passes are here too: the tone mapping of a window's 3D view in
the GL_RGBA16F back buffer, in place as the anti-aliasing is (and before
it), and the presentation of that back buffer into the window, which a blit
from a floating-point target would not make linear for an HDR display (nor,
on OpenGL ES, convert at all). The game's values are gamma encoded (the Xbox
sent them to the television as they were): the tone mapping takes them to
linear light (a power of 2.2), scales them by the exposure, brings what is
past white into the display's range with its curve, and encodes them again.
The default curve, "gt7", is Polyphony Digital's GT7 tone mapping operator
(port/third_party/gt7_tone_mapping, MIT licensed), in GLSL here.

The HDR calibration screen's patterns are drawn here too, into
display.hdr_output's window after the back buffer: rectangles and rings of
one colour each, in scRGB, which may be far brighter than the menus' white.
*/

#include "xgpu.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef HALO_GLES
#include "zlib_prefixed.h"

/* port/third_party/smaa, embedded by tools/embed_assets.py: the shader's
text (ending in a NUL), and the lookup textures' bytes compressed with
zlib; each size 0 where the build had no such file */
extern const unsigned int xgpu_smaa_shader[];
extern const unsigned long xgpu_smaa_shader_size;
extern const unsigned int xgpu_smaa_area_texture[];
extern const unsigned long xgpu_smaa_area_texture_size;
extern const unsigned int xgpu_smaa_search_texture[];
extern const unsigned long xgpu_smaa_search_texture_size;
#endif

enum
{
	_post_program_fxaa,
	_post_program_smaa_edges,
	_post_program_smaa_weights,
	_post_program_smaa_blend,
	_post_program_tone_map,
	_post_program_present,
	_post_program_fill,
	_post_program_shadow_blur,
	_post_program_spv3_bright,
	_post_program_spv3_luma,
	_post_program_spv3_blur,
	_post_program_spv3_mxao,
	_post_program_spv3_ao_blur,
	_post_program_spv3_volumetric,
	_post_program_spv3_ssr,
	_post_program_spv3,
	_post_program_spv3_visor,
	_post_program_spv3_ctn,
	_post_program_bloom_downsample,
	_post_program_bloom_extract,
	_post_program_bloom_blur,
	_post_program_bloom_composite,
	_post_program_hdr_bloom_scene,
	_post_program_hdr_bloom_extract,
	_post_program_hdr_bloom_tone_map,
	NUMBER_OF_POST_PROGRAMS
};

/* the sets of programs that build or fail together (post.failed) */
enum
{
	_post_set_fxaa,
	_post_set_smaa,
	_post_set_hdr,
	_post_set_fill,
	_post_set_shadow_blur,
	_post_set_spv3,
	_post_set_bloom,
	_post_set_hdr_bloom,
	NUMBER_OF_POST_SETS
};

enum
{
	_bloom_scene,
	_bloom_highlights,
	_bloom_near_scratch,
	_bloom_wide,
	_bloom_wide_scratch,
	NUMBER_OF_BLOOM_TARGETS
};

static struct
{
	GLuint vertex_shader;
	GLuint programs[NUMBER_OF_POST_PROGRAMS];
	/* each program's metrics uniform, FXAA's bounds, the tone mapping's
	settings, the presentation's rectangle and scale, and the fill's colour
	and ring */
	GLint metrics[NUMBER_OF_POST_PROGRAMS];
	GLint bounds;
	GLint tone, rectangle, scale;
	GLint fill_color, fill_ring;
	/* the shadow blur's direction and scale (xgpu_post_shadow_blur) */
	GLint shadow_blur;
	/* OpenSauce/SPV3 post-process uniforms & intermediate targets */
	GLint spv3_bounds[NUMBER_OF_POST_PROGRAMS];
	GLint spv3_params[NUMBER_OF_POST_PROGRAMS];
	GLint spv3_extra[NUMBER_OF_POST_PROGRAMS];
	GLint spv3_post_a[NUMBER_OF_POST_PROGRAMS];
	GLint spv3_post_b[NUMBER_OF_POST_PROGRAMS];
	GLint spv3_post_c[NUMBER_OF_POST_PROGRAMS];
	GLint spv3_post_d[NUMBER_OF_POST_PROGRAMS];
	GLint spv3_sun[NUMBER_OF_POST_PROGRAMS];
	GLint spv3_sun_color[NUMBER_OF_POST_PROGRAMS];
	GLint spv3_extra_b[NUMBER_OF_POST_PROGRAMS];
	GLint spv3_prev_clip[NUMBER_OF_POST_PROGRAMS];
	GLint spv3_visor_rect;
	GLint spv3_visor_tint;
	GLint spv3_visor_fx;
	GLint spv3_ctn_rect;
	GLint spv3_ctn_tint;
	unsigned long spv3_half_width, spv3_half_height;
	GLenum spv3_half_format;
	GLuint spv3_half_a, spv3_half_b, spv3_ao_a, spv3_ao_b, spv3_vol, spv3_ssr;
	GLuint spv3_half_a_fbo, spv3_half_b_fbo, spv3_ao_a_fbo, spv3_ao_b_fbo, spv3_vol_fbo, spv3_ssr_fbo;
	GLenum spv3_luma_format;
	GLuint spv3_luma_a[4], spv3_luma_b[4], spv3_luma_a_fbo[4], spv3_luma_b_fbo[4];
	int spv3_luma_index[4];
	BOOL spv3_luma_valid[4];
	float spv3_prev_time_sec[4];
	GLuint spv3_depth_sampler;
	GLuint spv3_repeat_sampler;
	/* each set's programs or textures could not be made */
	BOOL failed[NUMBER_OF_POST_SETS];
	/* the size of the textures below, and color's internal format */
	unsigned long width, height;
	GLenum color_format;
	/* the target's pixels before the pass, and SMAA's edges and blending
	weights */
	GLuint color, edges, weights;
	GLuint color_framebuffer, edges_framebuffer, weights_framebuffer;
	/* SMAA's lookup textures */
	GLuint area, search;
	/* the shadow blur's: a texture after the first pass, for each scale
(1, 2, 4, 8: by its log2), its framebuffer, and its width; a sampler, linear
and black past the map's edges, as the game's blur reads */
	GLuint shadow_textures[4], shadow_framebuffers[4];
	unsigned long shadow_widths[4];
	GLuint shadow_sampler;
	GLuint bloom_textures[NUMBER_OF_BLOOM_TARGETS], bloom_framebuffers[NUMBER_OF_BLOOM_TARGETS];
	GLint bloom_sigma, bloom_view, bloom_tone;
	GLenum bloom_format;
	GLsizei bloom_width, bloom_height;
	/* linear and clamped, as FXAA and SMAA sample */
	GLuint sampler;
	/* no attributes: the triangle comes from gl_VertexID */
	GLuint vertex_array;
} post;

/* ---------- programs */

static void shader_header(struct xgpu_text *text)
{
#ifdef HALO_GLES
	xgpu_text_append(text,
		"#version %s\n"
		"precision highp float;\n"
		"precision highp int;\n"
		"precision highp sampler2D;\n",
		xgpu_capabilities.shading_language);
#else
	xgpu_text_append(text, "#version 450 core\n");
#endif
}

/* one triangle over the whole viewport */
static const char vertex_source[] =
	"void main()\n"
	"{\n"
	"\tgl_Position = vec4(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0, 0.0, 1.0);\n"
	"}\n";

static const char fxaa_source[] =
	"uniform sampler2D color_texture;\n"
	"/* 1 / width, 1 / height, width, height */\n"
	"uniform vec4 metrics;\n"
	"/* the rectangle's outermost texel centres, as texture coordinates */\n"
	"uniform vec4 bounds;\n"
	"out vec4 result;\n"
	"\n"
	"const float EDGE_THRESHOLD = 0.125;\n"
	"const float EDGE_THRESHOLD_MINIMUM = 0.0312;\n"
	"const float SUBPIXEL_QUALITY = 0.75;\n"
	"const int STEPS = 12;\n"
	"const float STEP_LENGTHS[12] = float[12](1.0, 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0);\n"
	"\n"
	"vec3 color_at(vec2 position)\n"
	"{\n"
	"\treturn textureLod(color_texture, clamp(position, bounds.xy, bounds.zw), 0.0).rgb;\n"
	"}\n"
	"\n"
	"float luma_at(vec2 position)\n"
	"{\n"
	"\treturn dot(color_at(position), vec3(0.299, 0.587, 0.114));\n"
	"}\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 position = gl_FragCoord.xy * metrics.xy;\n"
	"\tfloat luma = luma_at(position);\n"
	"\tfloat up = luma_at(position + vec2(0.0, -metrics.y));\n"
	"\tfloat down = luma_at(position + vec2(0.0, metrics.y));\n"
	"\tfloat left = luma_at(position + vec2(-metrics.x, 0.0));\n"
	"\tfloat right = luma_at(position + vec2(metrics.x, 0.0));\n"
	"\tfloat highest = max(luma, max(max(up, down), max(left, right)));\n"
	"\tfloat range = highest - min(luma, min(min(up, down), min(left, right)));\n"
	"\n"
	"\t/* no edge: the target has the pixel already */\n"
	"\tif (range < max(EDGE_THRESHOLD_MINIMUM, highest * EDGE_THRESHOLD))\n"
	"\t\tdiscard;\n"
	"\tfloat up_left = luma_at(position + vec2(-metrics.x, -metrics.y));\n"
	"\tfloat up_right = luma_at(position + vec2(metrics.x, -metrics.y));\n"
	"\tfloat down_left = luma_at(position + vec2(-metrics.x, metrics.y));\n"
	"\tfloat down_right = luma_at(position + vec2(metrics.x, metrics.y));\n"
	"\n"
	"\t/* how much the pixel stands out from its neighbourhood (a feature\n"
	"\tthinner than a pixel) */\n"
	"\tfloat average = (2.0 * (up + down + left + right) + up_left + up_right + down_left + down_right) / 12.0;\n"
	"\tfloat subpixel = smoothstep(0.0, 1.0, clamp(abs(average - luma) / range, 0.0, 1.0));\n"
	"\tsubpixel = subpixel * subpixel * SUBPIXEL_QUALITY;\n"
	"\n"
	"\t/* an edge along the rows where the luma changes more from row to row\n"
	"\tthan from column to column; across it, the side it changes more to */\n"
	"\tbool horizontal = abs(up_left + down_left - 2.0 * left) + 2.0 * abs(up + down - 2.0 * luma) +\n"
	"\t\tabs(up_right + down_right - 2.0 * right) >=\n"
	"\t\tabs(up_left + up_right - 2.0 * up) + 2.0 * abs(left + right - 2.0 * luma) +\n"
	"\t\tabs(down_left + down_right - 2.0 * down);\n"
	"\tfloat before = horizontal ? up : left;\n"
	"\tfloat after = horizontal ? down : right;\n"
	"\tbool before_steeper = abs(before - luma) >= abs(after - luma);\n"
	"\tfloat gradient = 0.25 * max(abs(before - luma), abs(after - luma));\n"
	"\tfloat edge_luma = 0.5 * ((before_steeper ? before : after) + luma);\n"
	"\tvec2 across = (horizontal ? vec2(0.0, metrics.y) : vec2(metrics.x, 0.0)) * (before_steeper ? -1.0 : 1.0);\n"
	"\tvec2 along = horizontal ? vec2(metrics.x, 0.0) : vec2(0.0, metrics.y);\n"
	"\n"
	"\t/* along the edge, half a pixel across, to where its luma ends either way */\n"
	"\tvec2 end_before = position + 0.5 * across - along;\n"
	"\tvec2 end_after = position + 0.5 * across + along;\n"
	"\tfloat luma_before = luma_at(end_before) - edge_luma;\n"
	"\tfloat luma_after = luma_at(end_after) - edge_luma;\n"
	"\tbool reached_before = abs(luma_before) >= gradient;\n"
	"\tbool reached_after = abs(luma_after) >= gradient;\n"
	"\tfor (int index = 1; index < STEPS && !(reached_before && reached_after); index++)\n"
	"\t{\n"
	"\t\tif (!reached_before)\n"
	"\t\t{\n"
	"\t\t\tend_before -= along * STEP_LENGTHS[index];\n"
	"\t\t\tluma_before = luma_at(end_before) - edge_luma;\n"
	"\t\t\treached_before = abs(luma_before) >= gradient;\n"
	"\t\t}\n"
	"\t\tif (!reached_after)\n"
	"\t\t{\n"
	"\t\t\tend_after += along * STEP_LENGTHS[index];\n"
	"\t\t\tluma_after = luma_at(end_after) - edge_luma;\n"
	"\t\t\treached_after = abs(luma_after) >= gradient;\n"
	"\t\t}\n"
	"\t}\n"
	"\n"
	"\t/* blended across the edge the more, the nearer the pixel is to an end;\n"
	"\tonly where the luma at that end changes the way the pixel's does */\n"
	"\tfloat distance_before = horizontal ? position.x - end_before.x : position.y - end_before.y;\n"
	"\tfloat distance_after = horizontal ? end_after.x - position.x : end_after.y - position.y;\n"
	"\tfloat pixel_offset = 0.5 - min(distance_before, distance_after) / (distance_before + distance_after);\n"
	"\tbool varies = ((distance_before < distance_after ? luma_before : luma_after) < 0.0) != (luma < edge_luma);\n"
	"\tresult = vec4(color_at(position + max(varies ? pixel_offset : 0.0, subpixel) * across), 1.0);\n"
	"}\n";

/* display.hdr's tone mapping. "neutral" leaves the picture as it is drawn
up to KNEE of the peak and rolls off only what is brighter, by the largest
channel (so that a colour keeps its hue and saturation), along an extended
Reinhard curve that meets the line below it at the same slope and reaches
the peak at WHITE times it. "aces" is Krzysztof Narkowicz's fit of the ACES
filmic curve (more contrast; white itself comes out at 0.8), "reinhard" the
extended Reinhard curve on luminance (softer, and darker throughout).
"gt7" is Gran Turismo 7's (the default): the colour in Rec.2020 at its
brightness in nits (1.0 at paper white, from display.hdr_paper_white or
Windows'), each channel along GT7's curve to the display's peak, blended
with that curve's brightness at the colour's own hue in ICtCp, whose chroma
fades out as the colour nears the peak: the brightest light goes to white,
as film and the eye take it, and as the Xbox's 8 bits clipped it, in place
of staying saturated. Without an HDR display, as GT7's SDR: 250 nits white,
1.0 at it. */
/* HDR bloom is added in linear scene light. Exposure, the display peak and
the selected tone curve then apply to the lamp and its halo together. */
static const char hdr_bloom_composite[] =
	"uniform sampler2D near_texture, wide_texture;\n"
	"uniform float bloom_gain;\n"
	"uniform vec4 bloom_view;\n"
	"vec3 add_bloom(vec3 scene) {\n"
	"    vec2 p = (gl_FragCoord.xy - bloom_view.xy) * 0.25;\n"
	"    vec2 near_uv = clamp(p, vec2(0.5), bloom_view.zw - 0.5) / vec2(textureSize(near_texture, 0));\n"
	"    vec2 wide_uv = clamp(p * 0.25, vec2(0.5), ceil(bloom_view.zw * 0.25) - 0.5) / vec2(textureSize(wide_texture, 0));\n"
	"    vec3 glow = mix(texture(near_texture, near_uv).rgb, texture(wide_texture, wide_uv).rgb, 0.75);\n"
	"    float room = 1.0 - smoothstep(0.015, 0.45, brightness(scene));\n"
	"    return scene + bloom_gain * room * glow;\n"
	"}\n";

static const char tone_map_source[] =
	"uniform sampler2D color_texture;\n"
	"/* the curve (xgpu.h), the exposure, the peak, and with an HDR display\n"
	"GT7's unit (100 nits) in paper whites */\n"
	"uniform vec4 tone;\n"
	"out vec4 result;\n"
	"\n"
	"const float GAMMA = 2.2;\n"
	"const float KNEE = 0.8;\n"
	"const float WHITE = 8.0;\n"
	"\n"
	"float extended_reinhard(float value, float white)\n"
	"{\n"
	"\treturn value * (1.0 + value / (white * white)) / (1.0 + value);\n"
	"}\n"
	"\n"
	"/* GT7's tone mapping (port/third_party/gt7_tone_mapping, MIT, Polyphony\n"
	"Digital): linear Rec.2020, 1.0 = 100 nits */\n"
	"const float PQ_M1 = 0.1593017578125;\n"
	"const float PQ_M2 = 78.84375;\n"
	"const float PQ_C1 = 0.8359375;\n"
	"const float PQ_C2 = 18.8515625;\n"
	"const float PQ_C3 = 18.6875;\n"
	"\n"
	"float pq_encode(float value)\n"
	"{\n"
	"\tfloat y = pow(max(value, 0.0) / 100.0, PQ_M1);\n"
	"\n"
	"\treturn exp2(PQ_M2 * (log2(PQ_C1 + PQ_C2 * y) - log2(1.0 + PQ_C3 * y)));\n"
	"}\n"
	"\n"
	"float pq_decode(float signal)\n"
	"{\n"
	"\tfloat p = pow(clamp(signal, 0.0, 1.0), 1.0 / PQ_M2);\n"
	"\n"
	"\treturn pow(max(p - PQ_C1, 0.0) / (PQ_C2 - PQ_C3 * p), 1.0 / PQ_M1) * 100.0;\n"
	"}\n"
	"\n"
	"vec3 rgb_to_ictcp(vec3 rgb)\n"
	"{\n"
	"\tvec3 lms = vec3(dot(rgb, vec3(1688.0, 2146.0, 262.0)), dot(rgb, vec3(683.0, 2951.0, 462.0)),\n"
	"\t\tdot(rgb, vec3(99.0, 309.0, 3688.0))) / 4096.0;\n"
	"\tvec3 pq = vec3(pq_encode(lms.x), pq_encode(lms.y), pq_encode(lms.z));\n"
	"\n"
	"\treturn vec3(dot(pq, vec3(2048.0, 2048.0, 0.0)), dot(pq, vec3(6610.0, -13613.0, 7003.0)),\n"
	"\t\tdot(pq, vec3(17933.0, -17390.0, -543.0))) / 4096.0;\n"
	"}\n"
	"\n"
	"vec3 ictcp_to_rgb(vec3 ictcp)\n"
	"{\n"
	"\tvec3 pq = vec3(dot(ictcp, vec3(1.0, 0.00860904, 0.11103)), dot(ictcp, vec3(1.0, -0.00860904, -0.11103)),\n"
	"\t\tdot(ictcp, vec3(1.0, 0.560031, -0.320627)));\n"
	"\tvec3 lms = vec3(pq_decode(pq.x), pq_decode(pq.y), pq_decode(pq.z));\n"
	"\n"
	"\treturn max(vec3(dot(lms, vec3(3.43661, -2.50645, 0.0698454)), dot(lms, vec3(-0.79133, 1.9836, -0.192271)),\n"
	"\t\tdot(lms, vec3(-0.0259499, -0.0989137, 1.12486))), vec3(0.0));\n"
	"}\n"
	"\n"
	"/* GT Tone Mapping's curve, with a convergent shoulder, to peak */\n"
	"float gt_curve(float x, float peak)\n"
	"{\n"
	"\tconst float ALPHA = 0.25, MID_POINT = 0.538, LINEAR_SECTION = 0.444, TOE_STRENGTH = 1.280;\n"
	"\tfloat k = (LINEAR_SECTION - 1.0) / (ALPHA - 1.0);\n"
	"\n"
	"\tif (x < 0.0)\n"
	"\t\treturn 0.0;\n"
	"\tif (x < LINEAR_SECTION * peak)\n"
	"\t{\n"
	"\t\tfloat linear_weight = smoothstep(0.0, MID_POINT, x);\n"
	"\n"
	"\t\treturn (1.0 - linear_weight) * MID_POINT * pow(x / MID_POINT, TOE_STRENGTH) + linear_weight * x;\n"
	"\t}\n"
	"\treturn peak * (LINEAR_SECTION + k) - peak * k * exp(LINEAR_SECTION / k) * exp(-x / (k * peak));\n"
	"}\n"
	"\n"
	"/* each channel along the curve, blended with the curve's luminance at the\n"
	"colour's hue, whose chroma fades as the colour nears the target */\n"
	"vec3 gt7(vec3 rgb, float target)\n"
	"{\n"
	"\tvec3 ucs = rgb_to_ictcp(rgb);\n"
	"\tvec3 skewed = vec3(gt_curve(rgb.r, target), gt_curve(rgb.g, target), gt_curve(rgb.b, target));\n"
	"\tfloat chroma = 1.0 - smoothstep(0.98, 1.16, ucs.x / rgb_to_ictcp(vec3(target)).x);\n"
	"\tvec3 scaled = ictcp_to_rgb(vec3(rgb_to_ictcp(skewed).x, ucs.yz * chroma));\n"
	"\n"
	"\treturn min(mix(skewed, scaled, 0.6), vec3(target));\n"
	"}\n"
	"\n"

	"void main()\n"
	"{\n"
	"\tvec3 color = pow(max(texelFetch(color_texture, ivec2(gl_FragCoord.xy), 0).rgb, vec3(0.0)), vec3(GAMMA));\n"
	"#ifdef HDR_BLOOM\n"
	"    color = add_bloom(color);\n"
	"#endif\n"
	"    color *= tone.y;\n"
	"\tfloat peak = tone.z;\n"
	"\n"
	"\tif (tone.x < 0.5)\n"
	"\t{\n"
	"\t\tfloat knee = KNEE * peak;\n"
	"\t\tfloat largest = max(color.r, max(color.g, color.b));\n"
	"\n"
	"\t\tif (largest > knee)\n"
	"\t\t{\n"
	"\t\t\tfloat range = peak - knee;\n"
	"\t\t\tfloat rolled = knee + range * extended_reinhard((largest - knee) / range, (WHITE * peak - knee) / range);\n"
	"\n"
	"\t\t\tcolor *= rolled / largest;\n"
	"\t\t}\n"
	"\t}\n"
	"\telse if (tone.x < 1.5)\n"
	"\t{\n"
	"\t\tvec3 x = color / peak;\n"
	"\n"
	"\t\tcolor = peak * clamp(x * (2.51 * x + 0.03) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);\n"
	"\t}\n"
	"\telse if (tone.x < 2.5)\n"
	"\t{\n"
	"\t\tfloat luminance = dot(color, vec3(0.2126, 0.7152, 0.0722)) / peak;\n"
	"\n"
	"\t\tif (luminance > 0.0)\n"
	"\t\t\tcolor *= extended_reinhard(luminance, WHITE) / luminance;\n"
	"\t}\n"
	"\telse\n"
	"\t{\n"
	"\t\t/* (Rec.709 to Rec.2020, in GT7's units: an HDR display's paper white,\n"
	"\t\telse GT7's SDR white, 250 nits, and its SDR target, 1.0 at 250) */\n"
	"\t\tfloat unit = tone.w > 0.0 ? tone.w : 2.5;\n"
	"\t\tfloat target = tone.w > 0.0 ? max(peak * unit, 2.5) : 2.5;\n"
	"\t\tvec3 wide = vec3(dot(color, vec3(0.627404, 0.329283, 0.043313)), dot(color, vec3(0.069097, 0.919540, 0.011362)),\n"
	"\t\t\tdot(color, vec3(0.016391, 0.088013, 0.895595))) * unit;\n"
	"\t\tvec3 mapped = gt7(wide, target) / unit;\n"
	"\n"
	"\t\tcolor = max(vec3(dot(mapped, vec3(1.660491, -0.587641, -0.072850)),\n"
	"\t\t\tdot(mapped, vec3(-0.124550, 1.132900, -0.008349)), dot(mapped, vec3(-0.018151, -0.100579, 1.118730))),\n"
	"\t\t\tvec3(0.0));\n"
	"\t}\n"
	"\tresult = vec4(pow(min(color, vec3(peak)), vec3(1.0 / GAMMA)), 1.0);\n"
	"}\n";

/* the back buffer into the window: the window's rows are from the bottom */
static const char present_source[] =
	"uniform sampler2D color_texture;\n"
	"/* the window's rectangle: x, y, 1 / width, 1 / height */\n"
	"uniform vec4 rectangle;\n"
	"/* more than 0: linear, times this (scRGB) */\n"
	"uniform float scale;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 position = (gl_FragCoord.xy - rectangle.xy) * rectangle.zw;\n"
	"\tvec3 color = max(textureLod(color_texture, vec2(position.x, 1.0 - position.y), 0.0).rgb, vec3(0.0));\n"
	"\n"
	"\tresult = vec4(scale > 0.0 ? pow(color, vec3(2.2)) * scale : min(color, vec3(1.0)), 1.0);\n"
	"}\n";

/* the viewport in one colour, or only a ring of it */
static const char fill_source[] =
	"/* linear (scRGB) */\n"
	"uniform vec4 color;\n"
	"/* the ring's centre, and its outer and inner radius, in the window's\n"
	"pixels; an outer radius of 0: the whole viewport */\n"
	"uniform vec4 ring;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tfloat from_centre = distance(gl_FragCoord.xy, ring.xy);\n"
	"\n"
	"\tif (ring.z > 0.0 && (from_centre > ring.z || from_centre < ring.w))\n"
	"\t\tdiscard;\n"
	"\tresult = vec4(color.rgb, 1.0);\n"
	"}\n";

/* the blur of a shadow map scale times the Xbox's 128 texels each way
(rasterizer_xbox_shadows.c), along blur.xy (a texel's step): the game's
passes weigh the texels 2 * scale - |d| for |d| up to 2 * scale - 1 texels
away each way, which this takes along one way at a time. Each tap averages
two texels by the linear filter, at the point between them where their
weights put it; past the map's edges it reads black, as the game's taps
read its border. */
static const char shadow_blur_source[] =
	"uniform sampler2D color_texture;\n"
	"uniform vec4 metrics;\n"
	"/* the step to the next texel, and the scale */\n"
	"uniform vec4 blur;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 texcoord = gl_FragCoord.xy * metrics.xy;\n"
	"\tfloat width = 2.0 * blur.z;\n"
	"\tvec3 sum = texture(color_texture, texcoord).rgb * width;\n"
	"\tint pair;\n"
	"\n"
	"\tfor (pair = 0; pair < int(blur.z); pair++)\n"
	"\t{\n"
	"\t\tfloat step1 = float(2 * pair + 1);\n"
	"\t\tfloat weight1 = width - step1;\n"
	"\t\tfloat weight2 = max(width - step1 - 1.0, 0.0);\n"
	"\t\tfloat weight = weight1 + weight2;\n"
	"\t\tvec2 offset = blur.xy * (step1 + weight2 / weight);\n"
	"\n"
	"\t\tsum += (texture(color_texture, texcoord + offset).rgb +\n"
	"\t\t\ttexture(color_texture, texcoord - offset).rgb) * weight;\n"
	"\t}\n"
	"\tresult = vec4(sum / (width * width), 1.0);\n"
	"}\n";

/* OpenSauce/SPV3 half-res bright-pass filter (bloom + flare + lens dirt source) */
static const char spv3_bright_source[] =
	"uniform sampler2D color_texture;\n"
	"uniform vec4 metrics;\n"
	"uniform vec4 bounds;\n"
	"/* x: bloom_exposure */\n"
	"uniform vec4 spv3_post_a;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 uv = gl_FragCoord.xy * metrics.xy;\n"
	"\tvec2 e = metrics.xy * 0.5;\n"
	"\tvec3 c0 = textureLod(color_texture, clamp(uv + vec2(-e.x, -e.y), bounds.xy, bounds.zw), 0.0).rgb;\n"
	"\tvec3 c1 = textureLod(color_texture, clamp(uv + vec2( e.x, -e.y), bounds.xy, bounds.zw), 0.0).rgb;\n"
	"\tvec3 c2 = textureLod(color_texture, clamp(uv + vec2(-e.x,  e.y), bounds.xy, bounds.zw), 0.0).rgb;\n"
	"\tvec3 c3 = textureLod(color_texture, clamp(uv + vec2( e.x,  e.y), bounds.xy, bounds.zw), 0.0).rgb;\n"
	"\tvec3 avg = (c0 + c1 + c2 + c3) * 0.25;\n"
	"\tfloat peak = max(avg.r, max(avg.g, avg.b));\n"
	"\tfloat thresh = 0.72 / clamp(spv3_post_a.x, 0.35, 2.5);\n"
	"\tfloat knee = max(0.0, peak - thresh + 0.12);\n"
	"\tfloat soft = min(knee, 0.24);\n"
	"\tfloat weight = max(0.0, peak - thresh + (soft * soft) / 0.48) / max(peak, 0.0001);\n"
	"\tresult = vec4(avg * clamp(weight, 0.0, 2.5), 1.0);\n"
	"}\n";

/* OpenSauce/SPV3 9-tap separable Gaussian blur */
static const char spv3_blur_source[] =
	"uniform sampler2D color_texture;\n"
	"uniform vec4 metrics;\n"
	"uniform vec4 bounds;\n"
	"uniform vec4 spv3_post_a;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 uv = gl_FragCoord.xy * metrics.xy;\n"
	"\tvec2 step_uv = spv3_post_a.xy * metrics.xy;\n"
	"\tvec3 sum = textureLod(color_texture, clamp(uv, bounds.xy, bounds.zw), 0.0).rgb * 0.227027;\n"
	"\tsum += (textureLod(color_texture, clamp(uv + step_uv * 1.3846, bounds.xy, bounds.zw), 0.0).rgb +\n"
	"\t        textureLod(color_texture, clamp(uv - step_uv * 1.3846, bounds.xy, bounds.zw), 0.0).rgb) * 0.316216;\n"
	"\tsum += (textureLod(color_texture, clamp(uv + step_uv * 3.2308, bounds.xy, bounds.zw), 0.0).rgb +\n"
	"\t        textureLod(color_texture, clamp(uv - step_uv * 3.2308, bounds.xy, bounds.zw), 0.0).rgb) * 0.070270;\n"
	"\tresult = vec4(sum, 1.0);\n"
	"}\n";

/* OpenSauce/SPV3 half-res depth-buffer SSAO (MXAO Low / High) */
static const char spv3_mxao_source[] =
	"uniform sampler2D depth_texture;\n"
	"uniform vec4 metrics;\n"
	"uniform vec4 bounds;\n"
	"/* z_near, z_far, reversed_depth, mxao_level */\n"
	"uniform vec4 spv3_post_b;\n"
	"out vec4 result;\n"
	"\n"
	"float read_fwd_depth(vec2 uv)\n"
	"{\n"
	"\tfloat d = textureLod(depth_texture, clamp(uv, bounds.xy, bounds.zw), 0.0).r;\n"
	"\treturn spv3_post_b.z > 0.5 ? (1.0 - d) : d;\n"
	"}\n"
	"\n"
	"float linearize_depth(float d_fwd)\n"
	"{\n"
	"\tfloat zn = max(spv3_post_b.x, 0.01);\n"
	"\tfloat zf = max(spv3_post_b.y, zn + 1.0);\n"
	"\treturn (zn * zf) / max(zf - d_fwd * (zf - zn), 0.0001);\n"
	"}\n"
	"\n"
	"float ign(vec2 p)\n"
	"{\n"
	"\treturn fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));\n"
	"}\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 uv = gl_FragCoord.xy * metrics.xy;\n"
	"\tfloat d0 = read_fwd_depth(uv);\n"
	"\tif (d0 >= 0.9994)\n"
	"\t{\n"
	"\t\tresult = vec4(1.0, 1.0, 1.0, 1.0);\n"
	"\t\treturn;\n"
	"\t}\n"
	"\tfloat z0 = linearize_depth(d0);\n"
	"\tif (z0 < 0.35)\n"
	"\t{\n"
	"\t\tresult = vec4(1.0, 1.0, 1.0, 1.0);\n"
	"\t\treturn;\n"
	"\t}\n"
	"\tint taps = spv3_post_b.w > 1.5 ? 16 : 8;\n"
	"\tfloat angle0 = ign(gl_FragCoord.xy) * 6.2831853;\n"
	"\tfloat radius_uv = clamp(0.022 / max(sqrt(z0), 0.5), 0.004, 0.038);\n"
	"\tfloat occ = 0.0;\n"
	"\tfor (int i = 0; i < 16; i++)\n"
	"\t{\n"
	"\t\tif (i >= taps) break;\n"
	"\t\tfloat r = sqrt((float(i) + 0.5) / float(taps)) * radius_uv;\n"
	"\t\tfloat th = angle0 + float(i) * 2.3999632;\n"
	"\t\tvec2 suv = clamp(uv + vec2(cos(th), sin(th)) * vec2(r, r * (metrics.z * metrics.y)), bounds.xy, bounds.zw);\n"
	"\t\tfloat sd = read_fwd_depth(suv);\n"
	"\t\tif (sd >= 0.9994) continue;\n"
	"\t\tfloat sz = linearize_depth(sd);\n"
	"\t\tif (sz < 0.35) continue;\n"
	"\t\tfloat dz = z0 - sz;\n"
	"\t\tfloat range = 1.0 - smoothstep(0.35, 2.2, abs(dz));\n"
	"\t\tfloat ao_tap = smoothstep(0.015 * z0, 0.22 * z0, dz);\n"
	"\t\tocc += ao_tap * range;\n"
	"\t}\n"
	"\tfloat strength = spv3_post_b.w > 1.5 ? 1.15 : 0.78;\n"
	"\tfloat ao = clamp(1.0 - (occ / float(taps)) * strength, 0.22, 1.0);\n"
	"\tresult = vec4(ao, clamp(z0 / 64.0, 0.0, 1.0), 0.0, 1.0);\n"
	"}\n";

/* OpenSauce/SPV3 half-res bilateral AO blur */
static const char spv3_ao_blur_source[] =
	"uniform sampler2D ao_texture;\n"
	"uniform vec4 metrics;\n"
	"uniform vec4 bounds;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 uv = gl_FragCoord.xy * metrics.xy;\n"
	"\tvec2 center_val = textureLod(ao_texture, clamp(uv, bounds.xy, bounds.zw), 0.0).rg;\n"
	"\tfloat sum = center_val.r;\n"
	"\tfloat wsum = 1.0;\n"
	"\tfor (int y = -1; y <= 1; y++)\n"
	"\t{\n"
	"\t\tfor (int x = -1; x <= 1; x++)\n"
	"\t\t{\n"
	"\t\t\tif (x == 0 && y == 0) continue;\n"
	"\t\t\tvec2 suv = clamp(uv + vec2(float(x), float(y)) * metrics.xy * 1.5, bounds.xy, bounds.zw);\n"
	"\t\t\tvec2 s = textureLod(ao_texture, suv, 0.0).rg;\n"
	"\t\t\tfloat w = exp(-abs(s.g - center_val.g) * 18.0);\n"
	"\t\t\tsum += s.r * w;\n"
	"\t\t\twsum += w;\n"
	"\t\t}\n"
	"\t}\n"
	"\tresult = vec4(sum / wsum, center_val.g, 0.0, 1.0);\n"
	"}\n";

/* OpenSauce/SPV3 1x1 temporal log-average luminance pass for adaptive HDR (tone_mapping_darker.asm) */
static const char spv3_luma_source[] =
	"uniform sampler2D color_texture;\n"
	"uniform sampler2D luma_texture;\n"
	"uniform vec4 bounds;\n"
	"/* rain, vignette, dt_sec, prev_valid */\n"
	"uniform vec4 spv3_extra_b;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 span = max(bounds.zw - bounds.xy, vec2(0.0001));\n"
	"\tfloat log_sum = 0.0;\n"
	"\tfor (int y = 0; y < 5; y++)\n"
	"\t{\n"
	"\t\tfloat fy = (float(y) + 0.5) * 0.2;\n"
	"\t\tfor (int x = 0; x < 5; x++)\n"
	"\t\t{\n"
	"\t\t\tfloat fx = (float(x) + 0.5) * 0.2;\n"
	"\t\t\tvec3 c = textureLod(color_texture, bounds.xy + vec2(fx, fy) * span, 0.0).rgb;\n"
	"\t\t\tfloat l = dot(c, vec3(0.2126, 0.7152, 0.0722));\n"
	"\t\t\tlog_sum += log(max(l, 0.001));\n"
	"\t\t}\n"
	"\t}\n"
	"\tfloat scene_lum = clamp(exp(log_sum / 25.0), 0.03, 4.0);\n"
	"\tfloat adapted = scene_lum;\n"
	"\tif (spv3_extra_b.w > 0.5)\n"
	"\t{\n"
	"\t\tfloat prev_lum = clamp(textureLod(luma_texture, vec2(0.5), 0.0).r * 4.0, 0.03, 4.0);\n"
	"\t\tfloat dt = clamp(spv3_extra_b.z, 0.001, 0.25);\n"
	"\t\tfloat alpha = 1.0 - exp(-dt * 1.8);\n"
	"\t\tadapted = mix(prev_lum, scene_lum, alpha);\n"
	"\t}\n"
	"\tresult = vec4(adapted * 0.25, scene_lum * 0.25, 0.0, 1.0);\n"
	"}\n";

/* OpenSauce/SPV3 half-res screen-space volumetric light shafts (volumetric_lighting_a30_gameplay.asm) */
static const char spv3_volumetric_source[] =
	"uniform sampler2D color_texture;\n"
	"uniform sampler2D bloom_texture;\n"
	"uniform sampler2D depth_texture;\n"
	"uniform vec4 metrics;\n"
	"uniform vec4 bounds;\n"
	"/* z_near, z_far, reversed_depth, has_depth */\n"
	"uniform vec4 spv3_post_b;\n"
	"/* sun_u, sun_v, sun_facing, has_sun */\n"
	"uniform vec4 spv3_sun;\n"
	"/* sun_r, sun_g, sun_b, valid */\n"
	"uniform vec4 spv3_sun_color;\n"
	"out vec4 result;\n"
	"\n"
	"float read_fwd_depth(vec2 uv)\n"
	"{\n"
	"\tfloat d = textureLod(depth_texture, clamp(uv, bounds.xy, bounds.zw), 0.0).r;\n"
	"\treturn spv3_post_b.z > 0.5 ? (1.0 - d) : d;\n"
	"}\n"
	"\n"
	"float ign(vec2 p)\n"
	"{\n"
	"\treturn fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));\n"
	"}\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 uv = gl_FragCoord.xy * metrics.xy;\n"
	"\tvec2 span = max(bounds.zw - bounds.xy, vec2(0.0001));\n"
	"\tbool has_depth = spv3_post_b.w > 0.5;\n"
	"\tfloat jitter = ign(gl_FragCoord.xy);\n"
	"\tvec3 accum = vec3(0.0);\n"
	"\tvec3 sun_tint = spv3_sun_color.w > 0.5 ? clamp(spv3_sun_color.rgb, vec3(0.35), vec3(1.8)) : vec3(1.0, 0.94, 0.82);\n"
	"\tif (spv3_sun.w > 0.5 && spv3_sun.z > 0.15)\n"
	"\t{\n"
	"\t\tfloat facing = smoothstep(0.15, 0.50, spv3_sun.z);\n"
	"\t\tvec2 sun_uv = bounds.xy + spv3_sun.xy * span;\n"
	"\t\tvec2 delta = (uv - sun_uv);\n"
	"\t\tfloat max_d = length(span) * 0.72;\n"
	"\t\tfloat cur_d = length(delta);\n"
	"\t\tif (cur_d > max_d && cur_d > 0.0001)\n"
	"\t\t\tdelta *= max_d / cur_d;\n"
	"\t\tdelta /= 20.0;\n"
	"\t\tvec2 cuv = uv - delta * jitter;\n"
	"\t\tfloat decay = 1.0;\n"
	"\t\tfor (int i = 0; i < 20; i++)\n"
	"\t\t{\n"
	"\t\t\tcuv -= delta;\n"
	"\t\t\tvec2 suv = clamp(cuv, bounds.xy, bounds.zw);\n"
	"\t\t\tfloat sky_mask = has_depth ? (read_fwd_depth(suv) >= 0.9985 ? 1.0 : 0.05) : 0.35;\n"
	"\t\t\tvec3 sc = textureLod(color_texture, suv, 0.0).rgb;\n"
	"\t\t\tfloat luma = dot(sc, vec3(0.2126, 0.7152, 0.0722));\n"
	"\t\t\tfloat bright = smoothstep(0.42, 1.05, luma);\n"
	"\t\t\taccum += sc * sun_tint * (bright * sky_mask * decay * 0.085);\n"
	"\t\t\tdecay *= 0.93;\n"
	"\t\t}\n"
	"\t\tfloat rad = smoothstep(1.25, 0.06, length((uv - sun_uv) / span));\n"
	"\t\taccum *= facing * (0.35 + 0.65 * rad);\n"
	"\t}\n"
	"\telse\n"
	"\t{\n"
	"\t\tvec2 sky_uv = bounds.xy + vec2(0.5 * span.x, 0.12 * span.y);\n"
	"\t\tvec2 delta = (uv - sky_uv) * (0.45 / 10.0);\n"
	"\t\tvec2 cuv = uv - delta * jitter;\n"
	"\t\tfloat decay = 1.0;\n"
	"\t\tfor (int i = 0; i < 10; i++)\n"
	"\t\t{\n"
	"\t\t\tcuv -= delta;\n"
	"\t\t\tvec2 suv = clamp(cuv, bounds.xy + metrics.xy * 0.25, bounds.zw - metrics.xy * 0.25);\n"
	"\t\t\tfloat mask = has_depth ? (read_fwd_depth(suv) >= 0.9985 ? 0.85 : 0.22) : 0.32;\n"
	"\t\t\tvec3 blm = textureLod(bloom_texture, suv, 0.0).rgb;\n"
	"\t\t\taccum += blm * (mask * decay * 0.065);\n"
	"\t\t\tdecay *= 0.88;\n"
	"\t\t}\n"
	"\t}\n"
	"\tresult = vec4(clamp(accum, vec3(0.0), vec3(1.2)), 1.0);\n"
	"}\n";

/* OpenSauce/SPV3 half-res screen-space reflections (SSR) */
static const char spv3_ssr_source[] =
	"uniform sampler2D color_texture;\n"
	"uniform sampler2D depth_texture;\n"
	"uniform vec4 metrics;\n"
	"uniform vec4 bounds;\n"
	"/* z_near, z_far, reversed_depth, has_depth */\n"
	"uniform vec4 spv3_post_b;\n"
	"/* tan_half_fov_x, tan_half_fov_y, vol_strength, ssr_strength */\n"
	"uniform vec4 spv3_post_d;\n"
	"out vec4 result;\n"
	"\n"
	"float read_fwd_depth(vec2 uv)\n"
	"{\n"
	"\tfloat d = textureLod(depth_texture, clamp(uv, bounds.xy, bounds.zw), 0.0).r;\n"
	"\treturn spv3_post_b.z > 0.5 ? (1.0 - d) : d;\n"
	"}\n"
	"\n"
	"float linearize_depth(float d_fwd)\n"
	"{\n"
	"\tfloat zn = max(spv3_post_b.x, 0.01);\n"
	"\tfloat zf = max(spv3_post_b.y, zn + 1.0);\n"
	"\treturn (zn * zf) / max(zf - d_fwd * (zf - zn), 0.0001);\n"
	"}\n"
	"\n"
	"vec3 view_pos_at(vec2 uv, float z)\n"
	"{\n"
	"\tvec2 nrm = (uv - bounds.xy) / max(bounds.zw - bounds.xy, vec2(0.0001));\n"
	"\tvec2 ndc = nrm * 2.0 - 1.0;\n"
	"\treturn vec3(ndc.x * spv3_post_d.x * z, -ndc.y * spv3_post_d.y * z, -z);\n"
	"}\n"
	"\n"
	"vec2 uv_from_view(vec3 p)\n"
	"{\n"
	"\tfloat pz = max(-p.z, 0.05);\n"
	"\tvec2 ndc = vec2(p.x / (pz * max(spv3_post_d.x, 0.05)), -p.y / (pz * max(spv3_post_d.y, 0.05)));\n"
	"\tvec2 nrm = ndc * 0.5 + 0.5;\n"
	"\treturn bounds.xy + nrm * (bounds.zw - bounds.xy);\n"
	"}\n"
	"\n"
	"float ign(vec2 p)\n"
	"{\n"
	"\treturn fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));\n"
	"}\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 uv = gl_FragCoord.xy * metrics.xy;\n"
	"\tif (spv3_post_b.w < 0.5)\n"
	"\t{\n"
	"\t\tresult = vec4(0.0);\n"
	"\t\treturn;\n"
	"\t}\n"
	"\tfloat d0 = read_fwd_depth(uv);\n"
	"\tif (d0 >= 0.999)\n"
	"\t{\n"
	"\t\tresult = vec4(0.0);\n"
	"\t\treturn;\n"
	"\t}\n"
	"\tfloat z0 = linearize_depth(d0);\n"
	"\tif (z0 < 0.35 || z0 > 90.0)\n"
	"\t{\n"
	"\t\tresult = vec4(0.0);\n"
	"\t\treturn;\n"
	"\t}\n"
	"\tvec2 dx = vec2(metrics.x * 1.5, 0.0);\n"
	"\tvec2 dy = vec2(0.0, metrics.y * 1.5);\n"
	"\tfloat zR = linearize_depth(read_fwd_depth(uv + dx));\n"
	"\tfloat zL = linearize_depth(read_fwd_depth(uv - dx));\n"
	"\tfloat zU = linearize_depth(read_fwd_depth(uv - dy));\n"
	"\tfloat zD = linearize_depth(read_fwd_depth(uv + dy));\n"
	"\tvec3 p0 = view_pos_at(uv, z0);\n"
	"\tvec3 dpdx = (abs(zR - z0) <= abs(z0 - zL)) ? (view_pos_at(uv + dx, zR) - p0) : (p0 - view_pos_at(uv - dx, zL));\n"
	"\tvec3 dpdy = (abs(zU - z0) <= abs(z0 - zD)) ? (view_pos_at(uv - dy, zU) - p0) : (p0 - view_pos_at(uv + dy, zD));\n"
	"\tvec3 N = normalize(cross(dpdx, dpdy));\n"
	"\tvec3 V = normalize(-p0);\n"
	"\tif (dot(N, V) < 0.0) N = -N;\n"
	"\tvec3 R = reflect(-V, N);\n"
	"\tif (R.z > 0.2)\n"
	"\t{\n"
	"\t\tresult = vec4(0.0);\n"
	"\t\treturn;\n"
	"\t}\n"
	"\tfloat step_len = 0.45;\n"
	"\tfloat jitter = ign(gl_FragCoord.xy);\n"
	"\tvec3 ray = p0 + R * (0.15 + jitter * 0.25);\n"
	"\tvec2 hit_uv = vec2(0.0);\n"
	"\tfloat conf = 0.0;\n"
	"\tfor (int i = 0; i < 16; i++)\n"
	"\t{\n"
	"\t\tray += R * (step_len * (1.0 + float(i) * 0.09));\n"
	"\t\tif (ray.z > -0.35) break;\n"
	"\t\tvec2 ruv = uv_from_view(ray);\n"
	"\t\tif (ruv.x < bounds.x || ruv.x > bounds.z || ruv.y < bounds.y || ruv.y > bounds.w) break;\n"
	"\t\tfloat sd = read_fwd_depth(ruv);\n"
	"\t\tfloat sz = linearize_depth(sd);\n"
	"\t\tfloat rz = -ray.z;\n"
	"\t\tfloat dz = rz - sz;\n"
	"\t\tfloat thick = clamp(0.18 + float(i) * 0.08, 0.18, 1.4);\n"
	"\t\tif (sz >= 0.35 && dz > 0.0 && dz < thick)\n"
	"\t\t{\n"
	"\t\t\thit_uv = ruv;\n"
	"\t\t\tvec2 hnrm = (hit_uv - bounds.xy) / max(bounds.zw - bounds.xy, vec2(0.0001));\n"
	"\t\t\tvec2 edge = smoothstep(vec2(0.0), vec2(0.10), hnrm) * smoothstep(vec2(1.0), vec2(0.90), hnrm);\n"
	"\t\t\tfloat fresnel = 0.20 + 0.80 * pow(clamp(1.0 - max(dot(N, V), 0.0), 0.0, 1.0), 2.5);\n"
	"\t\t\tfloat back_fade = smoothstep(0.2, -0.25, R.z);\n"
	"\t\t\tconf = edge.x * edge.y * fresnel * back_fade;\n"
	"\t\t\tbreak;\n"
	"\t\t}\n"
	"\t}\n"
	"\tif (conf <= 0.001)\n"
	"\t{\n"
	"\t\tresult = vec4(0.0);\n"
	"\t\treturn;\n"
	"\t}\n"
	"\tvec3 hit_col = textureLod(color_texture, hit_uv, 0.0).rgb;\n"
	"\tresult = vec4(hit_col, conf);\n"
	"}\n";

/* OpenSauce/SPV3 13-bitmap native visor overlay + AA icon pass (1 texture unit per draw) */
static const char spv3_visor_source[] =
	"uniform sampler2D color_texture;\n"
	"uniform vec4 metrics;\n"
	"uniform vec4 bounds;\n"
	"/* x0, y0, x1, y1 in normalized [0..1] viewport coords */\n"
	"uniform vec4 spv3_visor_rect;\n"
	"/* rgb tint, alpha scale */\n"
	"uniform vec4 spv3_visor_tint;\n"
	"/* sway_x, sway_y, chroma, scan_time_or_neg_aa */\n"
	"uniform vec4 spv3_visor_fx;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 uv = gl_FragCoord.xy * metrics.xy;\n"
	"\tvec2 norm_uv = (uv - bounds.xy) / max(bounds.zw - bounds.xy, vec2(0.0001));\n"
	"\tvec2 tuv = (norm_uv - spv3_visor_rect.xy - spv3_visor_fx.xy) / max(spv3_visor_rect.zw - spv3_visor_rect.xy, vec2(0.0001));\n"
	"\tif (tuv.x < 0.0 || tuv.x > 1.0 || tuv.y < 0.0 || tuv.y > 1.0)\n"
	"\t\tdiscard;\n"
	"\tvec4 tex = textureLod(color_texture, tuv, 0.0);\n"
	"\tif (spv3_visor_fx.w < -0.5)\n"
	"\t{\n"
	"\t\tfloat g = max(tex.r, tex.g);\n"
	"\t\tfloat b = tex.b;\n"
	"\t\tif (g <= 0.003 && b <= 0.003)\n"
	"\t\t\tdiscard;\n"
	"\t\tresult = vec4(0.0, g * spv3_visor_tint.a, b * spv3_visor_tint.a, 1.0);\n"
	"\t\treturn;\n"
	"\t}\n"
	"\tif (spv3_visor_fx.z > 0.0001)\n"
	"\t{\n"
	"\t\tvec2 uv_r = clamp((tuv - 0.5) * (1.0 - spv3_visor_fx.z) + 0.5, vec2(0.0), vec2(1.0));\n"
	"\t\tvec2 uv_b = clamp((tuv - 0.5) * (1.0 + spv3_visor_fx.z) + 0.5, vec2(0.0), vec2(1.0));\n"
	"\t\ttex.r = textureLod(color_texture, uv_r, 0.0).r;\n"
	"\t\ttex.b = textureLod(color_texture, uv_b, 0.0).b;\n"
	"\t}\n"
	"\tfloat a_mul = spv3_visor_tint.a;\n"
	"\tif (spv3_visor_fx.w > 0.001)\n"
	"\t{\n"
	"\t\tfloat rad = length(norm_uv - vec2(0.5)) * 1.4142135;\n"
	"\t\tfloat phase = fract(spv3_visor_fx.w * 0.4);\n"
	"\t\tfloat wave = smoothstep(0.18, 0.0, abs(rad - phase));\n"
	"\t\ta_mul *= (1.0 + wave * 0.22);\n"
	"\t}\n"
	"\tif (tex.a <= 0.003)\n"
	"\t\tdiscard;\n"
	"\tresult = vec4(tex.rgb * spv3_visor_tint.rgb, tex.a * a_mul);\n"
	"}\n";

/* OpenSauce/SPV3 ctn_bootup crossfade pass (ctn[0] -> ctn[1]) */
static const char spv3_ctn_source[] =
	"uniform sampler2D color_texture;\n"
	"uniform sampler2D bloom_texture;\n"
	"uniform vec4 metrics;\n"
	"uniform vec4 bounds;\n"
	"/* x: aspect_scale = 0.75 * (w/h) */\n"
	"uniform vec4 spv3_visor_rect;\n"
	"/* x: ctn_time, y: ctn_alpha */\n"
	"uniform vec4 spv3_visor_tint;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 uv = gl_FragCoord.xy * metrics.xy;\n"
	"\tvec2 norm_uv = (uv - bounds.xy) / max(bounds.zw - bounds.xy, vec2(0.0001));\n"
	"\tvec2 cuv = vec2((norm_uv.x - 0.5) * spv3_visor_rect.x + 0.5, norm_uv.y);\n"
	"\tif (cuv.x < 0.0 || cuv.x > 1.0 || cuv.y < 0.0 || cuv.y > 1.0)\n"
	"\t\tdiscard;\n"
	"\tvec4 c0 = textureLod(color_texture, cuv, 0.0);\n"
	"\tvec4 c1 = textureLod(bloom_texture, cuv, 0.0);\n"
	"\tvec3 col = mix(c0.rgb * c0.a, c1.rgb * c1.a, clamp(spv3_visor_tint.x, 0.0, 1.0)) * spv3_visor_tint.y;\n"
	"\tresult = vec4(col, 1.0);\n"
	"}\n";

/* OpenSauce/SPV3 composite post-process: DoF, Motion Blur, MXAO, SSR, Volumetrics, Rain, CAS, Bloom/Chapman Flare/Map Dirt, Abilities (VISR/Thermal/Reflex), Adaptive ACES HDR, Vignette, Deband, Box-Muller Grain, Gamma, Colorblind */
static const char spv3_source[] =
	"uniform sampler2D color_texture;\n"
	"uniform sampler2D bloom_texture;\n"
	"uniform sampler2D ao_texture;\n"
	"uniform sampler2D depth_texture;\n"
	"uniform sampler2D vol_texture;\n"
	"uniform sampler2D ssr_texture;\n"
	"uniform sampler2D luma_texture;\n"
	"uniform sampler2D dirt_texture;\n"
	"uniform sampler2D noise_texture;\n"
	"uniform vec4 metrics;\n"
	"uniform vec4 bounds;\n"
	"/* visr, visr_flare, thermal, reflex */\n"
	"uniform vec4 spv3_params;\n"
	"/* sprint, time_sec, viewport_w, viewport_h */\n"
	"uniform vec4 spv3_extra;\n"
	"/* rain, vignette, dt_sec, 0 */\n"
	"uniform vec4 spv3_extra_b;\n"
	"/* bloom_strength, lens_flare, lens_dirt, visor */\n"
	"uniform vec4 spv3_post_a;\n"
	"/* z_near, z_far, reversed_depth, flags */\n"
	"uniform vec4 spv3_post_b;\n"
	"/* film_grain, sharpening, gamma, bloom_exposure */\n"
	"uniform vec4 spv3_post_c;\n"
	"/* tan_hx, tan_hy, vol_strength, ssr_strength */\n"
	"uniform vec4 spv3_post_d;\n"
	"uniform mat4 spv3_prev_clip;\n"
	"out vec4 result;\n"
	"\n"
	"vec3 sample_clamped(vec2 uv)\n"
	"{\n"
	"\treturn textureLod(color_texture, clamp(uv, bounds.xy, bounds.zw), 0.0).rgb;\n"
	"}\n"
	"\n"
	"float read_fwd_depth(vec2 uv)\n"
	"{\n"
	"\tfloat d = textureLod(depth_texture, clamp(uv, bounds.xy, bounds.zw), 0.0).r;\n"
	"\treturn spv3_post_b.z > 0.5 ? (1.0 - d) : d;\n"
	"}\n"
	"\n"
	"float linearize_depth(float d_fwd)\n"
	"{\n"
	"\tfloat zn = max(spv3_post_b.x, 0.01);\n"
	"\tfloat zf = max(spv3_post_b.y, zn + 1.0);\n"
	"\treturn (zn * zf) / max(zf - d_fwd * (zf - zn), 0.0001);\n"
	"}\n"
	"\n"
	"vec3 spv3_view_pos(vec2 nuv, float z)\n"
	"{\n"
	"\tvec2 ndc = nuv * 2.0 - 1.0;\n"
	"\treturn vec3(ndc.x * spv3_post_d.x * z, ndc.y * spv3_post_d.y * z, z);\n"
	"}\n"
	"\n"
	"float spv3_ign(vec2 p)\n"
	"{\n"
	"\treturn fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));\n"
	"}\n"
	"\n"
	"/* Stephen Hill ACES RRT+ODT fitted curve (tone_mapping_darker.asm) */\n"
	"vec3 aces_hill_fitted(vec3 c)\n"
	"{\n"
	"\tvec3 v = vec3(\n"
	"\t\tdot(c, vec3(0.59719, 0.35458, 0.04823)),\n"
	"\t\tdot(c, vec3(0.07600, 0.90834, 0.01566)),\n"
	"\t\tdot(c, vec3(0.02840, 0.13383, 0.83777)));\n"
	"\tvec3 a = v * (v + 0.0245786) - 0.000090537;\n"
	"\tvec3 b = v * (0.983729 * v + 0.4329510) + 0.238081;\n"
	"\tvec3 q = a / max(b, vec3(0.0001));\n"
	"\tvec3 o = vec3(\n"
	"\t\tdot(q, vec3( 1.60475, -0.53108, -0.07367)),\n"
	"\t\tdot(q, vec3(-0.10208,  1.10813, -0.00605)),\n"
	"\t\tdot(q, vec3(-0.00327, -0.07276,  1.07602)));\n"
	"\treturn clamp(o, vec3(0.0), vec3(1.0));\n"
	"}\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 uv = gl_FragCoord.xy * metrics.xy;\n"
	"\tvec2 span = max(bounds.zw - bounds.xy, vec2(0.0001));\n"
	"\tvec2 norm_uv = clamp((uv - bounds.xy) / span, 0.0, 1.0);\n"
	"\tint flags = int(spv3_post_b.w + 0.5);\n"
	"\tint mxao_lvl = flags & 3;\n"
	"\tint dof_lvl = (flags >> 2) & 3;\n"
	"\tint mb_lvl = (flags >> 4) & 3;\n"
	"\tint cb_mode = (flags >> 6) & 3;\n"
	"\tbool has_depth = ((flags & 256) != 0);\n"
	"\tbool has_prev = ((flags & 512) != 0);\n"
	"\tbool adaptive_hdr = ((flags & 1024) != 0);\n"
	"\tbool deband = ((flags & 2048) != 0);\n"
	"\tbool has_native_visor = ((flags & 4096) != 0);\n"
	"\tbool vol_on = ((flags & 8192) != 0);\n"
	"\tbool ssr_on = ((flags & 16384) != 0);\n"
	"\tbool has_luma_tex = ((flags & 32768) != 0);\n"
	"\tbool has_dirt_tex = ((flags & 65536) != 0);\n"
	"\tbool has_noise_tex = ((flags & 131072) != 0);\n"
	"\tfloat rain_amt = clamp(spv3_extra_b.x, 0.0, 1.0);\n"
	"\tvec2 scene_uv = uv;\n"
	"\tif (rain_amt > 0.001)\n"
	"\t{\n"
	"\t\tvec2 ruv = norm_uv * vec2(5.5, 3.2) + vec2(0.0, spv3_extra.y * 0.24);\n"
	"\t\tvec2 ruv2 = norm_uv * vec2(11.0, 6.5) + vec2(0.37, spv3_extra.y * 0.41);\n"
	"\t\tvec2 drop_n;\n"
	"\t\tif (has_noise_tex)\n"
	"\t\t{\n"
	"\t\t\tvec2 n1 = textureLod(noise_texture, ruv, 0.0).rg * 2.0 - 1.0;\n"
	"\t\t\tvec2 n2 = textureLod(noise_texture, ruv2, 0.0).rg * 2.0 - 1.0;\n"
	"\t\t\tdrop_n = n1 * 0.65 + n2 * 0.35;\n"
	"\t\t}\n"
	"\t\telse\n"
	"\t\t{\n"
	"\t\t\tfloat h1 = fract(sin(dot(floor(ruv * 8.0), vec2(12.9898, 78.233))) * 43758.5453) * 2.0 - 1.0;\n"
	"\t\t\tfloat h2 = fract(sin(dot(floor(ruv2 * 8.0), vec2(39.346, 11.135))) * 24634.6345) * 2.0 - 1.0;\n"
	"\t\t\tdrop_n = vec2(h1, h2);\n"
	"\t\t}\n"
	"\t\tfloat edge_mask = smoothstep(0.15, 0.95, length((norm_uv - 0.5) * vec2(1.1, 1.0)));\n"
	"\t\tscene_uv = clamp(uv + drop_n * metrics.xy * (rain_amt * (3.0 + 4.5 * edge_mask)), bounds.xy, bounds.zw);\n"
	"\t}\n"
	"\tvec3 base = sample_clamped(scene_uv);\n"
	"\tvec3 col = base;\n"
	"\tif (deband)\n"
	"\t{\n"
	"\t\tfloat jit = spv3_ign(gl_FragCoord.xy);\n"
	"\t\tfor (int pass_i = 0; pass_i < 2; pass_i++)\n"
	"\t\t{\n"
	"\t\t\tfloat rad_px = (pass_i == 0 ? 6.0 : 12.0) * (0.5 + jit);\n"
	"\t\t\tfloat thr = (pass_i == 0 ? 0.022 : 0.014);\n"
	"\t\t\tvec2 o1 = vec2(rad_px, 0.0) * metrics.xy;\n"
	"\t\t\tvec2 o2 = vec2(0.0, rad_px) * metrics.xy;\n"
	"\t\t\tvec3 avg = (sample_clamped(scene_uv + o1) + sample_clamped(scene_uv - o1) + sample_clamped(scene_uv + o2) + sample_clamped(scene_uv - o2)) * 0.25;\n"
	"\t\t\tvec3 df = abs(avg - col);\n"
	"\t\t\tif (max(df.r, max(df.g, df.b)) < thr)\n"
	"\t\t\t\tcol = mix(col, avg, 0.5);\n"
	"\t\t}\n"
	"\t}\n"
	"\tfloat d_fwd = has_depth ? read_fwd_depth(scene_uv) : 1.0;\n"
	"\tfloat lin_z = has_depth ? linearize_depth(d_fwd) : 100.0;\n"
	"\n"
	"\tif (dof_lvl > 0 && has_depth && lin_z >= 0.35)\n"
	"\t{\n"
	"\t\tvec2 cuv = (bounds.xy + bounds.zw) * 0.5;\n"
	"\t\tfloat cz = linearize_depth(read_fwd_depth(cuv));\n"
	"\t\tfloat coc = clamp((abs(lin_z - cz) / max(cz * 1.45, 2.5)) - 0.18, 0.0, 1.0);\n"
	"\t\tfloat rad = coc * (dof_lvl > 1 ? 4.2 : 2.4);\n"
	"\t\tif (rad > 0.25)\n"
	"\t\t{\n"
	"\t\t\tint taps = dof_lvl > 1 ? 12 : 8;\n"
	"\t\t\tvec3 dof_acc = col;\n"
	"\t\t\tfloat dof_w = 1.0;\n"
	"\t\t\tfor (int i = 0; i < 12; i++)\n"
	"\t\t\t{\n"
	"\t\t\t\tif (i >= taps) break;\n"
	"\t\t\t\tfloat th = float(i) * 2.3999632 + 0.5;\n"
	"\t\t\t\tfloat rr = sqrt((float(i) + 0.5) / float(taps)) * rad;\n"
	"\t\t\t\tvec2 suv = clamp(scene_uv + vec2(cos(th), sin(th)) * rr * metrics.xy, bounds.xy, bounds.zw);\n"
	"\t\t\t\tif (linearize_depth(read_fwd_depth(suv)) >= 0.35)\n"
	"\t\t\t\t{\n"
	"\t\t\t\t\tdof_acc += sample_clamped(suv);\n"
	"\t\t\t\t\tdof_w += 1.0;\n"
	"\t\t\t\t}\n"
	"\t\t\t}\n"
	"\t\t\tcol = mix(col, dof_acc / dof_w, clamp(coc * 1.1, 0.0, 0.85));\n"
	"\t\t}\n"
	"\t}\n"
	"\n"
	"\tif (mb_lvl > 0 && has_depth && has_prev && d_fwd < 0.9994 && lin_z >= 0.35)\n"
	"\t{\n"
	"\t\tvec4 curr_clip = vec4(norm_uv * 2.0 - 1.0, d_fwd, 1.0);\n"
	"\t\tvec4 prev_clip = spv3_prev_clip * curr_clip;\n"
	"\t\tif (prev_clip.w > 0.001)\n"
	"\t\t{\n"
	"\t\t\tvec2 prev_norm = (prev_clip.xy / prev_clip.w) * 0.5 + 0.5;\n"
	"\t\t\tfloat mb_scale = mb_lvl == 1 ? 0.50 : (mb_lvl == 2 ? 0.78 : 1.05);\n"
	"\t\t\tvec2 vel = (norm_uv - prev_norm) * (bounds.zw - bounds.xy) * mb_scale;\n"
	"\t\t\tfloat vlen = length(vel / metrics.xy);\n"
	"\t\t\tif (vlen > 0.35)\n"
	"\t\t\t{\n"
	"\t\t\t\tvel *= min(vlen, 22.0) / max(vlen, 0.0001);\n"
	"\t\t\t\tint taps = mb_lvl == 1 ? 4 : (mb_lvl == 2 ? 6 : 8);\n"
	"\t\t\t\tvec3 mb_acc = col;\n"
	"\t\t\t\tfor (int i = 1; i < 8; i++)\n"
	"\t\t\t\t{\n"
	"\t\t\t\t\tif (i >= taps) break;\n"
	"\t\t\t\t\tfloat t = float(i) / float(taps - 1) - 0.5;\n"
	"\t\t\t\t\tmb_acc += sample_clamped(scene_uv + vel * t);\n"
	"\t\t\t\t}\n"
	"\t\t\t\tcol = mb_acc / float(taps);\n"
	"\t\t\t}\n"
	"\t\t}\n"
	"\t}\n"
	"\n"
	"\tif (spv3_post_c.y > 0.001)\n"
	"\t{\n"
	"\t\tvec3 n = sample_clamped(scene_uv + vec2(0.0, -metrics.y));\n"
	"\t\tvec3 s = sample_clamped(scene_uv + vec2(0.0,  metrics.y));\n"
	"\t\tvec3 w = sample_clamped(scene_uv + vec2(-metrics.x, 0.0));\n"
	"\t\tvec3 e = sample_clamped(scene_uv + vec2( metrics.x, 0.0));\n"
	"\t\tvec3 mn = min(col, min(min(n, s), min(w, e)));\n"
	"\t\tvec3 mx = max(col, max(max(n, s), max(w, e)));\n"
	"\t\tvec3 amp = clamp(min(mn, 1.0 - mx) / max(mx, vec3(0.0001)), vec3(0.0), vec3(1.0));\n"
	"\t\tfloat weight = -0.14 * spv3_post_c.y * dot(sqrt(amp), vec3(0.3333));\n"
	"\t\tvec3 sharp = (col + (n + s + w + e) * weight) / max(1.0 + 4.0 * weight, 0.001);\n"
	"\t\tcol = clamp(sharp, mn * 0.92, mx * 1.08 + vec3(0.02));\n"
	"\t}\n"
	"\n"
	"\tvec2 half_px = 1.0 / max(floor(metrics.zw * 0.5), vec2(1.0));\n"
	"\tvec2 half_lo = bounds.xy + half_px * 0.25;\n"
	"\tvec2 half_hi = max(half_lo, bounds.zw - half_px * 0.25);\n"
	"\n"
	"\tif (mxao_lvl > 0 && has_depth && d_fwd < 0.9994)\n"
	"\t{\n"
	"\t\tfloat ao = textureLod(ao_texture, clamp(scene_uv, half_lo, half_hi), 0.0).r;\n"
	"\t\tfloat lum = dot(col, vec3(0.299, 0.587, 0.114));\n"
	"\t\tfloat protect = 1.0 - smoothstep(0.60, 1.15, lum);\n"
	"\t\tcol *= mix(1.0, ao, 0.85 * protect);\n"
	"\t}\n"
	"\n"
	"\tif (ssr_on && has_depth && d_fwd < 0.9994 && lin_z >= 0.35)\n"
	"\t{\n"
	"\t\tvec4 ssr = textureLod(ssr_texture, clamp(scene_uv, half_lo, half_hi), 0.0);\n"
	"\t\tcol = mix(col, max(col, ssr.rgb), clamp(ssr.a * 0.38 * spv3_post_d.w, 0.0, 0.45));\n"
	"\t}\n"
	"\tif (vol_on && lin_z >= 0.35)\n"
	"\t{\n"
	"\t\tvec3 vol = textureLod(vol_texture, clamp(scene_uv, half_lo, half_hi), 0.0).rgb;\n"
	"\t\tcol += vol * (0.28 * spv3_post_d.z);\n"
	"\t}\n"
	"\n"
	"\tfloat bloom_on = spv3_post_a.x;\n"
	"\tfloat flare_on = spv3_post_a.y;\n"
	"\tfloat dirt_on = spv3_post_a.z;\n"
	"\tif (bloom_on > 0.001 || flare_on > 0.001 || dirt_on > 0.001)\n"
	"\t{\n"
	"\t\tvec3 blm = textureLod(bloom_texture, clamp(scene_uv, half_lo, half_hi), 0.0).rgb;\n"
	"\t\tvec3 flare_acc = vec3(0.0);\n"
	"\t\tif (bloom_on > 0.001)\n"
	"\t\t\tcol += blm * (0.42 * bloom_on * clamp(spv3_post_c.w, 0.25, 2.5));\n"
	"\t\tif (flare_on > 0.001)\n"
	"\t\t{\n"
	"\t\t\tvec2 mid = (bounds.xy + bounds.zw) * 0.5;\n"
	"\t\t\tvec2 ghost_vec = (mid - scene_uv) * 0.42;\n"
	"\t\t\tvec2 ch = normalize(ghost_vec + vec2(0.0001)) * metrics.xy * 2.5;\n"
	"\t\t\tvec3 g0 = vec3(\n"
	"\t\t\t\ttextureLod(bloom_texture, clamp(scene_uv + ghost_vec * 0.9 + ch, half_lo, half_hi), 0.0).r,\n"
	"\t\t\t\ttextureLod(bloom_texture, clamp(scene_uv + ghost_vec * 0.9, half_lo, half_hi), 0.0).g,\n"
	"\t\t\t\ttextureLod(bloom_texture, clamp(scene_uv + ghost_vec * 0.9 - ch, half_lo, half_hi), 0.0).b) * vec3(0.55, 0.72, 1.0);\n"
	"\t\t\tvec3 g1 = textureLod(bloom_texture, clamp(scene_uv + ghost_vec * 1.9, half_lo, half_hi), 0.0).rgb * vec3(0.80, 0.62, 1.0);\n"
	"\t\t\tvec3 g2 = textureLod(bloom_texture, clamp(scene_uv + ghost_vec * 3.1, half_lo, half_hi), 0.0).rgb * vec3(0.45, 0.85, 0.95);\n"
	"\t\t\tvec2 halo_dir = normalize(mid - scene_uv + vec2(0.0001)) * span * 0.24;\n"
	"\t\t\tvec3 halo = textureLod(bloom_texture, clamp(scene_uv + halo_dir, half_lo, half_hi), 0.0).rgb;\n"
	"\t\t\tfloat halo_w = pow(clamp(1.0 - abs(length(norm_uv * 2.0 - 1.0) - 0.52) * 2.4, 0.0, 1.0), 3.0);\n"
	"\t\t\tfloat radial = smoothstep(0.98, 0.12, length(norm_uv * 2.0 - 1.0));\n"
	"\t\t\tflare_acc = (g0 * 0.40 + g1 * 0.28 + g2 * 0.22 + halo * halo_w * 0.35) * (0.40 * flare_on * radial);\n"
	"\t\t\tcol += flare_acc;\n"
	"\t\t}\n"
	"\t\tif (dirt_on > 0.001)\n"
	"\t\t{\n"
	"\t\t\tvec3 dirt_texel;\n"
	"\t\t\tif (has_dirt_tex)\n"
	"\t\t\t{\n"
	"\t\t\t\tdirt_texel = textureLod(dirt_texture, norm_uv, 0.0).rgb;\n"
	"\t\t\t}\n"
	"\t\t\telse\n"
	"\t\t\t{\n"
	"\t\t\t\tvec2 dv = norm_uv * vec2(11.0, 7.0);\n"
	"\t\t\t\tfloat smudge = sin(dv.x + sin(dv.y * 1.3)) * cos(dv.y - cos(dv.x * 0.9));\n"
	"\t\t\t\tfloat speck = fract(sin(dot(floor(norm_uv * 28.0), vec2(12.9898, 78.233))) * 43758.5453);\n"
	"\t\t\t\tdirt_texel = vec3(smoothstep(0.25, 0.90, smudge * 0.5 + 0.5) * (0.45 + 0.55 * speck));\n"
	"\t\t\t}\n"
	"\t\t\tcol += (blm + flare_acc * 1.35) * dirt_texel * (0.55 * dirt_on);\n"
	"\t\t}\n"
	"\t}\n"
	"\n"
	"\tfloat visr = clamp(spv3_params.x, 0.0, 1.0);\n"
	"\tfloat flare = clamp(spv3_params.y, 0.0, 1.0);\n"
	"\tfloat thermal = clamp(spv3_params.z, 0.0, 1.0);\n"
	"\tfloat reflex = clamp(spv3_params.w, 0.0, 1.0);\n"
	"\tfloat sprint = clamp(spv3_extra.x, 0.0, 1.0);\n"
	"\n"
	"\tif (visr > 0.001 || flare > 0.001)\n"
	"\t{\n"
	"\t\tvec2 step_uv = metrics.xy * 1.35;\n"
	"\t\tvec3 c00 = sample_clamped(scene_uv + vec2(-step_uv.x, -step_uv.y));\n"
	"\t\tvec3 c20 = sample_clamped(scene_uv + vec2(step_uv.x, -step_uv.y));\n"
	"\t\tvec3 c02 = sample_clamped(scene_uv + vec2(-step_uv.x, step_uv.y));\n"
	"\t\tvec3 c22 = sample_clamped(scene_uv + vec2(step_uv.x, step_uv.y));\n"
	"\t\tfloat lum = dot(base, vec3(0.2126, 0.7152, 0.0722));\n"
	"\t\tfloat color_edge = smoothstep(0.07, 0.30, length(c22 - c00) + length(c20 - c02));\n"
	"\t\tfloat geom_edge = color_edge * 0.45;\n"
	"\t\tif (has_depth && lin_z >= 0.35 && d_fwd < 0.999)\n"
	"\t\t{\n"
	"\t\t\tfloat zx = linearize_depth(read_fwd_depth(scene_uv + vec2(metrics.x, 0.0)));\n"
	"\t\t\tfloat zy = linearize_depth(read_fwd_depth(scene_uv + vec2(0.0, metrics.y)));\n"
	"\t\t\tfloat zxm = linearize_depth(read_fwd_depth(scene_uv - vec2(metrics.x, 0.0)));\n"
	"\t\t\tfloat zym = linearize_depth(read_fwd_depth(scene_uv - vec2(0.0, metrics.y)));\n"
	"\t\t\tvec3 pc = spv3_view_pos(norm_uv, lin_z);\n"
	"\t\t\tvec3 px = spv3_view_pos(norm_uv + vec2(metrics.x / span.x, 0.0), zx);\n"
	"\t\t\tvec3 py = spv3_view_pos(norm_uv + vec2(0.0, metrics.y / span.y), zy);\n"
	"\t\t\tvec3 c1 = cross(px - pc, py - pc);\n"
	"\t\t\tfloat lc1 = length(c1);\n"
	"\t\t\tvec3 nc = lc1 > 0.00001 ? (c1 / lc1) : vec3(0.0, 0.0, 1.0);\n"
	"\t\t\tvec3 px2 = spv3_view_pos(norm_uv - vec2(metrics.x / span.x, 0.0), zxm);\n"
	"\t\t\tvec3 py2 = spv3_view_pos(norm_uv - vec2(0.0, metrics.y / span.y), zym);\n"
	"\t\t\tvec3 c2 = cross(pc - px2, pc - py2);\n"
	"\t\t\tfloat lc2 = length(c2);\n"
	"\t\t\tvec3 n2 = lc2 > 0.00001 ? (c2 / lc2) : vec3(0.0, 0.0, 1.0);\n"
	"\t\t\tfloat d_jump = (abs(zx - lin_z) + abs(zy - lin_z)) / max(lin_z * 0.09, 0.12);\n"
	"\t\t\tfloat n_jump = 1.0 - clamp(dot(nc, n2), 0.0, 1.0);\n"
	"\t\t\tgeom_edge = max(geom_edge, clamp(d_jump * 0.7 + smoothstep(0.18, 0.65, n_jump) * 1.1, 0.0, 1.35));\n"
	"\t\t}\n"
	"\t\tfloat pulse_r = fract(spv3_extra.y * 0.35);\n"
	"\t\tfloat sonar = smoothstep(0.06, 0.0, abs(length(norm_uv * 2.0 - 1.0) - pulse_r * 1.65)) * (1.0 - pulse_r);\n"
	"\t\tfloat nv_gain = pow(max(lum, 0.002), 0.56) * 1.24 + 0.04;\n"
	"\t\tvec3 nv_rgb = mix(base * vec3(0.68, 0.86, 1.06), vec3(nv_gain * 0.62, nv_gain * 0.85, nv_gain * 1.08), 0.54);\n"
	"\t\tfloat scan = 0.985 + 0.015 * sin(gl_FragCoord.y * 1.57 + spv3_extra.y * 6.0);\n"
	"\t\tvec3 edge_tint = vec3(1.0, 0.78, 0.16) * (geom_edge * 1.05) + vec3(0.35, 0.78, 1.0) * (sonar * (0.28 + 0.45 * geom_edge));\n"
	"\t\tvec3 visr_col = nv_rgb * scan + edge_tint;\n"
	"\t\tcol = mix(col, visr_col, visr);\n"
	"\t\tcol += vec3(0.42, 0.82, 1.0) * (flare * 0.28);\n"
	"\t}\n"
	"\tif (thermal > 0.001)\n"
	"\t{\n"
	"\t\tvec2 step_uv = metrics.xy * 1.5;\n"
	"\t\tfloat lum = dot(col, vec3(0.299, 0.587, 0.114));\n"
	"\t\tfloat dx = abs(dot(sample_clamped(scene_uv + vec2(step_uv.x, 0.0)) - sample_clamped(scene_uv - vec2(step_uv.x, 0.0)), vec3(0.333)));\n"
	"\t\tfloat dy = abs(dot(sample_clamped(scene_uv + vec2(0.0, step_uv.y)) - sample_clamped(scene_uv - vec2(0.0, step_uv.y)), vec3(0.333)));\n"
	"\t\tfloat edge = smoothstep(0.04, 0.24, dx + dy);\n"
	"\t\tvec3 cold = vec3(0.06, 0.12, 0.36) + col * vec3(0.18, 0.28, 0.58);\n"
	"\t\tvec3 warm = mix(vec3(0.95, 0.35, 0.08), vec3(1.0, 0.95, 0.72), smoothstep(0.48, 0.92, lum));\n"
	"\t\tvec3 th_col = mix(cold, warm, smoothstep(0.16, 0.62, lum)) + vec3(1.0, 0.72, 0.25) * (edge * 0.65);\n"
	"\t\tcol = mix(col, th_col, thermal);\n"
	"\t}\n"
	"\tif (reflex > 0.001 || sprint > 0.001)\n"
	"\t{\n"
	"\t\tvec2 vnorm = norm_uv * 2.0 - 1.0;\n"
	"\t\tfloat rad = smoothstep(0.45, 1.05, length(vnorm));\n"
	"\t\tif (reflex > 0.001)\n"
	"\t\t\tcol = mix(col, col * 1.08 + vec3(0.04, 0.14, 0.22) * rad, reflex * 0.75);\n"
	"\t\tif (sprint > 0.001)\n"
	"\t\t\tcol = mix(col, col * (1.0 - rad * 0.14) + vec3(0.03, 0.08, 0.14) * rad, sprint * 0.60);\n"
	"\t}\n"
	"\n"
	"\tif (spv3_post_a.w > 0.001 && !has_native_visor)\n"
	"\t{\n"
	"\t\tvec2 p = norm_uv * 2.0 - 1.0;\n"
	"\t\tfloat lum_v = dot(col, vec3(0.299, 0.587, 0.114));\n"
	"\t\tfloat vis_fade = smoothstep(0.015, 0.09, lum_v);\n"
	"\t\tfloat rim = smoothstep(0.86, 1.24, length(p * vec2(0.82, 1.0)));\n"
	"\t\tfloat line = smoothstep(0.025, 0.0, abs(length(p * vec2(0.82, 1.0)) - 0.96));\n"
	"\t\tcol = col * (1.0 - rim * 0.18 * spv3_post_a.w) + vec3(0.08, 0.18, 0.28) * (line * 0.16 * spv3_post_a.w * vis_fade);\n"
	"\t}\n"
	"\tif (adaptive_hdr)\n"
	"\t{\n"
	"\t\tfloat adapted_lum = has_luma_tex ? clamp(textureLod(luma_texture, vec2(0.5), 0.0).r * 4.0, 0.03, 4.0) : 0.24;\n"
	"\t\tfloat auto_exp = clamp(0.24 / max(adapted_lum, 0.05), 0.55, 1.75);\n"
	"\t\tvec3 aces = aces_hill_fitted(max(col, vec3(0.0)) * auto_exp);\n"
	"\t\tcol = mix(col, aces, 0.48);\n"
	"\t}\n"
	"\tif (spv3_extra_b.y > 0.001)\n"
	"\t{\n"
	"\t\tfloat vig_d = length((norm_uv - 0.5) * vec2(1.15, 1.0));\n"
	"\t\tfloat vig = smoothstep(0.48, 1.18, vig_d);\n"
	"\t\tcol *= 1.0 - vig * (0.42 * clamp(spv3_extra_b.y, 0.0, 1.0));\n"
	"\t}\n"
	"\tif (spv3_post_c.x > 0.001)\n"
	"\t{\n"
	"\t\tfloat u1, u2;\n"
	"\t\tif (has_noise_tex)\n"
	"\t\t{\n"
	"\t\t\tvec2 nuv = norm_uv * vec2(8.0, 4.5) + vec2(fract(spv3_extra.y * 0.37), fract(spv3_extra.y * 0.61));\n"
	"\t\t\tvec2 ns = textureLod(noise_texture, nuv, 0.0).rg;\n"
	"\t\t\tu1 = max(ns.r, 0.001);\n"
	"\t\t\tu2 = ns.g;\n"
	"\t\t}\n"
	"\t\telse\n"
	"\t\t{\n"
	"\t\t\tu1 = max(fract(sin(dot(gl_FragCoord.xy + vec2(spv3_extra.y * 61.0), vec2(12.9898, 78.233))) * 43758.5453), 0.001);\n"
	"\t\t\tu2 = fract(sin(dot(gl_FragCoord.xy + vec2(spv3_extra.y * 37.0), vec2(39.346, 11.135))) * 24634.6345);\n"
	"\t\t}\n"
	"\t\tfloat gauss = sqrt(-2.0 * log(u1)) * cos(6.2831853 * u2);\n"
	"\t\tfloat luma = dot(col, vec3(0.2126, 0.7152, 0.0722));\n"
	"\t\tcol += gauss * (0.014 * spv3_post_c.x * clamp(1.0 - luma * 0.50, 0.0, 1.0));\n"
	"\t}\n"
	"\tif (abs(spv3_post_c.z - 1.0) > 0.005) /* gamma */\n"
	"\t{\n"
	"\t\tfloat inv_g = 1.0 / clamp(spv3_post_c.z, 0.5, 2.5);\n"
	"\t\tvec3 pos = max(col, vec3(0.0));\n"
	"\t\tcol = mix(vec3(0.0), pow(max(pos, vec3(1e-6)), vec3(inv_g)), step(vec3(1e-6), pos));\n"
	"\t}\n"
	"\tif (cb_mode > 0)\n"
	"\t{\n"
	"\t\tvec3 c = clamp(col, 0.0, 1.0);\n"
	"\t\tfloat L = 17.8824 * c.r + 43.5161 * c.g + 4.11935 * c.b;\n"
	"\t\tfloat M = 3.45565 * c.r + 27.1554 * c.g + 3.86714 * c.b;\n"
	"\t\tfloat S = 0.0299566 * c.r + 0.184309 * c.g + 1.46709 * c.b;\n"
	"\t\tfloat l = L, m = M, s = S;\n"
	"\t\tif (cb_mode == 1) l = 2.02344 * M - 2.52581 * S;\n"
	"\t\telse if (cb_mode == 2) m = 0.494207 * L + 1.24827 * S;\n"
	"\t\telse s = -0.395913 * L + 0.801109 * M;\n"
	"\t\tvec3 sim;\n"
	"\t\tsim.r = 0.0809444 * l - 0.130504 * m + 0.116721 * s;\n"
	"\t\tsim.g = -0.0102485 * l + 0.0540193 * m - 0.113615 * s;\n"
	"\t\tsim.b = -0.0003653 * l - 0.0041216 * m + 0.693511 * s;\n"
	"\t\tvec3 err = c - sim;\n"
	"\t\tvec3 corr = (cb_mode == 3)\n"
	"\t\t\t? vec3(err.r + 0.7 * err.b, err.g + 0.7 * err.b, 0.0)\n"
	"\t\t\t: vec3(0.0, 0.7 * err.r + err.g, 0.7 * err.r + err.b);\n"
	"\t\tcol = max(col + corr, vec3(0.0));\n"
	"\t}\n"
	"\tif (deband)\n"
	"\t{\n"
	"\t\tcol += (spv3_ign(gl_FragCoord.xy) - 0.5) / 255.0;\n"
	"\t}\n"
	"\tresult = vec4(max(col, vec3(0.0)), 1.0);\n"
	"}\n";

#ifndef HALO_GLES
/* the main functions of SMAA's passes, after SMAA.hlsl; its vertex
functions' offsets are found for each pixel */
static const char *const smaa_mains[] =
{
	/* edges */
	"uniform sampler2D color_texture;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 texcoord = gl_FragCoord.xy * metrics.xy;\n"
	"\tvec4 offset[3];\n"
	"\tSMAAEdgeDetectionVS(texcoord, offset);\n"
	"\tresult = vec4(SMAALumaEdgeDetectionPS(texcoord, offset, color_texture), 0.0, 0.0);\n"
	"}\n",
	/* weights */
	"uniform sampler2D edges_texture;\n"
	"uniform sampler2D area_texture;\n"
	"uniform sampler2D search_texture;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 texcoord = gl_FragCoord.xy * metrics.xy;\n"
	"\tvec2 pixcoord;\n"
	"\tvec4 offset[3];\n"
	"\tSMAABlendingWeightCalculationVS(texcoord, pixcoord, offset);\n"
	"\tresult = SMAABlendingWeightCalculationPS(texcoord, pixcoord, offset, edges_texture, area_texture,\n"
	"\t\tsearch_texture, vec4(0.0));\n"
	"}\n",
	/* blend */
	"uniform sampler2D color_texture;\n"
	"uniform sampler2D weights_texture;\n"
	"out vec4 result;\n"
	"\n"
	"void main()\n"
	"{\n"
	"\tvec2 texcoord = gl_FragCoord.xy * metrics.xy;\n"
	"\tvec4 offset;\n"
	"\tSMAANeighborhoodBlendingVS(texcoord, offset);\n"
	"\tresult = SMAANeighborhoodBlendingPS(texcoord, offset, color_texture, weights_texture);\n"
	"}\n",
};
#endif

/* SDR brightness retains some of the strongest channel so coloured fixtures
and plasma can contribute even when their luma is low. */
static const char *const bloom_brightness =
	"float brightness(vec3 c) {\n"
	"    return mix(dot(c, vec3(0.2126, 0.7152, 0.0722)), max(c.r, max(c.g, c.b)), 0.35);\n"
	"}\n";

/* Limit the light a very hot pixel lends to the halo. The original
floating-point pixel still reaches the tone mapper at full brightness. */
static const char hdr_bloom_source_light[] =
	"vec3 source_light(vec3 encoded) {\n"
	"    vec3 light = pow(max(encoded, vec3(0.0)), vec3(2.2));\n"
	"    float peak = max(light.r, max(light.g, light.b));\n"
	"    return light / (1.0 + 0.75 * max(peak - 1.0, 0.0));\n"
	"}\n";

static const char *const bloom_sources[] =
{
	"uniform sampler2D color_texture;\n"
	"uniform vec4 metrics;\n"
	"out vec4 result;\n"
	"void main() {\n"
	"    ivec2 start = ivec2(metrics.xy) + 4 * ivec2(gl_FragCoord.xy);\n"
	"    vec3 sum = vec3(0.0);\n"
	"    for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {\n"
	"        ivec2 p = min(start + ivec2(x,y), ivec2(metrics.zw) - 1);\n"
	"        vec3 c = texelFetch(color_texture, p, 0).rgb;\n"
	"#ifdef HDR_BLOOM\n"
	"        c = source_light(c);\n"
	"#endif\n"
	"        sum += c;\n"
	"    }\n"
	"    result = vec4(sum / 16.0, 1.0);\n"
	"}\n",
	"uniform sampler2D color_texture, wide_texture;\n"
	"uniform vec4 metrics;\n"
	"out vec4 result;\n"
	"void main() {\n"
	"    ivec2 start = ivec2(metrics.xy) + 4 * ivec2(gl_FragCoord.xy);\n"
	"    vec2 size = ceil((metrics.zw - metrics.xy) / 16.0);\n"
	"    vec2 p = clamp(gl_FragCoord.xy * 0.25, vec2(0.5), size - 0.5);\n"
	"    float surround = brightness(texture(wide_texture, p / vec2(textureSize(wide_texture, 0))).rgb);\n"
	"    vec3 sum = vec3(0.0);\n"
	"    for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {\n"
	"        ivec2 pixel = min(start + ivec2(x,y), ivec2(metrics.zw) - 1);\n"
	"        vec3 c = texelFetch(color_texture, pixel, 0).rgb;\n"
	"#ifdef HDR_BLOOM\n"
	"        c = source_light(c);\n"
	"        float b = brightness(c);\n"
	"        sum += c * smoothstep(0.07, 0.80, b) * smoothstep(0.015, 0.32, b - surround);\n"
	"#else\n"
	"        float b = brightness(c);\n"
	"        sum += c * smoothstep(0.30, 0.90, b) * smoothstep(0.06, 0.41, b - surround);\n"
	"#endif\n"
	"    }\n"
	"    result = vec4(sum / 16.0, 1.0);\n"
	"}\n",
	"uniform sampler2D color_texture;\n"
	"uniform vec4 metrics;\n"
	"uniform float sigma;\n"
	"out vec4 result;\n"
	"void main() {\n"
	"    ivec2 p = ivec2(gl_FragCoord.xy), step_texel = ivec2(metrics.xy);\n"
	"    ivec2 last = ivec2(metrics.zw) - 1;\n"
	"    vec3 sum = texelFetch(color_texture, p, 0).rgb;\n"
	"    float total = 1.0;\n"
	"    for (int i = 1; i <= int(ceil(3.0 * sigma)); ++i) {\n"
	"        float d = float(i) / sigma;\n"
	"        float w = exp(-0.5 * d * d);\n"
	"        sum += w * (texelFetch(color_texture, max(p - i * step_texel, ivec2(0)), 0).rgb\n"
	"                  + texelFetch(color_texture, min(p + i * step_texel, last), 0).rgb);\n"
	"        total += 2.0 * w;\n"
	"    }\n"
	"    result = vec4(sum / total, 1.0);\n"
	"}\n",
	"uniform float bloom_gain;\n"
	"uniform sampler2D color_texture, wide_texture, scene_texture;\n"
	"uniform vec4 metrics;\n"
	"out vec4 result;\n"
	"void main() {\n"
	"    vec2 p = (gl_FragCoord.xy - metrics.xy) * 0.25;\n"
	"    vec2 near_uv = clamp(p, vec2(0.5), metrics.zw - 0.5) / vec2(textureSize(color_texture, 0));\n"
	"    vec2 wide_uv = clamp(p * 0.25, vec2(0.5), ceil(metrics.zw * 0.25) - 0.5) / vec2(textureSize(wide_texture, 0));\n"
	"    vec3 glow = mix(texture(color_texture, near_uv).rgb, texture(wide_texture, wide_uv).rgb, 0.75);\n"
	"    float room = 1.0 - smoothstep(0.14, 0.69, brightness(texture(scene_texture, near_uv).rgb));\n"
	"    result = vec4(bloom_gain * room * glow, 1.0);\n"
	"}\n"
};

/* a program, its samplers given their texture units; 0 if it does not
build */
static GLuint program_build(int which)
{
	static const char *const names[NUMBER_OF_POST_PROGRAMS] =
	{
		"FXAA", "SMAA edge detection", "SMAA blending weight", "SMAA neighborhood blending",
		"HDR tone mapping", "HDR presentation", "HDR calibration", "shadow blur",
		"SPV3 bright pass", "SPV3 luma", "SPV3 blur", "SPV3 MXAO", "SPV3 AO blur",
		"SPV3 volumetric", "SPV3 SSR", "SPV3 post-process", "SPV3 visor", "SPV3 CTN",
		"bloom downsample", "bloom highlights", "bloom blur", "bloom composite",
		"HDR bloom scene", "HDR bloom highlights", "HDR bloom tone mapping"
	};
	static const struct
	{
		const char *name;
		GLint unit;
	} units[] =
	{
		{ "color_texture", 0 }, { "edges_texture", 0 }, { "area_texture", 1 },
		{ "search_texture", 2 }, { "weights_texture", 1 },
		{ "bloom_texture", 1 }, { "ao_texture", 2 }, { "depth_texture", 3 },
		{ "near_texture", 2 }, { "wide_texture", 1 }, { "scene_texture", 2 },
		{ "vol_texture", 4 }, { "ssr_texture", 5 },
		{ "luma_texture", 6 }, { "dirt_texture", 7 }, { "noise_texture", 8 },
	};
	struct xgpu_text text = { 0 };
	GLuint fragment_shader, program;
	unsigned long index;

	if (!post.vertex_shader)
	{
		shader_header(&text);
		xgpu_text_append(&text, "%s", vertex_source);
		post.vertex_shader = xgpu_compile_shader(GL_VERTEX_SHADER, text.buffer, "post-process");
		text.length = 0;
	}
	shader_header(&text);
	if (which == _post_program_fxaa)
	{
		xgpu_text_append(&text, "%s", fxaa_source);
	}
	else if (which == _post_program_tone_map || which == _post_program_hdr_bloom_tone_map)
	{
		if (which == _post_program_hdr_bloom_tone_map)
			xgpu_text_append(&text, "#define HDR_BLOOM\n%s%s", bloom_brightness, hdr_bloom_composite);
		xgpu_text_append(&text, "%s", tone_map_source);
	}
	else if (which == _post_program_present)
	{
		xgpu_text_append(&text, "%s", present_source);
	}
	else if (which == _post_program_fill)
	{
		xgpu_text_append(&text, "%s", fill_source);
	}
	else if (which == _post_program_shadow_blur)
	{
		xgpu_text_append(&text, "%s", shadow_blur_source);
	}
	else if (which == _post_program_spv3_bright)
	{
		xgpu_text_append(&text, "%s", spv3_bright_source);
	}
	else if (which == _post_program_spv3_luma)
	{
		xgpu_text_append(&text, "%s", spv3_luma_source);
	}
	else if (which == _post_program_spv3_blur)
	{
		xgpu_text_append(&text, "%s", spv3_blur_source);
	}
	else if (which == _post_program_spv3_mxao)
	{
		xgpu_text_append(&text, "%s", spv3_mxao_source);
	}
	else if (which == _post_program_spv3_ao_blur)
	{
		xgpu_text_append(&text, "%s", spv3_ao_blur_source);
	}
	else if (which == _post_program_spv3_volumetric)
	{
		xgpu_text_append(&text, "%s", spv3_volumetric_source);
	}
	else if (which == _post_program_spv3_ssr)
	{
		xgpu_text_append(&text, "%s", spv3_ssr_source);
	}
	else if (which == _post_program_spv3)
	{
		xgpu_text_append(&text, "%s", spv3_source);
	}
	else if (which == _post_program_hdr_bloom_scene || which == _post_program_hdr_bloom_extract)
	{
		int source = which == _post_program_hdr_bloom_scene ? _post_program_bloom_downsample : _post_program_bloom_extract;
		xgpu_text_append(&text, "#define HDR_BLOOM\n%s%s%s", bloom_brightness, hdr_bloom_source_light,
			bloom_sources[source - _post_program_bloom_downsample]);
	}
	else if (which >= _post_program_bloom_downsample && which <= _post_program_bloom_composite)
	{
		xgpu_text_append(&text, "%s", bloom_brightness);
		xgpu_text_append(&text, "%s", bloom_sources[which - _post_program_bloom_downsample]);
	}
	else if (which == _post_program_spv3_visor)
	{
		xgpu_text_append(&text, "%s", spv3_visor_source);
	}
	else if (which == _post_program_spv3_ctn)
	{
		xgpu_text_append(&text, "%s", spv3_ctn_source);
	}
#ifndef HALO_GLES
	else if (xgpu_smaa_shader_size)
	{
		xgpu_text_append(&text,
			"#define SMAA_GLSL_4 1\n"
			"uniform vec4 metrics;\n"
			"#define SMAA_RT_METRICS metrics\n"
			"#define SMAA_PRESET_HIGH 1\n"
			"%s\n%s",
			(const char *)xgpu_smaa_shader, smaa_mains[which - _post_program_smaa_edges]);
	}
#endif
	else
	{
		platform_log("anti-aliasing: the build has no SMAA");
		free(text.buffer);
		return 0;
	}
	fragment_shader = post.vertex_shader ?
		xgpu_compile_shader(GL_FRAGMENT_SHADER, text.buffer, names[which]) :
		0;
	free(text.buffer);
	if (!fragment_shader)
		return 0;
	program = xgpu_link_program(post.vertex_shader, fragment_shader, names[which]);
	glDeleteShader(fragment_shader);
	if (!program)
		return 0;
	glUseProgram(program);
	/* (a name the program does not have is location -1, which is ignored) */
	for (index = 0; index < sizeof(units) / sizeof(units[0]); index++)
		glUniform1i(glGetUniformLocation(program, units[index].name), units[index].unit);
	post.metrics[which] = glGetUniformLocation(program, "metrics");
	if (which == _post_program_bloom_blur)
		post.bloom_sigma = glGetUniformLocation(program, "sigma");
	if (which == _post_program_fxaa)
		post.bounds = glGetUniformLocation(program, "bounds");
	else if (which == _post_program_tone_map)
		post.tone = glGetUniformLocation(program, "tone");
	else if (which == _post_program_hdr_bloom_tone_map)
	{
		post.bloom_tone = glGetUniformLocation(program, "tone");
		post.bloom_view = glGetUniformLocation(program, "bloom_view");
	}
	else if (which == _post_program_present)
	{
		post.rectangle = glGetUniformLocation(program, "rectangle");
		post.scale = glGetUniformLocation(program, "scale");
	}
	else if (which == _post_program_fill)
	{
		post.fill_color = glGetUniformLocation(program, "color");
		post.fill_ring = glGetUniformLocation(program, "ring");
	}
	else if (which == _post_program_shadow_blur)
	{
		post.shadow_blur = glGetUniformLocation(program, "blur");
	}
	else if (which >= _post_program_spv3_bright && which <= _post_program_spv3_ctn)
	{
		post.spv3_bounds[which] = glGetUniformLocation(program, "bounds");
		post.spv3_params[which] = glGetUniformLocation(program, "spv3_params");
		post.spv3_extra[which] = glGetUniformLocation(program, "spv3_extra");
		post.spv3_post_a[which] = glGetUniformLocation(program, "spv3_post_a");
		post.spv3_post_b[which] = glGetUniformLocation(program, "spv3_post_b");
		post.spv3_post_c[which] = glGetUniformLocation(program, "spv3_post_c");
		post.spv3_post_d[which] = glGetUniformLocation(program, "spv3_post_d");
		post.spv3_sun[which] = glGetUniformLocation(program, "spv3_sun");
		post.spv3_sun_color[which] = glGetUniformLocation(program, "spv3_sun_color");
		post.spv3_extra_b[which] = glGetUniformLocation(program, "spv3_extra_b");
		post.spv3_prev_clip[which] = glGetUniformLocation(program, "spv3_prev_clip");
		if (which == _post_program_spv3_visor)
		{
			post.spv3_visor_rect = glGetUniformLocation(program, "spv3_visor_rect");
			post.spv3_visor_tint = glGetUniformLocation(program, "spv3_visor_tint");
			post.spv3_visor_fx = glGetUniformLocation(program, "spv3_visor_fx");
		}
		else if (which == _post_program_spv3_ctn)
		{
			post.spv3_ctn_rect = glGetUniformLocation(program, "spv3_visor_rect");
			post.spv3_ctn_tint = glGetUniformLocation(program, "spv3_visor_tint");
		}
	}
	return program;
}

/* ---------- textures */

static GLuint texture_new(GLenum format, unsigned long width, unsigned long height, GLenum data_format,
	const void *data)
{
	GLuint texture;

	glGenTextures(1, &texture);
	glBindTexture(GL_TEXTURE_2D, texture);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	/* (OpenGL ES takes a half float format's texels only as half floats) */
	glTexImage2D(GL_TEXTURE_2D, 0, (GLint)format, (GLsizei)width, (GLsizei)height, 0, data_format,
		format == GL_RGBA16F ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, data);
	return texture;
}

static GLuint framebuffer_new(GLuint texture)
{
	GLuint framebuffer;
	GLenum draw_buffer = GL_COLOR_ATTACHMENT0;

	glGenFramebuffers(1, &framebuffer);
	glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
	glDrawBuffers(1, &draw_buffer);
	return framebuffer;
}

/* the passes' textures, of the target's size (SMAA's only for SMAA); color
is the target's format, so that the copy is exact */
static void textures_fit(BOOL smaa, GLenum format, unsigned long width, unsigned long height)
{
	if (post.width != width || post.height != height || post.color_format != format)
	{
		GLuint textures[3] = { post.color, post.edges, post.weights };
		GLuint framebuffers[3] = { post.color_framebuffer, post.edges_framebuffer, post.weights_framebuffer };

		glDeleteFramebuffers(3, framebuffers);
		glDeleteTextures(3, textures);
		post.color = post.edges = post.weights = 0;
		post.width = width;
		post.height = height;
		post.color_format = format;
		post.color = texture_new(format, width, height, GL_RGBA, NULL);
		post.color_framebuffer = framebuffer_new(post.color);
	}
	if (smaa && !post.edges)
	{
		post.edges = texture_new(GL_RG8, width, height, GL_RG, NULL);
		post.weights = texture_new(GL_RGBA8, width, height, GL_RGBA, NULL);
		post.edges_framebuffer = framebuffer_new(post.edges);
		post.weights_framebuffer = framebuffer_new(post.weights);
	}
}

static void spv3_textures_fit(GLenum format, unsigned long width, unsigned long height,
	BOOL need_bloom, BOOL need_ao, BOOL need_vol, BOOL need_ssr)
{
	unsigned long hw = (width + 1UL) / 2UL;
	unsigned long hh = (height + 1UL) / 2UL;
	GLenum half_fmt = (format == GL_RGBA16F) ? GL_RGBA16F : GL_RGBA8;
#ifdef HALO_GLES
	GLenum luma_fmt = half_fmt;
#else
	GLenum luma_fmt = GL_RGBA16F;
#endif
	int w;

	if (hw < 1UL) hw = 1UL;
	if (hh < 1UL) hh = 1UL;

	if (post.spv3_half_width != hw || post.spv3_half_height != hh || post.spv3_half_format != half_fmt)
	{
		GLuint textures[6] = {
			post.spv3_half_a, post.spv3_half_b, post.spv3_ao_a, post.spv3_ao_b,
			post.spv3_vol, post.spv3_ssr
		};
		GLuint framebuffers[6] = {
			post.spv3_half_a_fbo, post.spv3_half_b_fbo, post.spv3_ao_a_fbo, post.spv3_ao_b_fbo,
			post.spv3_vol_fbo, post.spv3_ssr_fbo
		};

		glDeleteFramebuffers(6, framebuffers);
		glDeleteTextures(6, textures);
		post.spv3_half_a = post.spv3_half_b = post.spv3_ao_a = post.spv3_ao_b = 0;
		post.spv3_vol = post.spv3_ssr = 0;
		post.spv3_half_a_fbo = post.spv3_half_b_fbo = post.spv3_ao_a_fbo = post.spv3_ao_b_fbo = 0;
		post.spv3_vol_fbo = post.spv3_ssr_fbo = 0;
		post.spv3_half_width = hw;
		post.spv3_half_height = hh;
		post.spv3_half_format = half_fmt;
	}
	if (need_bloom && !post.spv3_half_a)
	{
		post.spv3_half_a = texture_new(half_fmt, hw, hh, GL_RGBA, NULL);
		post.spv3_half_b = texture_new(half_fmt, hw, hh, GL_RGBA, NULL);
		post.spv3_half_a_fbo = framebuffer_new(post.spv3_half_a);
		post.spv3_half_b_fbo = framebuffer_new(post.spv3_half_b);
	}
	if (need_ao && !post.spv3_ao_a)
	{
		post.spv3_ao_a = texture_new(GL_RGBA8, hw, hh, GL_RGBA, NULL);
		post.spv3_ao_b = texture_new(GL_RGBA8, hw, hh, GL_RGBA, NULL);
		post.spv3_ao_a_fbo = framebuffer_new(post.spv3_ao_a);
		post.spv3_ao_b_fbo = framebuffer_new(post.spv3_ao_b);
	}
	if (need_vol && !post.spv3_vol)
	{
		post.spv3_vol = texture_new(half_fmt, hw, hh, GL_RGBA, NULL);
		post.spv3_vol_fbo = framebuffer_new(post.spv3_vol);
	}
	if (need_ssr && !post.spv3_ssr)
	{
		post.spv3_ssr = texture_new(half_fmt, hw, hh, GL_RGBA, NULL);
		post.spv3_ssr_fbo = framebuffer_new(post.spv3_ssr);
	}
	if (post.spv3_luma_format != luma_fmt || !post.spv3_luma_a[0])
	{
		glDeleteFramebuffers(4, post.spv3_luma_a_fbo);
		glDeleteFramebuffers(4, post.spv3_luma_b_fbo);
		glDeleteTextures(4, post.spv3_luma_a);
		glDeleteTextures(4, post.spv3_luma_b);
		for (w = 0; w < 4; w++)
		{
			post.spv3_luma_a[w] = texture_new(luma_fmt, 1UL, 1UL, GL_RGBA, NULL);
			post.spv3_luma_b[w] = texture_new(luma_fmt, 1UL, 1UL, GL_RGBA, NULL);
			post.spv3_luma_a_fbo[w] = framebuffer_new(post.spv3_luma_a[w]);
			post.spv3_luma_b_fbo[w] = framebuffer_new(post.spv3_luma_b[w]);
			post.spv3_luma_valid[w] = FALSE;
			post.spv3_luma_index[w] = 0;
			post.spv3_prev_time_sec[w] = 0.0f;
		}
		post.spv3_luma_format = luma_fmt;
	}
	if (!post.spv3_depth_sampler)
	{
		glGenSamplers(1, &post.spv3_depth_sampler);
		glSamplerParameteri(post.spv3_depth_sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glSamplerParameteri(post.spv3_depth_sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glSamplerParameteri(post.spv3_depth_sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glSamplerParameteri(post.spv3_depth_sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glSamplerParameteri(post.spv3_depth_sampler, GL_TEXTURE_COMPARE_MODE, GL_NONE);
	}
	if (!post.spv3_repeat_sampler)
	{
		glGenSamplers(1, &post.spv3_repeat_sampler);
		glSamplerParameteri(post.spv3_repeat_sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glSamplerParameteri(post.spv3_repeat_sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glSamplerParameteri(post.spv3_repeat_sampler, GL_TEXTURE_WRAP_S, GL_REPEAT);
		glSamplerParameteri(post.spv3_repeat_sampler, GL_TEXTURE_WRAP_T, GL_REPEAT);
	}
}

#ifndef HALO_GLES
/* a lookup texture of SMAA's from its zlib stream; 0 if it does not
inflate */
static GLuint lookup_texture(const unsigned int *stream, unsigned long stream_size, GLenum format,
	GLenum data_format, unsigned long width, unsigned long height, unsigned long texel_size)
{
	uLongf size = (uLongf)(width * height * texel_size);
	unsigned char *texels = malloc(size);
	GLuint texture = 0;
	int result;

	if (!texels)
		return 0;
	result = uncompress(texels, &size, (const Bytef *)stream, (uLong)stream_size);
	/* (the size says whether it is whole, as with the game's zlib 1.1,
	which could stop short of saying the stream had ended) */
	if ((result == Z_OK || result == Z_BUF_ERROR) && size == (uLongf)(width * height * texel_size))
	{
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		texture = texture_new(format, width, height, data_format, texels);
	}
	free(texels);
	return texture;
}
#endif

/* ---------- the passes */

static void texture_bind(GLuint unit, GLuint texture)
{
	glActiveTexture(GL_TEXTURE0 + unit);
	glBindTexture(GL_TEXTURE_2D, texture);
	glBindSampler(unit, post.sampler);
}

/* a program's triangle drawn into a framebuffer over the rectangle;
color_only keeps the framebuffer's alpha */
static void pass_draw(int which, GLuint framebuffer, const GLint corners[4], BOOL color_only)
{
	float metrics[4];

	metrics[0] = 1.0f / (float)post.width;
	metrics[1] = 1.0f / (float)post.height;
	metrics[2] = (float)post.width;
	metrics[3] = (float)post.height;
	glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
	glViewport(corners[0], corners[1], corners[2] - corners[0], corners[3] - corners[1]);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, color_only ? GL_FALSE : GL_TRUE);
	glUseProgram(post.programs[which]);
	glUniform4fv(post.metrics[which], 1, metrics);
	glDrawArrays(GL_TRIANGLES, 0, 3);
}

/* an intermediate emptied, all of it, so that no edge of another window's
pass is found: SMAA's passes write only where there is an edge */
static void intermediate_clear(GLuint framebuffer)
{
	glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
	glClear(GL_COLOR_BUFFER_BIT);
}

/* the sampler and the vertex array every pass uses */
static void common_prepare(void)
{
	if (!post.sampler)
	{
		glGenSamplers(1, &post.sampler);
		glSamplerParameteri(post.sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glSamplerParameteri(post.sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glSamplerParameteri(post.sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glSamplerParameteri(post.sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glGenVertexArrays(1, &post.vertex_array);
	}
}

/* a set's programs, built if they are not; FALSE (and the set failed) if one
does not build */
static BOOL programs_prepare(int set, int first, int last)
{
	int which;

	if (post.failed[set])
		return FALSE;
	for (which = first; which <= last; which++)
	{
		if (!post.programs[which] && !(post.programs[which] = program_build(which)))
		{
			post.failed[set] = TRUE;
			return FALSE;
		}
	}
	common_prepare();
	return TRUE;
}

/* the state a pass draws in, whatever the game's was */
static void pass_state(void)
{
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_STENCIL_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_CULL_FACE);
	glDisable(GL_POLYGON_OFFSET_FILL);
#ifndef HALO_GLES
	glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
#endif
	glBindVertexArray(post.vertex_array);
}

/* the target's pixels over the rectangle into color, read while the target
is drawn into */
static void color_copy(GLuint framebuffer, const GLint corners[4])
{
	glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, post.color_framebuffer);
	glBlitFramebuffer(corners[0], corners[1], corners[2], corners[3], corners[0], corners[1], corners[2], corners[3],
		GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

BOOL xgpu_post_prepare(BOOL smaa)
{
	if (!(smaa ?
		programs_prepare(_post_set_smaa, _post_program_smaa_edges, _post_program_smaa_blend) :
		programs_prepare(_post_set_fxaa, _post_program_fxaa, _post_program_fxaa)))
	{
		return FALSE;
	}
#ifndef HALO_GLES
	if (smaa && !post.area)
	{
		post.area = lookup_texture(xgpu_smaa_area_texture, xgpu_smaa_area_texture_size, GL_RG8, GL_RG,
			160, 560, 2);
		post.search = lookup_texture(xgpu_smaa_search_texture, xgpu_smaa_search_texture_size, GL_R8, GL_RED,
			64, 16, 1);
		if (!post.area || !post.search)
		{
			platform_log("anti-aliasing: cannot inflate SMAA's lookup textures");
			post.failed[_post_set_smaa] = TRUE;
			return FALSE;
		}
	}
#endif
	return TRUE;
}

BOOL xgpu_post_prepare_hdr(void)
{
	return programs_prepare(_post_set_hdr, _post_program_tone_map, _post_program_present);
}

BOOL xgpu_post_prepare_bloom(BOOL hdr, float strength)
{
	GLuint program;
	BOOL ready;

	if (hdr)
		ready = programs_prepare(_post_set_hdr_bloom, _post_program_bloom_downsample, _post_program_bloom_downsample) &&
			programs_prepare(_post_set_hdr_bloom, _post_program_bloom_blur, _post_program_bloom_blur) &&
			programs_prepare(_post_set_hdr_bloom, _post_program_hdr_bloom_scene, _post_program_hdr_bloom_tone_map);
	else
		ready = programs_prepare(_post_set_bloom, _post_program_bloom_downsample, _post_program_bloom_composite);
	if (!ready)
		return FALSE;
	program = post.programs[hdr ? _post_program_hdr_bloom_tone_map : _post_program_bloom_composite];
	glUseProgram(program);
	glUniform1f(glGetUniformLocation(program, "bloom_gain"), (hdr ? 0.18f : 0.95f) * strength);
	return TRUE;
}

static void bloom_draw(int which, GLuint texture, GLuint framebuffer, float x, float y, float z, float w)
{
	float metrics[4] = { x, y, z, w };

	glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
	texture_bind(0, texture);
	glUseProgram(post.programs[which]);
	glUniform4fv(post.metrics[which], 1, metrics);
	glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void bloom_blur(int target, int scratch, GLsizei width, GLsizei height, float sigma)
{
	glUseProgram(post.programs[_post_program_bloom_blur]);
	glUniform1f(post.bloom_sigma, sigma);
	bloom_draw(_post_program_bloom_blur, post.bloom_textures[target], post.bloom_framebuffers[scratch], 1, 0, width, height);
	bloom_draw(_post_program_bloom_blur, post.bloom_textures[scratch], post.bloom_framebuffers[target], 0, 1, width, height);
}

BOOL xgpu_post_bloom(GLuint source_texture, GLuint destination, GLsizei width, GLsizei height, const GLint corners[4], BOOL hdr)
{
	GLsizei across = (corners[2] - corners[0] + 3) / 4;
	GLsizei down = (corners[3] - corners[1] + 3) / 4;
	GLsizei wide_width = (across + 3) / 4, wide_height = (down + 3) / 4;
	int i;

	int set = hdr ? _post_set_hdr_bloom : _post_set_bloom;
	GLenum format = hdr ? GL_RGBA16F : GL_RGBA8;

	if (post.failed[set])
		return FALSE;
	if (corners[2] <= corners[0] || corners[3] <= corners[1])
		return TRUE;
	/* size the scratch textures to the back buffer once for all the player views */
	width = (width + 3) / 4;
	height = (height + 3) / 4;
	if (width != post.bloom_width || height != post.bloom_height || format != post.bloom_format)
	{
		glDeleteFramebuffers(NUMBER_OF_BLOOM_TARGETS, post.bloom_framebuffers);
		glDeleteTextures(NUMBER_OF_BLOOM_TARGETS, post.bloom_textures);
		memset(post.bloom_framebuffers, 0, sizeof(post.bloom_framebuffers));
		memset(post.bloom_textures, 0, sizeof(post.bloom_textures));
		for (i = 0; i < NUMBER_OF_BLOOM_TARGETS; i++)
		{
			GLsizei w = i >= _bloom_wide ? (width + 3) / 4 : width;
			GLsizei h = i >= _bloom_wide ? (height + 3) / 4 : height;
			post.bloom_textures[i] = texture_new(format, w, h, GL_RGBA, NULL);
			post.bloom_framebuffers[i] = framebuffer_new(post.bloom_textures[i]);
			if (!post.bloom_framebuffers[i] || glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
			{
				platform_log("bloom: cannot allocate %dx%d render target", w, h);
				glDeleteFramebuffers(NUMBER_OF_BLOOM_TARGETS, post.bloom_framebuffers);
				glDeleteTextures(NUMBER_OF_BLOOM_TARGETS, post.bloom_textures);
				memset(post.bloom_framebuffers, 0, sizeof(post.bloom_framebuffers));
				memset(post.bloom_textures, 0, sizeof(post.bloom_textures));
				post.bloom_format = 0;
				post.failed[set] = TRUE;
				return FALSE;
			}
		}
		post.bloom_format = format;
		post.bloom_width = width;
		post.bloom_height = height;
	}
	pass_state();
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
	glViewport(0, 0, across, down);
	bloom_draw(hdr ? _post_program_hdr_bloom_scene : _post_program_bloom_downsample, source_texture, post.bloom_framebuffers[_bloom_scene],
		corners[0], corners[1], corners[2], corners[3]);
	/* Compare the highlight with its surroundings so pale walls and snow
	contribute less than an isolated fixture. Both broad blurs use the
	smaller targets; their radii follow the height of this player's view. */
	glViewport(0, 0, wide_width, wide_height);
	bloom_draw(_post_program_bloom_downsample, post.bloom_textures[_bloom_scene], post.bloom_framebuffers[_bloom_wide],
		0, 0, across, down);
	bloom_blur(_bloom_wide, _bloom_wide_scratch, wide_width, wide_height, 0.040f * down / 4.0f);
	glViewport(0, 0, across, down);
	texture_bind(1, post.bloom_textures[_bloom_wide]);
	bloom_draw(hdr ? _post_program_hdr_bloom_extract : _post_program_bloom_extract, source_texture, post.bloom_framebuffers[_bloom_highlights],
		corners[0], corners[1], corners[2], corners[3]);
	glViewport(0, 0, wide_width, wide_height);
	bloom_draw(_post_program_bloom_downsample, post.bloom_textures[_bloom_highlights], post.bloom_framebuffers[_bloom_wide],
		0, 0, across, down);
	bloom_blur(_bloom_wide, _bloom_wide_scratch, wide_width, wide_height, 0.030f * down / 4.0f);
	glViewport(0, 0, across, down);
	bloom_blur(_bloom_highlights, _bloom_near_scratch, across, down, 0.009f * down);
	/* HDR combines these two textures with the scene inside tone mapping. */
	if (hdr)
	{
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		return TRUE;
	}
	/* the light uses each channel's remaining SDR headroom; blending into
	the original target also preserves the individual samples with MSAA */
	glViewport(corners[0], corners[1], corners[2] - corners[0], corners[3] - corners[1]);
	glEnable(GL_BLEND);
	glBlendEquation(GL_FUNC_ADD);
	glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE);
	texture_bind(1, post.bloom_textures[_bloom_wide]);
	texture_bind(2, post.bloom_textures[_bloom_scene]);
	bloom_draw(_post_program_bloom_composite, post.bloom_textures[_bloom_highlights], destination, corners[0], corners[1], across, down);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	return TRUE;
}

BOOL xgpu_post_anti_alias(BOOL smaa, GLuint framebuffer, GLenum format, unsigned long width,
	unsigned long height, const GLint corners[4])
{
	/* (made already, as the setting was chosen) */
	if (!xgpu_post_prepare(smaa))
		return FALSE;
	textures_fit(smaa, format, width, height);
	pass_state();
	color_copy(framebuffer, corners);

	if (!smaa)
	{
		float bounds[4];

		/* (split screen: no texel of the next window is read) */
		bounds[0] = ((float)corners[0] + 0.5f) / (float)width;
		bounds[1] = ((float)corners[1] + 0.5f) / (float)height;
		bounds[2] = ((float)corners[2] - 0.5f) / (float)width;
		bounds[3] = ((float)corners[3] - 0.5f) / (float)height;
		texture_bind(0, post.color);
		glUseProgram(post.programs[_post_program_fxaa]);
		glUniform4fv(post.bounds, 1, bounds);
		pass_draw(_post_program_fxaa, framebuffer, corners, TRUE);
	}
	else
	{
		intermediate_clear(post.edges_framebuffer);
		texture_bind(0, post.color);
		pass_draw(_post_program_smaa_edges, post.edges_framebuffer, corners, FALSE);

		intermediate_clear(post.weights_framebuffer);
		texture_bind(0, post.edges);
		texture_bind(1, post.area);
		texture_bind(2, post.search);
		pass_draw(_post_program_smaa_weights, post.weights_framebuffer, corners, FALSE);

		texture_bind(0, post.color);
		texture_bind(1, post.weights);
		pass_draw(_post_program_smaa_blend, framebuffer, corners, TRUE);
	}
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	return TRUE;
}

BOOL xgpu_post_tone_map(GLuint source, GLuint source_texture, GLuint destination, unsigned long width, unsigned long height,
	const GLint corners[4], const struct xgpu_tone_mapping *tone_mapping, BOOL bloom)
{
	int program = bloom ? _post_program_hdr_bloom_tone_map : _post_program_tone_map;
	float tone[4];

	if (!xgpu_post_prepare_hdr())
		return FALSE;
	textures_fit(FALSE, GL_RGBA16F, width, height);
	pass_state();
	if (destination == source)
	{
		/* (a pass cannot read the texture it draws into) */
		color_copy(source, corners);
		source_texture = post.color;
	}

	tone[0] = (float)tone_mapping->curve;
	tone[1] = tone_mapping->exposure;
	tone[2] = tone_mapping->peak;
	tone[3] = tone_mapping->paper;
	texture_bind(0, source_texture);
	glUseProgram(post.programs[program]);
	if (bloom)
	{
		float view[4] = { corners[0], corners[1], (corners[2] - corners[0] + 3) / 4, (corners[3] - corners[1] + 3) / 4 };

		texture_bind(1, post.bloom_textures[_bloom_wide]);
		texture_bind(2, post.bloom_textures[_bloom_highlights]);
		glUniform4fv(post.bloom_view, 1, view);
	}
	glUniform4fv(bloom ? post.bloom_tone : post.tone, 1, tone);
	pass_draw(program, destination, corners, TRUE);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	return TRUE;
}

BOOL xgpu_post_present(GLuint texture, int x, int y, int width, int height, float scale)
{
	float rectangle[4];

	if (!xgpu_post_prepare_hdr() || width <= 0 || height <= 0)
		return FALSE;
	pass_state();
	rectangle[0] = (float)x;
	rectangle[1] = (float)y;
	rectangle[2] = 1.0f / (float)width;
	rectangle[3] = 1.0f / (float)height;
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(x, y, width, height);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	texture_bind(0, texture);
	glUseProgram(post.programs[_post_program_present]);
	glUniform4fv(post.rectangle, 1, rectangle);
	glUniform1f(post.scale, scale);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	return TRUE;
}

BOOL xgpu_post_fill(const GLint corners[4], const float color[3], const float ring[4])
{
	float values[4];

	if (!programs_prepare(_post_set_fill, _post_program_fill, _post_program_fill))
		return FALSE;
	if (corners[2] <= corners[0] || corners[3] <= corners[1])
		return TRUE;
	pass_state();
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(corners[0], corners[1], corners[2] - corners[0], corners[3] - corners[1]);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glUseProgram(post.programs[_post_program_fill]);
	values[0] = color[0];
	values[1] = color[1];
	values[2] = color[2];
	values[3] = 1.0f;
	glUniform4fv(post.fill_color, 1, values);
	glUniform4fv(post.fill_ring, 1, ring);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	return TRUE;
}

#ifndef HALO_GLES
BOOL xgpu_post_shadow_blur(GLuint source_texture, unsigned long source_width, GLuint destination_texture,
	GLuint destination, unsigned long width, unsigned long height, long scale)
{
	static const float border[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	float metrics[4];
	float blur[4];
	int slot = 0;

	if (scale < 2 || scale > 8 || (source_width != width && source_width != 2 * width) ||
		!programs_prepare(_post_set_shadow_blur, _post_program_shadow_blur, _post_program_shadow_blur))
	{
		return FALSE;
	}
	while ((1L << slot) < scale)
		slot++;
	if (!post.shadow_sampler)
	{
		glGenSamplers(1, &post.shadow_sampler);
		glSamplerParameteri(post.shadow_sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glSamplerParameteri(post.shadow_sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glSamplerParameteri(post.shadow_sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
		glSamplerParameteri(post.shadow_sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
		glSamplerParameterfv(post.shadow_sampler, GL_TEXTURE_BORDER_COLOR, border);
	}
	if (post.shadow_widths[slot] != width)
	{
		glDeleteFramebuffers(1, &post.shadow_framebuffers[slot]);
		glDeleteTextures(1, &post.shadow_textures[slot]);
		post.shadow_textures[slot] = texture_new(GL_RGBA8, width, height, GL_RGBA, NULL);
		post.shadow_framebuffers[slot] = framebuffer_new(post.shadow_textures[slot]);
		post.shadow_widths[slot] = width;
	}
	pass_state();
	/* (the maps' alpha is left as it is, as the game's blur leaves it) */
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
	glUseProgram(post.programs[_post_program_shadow_blur]);
	metrics[0] = 1.0f / (float)width;
	metrics[1] = 1.0f / (float)height;
	metrics[2] = (float)width;
	metrics[3] = (float)height;
	glUniform4fv(post.metrics[_post_program_shadow_blur], 1, metrics);
	glViewport(0, 0, (GLsizei)width, (GLsizei)height);
	glActiveTexture(GL_TEXTURE0);
	glBindSampler(0, post.shadow_sampler);

	/* a source twice the size averaged down into the destination: a scale
	of a half is the one tap, at each destination texel's middle, between
	four of the source's, which the linear filter averages */
	if (source_width != width)
	{
		blur[0] = 0.0f;
		blur[1] = 0.0f;
		blur[2] = 0.5f;
		blur[3] = 0.0f;
		glUniform4fv(post.shadow_blur, 1, blur);
		glBindTexture(GL_TEXTURE_2D, source_texture);
		glBindFramebuffer(GL_FRAMEBUFFER, destination);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		source_texture = destination_texture;
	}

	/* across, into the pass's texture */
	blur[0] = metrics[0];
	blur[1] = 0.0f;
	blur[2] = (float)scale;
	blur[3] = 0.0f;
	glUniform4fv(post.shadow_blur, 1, blur);
	glBindTexture(GL_TEXTURE_2D, source_texture);
	glBindFramebuffer(GL_FRAMEBUFFER, post.shadow_framebuffers[slot]);
	glDrawArrays(GL_TRIANGLES, 0, 3);

	/* down, into the destination */
	blur[0] = 0.0f;
	blur[1] = metrics[1];
	glUniform4fv(post.shadow_blur, 1, blur);
	glBindTexture(GL_TEXTURE_2D, post.shadow_textures[slot]);
	glBindFramebuffer(GL_FRAMEBUFFER, destination);
	glDrawArrays(GL_TRIANGLES, 0, 3);

	glBindSampler(0, 0);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	return TRUE;
}
#endif

void xgpu_post_spv3_reset(void)
{
	int w;

	for (w = 0; w < 4; w++)
	{
		post.spv3_luma_valid[w] = FALSE;
		post.spv3_luma_index[w] = 0;
		post.spv3_prev_time_sec[w] = 0.0f;
	}
}

BOOL xgpu_post_spv3(GLuint source, GLuint source_texture, GLuint destination, GLenum format,
	unsigned long width, unsigned long height, const GLint corners[4],
	GLuint depth_texture, const GLuint visor_textures[XGPU_SPV3_VISOR_LAYERS],
	GLuint aa_icon_texture, const GLuint ctn_textures[2],
	GLuint lens_dirt_texture, GLuint noise_texture,
	const struct xgpu_spv3_post_params *params)
{
	struct spv3_visor_layer_layout
	{
		float x0, y0, x1, y1;
		float alpha;
		BOOL additive;
	};
	static const struct spv3_visor_layer_layout visor_layout[XGPU_SPV3_VISOR_LAYERS] =
	{
		{ 0.00f, 0.00f, 1.00f, 1.00f, 0.72f, FALSE }, /* 0: centralhelmetbit */
		{ 0.00f, 0.50f, 0.36f, 1.00f, 0.85f, FALSE }, /* 1: buttomlefthelmetbit */
		{ 0.64f, 0.50f, 1.00f, 1.00f, 0.85f, FALSE }, /* 2: buttomrighthelmetbit */
		{ 0.00f, 0.75f, 1.00f, 1.00f, 0.80f, FALSE }, /* 3: buttomhelmetbit (1,4) */
		{ 0.00f, 0.00f, 1.00f, 0.24f, 0.75f, FALSE }, /* 4: topvisorlines (1,4) */
		{ 0.00f, 0.50f, 0.38f, 1.00f, 0.70f, FALSE }, /* 5: buttomleftvisorlines (2,2) */
		{ 0.62f, 0.50f, 1.00f, 1.00f, 0.70f, FALSE }, /* 6: buttomrightvisorlines (2,2) */
		{ 0.25f, 0.72f, 0.75f, 1.00f, 0.70f, FALSE }, /* 7: buttomvisorlines (3,4) */
		{ 0.00f, 0.00f, 1.00f, 0.22f, 0.62f, FALSE }, /* 8: topvisorholo (1,4) */
		{ 0.00f, 0.50f, 0.38f, 1.00f, 0.58f, FALSE }, /* 9: buttomleftvisorholo (2,2) */
		{ 0.62f, 0.50f, 1.00f, 1.00f, 0.58f, FALSE }, /* 10: buttomrightvisorholo (2,2) */
		{ 0.05f, 0.86f, 0.95f, 1.00f, 0.68f, FALSE }, /* 11: buttomvisorholo (1,8) */
		{ 0.00f, 0.00f, 1.00f, 0.20f, 0.95f, TRUE  }, /* 12: alert */
	};
	float bounds[4], half_bounds[4], ability[4], extra[4], extra_b[4], post_a[4], post_b[4], post_c[4], post_d[4], half_metrics[4];
	GLint half_corners[4];
	BOOL need_bloom, need_ao, has_depth, need_vol, need_ssr, need_luma, has_native_visor, has_aa_icon, has_ctn;
	GLuint luma_curr_tex = 0;
	int flags, i, win;
	float delta_t;

	if (!params || !programs_prepare(_post_set_spv3, _post_program_spv3_bright, _post_program_spv3_ctn))
		return FALSE;
	win = (params->window_index >= 0 && params->window_index < 4) ? params->window_index : 0;
	textures_fit(FALSE, format, width, height);
	has_depth = (params->gbuffer_enabled && depth_texture != 0);
	need_vol = (params->volumetric > 0.001f);
	need_ssr = (has_depth && params->ssr > 0.001f);
	need_bloom = (params->bloom > 0.001f || params->lens_flare > 0.001f || params->lens_dirt > 0.001f || need_vol);
	need_ao = (has_depth && params->mxao_level > 0);
	need_luma = (params->adaptive_hdr > 0.001f);
	spv3_textures_fit(format, width, height, need_bloom, need_ao, need_vol, need_ssr);
	has_native_visor = FALSE;
	if (params->visor > 0.001f && visor_textures)
	{
		for (i = 0; i < XGPU_SPV3_VISOR_LAYERS; i++)
		{
			if (visor_textures[i] != 0)
			{
				has_native_visor = TRUE;
				break;
			}
		}
	}
	has_aa_icon = (aa_icon_texture != 0 && params->aa_icon_alpha > 0.001f);
	has_ctn = (ctn_textures && ctn_textures[0] != 0 && ctn_textures[1] != 0 && params->ctn_alpha > 0.001f);
	pass_state();
	if (destination == source)
	{
		color_copy(source, corners);
		source_texture = post.color;
	}

	bounds[0] = ((float)corners[0] + 0.5f) / (float)width;
	bounds[1] = ((float)corners[1] + 0.5f) / (float)height;
	bounds[2] = ((float)corners[2] - 0.5f) / (float)width;
	bounds[3] = ((float)corners[3] - 0.5f) / (float)height;

	half_corners[0] = corners[0] / 2;
	half_corners[1] = corners[1] / 2;
	half_corners[2] = (corners[2] + 1) / 2;
	half_corners[3] = (corners[3] + 1) / 2;
	if (half_corners[2] > (GLint)post.spv3_half_width) half_corners[2] = (GLint)post.spv3_half_width;
	if (half_corners[3] > (GLint)post.spv3_half_height) half_corners[3] = (GLint)post.spv3_half_height;
	if (half_corners[2] <= half_corners[0]) half_corners[2] = half_corners[0] + 1;
	if (half_corners[3] <= half_corners[1]) half_corners[3] = half_corners[1] + 1;
	half_bounds[0] = ((float)half_corners[0] + 0.5f) / (float)post.spv3_half_width;
	half_bounds[1] = ((float)half_corners[1] + 0.5f) / (float)post.spv3_half_height;
	half_bounds[2] = ((float)half_corners[2] - 0.5f) / (float)post.spv3_half_width;
	half_bounds[3] = ((float)half_corners[3] - 0.5f) / (float)post.spv3_half_height;
	half_metrics[0] = 1.0f / (float)post.spv3_half_width;
	half_metrics[1] = 1.0f / (float)post.spv3_half_height;
	half_metrics[2] = (float)post.spv3_half_width;
	half_metrics[3] = (float)post.spv3_half_height;

	ability[0] = params->visr;
	ability[1] = params->visr_flare;
	ability[2] = params->thermal;
	ability[3] = params->reflex;
	extra[0] = params->sprint;
	extra[1] = params->time_sec;
	extra[2] = (float)(corners[2] - corners[0]);
	extra[3] = (float)(corners[3] - corners[1]);
	post_a[0] = params->bloom;
	post_a[1] = params->lens_flare;
	post_a[2] = params->lens_dirt;
	post_a[3] = params->visor;
	post_c[0] = params->film_grain;
	post_c[1] = params->sharpening;
	post_c[2] = params->gamma;
	post_c[3] = params->bloom_exposure;
	post_d[0] = params->tan_half_fov_x > 0.05f ? params->tan_half_fov_x : 0.9f;
	post_d[1] = params->tan_half_fov_y > 0.05f ? params->tan_half_fov_y : 0.55f;
	post_d[2] = params->volumetric;
	post_d[3] = params->ssr;

	flags = (params->mxao_level & 3) |
		((params->dof_level & 3) << 2) |
		((params->motion_blur_level & 3) << 4) |
		((params->colorblind_mode & 3) << 6) |
		(has_depth ? 256 : 0) |
		((has_depth && params->has_prev_camera) ? 512 : 0) |
		(params->adaptive_hdr > 0.001f ? 1024 : 0) |
		(params->deband > 0.001f ? 2048 : 0) |
		(has_native_visor ? 4096 : 0) |
		(need_vol ? 8192 : 0) |
		(need_ssr ? 16384 : 0) |
		(need_luma ? 32768 : 0) |
		(lens_dirt_texture != 0 ? 65536 : 0) |
		(noise_texture != 0 ? 131072 : 0);
	post_b[0] = params->z_near;
	post_b[1] = params->z_far;
	post_b[2] = params->reversed_depth ? 1.0f : 0.0f;
	post_b[3] = (float)flags;

	extra_b[0] = params->rain;
	extra_b[1] = params->vignette;
	delta_t = (post.spv3_prev_time_sec[win] > 0.0f && params->time_sec > post.spv3_prev_time_sec[win]) ?
		(params->time_sec - post.spv3_prev_time_sec[win]) : (1.0f / 60.0f);
	if (delta_t <= 0.0f || delta_t > 1.0f)
		delta_t = 1.0f / 60.0f;
	extra_b[2] = delta_t;
	extra_b[3] = post.spv3_luma_valid[win] ? 1.0f : 0.0f;
	post.spv3_prev_time_sec[win] = params->time_sec;

	if (need_luma && post.programs[_post_program_spv3_luma])
	{
		int next_idx = post.spv3_luma_index[win] ^ 1;
		GLuint prev_tex = post.spv3_luma_index[win] ? post.spv3_luma_b[win] : post.spv3_luma_a[win];
		GLuint next_fbo = next_idx ? post.spv3_luma_b_fbo[win] : post.spv3_luma_a_fbo[win];
		luma_curr_tex = next_idx ? post.spv3_luma_b[win] : post.spv3_luma_a[win];

		glBindFramebuffer(GL_FRAMEBUFFER, next_fbo);
		glViewport(0, 0, 1, 1);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		texture_bind(0, source_texture);
		texture_bind(6, prev_tex);
		glUseProgram(post.programs[_post_program_spv3_luma]);
		glUniform4fv(post.spv3_bounds[_post_program_spv3_luma], 1, bounds);
		glUniform4fv(post.spv3_extra_b[_post_program_spv3_luma], 1, extra_b);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		post.spv3_luma_index[win] = next_idx;
		post.spv3_luma_valid[win] = TRUE;
	}
	else
	{
		post.spv3_luma_valid[win] = FALSE;
	}

	if (need_bloom)
	{
		float dir_x[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
		float dir_y[4] = { 0.0f, 1.0f, 0.0f, 0.0f };
		float exp_vec[4];

		exp_vec[0] = params->bloom_exposure;
		exp_vec[1] = exp_vec[2] = exp_vec[3] = 0.0f;

		glBindFramebuffer(GL_FRAMEBUFFER, post.spv3_half_a_fbo);
		glViewport(half_corners[0], half_corners[1], half_corners[2] - half_corners[0], half_corners[3] - half_corners[1]);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		texture_bind(0, source_texture);
		glUseProgram(post.programs[_post_program_spv3_bright]);
		glUniform4fv(post.metrics[_post_program_spv3_bright], 1, half_metrics);
		glUniform4fv(post.spv3_bounds[_post_program_spv3_bright], 1, bounds);
		glUniform4fv(post.spv3_post_a[_post_program_spv3_bright], 1, exp_vec);
		glDrawArrays(GL_TRIANGLES, 0, 3);

		glBindFramebuffer(GL_FRAMEBUFFER, post.spv3_half_b_fbo);
		texture_bind(0, post.spv3_half_a);
		glUseProgram(post.programs[_post_program_spv3_blur]);
		glUniform4fv(post.metrics[_post_program_spv3_blur], 1, half_metrics);
		glUniform4fv(post.spv3_bounds[_post_program_spv3_blur], 1, half_bounds);
		glUniform4fv(post.spv3_post_a[_post_program_spv3_blur], 1, dir_x);
		glDrawArrays(GL_TRIANGLES, 0, 3);

		glBindFramebuffer(GL_FRAMEBUFFER, post.spv3_half_a_fbo);
		texture_bind(0, post.spv3_half_b);
		glUniform4fv(post.spv3_post_a[_post_program_spv3_blur], 1, dir_y);
		glDrawArrays(GL_TRIANGLES, 0, 3);
	}

	if (need_ao)
	{
		float mxao_vec[4];
		mxao_vec[0] = params->z_near;
		mxao_vec[1] = params->z_far;
		mxao_vec[2] = params->reversed_depth ? 1.0f : 0.0f;
		mxao_vec[3] = (float)params->mxao_level;

		glBindFramebuffer(GL_FRAMEBUFFER, post.spv3_ao_a_fbo);
		glViewport(half_corners[0], half_corners[1], half_corners[2] - half_corners[0], half_corners[3] - half_corners[1]);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		glActiveTexture(GL_TEXTURE3);
		glBindTexture(GL_TEXTURE_2D, depth_texture);
		glBindSampler(3, post.spv3_depth_sampler);
		glUseProgram(post.programs[_post_program_spv3_mxao]);
		glUniform4fv(post.metrics[_post_program_spv3_mxao], 1, half_metrics);
		glUniform4fv(post.spv3_bounds[_post_program_spv3_mxao], 1, bounds);
		glUniform4fv(post.spv3_post_b[_post_program_spv3_mxao], 1, mxao_vec);
		glDrawArrays(GL_TRIANGLES, 0, 3);

		glBindFramebuffer(GL_FRAMEBUFFER, post.spv3_ao_b_fbo);
		texture_bind(2, post.spv3_ao_a);
		glUseProgram(post.programs[_post_program_spv3_ao_blur]);
		glUniform4fv(post.metrics[_post_program_spv3_ao_blur], 1, half_metrics);
		glUniform4fv(post.spv3_bounds[_post_program_spv3_ao_blur], 1, half_bounds);
		glDrawArrays(GL_TRIANGLES, 0, 3);
	}

	if (need_vol)
	{
		float vol_b[4], sun_col[4];
		vol_b[0] = params->z_near;
		vol_b[1] = params->z_far;
		vol_b[2] = params->reversed_depth ? 1.0f : 0.0f;
		vol_b[3] = has_depth ? 1.0f : 0.0f;
		sun_col[0] = params->sun_color[0];
		sun_col[1] = params->sun_color[1];
		sun_col[2] = params->sun_color[2];
		sun_col[3] = (params->sun_color[0] > 0.01f || params->sun_color[1] > 0.01f || params->sun_color[2] > 0.01f) ? 1.0f : 0.0f;

		glBindFramebuffer(GL_FRAMEBUFFER, post.spv3_vol_fbo);
		glViewport(half_corners[0], half_corners[1], half_corners[2] - half_corners[0], half_corners[3] - half_corners[1]);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		texture_bind(0, source_texture);
		texture_bind(1, need_bloom ? post.spv3_half_a : source_texture);
		if (has_depth)
		{
			glActiveTexture(GL_TEXTURE3);
			glBindTexture(GL_TEXTURE_2D, depth_texture);
			glBindSampler(3, post.spv3_depth_sampler);
		}
		else
		{
			texture_bind(3, source_texture);
		}
		glUseProgram(post.programs[_post_program_spv3_volumetric]);
		glUniform4fv(post.metrics[_post_program_spv3_volumetric], 1, half_metrics);
		glUniform4fv(post.spv3_bounds[_post_program_spv3_volumetric], 1, bounds);
		glUniform4fv(post.spv3_post_b[_post_program_spv3_volumetric], 1, vol_b);
		glUniform4fv(post.spv3_sun[_post_program_spv3_volumetric], 1, params->sun_screen);
		if (post.spv3_sun_color[_post_program_spv3_volumetric] >= 0)
			glUniform4fv(post.spv3_sun_color[_post_program_spv3_volumetric], 1, sun_col);
		glDrawArrays(GL_TRIANGLES, 0, 3);
	}

	if (need_ssr)
	{
		float ssr_b[4];
		ssr_b[0] = params->z_near;
		ssr_b[1] = params->z_far;
		ssr_b[2] = params->reversed_depth ? 1.0f : 0.0f;
		ssr_b[3] = has_depth ? 1.0f : 0.0f;

		glBindFramebuffer(GL_FRAMEBUFFER, post.spv3_ssr_fbo);
		glViewport(half_corners[0], half_corners[1], half_corners[2] - half_corners[0], half_corners[3] - half_corners[1]);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		texture_bind(0, source_texture);
		glActiveTexture(GL_TEXTURE3);
		glBindTexture(GL_TEXTURE_2D, depth_texture);
		glBindSampler(3, post.spv3_depth_sampler);
		glUseProgram(post.programs[_post_program_spv3_ssr]);
		glUniform4fv(post.metrics[_post_program_spv3_ssr], 1, half_metrics);
		glUniform4fv(post.spv3_bounds[_post_program_spv3_ssr], 1, bounds);
		glUniform4fv(post.spv3_post_b[_post_program_spv3_ssr], 1, ssr_b);
		glUniform4fv(post.spv3_post_d[_post_program_spv3_ssr], 1, post_d);
		glDrawArrays(GL_TRIANGLES, 0, 3);
	}

	texture_bind(0, source_texture);
	texture_bind(1, need_bloom ? post.spv3_half_a : source_texture);
	texture_bind(2, need_ao ? post.spv3_ao_b : source_texture);
	if (has_depth)
	{
		glActiveTexture(GL_TEXTURE3);
		glBindTexture(GL_TEXTURE_2D, depth_texture);
		glBindSampler(3, post.spv3_depth_sampler);
	}
	else
	{
		texture_bind(3, source_texture);
	}
	texture_bind(4, need_vol ? post.spv3_vol : source_texture);
	texture_bind(5, need_ssr ? post.spv3_ssr : source_texture);
	texture_bind(6, (need_luma && luma_curr_tex) ? luma_curr_tex : source_texture);
	texture_bind(7, lens_dirt_texture ? lens_dirt_texture : source_texture);
	if (noise_texture)
	{
		glActiveTexture(GL_TEXTURE8);
		glBindTexture(GL_TEXTURE_2D, noise_texture);
		glBindSampler(8, post.spv3_repeat_sampler);
	}
	else
	{
		texture_bind(8, source_texture);
	}
	glUseProgram(post.programs[_post_program_spv3]);
	glUniform4fv(post.spv3_bounds[_post_program_spv3], 1, bounds);
	glUniform4fv(post.spv3_params[_post_program_spv3], 1, ability);
	glUniform4fv(post.spv3_extra[_post_program_spv3], 1, extra);
	if (post.spv3_extra_b[_post_program_spv3] >= 0)
		glUniform4fv(post.spv3_extra_b[_post_program_spv3], 1, extra_b);
	glUniform4fv(post.spv3_post_a[_post_program_spv3], 1, post_a);
	glUniform4fv(post.spv3_post_b[_post_program_spv3], 1, post_b);
	glUniform4fv(post.spv3_post_c[_post_program_spv3], 1, post_c);
	glUniform4fv(post.spv3_post_d[_post_program_spv3], 1, post_d);
	if (post.spv3_prev_clip[_post_program_spv3] >= 0)
		glUniformMatrix4fv(post.spv3_prev_clip[_post_program_spv3], 1, GL_FALSE, params->curr_to_prev_clip);
	pass_draw(_post_program_spv3, destination, corners, TRUE);

	if (has_native_visor || has_aa_icon || has_ctn)
	{
		float full_metrics[4];
		float tint[4];
		float fx[4];
		float rect[4];
		float vp_w = (float)(corners[2] - corners[0]);
		float vp_h = (float)(corners[3] - corners[1]);
		float aspect = vp_h > 1.0f ? (vp_w / vp_h) : (16.0f / 9.0f);

		full_metrics[0] = 1.0f / (float)width;
		full_metrics[1] = 1.0f / (float)height;
		full_metrics[2] = (float)width;
		full_metrics[3] = (float)height;
		glBindFramebuffer(GL_FRAMEBUFFER, destination);
		glViewport(corners[0], corners[1], corners[2] - corners[0], corners[3] - corners[1]);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
		glEnable(GL_BLEND);
		glBlendEquation(GL_FUNC_ADD);

		if (has_native_visor || has_aa_icon)
		{
			glUseProgram(post.programs[_post_program_spv3_visor]);
			glUniform4fv(post.metrics[_post_program_spv3_visor], 1, full_metrics);
			glUniform4fv(post.spv3_bounds[_post_program_spv3_visor], 1, bounds);
		}

		if (has_native_visor)
		{
			for (i = 0; i < XGPU_SPV3_VISOR_LAYERS; i++)
			{
				float a_scale = visor_layout[i].alpha * params->visor;
				float sway_mul = (i <= 3) ? 1.0f : (i >= 8 && i <= 11) ? 1.35f : 0.65f;
				float bob_mul = (i <= 3) ? 1.0f : (i >= 8 && i <= 11) ? 0.80f : 0.50f;

				if (!visor_textures[i])
					continue;
				if (visor_layout[i].additive)
				{
					float pulse;
					if (params->visor_alert <= 0.01f)
						continue;
					pulse = 0.5f + 0.5f * (float)sin((double)params->time_sec * 7.5);
					tint[0] = 0.90f * params->visor_alert * (0.4f + 0.6f * pulse);
					tint[1] = 0.22f * params->visor_alert * (0.4f + 0.6f * pulse);
					tint[2] = 0.16f * params->visor_alert * (0.4f + 0.6f * pulse);
					tint[3] = a_scale;
					glBlendFunc(GL_SRC_ALPHA, GL_ONE);
				}
				else
				{
					tint[0] = 1.0f;
					tint[1] = 1.0f;
					tint[2] = 1.0f;
					tint[3] = a_scale;
					glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
				}
				rect[0] = (visor_layout[i].x0 <= 0.001f) ? (visor_layout[i].x0 - 0.018f) : visor_layout[i].x0;
				rect[1] = (visor_layout[i].y0 <= 0.001f) ? (visor_layout[i].y0 - 0.018f) : visor_layout[i].y0;
				rect[2] = (visor_layout[i].x1 >= 0.999f) ? (visor_layout[i].x1 + 0.018f) : visor_layout[i].x1;
				rect[3] = (visor_layout[i].y1 >= 0.999f) ? (visor_layout[i].y1 + 0.018f) : visor_layout[i].y1;
				fx[0] = params->visor_sway[0] * sway_mul + params->visor_sway[2] * bob_mul;
				fx[1] = params->visor_sway[1] * sway_mul + params->visor_sway[3] * bob_mul;
				fx[2] = (i >= 8 && i <= 11) ? 0.004f : (i >= 4 && i <= 7) ? 0.0025f : 0.0f;
				fx[3] = (i >= 4 && i <= 7) ? params->time_sec : 0.0f;
				texture_bind(0, visor_textures[i]);
				glUniform4fv(post.spv3_visor_rect, 1, rect);
				glUniform4fv(post.spv3_visor_tint, 1, tint);
				if (post.spv3_visor_fx >= 0)
					glUniform4fv(post.spv3_visor_fx, 1, fx);
				glDrawArrays(GL_TRIANGLES, 0, 3);
			}
		}

		if (has_aa_icon)
		{
			float icon_w = 1.0f / (8.0f * aspect);
			rect[0] = 0.5f - icon_w * 0.5f;
			rect[1] = 0.0f;
			rect[2] = 0.5f + icon_w * 0.5f;
			rect[3] = 1.0f / 6.0f;
			tint[0] = tint[1] = tint[2] = 1.0f;
			tint[3] = params->aa_icon_alpha;
			fx[0] = fx[1] = fx[2] = 0.0f;
			fx[3] = -1.0f;
			glBlendFunc(GL_ONE, GL_ONE);
			texture_bind(0, aa_icon_texture);
			glUniform4fv(post.spv3_visor_rect, 1, rect);
			glUniform4fv(post.spv3_visor_tint, 1, tint);
			if (post.spv3_visor_fx >= 0)
				glUniform4fv(post.spv3_visor_fx, 1, fx);
			glDrawArrays(GL_TRIANGLES, 0, 3);
		}

		if (has_ctn)
		{
			rect[0] = 0.75f * aspect;
			rect[1] = rect[2] = rect[3] = 0.0f;
			tint[0] = params->ctn_time;
			tint[1] = params->ctn_alpha;
			tint[2] = tint[3] = 0.0f;
			glBlendFunc(GL_ONE, GL_ONE);
			glUseProgram(post.programs[_post_program_spv3_ctn]);
			glUniform4fv(post.metrics[_post_program_spv3_ctn], 1, full_metrics);
			glUniform4fv(post.spv3_bounds[_post_program_spv3_ctn], 1, bounds);
			glUniform4fv(post.spv3_ctn_rect, 1, rect);
			glUniform4fv(post.spv3_ctn_tint, 1, tint);
			texture_bind(0, ctn_textures[0]);
			texture_bind(1, ctn_textures[1]);
			glDrawArrays(GL_TRIANGLES, 0, 3);
		}

		glDisable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ZERO);
	}

	glBindSampler(0, 0);
	glBindSampler(1, 0);
	glBindSampler(2, 0);
	glBindSampler(3, 0);
	for (i = 4; i <= 8; i++)
	{
		glActiveTexture(GL_TEXTURE0 + (GLenum)i);
		glBindTexture(GL_TEXTURE_2D, 0);
		glBindSampler((GLuint)i, 0);
	}
	glActiveTexture(GL_TEXTURE0);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	return TRUE;
}
