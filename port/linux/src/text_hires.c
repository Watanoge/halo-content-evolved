/*
TEXT_HIRES.C

The game's text drawn with fonts at the display's resolution (text_hires.h).

Each font tag the fonts draw (port/assets/fonts/fonts.json) gets its font
sized so that its capitals are as tall as the tag's: the game's layout,
from the tag's character widths, is kept, and the fonts were chosen to fit
the Xbox maps' widths. A tag whose letters are narrower (the fonts of a
Custom Edition loc.map) gets its font narrowed until its letters are, on
the whole, as wide as the tag's, so that they do not run into each other;
the Xbox maps' fonts are narrowed by a few hundredths. A glyph is rasterized when first drawn, at the display's
pixels per unit of the 480 lines, into an 8-bit atlas; the GL texture the
game's placeholder bitmap stands for (xbox_textures.c) is the atlas, its new
rows uploaded when the placeholder is bound. A change of the display's
scale (a window made fullscreen) or a full atlas starts it over.
*/

#include "text_hires.h"
#include "embedded_assets.h"
#include "launchpad_bridge.h"
#include "platform.h"
#include "port_config.h"
#include "xgpu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "../../third_party/stb/stb_truetype.h"

/* (the Xbox maps' tags, a Custom Edition loc.map's, and SPV3's, which share
names across titles at their oversamples) */
#define MAXIMUM_TAG_FONTS 128
#ifdef HALO_WINDOWS
#define CHAT_FONT_INDEX MAXIMUM_TAG_FONTS
#define MAXIMUM_FONTS (MAXIMUM_TAG_FONTS + 1)
unsigned char *win32_chat_font_load(void);
#else
#define MAXIMUM_FONTS MAXIMUM_TAG_FONTS
#endif
#define ATLAS_SIZE 2048
/* clear texels around each glyph, so that filtering never reaches the next */
#define ATLAS_PADDING 2
#define GLYPH_CACHE_SIZE 8192

static struct
{
	char tag[256];
	/* the tag's measures it was made for */
	float cap_height;
	long letters_width;
	stbtt_fontinfo info;
	/* font units to units of the 480 lines */
	float scale;
	/* the glyphs' widths, against their heights, to fit the tag's letters */
	float narrowing;
	/* how many times the display's pixels its glyphs are rasterized with */
	float oversample;
	/* whether resolved under SPV3 mode & SPV3 sharp-text flags */
	int spv3_mode;
	int spv3_force_caps;
	int spv3_style;
} fonts[MAXIMUM_FONTS];
static long font_count;
static unsigned long font_generation = 1;

static struct
{
	int attempted;
	unsigned char *buf;
	unsigned long size;
	int using_fallback;
} spv3_ttf;

static struct
{
	long font;          /* -1: free */
	unsigned long code;
	short x, y, width, height;
	short left, top;    /* the glyph's corner, in pixels from the pen on the baseline */
	float advance;      /* in units of the 480 lines */
} glyphs[GLYPH_CACHE_SIZE];

static unsigned char *atlas;
static float atlas_scale;   /* the pixels per unit its glyphs have */
static int pack_x, pack_y, pack_row_height;
static int dirty_top = ATLAS_SIZE, dirty_bottom;
static unsigned long placeholder_data, placeholder_width, placeholder_height;
static GLuint atlas_texture;

/* tag names compared as the game does, ignoring case (and without the POSIX
strcasecmp, which the Windows build has not) */
static int names_differ(const char *a, const char *b)
{
	while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b))
	{
		a++;
		b++;
	}
	return tolower((unsigned char)*a) != tolower((unsigned char)*b);
}

int text_hires_enabled(void)
{
	static int enabled;
	static unsigned long read_at = (unsigned long)-1;

	if (read_at != config_changes())
	{
		read_at = config_changes();
		enabled = config_boolean("display.high_res_text");
	}
	return enabled;
}

static void (*reset_hook)(void);

void text_hires_set_reset_hook(void (*hook)(void))
{
	reset_hook = hook;
}

