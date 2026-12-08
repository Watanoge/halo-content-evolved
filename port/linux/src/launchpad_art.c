/*
LAUNCHPAD_ART.C

Clean-room cross-platform runtime texture compositor for the OpenCE Launchpad
(Original Xbox, OpenCE, Halo SPV3). Uses bundled Overpass / OpenCE TTFs from
text_hires_embedded[] across Windows, Linux, Android, and Web, and decodes
map cache bitmaps on demand for card art.
*/

#include "launchpad_art.h"
#include "launchpad_bridge.h"
#include "hud_hires.h"
#include "platform.h"
#include "text_hires.h"
#include "embedded_assets.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "../../third_party/stb/stb_truetype.h"

/* Card texture dimensions (4x supersampled pixel grid for 526x120 virtual UI) */
#define LP_CARD_W 1424
#define LP_CARD_H 324
#define LP_INNER_X0 72
#define LP_INNER_Y0 16
#define LP_INNER_X1 1352
#define LP_INNER_Y1 308

/* Header, action button pills, and footer dimensions (2x HD supersampled) */
#define LP_HDR_W 1840
#define LP_HDR_H 216
#define LP_BTN_W 576
#define LP_BTN_H 104
#define LP_FTR_W 1920
#define LP_FTR_H 72

/* Halo bitmap formats (matching bitmaps.h) */
#define LP_FMT_R5G6B5 6
#define LP_FMT_A1R5G5B5 8
#define LP_FMT_A4R4G4B4 9
#define LP_FMT_X8R8G8B8 10
#define LP_FMT_A8R8G8B8 11
#define LP_FMT_DXT1 14
#define LP_FMT_DXT3 15
#define LP_FMT_DXT5 16

enum lp_card_id
{
	LP_CARD_XBOX = 0,
	LP_CARD_OPENCE = 1,
	LP_CARD_SPV3 = 2,
	LP_CARD_COUNT
};

struct lp_rgba_image
{
	unsigned char *pixels;
	unsigned long width;
	unsigned long height;
	int attempted;
	char cached_root[512];
};

static struct lp_rgba_image lp_bg_cache[LP_CARD_COUNT];
static struct lp_rgba_image lp_logo_cache[LP_CARD_COUNT];

static struct
{
	int initialized;
	int has_bold;
	int has_semi;
	int has_display;
	int has_spv3_light;
	stbtt_fontinfo bold;
	stbtt_fontinfo semi;
	stbtt_fontinfo display;
	stbtt_fontinfo spv3_light;
	unsigned char *spv3_light_buf;
} lp_fonts;

struct lp_qtype_glyph
{
	short advance;
	short bm_w;
	short bm_h;
	short ox;
	short oy;
	unsigned long px_off;
};

static struct
{
	int attempted;
	int loaded;
	struct lp_qtype_glyph glyphs[128];
	unsigned char *pixels;
	unsigned long pixels_size;
} lp_qtype;

static int lp_stricmp(const char *a, const char *b)
{
	unsigned char ca, cb;

	if (!a && !b) return 0;
	if (!a) return -1;
	if (!b) return 1;
	while (*a && *b)
	{
		ca = (unsigned char)tolower((unsigned char)*a++);
		cb = (unsigned char)tolower((unsigned char)*b++);
		if (ca != cb)
			return (int)ca - (int)cb;
	}
	return (int)(unsigned char)tolower((unsigned char)*a) -
		(int)(unsigned char)tolower((unsigned char)*b);
}

