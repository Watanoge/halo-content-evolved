/*
CUSTOM_EDITION_CACHE.C

Halo Custom Edition caches in the native builds' cache file loader
(custom_edition_cache.h). The loader runs only Xbox caches of this build;
without this unit it rejects a Custom Edition cache as "an old version".
OpenSauce caches are refused (cache_file_formats.c), and ".yelo" files are
never looked for.

With the game.custom_edition setting on (the platform then reserves the
Custom Edition tag cache, port/linux/src/xbox_memory.c), a Custom Edition
map is loaded instead: it is read in place rather than copied to the cache
partition, and its tags go to 0x40440000 through cache_file_formats.c, which
also converts what only needs their bytes changed. custom_edition_bitmaps.c
and custom_edition_geometry.c convert the rest with the game's own
functions.
Every read the game makes of the map (structure BSPs, bitmap pixels, sound
samples) is served from the map, bitmaps.map or sounds.map according to
where its offset falls in their combined offset space.
*/

/* ---------- headers */

#include "cseries.h"
#include "errors.h"
#include "tag_files/files.h"
#include "tag_files/tag_files.h"
#include "cache/cache_files.h"
#include "scenario/scenario_definitions.h"
#include "cache_file_formats.h"
#include "custom_edition_cache.h"
#include "tag_schema.h"
#include "map_share.h"
#include "opensauce_hs.h"
#include "mcc_loading.h"

#include <stdlib.h>
#include <string.h>
#include <xtl.h>

extern unsigned long halo_custom_edition_tag_cache_capacity(void);
extern void platform_translate_data_path(const char *xbox_path, char *host_path, unsigned long host_path_size);
extern int platform_enum_host_files(const char *host_dir,
	void (*callback)(const char *name, void *context), void *context);

/* ---------- constants */

#define MAP_FILE_EXTENSION ".map"
#define YELO_FILE_EXTENSION ".yelo"
/* as the cache file loader's own map paths */
#define MAP_PATH_SIZE 256
/* where a cache header keeps the file's length (cache_files.c) */
#define CACHE_FILE_HEADER_FILE_LENGTH_OFFSET 0x08

/* (the validator has room for the tag cache's tags) */
typedef char verify_custom_edition_tag_cache_bytes[
	CUSTOM_EDITION_TAG_CACHE_BYTES <= TAG_VALIDATE_MAXIMUM_TAG_CACHE_SIZE ? 1 : -1];

/* the combined offset space: the map (CUSTOM_EDITION_CACHE_FILE_MAXIMUM_BYTES
at most), the Ogg Vorbis sounds decoded at load (custom_edition_sounds.c)
after the largest map it takes, then resource map extent tokens */
#define COMBINED_DECODED_OFFSET 0x40000000UL
#define COMBINED_TOKEN_BASE 0x50000000UL
#define COMBINED_OFFSET_LIMIT 0x80000000UL

/* The renderer write-protects the memory it has made textures of and learns
of changes to it from the faults writes take (port/linux/src/memory_watch.c);
the kernel fails a read into such memory instead of faulting. Reads for the
game therefore land here first and are copied, as the platform's own file
layer does (port/linux/src/xbox_files.c, read_at). */
#define READ_STAGING_BYTES 0x10000

/* ---------- structures */

struct custom_edition_file
{
	FILE *stream;
	struct cache_file_source source;
};

struct custom_edition_virtual_extent
{
	uint64_t file_offset;
	uint32_t size;
	uint8_t resource_type;
};

struct custom_edition_cache_globals
{
	boolean tags_loaded;
	boolean is_spv3;
	/* the loaded map's file (custom_edition_cache_loaded_path), while it
	is open */
	char map_path[MAP_PATH_SIZE];
	/* the Halo PC behaviours the loaded map relies on (enum
	custom_edition_behaviour, flags) */
	uint32_t behaviours;
	/* the tag cache and the bytes of it the loaded tags use */
	uint8_t *tag_cache;
	uint32_t loaded_bytes;
	/* the tag cache the map's structure BSPs load to the top of, and the
	length of its cache data */
	uint32_t tag_cache_bytes;
	uint32_t file_length;
	struct custom_edition_file map;
	struct custom_edition_file resource_files[NUMBER_OF_RESOURCE_MAP_TYPES];
	struct resource_map resource_map_storage[NUMBER_OF_RESOURCE_MAP_TYPES];
	struct resource_map *resource_maps[NUMBER_OF_RESOURCE_MAP_TYPES];
	struct custom_edition_virtual_extent *extents;
	uint32_t extent_count;
	uint32_t extent_capacity;
	uint32_t extent_virtual_next;
	byte read_staging[READ_STAGING_BYTES];
};

/* ---------- globals */

static struct custom_edition_cache_globals custom_edition_cache_globals;

/* ---------- private code */

/* (port_config.c) */
int config_boolean(char const *name);

/* why Custom Edition maps cannot run at all, when a cache's own checks
found nothing wrong: no tag cache to load them into */
static char const *custom_edition_unavailable_reason(
	void)
{
#ifdef HALO_64BIT
	return "Custom Edition maps are not supported on the 64-bit builds yet";
#else
	return config_boolean("game.custom_edition") ?
		"the Custom Edition tag cache could not be reserved at startup (the log's first lines say why)" :
		"Custom Edition maps are turned off (game.custom_edition)";
#endif
}

static int custom_edition_stream_read64(
	FILE *stream,
	uint64_t offset,
	uint32_t size,
	void *buffer)
{
	if (!stream || !buffer)
		return 0;
	if (size == 0)
		return 1;
#ifdef _WIN32
	if (_fseeki64(stream, (__int64)offset, SEEK_SET) != 0)
		return 0;
#else
	if (fseeko(stream, (off_t)offset, SEEK_SET) != 0)
		return 0;
#endif
	return fread(buffer, 1, size, stream) == size;
}

static int custom_edition_file_read(
	void *context,
	uint64_t offset,
	uint32_t size,
	void *buffer)
{
	return custom_edition_stream_read64((FILE *)context, offset, size, buffer);
}

static boolean custom_edition_file_open(
	struct custom_edition_file *file,
	char const *path)
{
	uint64_t size = 0;

	memset(file, 0, sizeof(*file));
	file->stream = fopen(path, "rb");
	if (!file->stream)
	{
		return FALSE;
	}
	{
#ifdef _WIN32
		__int64 end_pos;
		if (_fseeki64(file->stream, 0, SEEK_END) != 0 || (end_pos = _ftelli64(file->stream)) < 0 ||
			_fseeki64(file->stream, 0, SEEK_SET) != 0)
#else
		off_t end_pos;
		if (fseeko(file->stream, 0, SEEK_END) != 0 || (end_pos = ftello(file->stream)) < 0 ||
			fseeko(file->stream, 0, SEEK_SET) != 0)
#endif
		{
			fclose(file->stream);
			file->stream = NULL;
			return FALSE;
		}
		size = (uint64_t)end_pos;
	}
	file->source.context = file->stream;
	file->source.read = custom_edition_file_read;
	file->source.size = size;

	return TRUE;
}

static void custom_edition_file_close(
	struct custom_edition_file *file)
{
	if (file->stream)
	{
		fclose(file->stream);
		file->stream = NULL;
	}

	return;
}

static boolean file_path_exists(
	char const *path)
{
	struct file_reference reference;

	return file_exists(file_reference_create_from_path(&reference, path, FALSE));
}

/* whether a Halo Custom Edition install is set (paths.custom_edition), the
platform's h:\ (port/linux/src/xbox_files.c) */
boolean custom_edition_install_present(
	void)
{
	extern char const *platform_custom_edition_root(void);

	return platform_custom_edition_root()[0] != 0;
}

/* the maps folders looked in, in order: custom_maps, yelo_maps, SPV3, then a Halo CE install's */
static char const *maps_folder(
	short index)
{
	switch (index)
	{
	case 0: return CUSTOM_EDITION_MAP_DIRECTORY;
	case 1: return YELO_MAP_DIRECTORY;
	case 2: return SPV3_MAP_DIRECTORY;
	case 3: return CUSTOM_EDITION_INSTALL_MAP_DIRECTORY;
	default: return CUSTOM_EDITION_MAP_DIRECTORY;
	}
}
#define NUMBER_OF_MAPS_FOLDERS 4

