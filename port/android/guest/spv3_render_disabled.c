/*
SPV3_RENDER_DISABLED.C

The OpenSauce and SPV3 renderer hooks (launchpad's: the direct-upload texture
cache of xbox_textures.c and the full-screen post-processing of d3d8_gl.c)
for the renderers launchpad has none for: Vulkan (Android's and macOS's
Vulkan image, xbox_textures_vk.c and d3d8_vk.c) and deko3d (the Switch).

On the Switch the screen is drawn without SPV3's post-processing. Vulkan has
its own (d3d8_vk.c's halo_screen_spv3_postprocess, host_vk_spv3.c).

The textures are not the Xbox texture arena's. SPV3's levels draw more in a
frame than its 256 MB hold (a weapon's sheets alone are 11 MB each): what no
longer fit was drawn as the default bitmap (green, red and green stripes on
models) and the arena thrashed, slower by the minute. As OpenGL's direct
cache, an OpenSauce map's bitmaps are read whole from the map when drawn,
their own budget kept here. Unlike OpenGL's, which takes Halo PC's layout,
these renderers make their images of the Xbox's: the texture cache gives
the pixels laid out as the arena would hold them (xgpu_spv3_texture_supported
answers 2). Each is registered with a header whose Data is no address
(0xffffffff), as MCC's textures are (mcc_texture_bridge.c), and the renderer
finds it by that header (spv3_texture_bridge_source), makes its image at its
first draw and says so (spv3_texture_bridge_uploaded): its pixels are let go
then, and the image goes when it is dropped from here
(xgpu_mcc_texture_forget).
*/

#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "xgpu.h"
#include "xgpu_spv3_post.h"
#include "spv3_texture_bridge.h"

/* what the images may take, counted as the texture cache gives their pixels
(compressed where they are), and how many there may be: the Switch's table
holds 4096 images (DK_TEXTURE_LIMIT) for everything drawn */
#if defined(HALO_MACOS)
#define SPV3_BRIDGE_BYTES (1024ULL * 1024ULL * 1024ULL)
#define SPV3_BRIDGE_COUNT 8192
#elif defined(HALO_SWITCH)
/* (the Switch's images share 768 MB of image memory, host_dk.c's
TEXTURE_BLOCK_SIZE by TEXTURE_BLOCK_LIMIT, with the Xbox texture cache's 256 MB:
at 512 MB of compressed bytes against 384 MB a co-op level's ran out, and an
image not made was drawn as whatever its slot held; at 224 MB a co-op level's
textures were let go and read again from the card every frame, under 1 fps) */
#define SPV3_BRIDGE_BYTES (448ULL * 1024ULL * 1024ULL)
#define SPV3_BRIDGE_COUNT 1536
#else
#define SPV3_BRIDGE_BYTES (384ULL * 1024ULL * 1024ULL)
#define SPV3_BRIDGE_COUNT 6144
#endif

#define SPV3_BRIDGE_BUCKETS 1024

struct spv3_bridge_texture
{
	struct spv3_bridge_texture *bitmap_next;
	struct spv3_bridge_texture *resource_next;
	struct spv3_bridge_texture *older;
	struct spv3_bridge_texture *newer;
	void const *bitmap;
	DWORD header[5];
	/* the Xbox's layout, until the renderer has its image (NULL after) */
	unsigned char *pixels;
	unsigned long bytes;
	unsigned char channel_order;
	unsigned long long charged;
	unsigned long last_frame;
	/* bitmaps.c's sample of it (xgpu_spv3_texture_cpu_sample_info) */
	unsigned char *cpu_pixels;
	unsigned long cpu_bytes;
	short cpu_width;
	short cpu_height;
	int cpu_rgba16;
};

static struct spv3_bridge_texture *bridge_bitmaps[SPV3_BRIDGE_BUCKETS];
static struct spv3_bridge_texture *bridge_resources[SPV3_BRIDGE_BUCKETS];
static struct spv3_bridge_texture *bridge_oldest;
static struct spv3_bridge_texture *bridge_newest;
static unsigned long long bridge_bytes;
static unsigned long long bridge_peak;
static unsigned long bridge_count;
static unsigned long bridge_loads;
static unsigned long bridge_evictions;
static unsigned long bridge_frame = 1;

static unsigned long bridge_bucket(void const *pointer)
{
	return (((unsigned long)pointer >> 4) * 2654435761UL) % SPV3_BRIDGE_BUCKETS;
}

static void bridge_unlink(struct spv3_bridge_texture *entry)
{
	if (entry->older)
		entry->older->newer = entry->newer;
	else
		bridge_oldest = entry->newer;
	if (entry->newer)
		entry->newer->older = entry->older;
	else
		bridge_newest = entry->older;
	entry->older = NULL;
	entry->newer = NULL;
}

static void bridge_link_newest(struct spv3_bridge_texture *entry)
{
	entry->older = bridge_newest;
	entry->newer = NULL;
	if (bridge_newest)
		bridge_newest->newer = entry;
	else
		bridge_oldest = entry;
	bridge_newest = entry;
}