/* the atlas emptied: every glyph to be rasterized again */
static void atlas_reset(float scale)
{
	long index;

	/* (text batched from the glyphs there drawn first) */
	if (reset_hook && atlas)
		reset_hook();
	if (!atlas)
		atlas = malloc(ATLAS_SIZE * ATLAS_SIZE);
	if (atlas)
		memset(atlas, 0, ATLAS_SIZE * ATLAS_SIZE);
	for (index = 0; index < GLYPH_CACHE_SIZE; index++)
		glyphs[index].font = -1;
	atlas_scale = scale;
	pack_x = pack_y = pack_row_height = 0;
	dirty_top = 0;
	dirty_bottom = ATLAS_SIZE;
}

unsigned long text_hires_generation(void)
{
	return font_generation;
}

void text_hires_invalidate_fonts(void)
{
	font_count = 0;
	font_generation++;
	if (!spv3_ttf.buf)
		spv3_ttf.attempted = 0;
	if (atlas)
		atlas_reset(atlas_scale);
}

static int is_spv3_hires_font_tag(char const *tag_name)
{
	static char const * const tags[] =
	{
		"ui\\qtype1",
		"ui\\qtype2",
		"ui\\qtype3",
		"ui\\blender",
		"ui\\blender_sm",
		"ui\\blender_lg",
		"ui\\blender_xsm",
		"ui\\shell\\hp",
		"ui\\shell\\main_menu\\spv3_level_select\\tsce_splash_text",
		"cmt\\ui\\hudv4.1\\text",
		"cmt\\ui\\shell\\terminal_ui",
		"cmt\\ui\\shell\\solo_game\\pause_game\\hp",
		"ui\\small_ui",
		"ui\\large_ui"
	};
	unsigned int i;

	if (!tag_name)
		return 0;
	for (i = 0; i < (unsigned int)(sizeof(tags) / sizeof(tags[0])); i++)
	{
		if (!names_differ(tags[i], tag_name))
			return 1;
	}
	return 0;
}

static int spv3_font_tag_rule(char const *tag_name, float *out_target_cap, int *out_force_caps)
{
	static const struct
	{
		char const *tag;
		float target_cap;
		int force_caps;
	} rules[] = {
		{ "cmt\\ui\\hudv4.1\\text", 5.0f, 1 },
		{ "cmt\\ui\\shell\\terminal_ui", 6.0f, 0 },
		{ "cmt\\ui\\shell\\solo_game\\pause_game\\hp", 6.0f, 1 },
		{ "ui\\shell\\main_menu\\spv3_level_select\\tsce_splash_text", 7.5f, 0 },
		{ "ui\\small_ui", 0.0f, 0 },
		{ "ui\\large_ui", 0.0f, 0 }
	};
	unsigned int i;

	if (out_target_cap)
		*out_target_cap = 0.0f;
	if (out_force_caps)
		*out_force_caps = 0;
	if (!tag_name || !is_spv3_hires_font_tag(tag_name))
		return 0;
	for (i = 0; i < (unsigned int)(sizeof(rules) / sizeof(rules[0])); i++)
	{
		if (!names_differ(rules[i].tag, tag_name))
		{
			if (out_target_cap)
				*out_target_cap = rules[i].target_cap;
			if (out_force_caps)
				*out_force_caps = rules[i].force_caps;
			return 1;
		}
	}
	return 1;
}

float text_hires_spv3_tag_scale(char const *tag_name, float native_cap_height, int *out_force_caps)
{
	float target_cap = 0.0f;
	int fc = 0;
	float s;

	if (out_force_caps)
		*out_force_caps = 0;
	if (!text_hires_enabled() || !launchpad_is_spv3_theme_active() || !tag_name || native_cap_height <= 0.0f)
		return 1.0f;
	if (!spv3_font_tag_rule(tag_name, &target_cap, &fc))
		return 1.0f;
	if (out_force_caps)
		*out_force_caps = fc;
	if (target_cap <= 0.0f)
		return 1.0f;
	s = target_cap / native_cap_height;
	if (s < 0.35f) s = 0.35f;
	if (s > 1.50f) s = 1.50f;
	return s;
}