static unsigned long rd_u32(const unsigned char *p)
{
	return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
		((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static unsigned short rd_u16(const unsigned char *p)
{
	return (unsigned short)((unsigned short)p[0] | ((unsigned short)p[1] << 8));
}

static short rd_s16(const unsigned char *p)
{
	return (short)rd_u16(p);
}

static unsigned char clamp_u8(int v)
{
	return (unsigned char)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static void lp_blend_pixel(unsigned char *dst, int r, int g, int b, int a)
{
	int inv;

	if (a <= 0)
		return;
	if (a >= 255 && dst[3] == 255)
	{
		dst[0] = (unsigned char)r;
		dst[1] = (unsigned char)g;
		dst[2] = (unsigned char)b;
		dst[3] = 255;
		return;
	}
	inv = 255 - a;
	if (dst[3] == 0)
	{
		dst[0] = (unsigned char)r;
		dst[1] = (unsigned char)g;
		dst[2] = (unsigned char)b;
		dst[3] = (unsigned char)a;
	}
	else
	{
		int out_a = a + ((int)dst[3] * inv + 127) / 255;
		if (out_a <= 0)
		{
			dst[0] = dst[1] = dst[2] = dst[3] = 0;
			return;
		}
		dst[0] = clamp_u8((r * a + (int)dst[0] * dst[3] * inv / 255) / out_a);
		dst[1] = clamp_u8((g * a + (int)dst[1] * dst[3] * inv / 255) / out_a);
		dst[2] = clamp_u8((b * a + (int)dst[2] * dst[3] * inv / 255) / out_a);
		dst[3] = clamp_u8(out_a);
	}
}

/* ---------- font initialization strictly using bundled TTF assets */

static void lp_ensure_fonts(void)
{
	unsigned int i;

	if (lp_fonts.initialized)
		return;
	lp_fonts.initialized = 1;
	for (i = 0; i < text_hires_embedded_count; i++)
	{
		const struct text_hires_embedded *e = &text_hires_embedded[i];
		const unsigned char *ttf = (const unsigned char *)embedded_asset(e->asset);

		if (!e->file || !ttf)
			continue;
		if (!lp_fonts.has_bold && strstr(e->file, "Overpass-900"))
		{
			if (stbtt_InitFont(&lp_fonts.bold, ttf, stbtt_GetFontOffsetForIndex(ttf, 0)))
				lp_fonts.has_bold = 1;
		}
		else if (!lp_fonts.has_semi && strstr(e->file, "Overpass-750"))
		{
			if (stbtt_InitFont(&lp_fonts.semi, ttf, stbtt_GetFontOffsetForIndex(ttf, 0)))
				lp_fonts.has_semi = 1;
		}
		else if (!lp_fonts.has_display && strstr(e->file, "OpenCE-Regular"))
		{
			if (stbtt_InitFont(&lp_fonts.display, ttf, stbtt_GetFontOffsetForIndex(ttf, 0)))
				lp_fonts.has_display = 1;
		}
	}
	if (!lp_fonts.has_semi && lp_fonts.has_bold)
	{
		lp_fonts.semi = lp_fonts.bold;
		lp_fonts.has_semi = 1;
	}
	else if (!lp_fonts.has_bold && lp_fonts.has_semi)
	{
		lp_fonts.bold = lp_fonts.semi;
		lp_fonts.has_bold = 1;
	}
	if (!lp_fonts.has_display && lp_fonts.has_bold)
	{
		lp_fonts.display = lp_fonts.bold;
		lp_fonts.has_display = 1;
	}
#ifdef _WIN32
	if (!lp_fonts.has_spv3_light)
	{
		static char const * const light_names[3] = { "segoeuisl.ttf", "segoeuil.ttf", "segoeui.ttf" };
		char const *windir = getenv("WINDIR");
		char path[512];
		int fi;

		if (!windir || !windir[0])
			windir = "C:\\Windows";
		for (fi = 0; fi < 3 && !lp_fonts.has_spv3_light; fi++)
		{
			FILE *ff;
			long sz;
			unsigned char *buf;

			snprintf(path, sizeof(path), "%s\\Fonts\\%s", windir, light_names[fi]);
			ff = fopen(path, "rb");
			if (!ff)
				continue;
			fseek(ff, 0, SEEK_END);
			sz = ftell(ff);
			fseek(ff, 0, SEEK_SET);
			if (sz > 0 && sz <= 16L * 1024L * 1024L)
			{
				buf = malloc((size_t)sz);
				if (buf && fread(buf, 1, (size_t)sz, ff) == (size_t)sz &&
					stbtt_InitFont(&lp_fonts.spv3_light, buf, stbtt_GetFontOffsetForIndex(buf, 0)))
				{
					lp_fonts.spv3_light_buf = buf;
					lp_fonts.has_spv3_light = 1;
				}
				else
				{
					free(buf);
				}
			}
			fclose(ff);
		}
	}
#endif
	if (!lp_fonts.has_spv3_light && lp_fonts.has_semi)
	{
		lp_fonts.spv3_light = lp_fonts.semi;
		lp_fonts.has_spv3_light = 1;
	}
}

static float lp_measure_text_xy(const stbtt_fontinfo *font, float px_h, float x_ratio,
	float track, const char *text)
{
	float scale_y, scale_x;
	float w = 0.0f;
	int prev = 0;

	if (!font || !text || !*text)
		return 0.0f;
	scale_y = stbtt_ScaleForPixelHeight(font, px_h);
	scale_x = scale_y * x_ratio;
	while (*text)
	{
		unsigned char c = (unsigned char)*text++;
		int adv = 0, lsb = 0;

		if (prev)
			w += (float)stbtt_GetCodepointKernAdvance(font, prev, (int)c) * scale_x;
		stbtt_GetCodepointHMetrics(font, (int)c, &adv, &lsb);
		w += (float)adv * scale_x + track;
		prev = (int)c;
	}
	return w > track ? w - track : w;
}

static void lp_draw_text_condensed(unsigned char *canvas, int cw, int ch,
	const stbtt_fontinfo *font, float px_h, float x_ratio, float x, float y, float track,
	int r, int g, int b, int a, int sh_dx, int sh_dy,
	int sh_r, int sh_g, int sh_b, int shadow_a, const char *text)
{
	float scale_y, scale_x;
	int ascent = 0, descent = 0, line_gap = 0;
	float baseline;
	float pen_x = x;
	int prev = 0;

	if (!font || !text || !*text)
		return;
	scale_y = stbtt_ScaleForPixelHeight(font, px_h);
	scale_x = scale_y * x_ratio;
	stbtt_GetFontVMetrics(font, &ascent, &descent, &line_gap);
	baseline = y + (float)ascent * scale_y;

	while (*text)
	{
		unsigned char c = (unsigned char)*text++;
		int adv = 0, lsb = 0;
		int gx0 = 0, gy0 = 0, gx1 = 0, gy1 = 0;
		int gw, gh;
		unsigned char *bmp;

		if (prev)
			pen_x += (float)stbtt_GetCodepointKernAdvance(font, prev, (int)c) * scale_x;
		stbtt_GetCodepointHMetrics(font, (int)c, &adv, &lsb);
		stbtt_GetCodepointBitmapBox(font, (int)c, scale_x, scale_y, &gx0, &gy0, &gx1, &gy1);
		gw = gx1 - gx0;
		gh = gy1 - gy0;
		if (gw > 0 && gh > 0)
		{
			bmp = malloc((size_t)(gw * gh));
			if (bmp)
			{
				int rx, ry;
				int ox = (int)floorf(pen_x + (float)gx0);
				int oy = (int)floorf(baseline + (float)gy0);

				stbtt_MakeCodepointBitmap(font, bmp, gw, gh, gw, scale_x, scale_y, (int)c);
				if (shadow_a > 0)
				{
					for (ry = 0; ry < gh; ry++)
					{
						int py = oy + ry + sh_dy;
						if (py < 0 || py >= ch)
							continue;
						for (rx = 0; rx < gw; rx++)
						{
							int px = ox + rx + sh_dx;
							int sa;
							if (px < 0 || px >= cw)
								continue;
							sa = ((int)bmp[ry * gw + rx] * shadow_a) / 255;
							if (sa > 0)
								lp_blend_pixel(&canvas[(py * cw + px) * 4], sh_r, sh_g, sh_b, sa);
						}
					}
				}
				for (ry = 0; ry < gh; ry++)
				{
					int py = oy + ry;
					if (py < 0 || py >= ch)
						continue;
					for (rx = 0; rx < gw; rx++)
					{
						int px = ox + rx;
						int ga;
						if (px < 0 || px >= cw)
							continue;
						ga = ((int)bmp[ry * gw + rx] * a) / 255;
						if (ga > 0)
							lp_blend_pixel(&canvas[(py * cw + px) * 4], r, g, b, ga);
					}
				}
				free(bmp);
			}
		}
		pen_x += (float)adv * scale_x + track;
		prev = (int)c;
	}
}

static float lp_measure_text(const stbtt_fontinfo *font, float px_h, float track, const char *text)
{
	float scale;
	float w = 0.0f;
	int prev = 0;

	if (!font || !text || !*text)
		return 0.0f;
	scale = stbtt_ScaleForPixelHeight(font, px_h);
	while (*text)
	{
		unsigned char c = (unsigned char)*text++;
		int adv = 0, lsb = 0;

		if (prev)
			w += (float)stbtt_GetCodepointKernAdvance(font, prev, (int)c) * scale;
		stbtt_GetCodepointHMetrics(font, (int)c, &adv, &lsb);
		w += (float)adv * scale + track;
		prev = (int)c;
	}
	return w > track ? w - track : w;
}

static void lp_draw_text_shadow(unsigned char *canvas, int cw, int ch,
	const stbtt_fontinfo *font, float px_h, float x, float y, float track,
	int r, int g, int b, int a, int shadow_a, const char *text)
{
	float scale;
	int ascent = 0, descent = 0, line_gap = 0;
	float baseline;
	float pen_x = x;
	int prev = 0;

	if (!font || !text || !*text)
		return;
	scale = stbtt_ScaleForPixelHeight(font, px_h);
	stbtt_GetFontVMetrics(font, &ascent, &descent, &line_gap);
	baseline = y + (float)ascent * scale;

	while (*text)
	{
		unsigned char c = (unsigned char)*text++;
		int adv = 0, lsb = 0;
		int gx0 = 0, gy0 = 0, gx1 = 0, gy1 = 0;
		int gw, gh;
		unsigned char *bmp;

		if (prev)
			pen_x += (float)stbtt_GetCodepointKernAdvance(font, prev, (int)c) * scale;
		stbtt_GetCodepointHMetrics(font, (int)c, &adv, &lsb);
		stbtt_GetCodepointBitmapBox(font, (int)c, scale, scale, &gx0, &gy0, &gx1, &gy1);
		gw = gx1 - gx0;
		gh = gy1 - gy0;
		if (gw > 0 && gh > 0)
		{
			bmp = malloc((size_t)(gw * gh));
			if (bmp)
			{
				int rx, ry;
				int ox = (int)floorf(pen_x + (float)gx0);
				int oy = (int)floorf(baseline + (float)gy0);

				stbtt_MakeCodepointBitmap(font, bmp, gw, gh, gw, scale, scale, (int)c);
				if (shadow_a > 0)
				{
					for (ry = 0; ry < gh; ry++)
					{
						int py = oy + ry + 2;
						if (py < 0 || py >= ch)
							continue;
						for (rx = 0; rx < gw; rx++)
						{
							int px = ox + rx + 2;
							int sa;
							if (px < 0 || px >= cw)
								continue;
							sa = ((int)bmp[ry * gw + rx] * shadow_a) / 255;
							if (sa > 0)
								lp_blend_pixel(&canvas[(py * cw + px) * 4], 0, 8, 18, sa);
						}
					}
				}
				for (ry = 0; ry < gh; ry++)
				{
					int py = oy + ry;
					if (py < 0 || py >= ch)
						continue;
					for (rx = 0; rx < gw; rx++)
					{
						int px = ox + rx;
						int ga;
						if (px < 0 || px >= cw)
							continue;
						ga = ((int)bmp[ry * gw + rx] * a) / 255;
						if (ga > 0)
							lp_blend_pixel(&canvas[(py * cw + px) * 4], r, g, b, ga);
					}
				}
				free(bmp);
			}
		}
		pen_x += (float)adv * scale + track;
		prev = (int)c;
	}
}

/* ---------- DXT / Xbox texture decoding helpers */

static unsigned long lp_morton_index(unsigned long x, unsigned long y, unsigned long w, unsigned long h)
{
	unsigned long idx = 0;
	unsigned long bit = 0;
	unsigned long mx = 1, my = 1;

	while (mx < w || my < h)
	{
		if (mx < w)
		{
			idx |= ((x & 1UL) << bit++);
			x >>= 1;
			mx <<= 1;
		}
		if (my < h)
		{
			idx |= ((y & 1UL) << bit++);
			y >>= 1;
			my <<= 1;
		}
	}
	return idx;
}

static void lp_rgb565_to_rgb(unsigned short c, int *r, int *g, int *b)
{
	int r5 = (c >> 11) & 31;
	int g6 = (c >> 5) & 63;
	int b5 = c & 31;
	*r = (r5 << 3) | (r5 >> 2);
	*g = (g6 << 2) | (g6 >> 4);
	*b = (b5 << 3) | (b5 >> 2);
}

static unsigned char *lp_decode_bitmap(const unsigned char *src, unsigned long src_size,
	unsigned long w, unsigned long h, int format, int swizzled)
{
	unsigned char *out;
	unsigned long x, y, bw, bh, bx, by;

	if (!src || !w || !h || w > 4096 || h > 4096)
		return NULL;
	out = calloc((size_t)(w * h * 4), 1);
	if (!out)
		return NULL;

	if (format == LP_FMT_A8R8G8B8 || format == LP_FMT_X8R8G8B8)
	{
		unsigned long row_bytes = w * 4;
		for (y = 0; y < h; y++)
		{
			for (x = 0; x < w; x++)
			{
				unsigned long off = swizzled ?
					(lp_morton_index(x, y, w, h) * 4) : (y * row_bytes + x * 4);
				unsigned char *d = &out[(y * w + x) * 4];
				if (off + 4 <= src_size)
				{
					d[0] = src[off + 2];
					d[1] = src[off + 1];
					d[2] = src[off + 0];
					d[3] = (format == LP_FMT_X8R8G8B8) ? 255 : src[off + 3];
				}
			}
		}
		return out;
	}
	if (format == LP_FMT_R5G6B5 || format == LP_FMT_A1R5G5B5 || format == LP_FMT_A4R4G4B4)
	{
		for (y = 0; y < h; y++)
		{
			for (x = 0; x < w; x++)
			{
				unsigned long off = (swizzled ? lp_morton_index(x, y, w, h) : (y * w + x)) * 2;
				unsigned char *d = &out[(y * w + x) * 4];
				if (off + 2 <= src_size)
				{
					unsigned short v = rd_u16(src + off);
					if (format == LP_FMT_R5G6B5)
					{
						int r, g, b;
						lp_rgb565_to_rgb(v, &r, &g, &b);
						d[0] = (unsigned char)r; d[1] = (unsigned char)g; d[2] = (unsigned char)b; d[3] = 255;
					}
					else if (format == LP_FMT_A1R5G5B5)
					{
						d[0] = (unsigned char)(((v >> 10) & 31) * 255 / 31);
						d[1] = (unsigned char)(((v >> 5) & 31) * 255 / 31);
						d[2] = (unsigned char)((v & 31) * 255 / 31);
						d[3] = (v & 0x8000) ? 255 : 0;
					}
					else
					{
						d[0] = (unsigned char)(((v >> 8) & 15) * 17);
						d[1] = (unsigned char)(((v >> 4) & 15) * 17);
						d[2] = (unsigned char)((v & 15) * 17);
						d[3] = (unsigned char)(((v >> 12) & 15) * 17);
					}
				}
			}
		}
		return out;
	}
	if (format == LP_FMT_DXT1 || format == LP_FMT_DXT3 || format == LP_FMT_DXT5)
	{
		unsigned long bstride = (format == LP_FMT_DXT1) ? 8 : 16;
		bw = (w + 3) / 4;
		bh = (h + 3) / 4;
		for (by = 0; by < bh; by++)
		{
			for (bx = 0; bx < bw; bx++)
			{
				unsigned long boff = (by * bw + bx) * bstride;
				unsigned short c0, c1;
				int cr[4], cg[4], cb[4], ca[4];
				unsigned long cidx;
				int px, py;

				if (boff + bstride > src_size)
					continue;
				if (format == LP_FMT_DXT5)
				{
					unsigned long a0 = src[boff + 0];
					unsigned long a1 = src[boff + 1];
					unsigned long long abits = 0;
					int i;
					int pal[8];
					pal[0] = (int)a0;
					pal[1] = (int)a1;
					if (a0 > a1)
					{
						for (i = 0; i < 6; i++)
							pal[2 + i] = ((6 - i) * (int)a0 + (1 + i) * (int)a1 + 3) / 7;
					}
					else
					{
						for (i = 0; i < 4; i++)
							pal[2 + i] = ((4 - i) * (int)a0 + (1 + i) * (int)a1 + 2) / 5;
						pal[6] = 0;
						pal[7] = 255;
					}
					for (i = 0; i < 6; i++)
						abits |= ((unsigned long long)src[boff + 2 + i]) << (i * 8);
					c0 = rd_u16(src + boff + 8);
					c1 = rd_u16(src + boff + 10);
					cidx = rd_u32(src + boff + 12);
					lp_rgb565_to_rgb(c0, &cr[0], &cg[0], &cb[0]);
					lp_rgb565_to_rgb(c1, &cr[1], &cg[1], &cb[1]);
					cr[2] = (2 * cr[0] + cr[1] + 1) / 3; cg[2] = (2 * cg[0] + cg[1] + 1) / 3; cb[2] = (2 * cb[0] + cb[1] + 1) / 3;
					cr[3] = (cr[0] + 2 * cr[1] + 1) / 3; cg[3] = (cg[0] + 2 * cg[1] + 1) / 3; cb[3] = (cb[0] + 2 * cb[1] + 1) / 3;
					for (py = 0; py < 4; py++)
					{
						for (px = 0; px < 4; px++)
						{
							unsigned long tx = bx * 4 + (unsigned long)px;
							unsigned long ty = by * 4 + (unsigned long)py;
							int bit = py * 4 + px;
							if (tx < w && ty < h)
							{
								unsigned long ci = (cidx >> (bit * 2)) & 3UL;
								unsigned long ai = (unsigned long)((abits >> (bit * 3)) & 7ULL);
								unsigned char *d = &out[(ty * w + tx) * 4];
								d[0] = (unsigned char)cr[ci];
								d[1] = (unsigned char)cg[ci];
								d[2] = (unsigned char)cb[ci];
								d[3] = (unsigned char)pal[ai];
							}
						}
					}
				}
				else if (format == LP_FMT_DXT3)
				{
					const unsigned char *ab = src + boff;
					c0 = rd_u16(src + boff + 8);
					c1 = rd_u16(src + boff + 10);
					cidx = rd_u32(src + boff + 12);
					lp_rgb565_to_rgb(c0, &cr[0], &cg[0], &cb[0]);
					lp_rgb565_to_rgb(c1, &cr[1], &cg[1], &cb[1]);
					cr[2] = (2 * cr[0] + cr[1] + 1) / 3; cg[2] = (2 * cg[0] + cg[1] + 1) / 3; cb[2] = (2 * cb[0] + cb[1] + 1) / 3;
					cr[3] = (cr[0] + 2 * cr[1] + 1) / 3; cg[3] = (cg[0] + 2 * cg[1] + 1) / 3; cb[3] = (cb[0] + 2 * cb[1] + 1) / 3;
					for (py = 0; py < 4; py++)
					{
						unsigned short arow = rd_u16(ab + py * 2);
						for (px = 0; px < 4; px++)
						{
							unsigned long tx = bx * 4 + (unsigned long)px;
							unsigned long ty = by * 4 + (unsigned long)py;
							int bit = py * 4 + px;
							if (tx < w && ty < h)
							{
								unsigned long ci = (cidx >> (bit * 2)) & 3UL;
								unsigned char *d = &out[(ty * w + tx) * 4];
								d[0] = (unsigned char)cr[ci];
								d[1] = (unsigned char)cg[ci];
								d[2] = (unsigned char)cb[ci];
								d[3] = (unsigned char)(((arow >> (px * 4)) & 15) * 17);
							}
						}
					}
				}
				else
				{
					c0 = rd_u16(src + boff + 0);
					c1 = rd_u16(src + boff + 2);
					cidx = rd_u32(src + boff + 4);
					lp_rgb565_to_rgb(c0, &cr[0], &cg[0], &cb[0]);
					lp_rgb565_to_rgb(c1, &cr[1], &cg[1], &cb[1]);
					ca[0] = ca[1] = ca[2] = 255;
					if (c0 > c1)
					{
						cr[2] = (2 * cr[0] + cr[1] + 1) / 3; cg[2] = (2 * cg[0] + cg[1] + 1) / 3; cb[2] = (2 * cb[0] + cb[1] + 1) / 3;
						cr[3] = (cr[0] + 2 * cr[1] + 1) / 3; cg[3] = (cg[0] + 2 * cg[1] + 1) / 3; cb[3] = (cb[0] + 2 * cb[1] + 1) / 3;
						ca[3] = 255;
					}
					else
					{
						cr[2] = (cr[0] + cr[1]) / 2; cg[2] = (cg[0] + cg[1]) / 2; cb[2] = (cb[0] + cb[1]) / 2;
						cr[3] = cg[3] = cb[3] = ca[3] = 0;
					}
					for (py = 0; py < 4; py++)
					{
						for (px = 0; px < 4; px++)
						{
							unsigned long tx = bx * 4 + (unsigned long)px;
							unsigned long ty = by * 4 + (unsigned long)py;
							int bit = py * 4 + px;
							if (tx < w && ty < h)
							{
								unsigned long ci = (cidx >> (bit * 2)) & 3UL;
								unsigned char *d = &out[(ty * w + tx) * 4];
								d[0] = (unsigned char)cr[ci];
								d[1] = (unsigned char)cg[ci];
								d[2] = (unsigned char)cb[ci];
								d[3] = (unsigned char)ca[ci];
							}
						}
					}
				}
			}
		}
		return out;
	}
	free(out);
	return NULL;
}

/* ---------- cache presence and header-only tag extraction */

static int lp_card_installed(enum lp_card_id card, const char *data_root)
{
	if (card == LP_CARD_SPV3)
		return platform_has_spv3_maps(data_root, NULL, 0);
	return platform_has_xbox_maps(data_root);
}

static int lp_resolve_spv3_ui_path(const char *data_root, char *out_path, size_t cap)
{
	char spv3_dir[512];
	FILE *f;

	if (!platform_has_spv3_maps(data_root, spv3_dir, (int)sizeof(spv3_dir)))
		return 0;
	snprintf(out_path, cap, "%s/ui.yelo", spv3_dir);
	f = fopen(out_path, "rb");
	if (f)
	{
		fclose(f);
		return 1;
	}
	out_path[0] = '\0';
	return 0;
}

static int lp_resolve_haloce_ui_path(const char *data_root, char *out_path, size_t cap)
{
	static const char *const rels[] = { "maps/ui.map", "ui.map" };
	int i;

	if (!data_root || !data_root[0])
		return 0;
	for (i = 0; i < 2; i++)
	{
		FILE *f;
		snprintf(out_path, cap, "%s/%s", data_root, rels[i]);
		f = fopen(out_path, "rb");
		if (f)
		{
			fclose(f);
			return 1;
		}
	}
	out_path[0] = '\0';
	return 0;
}

/* Reads one bitmap frame directly from an uncompressed Halo/OpenSauce UI cache. */
static unsigned char *lp_extract_cache_bitmap(const char *map_path, const char *tag_name,
	long frame_index, unsigned long *out_w, unsigned long *out_h)
{
	FILE *f;
	unsigned char hdr[0x800];
	unsigned long tag_off, meta_sz, first_va, cnt, delta, i;
	unsigned char *meta;
	unsigned char *result = NULL;

	if (!map_path || !map_path[0] || !tag_name)
		return NULL;
	f = fopen(map_path, "rb");
	if (!f)
		return NULL;
	if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
		(memcmp(hdr, "daeh", 4) != 0 && memcmp(hdr, "head", 4) != 0))
	{
		fclose(f);
		return NULL;
	}
	tag_off = rd_u32(hdr + 0x10);
	meta_sz = rd_u32(hdr + 0x14);
	if (meta_sz < 0x30 || meta_sz > 32UL * 1024UL * 1024UL)
	{
		fclose(f);
		return NULL;
	}
	meta = malloc(meta_sz);
	if (!meta)
	{
		fclose(f);
		return NULL;
	}
	if (fseek(f, (long)tag_off, SEEK_SET) != 0 || fread(meta, 1, meta_sz, f) != meta_sz)
	{
		free(meta);
		fclose(f);
		return NULL;
	}
	first_va = rd_u32(meta + 0);
	cnt = rd_u32(meta + 12);
	if (cnt > 16384 || first_va < 0x28)
	{
		free(meta);
		fclose(f);
		return NULL;
	}
	delta = first_va - 0x28;
	for (i = 0; i < cnt; i++)
	{
		unsigned long eo = 0x28 + i * 32;
		const char *name;
		unsigned long no, doff, bc, boff, flags, w, h, fmt, po, ps;

		if (eo + 32 > meta_sz)
			break;
		if (memcmp(meta + eo, "mtib", 4) != 0)
			continue;
		no = rd_u32(meta + eo + 16);
		doff = rd_u32(meta + eo + 20);
		if (no < delta || doff < delta)
			continue;
		no -= delta;
		doff -= delta;
		if (no >= meta_sz || doff + 0x68 > meta_sz)
			continue;
		name = (const char *)(meta + no);
		if (lp_stricmp(name, tag_name) != 0)
			continue;
		bc = rd_u32(meta + doff + 0x60);
		boff = rd_u32(meta + doff + 0x64);
		if (boff < delta)
			break;
		boff -= delta;
		if (frame_index < 0 || (unsigned long)frame_index >= bc ||
			boff + (unsigned long)(frame_index + 1) * 48 > meta_sz)
			break;
		boff += (unsigned long)frame_index * 48;
		w = rd_u16(meta + boff + 4);
		h = rd_u16(meta + boff + 6);
		fmt = rd_u16(meta + boff + 12);
		flags = rd_u16(meta + boff + 14);
		po = rd_u32(meta + boff + 24);
		ps = rd_u32(meta + boff + 28);
		if (w > 0 && h > 0 && ps > 0 && ps <= 32UL * 1024UL * 1024UL && !(flags & 0x100))
		{
			unsigned char *raw = malloc(ps);
			if (raw)
			{
				if (fseek(f, (long)po, SEEK_SET) == 0 && fread(raw, 1, ps, f) == ps)
				{
					result = lp_decode_bitmap(raw, ps, w, h, (int)fmt, 0);
					if (result)
					{
						*out_w = w;
						*out_h = h;
					}
				}
				free(raw);
			}
		}
		break;
	}
	free(meta);
	fclose(f);
	return result;
}

static unsigned char *lp_load_override_png(const char *data_root, const char *leaf,
	unsigned long *w, unsigned long *h)
{
	char path[640];
	FILE *f;
	long sz;
	unsigned char *buf;
	unsigned char *px;

	if (!data_root || !data_root[0])
		return NULL;
	snprintf(path, sizeof(path), "%s/launchpad/%s", data_root, leaf);
	f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz <= 0 || sz > 16L * 1024L * 1024L)
	{
		fclose(f);
		return NULL;
	}
	buf = malloc((size_t)sz);
	if (!buf)
	{
		fclose(f);
		return NULL;
	}
	if (fread(buf, 1, (size_t)sz, f) != (size_t)sz)
	{
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	px = hud_hires_png_decode(buf, (unsigned long)sz, w, h);
	free(buf);
	return px;
}

/* Trims trailing black padding (e.g. 142x114 thumbnails inside 256x128 Halo sp_levels). */
static void lp_trim_black_borders(struct lp_rgba_image *img)
{
	unsigned long x, y, max_x = 0, max_y = 0;
	unsigned char *cropped;

	if (!img || !img->pixels || img->width < 16 || img->height < 16)
		return;
	for (y = 0; y < img->height; y++)
	{
		for (x = 0; x < img->width; x++)
		{
			const unsigned char *p = &img->pixels[(y * img->width + x) * 4];
			if (p[3] > 24 && (p[0] > 14 || p[1] > 14 || p[2] > 14))
			{
				if (x + 1 > max_x) max_x = x + 1;
				if (y + 1 > max_y) max_y = y + 1;
			}
		}
	}
	if (max_x >= (img->width * 2) / 5 && max_y >= (img->height * 2) / 5 &&
		(max_x < img->width - 4 || max_y < img->height - 4))
	{
		cropped = malloc((size_t)(max_x * max_y * 4));
		if (cropped)
		{
			for (y = 0; y < max_y; y++)
				memcpy(cropped + y * max_x * 4, img->pixels + y * img->width * 4, max_x * 4);
			free(img->pixels);
			img->pixels = cropped;
			img->width = max_x;
			img->height = max_y;
		}
	}
}

/* Converts opaque black-keyed logos (e.g. ui\shell\main_menu\halo_logo) to clean alpha. */
static void lp_prepare_logo_alpha(struct lp_rgba_image *logo)
{
	unsigned long i, n;
	unsigned long corners[4];
	int opaque_black_corners = 0;

	if (!logo || !logo->pixels || !logo->width || !logo->height)
		return;
	corners[0] = 0;
	corners[1] = logo->width - 1;
	corners[2] = (logo->height - 1) * logo->width;
	corners[3] = logo->height * logo->width - 1;
	for (i = 0; i < 4; i++)
	{
		const unsigned char *p = &logo->pixels[corners[i] * 4];
		if (p[3] > 200 && p[0] < 24 && p[1] < 24 && p[2] < 24)
			opaque_black_corners++;
	}
	if (opaque_black_corners < 3)
		return;
	n = logo->width * logo->height;
	for (i = 0; i < n; i++)
	{
		unsigned char *p = &logo->pixels[i * 4];
		int m = p[0] > p[1] ? p[0] : p[1];
		int a;
		if (p[2] > m) m = p[2];
		if (m <= 12)
		{
			p[3] = 0;
		}
		else if (m < 72)
		{
			a = (m - 12) * 255 / 60;
			p[3] = (unsigned char)((a * p[3]) / 255);
			p[0] = clamp_u8(p[0] * 255 / (a > 40 ? a : 40));
			p[1] = clamp_u8(p[1] * 255 / (a > 40 ? a : 40));
			p[2] = clamp_u8(p[2] * 255 / (a > 40 ? a : 40));
		}
	}
}

void launchpad_art_set_haloce_bitmap(int slot_kind, const unsigned char *data,
	unsigned long size, unsigned long width, unsigned long height, int format, int swizzled)
{
	struct lp_rgba_image *slot =
		(slot_kind == 1) ? &lp_logo_cache[LP_CARD_XBOX] :
		(slot_kind == 2) ? &lp_bg_cache[LP_CARD_XBOX] : &lp_bg_cache[LP_CARD_OPENCE];
	unsigned char *decoded;

	if (!data || !size || !width || !height)
		return;
	decoded = lp_decode_bitmap(data, size, width, height, format, swizzled);
	if (!decoded)
		return;
	free(slot->pixels);
	slot->pixels = decoded;
	slot->width = width;
	slot->height = height;
	slot->attempted = 1;
	if (slot_kind == 1)
		lp_prepare_logo_alpha(slot);
	else
		lp_trim_black_borders(slot);
}

void launchpad_art_clear_cached_sources(void)
{
	/* Preserve XBOX logo & OPENCE bg if pushed directly from ui.map; clear SPV3 cache. */
	free(lp_bg_cache[LP_CARD_SPV3].pixels);
	memset(&lp_bg_cache[LP_CARD_SPV3], 0, sizeof(lp_bg_cache[LP_CARD_SPV3]));
	free(lp_logo_cache[LP_CARD_SPV3].pixels);
	memset(&lp_logo_cache[LP_CARD_SPV3], 0, sizeof(lp_logo_cache[LP_CARD_SPV3]));
}

static void lp_crop_spv3_card_frame(struct lp_rgba_image *img)
{
	unsigned long x0, y0, x1, y1, nw, nh, y;
	unsigned char *cropped;

	if (!img || !img->pixels || img->width < 900 || img->height < 400)
		return;
	/* SPV3 customization art (1571x738) has outer alpha margin and grey chamfer frame. */
	x0 = (unsigned long)((float)img->width * 0.142f);
	x1 = (unsigned long)((float)img->width * 0.858f);
	y0 = (unsigned long)((float)img->height * 0.278f);
	y1 = (unsigned long)((float)img->height * 0.722f);
	if (x1 <= x0 + 64 || y1 <= y0 + 32)
		return;
	nw = x1 - x0;
	nh = y1 - y0;
	cropped = malloc((size_t)(nw * nh * 4));
	if (!cropped)
		return;
	for (y = 0; y < nh; y++)
		memcpy(cropped + y * nw * 4, img->pixels + ((y0 + y) * img->width + x0) * 4, nw * 4);
	free(img->pixels);
	img->pixels = cropped;
	img->width = nw;
	img->height = nh;
}

static void lp_ensure_title_sources(enum lp_card_id card, const char *data_root)
{
	const char *root = data_root ? data_root : "";
	char map_path[512];

	if (!lp_bg_cache[card].attempted ||
		(card == LP_CARD_SPV3 && !lp_bg_cache[card].pixels && strcmp(lp_bg_cache[card].cached_root, root) != 0))
	{
		const char *bg_png = card == LP_CARD_XBOX ? "xbox.png" :
			(card == LP_CARD_OPENCE ? "opence.png" : "spv3.png");
		lp_bg_cache[card].attempted = 1;
		snprintf(lp_bg_cache[card].cached_root, sizeof(lp_bg_cache[card].cached_root), "%s", root);
		free(lp_bg_cache[card].pixels);
		lp_bg_cache[card].pixels = lp_load_override_png(root, bg_png,
			&lp_bg_cache[card].width, &lp_bg_cache[card].height);
		if (!lp_bg_cache[card].pixels && card == LP_CARD_SPV3 &&
			lp_resolve_spv3_ui_path(root, map_path, sizeof(map_path)))
		{
			static const char *const spv3_bg_tags[] = {
				"ui\\shell\\spv3_ui\\customization\\a30_1",
				"ui\\shell\\spv3_ui\\customization\\b30_1",
				"cmt\\scenarios\\singleplayer\\a10\\sky\\sky_x10\\bitmaps\\sky_x10_galaxy"
			};
			int ti;
			for (ti = 0; ti < 3 && !lp_bg_cache[card].pixels; ti++)
			{
				lp_bg_cache[card].pixels = lp_extract_cache_bitmap(map_path,
					spv3_bg_tags[ti], 0,
					&lp_bg_cache[card].width, &lp_bg_cache[card].height);
				if (lp_bg_cache[card].pixels && ti < 2)
					lp_crop_spv3_card_frame(&lp_bg_cache[card]);
			}
			lp_trim_black_borders(&lp_bg_cache[card]);
		}
		else if (!lp_bg_cache[card].pixels && card != LP_CARD_SPV3 &&
			lp_resolve_haloce_ui_path(root, map_path, sizeof(map_path)))
		{
			const char *bg_tag = (card == LP_CARD_XBOX) ?
				"scenery\\halo\\bitmaps\\halo outer ring" :
				"sky\\sky_x10\\bitmaps\\galaxy";
			lp_bg_cache[card].pixels = lp_extract_cache_bitmap(map_path, bg_tag, 0,
				&lp_bg_cache[card].width, &lp_bg_cache[card].height);
			lp_trim_black_borders(&lp_bg_cache[card]);
		}
	}

	if (!lp_logo_cache[card].attempted ||
		(card == LP_CARD_SPV3 && !lp_logo_cache[card].pixels && strcmp(lp_logo_cache[card].cached_root, root) != 0))
	{
		const char *logo_png = card == LP_CARD_XBOX ? "xbox_logo.png" :
			(card == LP_CARD_OPENCE ? "opence_logo.png" : "spv3_logo.png");
		lp_logo_cache[card].attempted = 1;
		snprintf(lp_logo_cache[card].cached_root, sizeof(lp_logo_cache[card].cached_root), "%s", root);
		free(lp_logo_cache[card].pixels);
		lp_logo_cache[card].pixels = lp_load_override_png(root, logo_png,
			&lp_logo_cache[card].width, &lp_logo_cache[card].height);
		if (!lp_logo_cache[card].pixels && card == LP_CARD_SPV3 &&
			lp_resolve_spv3_ui_path(root, map_path, sizeof(map_path)))
		{
			lp_logo_cache[card].pixels = lp_extract_cache_bitmap(map_path,
				"ui\\spv3_logo", 0,
				&lp_logo_cache[card].width, &lp_logo_cache[card].height);
		}
		else if (!lp_logo_cache[card].pixels && card == LP_CARD_XBOX &&
			lp_resolve_haloce_ui_path(root, map_path, sizeof(map_path)))
		{
			lp_logo_cache[card].pixels = lp_extract_cache_bitmap(map_path,
				"ui\\shell\\main_menu\\halo_logo", 0,
				&lp_logo_cache[card].width, &lp_logo_cache[card].height);
		}
		lp_prepare_logo_alpha(&lp_logo_cache[card]);
	}
}

/* ---------- image scaling, glow, scrim, and shapes */

static void lp_find_alpha_bounds(const unsigned char *img, unsigned long w, unsigned long h,
	unsigned long *bx0, unsigned long *by0, unsigned long *bx1, unsigned long *by1)
{
	unsigned long x, y;
	unsigned long x0 = w, y0 = h, x1 = 0, y1 = 0;

	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			if (img[(y * w + x) * 4 + 3] > 14)
			{
				if (x < x0) x0 = x;
				if (x + 1 > x1) x1 = x + 1;
				if (y < y0) y0 = y;
				if (y + 1 > y1) y1 = y + 1;
			}
		}
	}
	if (x1 <= x0 || y1 <= y0)
	{
		*bx0 = 0; *by0 = 0; *bx1 = w; *by1 = h;
	}
	else
	{
		*bx0 = x0; *by0 = y0; *bx1 = x1; *by1 = y1;
	}
}

static float lp_cubic_weight(float t)
{
	float a = t < 0.0f ? -t : t;
	if (a < 1.0f)
		return (1.5f * a - 2.5f) * a * a + 1.0f;
	if (a < 2.0f)
		return ((-0.5f * a + 2.5f) * a - 4.0f) * a + 2.0f;
	return 0.0f;
}

static void lp_sample_bicubic(const unsigned char *img, unsigned long iw, unsigned long ih,
	float u, float v, int out[4])
{
	float fx = u * (float)iw - 0.5f;
	float fy = v * (float)ih - 0.5f;
	int ix = (int)floorf(fx);
	int iy = (int)floorf(fy);
	float tx = fx - (float)ix;
	float ty = fy - (float)iy;
	float wx[4], wy[4];
	float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
	int m, n;

	for (m = 0; m < 4; m++)
	{
		wx[m] = lp_cubic_weight((float)(m - 1) - tx);
		wy[m] = lp_cubic_weight((float)(m - 1) - ty);
	}
	for (n = 0; n < 4; n++)
	{
		int sy = iy + (n - 1);
		float wy_n = wy[n];
		if (sy < 0) sy = 0;
		if (sy >= (int)ih) sy = (int)ih - 1;
		for (m = 0; m < 4; m++)
		{
			int sx = ix + (m - 1);
			const unsigned char *p;
			float w = wx[m] * wy_n;
			float a;
			if (sx < 0) sx = 0;
			if (sx >= (int)iw) sx = (int)iw - 1;
			p = &img[(sy * (int)iw + sx) * 4];
			a = (float)p[3] / 255.0f;
			pr += (float)p[0] * a * w;
			pg += (float)p[1] * a * w;
			pb += (float)p[2] * a * w;
			pa += (float)p[3] * w;
		}
	}
	if (pa > 1.0f)
	{
		float inv_a = 255.0f / pa;
		out[0] = clamp_u8((int)(pr * inv_a + 0.5f));
		out[1] = clamp_u8((int)(pg * inv_a + 0.5f));
		out[2] = clamp_u8((int)(pb * inv_a + 0.5f));
	}
	else
	{
		out[0] = out[1] = out[2] = 0;
	}
	out[3] = clamp_u8((int)(pa + 0.5f));
}

static void lp_draw_logo_with_white_glow(unsigned char *canvas, int cw, int ch,
	const struct lp_rgba_image *logo, int target_cx, int target_cy,
	int max_w, int max_h, float logo_alpha)
{
	unsigned long bx0, by0, bx1, by1, sw, sh;
	float scale;
	int dw, dh, ox, oy;
	int pad = 32;
	int gw, gh, x, y, k;
	unsigned char *alpha_map, *blur1, *blur2;

	if (!logo || !logo->pixels || !logo->width || !logo->height)
		return;
	lp_find_alpha_bounds(logo->pixels, logo->width, logo->height, &bx0, &by0, &bx1, &by1);
	sw = bx1 - bx0;
	sh = by1 - by0;
	scale = (float)max_w / (float)sw;
	if ((float)max_h / (float)sh < scale)
		scale = (float)max_h / (float)sh;
	dw = (int)(sw * scale + 0.5f);
	dh = (int)(sh * scale + 0.5f);
	if (dw < 8 || dh < 8)
		return;
	ox = target_cx - dw / 2;
	oy = target_cy - dh / 2;
	gw = dw + pad * 2;
	gh = dh + pad * 2;
	alpha_map = calloc((size_t)(gw * gh), 1);
	blur1 = calloc((size_t)(gw * gh), 1);
	blur2 = calloc((size_t)(gw * gh), 1);
	if (!alpha_map || !blur1 || !blur2)
	{
		free(alpha_map);
		free(blur1);
		free(blur2);
		return;
	}
	for (y = 0; y < dh; y++)
	{
		float v = ((float)by0 + ((float)y + 0.5f) / (float)dh * (float)sh) / (float)logo->height;
		for (x = 0; x < dw; x++)
		{
			float u = ((float)bx0 + ((float)x + 0.5f) / (float)dw * (float)sw) / (float)logo->width;
			int rgba[4];
			lp_sample_bicubic(logo->pixels, logo->width, logo->height, u, v, rgba);
			alpha_map[(y + pad) * gw + (x + pad)] = clamp_u8(rgba[3]);
		}
	}
	/* 2-pass separable box blur for clean HD white outer glow */
	memcpy(blur2, alpha_map, (size_t)(gw * gh));
	for (k = 0; k < 2; k++)
	{
		int rad = (k == 0) ? 14 : 10;
		for (y = 0; y < gh; y++)
		{
			const unsigned char *row = blur2 + y * gw;
			unsigned char *dst_row = blur1 + y * gw;
			int sum = 0, cnt = 0, rx;
			for (rx = 0; rx <= rad && rx < gw; rx++)
			{
				sum += row[rx];
				cnt++;
			}
			for (x = 0; x < gw; x++)
			{
				int add_x = x + rad + 1;
				int rem_x = x - rad;
				dst_row[x] = (unsigned char)(sum / (cnt > 0 ? cnt : 1));
				if (add_x < gw) { sum += row[add_x]; cnt++; }
				if (rem_x >= 0) { sum -= row[rem_x]; cnt--; }
			}
		}
		for (x = 0; x < gw; x++)
		{
			int sum = 0, cnt = 0, ry;
			for (ry = 0; ry <= rad && ry < gh; ry++)
			{
				sum += blur1[ry * gw + x];
				cnt++;
			}
			for (y = 0; y < gh; y++)
			{
				int add_y = y + rad + 1;
				int rem_y = y - rad;
				blur2[y * gw + x] = (unsigned char)(sum / (cnt > 0 ? cnt : 1));
				if (add_y < gh) { sum += blur1[add_y * gw + x]; cnt++; }
				if (rem_y >= 0) { sum -= blur1[rem_y * gw + x]; cnt--; }
			}
		}
	}
	for (y = 0; y < gh; y++)
	{
		int py = oy - pad + y;
		if (py < LP_INNER_Y0 || py >= LP_INNER_Y1)
			continue;
		for (x = 0; x < gw; x++)
		{
			int px = ox - pad + x;
			int ga;
			if (px < LP_INNER_X0 || px >= LP_INNER_X1)
				continue;
			ga = (int)((float)blur2[y * gw + x] * 1.15f * logo_alpha);
			if (ga > 220) ga = 220;
			if (ga > 4)
				lp_blend_pixel(&canvas[(py * cw + px) * 4], 235, 248, 255, ga);
		}
	}
	for (y = 0; y < dh; y++)
	{
		int py = oy + y;
		float v;
		if (py < LP_INNER_Y0 || py >= LP_INNER_Y1)
			continue;
		v = ((float)by0 + ((float)y + 0.5f) / (float)dh * (float)sh) / (float)logo->height;
		for (x = 0; x < dw; x++)
		{
			int px = ox + x;
			float u;
			int rgba[4];
			int a;
			if (px < LP_INNER_X0 || px >= LP_INNER_X1)
				continue;
			u = ((float)bx0 + ((float)x + 0.5f) / (float)dw * (float)sw) / (float)logo->width;
			lp_sample_bicubic(logo->pixels, logo->width, logo->height, u, v, rgba);
			a = (int)((float)rgba[3] * logo_alpha);
			if (a > 2)
				lp_blend_pixel(&canvas[(py * cw + px) * 4], rgba[0], rgba[1], rgba[2], a);
		}
	}
	free(alpha_map);
	free(blur1);
	free(blur2);
}

static void lp_fill_round_rect(unsigned char *canvas, int cw, int ch,
	int x0, int y0, int x1, int y1, int rad,
	int fr, int fg, int fb, int fa,
	int br, int bg, int bb, int ba, int bthick)
{
	int x, y;

	for (y = y0 - 4; y <= y1 + 4; y++)
	{
		if (y < 0 || y >= ch)
			continue;
		for (x = x0 - 4; x <= x1 + 4; x++)
		{
			int cx, cy;
			float dist, outer_cov, inner_cov;

			if (x < 0 || x >= cw)
				continue;
			cx = x < x0 + rad ? (x0 + rad) : (x > x1 - 1 - rad ? (x1 - 1 - rad) : x);
			cy = y < y0 + rad ? (y0 + rad) : (y > y1 - 1 - rad ? (y1 - 1 - rad) : y);
			dist = sqrtf((float)((x - cx) * (x - cx) + (y - cy) * (y - cy))) - (float)rad;
			if (x >= x0 + rad && x <= x1 - 1 - rad && y >= y0 && y < y1)
				dist = (float)-((y - y0 < y1 - 1 - y) ? (y - y0) : (y1 - 1 - y));
			if (y >= y0 + rad && y <= y1 - 1 - rad && x >= x0 && x < x1)
				dist = (float)-((x - x0 < x1 - 1 - x) ? (x - x0) : (x1 - 1 - x));
			outer_cov = 0.5f - dist;
			if (outer_cov < 0.0f) outer_cov = 0.0f;
			if (outer_cov > 1.0f) outer_cov = 1.0f;
			inner_cov = 0.5f - (dist + (float)bthick);
			if (inner_cov < 0.0f) inner_cov = 0.0f;
			if (inner_cov > 1.0f) inner_cov = 1.0f;
			if (outer_cov > 0.0f)
			{
				if (inner_cov > 0.0f && fa > 0)
					lp_blend_pixel(&canvas[(y * cw + x) * 4], fr, fg, fb, (int)((float)fa * inner_cov));
				if (outer_cov > inner_cov && ba > 0)
				{
					int b_a = (int)((float)ba * (outer_cov - inner_cov));
					lp_blend_pixel(&canvas[(y * cw + x) * 4], br, bg, bb, b_a);
				}
			}
		}
	}
}

static void lp_draw_chevron_trio(unsigned char *canvas, int cw, int ch,
	int cx, int cy, int dir_right, int r, int g, int b)
{
	int c, dy, t;

	for (c = -1; c <= 1; c++)
	{
		int base_x = cx + c * 16;
		int alpha = c == 0 ? 245 : (dir_right ? (c > 0 ? 255 : 155) : (c < 0 ? 255 : 155));
		for (dy = -16; dy <= 16; dy++)
		{
			int py = cy + dy;
			int span = 12 - (dy < 0 ? -dy : dy) * 12 / 16;
			for (t = 0; t < 6; t++)
			{
				int px = base_x + (dir_right ? (span - t) : (-span + t));
				if (px >= 0 && px < cw && py >= 0 && py < ch)
					lp_blend_pixel(&canvas[(py * cw + px) * 4], r, g, b, alpha);
			}
		}
	}
}

/* ---------- metallic wordmarks and card compositing */

static int lp_build_chrome_wordmark(const stbtt_fontinfo *font, const char *text,
	int bot_r, int bot_g, int bot_b, struct lp_rgba_image *out)
{
	float px_h = 160.0f;
	float track = 4.0f;
	int pad = 24;
	float scale;
	int ascent = 0, descent = 0, line_gap = 0;
	int w, h;
	unsigned char *mask;
	unsigned char *rgba;
	float pen_x, baseline;
	int prev = 0;
	int min_y, max_y;
	int x, y;
	const char *p;

	memset(out, 0, sizeof(*out));
	if (!font || !text || !*text)
		return 0;
	scale = stbtt_ScaleForPixelHeight(font, px_h);
	stbtt_GetFontVMetrics(font, &ascent, &descent, &line_gap);
	w = (int)ceilf(lp_measure_text(font, px_h, track, text)) + pad * 2 + 32;
	h = (int)ceilf((float)(ascent - descent) * scale) + pad * 2 + 24;
	if (w < 32 || h < 32)
		return 0;

	mask = calloc((size_t)(w * h), 1);
	rgba = calloc((size_t)(w * h * 4), 1);
	if (!mask || !rgba)
	{
		free(mask);
		free(rgba);
		return 0;
	}

	pen_x = (float)pad + 8.0f;
	baseline = (float)pad + (float)ascent * scale + 8.0f;
	min_y = h;
	max_y = 0;

	for (p = text; *p; p++)
	{
		unsigned char c = (unsigned char)*p;
		int adv = 0, lsb = 0;
		int gx0 = 0, gy0 = 0, gx1 = 0, gy1 = 0;
		int gw, gh;

		if (prev)
			pen_x += (float)stbtt_GetCodepointKernAdvance(font, prev, (int)c) * scale;
		stbtt_GetCodepointHMetrics(font, (int)c, &adv, &lsb);
		stbtt_GetCodepointBitmapBox(font, (int)c, scale, scale, &gx0, &gy0, &gx1, &gy1);
		gw = gx1 - gx0;
		gh = gy1 - gy0;
		if (gw > 0 && gh > 0)
		{
			unsigned char *bmp = malloc((size_t)(gw * gh));
			if (bmp)
			{
				int rx, ry;
				int ox = (int)floorf(pen_x + (float)gx0);
				int oy = (int)floorf(baseline + (float)gy0);

				stbtt_MakeCodepointBitmap(font, bmp, gw, gh, gw, scale, scale, (int)c);
				for (ry = 0; ry < gh; ry++)
				{
					int py = oy + ry;
					if (py < 0 || py >= h)
						continue;
					for (rx = 0; rx < gw; rx++)
					{
						int px = ox + rx;
						unsigned char a;
						if (px < 0 || px >= w)
							continue;
						a = bmp[ry * gw + rx];
						if (a > mask[py * w + px])
							mask[py * w + px] = a;
						if (a > 16)
						{
							if (py < min_y) min_y = py;
							if (py > max_y) max_y = py;
						}
					}
				}
				free(bmp);
			}
		}
		pen_x += (float)adv * scale + track;
		prev = (int)c;
	}

	if (max_y <= min_y)
	{
		free(mask);
		free(rgba);
		return 0;
	}

	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			int dx, dy;
			int max_a = 0;
			for (dy = -3; dy <= 3; dy++)
			{
				int sy = y + dy;
				if (sy < 0 || sy >= h)
					continue;
				for (dx = -3; dx <= 3; dx++)
				{
					int sx = x + dx;
					int a;
					if (sx < 0 || sx >= w || dx * dx + dy * dy > 10)
						continue;
					a = mask[sy * w + sx];
					if (a > max_a)
						max_a = a;
				}
			}
			if (max_a > 0)
			{
				unsigned char *d = &rgba[(y * w + x) * 4];
				d[0] = 14;
				d[1] = 32;
				d[2] = 48;
				d[3] = (unsigned char)max_a;
			}
		}
	}

	for (y = min_y; y <= max_y; y++)
	{
		float t = (float)(y - min_y) / (float)(max_y - min_y);
		int fr, fg, fb;

		if (t < 0.0f) t = 0.0f;
		if (t > 1.0f) t = 1.0f;
		if (t <= 0.48f)
		{
			float u = t / 0.48f;
			fr = (int)(255.0f + (225.0f - 255.0f) * u + 0.5f);
			fg = (int)(255.0f + (242.0f - 255.0f) * u + 0.5f);
			fb = 255;
		}
		else
		{
			float u = (t - 0.48f) / 0.52f;
			fr = (int)(225.0f + ((float)bot_r - 225.0f) * u + 0.5f);
			fg = (int)(242.0f + ((float)bot_g - 242.0f) * u + 0.5f);
			fb = (int)(255.0f + ((float)bot_b - 255.0f) * u + 0.5f);
		}
		for (x = 0; x < w; x++)
		{
			int ma = mask[y * w + x];
			if (ma > 0)
				lp_blend_pixel(&rgba[(y * w + x) * 4], fr, fg, fb, ma);
		}
	}

	free(mask);
	out->pixels = rgba;
	out->width = (unsigned long)w;
	out->height = (unsigned long)h;
	out->attempted = 1;
	return 1;
}

