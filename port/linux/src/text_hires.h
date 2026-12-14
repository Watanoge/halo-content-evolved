/*
TEXT_HIRES.H

The game's text drawn with fonts at the display's resolution, in place of
the bitmap fonts of the maps (port/assets/fonts, embedded by
tools/embed_assets.py). The game lays its text out as before, from its font
tags' character widths; each character is drawn from a glyph of the font
that stands for its tag (fonts.json), rasterized with stb_truetype at as
many pixels as the display gives the 480 lines, into an atlas that the game
binds as a placeholder bitmap (source/rasterizer/rasterizer_text.c).
*/

#ifndef TEXT_HIRES_H
#define TEXT_HIRES_H

/* an embedded font, and the font tag it draws (by name) */
struct text_hires_embedded
{
	const char *tag;
	const char *file;
	/* the font file: its number (embedded_asset, embedded_assets.h) and size */
	unsigned int asset;
	unsigned int size;
};

extern const struct text_hires_embedded text_hires_embedded[];
extern const unsigned int text_hires_embedded_count;

/* a glyph: its quad, in units of the 480 lines from the pen on the baseline,
its texels in the atlas, in texels of the atlas's placeholder bitmap, and
the font's advance for it, in units */
struct text_hires_glyph
{
	float left, top, right, bottom;
	float u0, v0, u1, v1;
	float advance;
};

/* the letters a font is fitted to its tag by: A to Z, then a to z */
#define TEXT_HIRES_FIT_LETTERS 52
#define TEXT_HIRES_GLOW_FLAG 0x80000000UL

/* The committed setting; checked before looking up cached font choices. */
int text_hires_enabled(void);

/* Invalidates cached high-res font choices & atlas when Launchpad switches modes. */
void text_hires_invalidate_fonts(void);
unsigned long text_hires_generation(void);

/* SPV3 sharp-text metrics & style helpers (returns 1.0f / 0 when outside SPV3). */
float text_hires_spv3_tag_scale(char const *tag_name, float native_cap_height, int *out_force_caps);
int text_hires_font_spv3_style(long font, int *out_force_caps, int *out_no_hard_shadow, int *out_soft_glow);

/* the font standing for a font tag, sized so that its capitals are
cap_height units tall and narrowed where its letters are wider than the
tag's letter_widths (TEXT_HIRES_FIT_LETTERS of them, 0 for a letter the tag
has not), its glyphs rasterized with oversample times the display's pixels
(for text drawn scaled up); -1 if none, or display.high_res_text is off */
long text_hires_font(char const *tag_name, float cap_height, short const *letter_widths, float oversample);
/* whether the font has a glyph for the character (it draws a string only
if it has all of its characters) */
int text_hires_covers(long font, unsigned long code);
/* the glyph of a character (rasterized into the atlas if it is not yet);
0 if it has none */
int text_hires_glyph(long font, unsigned long code, struct text_hires_glyph *glyph);
/* the atlas's placeholder: the D3D texture of the bitmap the game binds,
and its size; NULL forgets it */
void text_hires_register_atlas(const unsigned long *texture, unsigned long width, unsigned long height);

/* the GL texture of the atlas when data (a D3D texture's Data) is its
placeholder's, its rasterized glyphs uploaded; 0 otherwise */
unsigned int text_hires_atlas_texture(unsigned long data);

/* a function called before the atlas is emptied, which draws what has been
batched from it (rasterizer_xbox_text.c's rasterizer_text_flush) */
void text_hires_set_reset_hook(void (*hook)(void));
/* d3d8_gl.c: the display's pixels for each of the 480 lines */
float halo_screen_pixel_scale(void);

#if defined(HALO_SWITCH) || defined(HALO_ANDROID) || defined(HALO_PS5) || defined(HALO_MACOS)
/* the deko3d and Vulkan renderers' text_hires_atlas_texture: the atlas's coverage (*size
texels square, a byte each) if data is its placeholder bitmap's, else NULL,
and the rows written since the last call, [*top, *bottom) (empty if *top >=
*bottom; all of them if all), which it then counts as sent */
const unsigned char *text_hires_atlas_rows(unsigned long data, long *size, int all, long *top, long *bottom);
#endif

#endif