int text_hires_font_spv3_style(long font, int *out_force_caps, int *out_no_hard_shadow, int *out_soft_glow)
{
	if (out_force_caps) *out_force_caps = 0;
	if (out_no_hard_shadow) *out_no_hard_shadow = 0;
	if (out_soft_glow) *out_soft_glow = 0;
	if (font < 0 || font >= font_count || !fonts[font].spv3_mode || !fonts[font].spv3_style)
		return 0;
	if (out_force_caps) *out_force_caps = fonts[font].spv3_force_caps;
	if (out_no_hard_shadow) *out_no_hard_shadow = 1;
	if (out_soft_glow) *out_soft_glow = 1;
	return 1;
}

static void blur_alpha_2d(unsigned char *buf, int w, int h, float sigma, float gain)
{
	float kernel[43];
	float wsum = 0.0f;
	unsigned char *tmp;
	int rad, k, x, y;

	if (!buf || w <= 0 || h <= 0 || sigma < 0.25f)
		return;
	rad = (int)ceil((double)(sigma * 2.4f));
	if (rad < 1) rad = 1;
	if (rad > 20) rad = 20;
	for (k = -rad; k <= rad; k++)
	{
		float kv = (float)exp(-0.5 * (double)(k * k) / (double)(sigma * sigma));
		kernel[k + rad] = kv;
		wsum += kv;
	}
	if (wsum <= 0.0f)
		return;
	for (k = 0; k <= 2 * rad; k++)
		kernel[k] /= wsum;

	tmp = malloc((size_t)(w * h));
	if (!tmp)
		return;
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			float acc = 0.0f;
			for (k = -rad; k <= rad; k++)
			{
				int sx = x + k;
				if (sx >= 0 && sx < w)
					acc += (float)buf[y * w + sx] * kernel[k + rad];
			}
			tmp[y * w + x] = (unsigned char)(acc > 255.0f ? 255.0f : acc + 0.5f);
		}
	}
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			float acc = 0.0f;
			int iv;
			for (k = -rad; k <= rad; k++)
			{
				int sy = y + k;
				if (sy >= 0 && sy < h)
					acc += (float)tmp[sy * w + x] * kernel[k + rad];
			}
			iv = (int)(acc * gain + 0.5f);
			buf[y * w + x] = (unsigned char)(iv < 0 ? 0 : iv > 255 ? 255 : iv);
		}
	}
	free(tmp);
}

static const unsigned char *spv3_ttf_data(const char **out_label)
{
	unsigned int i;

	if (!spv3_ttf.attempted)
	{
		char spv3_dir[512];
		char candidates[6][560];
		const char *data_root = platform_data_root();
		int ccount = 0;
		int ci;

		spv3_ttf.attempted = 1;
		memset(spv3_dir, 0, sizeof(spv3_dir));
		if (data_root && platform_has_spv3_maps(data_root, spv3_dir, (int)sizeof(spv3_dir)) && spv3_dir[0])
		{
			snprintf(candidates[ccount++], sizeof(candidates[0]), "%s/controls/QTypePro-CondBook.ttf", spv3_dir);
			snprintf(candidates[ccount++], sizeof(candidates[0]), "%s/../controls/QTypePro-CondBook.ttf", spv3_dir);
		}
		if (data_root && data_root[0])
		{
			snprintf(candidates[ccount++], sizeof(candidates[0]), "%s/spv34_maps/controls/QTypePro-CondBook.ttf", data_root);
			snprintf(candidates[ccount++], sizeof(candidates[0]), "%s/controls/QTypePro-CondBook.ttf", data_root);
		}
		snprintf(candidates[ccount++], sizeof(candidates[0]), "spv34_maps/controls/QTypePro-CondBook.ttf");

		for (ci = 0; ci < ccount && !spv3_ttf.buf; ci++)
		{
			FILE *f = fopen(candidates[ci], "rb");
			long sz;

			if (!f)
				continue;
			fseek(f, 0, SEEK_END);
			sz = ftell(f);
			fseek(f, 0, SEEK_SET);
			if (sz > 1024 && sz <= 4L * 1024L * 1024L)
			{
				unsigned char *buf = malloc((size_t)sz);
				if (buf && fread(buf, 1, (size_t)sz, f) == (size_t)sz)
				{
					spv3_ttf.buf = buf;
					spv3_ttf.size = (unsigned long)sz;
					spv3_ttf.using_fallback = 0;
					platform_log("high-res text: loaded runtime SPV3 vector font %s (%lu bytes)",
						candidates[ci], spv3_ttf.size);
				}
				else
				{
					free(buf);
				}
			}
			fclose(f);
		}
		if (!spv3_ttf.buf)
		{
			spv3_ttf.using_fallback = 1;
			platform_log("high-res text: QTypePro-CondBook.ttf not found on disk; using bundled vector fallback for SPV3");
		}
	}
	if (spv3_ttf.buf)
	{
		if (out_label)
			*out_label = "QTypePro-CondBook.ttf";
		return spv3_ttf.buf;
	}
	for (i = 0; i < text_hires_embedded_count; i++)
	{
		if (text_hires_embedded[i].file && strstr(text_hires_embedded[i].file, "OpenCE-Regular"))
		{
			if (out_label)
				*out_label = text_hires_embedded[i].file;
			return (const unsigned char *)embedded_asset(text_hires_embedded[i].asset);
		}
	}
	for (i = 0; i < text_hires_embedded_count; i++)
	{
		if (embedded_asset(text_hires_embedded[i].asset))
		{
			if (out_label)
				*out_label = text_hires_embedded[i].file ? text_hires_embedded[i].file : "embedded";
			return (const unsigned char *)embedded_asset(text_hires_embedded[i].asset);
		}
	}
	return NULL;
}