static unsigned char *lp_render_card_rgba(enum lp_card_id card, int focused, const char *data_root,
	unsigned long *out_w, unsigned long *out_h)
{
	unsigned char *canvas = calloc((size_t)(LP_CARD_W * LP_CARD_H * 4), 1);
	int installed = lp_card_installed(card, data_root);
	const struct lp_rgba_image *bg;
	const struct lp_rgba_image *logo;
	const stbtt_fontinfo *font_bold;
	const stbtt_fontinfo *font_semi;
	int cw = LP_INNER_X1 - LP_INNER_X0;
	int ch = LP_INNER_Y1 - LP_INNER_Y0;
	int x, y;
	float bright;

	if (!canvas)
		return NULL;
	lp_ensure_fonts();
	lp_ensure_title_sources(card, data_root);
	bg = &lp_bg_cache[card];
	logo = &lp_logo_cache[card];
	font_bold = lp_fonts.has_bold ? &lp_fonts.bold : NULL;
	font_semi = lp_fonts.has_semi ? &lp_fonts.semi : NULL;

	/* Outer focus bloom */
	if (focused)
	{
		int br = installed ? (card == LP_CARD_XBOX ? 96 : 80) : 255;
		int bgc = installed ? (card == LP_CARD_XBOX ? 235 : 210) : 75;
		int bb = installed ? (card == LP_CARD_XBOX ? 132 : 255) : 85;
		for (y = 0; y < LP_CARD_H; y++)
		{
			int dy = y < LP_INNER_Y0 ? (LP_INNER_Y0 - y) : (y >= LP_INNER_Y1 ? (y - LP_INNER_Y1 + 1) : 0);
			for (x = 0; x < LP_CARD_W; x++)
			{
				int dx = x < LP_INNER_X0 ? (LP_INNER_X0 - x) : (x >= LP_INNER_X1 ? (x - LP_INNER_X1 + 1) : 0);
				float d = sqrtf((float)(dx * dx + dy * dy));
				if (d > 0.0f && d < 20.0f)
				{
					int ga = (int)(110.0f * (1.0f - d / 20.0f) * (1.0f - d / 20.0f));
					lp_blend_pixel(&canvas[(y * LP_CARD_W + x) * 4], br, bgc, bb, ga);
				}
			}
		}
	}

	/* Inner card background (cover-crop bicubic + atmospheric gradient fallback + dark scrim) */
	bright = installed ? (focused ? 1.03f : 0.80f) : (focused ? 0.44f : 0.32f);
	for (y = LP_INNER_Y0; y < LP_INNER_Y1; y++)
	{
		float ny = (float)(y - LP_INNER_Y0) / (float)ch;
		for (x = LP_INNER_X0; x < LP_INNER_X1; x++)
		{
			float nx = (float)(x - LP_INNER_X0) / (float)cw;
			int r = 12, g = 28, b = 46;
			float scrim;

			if (bg && bg->pixels && bg->width > 0 && bg->height > 0)
			{
				int rgba[4];
				float img_ar = (float)bg->width / (float)bg->height;
				float card_ar = (float)cw / (float)ch;
				float u = nx, v = ny;

				if (card_ar > img_ar)
				{
					float span_v = img_ar / card_ar;
					float v_bias = (card == LP_CARD_SPV3) ? 0.60f : 0.42f;
					v = (1.0f - span_v) * v_bias + ny * span_v;
				}
				else
				{
					float span_u = card_ar / img_ar;
					u = (1.0f - span_u) * 0.5f + nx * span_u;
				}
				lp_sample_bicubic(bg->pixels, bg->width, bg->height, u, v, rgba);
				r = (rgba[0] * rgba[3] + 10 * (255 - rgba[3])) / 255;
				g = (rgba[1] * rgba[3] + 22 * (255 - rgba[3])) / 255;
				b = (rgba[2] * rgba[3] + 40 * (255 - rgba[3])) / 255;
				if (card == LP_CARD_XBOX)
				{
					/* Harmonize Halo CE bitmap into crisp Original Xbox emerald palette */
					r = clamp_u8((r * 84 + 20) / 100);
					g = clamp_u8((g * 124 + 34) / 100);
					b = clamp_u8((b * 88 + 18) / 100);
				}
			}
			else
			{
				float ring_dx = nx - 0.64f;
				float ring_dy = (ny - 0.92f) * 0.42f;
				float ring_d = sqrtf(ring_dx * ring_dx + ring_dy * ring_dy);
				float ring_band = expf(-powf((ring_d - 0.44f) * 28.0f, 2.0f));
				float horizon_glow = expf(-powf((ny - 0.72f) * 4.5f, 2.0f)) * (0.4f + 0.6f * nx);
				unsigned long sh = (unsigned long)(x * 73856093UL) ^ (unsigned long)(y * 19349663UL);
				float star = ((sh & 1023UL) == 0UL) ? (0.45f + 0.55f * (float)((sh >> 10) & 15UL) / 15.0f) : 0.0f;

				if (card == LP_CARD_XBOX)
				{
					/* Classic Xbox emerald orbital ring horizon */
					r = (int)(10.0f + 22.0f * nx + 18.0f * ring_band + 16.0f * horizon_glow + 110.0f * star);
					g = (int)(36.0f + 64.0f * nx + 54.0f * ring_band + 48.0f * horizon_glow + 140.0f * star);
					b = (int)(18.0f + 28.0f * nx + 24.0f * ring_band + 22.0f * horizon_glow + 110.0f * star);
				}
				else if (card == LP_CARD_OPENCE)
				{
					/* Halo cerulean orbital ring horizon */
					r = (int)(18.0f + 36.0f * nx + 34.0f * ring_band + 28.0f * horizon_glow + 140.0f * star);
					g = (int)(48.0f + 56.0f * nx + 56.0f * ring_band + 44.0f * horizon_glow + 160.0f * star);
					b = (int)(92.0f + 78.0f * nx + 74.0f * ring_band + 58.0f * horizon_glow + 185.0f * star);
				}
				else
				{
					/* SPV3 deep cobalt starfield + ring horizon */
					r = (int)(10.0f + 34.0f * powf(nx, 1.4f) + 28.0f * ring_band + 22.0f * horizon_glow + 150.0f * star);
					g = (int)(20.0f + 42.0f * powf(nx, 1.3f) + 42.0f * ring_band + 32.0f * horizon_glow + 170.0f * star);
					b = (int)(44.0f + 68.0f * nx + 68.0f * ring_band + 52.0f * horizon_glow + 200.0f * star);
				}
			}

			if (!installed)
			{
				int luma = (r * 77 + g * 150 + b * 29) >> 8;
				r = (r + luma * 3) >> 2;
				g = (g + luma * 3) >> 2;
				b = (b + luma * 3) >> 2;
			}

			r = (int)((float)r * bright);
			g = (int)((float)g * bright);
			b = (int)((float)b * bright);

			scrim = (1.0f - nx * 1.15f);
			if (scrim < 0.0f) scrim = 0.0f;
			scrim = scrim * 0.48f + (1.0f - ny) * 0.12f;
			if (scrim > 0.62f) scrim = 0.62f;
			r = (int)((float)r * (1.0f - scrim) + 4.0f * scrim);
			g = (int)((float)g * (1.0f - scrim) + 10.0f * scrim);
			b = (int)((float)b * (1.0f - scrim) + 18.0f * scrim);

			canvas[(y * LP_CARD_W + x) * 4 + 0] = clamp_u8(r);
			canvas[(y * LP_CARD_W + x) * 4 + 1] = clamp_u8(g);
			canvas[(y * LP_CARD_W + x) * 4 + 2] = clamp_u8(b);
			canvas[(y * LP_CARD_W + x) * 4 + 3] = 255;
		}
	}

	/* Right-hand title logo / metallic wordmark */
	{
		float logo_alpha = installed ? (focused ? 1.0f : 0.90f) : (focused ? 0.45f : 0.35f);
		if (card == LP_CARD_XBOX)
		{
			if (logo && logo->pixels)
			{
				lp_draw_logo_with_white_glow(canvas, LP_CARD_W, LP_CARD_H,
					logo, LP_INNER_X1 - 268, LP_INNER_Y0 + 132, 460, 172, logo_alpha);
			}
			else
			{
				const stbtt_fontinfo *font_disp = lp_fonts.has_display ? &lp_fonts.display : font_bold;
				struct lp_rgba_image xbox_wordmark;
				int cx = LP_INNER_X1 - 284;
				if (lp_build_chrome_wordmark(font_disp, "XBOX", 128, 224, 146, &xbox_wordmark))
				{
					lp_draw_logo_with_white_glow(canvas, LP_CARD_W, LP_CARD_H,
						&xbox_wordmark, cx, LP_INNER_Y0 + 128, 460, 148, logo_alpha);
					free(xbox_wordmark.pixels);
				}
			}
			if (font_semi)
			{
				int cx = LP_INNER_X1 - 278;
				const char *sub = "O R I G I N A L   X B O X   E D I T I O N";
				float sw = lp_measure_text(font_semi, 23.0f, 1.8f, sub);
				lp_draw_text_shadow(canvas, LP_CARD_W, LP_CARD_H, font_semi, 23.0f,
					(float)cx - sw * 0.5f, (float)(LP_INNER_Y1 - 48), 1.8f,
					220, 248, 228, (int)(235.0f * logo_alpha), 165, sub);
			}
		}
		else if (card == LP_CARD_OPENCE)
		{
			const stbtt_fontinfo *font_disp = lp_fonts.has_display ? &lp_fonts.display : font_bold;
			struct lp_rgba_image opence_logo;
			int cx = LP_INNER_X1 - 300;
			int ry;

			if (lp_build_chrome_wordmark(font_disp, "CONTENT EVOLVED", 120, 200, 255, &opence_logo))
			{
				lp_draw_logo_with_white_glow(canvas, LP_CARD_W, LP_CARD_H,
					&opence_logo, cx, LP_INNER_Y0 + 132, 512, 152, logo_alpha);
				free(opence_logo.pixels);
			}
			else if (font_bold)
			{
				float tw = lp_measure_text(font_bold, 56.0f, 3.6f, "CONTENT EVOLVED");
				lp_draw_text_shadow(canvas, LP_CARD_W, LP_CARD_H, font_bold, 56.0f,
					(float)cx - tw * 0.5f, (float)(LP_INNER_Y0 + 92), 3.6f,
					230, 244, 255, (int)(240.0f * logo_alpha), 190, "CONTENT EVOLVED");
			}
			for (ry = LP_INNER_Y1 - 72; ry <= LP_INNER_Y1 - 69; ry++)
			{
				int rx;
				if (ry < LP_INNER_Y0 || ry >= LP_INNER_Y1)
					continue;
				for (rx = cx - 220; rx <= cx + 220; rx++)
				{
					float dn = (float)(rx > cx ? rx - cx : cx - rx) / 220.0f;
					float fade = 1.0f - dn * dn;
					float yw = (ry == LP_INNER_Y1 - 71 || ry == LP_INNER_Y1 - 70) ? 215.0f : 110.0f;
					int a;
					if (rx < LP_INNER_X0 || rx >= LP_INNER_X1 || fade <= 0.0f)
						continue;
					a = (int)(yw * fade * logo_alpha);
					lp_blend_pixel(&canvas[(ry * LP_CARD_W + rx) * 4], 88, 204, 255, a);
				}
			}
			if (font_semi)
			{
				const char *sub = "O P E N   C O M M U N I T Y   E D I T I O N";
				float sw = lp_measure_text(font_semi, 25.0f, 2.0f, sub);
				lp_draw_text_shadow(canvas, LP_CARD_W, LP_CARD_H, font_semi, 25.0f,
					(float)cx - sw * 0.5f, (float)(LP_INNER_Y1 - 48), 2.0f,
					232, 244, 255, (int)(235.0f * logo_alpha), 165, sub);
			}
		}
		else
		{
			int cx = LP_INNER_X1 - 284;
			int ry;

			if (logo && logo->pixels)
			{
				lp_draw_logo_with_white_glow(canvas, LP_CARD_W, LP_CARD_H,
					logo, LP_INNER_X1 - 278, LP_INNER_Y0 + 122, 430, 150, logo_alpha);
			}
			else
			{
				const stbtt_fontinfo *font_disp = lp_fonts.has_display ? &lp_fonts.display : font_bold;
				struct lp_rgba_image spv3_wordmark;

				if (lp_build_chrome_wordmark(font_disp, "SPV3", 136, 178, 255, &spv3_wordmark))
				{
					lp_draw_logo_with_white_glow(canvas, LP_CARD_W, LP_CARD_H,
						&spv3_wordmark, cx, LP_INNER_Y0 + 128, 460, 148, logo_alpha);
					free(spv3_wordmark.pixels);
				}
				else if (font_bold)
				{
					float tw = lp_measure_text(font_bold, 88.0f, 3.6f, "SPV3");
					lp_draw_text_shadow(canvas, LP_CARD_W, LP_CARD_H, font_bold, 88.0f,
						(float)cx - tw * 0.5f, (float)(LP_INNER_Y0 + 92), 3.6f,
						230, 240, 255, (int)(240.0f * logo_alpha), 190, "SPV3");
				}
			}
			for (ry = LP_INNER_Y1 - 72; ry <= LP_INNER_Y1 - 69; ry++)
			{
				int rx;
				if (ry < LP_INNER_Y0 || ry >= LP_INNER_Y1)
					continue;
				for (rx = cx - 220; rx <= cx + 220; rx++)
				{
					float dn = (float)(rx > cx ? rx - cx : cx - rx) / 220.0f;
					float fade = 1.0f - dn * dn;
					float yw = (ry == LP_INNER_Y1 - 71 || ry == LP_INNER_Y1 - 70) ? 215.0f : 110.0f;
					int a;
					if (rx < LP_INNER_X0 || rx >= LP_INNER_X1 || fade <= 0.0f)
						continue;
					a = (int)(yw * fade * logo_alpha);
					lp_blend_pixel(&canvas[(ry * LP_CARD_W + rx) * 4], 88, 204, 255, a);
				}
			}
			if (font_semi)
			{
				const char *sub = "C O - O P   &   F I R E F I G H T";
				float sw = lp_measure_text(font_semi, 23.0f, 1.8f, sub);
				lp_draw_text_shadow(canvas, LP_CARD_W, LP_CARD_H, font_semi, 23.0f,
					(float)cx - sw * 0.5f, (float)(LP_INNER_Y1 - 48), 1.8f,
					220, 234, 255, (int)(235.0f * logo_alpha), 165, sub);
			}
		}
	}

	/* Top-left title header, tagline, and [NOT INSTALLED] badge */
	if (font_bold && font_semi)
	{
		const char *hdr = installed ?
			(card == LP_CARD_XBOX ? "ORIGINAL XBOX" :
			(card == LP_CARD_OPENCE ? "CONTENT EVOLVED" : "HALO SPV3")) :
			"SETUP / IMPORT";
		const char *tag = card == LP_CARD_XBOX ?
			"Original 2001 Campaign  |  Classic Xbox Menus" :
			(card == LP_CARD_OPENCE ? "Campaign  |  Multiplayer  |  Custom Edition & MCC" :
				"Singleplayer Version 3  |  Co-op & Firefight");
		lp_draw_text_shadow(canvas, LP_CARD_W, LP_CARD_H, font_bold, 35.0f,
			(float)(LP_INNER_X0 + 36), (float)(LP_INNER_Y0 + 28), 1.4f,
			255, 255, 255, installed ? (focused ? 255 : 230) : (focused ? 250 : 210),
			180, hdr);
		if (installed)
		{
			lp_draw_text_shadow(canvas, LP_CARD_W, LP_CARD_H, font_semi, 27.0f,
				(float)(LP_INNER_X0 + 36), (float)(LP_INNER_Y0 + 72), 0.4f,
				212, 236, 252, focused ? 245 : 205, 160, tag);
		}
		else
		{
			const char *ni = "[NOT INSTALLED]";
			const char *hint = "Click to import or extract game files";
			float nw = lp_measure_text(font_bold, 50.0f, 1.6f, ni);
			float hw = lp_measure_text(font_semi, 27.0f, 0.4f, hint);
			lp_fill_round_rect(canvas, LP_CARD_W, LP_CARD_H,
				LP_INNER_X0 + 68, LP_INNER_Y0 + 108, LP_INNER_X0 + 680, LP_INNER_Y0 + 236, 18,
				48, 8, 14, 218, 230, 56, 66, focused ? 250 : 215, 4);
			lp_draw_text_shadow(canvas, LP_CARD_W, LP_CARD_H, font_bold, 50.0f,
				(float)(LP_INNER_X0 + 374) - nw * 0.5f, (float)(LP_INNER_Y0 + 124), 1.6f,
				255, 76, 84, 255, 180, ni);
			lp_draw_text_shadow(canvas, LP_CARD_W, LP_CARD_H, font_semi, 27.0f,
				(float)(LP_INNER_X0 + 374) - hw * 0.5f, (float)(LP_INNER_Y0 + 186), 0.4f,
				248, 226, 228, 240, 140, hint);
		}
	}

	/* Card border & focus chevrons */
	{
		int bthick = focused ? 6 : 4;
		int br = installed ? (card == LP_CARD_XBOX ? (focused ? 120 : 54) : (focused ? 120 : 62)) :
			(focused ? 255 : 185);
		int bgc = installed ? (card == LP_CARD_XBOX ? (focused ? 235 : 148) : (focused ? 218 : 114)) :
			(focused ? 84 : 46);
		int bb = installed ? (card == LP_CARD_XBOX ? (focused ? 148 : 82) : (focused ? 255 : 162)) :
			(focused ? 92 : 56);
		int i;
		for (i = 0; i < bthick; i++)
		{
			int x0 = LP_INNER_X0 + i, y0 = LP_INNER_Y0 + i;
			int x1 = LP_INNER_X1 - 1 - i, y1 = LP_INNER_Y1 - 1 - i;
			for (x = x0; x <= x1; x++)
			{
				lp_blend_pixel(&canvas[(y0 * LP_CARD_W + x) * 4], br, bgc, bb, 255);
				lp_blend_pixel(&canvas[(y1 * LP_CARD_W + x) * 4], br, bgc, bb, 255);
			}
			for (y = y0; y <= y1; y++)
			{
				lp_blend_pixel(&canvas[(y * LP_CARD_W + x0) * 4], br, bgc, bb, 255);
				lp_blend_pixel(&canvas[(y * LP_CARD_W + x1) * 4], br, bgc, bb, 255);
			}
		}
		if (focused)
		{
			int cr = installed ? (card == LP_CARD_XBOX ? 132 : 132) : 255;
			int cg = installed ? (card == LP_CARD_XBOX ? 245 : 224) : 96;
			int cb = installed ? (card == LP_CARD_XBOX ? 160 : 255) : 104;
			lp_draw_chevron_trio(canvas, LP_CARD_W, LP_CARD_H, 36, LP_CARD_H / 2, 1, cr, cg, cb);
			lp_draw_chevron_trio(canvas, LP_CARD_W, LP_CARD_H, LP_CARD_W - 38, LP_CARD_H / 2, 0, cr, cg, cb);
		}
	}

	*out_w = LP_CARD_W;
	*out_h = LP_CARD_H;
	return canvas;
}

