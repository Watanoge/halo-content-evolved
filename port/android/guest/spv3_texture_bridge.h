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

#endif