static void init_hires_font_metrics(long font, char const *tag_name, const unsigned char *data,
	const char *label, float cap_height, short const *letter_widths)
{
	int x0, y0, x1, y1;
	int letter;
	float tag_width = 0.0f;
	float font_width = 0.0f;

	if (!data || !stbtt_InitFont(&fonts[font].info, data, stbtt_GetFontOffsetForIndex(data, 0)) ||
		!stbtt_GetCodepointBox(&fonts[font].info, 'H', &x0, &y0, &x1, &y1) || y1 <= y0)
	{
		platform_log("high-res text: could not read %s for %s", label ? label : "font", tag_name);
		return;
	}
	fonts[font].scale = cap_height / (float)(y1 - y0);
	for (letter = 0; letter < TEXT_HIRES_FIT_LETTERS; letter++)
	{
		int glyph = stbtt_FindGlyphIndex(&fonts[font].info, letter < 26 ? 'A' + letter : 'a' + letter - 26);
		int advance = 0, bearing = 0;

		if (letter_widths[letter] <= 0 || !glyph)
			continue;
		stbtt_GetGlyphHMetrics(&fonts[font].info, glyph, &advance, &bearing);
		tag_width += letter_widths[letter];
		font_width += advance * fonts[font].scale;
	}
	if (tag_width > 0.0f && font_width > tag_width)
		fonts[font].narrowing = tag_width / font_width;
	platform_log("high-res text: %s (capitals %.0f units) drawn with %s, %.0f%% wide",
		tag_name, cap_height, label ? label : "font", fonts[font].narrowing * 100.0f);
}

long text_hires_font(char const *tag_name, float cap_height, short const *letter_widths, float oversample)
{
	unsigned int index;
	long font;
	long letters_width = 0;
	int letter;
	int spv3_active;

	if (!text_hires_enabled() || !tag_name || cap_height <= 0.0f || !letter_widths)
		return -1;
	/* (text is never drawn with fewer pixels than the display's) */
	if (oversample < 1.0f)
		oversample = 1.0f;
	spv3_active = launchpad_is_spv3_theme_active();
	for (letter = 0; letter < TEXT_HIRES_FIT_LETTERS; letter++)
		letters_width += letter_widths[letter] > 0 ? letter_widths[letter] : 0;
	for (font = 0; font < font_count; font++)
	{
		if (!names_differ(fonts[font].tag, tag_name) && fonts[font].cap_height == cap_height &&
			fonts[font].letters_width == letters_width && fonts[font].oversample == oversample &&
			fonts[font].spv3_mode == spv3_active)
		{
			return fonts[font].scale > 0.0f ? font : -1;
		}
	}
	if (font_count >= MAXIMUM_TAG_FONTS)
		return -1;
	font = font_count++;
	snprintf(fonts[font].tag, sizeof(fonts[font].tag), "%s", tag_name);
	fonts[font].cap_height = cap_height;
	fonts[font].letters_width = letters_width;
	fonts[font].scale = 0.0f;
	fonts[font].narrowing = 1.0f;
	fonts[font].oversample = oversample;
	fonts[font].spv3_mode = spv3_active;
	fonts[font].spv3_force_caps = 0;
	fonts[font].spv3_style = 0;

	if (spv3_active && is_spv3_hires_font_tag(tag_name))
	{
		const char *label = NULL;
		const unsigned char *data = spv3_ttf_data(&label);
		int fc = 0;

		if (data)
		{
			spv3_font_tag_rule(tag_name, NULL, &fc);
			fonts[font].spv3_force_caps = fc;
			fonts[font].spv3_style = 1;
			init_hires_font_metrics(font, tag_name, data, label, cap_height, letter_widths);
			return fonts[font].scale > 0.0f ? font : -1;
		}
	}

	for (index = 0; index < text_hires_embedded_count; index++)
	{
		const struct text_hires_embedded *embedded = &text_hires_embedded[index];
		const unsigned char *data;

		if (!embedded->tag || names_differ(embedded->tag, tag_name))
			continue;
		/* (the font file, the host's on a guest image: embedded_assets.h; kept for
		the run, as stb_truetype reads it from then on) */
		data = (const unsigned char *)embedded_asset(embedded->asset);
		init_hires_font_metrics(font, tag_name, data, embedded->file, cap_height, letter_widths);
		break;
	}
	return fonts[font].scale > 0.0f ? font : -1;
}