static unsigned char *lp_render_header_rgba(unsigned long *out_w, unsigned long *out_h)
{
	unsigned char *canvas = calloc((size_t)(LP_HDR_W * LP_HDR_H * 4), 1);
	const char *title = "CONTENT EVOLVED";
	const char *sub = "S E L E C T   A   T I T L E   T O   L A U N C H";
	int x, y;

	if (!canvas)
		return NULL;
	lp_ensure_fonts();
	if (lp_fonts.has_bold)
	{
		float tw = lp_measure_text(&lp_fonts.bold, 84.0f, 3.0f, title);
		lp_draw_text_shadow(canvas, LP_HDR_W, LP_HDR_H, &lp_fonts.bold, 84.0f,
			(float)LP_HDR_W * 0.5f - tw * 0.5f, 20.0f, 3.0f, 255, 255, 255, 255, 200, title);
	}
	if (lp_fonts.has_semi)
	{
		float sw = lp_measure_text(&lp_fonts.semi, 34.0f, 1.6f, sub);
		lp_draw_text_shadow(canvas, LP_HDR_W, LP_HDR_H, &lp_fonts.semi, 34.0f,
			(float)LP_HDR_W * 0.5f - sw * 0.5f, 120.0f, 1.6f, 152, 206, 240, 240, 170, sub);
	}
	for (y = 178; y <= 182; y++)
	{
		for (x = 180; x < LP_HDR_W - 180; x++)
		{
			float edge = (float)(x - 180) / 160.0f;
			float redge = (float)(LP_HDR_W - 180 - x) / 160.0f;
			float fade = edge < redge ? edge : redge;
			float yw = (y == 180) ? 225.0f : ((y == 179 || y == 181) ? 140.0f : 65.0f);
			int a;
			if (fade > 1.0f) fade = 1.0f;
			a = (int)(yw * fade);
			lp_blend_pixel(&canvas[(y * LP_HDR_W + x) * 4], 76, 186, 245, a);
		}
	}
	*out_w = LP_HDR_W;
	*out_h = LP_HDR_H;
	return canvas;
}