static struct
{
	char const *prefix;
	char const *directory;
} const custom_edition_folder_prefixes[] =
{
	{ CUSTOM_EDITION_LEVEL_NAME_PREFIX, CUSTOM_EDITION_MAP_DIRECTORY },
	{ YELO_LEVEL_NAME_PREFIX, YELO_MAP_DIRECTORY },
	{ SPV3_LEVEL_NAME_PREFIX, SPV3_MAP_DIRECTORY },
};

static char const *custom_edition_level_split(
	char const *level_name,
	char const **out_bare_name)
{
	size_t i;

	if (!level_name)
	{
		if (out_bare_name) *out_bare_name = "";
		return NULL;
	}
	for (i = 0; i < sizeof(custom_edition_folder_prefixes) / sizeof(custom_edition_folder_prefixes[0]); i++)
	{
		char const *prefix = custom_edition_folder_prefixes[i].prefix;
		size_t plen = strlen(prefix);
		if (strlen(level_name) >= plen &&
			_strnicmp(level_name, prefix, plen - 1) == 0 &&
			(level_name[plen - 1] == '\\' || level_name[plen - 1] == '/'))
		{
			if (out_bare_name)
				*out_bare_name = level_name + plen;
			return custom_edition_folder_prefixes[i].directory;
		}
	}
	if (out_bare_name)
		*out_bare_name = tag_name_strip_path(level_name);
	return NULL;
}

/* whether <folder><name><extension> (or .yelo for maps), made in path, exists */
static boolean maps_folder_has(
	char const *folder,
	char const *name,
	char const *extension,
	char *path)
{
	/* (the install's only when there is one: an Xbox drive of the save
	folder is made when first looked in, port/linux/src/xbox_files.c) */
	if (strlen(folder) + strlen(name) + strlen(extension) >= MAP_PATH_SIZE ||
		(!strcmp(folder, CUSTOM_EDITION_INSTALL_MAP_DIRECTORY) && !custom_edition_install_present()))
	{
		return FALSE;
	}
	sprintf(path, "%s%s%s", folder, name, extension);

	if (file_path_exists(path))
		return TRUE;
	if (!strcmp(extension, MAP_FILE_EXTENSION) &&
		strlen(folder) + strlen(name) + strlen(YELO_FILE_EXTENSION) < MAP_PATH_SIZE)
	{
		sprintf(path, "%s%s%s", folder, name, YELO_FILE_EXTENSION);
		return file_path_exists(path);
	}
	return FALSE;
}

/* The custom_maps folder's one map named <name>_<hash>.map, for a name
without the hash its file has: its file name (without the extension) in
`hashed` (MAP_PATH_SIZE characters). A download beside another version of
its name is named so (map_share.c), and a build of before named every map so
(map_share_map_found gives the names back); FALSE if there are more. */
static boolean maps_folder_hashed_name(
	char const *name,
	char *hashed)
{
	char pattern[MAP_PATH_SIZE];
	WIN32_FIND_DATAA data;
	HANDLE find;
	short count = 0;

	if (map_share_name_hashed(name) ||
		strlen(CUSTOM_EDITION_MAP_DIRECTORY) + strlen(name) + 1 + MAP_SHARE_NAME_DIGITS + 4 >= MAP_PATH_SIZE)
	{
		return FALSE;
	}
	sprintf(pattern, "%s%s_*%s", CUSTOM_EDITION_MAP_DIRECTORY, name, MAP_FILE_EXTENSION);
	find = FindFirstFileA(pattern, &data);
	if (find == INVALID_HANDLE_VALUE)
		return FALSE;
	do
	{
		char found[sizeof(data.cFileName) + 1];
		size_t length;

		memcpy(found, data.cFileName, sizeof(data.cFileName));
		found[sizeof(data.cFileName)] = 0;
		length = strlen(found);
		if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || length <= strlen(MAP_FILE_EXTENSION))
			continue;
		found[length - strlen(MAP_FILE_EXTENSION)] = 0;
		/* (the name and a hash: not a longer name that starts the same) */
		if (!map_share_name_hashed(found) || (size_t)map_share_name_base_length(found) != strlen(name) ||
			_strnicmp(found, name, strlen(name)))
		{
			continue;
		}
		if (count++)
			break;
		strcpy(hashed, found);
	} while (FindNextFileA(find, &data));
	CloseHandle(find);

	return count == 1;
}

/* the file the map `map_name` names (a level name or a file name),
whatever version a network game is on (custom_edition_map_file_named) */
static boolean custom_edition_map_named(
	char const *map_name,
	char *path)
{
	char const *name = NULL;
	char const *preferred_dir = custom_edition_level_split(map_name, &name);
	char hashed[MAP_PATH_SIZE];
	short folder;

	if (preferred_dir)
	{
		if (maps_folder_has(preferred_dir, name, MAP_FILE_EXTENSION, path))
			return TRUE;
		if (!strcmp(preferred_dir, CUSTOM_EDITION_MAP_DIRECTORY) &&
			maps_folder_has(CUSTOM_EDITION_INSTALL_MAP_DIRECTORY, name, MAP_FILE_EXTENSION, path))
			return TRUE;
	}
	else
	{
		for (folder = 0; folder < NUMBER_OF_MAPS_FOLDERS; folder++)
		{
			if (maps_folder_has(maps_folder(folder), name, MAP_FILE_EXTENSION, path))
			{
				return TRUE;
			}
		}
	}
	if (maps_folder_hashed_name(name, hashed) && maps_folder_has(maps_folder(0), hashed, MAP_FILE_EXTENSION, path))
	{
		return TRUE;
	}
	/* (a level name of a build of before, the map named for its hash: the
	map given its name back, if the hash is still its) */
	if (map_share_name_hashed(name) && strlen(name) < MAP_PATH_SIZE)
	{
		char base[MAP_PATH_SIZE];
		char digits[MAP_SHARE_NAME_DIGITS + 1];
		byte hash[MAP_SHARE_HASH_BYTES];
		short length = map_share_name_base_length(name);

		memcpy(base, name, (size_t)length);
		base[length] = 0;
		if (maps_folder_has(maps_folder(0), base, MAP_FILE_EXTENSION, path) && map_share_map_hash(path, hash))
		{
			map_share_hash_digits(hash, digits);
			if (!strcmp(name + length + 1, digits))
				return TRUE;
		}
	}

	return FALSE;
}

/* the file of a network game's map of its version, as last looked for: the
game asks for the map's file many times a frame, so it is looked for again
a second later, or once the maps have changed (custom_edition_map_paths_forget) */
static struct
{
	char name[MAP_PATH_SIZE];
	unsigned long version;
	boolean found;
	char path[MAP_PATH_SIZE];
	unsigned long looked_at;
} custom_edition_version_lookup;

void custom_edition_map_paths_forget(
	void)
{
	custom_edition_version_lookup.looked_at = 0;
}

/* the file that holds the map `map_name` names (a level name or a file
name): in a network game on that map, the file of its version, and none
if this machine has none (a download's, or another version's, is not
loaded in its place); else custom_edition_map_named's */
static boolean custom_edition_map_path(
	char const *map_name,
	char *path)
{
	unsigned long version;

	if (map_share_game_map_version(map_name, &version) && version)
	{
		unsigned long now = GetTickCount() | 1;

		if (custom_edition_version_lookup.looked_at && now - custom_edition_version_lookup.looked_at < 1000 &&
			custom_edition_version_lookup.version == version && !csstrcasecmp(custom_edition_version_lookup.name, map_name))
		{
			if (custom_edition_version_lookup.found)
				strcpy(path, custom_edition_version_lookup.path);
			return custom_edition_version_lookup.found;
		}
		if (strlen(map_name) >= MAP_PATH_SIZE)
			return FALSE;
		custom_edition_version_lookup.found = custom_edition_map_find_version(map_name, version, path);
		strcpy(custom_edition_version_lookup.name, map_name);
		strcpy(custom_edition_version_lookup.path, custom_edition_version_lookup.found ? path : "");
		custom_edition_version_lookup.version = version;
		custom_edition_version_lookup.looked_at = now;
		return custom_edition_version_lookup.found;
	}

	return custom_edition_map_named(map_name, path);
}