static void bridge_touch(struct spv3_bridge_texture *entry)
{
	if (entry != bridge_newest)
	{
		bridge_unlink(entry);
		bridge_link_newest(entry);
	}
	entry->last_frame = bridge_frame;
}

/* what its image takes on the GPU, as near as can be said here: compressed
ones as their blocks, the others decoded to four bytes a texel (deko3d's
and Vulkan's BGRA), mip levels and cube faces included */
static unsigned long long bridge_image_bytes(struct xgpu_texture_description const *description,
	unsigned long raw_bytes)
{
	unsigned long long total = 0;
	unsigned long level;

	if (description->compressed)
		return raw_bytes;
	for (level = 0; level < description->levels; level++)
	{
		unsigned long long width = description->width >> level ? description->width >> level : 1;
		unsigned long long height = description->height >> level ? description->height >> level : 1;
		unsigned long long depth = description->depth >> level ? description->depth >> level : 1;

		total += width * height * depth * 4;
	}
	total *= description->cube_map ? 6 : 1;
	return total > raw_bytes ? total : raw_bytes;
}

static void bridge_release(struct spv3_bridge_texture *entry)
{
	struct spv3_bridge_texture **link;

	link = &bridge_bitmaps[bridge_bucket(entry->bitmap)];
	while (*link && *link != entry)
		link = &(*link)->bitmap_next;
	if (*link)
		*link = entry->bitmap_next;
	link = &bridge_resources[bridge_bucket(entry->header)];
	while (*link && *link != entry)
		link = &(*link)->resource_next;
	if (*link)
		*link = entry->resource_next;
	bridge_unlink(entry);
	/* (the renderer's image of it goes too) */
	xgpu_mcc_texture_unbind(entry->header);
	xgpu_mcc_texture_forget(entry->header);
	bridge_bytes -= entry->charged;
	bridge_count--;
	free(entry->pixels);
	free(entry->cpu_pixels);
	free(entry);
}

static struct spv3_bridge_texture *bridge_resource(DWORD const *resource)
{
	struct spv3_bridge_texture *entry;

	for (entry = bridge_resources[bridge_bucket(resource)]; entry; entry = entry->resource_next)
	{
		if (entry->header == resource)
			return entry;
	}
	return NULL;
}

BOOL spv3_texture_bridge_source(DWORD const *resource, void const **pixels, unsigned long *bytes,
	DWORD *format_word, DWORD *size_word, unsigned char *channel_order)
{
	struct spv3_bridge_texture *entry = bridge_resource(resource);

	if (!entry)
		return FALSE;
	entry->last_frame = bridge_frame;
	*pixels = entry->pixels;
	*bytes = entry->bytes;
	*format_word = entry->header[3];
	*size_word = entry->header[4];
	*channel_order = entry->channel_order;
	return TRUE;
}

void spv3_texture_bridge_uploaded(DWORD const *resource)
{
	struct spv3_bridge_texture *entry = bridge_resource(resource);

	if (entry && entry->pixels)
	{
		free(entry->pixels);
		entry->pixels = NULL;
	}
}

void *spv3_texture_bridge_take(DWORD const *resource, unsigned long *bytes)
{
	struct spv3_bridge_texture *entry = bridge_resource(resource);
	void *pixels;

	if (!entry || !entry->pixels)
		return NULL;
	pixels = entry->pixels;
	if (bytes)
		*bytes = entry->bytes;
	entry->pixels = NULL;
	return pixels;
}

/* the texture cache's pixels for these renderers are the Xbox's layout */
int xgpu_spv3_texture_supported(void)
{
	return 2;
}

void *xgpu_spv3_texture_find(void const *bitmap)
{
	struct spv3_bridge_texture *entry;

	if (!bitmap)
		return NULL;
	for (entry = bridge_bitmaps[bridge_bucket(bitmap)]; entry; entry = entry->bitmap_next)
	{
		if (entry->bitmap == bitmap)
		{
			bridge_touch(entry);
			return entry->header;
		}
	}
	return NULL;
}