static unsigned char *lp_render_button_rgba(const char *label, int focused,
	unsigned long *out_w, unsigned long *out_h)
{
	unsigned char *canvas = calloc((size_t)(LP_BTN_W * LP_BTN_H * 4), 1);

	if (!canvas)
		return NULL;
	lp_ensure_fonts();
	lp_fill_round_rect(canvas, LP_BTN_W, LP_BTN_H,
		8, 8, LP_BTN_W - 8, LP_BTN_H - 8, 42,
		focused ? 16 : 8, focused ? 40 : 20, focused ? 74 : 42, focused ? 230 : 205,
		focused ? 120 : 62, focused ? 218 : 120, focused ? 255 : 172, focused ? 255 : 225,
		focused ? 6 : 4);
	if (lp_fonts.has_bold)
	{
		float tw = lp_measure_text(&lp_fonts.bold, 38.0f, 1.6f, label);
		lp_draw_text_shadow(canvas, LP_BTN_W, LP_BTN_H, &lp_fonts.bold, 38.0f,
			(float)LP_BTN_W * 0.5f - tw * 0.5f, 32.0f, 1.6f,
			focused ? 255 : 225, focused ? 255 : 238, 255, 255, 170, label);
	}
	*out_w = LP_BTN_W;
	*out_h = LP_BTN_H;
	return canvas;
}