static boolean custom_edition_parent_dir(
	char const *file_path,
	char *out_dir)
{
	char const *b;
	char const *f;
	char const *sep;
	size_t len;

	if (!file_path || !file_path[0])
		return FALSE;
	b = strrchr(file_path, '\\');
	f = strrchr(file_path, '/');
	sep = b && f ? (b > f ? b : f) : (b ? b : f);
	if (!sep)
		return FALSE;
	len = (size_t)(sep - file_path) + 1;
	if (len >= MAP_PATH_SIZE)
		return FALSE;
	memcpy(out_dir, file_path, len);
	out_dir[len] = 0;
	return TRUE;
}

static boolean custom_edition_resource_map_path_for_map_mod(
	char const *map_path,
	char const *mod_name,
	enum resource_map_type type,
	char *path)
{
	char const *name = resource_map_type_describe(type);
	char map_dir[MAP_PATH_SIZE];
	char prefixed[128];
	short folder;

	if (mod_name && mod_name[0])
	{
		snprintf(prefixed, sizeof(prefixed), "%s_%s", mod_name, name);
		if (custom_edition_parent_dir(map_path, map_dir) &&
			maps_folder_has(map_dir, prefixed, MAP_FILE_EXTENSION, path))
			return TRUE;
		if (map_path && _strnicmp(map_path, YELO_MAP_DIRECTORY, strlen(YELO_MAP_DIRECTORY)) == 0 &&
			maps_folder_has(YELO_MAP_DIRECTORY, prefixed, MAP_FILE_EXTENSION, path))
			return TRUE;
	}
	if (custom_edition_parent_dir(map_path, map_dir) &&
		maps_folder_has(map_dir, name, MAP_FILE_EXTENSION, path))
		return TRUE;
	if (map_path && _strnicmp(map_path, YELO_MAP_DIRECTORY, strlen(YELO_MAP_DIRECTORY)) == 0 &&
		maps_folder_has(YELO_MAP_DIRECTORY, name, MAP_FILE_EXTENSION, path))
		return TRUE;
	if (maps_folder_has(CUSTOM_EDITION_MAP_DIRECTORY, name, MAP_FILE_EXTENSION, path))
		return TRUE;
	if (maps_folder_has(CUSTOM_EDITION_INSTALL_MAP_DIRECTORY, name, MAP_FILE_EXTENSION, path))
		return TRUE;
	for (folder = 0; folder < NUMBER_OF_MAPS_FOLDERS; folder++)
	{
		if (maps_folder_has(maps_folder(folder), name, MAP_FILE_EXTENSION, path))
			return TRUE;
	}
	if (custom_edition_parent_dir(map_path, map_dir))
		sprintf(path, "%s%s%s", map_dir, name, MAP_FILE_EXTENSION);
	else
		sprintf(path, "%s%s%s", maps_folder(0), name, MAP_FILE_EXTENSION);

	return FALSE;
}

static boolean custom_edition_resource_map_path_for_map(
	char const *map_path,
	enum resource_map_type type,
	char *path)
{
	return custom_edition_resource_map_path_for_map_mod(map_path, NULL, type, path);
}

/* A cache's resource map of `type`, bitmaps.map and so on, in the first maps
folder that has it; the game's when none does, for the message. */
static boolean custom_edition_resource_map_path(
	enum resource_map_type type,
	char *path)
{
	custom_edition_resource_map_path_for_map(custom_edition_cache_globals.map_path, type, path);
	return TRUE;
}

/* the locale resource map custom_edition_locale_open opened */
static struct
{
	boolean open;
	struct custom_edition_file file;
	struct resource_map map;
} custom_edition_locale;

/* a unicode string list tag: its strings' block (count, address and
definition), each element a tag_data of the string's UTF-16 characters
(size, then the address 12 bytes in) */
#define STRING_LIST_HEADER_BYTES 12
#define STRING_LIST_ELEMENT_BYTES 20
#define STRING_LIST_ELEMENT_ADDRESS_OFFSET 12
#define STRING_LIST_MAXIMUM_COUNT 32767

boolean custom_edition_locale_open(
	void)
{
	char path[MAP_PATH_SIZE];
	short folder;

	custom_edition_locale_close();
	for (folder = 0; folder < NUMBER_OF_MAPS_FOLDERS; folder++)
	{
		if (maps_folder_has(maps_folder(folder), resource_map_type_describe(_resource_map_locale), MAP_FILE_EXTENSION, path))
		{
			break;
		}
	}
	if (folder == NUMBER_OF_MAPS_FOLDERS || !custom_edition_file_open(&custom_edition_locale.file, path))
	{
		return FALSE;
	}
	if (resource_map_open(&custom_edition_locale.file.source, _resource_map_locale, &custom_edition_locale.map) !=
		_cache_file_status_ok)
	{
		error(_error_silent, "custom edition: '%s' is not a locale resource map", path);
		custom_edition_file_close(&custom_edition_locale.file);
		return FALSE;
	}
	custom_edition_locale.open = TRUE;

	return TRUE;
}

void custom_edition_locale_close(
	void)
{
	if (custom_edition_locale.open)
	{
		resource_map_close(&custom_edition_locale.map);
		custom_edition_file_close(&custom_edition_locale.file);
		custom_edition_locale.open = FALSE;
	}

	return;
}

struct custom_edition_string_list *custom_edition_locale_strings(
	char const *name)
{
	struct resource_map const *map = &custom_edition_locale.map;
	struct resource_map_item const *item = NULL;
	struct custom_edition_string_list *list = NULL;
	byte *tag;
	int32_t count, index;
	uint32_t address, text_bytes = 0;
	unsigned short *characters;

	for (index = 0; custom_edition_locale.open && index < map->item_count && !item; index++)
	{
		if (!csstrcasecmp(map->items[index].name, name))
		{
			item = &map->items[index];
		}
	}
	if (!item || item->size < STRING_LIST_HEADER_BYTES || !(tag = malloc(item->size)))
	{
		return NULL;
	}
	if (!custom_edition_locale.file.source.read(custom_edition_locale.file.source.context, item->data_offset, item->size, tag))
	{
		goto done;
	}
	/* (the tag's addresses count from its start; every string lies within
	it, so together they are no longer than it) */
	memcpy(&count, tag, sizeof(count));
	memcpy(&address, tag + sizeof(count), sizeof(address));
	if (count <= 0 || count > STRING_LIST_MAXIMUM_COUNT || address > item->size ||
		(uint32_t)count > (item->size - address) / STRING_LIST_ELEMENT_BYTES)
	{
		goto done;
	}
	for (index = 0; index < count; index++)
	{
		byte const *element = tag + address + (uint32_t)index * STRING_LIST_ELEMENT_BYTES;
		int32_t size;
		uint32_t data;

		memcpy(&size, element, sizeof(size));
		memcpy(&data, element + STRING_LIST_ELEMENT_ADDRESS_OFFSET, sizeof(data));
		if (size < 0 || (size & 1) || data > item->size || (uint32_t)size > item->size - data ||
			(uint32_t)size > item->size - text_bytes)
		{
			goto done;
		}
		text_bytes += (uint32_t)size;
	}
	/* one block: the list, its strings' addresses and lengths, then their
	characters, each terminated */
	list = malloc(sizeof(*list) + (size_t)count * (sizeof(*list->strings) + sizeof(*list->lengths)) +
		(size_t)text_bytes + (size_t)count * sizeof(unsigned short));
	if (!list)
	{
		goto done;
	}
	list->count = count;
	list->strings = (unsigned short const **)(list + 1);
	list->lengths = (long *)(list->strings + count);
	characters = (unsigned short *)(list->lengths + count);
	for (index = 0; index < count; index++)
	{
		byte const *element = tag + address + (uint32_t)index * STRING_LIST_ELEMENT_BYTES;
		int32_t size;
		uint32_t data;
		long length;

		memcpy(&size, element, sizeof(size));
		memcpy(&data, element + STRING_LIST_ELEMENT_ADDRESS_OFFSET, sizeof(data));
		memcpy(characters, tag + data, (size_t)size);
		length = size / 2;
		if (!length || characters[length - 1])
		{
			characters[length++] = 0;
		}
		list->strings[index] = characters;
		list->lengths[index] = length;
		characters += length;
	}

done:
	free(tag);

	return list;
}