int text_hires_covers(long font, unsigned long code)
{
	unsigned long base_code = code & ~TEXT_HIRES_GLOW_FLAG;

	if (font < 0 || font >= MAXIMUM_FONTS || fonts[font].scale <= 0.0f)
		return 0;
	if (fonts[font].spv3_force_caps && base_code >= 'a' && base_code <= 'z')
		base_code = base_code - 'a' + 'A';
	/* (control characters are never drawn) */
	return base_code < 32 || base_code == ' ' || stbtt_FindGlyphIndex(&fonts[font].info, (int)base_code) != 0;
}

#ifdef HALO_WINDOWS
/* the separately sized system font shares the atlas with map text, without
needing a tag or the high-res setting */
long text_hires_chat_font(short line_height)
{
	static int attempted;
	static int available;
	float scale;

	if (line_height <= 0)
		return -1;
	if (!attempted)
	{
		unsigned char *data = win32_chat_font_load();
		int offset = data ? stbtt_GetFontOffsetForIndex(data, 0) : -1;

		attempted = 1;
		available = offset >= 0 && stbtt_InitFont(&fonts[CHAT_FONT_INDEX].info, data, offset);
		if (!available)
			platform_log("chat: Windows SimSun font unavailable");
	}
	if (!available)
		return -1;
	scale = stbtt_ScaleForPixelHeight(&fonts[CHAT_FONT_INDEX].info, (float)line_height);
	if (fonts[CHAT_FONT_INDEX].scale > 0.0f && fonts[CHAT_FONT_INDEX].scale != scale && atlas)
		atlas_reset(atlas_scale);
	fonts[CHAT_FONT_INDEX].scale = scale;
	fonts[CHAT_FONT_INDEX].narrowing = 1.0f;
	fonts[CHAT_FONT_INDEX].oversample = 1.0f;
	return CHAT_FONT_INDEX;
}

short text_hires_chat_advance(long font, unsigned long code)
{
	int advance, bearing;

	if (!text_hires_covers(font, code))
		return 0;
	stbtt_GetCodepointHMetrics(&fonts[font].info, (int)code, &advance, &bearing);
	return (short)(advance * fonts[font].scale + 0.5f);
}
#endif