static unsigned char *lp_render_footer_rgba(unsigned long *out_w, unsigned long *out_h)
{
	unsigned char *canvas = calloc((size_t)(LP_FTR_W * LP_FTR_H * 4), 1);
	const char *hint = "ENTER / A  Launch     |     ESC / B  Quit     |     F9  Return Here Anytime";

	if (!canvas)
		return NULL;
	lp_ensure_fonts();
	if (lp_fonts.has_semi)
	{
		float tw = lp_measure_text(&lp_fonts.semi, 34.0f, 1.0f, hint);
		lp_draw_text_shadow(canvas, LP_FTR_W, LP_FTR_H, &lp_fonts.semi, 34.0f,
			(float)LP_FTR_W * 0.5f - tw * 0.5f, 19.0f, 1.0f, 224, 240, 252, 235, 190, hint);
	}
	*out_w = LP_FTR_W;
	*out_h = LP_FTR_H;
	return canvas;
}

static unsigned char *lp_render_spv3_mp_header_rgba(unsigned long *out_w, unsigned long *out_h)
{
	const int w = 1210, h = 118;
	unsigned char *canvas = calloc((size_t)(w * h * 4), 1);
	const char *text = "SPV3 CO-OP & FIREFIGHT";
	int x, y;

	if (!canvas)
		return NULL;
	lp_ensure_fonts();
	if (lp_fonts.has_bold)
	{
		float fsz = 72.0f;
		int pass;

		for (pass = 0; pass < 2; pass++)
		{
			lp_draw_text_shadow(canvas, w, h, &lp_fonts.bold, fsz,
				pass == 0 ? 74.0f : 72.0f, pass == 0 ? 28.0f : 26.0f, 2.2f,
				pass == 0 ? 130 : 236, pass == 0 ? 210 : 248, pass == 0 ? 245 : 255,
				pass == 0 ? 150 : 255, pass == 0 ? 210 : 175, text);
		}
	}
	for (y = 104; y <= 107; y++)
	{
		for (x = 72; x < w - 120; x++)
		{
			float fade = (float)(w - 120 - x) / 260.0f;
			int a;
			if (fade > 1.0f) fade = 1.0f;
			a = (int)((y == 105 || y == 106 ? 190.0f : 90.0f) * fade);
			lp_blend_pixel(&canvas[(y * w + x) * 4], 130, 210, 245, a);
		}
	}
	*out_w = (unsigned long)w;
	*out_h = (unsigned long)h;
	return canvas;
}

static void lp_sample_bilinear(const unsigned char *img, unsigned long iw, unsigned long ih,
	float u, float v, int out[4])
{
	float fx = u * (float)iw - 0.5f;
	float fy = v * (float)ih - 0.5f;
	int x0 = (int)floorf(fx);
	int y0 = (int)floorf(fy);
	float wx = fx - (float)x0;
	float wy = fy - (float)y0;
	int x1 = x0 + 1;
	int y1 = y0 + 1;
	int c;

	if (x0 < 0) x0 = 0; if (x0 >= (int)iw) x0 = (int)iw - 1;
	if (x1 < 0) x1 = 0; if (x1 >= (int)iw) x1 = (int)iw - 1;
	if (y0 < 0) y0 = 0; if (y0 >= (int)ih) y0 = (int)ih - 1;
	if (y1 < 0) y1 = 0; if (y1 >= (int)ih) y1 = (int)ih - 1;

	for (c = 0; c < 4; c++)
	{
		float p00 = (float)img[(y0 * (int)iw + x0) * 4 + c];
		float p10 = (float)img[(y0 * (int)iw + x1) * 4 + c];
		float p01 = (float)img[(y1 * (int)iw + x0) * 4 + c];
		float p11 = (float)img[(y1 * (int)iw + x1) * 4 + c];
		float top = p00 + (p10 - p00) * wx;
		float bot = p01 + (p11 - p01) * wx;
		out[c] = (int)(top + (bot - top) * wy + 0.5f);
	}
}

static unsigned char *lp_render_spv3_preview_card_rgba(
	int w, int h, int pad, int pad_r, int rad,
	int max_lw, int max_lh, int logo_lift, float font_px, int sub_y,
	const char *sub, const char *data_root,
	unsigned long *out_w, unsigned long *out_h)
{
	unsigned char *canvas = calloc((size_t)(w * h * 4), 1);
	const struct lp_rgba_image *bg;
	const struct lp_rgba_image *logo;
	int ix0 = pad, iy0 = pad, ix1 = w - 1 - pad_r, iy1 = h - 1 - pad;
	int card_w = ix1 - ix0 + 1;
	int x, y;

	if (!canvas)
		return NULL;
	lp_ensure_fonts();
	lp_ensure_title_sources(LP_CARD_SPV3, data_root);
	bg = &lp_bg_cache[LP_CARD_SPV3];
	logo = &lp_logo_cache[LP_CARD_SPV3];

	for (y = 0; y < h; y++)
	{
		float ny = (float)(y - iy0) / (float)h;
		for (x = 0; x < w; x++)
		{
			float nx = card_w > 0 ? (float)(x - ix0) / (float)card_w : (float)x / (float)w;
			int r, g, b;
			float vig;
			int alpha = 255;

			if (x < ix0 || x > ix1 || y < iy0 || y > iy1)
			{
				alpha = 0;
			}
			else
			{
				int dx = 0, dy = 0;
				if (x < ix0 + rad) dx = (ix0 + rad) - x;
				else if (x > ix1 - rad) dx = x - (ix1 - rad);
				if (y < iy0 + rad) dy = (iy0 + rad) - y;
				else if (y > iy1 - rad) dy = y - (iy1 - rad);
				if (dx > 0 && dy > 0)
				{
					float dist = sqrtf((float)(dx * dx + dy * dy));
					if (dist > (float)rad)
						alpha = 0;
					else if (dist > (float)rad - 1.5f)
						alpha = (int)(((float)rad - dist) / 1.5f * 255.0f);
				}
			}
			if (alpha <= 0)
			{
				canvas[(y * w + x) * 4 + 3] = 0;
				continue;
			}
			if (bg && bg->pixels && bg->width > 4 && bg->height > 4)
			{
				int rgba[4];
				float bu = 0.06f + nx * 0.88f;
				float bv = 0.06f + ny * 0.88f;
				lp_sample_bicubic(bg->pixels, bg->width, bg->height, bu, bv, rgba);
				r = rgba[0]; g = rgba[1]; b = rgba[2];
			}
			else
			{
				r = (int)(26.0f + 36.0f * nx);
				g = (int)(40.0f + 46.0f * (1.0f - ny));
				b = (int)(56.0f + 56.0f * nx);
			}
			vig = 0.72f + 0.28f * (1.0f - fabsf(ny - 0.42f) * 1.4f);
			if (ny > 0.65f)
				vig *= 1.0f - (ny - 0.65f) * 1.3f;
			if (vig < 0.30f) vig = 0.30f;
			canvas[(y * w + x) * 4 + 0] = clamp_u8((int)((float)r * vig));
			canvas[(y * w + x) * 4 + 1] = clamp_u8((int)((float)g * vig));
			canvas[(y * w + x) * 4 + 2] = clamp_u8((int)((float)b * vig));
			canvas[(y * w + x) * 4 + 3] = clamp_u8(alpha);
		}
	}

	if (logo && logo->pixels && logo->width > 4 && logo->height > 4)
	{
		int dw = max_lw;
		int dh = (int)((float)dw * (float)logo->height / (float)logo->width);
		int ox, oy;

		if (dh > max_lh)
		{
			dh = max_lh;
			dw = (int)((float)dh * (float)logo->width / (float)logo->height);
		}
		ox = ix0 + (card_w - dw) / 2;
		oy = (h - logo_lift - dh) / 2;
		for (y = 0; y < dh; y++)
		{
			int py = oy + y;
			float v = ((float)y + 0.5f) / (float)dh;
			if (py < 0 || py >= h) continue;
			for (x = 0; x < dw; x++)
			{
				int px = ox + x;
				int rgba[4];
				float u = ((float)x + 0.5f) / (float)dw;
				if (px < 0 || px >= w) continue;
				lp_sample_bicubic(logo->pixels, logo->width, logo->height, u, v, rgba);
				if (rgba[3] > 2)
					lp_blend_pixel(&canvas[(py * w + px) * 4], rgba[0], rgba[1], rgba[2], rgba[3]);
			}
		}
	}

	if (sub && lp_fonts.has_semi)
	{
		float sw = lp_measure_text(&lp_fonts.semi, font_px, 1.0f, sub);

		lp_draw_text_shadow(canvas, w, h, &lp_fonts.semi, font_px,
			(float)ix0 + (float)card_w * 0.5f - sw * 0.5f, (float)sub_y, 1.0f,
			214, 240, 255, 245, 200, sub);
	}
	*out_w = (unsigned long)w;
	*out_h = (unsigned long)h;
	return canvas;
}

static unsigned char *lp_render_spv3_mp_preview_rgba(int variant, const char *data_root,
	unsigned long *out_w, unsigned long *out_h)
{
	const char *sub = variant == 1 ? "LOCAL NETWORK  |  2-128 PLAYERS" :
		(variant == 2 ? "FIREFIGHT SURVIVAL  |  SHARED LIVES" : "CAMPAIGN CO-OP  |  FIREFIGHT CO-OP");
	return lp_render_spv3_preview_card_rgba(614, 488, 6, 28, 14, 440, 224, 70, 23.0f, 488 - 54, sub, data_root, out_w, out_h);
}

static unsigned char *lp_render_spv3_map_preview_rgba(int variant, const char *data_root,
	unsigned long *out_w, unsigned long *out_h)
{
	const char *sub = variant == 1 ? "FIREFIGHT CO-OP" : "CAMPAIGN CO-OP";
	return lp_render_spv3_preview_card_rgba(280, 228, 3, 3, 10, 220, 116, 44, 18.0f, 228 - 28, sub, data_root, out_w, out_h);
}

static unsigned char *lp_render_spv3_mission_preview_rgba(int slot, const char *data_root,
	unsigned long *out_w, unsigned long *out_h)
{
	const int w = 280, h = 228;
	const int pad = 3, rad = 10;
	int ix0 = pad, iy0 = pad, ix1 = w - 1 - pad, iy1 = h - 1 - pad;
	int card_w = ix1 - ix0 + 1, card_h = iy1 - iy0 + 1;
	char map_path[512];
	const char *tag_name = NULL;
	long tag_frame = 0;
	unsigned char *src = NULL;
	unsigned long sw = 0, sh = 0;
	unsigned char *canvas;
	float u0, u1, v0, v1, card_aspect, src_aspect;
	float crop_u0, crop_u1, crop_v0, crop_v1, sub_w, sub_h;
	int x, y;

	if (slot >= 0 && slot <= 6)
	{
		tag_name = "ui\\shell\\spv3_ui\\missions";
		tag_frame = slot;
	}
	else if (slot >= 7 && slot <= 14)
	{
		tag_name = "ui\\shell\\spv3_ui\\missions2";
		tag_frame = slot - 7;
	}
	else if (slot >= 15 && slot <= 17)
	{
		tag_name = "ui\\shell\\spv3_ui\\missions_lum";
		tag_frame = slot - 15;
	}
	else if (slot == 18 || slot == 19)
	{
		tag_name = "ui\\shell\\spv3_ui\\campaign\\location_desc_image2";
		tag_frame = slot - 18;
	}
	if (tag_name && lp_resolve_spv3_ui_path(data_root, map_path, sizeof(map_path)))
		src = lp_extract_cache_bitmap(map_path, tag_name, tag_frame, &sw, &sh);
	if (!src || sw <= 4 || sh <= 4)
	{
		free(src);
		return lp_render_spv3_map_preview_rgba(slot >= 18 ? 1 : 0, data_root, out_w, out_h);
	}
	canvas = calloc((size_t)(w * h * 4), 1);
	if (!canvas)
	{
		free(src);
		return lp_render_spv3_map_preview_rgba(slot >= 18 ? 1 : 0, data_root, out_w, out_h);
	}
	crop_u0 = 0.123f;
	crop_u1 = 0.878f;
	crop_v0 = slot >= 18 ? 0.215f : 0.165f;
	crop_v1 = slot >= 18 ? 0.625f : 0.520f;
	sub_w = (crop_u1 - crop_u0) * (float)sw;
	sub_h = (crop_v1 - crop_v0) * (float)sh;
	card_aspect = (float)card_w / (float)card_h;
	src_aspect = sub_h > 0.0f ? sub_w / sub_h : 1.0f;
	u0 = crop_u0; u1 = crop_u1; v0 = crop_v0; v1 = crop_v1;
	if (src_aspect > card_aspect)
	{
		float keep = (crop_u1 - crop_u0) * (card_aspect / src_aspect);
		float mid = (crop_u0 + crop_u1) * 0.5f;
		u0 = mid - keep * 0.5f;
		u1 = mid + keep * 0.5f;
	}
	else if (src_aspect < card_aspect)
	{
		float keep = (crop_v1 - crop_v0) * (src_aspect / card_aspect);
		float mid = (crop_v0 + crop_v1) * 0.5f;
		v0 = mid - keep * 0.5f;
		v1 = mid + keep * 0.5f;
	}
	for (y = 0; y < h; y++)
	{
		float ny = card_h > 0 ? (float)(y - iy0) / (float)card_h : 0.0f;
		float bv = v0 + ny * (v1 - v0);
		for (x = 0; x < w; x++)
		{
			float nx = card_w > 0 ? (float)(x - ix0) / (float)card_w : 0.0f;
			float bu = u0 + nx * (u1 - u0);
			int alpha = 255;
			int rgba[4];
			float vig;

			if (x < ix0 || x > ix1 || y < iy0 || y > iy1)
			{
				alpha = 0;
			}
			else
			{
				int dx = 0, dy = 0;
				if (x < ix0 + rad) dx = (ix0 + rad) - x;
				else if (x > ix1 - rad) dx = x - (ix1 - rad);
				if (y < iy0 + rad) dy = (iy0 + rad) - y;
				else if (y > iy1 - rad) dy = y - (iy1 - rad);
				if (dx > 0 && dy > 0)
				{
					float dist = sqrtf((float)(dx * dx + dy * dy));
					if (dist > (float)rad) alpha = 0;
					else if (dist > (float)rad - 1.5f)
						alpha = (int)(((float)rad - dist) / 1.5f * 255.0f);
				}
			}
			if (alpha <= 0)
			{
				canvas[(y * w + x) * 4 + 3] = 0;
				continue;
			}
			lp_sample_bicubic(src, sw, sh, bu, bv, rgba);
			vig = 1.0f - 0.18f * (fabsf(nx - 0.5f) + fabsf(ny - 0.5f));
			if (vig < 0.72f) vig = 0.72f;
			canvas[(y * w + x) * 4 + 0] = clamp_u8((int)((float)rgba[0] * vig));
			canvas[(y * w + x) * 4 + 1] = clamp_u8((int)((float)rgba[1] * vig));
			canvas[(y * w + x) * 4 + 2] = clamp_u8((int)((float)rgba[2] * vig));
			canvas[(y * w + x) * 4 + 3] = clamp_u8(alpha);
		}
	}
	free(src);
	*out_w = (unsigned long)w;
	*out_h = (unsigned long)h;
	return canvas;
}