static void custom_edition_cache_files_close(
	void)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	short type;

	for (type = _resource_map_bitmaps; type < NUMBER_OF_RESOURCE_MAP_TYPES; type++)
	{
		if (globals->resource_maps[type])
		{
			resource_map_close(globals->resource_maps[type]);
			globals->resource_maps[type] = NULL;
		}
		custom_edition_file_close(&globals->resource_files[type]);
	}
	custom_edition_file_close(&globals->map);
	if (globals->extents)
		free(globals->extents);
	globals->extents = NULL;
	globals->extent_count = 0;
	globals->extent_capacity = 0;
	globals->extent_virtual_next = COMBINED_TOKEN_BASE;
	globals->map_path[0] = 0;

	return;
}

/* Converts the loaded map's models for this build from its model data,
which is read for the purpose and let go. */
static boolean custom_edition_cache_models_convert(
	uint8_t *tag_cache,
	struct custom_edition_load_report const *report)
{
	struct custom_edition_file const *map = &custom_edition_cache_globals.map;
	byte *model_data = malloc(report->model_data_bytes + 1);
	boolean success = FALSE;

	if (!model_data)
	{
		error(_error_silent, "custom edition: out of memory for 0x%lX bytes of model data", (unsigned long)report->model_data_bytes);
	}
	else if (!map->source.read(map->source.context, report->model_data_offset, report->model_data_bytes, model_data))
	{
		error(_error_silent, "custom edition: cannot read the model data");
	}
	else
	{
		success = custom_edition_models_convert(
			tag_cache,
			report->tag_data_bytes + report->resource_tag_bytes,
			report,
			model_data);
	}
	/* (the game's free, debug_free, does not take NULL) */
	if (model_data)
		free(model_data);

	return success;
}

/* the Halo PC behaviours this build follows (cache_file_formats.c and
hud_draw.c) */
#define FOLLOWED_BEHAVIOURS ( \
	1U << _custom_edition_behaviour_gearbox_multitexture_blend_modes | \
	1U << _custom_edition_behaviour_invert_detail_after_reflection | \
	1U << _custom_edition_behaviour_hud_number_scale | \
	1U << _custom_edition_behaviour_disable_bitmap_hud_scale_flags | \
	1U << _custom_edition_behaviour_block_multitexture_overlays)

/* logs each Halo PC behaviour the map relies on, and whether this build
follows it */
static void custom_edition_behaviours_log(
	uint32_t behaviours)
{
	short behaviour;

	for (behaviour = 0; behaviour < NUMBER_OF_CUSTOM_EDITION_BEHAVIOURS; behaviour++)
	{
		if (!((behaviours >> behaviour) & 1))
			continue;
		if (behaviour == _custom_edition_behaviour_gearbox_meters ||
			behaviour == _custom_edition_behaviour_old_widescreen_fix)
		{
			error(_error_silent,
				"custom edition: relies on Halo PC's %s (Chimera's map list), partially supported (HUD tint/warning placement)",
				custom_edition_behaviour_name(behaviour));
			continue;
		}
		error(
			_error_silent,
			(FOLLOWED_BEHAVIOURS >> behaviour) & 1 ?
				"custom edition: relies on Halo PC's %s (Chimera's map list), which this build follows" :
				"custom edition: relies on Halo PC's %s (Chimera's map list), which this build does not do yet",
			custom_edition_behaviour_name(behaviour));
	}

	return;
}

static int custom_edition_extent_allocate(
	void *context,
	enum resource_map_type type,
	int is_fallback,
	uint64_t file_offset,
	uint32_t size,
	uint32_t *out_virtual_offset)
{
	struct custom_edition_cache_globals *globals = (struct custom_edition_cache_globals *)context;
	uint32_t idx;

	(void)is_fallback;
	if (!globals || !out_virtual_offset || type <= _resource_map_none || type >= NUMBER_OF_RESOURCE_MAP_TYPES)
		return 0;
	if (globals->extent_count >= 0x10000000U)
		return 0;

	if (globals->extent_count == globals->extent_capacity)
	{
		uint32_t new_cap = globals->extent_capacity ? globals->extent_capacity * 2U : 2048U;
		struct custom_edition_virtual_extent *grown = (struct custom_edition_virtual_extent *)realloc(
			globals->extents, (size_t)new_cap * sizeof(*grown));
		if (!grown)
			return 0;
		globals->extents = grown;
		globals->extent_capacity = new_cap;
	}
	idx = globals->extent_count++;
	globals->extents[idx].file_offset = file_offset;
	globals->extents[idx].size = size;
	globals->extents[idx].resource_type = (uint8_t)type;
	*out_virtual_offset = COMBINED_TOKEN_BASE + idx;
	return 1;
}

struct custom_edition_room_context
{
	uint8_t *tag_cache;
	struct custom_edition_load_report *report;
};

static void *custom_edition_tag_validate_room(
	unsigned long size,
	void *context)
{
	struct custom_edition_room_context *ctx = (struct custom_edition_room_context *)context;
	uint32_t used;
	uint32_t aligned;
	uint32_t limit;

	if (!ctx || !ctx->tag_cache || !ctx->report || size == 0)
		return NULL;
	used = ctx->report->tag_data_bytes + ctx->report->resource_tag_bytes;
	aligned = (used + 3U) & ~3U;
	limit = ctx->report->lowest_structure_bsp_address > CUSTOM_EDITION_TAG_CACHE_ADDRESS ?
		(ctx->report->lowest_structure_bsp_address - CUSTOM_EDITION_TAG_CACHE_ADDRESS) :
		ctx->report->tag_cache_bytes;
	if (limit > ctx->report->tag_cache_bytes)
		limit = ctx->report->tag_cache_bytes;
	if (aligned < used || aligned > limit || size > (unsigned long)(limit - aligned))
		return NULL;

	ctx->report->resource_tag_bytes = aligned + (uint32_t)size - ctx->report->tag_data_bytes;
	return ctx->tag_cache + aligned;
}

/* The tags custom_edition_cache_load loaded and custom_edition_cache_convert
converted, checked as an Xbox map's are before the game reads them
(port/linux/game/tag_validate.c): their pixels and samples in the files of
the combined offset space, and the sounds decoded at load. */
static boolean custom_edition_cache_tags_validate(
	uint8_t *tag_cache,
	struct custom_edition_load_report *report)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	struct tag_validate_file_range ranges[MAXIMUM_TAG_VALIDATE_FILE_RANGES];
	struct custom_edition_room_context room_ctx;
	short range_count = 0;
	boolean ok;

	ranges[range_count].offset = 0;
	ranges[range_count++].size = report->identity.file_length;
	ranges[range_count].offset = COMBINED_DECODED_OFFSET;
	ranges[range_count++].size = custom_edition_sounds_decoded_bytes();
	if (globals->extent_count > 0)
	{
		ranges[range_count].offset = COMBINED_TOKEN_BASE;
		ranges[range_count++].size = COMBINED_OFFSET_LIMIT - COMBINED_TOKEN_BASE;
	}
	room_ctx.tag_cache = tag_cache;
	room_ctx.report = report;
	tag_validate_set_room_proc(custom_edition_tag_validate_room, &room_ctx);
	ok = tag_validate_custom_edition_tags(
		tag_cache,
		(long)(report->tag_data_bytes + report->resource_tag_bytes),
		report->tag_cache_bytes,
		ranges,
		range_count,
		report->identity.name);
	tag_validate_set_room_proc(NULL, NULL);
	if (!ok)
	{
		return FALSE;
	}
	if (tag_validate_corrections())
	{
		error(_error_silent, "custom edition: the map's tags needed %ld corrections (above)",
			tag_validate_corrections());
	}

	return TRUE;
}