int text_hires_glyph(long font, unsigned long code, struct text_hires_glyph *glyph)
{
	float scale = halo_screen_pixel_scale();
	float pixel_scale;
	unsigned long slot;
	long probe;
	int want_glow = (code & TEXT_HIRES_GLOW_FLAG) != 0;
	unsigned long base_code = code & ~TEXT_HIRES_GLOW_FLAG;

	if (font < 0 || font >= MAXIMUM_FONTS || fonts[font].scale <= 0.0f || !placeholder_data || scale <= 0.0f)
		return 0;
	if (!atlas || scale != atlas_scale)
		atlas_reset(scale);
	if (!atlas)
		return 0;
	slot = ((unsigned long)font * 2654435761UL ^ code * 40503UL) & (GLYPH_CACHE_SIZE - 1);
	for (probe = 0; probe < GLYPH_CACHE_SIZE; probe++, slot = (slot + 1) & (GLYPH_CACHE_SIZE - 1))
	{
		if (glyphs[slot].font == -1 || (glyphs[slot].font == font && glyphs[slot].code == code))
			break;
	}
	if (probe == GLYPH_CACHE_SIZE)
	{
		atlas_reset(scale);
		return text_hires_glyph(font, code, glyph);
	}
	if (glyphs[slot].font == -1)
	{
		/* rasterized now */
		float pixels = fonts[font].scale * scale * fonts[font].oversample;
		float pixels_x = pixels * fonts[font].narrowing;
		int index;
		int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
		int width, height, advance = 0, bearing = 0;

		if (fonts[font].spv3_force_caps && base_code >= 'a' && base_code <= 'z')
			base_code = base_code - 'a' + 'A';
		index = stbtt_FindGlyphIndex(&fonts[font].info, (int)base_code);
		if (index)
		{
			stbtt_GetGlyphBitmapBox(&fonts[font].info, index, pixels_x, pixels, &x0, &y0, &x1, &y1);
			stbtt_GetGlyphHMetrics(&fonts[font].info, index, &advance, &bearing);
		}
		width = x1 - x0;
		height = y1 - y0;
		if (width > 0 && height > 0)
		{
			int pad = 0;
			float sigma = 0.0f;
			float gain = 1.0f;
			unsigned char *blurred = NULL;

			if (fonts[font].spv3_mode && fonts[font].spv3_style)
			{
				float cap_px = fonts[font].cap_height * scale * fonts[font].oversample;
				if (want_glow)
				{
					sigma = cap_px * 0.18f;
					if (sigma < 0.75f)
						sigma = 0.75f;
					gain = 1.35f;
				}
				else
				{
					sigma = cap_px * 0.03f;
					if (sigma < 0.30f)
						sigma = 0.0f;
					gain = 1.0f;
				}
				if (sigma > 0.0f)
				{
					pad = (int)ceil((double)(sigma * 2.4f));
					if (pad < 1) pad = 1;
					if (pad > 20) pad = 20;
				}
			}

			if (pad > 0)
			{
				int bw = width + 2 * pad;
				int bh = height + 2 * pad;

				blurred = calloc((size_t)(bw * bh), 1);
				if (blurred)
				{
					stbtt_MakeGlyphBitmap(&fonts[font].info,
						blurred + pad * bw + pad,
						width, height, bw, pixels_x, pixels, index);
					blur_alpha_2d(blurred, bw, bh, sigma, gain);
					x0 -= pad;
					y0 -= pad;
					width = bw;
					height = bh;
				}
			}

			if (width + 2 * ATLAS_PADDING > ATLAS_SIZE || height + 2 * ATLAS_PADDING > ATLAS_SIZE)
			{
				free(blurred);
				return 0;
			}
			if (pack_x + width + 2 * ATLAS_PADDING > ATLAS_SIZE)
			{
				pack_x = 0;
				pack_y += pack_row_height;
				pack_row_height = 0;
			}
			if (pack_y + height + 2 * ATLAS_PADDING > ATLAS_SIZE)
			{
				free(blurred);
				atlas_reset(scale);
				return text_hires_glyph(font, code, glyph);
			}
			if (blurred)
			{
				int row;
				for (row = 0; row < height; row++)
				{
					memcpy(atlas + (pack_y + ATLAS_PADDING + row) * ATLAS_SIZE + pack_x + ATLAS_PADDING,
						blurred + row * width, (size_t)width);
				}
				free(blurred);
			}
			else
			{
				stbtt_MakeGlyphBitmap(&fonts[font].info,
					atlas + (pack_y + ATLAS_PADDING) * ATLAS_SIZE + pack_x + ATLAS_PADDING,
					width, height, ATLAS_SIZE, pixels_x, pixels, index);
			}
			if (pack_y < dirty_top)
				dirty_top = pack_y;
			if (pack_y + height + 2 * ATLAS_PADDING > dirty_bottom)
				dirty_bottom = pack_y + height + 2 * ATLAS_PADDING;
		}
		glyphs[slot].font = font;
		glyphs[slot].code = code;
		glyphs[slot].x = (short)(pack_x + ATLAS_PADDING);
		glyphs[slot].y = (short)(pack_y + ATLAS_PADDING);
		glyphs[slot].width = (short)(width > 0 && height > 0 ? width : 0);
		glyphs[slot].height = (short)(width > 0 && height > 0 ? height : 0);
		glyphs[slot].left = (short)x0;
		glyphs[slot].top = (short)y0;
		glyphs[slot].advance = advance * fonts[font].scale * fonts[font].narrowing;
		if (width > 0 && height > 0)
		{
			pack_x += width + 2 * ATLAS_PADDING;
			if (height + 2 * ATLAS_PADDING > pack_row_height)
				pack_row_height = height + 2 * ATLAS_PADDING;
		}
	}
	if (!glyphs[slot].width || !glyphs[slot].height)
		return 0;
	pixel_scale = scale * fonts[font].oversample;
	glyph->left = glyphs[slot].left / pixel_scale;
	glyph->top = glyphs[slot].top / pixel_scale;
	glyph->right = (glyphs[slot].left + glyphs[slot].width) / pixel_scale;
	glyph->bottom = (glyphs[slot].top + glyphs[slot].height) / pixel_scale;
	glyph->advance = glyphs[slot].advance;
	glyph->u0 = (float)glyphs[slot].x * placeholder_width / ATLAS_SIZE;
	glyph->v0 = (float)glyphs[slot].y * placeholder_height / ATLAS_SIZE;
	glyph->u1 = (float)(glyphs[slot].x + glyphs[slot].width) * placeholder_width / ATLAS_SIZE;
	glyph->v1 = (float)(glyphs[slot].y + glyphs[slot].height) * placeholder_height / ATLAS_SIZE;
	return 1;
}

