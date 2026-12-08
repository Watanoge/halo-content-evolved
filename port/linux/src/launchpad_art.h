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

/* Caches Halo logo (is_logo=1) and campaign backdrop (is_logo=0) pushed from ui.map. */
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

#endif /* LAUNCHPAD_ART_H */