/* Makes the tags custom_edition_cache_load loaded into `tag_cache` this
build's: their resource offsets mapped, their bytes converted, then
checked as an Xbox map's tags are; then their bitmaps checked, their
scripts given this build's functions and their models converted, all from
tags the checks passed. */
static boolean custom_edition_cache_tags_convert(
	uint8_t *tag_cache,
	struct custom_edition_load_report *report)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	uint32_t loaded_bytes = report->tag_data_bytes + report->resource_tag_bytes;
	struct custom_edition_conversion_report conversion;
	enum cache_file_status status;
	long regrouped;

	/* (first: what follows selects tags by group, and a protected map's tag
	table has them scrambled; the references to them keep the real ones) */
	regrouped = tag_validate_custom_edition_infer_groups(
		tag_cache,
		(long)loaded_bytes,
		report->tag_cache_bytes,
		report->identity.name);
	if (regrouped)
	{
		error(
			_error_silent,
			"custom edition: %ld tags had their group (scrambled by map protection) taken from the references to them",
			regrouped);
	}

	globals->extent_count = 0;
	globals->extent_virtual_next = COMBINED_TOKEN_BASE;
	mcc_loading_update(MCC_LOADING_TAGS, 1, 2);
	if (!custom_edition_cache_remap_resource_offsets_ex(
		tag_cache,
		loaded_bytes,
		custom_edition_extent_allocate,
		globals))
	{
		error(_error_silent, "custom edition: resource token table exhausted");
		return FALSE;
	}
	/* (before the conversion, which silences sounds this build cannot play) */
	mcc_loading_stage(MCC_LOADING_AUDIO);
	custom_edition_sounds_decode(tag_cache, loaded_bytes, (long)COMBINED_DECODED_OFFSET,
		COMBINED_TOKEN_BASE - COMBINED_DECODED_OFFSET);
	mcc_loading_stage(MCC_LOADING_BITMAPS);
	status = custom_edition_cache_convert(tag_cache, loaded_bytes, report->identity.name, &conversion);
	if (status != _cache_file_status_ok)
	{
		error(
			_error_silent,
			"custom edition: cannot convert '%s': %s",
			custom_edition_cache_tag_name(tag_cache, loaded_bytes, conversion.problem_tag_index),
			cache_file_status_describe(status));
		return FALSE;
	}
	error(
		_error_silent,
		"custom edition: %ld shaders renumbered, %ld transparent chicago extended shaders made transparent chicago shaders, %ld bitmaps prepared",
		(long)conversion.shaders_retyped,
		(long)conversion.chicago_extended_shaders,
		(long)conversion.bitmaps_prepared);
	custom_edition_cache_globals.behaviours = conversion.behaviours;
	custom_edition_behaviours_log(conversion.behaviours);
	if (conversion.shaders_mistyped)
	{
		error(_error_silent, "custom edition: %ld shaders whose type was not their group's were given their group's",
			(long)conversion.shaders_mistyped);
	}
	if (conversion.bitmaps_made_linear)
	{
		error(_error_silent, "custom edition: %ld bitmaps of sides only Halo PC draws are drawn linear (their first level)",
			(long)conversion.bitmaps_made_linear);
	}
	if (conversion.node_links_cut)
	{
		error(_error_silent, "custom edition: %ld model and animation node links that looped or pointed past the nodes were cut",
			(long)conversion.node_links_cut);
	}
	if (conversion.animation_overlays_disabled)
	{
		error(
			_error_silent,
			"custom edition: %ld animation overlays named animations their graphs do not have and were disabled",
			(long)conversion.animation_overlays_disabled);
	}
	if (conversion.sounds_undecodable)
	{
		error(
			_error_silent,
			"custom edition: %ld sounds use a compression this build cannot decode (Custom Edition's Ogg Vorbis) and will not play",
			(long)conversion.sounds_undecodable);
	}
	if (conversion.hud_placements_rescaled)
	{
		error(
			_error_silent,
			"custom edition: %ld HUD elements drawn from Halo PC's double resolution bitmaps were given half their scale",
			(long)conversion.hud_placements_rescaled);
	}
	if (conversion.score_hint_converted)
	{
		error(_error_silent, "custom edition: the multiplayer score hint names the BACK button where Halo PC names a key");
	}

	mcc_loading_stage(MCC_LOADING_VALIDATION);
	if (!custom_edition_cache_tags_validate(tag_cache, report))
		return FALSE;
	loaded_bytes = report->tag_data_bytes + report->resource_tag_bytes;
	return custom_edition_bitmaps_verify(tag_cache, loaded_bytes) &&
		custom_edition_reordered_bitmaps_find(tag_cache, loaded_bytes, custom_edition_cache_globals.behaviours) &&
		custom_edition_scripts_convert(tag_cache, loaded_bytes) &&
		custom_edition_cache_models_convert(tag_cache, report);
}

/* Whether Custom Edition maps may run (game.custom_edition) and the map
`map_name` names is a Custom Edition cache, whose header is then described
in `identity`. */
static boolean custom_edition_cache_identify(
	char const *map_name,
	struct cache_file_identity *identity)
{
	char path[MAP_PATH_SIZE];
	struct custom_edition_file file;
	boolean identified = FALSE;

	if (!halo_custom_edition_tag_cache() ||
		!custom_edition_map_path(map_name, path) ||
		!custom_edition_file_open(&file, path))
	{
		return FALSE;
	}
	if (cache_file_identify(&file.source, identity) == _cache_file_status_ok &&
		identity->format == _cache_file_format_custom_edition_cache)
	{
		identified = TRUE;
	}
	custom_edition_file_close(&file);

	return identified;
}

static void custom_edition_cache_report_log(
	struct custom_edition_load_report const *report)
{
	error(
		_error_silent,
		"custom edition: %ld tags, 0x%lX bytes of tag data and 0x%lX of tags from resource maps (bitmaps %ld, sounds %ld, loc %ld)",
		(long)report->tag_count,
		(unsigned long)report->tag_data_bytes,
		(unsigned long)report->resource_tag_bytes,
		(long)report->resource_tag_counts[_resource_map_bitmaps],
		(long)report->resource_tag_counts[_resource_map_sounds],
		(long)report->resource_tag_counts[_resource_map_locale]);
	error(
		_error_silent,
		"custom edition: %ld structure BSPs (%ld materials), %ld bitmap and %ld sound ranges checked, %ld pointers relocated, checksum %s",
		(long)report->structure_bsp_count,
		(long)report->structure_bsp_materials_checked,
		(long)report->bitmap_data_ranges_checked,
		(long)report->sound_sample_ranges_checked,
		(long)report->relocated_pointer_count,
		TEST_FLAG(report->warnings, _custom_edition_warning_checksum_mismatch_bit) ? "mismatched" : "matched");
	if (report->scenario_regrouped)
		error(_error_silent, "custom edition: the scenario tag had another group (map protection) and was given the scenario's");

	return;
}

/* ---------- public code */

boolean custom_edition_cache_refuse(
	void const *header,
	char const *build,
	char const *path)
{
	struct custom_edition_file file;
	struct cache_file_identity identity;
	enum cache_file_status status = _cache_file_status_read_failed;
	char map_path[MAP_PATH_SIZE];

	if (cache_file_header_format(header) != _cache_file_format_custom_edition_cache)
	{
		return FALSE;
	}
	/* (why the Custom Edition loader passed it by: what its checks found, or
	why it cannot run any when they found nothing. It reaches the Xbox loader
	from the game's own maps folder, by `path`, a file's or a scenario's) */
	snprintf(map_path, sizeof(map_path), "%s%s%s", cache_files_map_directory(), tag_name_strip_path(path),
		MAP_FILE_EXTENSION);
	if (custom_edition_file_open(&file, path) || custom_edition_file_open(&file, map_path))
	{
		status = cache_file_identify(&file.source, &identity);
		custom_edition_file_close(&file);
	}
	error(
		_error_silent,
		"'%.96s' is a Halo Custom Edition cache (build %.31s) this build cannot run: %s (docs/custom_edition_caches.md)",
		path,
		build,
		status != _cache_file_status_ok ? cache_file_status_describe(status) :
		halo_custom_edition_tag_cache() ? "Custom Edition maps are played from the custom_maps folder" :
		custom_edition_unavailable_reason());

	return TRUE;
}

boolean custom_edition_level_name(
	char const *level_name)
{
	return custom_edition_level_split(level_name, NULL) != NULL;
}