void text_hires_register_atlas(const unsigned long *texture, unsigned long width, unsigned long height)
{
	placeholder_data = texture ? texture[1] : 0;
	placeholder_width = width;
	placeholder_height = height;
}

unsigned int text_hires_atlas_texture(unsigned long data)
{
	if (!data || data != placeholder_data || !atlas || !xgpu_gl_ready())
		return 0;
	if (!atlas_texture)
	{
		glGenTextures(1, &atlas_texture);
		glBindTexture(GL_TEXTURE_2D, atlas_texture);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, ATLAS_SIZE, ATLAS_SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		xgpu_gl_state_invalidate();
		dirty_top = 0;
		dirty_bottom = ATLAS_SIZE;
	}
	if (dirty_top < dirty_bottom)
	{
		/* (white, the glyph's coverage its alpha, as the maps' fonts are) */
		long rows = dirty_bottom - dirty_top;
		unsigned char *texels = malloc((size_t)rows * ATLAS_SIZE * 4);

		if (texels)
		{
			long index;
			const unsigned char *coverage = atlas + (long)dirty_top * ATLAS_SIZE;

			for (index = 0; index < rows * ATLAS_SIZE; index++)
			{
				texels[index * 4 + 0] = texels[index * 4 + 1] = texels[index * 4 + 2] = 255;
				texels[index * 4 + 3] = coverage[index];
			}
			glBindTexture(GL_TEXTURE_2D, atlas_texture);
			glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, dirty_top, ATLAS_SIZE, (GLsizei)rows, GL_RGBA, GL_UNSIGNED_BYTE, texels);
			xgpu_gl_state_invalidate();
			free(texels);
			dirty_top = ATLAS_SIZE;
			dirty_bottom = 0;
		}
	}
	return atlas_texture;
}

#if defined(HALO_SWITCH) || defined(HALO_ANDROID) || defined(HALO_PS5) || defined(HALO_MACOS)
const unsigned char *text_hires_atlas_rows(unsigned long data, long *size, int all, long *top, long *bottom)
{
	if (!data || data != placeholder_data || !atlas)
		return NULL;
	*size = ATLAS_SIZE;
	*top = all ? 0 : dirty_top;
	*bottom = all ? ATLAS_SIZE : dirty_bottom;
	dirty_top = ATLAS_SIZE;
	dirty_bottom = 0;
	return atlas;
}
#endif