static unsigned char *lp_render_spv3_difficulty_preview_rgba(int diff_row, const char *data_root,
	unsigned long *out_w, unsigned long *out_h)
{
	static const char * const diff_tags[4] = {
		"ui\\shell\\spv3_ui\\diff\\normal",
		"ui\\shell\\spv3_ui\\diff\\heroic",
		"ui\\shell\\spv3_ui\\diff\\legendary",
		"ui\\shell\\spv3_ui\\diff\\noble"
	};
	static const char * const diff_labels[4] = { "NORMAL", "HEROIC", "LEGENDARY", "NOBLE" };
	const int w = 280, h = 228;
	const int pad = 3, rad = 10;
	int ix0 = pad, iy0 = pad, ix1 = w - 1 - pad, iy1 = h - 1 - pad;
	int card_w = ix1 - ix0 + 1, card_h = iy1 - iy0 + 1;
	char map_path[512];
	unsigned char *src = NULL;
	unsigned long sw = 0, sh = 0;
	unsigned char *canvas;
	float u0, u1, v0, v1, crop_w, crop_h, card_aspect, src_aspect;
	int x, y;

	if (diff_row < 0 || diff_row > 3)
		diff_row = 0;
	if (lp_resolve_spv3_ui_path(data_root, map_path, sizeof(map_path)))
		src = lp_extract_cache_bitmap(map_path, diff_tags[diff_row], 1, &sw, &sh);
	if (!src || sw <= 64 || sh <= 300)
	{
		free(src);
		canvas = calloc((size_t)(w * h * 4), 1);
		if (!canvas)
			return NULL;
		for (y = iy0; y <= iy1; y++)
		{
			for (x = ix0; x <= ix1; x++)
			{
				unsigned char *p = &canvas[(y * w + x) * 4];
				p[0] = 24; p[1] = 32; p[2] = 42; p[3] = 255;
			}
		}
		lp_ensure_fonts();
		if (lp_fonts.has_semi)
		{
			float tw = lp_measure_text(&lp_fonts.semi, 26.0f, 1.0f, diff_labels[diff_row]);
			lp_draw_text_shadow(canvas, w, h, &lp_fonts.semi, 26.0f,
				(float)w * 0.5f - tw * 0.5f, (float)h * 0.5f - 13.0f, 1.0f,
				220, 238, 252, 255, 180, diff_labels[diff_row]);
		}
		*out_w = (unsigned long)w;
		*out_h = (unsigned long)h;
		return canvas;
	}
	canvas = calloc((size_t)(w * h * 4), 1);
	if (!canvas)
	{
		free(src);
		return NULL;
	}
	u0 = 26.0f / (float)sw;
	u1 = (float)(sw - 26) / (float)sw;
	v0 = 26.0f / (float)sh;
	v1 = 296.0f / (float)sh;
	crop_w = (u1 - u0) * (float)sw;
	crop_h = (v1 - v0) * (float)sh;
	card_aspect = (float)card_w / (float)card_h;
	src_aspect = crop_h > 0.0f ? crop_w / crop_h : card_aspect;
	if (src_aspect > card_aspect)
	{
		float keep = (u1 - u0) * (card_aspect / src_aspect);
		float mid = (u0 + u1) * 0.5f;
		u0 = mid - keep * 0.5f;
		u1 = mid + keep * 0.5f;
	}
	else if (src_aspect < card_aspect)
	{
		float keep = (v1 - v0) * (src_aspect / card_aspect);
		float mid = (v0 + v1) * 0.5f;
		v0 = mid - keep * 0.5f;
		v1 = mid + keep * 0.5f;
	}
	for (y = 0; y < h; y++)
	{
		float ny = card_h > 0 ? (float)(y - iy0) / (float)card_h : 0.0f;
		float bv = v0 + ny * (v1 - v0);
		for (x = 0; x < w; x++)
		{
			float nx = card_w > 0 ? (float)(x - ix0) / (float)card_w : 0.0f;
			float bu = u0 + nx * (u1 - u0);
			int alpha = 255;
			int rgba[4];
			int dr, dg, db;
			int border;

			if (x < ix0 || x > ix1 || y < iy0 || y > iy1)
			{
				alpha = 0;
			}
			else
			{
				int dx = 0, dy = 0;
				if (x < ix0 + rad) dx = (ix0 + rad) - x;
				else if (x > ix1 - rad) dx = x - (ix1 - rad);
				if (y < iy0 + rad) dy = (iy0 + rad) - y;
				else if (y > iy1 - rad) dy = y - (iy1 - rad);
				if (dx > 0 && dy > 0)
				{
					float dist = sqrtf((float)(dx * dx + dy * dy));
					if (dist > (float)rad) alpha = 0;
					else if (dist > (float)rad - 1.5f)
						alpha = (int)(((float)rad - dist) / 1.5f * 255.0f);
				}
			}
			if (alpha <= 0)
			{
				canvas[(y * w + x) * 4 + 3] = 0;
				continue;
			}
			lp_sample_bilinear(src, sw, sh, bu, bv, rgba);
			dr = 18; dg = 24; db = 32;
			if (rgba[3] > 0)
			{
				int sa = rgba[3];
				int inv = 255 - sa;
				dr = (rgba[0] * sa + dr * inv) / 255;
				dg = (rgba[1] * sa + dg * inv) / 255;
				db = (rgba[2] * sa + db * inv) / 255;
			}
			border = (x <= ix0 + 1 || x >= ix1 - 1 || y <= iy0 + 1 || y >= iy1 - 1);
			if (border)
			{
				dr = (dr * 180 + 170 * 75) / 255;
				dg = (dg * 180 + 200 * 75) / 255;
				db = (db * 180 + 220 * 75) / 255;
			}
			canvas[(y * w + x) * 4 + 0] = clamp_u8(dr);
			canvas[(y * w + x) * 4 + 1] = clamp_u8(dg);
			canvas[(y * w + x) * 4 + 2] = clamp_u8(db);
			canvas[(y * w + x) * 4 + 3] = clamp_u8(alpha);
		}
	}
	free(src);
	*out_w = (unsigned long)w;
	*out_h = (unsigned long)h;
	return canvas;
}

static unsigned char *lp_render_spv3_menu_button_rgba(int focused,
	unsigned long *out_w, unsigned long *out_h)
{
	const int w = 482, h = 68;
	unsigned char *canvas = calloc((size_t)(w * h * 4), 1);
	unsigned char *mask = calloc((size_t)(w * h * 4), 1);
	unsigned char *tmp = calloc((size_t)(w * h), 1);
	unsigned char *blur = calloc((size_t)(w * h), 1);
	const char *label = "CO-OP / MULTIPLAYER";
	const stbtt_fontinfo *font;
	float px_h = 30.8f;
	float x_ratio = 0.94f;
	float track = 1.2f;
	int radius = focused ? 2 : 1;
	int x, y;

	if (!canvas || !mask || !tmp || !blur)
	{
		free(canvas);
		free(mask);
		free(tmp);
		free(blur);
		return NULL;
	}
	lp_ensure_fonts();
	font = lp_fonts.has_spv3_light ? &lp_fonts.spv3_light :
		(lp_fonts.has_semi ? &lp_fonts.semi : (lp_fonts.has_bold ? &lp_fonts.bold : NULL));
	if (font)
	{
		float tw = lp_measure_text_xy(font, px_h, x_ratio, track, label);
		float tx = (float)w * 0.5f - tw * 0.5f;
		float ty = 15.2f;

		lp_draw_text_condensed(mask, w, h, font, px_h, x_ratio, tx, ty, track,
			255, 255, 255, 255, 0, 0, 0, 0, 0, 0, label);
		for (y = 0; y < h; y++)
		{
			for (x = 0; x < w; x++)
			{
				int dx, sum = 0, cnt = 0;
				for (dx = -radius; dx <= radius; dx++)
				{
					int sx = x + dx;
					if (sx >= 0 && sx < w)
					{
						sum += (int)mask[(y * w + sx) * 4 + 3];
						cnt++;
					}
				}
				tmp[y * w + x] = (unsigned char)(cnt > 0 ? sum / cnt : 0);
			}
		}
		for (y = 0; y < h; y++)
		{
			for (x = 0; x < w; x++)
			{
				int dy, sum = 0, cnt = 0;
				for (dy = -radius; dy <= radius; dy++)
				{
					int sy = y + dy;
					if (sy >= 0 && sy < h)
					{
						sum += (int)tmp[sy * w + x];
						cnt++;
					}
				}
				blur[y * w + x] = (unsigned char)(cnt > 0 ? sum / cnt : 0);
			}
		}
		for (y = 0; y < h; y++)
		{
			for (x = 0; x < w; x++)
			{
				int ba = (int)blur[y * w + x];
				if (ba > 0)
				{
					int ga = focused ? (ba * 140) / 255 : (ba * 36) / 255;
					if (focused)
						lp_blend_pixel(&canvas[(y * w + x) * 4], 195, 232, 245, ga);
					else
						lp_blend_pixel(&canvas[(y * w + x) * 4], 220, 235, 245, ga);
				}
			}
		}
		lp_draw_text_condensed(canvas, w, h, font, px_h, x_ratio, tx, ty, track,
			focused ? 255 : 225, focused ? 255 : 232, focused ? 255 : 240,
			focused ? 255 : 210, 0, 0, 0, 0, 0, 0, label);
	}
	free(mask);
	free(tmp);
	free(blur);
	*out_w = (unsigned long)w;
	*out_h = (unsigned long)h;
	return canvas;
}

static unsigned char *lp_render_spv3_mm_bar_rgba(int row_idx,
	unsigned long *out_w, unsigned long *out_h)
{
	const int w = 960, h = 560;
	unsigned char *canvas = calloc((size_t)(w * h * 4), 1);
	int cy = 40 + row_idx * 80;
	int half_h = 36;
	int y0 = cy - half_h;
	int y1 = cy + half_h;
	int x, y;

	if (!canvas)
		return NULL;
	if (y0 < 0) y0 = 0;
	if (y1 >= h) y1 = h - 1;
	for (y = y0; y <= y1; y++)
	{
		float dy = fabsf((float)(y - cy)) / (float)half_h;
		float vfade = 1.0f - dy * dy * 0.28f;
		int border = (y <= y0 + 2 || y >= y1 - 2) ? 1 : 0;

		for (x = 0; x < w; x++)
		{
			float hfade = 1.0f;
			int edge = 200;
			int alpha;

			if (x < edge)
			{
				float t = (float)x / (float)edge;
				hfade = t * t * (3.0f - 2.0f * t);
			}
			else if (x >= w - edge)
			{
				float t = (float)(w - 1 - x) / (float)edge;
				hfade = t * t * (3.0f - 2.0f * t);
			}
			alpha = (int)((border ? 34.0f : 52.0f) * vfade * hfade);
			if (alpha > 0)
				lp_blend_pixel(&canvas[(y * w + x) * 4], 228, 238, 248, clamp_u8(alpha));
		}
	}
	*out_w = (unsigned long)w;
	*out_h = (unsigned long)h;
	return canvas;
}

static int lp_load_spv3_qtype_font(const char *data_root)
{
	char map_path[512];
	FILE *f;
	unsigned char hdr[0x800];
	unsigned long tag_off, meta_sz, first_va, cnt, delta, i;
	unsigned char *meta;

	if (lp_qtype.attempted)
		return lp_qtype.loaded;
	lp_qtype.attempted = 1;
	if (!lp_resolve_spv3_ui_path(data_root, map_path, sizeof(map_path)))
		return 0;
	f = fopen(map_path, "rb");
	if (!f)
		return 0;
	if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
		(memcmp(hdr, "daeh", 4) != 0 && memcmp(hdr, "head", 4) != 0))
	{
		fclose(f);
		return 0;
	}
	tag_off = rd_u32(hdr + 0x10);
	meta_sz = rd_u32(hdr + 0x14);
	if (meta_sz < 0x30 || meta_sz > 32UL * 1024UL * 1024UL)
	{
		fclose(f);
		return 0;
	}
	meta = malloc(meta_sz);
	if (!meta)
	{
		fclose(f);
		return 0;
	}
	if (fseek(f, (long)tag_off, SEEK_SET) != 0 || fread(meta, 1, meta_sz, f) != meta_sz)
	{
		free(meta);
		fclose(f);
		return 0;
	}
	fclose(f);
	first_va = rd_u32(meta + 0);
	cnt = rd_u32(meta + 12);
	if (cnt > 16384 || first_va < 0x28)
	{
		free(meta);
		return 0;
	}
	delta = first_va - 0x28;
	for (i = 0; i < cnt; i++)
	{
		unsigned long eo = 0x28 + i * 32;
		const char *name;
		unsigned long no, doff, ccnt, caddr, psz, paddr, k;

		if (eo + 32 > meta_sz)
			break;
		if (memcmp(meta + eo, "tnof", 4) != 0)
			continue;
		no = rd_u32(meta + eo + 16);
		doff = rd_u32(meta + eo + 20);
		if (no < delta || doff < delta)
			continue;
		no -= delta;
		doff -= delta;
		if (no >= meta_sz || doff + 0x9C > meta_sz)
			continue;
		name = (const char *)(meta + no);
		if (lp_stricmp(name, "ui\\qtype1") != 0)
			continue;
		ccnt = rd_u32(meta + doff + 0x7C);
		caddr = rd_u32(meta + doff + 0x80);
		psz = rd_u32(meta + doff + 0x88);
		paddr = rd_u32(meta + doff + 0x94);
		if (caddr < delta || paddr < delta || ccnt == 0 || ccnt > 4096 || psz == 0 || psz > 4UL * 1024UL * 1024UL)
			break;
		caddr -= delta;
		paddr -= delta;
		if (caddr + ccnt * 20 > meta_sz || paddr + psz > meta_sz)
			break;
		lp_qtype.pixels = malloc(psz);
		if (!lp_qtype.pixels)
			break;
		memcpy(lp_qtype.pixels, meta + paddr, psz);
		lp_qtype.pixels_size = psz;
		for (k = 0; k < ccnt; k++)
		{
			const unsigned char *ce = meta + caddr + k * 20;
			unsigned short ch = rd_u16(ce + 0);
			if (ch < 128)
			{
				lp_qtype.glyphs[ch].advance = rd_s16(ce + 2);
				lp_qtype.glyphs[ch].bm_w = rd_s16(ce + 4);
				lp_qtype.glyphs[ch].bm_h = rd_s16(ce + 6);
				lp_qtype.glyphs[ch].ox = rd_s16(ce + 8);
				lp_qtype.glyphs[ch].oy = rd_s16(ce + 10);
				lp_qtype.glyphs[ch].px_off = rd_u32(ce + 16);
			}
		}
		lp_qtype.loaded = 1;
		break;
	}
	free(meta);
	return lp_qtype.loaded;
}

