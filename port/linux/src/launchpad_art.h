/*
LAUNCHPAD_ART.H

Cross-platform runtime texture compositor for the OpenCE Launchpad
(Original Xbox, OpenCE, Halo SPV3). Renders high-resolution RGBA canvases for
both the Pre-Engine SDL3 Launchpad and the in-engine OpenGL widget renderer.
*/

#ifndef LAUNCHPAD_ART_H
#define LAUNCHPAD_ART_H

/* Renders a Launchpad element ("header", "footer", "xbox_0"/"xbox_1",
   "opence_0"/"opence_1", "spv3_0"/"spv3_1", "btn_setup_0"/"btn_setup_1",
   "btn_quit_0"/"btn_quit_1") into a newly malloc'd RGBA8888 pixel buffer. */
unsigned char *launchpad_art_render_rgba(
	const char *spec,
	const char *data_root,
	unsigned long *out_w,
	unsigned long *out_h);

/* Uploads a rendered Launchpad element to an OpenGL texture (menu_files.c). */
unsigned int launchpad_art_texture(const char *spec, unsigned long *levels);

/* Caches a ui.map bitmap by slot (0=opence bg, 1=xbox logo, 2=xbox bg). */
void launchpad_art_set_haloce_bitmap(
	int is_logo,
	const unsigned char *data,
	unsigned long size,
	unsigned long width,
	unsigned long height,
	int format,
	int swizzled);

/* Clears cached SPV3 cache bitmaps so newly installed files show immediately. */
void launchpad_art_clear_cached_sources(void);

/* Clears cached Xbox/OpenCE card backgrounds and logo when Xbox maps change. */
void launchpad_art_clear_xbox_sources(void);

/* Renders an antialiased Halo-styled status pill guaranteed to fit within its box. */
unsigned char *launchpad_art_render_banner_rgba(
	const char *text,
	unsigned long *out_w,
	unsigned long *out_h);

/* Extracts SPV3's native UI cursor bitmap (ui\shell\bitmaps\cursor) and hotspot. */
unsigned char *launchpad_art_extract_spv3_cursor_rgba(
	const char *data_root,
	unsigned long *out_w,
	unsigned long *out_h,
	int *hot_x,
	int *hot_y);

/* Synthesizes SPV3 custom-menu chrome (pills, highlight bars, modal dialog,
   wireframes, arrows, full-screen bokeh backdrop, and QTypePro headers)
   from real ui.yelo bitmaps.
   Returns newly malloc'd RGBA and writes *out_w x *out_h, or NULL for fallback tinting. */
unsigned char *launchpad_art_render_spv3_menu_art_rgba(
	const char *png_name,
	const unsigned char *orig_rgba,
	unsigned long w,
	unsigned long h,
	const char *data_root,
	unsigned long *out_w,
	unsigned long *out_h);

#endif /* LAUNCHPAD_ART_H */