/* (raw_pixels: the Xbox's layout, as format_word and size_word describe it) */
void *xgpu_spv3_texture_upload_pc(void const *bitmap, DWORD format_word, DWORD size_word,
	unsigned char channel_order, void const *raw_pixels, unsigned long raw_bytes,
	unsigned char const *cpu_sample_pixels, unsigned long cpu_sample_bytes,
	short cpu_w, short cpu_h, int cpu_is_rgba16)
{
	struct xgpu_texture_description description;
	struct spv3_bridge_texture *entry;
	unsigned long bucket;
	unsigned long long charged;
	void *existing;

	if (!bitmap || !raw_pixels || !raw_bytes)
		return NULL;
	existing = xgpu_spv3_texture_find(bitmap);
	if (existing)
		return existing;
	xgpu_texture_describe(format_word, size_word, &description);
	/* (a palette's are drawn with the draw's palette: the arena's) */
	if (description.format == 0x0b || !description.width || !description.height || !description.depth ||
		!description.levels || description.levels > 14 ||
		(unsigned long long)xgpu_texture_face_size(&description) * (description.cube_map ? 6 : 1) > raw_bytes ||
		raw_bytes > SPV3_BRIDGE_BYTES)
		return NULL;
	charged = bridge_image_bytes(&description, raw_bytes);
	if (charged > SPV3_BRIDGE_BYTES)
		return NULL;

	/* the stalest let go for it, never one drawn this frame */
	while (bridge_oldest && bridge_oldest->last_frame != bridge_frame &&
		(bridge_bytes + charged > SPV3_BRIDGE_BYTES || bridge_count >= SPV3_BRIDGE_COUNT))
	{
		bridge_release(bridge_oldest);
		bridge_evictions++;
	}
	if (bridge_bytes + charged > SPV3_BRIDGE_BYTES || bridge_count >= SPV3_BRIDGE_COUNT)
		return NULL;

	entry = malloc(sizeof(*entry));
	if (!entry)
		return NULL;
	memset(entry, 0, sizeof(*entry));
	entry->pixels = malloc(raw_bytes);
	if (!entry->pixels)
	{
		free(entry);
		return NULL;
	}
	memcpy(entry->pixels, raw_pixels, raw_bytes);
	entry->bytes = raw_bytes;
	if (cpu_sample_pixels && cpu_sample_bytes)
	{
		entry->cpu_pixels = malloc(cpu_sample_bytes);
		if (entry->cpu_pixels)
		{
			memcpy(entry->cpu_pixels, cpu_sample_pixels, cpu_sample_bytes);
			entry->cpu_bytes = cpu_sample_bytes;
			entry->cpu_width = cpu_w;
			entry->cpu_height = cpu_h;
			entry->cpu_rgba16 = cpu_is_rgba16 ? 1 : 0;
		}
	}
	entry->bitmap = bitmap;
	entry->channel_order = channel_order;
	entry->charged = charged;
	/* Outside the guest's physical arena and never read: the renderer finds
	the header itself here (spv3_texture_bridge_source) */
	entry->header[0] = D3DCOMMON_TYPE_TEXTURE | 1;
	entry->header[1] = 0xffffffffUL;
	entry->header[3] = format_word;
	entry->header[4] = size_word;

	bucket = bridge_bucket(bitmap);
	entry->bitmap_next = bridge_bitmaps[bucket];
	bridge_bitmaps[bucket] = entry;
	bucket = bridge_bucket(entry->header);
	entry->resource_next = bridge_resources[bucket];
	bridge_resources[bucket] = entry;
	bridge_link_newest(entry);
	entry->last_frame = bridge_frame;

	bridge_bytes += entry->charged;
	bridge_count++;
	if (bridge_bytes > bridge_peak)
		bridge_peak = bridge_bytes;
	bridge_loads++;
	return entry->header;
}

void xgpu_spv3_texture_idle(void)
{
	if (++bridge_frame == 0)
	{
		struct spv3_bridge_texture *entry;

		for (entry = bridge_oldest; entry; entry = entry->newer)
			entry->last_frame = 0;
		bridge_frame = 1;
	}
}

void xgpu_spv3_texture_delete(void const *bitmap)
{
	struct spv3_bridge_texture *entry;

	if (!bitmap)
		return;
	for (entry = bridge_bitmaps[bridge_bucket(bitmap)]; entry; entry = entry->bitmap_next)
	{
		if (entry->bitmap == bitmap)
		{
			bridge_release(entry);
			return;
		}
	}
}

void xgpu_spv3_texture_reset(void)
{
	if (bridge_loads || bridge_evictions)
		platform_log("textures: OpenSauce texture bridge peak=%lu MB loads=%lu evictions=%lu",
			(unsigned long)(bridge_peak / (1024ULL * 1024ULL)), bridge_loads, bridge_evictions);
	while (bridge_oldest)
		bridge_release(bridge_oldest);
	bridge_bytes = 0;
	bridge_peak = 0;
	bridge_count = 0;
	bridge_loads = 0;
	bridge_evictions = 0;
	bridge_frame = 1;
}

int xgpu_spv3_texture_cpu_sample_info(void const *bitmap, void const **out_pixels,
	unsigned long *out_bytes, short *out_w, short *out_h, int *out_rgba16)
{
	struct spv3_bridge_texture *entry;

	if (!bitmap)
		return 0;
	for (entry = bridge_bitmaps[bridge_bucket(bitmap)]; entry; entry = entry->bitmap_next)
	{
		if (entry->bitmap == bitmap && entry->cpu_pixels && entry->cpu_bytes)
		{
			*out_pixels = entry->cpu_pixels;
			*out_bytes = entry->cpu_bytes;
			*out_w = entry->cpu_width;
			*out_h = entry->cpu_height;
			*out_rgba16 = entry->cpu_rgba16;
			return 1;
		}
	}
	return 0;
}

/* (Vulkan's: d3d8_vk.c) */
#if defined(HALO_SWITCH)
void halo_screen_spv3_postprocess(short x0, short y0, short x1, short y1,
	struct xgpu_spv3_post_params const *params)
{
	(void)x0; (void)y0; (void)x1; (void)y1; (void)params;
}

void halo_screen_spv3_postprocess_reset(void)
{
}
#endif