static void lp_draw_spv3_qtype_mask(unsigned char *mask, int w, int h, float tx, float baseline_y,
	float scale_x, float scale_y, float track, float space_adv, const char *text)
{
	float pen_x = tx;
	const char *p;

	for (p = text; *p; p++)
	{
		unsigned char c = (unsigned char)*p;
		const struct lp_qtype_glyph *g;

		if (c >= 128)
			continue;
		g = &lp_qtype.glyphs[c];
		if (c == ' ')
		{
			pen_x += space_adv;
			continue;
		}
		if (g->bm_w > 0 && g->bm_h > 0 &&
			g->px_off + (unsigned long)g->bm_w * (unsigned long)g->bm_h <= lp_qtype.pixels_size)
		{
			float gx0 = pen_x + (float)g->ox * scale_x;
			float gy0 = baseline_y - (float)g->oy * scale_y;
			float gw = (float)g->bm_w * scale_x;
			float gh = (float)g->bm_h * scale_y;
			int y_start = (int)floorf(gy0) - 1;
			int y_end = (int)ceilf(gy0 + gh) + 1;
			int x_start = (int)floorf(gx0) - 1;
			int x_end = (int)ceilf(gx0 + gw) + 1;
			int py, px;

			if (y_start < 0) y_start = 0;
			if (y_end >= h) y_end = h - 1;
			if (x_start < 0) x_start = 0;
			if (x_end >= w) x_end = w - 1;

			for (py = y_start; py <= y_end; py++)
			{
				float sy = ((float)py + 0.5f - gy0) / scale_y - 0.5f;
				int iy = (int)floorf(sy);
				float fy = sy - (float)iy;

				if (sy < -0.5f || sy > (float)g->bm_h - 0.5f)
					continue;
				for (px = x_start; px <= x_end; px++)
				{
					float sx = ((float)px + 0.5f - gx0) / scale_x - 0.5f;
					int ix = (int)floorf(sx);
					float fx = sx - (float)ix;
					float v00, v10, v01, v11, val;
					int iv;

					if (sx < -0.5f || sx > (float)g->bm_w - 0.5f)
						continue;
					v00 = (ix >= 0 && ix < g->bm_w && iy >= 0 && iy < g->bm_h) ?
						(float)lp_qtype.pixels[g->px_off + (unsigned long)(iy * g->bm_w + ix)] : 0.0f;
					v10 = (ix + 1 >= 0 && ix + 1 < g->bm_w && iy >= 0 && iy < g->bm_h) ?
						(float)lp_qtype.pixels[g->px_off + (unsigned long)(iy * g->bm_w + ix + 1)] : 0.0f;
					v01 = (ix >= 0 && ix < g->bm_w && iy + 1 >= 0 && iy + 1 < g->bm_h) ?
						(float)lp_qtype.pixels[g->px_off + (unsigned long)((iy + 1) * g->bm_w + ix)] : 0.0f;
					v11 = (ix + 1 >= 0 && ix + 1 < g->bm_w && iy + 1 >= 0 && iy + 1 < g->bm_h) ?
						(float)lp_qtype.pixels[g->px_off + (unsigned long)((iy + 1) * g->bm_w + ix + 1)] : 0.0f;
					val = v00 * (1.0f - fx) * (1.0f - fy) + v10 * fx * (1.0f - fy) +
						v01 * (1.0f - fx) * fy + v11 * fx * fy;
					val *= (g->bm_w == 1 ? 1.45f : 1.18f);
					iv = (int)(val + 0.5f);
					if (iv > 255) iv = 255;
					if (iv > (int)mask[py * w + px])
						mask[py * w + px] = (unsigned char)iv;
				}
			}
		}
		pen_x += (float)g->advance * scale_x + track;
	}
}

static unsigned char *lp_render_spv3_pause_button_rgba(const char *label, int focused,
	const char *data_root, unsigned long *out_w, unsigned long *out_h)
{
	const int w = 554, h = 62;
	unsigned char *canvas = calloc((size_t)(w * h * 4), 1);
	int x, y;
	unsigned char base_rgb = focused ? 254 : 206;

	if (!canvas)
		return NULL;
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			unsigned char *px = &canvas[(y * w + x) * 4];
			px[0] = base_rgb;
			px[1] = base_rgb;
			px[2] = base_rgb;
		}
	}
	if (focused)
	{
		for (y = 0; y < h; y++)
		{
			for (x = 0; x < 12; x++)
				lp_blend_pixel(&canvas[(y * w + x) * 4], 255, 255, 255, 255);
			for (x = 20; x < w; x++)
				lp_blend_pixel(&canvas[(y * w + x) * 4], 254, 254, 254, 38);
		}
	}
	if (label && *label)
	{
		unsigned char *mask = calloc((size_t)(w * h), 1);
		unsigned char *tmp = focused ? calloc((size_t)(w * h), 1) : NULL;
		unsigned char *blur = focused ? calloc((size_t)(w * h), 1) : NULL;

		if (mask)
		{
			if (lp_load_spv3_qtype_font(data_root))
			{
				lp_draw_spv3_qtype_mask(mask, w, h, 42.0f, 39.5f, 1.56f, 1.60f, 1.8f, 12.0f, label);
			}
			else
			{
				const stbtt_fontinfo *font;
				lp_ensure_fonts();
				font = lp_fonts.has_spv3_light ? &lp_fonts.spv3_light :
					(lp_fonts.has_semi ? &lp_fonts.semi : (lp_fonts.has_bold ? &lp_fonts.bold : NULL));
				if (font)
				{
					unsigned char *rgba_tmp = calloc((size_t)(w * h * 4), 1);
					if (rgba_tmp)
					{
						lp_draw_text_condensed(rgba_tmp, w, h, font, 22.0f, 1.22f, 42.0f, 20.0f, 2.0f,
							255, 255, 255, 255, 0, 0, 0, 0, 0, 0, label);
						for (y = 0; y < h; y++)
						{
							for (x = 0; x < w; x++)
								mask[y * w + x] = rgba_tmp[(y * w + x) * 4 + 3];
						}
						free(rgba_tmp);
					}
				}
			}

			if (focused && tmp && blur)
			{
				int radius = 2;
				for (y = 0; y < h; y++)
				{
					for (x = 0; x < w; x++)
					{
						int dx, sum = 0, cnt = 0;
						for (dx = -radius; dx <= radius; dx++)
						{
							int sx = x + dx;
							if (sx >= 0 && sx < w)
							{
								sum += (int)mask[y * w + sx];
								cnt++;
							}
						}
						tmp[y * w + x] = (unsigned char)(cnt > 0 ? sum / cnt : 0);
					}
				}
				for (y = 0; y < h; y++)
				{
					for (x = 0; x < w; x++)
					{
						int dy, sum = 0, cnt = 0;
						for (dy = -radius; dy <= radius; dy++)
						{
							int sy = y + dy;
							if (sy >= 0 && sy < h)
							{
								sum += (int)tmp[sy * w + x];
								cnt++;
							}
						}
						blur[y * w + x] = (unsigned char)(cnt > 0 ? sum / cnt : 0);
					}
				}
				for (y = 0; y < h; y++)
				{
					for (x = 0; x < w; x++)
					{
						int ba = (int)blur[y * w + x];
						if (ba > 0)
							lp_blend_pixel(&canvas[(y * w + x) * 4], 255, 255, 255, (ba * 115) / 255);
					}
				}
			}

			for (y = 0; y < h; y++)
			{
				for (x = 0; x < w; x++)
				{
					int ma = (int)mask[y * w + x];
					if (ma > 0)
					{
						if (focused)
							lp_blend_pixel(&canvas[(y * w + x) * 4], 245, 245, 245, ma);
						else
							lp_blend_pixel(&canvas[(y * w + x) * 4], 206, 206, 206, (ma * 166) / 255);
					}
				}
			}
		}
		free(mask);
		free(tmp);
		free(blur);
	}
	*out_w = (unsigned long)w;
	*out_h = (unsigned long)h;
	return canvas;
}

static unsigned char *lp_render_spv3_vkey_rgba(int state, int tex_w, int key_w,
	unsigned long *out_w, unsigned long *out_h)
{
	int h = 32;
	unsigned char *canvas = calloc((size_t)tex_w * (size_t)h, 4);
	float x0 = 1.5f;
	float x1 = (float)key_w - 1.5f;
	float y0 = 2.0f;
	float y1 = 29.0f;
	float cx = 0.5f * (x0 + x1);
	float cy = 0.5f * (y0 + y1);
	float hx = 0.5f * (x1 - x0);
	float hy = 0.5f * (y1 - y0);
	float rad = 6.0f;
	int border_r, border_g, border_b, border_a;
	int fill_r, fill_g, fill_b, fill_a;
	int x, y;

	if (!canvas)
		return NULL;
	if (state == 1)
	{
		/* selected / pressed */
		border_r = 255; border_g = 255; border_b = 255; border_a = 255;
		fill_r = 165; fill_g = 225; fill_b = 255; fill_a = 125;
	}
	else if (state == 2)
	{
		/* engaged / sticky (Shift / Caps / Symbols) */
		border_r = 120; border_g = 210; border_b = 255; border_a = 200;
		fill_r = 70; fill_g = 165; fill_b = 220; fill_a = 60;
	}
	else
	{
		/* hilite / focused */
		border_r = 215; border_g = 242; border_b = 255; border_a = 235;
		fill_r = 95; fill_g = 185; fill_b = 235; fill_a = 78;
	}
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < key_w && x < tex_w; x++)
		{
			float px = (float)x + 0.5f;
			float py = (float)y + 0.5f;
			float dx = fabsf(px - cx) - (hx - rad);
			float dy = fabsf(py - cy) - (hy - rad);
			float ox = dx > 0.0f ? dx : 0.0f;
			float oy = dy > 0.0f ? dy : 0.0f;
			float inner = dx > dy ? dx : dy;
			float sd = sqrtf(ox * ox + oy * oy) + (inner < 0.0f ? inner : 0.0f) - rad;
			float outer_cov;
			float border_w;
			int idx = (y * tex_w + x) * 4;

			if (sd > 0.7f)
				continue;
			outer_cov = (0.7f - sd) / 1.0f;
			if (outer_cov > 1.0f) outer_cov = 1.0f;
			if (outer_cov < 0.0f) outer_cov = 0.0f;
			if (sd >= -1.8f)
			{
				if (sd < -1.1f)
				{
					float t = (sd - (-1.8f)) / 0.7f;
					border_w = t;
				}
				else
				{
					border_w = 1.0f;
				}
				canvas[idx + 0] = clamp_u8((int)(fill_r + (border_r - fill_r) * border_w));
				canvas[idx + 1] = clamp_u8((int)(fill_g + (border_g - fill_g) * border_w));
				canvas[idx + 2] = clamp_u8((int)(fill_b + (border_b - fill_b) * border_w));
				canvas[idx + 3] = clamp_u8((int)((fill_a + (border_a - fill_a) * border_w) * outer_cov));
			}
			else
			{
				canvas[idx + 0] = (unsigned char)fill_r;
				canvas[idx + 1] = (unsigned char)fill_g;
				canvas[idx + 2] = (unsigned char)fill_b;
				canvas[idx + 3] = clamp_u8((int)((float)fill_a * outer_cov));
			}
		}
	}
	*out_w = (unsigned long)tex_w;
	*out_h = (unsigned long)h;
	return canvas;
}

unsigned char *launchpad_art_render_rgba(const char *spec, const char *data_root,
	unsigned long *out_w, unsigned long *out_h)
{
	if (!spec || !out_w || !out_h)
		return NULL;
	if (!strcmp(spec, "header"))
		return lp_render_header_rgba(out_w, out_h);
	if (!strcmp(spec, "footer"))
		return lp_render_footer_rgba(out_w, out_h);
	if (!strcmp(spec, "spv3_mp_header"))
		return lp_render_spv3_mp_header_rgba(out_w, out_h);
	if (!strcmp(spec, "spv3_mp_preview"))
		return lp_render_spv3_mp_preview_rgba(0, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_mp_preview_lan"))
		return lp_render_spv3_mp_preview_rgba(1, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_mp_preview_coop"))
		return lp_render_spv3_mp_preview_rgba(2, data_root, out_w, out_h);
	if (!strncmp(spec, "spv3_mission_", 13))
	{
		char *endp = NULL;
		long slot = strtol(spec + 13, &endp, 10);
		if (endp && *endp == '\0' && slot >= 0 && slot < 20)
			return lp_render_spv3_mission_preview_rgba((int)slot, data_root, out_w, out_h);
	}
	if (!strcmp(spec, "spv3_map_camp"))
		return lp_render_spv3_map_preview_rgba(0, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_map_ff"))
		return lp_render_spv3_map_preview_rgba(1, data_root, out_w, out_h);
	if (!strncmp(spec, "spv3_diff_", 10) && spec[10] >= '0' && spec[10] <= '3' && spec[11] == '\0')
		return lp_render_spv3_difficulty_preview_rgba((int)(spec[10] - '0'), data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_btn_mp_0"))
		return lp_render_spv3_menu_button_rgba(0, out_w, out_h);
	if (!strcmp(spec, "spv3_btn_mp_1"))
		return lp_render_spv3_menu_button_rgba(1, out_w, out_h);
	if (!strncmp(spec, "spv3_mm_bar_", 12) && spec[12] >= '0' && spec[12] <= '6' && spec[13] == '\0')
		return lp_render_spv3_mm_bar_rgba((int)(spec[12] - '0'), out_w, out_h);
	if (!strcmp(spec, "spv3_pause_settings_0"))
		return lp_render_spv3_pause_button_rgba("SETTINGS", 0, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_pause_settings_1"))
		return lp_render_spv3_pause_button_rgba("SETTINGS", 1, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_pause_ff_on_0"))
		return lp_render_spv3_pause_button_rgba("FRIENDLY FIRE ON", 0, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_pause_ff_on_1"))
		return lp_render_spv3_pause_button_rgba("FRIENDLY FIRE ON", 1, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_pause_ff_off_0"))
		return lp_render_spv3_pause_button_rgba("FRIENDLY FIRE OFF", 0, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_pause_ff_off_1"))
		return lp_render_spv3_pause_button_rgba("FRIENDLY FIRE OFF", 1, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_pause_bar_0"))
		return lp_render_spv3_pause_button_rgba(NULL, 0, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_pause_bar_1"))
		return lp_render_spv3_pause_button_rgba(NULL, 1, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_vk_h_32"))
		return lp_render_spv3_vkey_rgba(0, 32, 32, out_w, out_h);
	if (!strcmp(spec, "spv3_vk_s_32"))
		return lp_render_spv3_vkey_rgba(1, 32, 32, out_w, out_h);
	if (!strcmp(spec, "spv3_vk_h_64"))
		return lp_render_spv3_vkey_rgba(0, 64, 64, out_w, out_h);
	if (!strcmp(spec, "spv3_vk_s_64"))
		return lp_render_spv3_vkey_rgba(1, 64, 64, out_w, out_h);
	if (!strcmp(spec, "spv3_vk_h_96"))
		return lp_render_spv3_vkey_rgba(0, 128, 96, out_w, out_h);
	if (!strcmp(spec, "spv3_vk_s_96"))
		return lp_render_spv3_vkey_rgba(1, 128, 96, out_w, out_h);
	if (!strcmp(spec, "spv3_vk_e_96"))
		return lp_render_spv3_vkey_rgba(2, 128, 96, out_w, out_h);
	if (!strcmp(spec, "spv3_vk_h_128"))
		return lp_render_spv3_vkey_rgba(0, 128, 128, out_w, out_h);
	if (!strcmp(spec, "spv3_vk_s_128"))
		return lp_render_spv3_vkey_rgba(1, 128, 128, out_w, out_h);
	if (!strcmp(spec, "spv3_vk_h_192"))
		return lp_render_spv3_vkey_rgba(0, 256, 192, out_w, out_h);
	if (!strcmp(spec, "spv3_vk_s_192"))
		return lp_render_spv3_vkey_rgba(1, 256, 192, out_w, out_h);
	if (!strcmp(spec, "xbox_0"))
		return lp_render_card_rgba(LP_CARD_XBOX, 0, data_root, out_w, out_h);
	if (!strcmp(spec, "xbox_1"))
		return lp_render_card_rgba(LP_CARD_XBOX, 1, data_root, out_w, out_h);
	if (!strcmp(spec, "opence_0"))
		return lp_render_card_rgba(LP_CARD_OPENCE, 0, data_root, out_w, out_h);
	if (!strcmp(spec, "opence_1"))
		return lp_render_card_rgba(LP_CARD_OPENCE, 1, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_0"))
		return lp_render_card_rgba(LP_CARD_SPV3, 0, data_root, out_w, out_h);
	if (!strcmp(spec, "spv3_1"))
		return lp_render_card_rgba(LP_CARD_SPV3, 1, data_root, out_w, out_h);
	if (!strcmp(spec, "btn_setup_0"))
		return lp_render_button_rgba("CONTENT SETUP", 0, out_w, out_h);
	if (!strcmp(spec, "btn_setup_1"))
		return lp_render_button_rgba("CONTENT SETUP", 1, out_w, out_h);
	if (!strcmp(spec, "btn_quit_0"))
		return lp_render_button_rgba("QUIT", 0, out_w, out_h);
	if (!strcmp(spec, "btn_quit_1"))
		return lp_render_button_rgba("QUIT", 1, out_w, out_h);
	return NULL;
}

unsigned int launchpad_art_texture(const char *spec, unsigned long *levels)
{
	unsigned long w = 0, h = 0;
	unsigned char *rgba;

	if (!spec || !levels)
		return 0;
	rgba = launchpad_art_render_rgba(spec, platform_data_root(), &w, &h);
	if (!rgba)
		return 0;
	return hud_hires_rgba_texture(rgba, w, h, levels);
}