boolean custom_edition_map_file_path(
	char const *map_name,
	char *path)
{
	return custom_edition_map_path(map_name, path);
}

boolean custom_edition_map_file_named(
	char const *map_name,
	char *path)
{
	return custom_edition_map_named(map_name, path);
}

boolean custom_edition_map_find_version(
	char const *level_name,
	unsigned long version,
	char *path)
{
	char const *name = NULL;
	char const *preferred_dir = custom_edition_level_split(level_name, &name);
	char pattern[MAP_PATH_SIZE];
	char digits[MAP_SHARE_NAME_DIGITS + 1];
	WIN32_FIND_DATAA data;
	HANDLE find;
	unsigned long found_version;
	boolean found = FALSE;
	short folder;

	if (preferred_dir &&
		maps_folder_has(preferred_dir, name, MAP_FILE_EXTENSION, path) &&
		map_share_map_version(path, &found_version) && found_version == version)
	{
		return TRUE;
	}

	for (folder = 0; folder < NUMBER_OF_MAPS_FOLDERS; folder++)
	{
		if (maps_folder_has(maps_folder(folder), name, MAP_FILE_EXTENSION, path) &&
			map_share_map_version(path, &found_version) && found_version == version)
		{
			return TRUE;
		}
	}
	/* (custom_maps / yelo_maps other versions of the name: the one whose name ends in
	the version's digits, if its hash is that) */
	{
		char const *hash_dir = (preferred_dir && !_stricmp(preferred_dir, YELO_MAP_DIRECTORY)) ?
			YELO_MAP_DIRECTORY : maps_folder(0);
		char const *hash_ext = (preferred_dir && !_stricmp(preferred_dir, YELO_MAP_DIRECTORY)) ?
			YELO_FILE_EXTENSION : MAP_FILE_EXTENSION;
		char const *leaf = tag_name_strip_path(name);
		size_t ext_len = strlen(hash_ext);

		if (strlen(hash_dir) + strlen(leaf) + 1 + MAP_SHARE_NAME_DIGITS + ext_len >= MAP_PATH_SIZE)
			return FALSE;
		sprintf(digits, "%08lx", version);
		sprintf(pattern, "%s%s_*%s", hash_dir, leaf, hash_ext);
		find = FindFirstFileA(pattern, &data);
		if (find == INVALID_HANDLE_VALUE)
			return FALSE;
		do
		{
			char file_name[sizeof(data.cFileName) + 1];
			size_t length;

			memcpy(file_name, data.cFileName, sizeof(data.cFileName));
			file_name[sizeof(data.cFileName)] = 0;
			length = strlen(file_name);
			if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || length <= ext_len)
				continue;
			file_name[length - ext_len] = 0;
			/* (version 1 is also a hash's of digits 00000000: map_share_hash_version) */
			if (!map_share_name_hashed(file_name) || (size_t)map_share_name_base_length(file_name) != strlen(leaf) ||
				_strnicmp(file_name, leaf, strlen(leaf)) || (version != 1 && strcmp(file_name + strlen(leaf) + 1, digits)))
			{
				continue;
			}
			sprintf(path, "%s%s%s", hash_dir, file_name, hash_ext);
			found = map_share_map_version(path, &found_version) && found_version == version;
		} while (!found && FindNextFileA(find, &data));
		CloseHandle(find);
	}

	return found;
}

boolean custom_edition_resource_map_file_path(
	short type,
	char *path)
{
	short folder;

	if (type <= _resource_map_none || type >= NUMBER_OF_RESOURCE_MAP_TYPES)
		return FALSE;
	for (folder = 0; folder < NUMBER_OF_MAPS_FOLDERS; folder++)
	{
		if (maps_folder_has(maps_folder(folder), resource_map_type_describe((enum resource_map_type)type),
			MAP_FILE_EXTENSION, path))
		{
			return TRUE;
		}
	}
	return FALSE;
}

unsigned long custom_edition_map_resource_maps_needed(
	char const *level_name)
{
	char path[MAP_PATH_SIZE];
	struct custom_edition_file file;
	uint32_t types = 0;

	if (custom_edition_map_path(level_name, path) && custom_edition_file_open(&file, path))
	{
		if (cache_file_resource_maps_needed(&file.source, &types) != _cache_file_status_ok)
			types = 0;
		custom_edition_file_close(&file);
	}
	return types;
}

boolean custom_edition_cache_identify_info(
	char const *level_name,
	struct cache_file_identity *identity,
	unsigned long *out_file_bytes)
{
	char path[MAP_PATH_SIZE];
	struct custom_edition_file file;
	boolean identified = FALSE;

	if (out_file_bytes)
		*out_file_bytes = 0;
	if (!halo_custom_edition_tag_cache() ||
		!custom_edition_map_path(level_name, path) ||
		!custom_edition_file_open(&file, path))
	{
		return FALSE;
	}
	if (out_file_bytes)
		*out_file_bytes = (unsigned long)MIN(file.source.size, 0xFFFFFFFFULL);
	if (cache_file_identify(&file.source, identity) == _cache_file_status_ok &&
		identity->format == _cache_file_format_custom_edition_cache)
	{
		identified = TRUE;
	}
	custom_edition_file_close(&file);
	return identified;
}

boolean custom_edition_folder_has_resource(
	char const *folder,
	short resource_type)
{
	char path[MAP_PATH_SIZE];
	char const *name = resource_map_type_describe((enum resource_map_type)resource_type);

	if (!folder || !folder[0] || !name)
		return FALSE;
	return maps_folder_has(folder, name, MAP_FILE_EXTENSION, path);
}

static void count_folder_maps_cb(const char *name, void *context)
{
	long *count = (long *)context;
	size_t len;

	if (!name || !count)
		return;
	if (!_stricmp(name, "ui.map") || !_stricmp(name, "ui.yelo") ||
		!_stricmp(name, "bitmaps.map") || !_stricmp(name, "sounds.map") || !_stricmp(name, "loc.map"))
	{
		return;
	}
	len = strlen(name);
	if ((len > 4 && !_stricmp(name + len - 4, ".map")) ||
		(len > 5 && !_stricmp(name + len - 5, ".yelo")))
	{
		(*count)++;
	}
}

static long count_folder_maps(char const *xbox_dir)
{
	char host_dir[512];
	long count = 0;

	platform_translate_data_path(xbox_dir, host_dir, sizeof(host_dir));
	if (host_dir[0])
		platform_enum_host_files(host_dir, count_folder_maps_cb, &count);
	return count;
}

boolean custom_edition_spv3_ui_present(
	void)
{
	char path[MAP_PATH_SIZE];

	return maps_folder_has(SPV3_MAP_DIRECTORY, "ui", MAP_FILE_EXTENSION, path);
}

boolean custom_edition_spv3_map_present(
	char const *map_name)
{
	char path[MAP_PATH_SIZE];
	char const *bare;

	if (!map_name || !map_name[0])
		return FALSE;
	bare = tag_name_strip_path(map_name);
	return maps_folder_has(SPV3_MAP_DIRECTORY, bare, MAP_FILE_EXTENSION, path);
}

long custom_edition_spv3_map_count(
	void)
{
	return count_folder_maps("d:\\spv3_maps");
}

char const *custom_edition_cache_loaded_path(
	void)
{
	return custom_edition_cache_globals.map.stream ? custom_edition_cache_globals.map_path : NULL;
}

boolean custom_edition_map_file_present(
	char const *map_name)
{
	char path[MAP_PATH_SIZE];

	return custom_edition_map_path(map_name, path);
}

unsigned long custom_edition_map_version(
	char const *level_name)
{
	char path[MAP_PATH_SIZE];
	unsigned long version = 0;

	if (map_share_level_name_version(level_name, &version))
		return version;
	if (!custom_edition_map_path(level_name, path) || !map_share_map_version(path, &version))
		return 0;

	return version;
}

