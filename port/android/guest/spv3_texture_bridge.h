/* SPV3_TEXTURE_BRIDGE.H: the Vulkan and deko3d renderers' OpenSauce map
textures, kept out of the Xbox texture arena (spv3_render_disabled.c) */
#ifndef SPV3_TEXTURE_BRIDGE_H
#define SPV3_TEXTURE_BRIDGE_H

/* a registered header's pixels (the Xbox's layout; NULL once its image is
made), format and size words and channel order; FALSE for any other header */
BOOL spv3_texture_bridge_source(DWORD const *resource, void const **pixels, unsigned long *bytes,
	DWORD *format_word, DWORD *size_word, unsigned char *channel_order);
/* the renderer has made its image: the pixels are let go */
void spv3_texture_bridge_uploaded(DWORD const *resource);
/* the renderer has asked for its image and keeps the pixels until it is
made: they are its to free (deko3d's, whose upload names compressed texels
by address and reads them on its render thread, after the call has
returned); NULL for any other header or none left */
void *spv3_texture_bridge_take(DWORD const *resource, unsigned long *bytes);

#endif