boolean custom_edition_cache_present(
	char const *level_name,
	unsigned long version,
	char *message,
	long message_size)
{
	char const *name = tag_name_strip_path(level_name);
	boolean is_yelo_level;
	char const *folder_label;
	char const *ext_label;

	{
		char const *dir = custom_edition_level_split(level_name, NULL);
		is_yelo_level = (dir != NULL && !strcmp(dir, YELO_MAP_DIRECTORY));
		folder_label = is_yelo_level ? "yelo_maps" : "custom_maps";
		ext_label = is_yelo_level ? ".yelo" : ".map";
	}
	char path[MAP_PATH_SIZE];
	struct custom_edition_file file;
	struct cache_file_identity identity;
	enum cache_file_status status = _cache_file_status_read_failed;
	uint32_t needed = 0;
	short folder;
	short type;

	/* (another version's tags are not the host's: the objects the host sends
	would be other things here) */
	if (version ? !custom_edition_map_find_version(level_name, version, path) :
		!custom_edition_map_path(level_name, path))
	{
		if (version && custom_edition_map_named(level_name, path))
		{
			error(_error_silent, "custom edition: '%s' is another version of the host's map (the host's %08lx)", path,
				version);
			snprintf(message, message_size,
				"Your %.64s%s is a different version from the host's. Copy the host's into %s.",
				name, ext_label, folder_label);
			return FALSE;
		}
		snprintf(message, message_size, "You don't have the map %.*s%s. If you have it, copy it into %s.",
			(int)MIN(64, map_share_name_base_length(name)), name, ext_label, folder_label);
		return FALSE;
	}
	if (!halo_custom_edition_tag_cache())
	{
		error(_error_silent, "custom edition: the map '%s' cannot be played: %s", level_name,
			custom_edition_unavailable_reason());
		snprintf(message, message_size, "The map %.64s can't be played: Custom Edition maps can't run (see debug.txt).",
			name);
		return FALSE;
	}
	if (custom_edition_file_open(&file, path))
	{
		status = cache_file_identify(&file.source, &identity);
		/* (the resource maps the map's tags are read from: those its tag
		index says it holds tags in) */
		if (status == _cache_file_status_ok && identity.format == _cache_file_format_custom_edition_cache &&
			cache_file_resource_maps_needed(&file.source, &needed) != _cache_file_status_ok)
		{
			needed = (1u << _resource_map_bitmaps) | (1u << _resource_map_sounds) | (1u << _resource_map_locale);
		}
		custom_edition_file_close(&file);
	}
	if (status != _cache_file_status_ok || identity.format != _cache_file_format_custom_edition_cache)
	{
		error(_error_silent, "custom edition: '%s' cannot be played: %s", path,
			status != _cache_file_status_ok ? cache_file_status_describe(status) :
			"it is not a Halo Custom Edition cache");
		snprintf(message, message_size, "Your %.64s%s can't be played (debug.txt says why).", name, ext_label);
		return FALSE;
	}
	for (type = _resource_map_bitmaps; type < NUMBER_OF_RESOURCE_MAP_TYPES; type++)
	{
		char const *resource_name = resource_map_type_describe((enum resource_map_type)type);
		char resource_path[MAP_PATH_SIZE];

		if (!(needed & (1u << type)))
			continue;
		if (!custom_edition_resource_map_path_for_map_mod(path, identity.mod_name, (enum resource_map_type)type, resource_path))
		{
			error(_error_silent, "custom edition: the map '%s' needs %s.map, which no maps folder has", level_name,
				resource_name);
			snprintf(message, message_size,
				"The map %.64s needs Custom Edition's %s.map in %s (or custom_maps).",
				name, resource_name, folder_label);
			return FALSE;
		}
	}

	return TRUE;
}

boolean custom_edition_cache_playable(
	char const *level_name)
{
	struct cache_file_identity identity;

	return custom_edition_level_name(level_name) && custom_edition_cache_identify(level_name, &identity);
}

boolean custom_edition_cache_campaign(
	char const *map_name)
{
	struct cache_file_identity identity;

	return custom_edition_cache_identify(map_name, &identity) &&
		identity.scenario_type == _scenario_type_solo;
}

boolean custom_edition_cache_multiplayer(
	char const *map_name)
{
	struct cache_file_identity identity;

	return custom_edition_cache_identify(map_name, &identity) &&
		identity.scenario_type == _scenario_type_multiplayer;
}

struct cache_file_tag_header *custom_edition_cache_tags_load(
	char const *map_name,
	void *header)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	uint8_t *tag_cache = halo_custom_edition_tag_cache();
	struct custom_edition_load_report report;
	struct cache_file_identity identity;
	char path[MAP_PATH_SIZE];
	enum cache_file_status status;
	short type;

	assert(!globals->tags_loaded);
	if (!tag_cache)
	{
		error(_error_silent, "custom edition: cannot load the map '%s': %s", map_name,
			custom_edition_unavailable_reason());
		return NULL;
	}
	if (!custom_edition_map_path(map_name, path) || !custom_edition_file_open(&globals->map, path))
	{
		error(_error_silent, "custom edition: cannot open the map '%s' (it is looked for in the custom_maps folder)",
			map_name);
		return NULL;
	}
	strcpy(globals->map_path, path);
	status = cache_file_identify(&globals->map.source, &identity);
	if (status != _cache_file_status_ok ||
		identity.format != _cache_file_format_custom_edition_cache ||
		identity.file_size > COMBINED_DECODED_OFFSET ||
		!globals->map.source.read(globals->map.source.context, 0, CACHE_FILE_HEADER_BYTES, header))
	{
		error(_error_silent, "custom edition: '%s' is not a loadable cache (%s)", path, cache_file_status_describe(status));
		custom_edition_cache_files_close();
		return NULL;
	}
	{
		size_t plen = strlen(path);
		boolean is_yelo_ext = (plen > 5 && !_stricmp(path + plen - 5, YELO_FILE_EXTENSION));
		boolean is_spv3_dir = (_strnicmp(path, SPV3_MAP_DIRECTORY, strlen(SPV3_MAP_DIRECTORY)) == 0);
		unsigned long cap = halo_custom_edition_tag_cache_capacity();
		unsigned long commit_bytes = ((identity.opensauce_flags & 1U) || is_yelo_ext) ? cap : STOCK_CUSTOM_EDITION_TAG_CACHE_BYTES;

		globals->is_spv3 = (identity.opensauce_flags != 0U) || is_yelo_ext || is_spv3_dir;
		if (!commit_bytes || commit_bytes > cap || commit_bytes > CUSTOM_EDITION_TAG_CACHE_BYTES)
		{
			error(_error_silent, "custom edition: tag cache capacity %lu too small for '%s'",
				(unsigned long)cap, path);
			globals->is_spv3 = FALSE;
			custom_edition_cache_files_close();
			return NULL;
		}
		globals->tag_cache_bytes = (uint32_t)commit_bytes;
	}
	/* (the length the loader went by: the whole file's where Invader left 0) */
	{
		uint32_t file_length = identity.file_length;

		memcpy((byte *)header + CACHE_FILE_HEADER_FILE_LENGTH_OFFSET, &file_length, sizeof(file_length));
	}
	error(_error_silent, "custom edition: loading '%s' (build %s)", path, identity.build);

	mcc_loading_update(MCC_LOADING_RESOURCES, 1, 2);
	for (type = _resource_map_bitmaps; type < NUMBER_OF_RESOURCE_MAP_TYPES; type++)
	{
		char resource_path[MAP_PATH_SIZE];

		if (!custom_edition_resource_map_path_for_map_mod(path, identity.mod_name, (enum resource_map_type)type, resource_path) ||
			!custom_edition_file_open(&globals->resource_files[type], resource_path))
		{
			error(_error_silent, "custom edition: no resource map '%s'", resource_path);
			continue;
		}
		status = resource_map_open(
			&globals->resource_files[type].source,
			(enum resource_map_type)type,
			&globals->resource_map_storage[type]);
		if (status != _cache_file_status_ok)
		{
			error(_error_silent, "custom edition: resource map '%s': %s", resource_path, cache_file_status_describe(status));
			continue;
		}
		globals->resource_maps[type] = &globals->resource_map_storage[type];
	}

	mcc_loading_stage(MCC_LOADING_TAGS);
	status = custom_edition_cache_load_ex(
		&globals->map.source,
		globals->resource_maps,
		NULL,
		tag_cache,
		globals->tag_cache_bytes,
		&report);
	if (status != _cache_file_status_ok)
	{
		error(
			_error_silent,
			"custom edition: cannot load '%s': %s (tag %ld, 0x%08lX)",
			path,
			cache_file_status_describe(status),
			(long)report.problem_tag_index,
			(unsigned long)report.problem_location);
		globals->is_spv3 = FALSE;
		custom_edition_cache_files_close();
		return NULL;
	}
	custom_edition_cache_report_log(&report);
	opensauce_map_on_load(tag_cache, report.tag_data_bytes + report.resource_tag_bytes);
	if (!custom_edition_cache_tags_convert(tag_cache, &report))
	{
		error(_error_silent, "custom edition: cannot run '%s'", path);
		globals->is_spv3 = FALSE;
		opensauce_map_on_load(NULL, 0);
		custom_edition_sounds_dispose();
		custom_edition_models_dispose();
		custom_edition_bitmaps_dispose();
		custom_edition_cache_files_close();
		return NULL;
	}
	globals->tag_cache = tag_cache;
	globals->loaded_bytes = report.tag_data_bytes + report.resource_tag_bytes;
	globals->tag_cache_bytes = report.tag_cache_bytes;
	globals->file_length = report.identity.file_length;
	globals->tags_loaded = TRUE;

	return (struct cache_file_tag_header *)tag_cache;
}

boolean custom_edition_cache_stock_tag(
	long tag_index)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;

	return globals->tags_loaded && tag_index != NONE &&
		custom_edition_cache_tag_in_resource_map(globals->tag_cache, globals->loaded_bytes,
			(int32_t)DATUM_INDEX_TO_ABSOLUTE_INDEX(tag_index));
}

boolean custom_edition_structure_bsp_reference_valid(
	struct scenario_structure_bsp_reference const *reference)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	unsigned long address = (unsigned long)reference->base_address;
	unsigned long top = CUSTOM_EDITION_TAG_CACHE_ADDRESS + globals->tag_cache_bytes;

	/* (in the map's cache data, read to the top of its tag cache, above its
	tags, as its loader found them) */
	if (!globals->tags_loaded ||
		reference->file_offset < CACHE_FILE_HEADER_BYTES ||
		reference->file_size < 0x18 ||
		(unsigned long)reference->file_offset > globals->file_length ||
		(unsigned long)reference->file_size > globals->file_length - (unsigned long)reference->file_offset ||
		address < CUSTOM_EDITION_TAG_CACHE_ADDRESS + globals->loaded_bytes ||
		address > top ||
		(unsigned long)reference->file_size > top - address)
	{
		error(_error_silent, "custom edition: a structure bsp's %08lx bytes at %08lx would load to %08lx, outside its tag cache",
			(unsigned long)reference->file_size, (unsigned long)reference->file_offset, address);
		return FALSE;
	}

	return TRUE;
}

boolean custom_edition_cache_tags_loaded(
	void)
{
	return custom_edition_cache_globals.tags_loaded;
}

boolean custom_edition_cache_spv3_loaded(
	void)
{
	return custom_edition_cache_globals.tags_loaded &&
		custom_edition_cache_globals.is_spv3;
}

boolean custom_edition_cache_relies_on(
	short behaviour)
{
	return custom_edition_cache_globals.tags_loaded &&
		behaviour >= 0 && behaviour < NUMBER_OF_CUSTOM_EDITION_BEHAVIOURS &&
		((custom_edition_cache_globals.behaviours >> behaviour) & 1);
}

void custom_edition_cache_tags_unload(
	void)
{
	extern void xgpu_spv3_texture_reset(void);

	/* the structure BSP goes first, as scenario_structure_bsp_unload would
	have released it */
	custom_edition_structure_bsp_unload();
	xgpu_spv3_texture_reset();
	opensauce_map_dispose();
	custom_edition_sounds_dispose();
	custom_edition_models_dispose();
	custom_edition_bitmaps_dispose();
	custom_edition_cache_files_close();
	custom_edition_cache_globals.tags_loaded = FALSE;
	custom_edition_cache_globals.is_spv3 = FALSE;
	custom_edition_cache_globals.behaviours = 0;
	custom_edition_cache_globals.tag_cache = NULL;
	custom_edition_cache_globals.loaded_bytes = 0;

	return;
}

struct resource_map const *custom_edition_cache_bitmap_resources(void)
{
	return custom_edition_cache_tags_loaded() ?
		custom_edition_cache_globals.resource_maps[_resource_map_bitmaps] : NULL;
}

static struct custom_edition_virtual_extent const *custom_edition_extent_find(
	struct custom_edition_cache_globals const *globals,
	uint32_t virtual_offset)
{
	uint32_t idx;

	if (virtual_offset < COMBINED_TOKEN_BASE)
		return NULL;
	idx = virtual_offset - COMBINED_TOKEN_BASE;
	return idx < globals->extent_count ? &globals->extents[idx] : NULL;
}

void custom_edition_cache_read(
	long tag_index,
	long offset,
	long size,
	void *buffer)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	struct custom_edition_file *file;
	uint64_t file_offset;
	long read_bytes;
	boolean read;

	if ((unsigned long)offset >= COMBINED_TOKEN_BASE)
	{
		struct custom_edition_virtual_extent const *ext =
			custom_edition_extent_find(globals, (uint32_t)offset);
		if (!ext || size < 0 || (uint32_t)size > ext->size)
		{
			error(_error_silent, "custom edition: resource token miss at 0x%08lX (0x%lX bytes)",
				(unsigned long)offset, (unsigned long)size);
			if (size > 0)
				csmemset(buffer, 0, size);
			return;
		}
		file = &globals->resource_files[ext->resource_type];
		file_offset = ext->file_offset;
	}
	else if ((unsigned long)offset >= COMBINED_DECODED_OFFSET)
	{
		if (!custom_edition_sounds_read((long)((unsigned long)offset - COMBINED_DECODED_OFFSET), size, buffer))
			csmemset(buffer, 0, size);
		return;
	}
	else
	{
		file = &globals->map;
		file_offset = (uint64_t)(unsigned long)offset;
	}

	/* the game reads its map from its main thread only (scenario and
	structure BSP loading, the texture and sound caches), so the streams and
	the staging buffer need no lock */
	read = file->stream && size >= 0;
	for (read_bytes = 0; read && read_bytes < size; read_bytes += READ_STAGING_BYTES)
	{
		long chunk_bytes = MIN(size - read_bytes, READ_STAGING_BYTES);

		read = file->source.read(file->source.context, file_offset + (uint64_t)read_bytes, (uint32_t)chunk_bytes, globals->read_staging);
		if (read)
		{
			csmemcpy((byte *)buffer + read_bytes, globals->read_staging, chunk_bytes);
		}
	}
	if (!read)
	{
		/* the loader checked every range the tags give, so this is an I/O
		failure: the reader gets zeros rather than whatever was there */
		error(_error_silent, "custom edition: cannot read 0x%lX bytes at 0x%08lX", (unsigned long)size, (unsigned long)offset);
		if (size > 0)
		{
			csmemset(buffer, 0, size);
		}
	}
	else if (tag_index != NONE)
	{
		custom_edition_bitmap_pixels_arrived(globals->tag_cache, globals->loaded_bytes, tag_index, offset, buffer);
	}

	return;
}

boolean custom_edition_cache_read_raw(
	long offset,
	long size,
	void *buffer)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	struct custom_edition_file *file;
	uint64_t file_offset;

	if (!globals->tags_loaded || !buffer || size < 0)
		return FALSE;

	if ((unsigned long)offset >= COMBINED_TOKEN_BASE)
	{
		struct custom_edition_virtual_extent const *ext =
			custom_edition_extent_find(globals, (uint32_t)offset);

		if (!ext || (uint32_t)size > ext->size)
			return FALSE;
		file = &globals->resource_files[ext->resource_type];
		file_offset = ext->file_offset;
	}
	else if ((unsigned long)offset >= COMBINED_DECODED_OFFSET)
	{
		return FALSE;
	}
	else
	{
		file = &globals->map;
		file_offset = (uint64_t)(unsigned long)offset;
	}

	if (!file->stream)
		return FALSE;
	if (size == 0)
		return TRUE;

	return file->source.read(file->source.context, file_offset, (uint32_t)size, buffer) != 0;
}
