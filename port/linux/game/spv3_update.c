/*
SPV3_UPDATE.C

SPV3.4's update list against the maps in spv34_maps (spv3_update.h).

The list is SPV3.4's news.json (github.com/Masterz1337/SPV3.4, its
UPDATES.md): every file of the release by its path, size and SHA-256,
alone ("files") or in a package ("packages"). Only the maps are looked at
here: maps/<name>.yelo and maps' bitmaps.map, sounds.map and loc.map, which
spv34_maps holds at its top (the web launcher's spv34-update-worker.js and
spv3_extractor.c put them there).

A map's SHA-256 is known, best first, from:

- spv34_files.json beside the maps (the web launcher's record: its copy in
  a browser, a console's card it copied to, or a spv34_maps zip it made),
  where the file is still the size it names;
- spv34_verified.txt, this file's own record of the hashes it worked out
  ("SHA256 SIZE NAME" lines), where the file is still that size;
- or the file itself, read a few MB a frame at the menus (once: the result
  goes in spv34_verified.txt).

A map of another size than the list's is not the list's, with nothing read.
The file is read as the game reads it (CreateFile: a packed map's map).
*/

#include "cseries.h"

#include "custom_edition_cache.h"
#include "spv3_update.h"
#include "../src/community_net.h"
#include "../src/server_json.h"
#include "../src/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xtl.h>

extern void platform_log(char const *format, ...);
unsigned long system_milliseconds(void);

#define SPV3_UPDATE_NEWS_URL "https://raw.githubusercontent.com/Masterz1337/SPV3.4/main/news.json"
#define SPV3_UPDATE_FOLDER "d:\\spv34_maps\\"
#define SPV3_UPDATE_RECORD SPV3_UPDATE_FOLDER "spv34_files.json"
#define SPV3_UPDATE_VERIFIED SPV3_UPDATE_FOLDER "spv34_verified.txt"

enum
{
	/* the most of the list read (it is some 40 KB) */
	SPV3_UPDATE_NEWS_MAXIMUM = 2 * 1024 * 1024,
	SPV3_UPDATE_NEWS_TOKENS = 131072,
	/* the most of the web launcher's record read */
	SPV3_UPDATE_RECORD_MAXIMUM = 512 * 1024,
	SPV3_UPDATE_MAXIMUM_MAPS = 256,
	SPV3_UPDATE_NAME_SIZE = 64,
	/* a map read a frame at most this much, in reads of the chunk's size */
	SPV3_UPDATE_BYTES_PER_FRAME = 4 * 1024 * 1024,
	SPV3_UPDATE_CHUNK = 256 * 1024,
	/* a list that could not be read asked again after this */
	SPV3_UPDATE_RETRY_MILLISECONDS = 5 * 60 * 1000,
};

enum
{
	/* nothing asked yet (no SPV3 here, or not at the menus yet) */
	_spv3_update_idle,
	_spv3_update_asking,
	_spv3_update_comparing,
	_spv3_update_done,
	/* the list could not be read: online play is not held back for it */
	_spv3_update_unreadable,
};

enum
{
	_map_unknown,
	_map_missing,
	_map_same,
	_map_different,
};

struct spv3_update_map
{
	char name[SPV3_UPDATE_NAME_SIZE];
	unsigned long long size;
	char sha256[65];
	short state;
};

static struct
{
	short state;
	int ticket;
	char *answer;
	unsigned long asked_at;
	struct spv3_update_map maps[SPV3_UPDATE_MAXIMUM_MAPS];
	short count;
	/* the next map to look at, and the one being read */
	short next;
	short reading;
	HANDLE file;
	unsigned long long read;
	struct sha256 hash;
	char *chunk;
	/* the files' own record (spv34_verified.txt) gained a line */
	boolean verified_changed;
} spv3_update = { _spv3_update_idle, 0, NULL, 0, { { { 0 } } }, 0, 0, NONE, INVALID_HANDLE_VALUE, 0, { { 0 } }, NULL,
	FALSE };

/* ---------- small things */

static void hex_of(unsigned char const digest[32], char text[65])
{
	static char const digits[] = "0123456789abcdef";
	int index;

	for (index = 0; index < 32; index++)
	{
		text[index * 2] = digits[digest[index] >> 4];
		text[index * 2 + 1] = digits[digest[index] & 15];
	}
	text[64] = 0;
}

static void lower_text(char *text)
{
	for (; *text; text++)
	{
		if (*text >= 'A' && *text <= 'Z')
			*text += 'a' - 'A';
	}
}

static boolean ends_with(char const *text, char const *suffix)
{
	size_t length = strlen(text);
	size_t suffix_length = strlen(suffix);

	return length >= suffix_length && !strcmp(text + length - suffix_length, suffix);
}

/* the place in spv34_maps of one of the list's paths, when it is a map (in
lower case), else FALSE */
static boolean map_name_of(char const *path, char name[SPV3_UPDATE_NAME_SIZE])
{
	char lower[256];
	char const *leaf;

	if (strlen(path) >= sizeof(lower))
		return FALSE;
	strcpy(lower, path);
	lower_text(lower);
	{
		char *slash;

		for (slash = lower; *slash; slash++)
		{
			if (*slash == '\\')
				*slash = '/';
		}
	}
	if (strncmp(lower, "maps/", 5))
		return FALSE;
	leaf = lower + 5;
	if (!leaf[0] || strchr(leaf, '/') || strlen(leaf) >= SPV3_UPDATE_NAME_SIZE)
		return FALSE;
	if (!ends_with(leaf, ".yelo") && strcmp(leaf, "bitmaps.map") && strcmp(leaf, "sounds.map") &&
		strcmp(leaf, "loc.map"))
	{
		return FALSE;
	}
	strcpy(name, leaf);
	return TRUE;
}

static struct spv3_update_map *map_named(char const *name)
{
	short index;

	for (index = 0; index < spv3_update.count; index++)
	{
		if (!strcmp(spv3_update.maps[index].name, name))
			return &spv3_update.maps[index];
	}
	return NULL;
}

/* the size of the map as the game reads it; FALSE when it is not here */
static boolean map_file_size(char const *name, unsigned long long *size)
{
	char path[256];
	HANDLE file;
	DWORD high = 0;
	DWORD low;

	snprintf(path, sizeof(path), "%s%s", SPV3_UPDATE_FOLDER, name);
	file = CreateFileA(path, GENERIC_READ, 1, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	low = GetFileSize(file, &high);
	CloseHandle(file);
	if (low == INVALID_FILE_SIZE && high == 0)
		return FALSE;
	*size = ((unsigned long long)high << 32) | low;
	return TRUE;
}

/* ---------- the list */

static void add_entry(struct server_json_document const *document, int entry)
{
	char path[256];
	char sha256[80];
	char name[SPV3_UPDATE_NAME_SIZE];
	double size;
	struct spv3_update_map *map;
	int token;

	token = server_json_member(document, entry, "path");
	if (token < 0 || !server_json_get_string(document, token, path, sizeof(path)) || !map_name_of(path, name))
		return;
	token = server_json_member(document, entry, "sha256");
	if (token < 0 || !server_json_get_string(document, token, sha256, sizeof(sha256)) || strlen(sha256) != 64)
		return;
	token = server_json_member(document, entry, "size");
	if (token < 0 || !server_json_get_number(document, token, &size) || size < 0)
		return;
	/* (one named twice: where it is named first, as the web launcher takes it) */
	if (map_named(name) || spv3_update.count >= SPV3_UPDATE_MAXIMUM_MAPS)
		return;
	map = &spv3_update.maps[spv3_update.count++];
	strcpy(map->name, name);
	lower_text(sha256);
	strcpy(map->sha256, sha256);
	map->size = (unsigned long long)size;
	map->state = _map_unknown;
}

static void add_entries(struct server_json_document const *document, int array)
{
	int index;
	int entry;

	if (array < 0 || document->tokens[array].type != _server_json_array)
		return;
	for (index = 0; (entry = server_json_element(document, array, index)) >= 0; index++)
	{
		if (document->tokens[entry].type == _server_json_object)
			add_entry(document, entry);
	}
}

static boolean read_news(char const *text)
{
	struct server_json_document document;
	int packages;
	int index;
	int package;

	spv3_update.count = 0;
	if (!server_json_parse_tokens(&document, text, (int)strlen(text), 16, SPV3_UPDATE_NEWS_TOKENS))
		return FALSE;
	if (document.count && document.tokens[0].type == _server_json_object)
	{
		add_entries(&document, server_json_member(&document, 0, "files"));
		packages = server_json_member(&document, 0, "packages");
		if (packages >= 0 && document.tokens[packages].type == _server_json_array)
		{
			for (index = 0; (package = server_json_element(&document, packages, index)) >= 0; index++)
			{
				if (document.tokens[package].type == _server_json_object)
					add_entries(&document, server_json_member(&document, package, "files"));
			}
		}
	}
	server_json_document_free(&document);
	return spv3_update.count > 0;
}

/* ---------- what is known of the files here */

/* spv34_files.json: { "files": { NAME: { size, stored, sha256 } } } */
static void read_record(void)
{
	char *text;
	FILE *file = fopen(SPV3_UPDATE_RECORD, "rb");
	long length;
	struct server_json_document document;
	int files;
	short index;

	if (!file)
		return;
	text = malloc(SPV3_UPDATE_RECORD_MAXIMUM + 1);
	length = text ? (long)fread(text, 1, SPV3_UPDATE_RECORD_MAXIMUM, file) : 0;
	fclose(file);
	if (!text)
		return;
	text[length] = 0;
	if (server_json_parse_tokens(&document, text, (int)length, 8, SPV3_UPDATE_NEWS_TOKENS))
	{
		files = document.count && document.tokens[0].type == _server_json_object ?
			server_json_member(&document, 0, "files") : -1;
		for (index = 0; files >= 0 && document.tokens[files].type == _server_json_object && index < spv3_update.count;
			index++)
		{
			struct spv3_update_map *map = &spv3_update.maps[index];
			int entry;
			int token;
			char sha256[80];
			double size = -1;
			double stored = -1;
			unsigned long long here;

			if (map->state != _map_unknown)
				continue;
			/* (its names as the release has them: ui.yelo, not UI.yelo, but
			compared in lower case) */
			entry = -1;
			{
				int member = files + 1;
				int member_index;

				for (member_index = 0; member_index < document.tokens[files].size; member_index++)
				{
					char key[SPV3_UPDATE_NAME_SIZE];

					if (server_json_get_string(&document, member, key, sizeof(key)))
					{
						lower_text(key);
						if (!strcmp(key, map->name))
						{
							entry = member + 1;
							break;
						}
					}
					member = server_json_skip(&document, member + 1);
				}
			}
			if (entry < 0 || document.tokens[entry].type != _server_json_object)
				continue;
			token = server_json_member(&document, entry, "sha256");
			if (token < 0 || !server_json_get_string(&document, token, sha256, sizeof(sha256)) || strlen(sha256) != 64)
				continue;
			token = server_json_member(&document, entry, "size");
			if (token >= 0)
				server_json_get_number(&document, token, &size);
			token = server_json_member(&document, entry, "stored");
			if (token >= 0)
				server_json_get_number(&document, token, &stored);
			/* (a record of a file since replaced is no record of it) */
			if (!map_file_size(map->name, &here) ||
				(here != (unsigned long long)size && here != (unsigned long long)stored))
			{
				continue;
			}
			lower_text(sha256);
			map->state = (unsigned long long)size == map->size && !strcmp(sha256, map->sha256) ? _map_same : _map_different;
		}
		server_json_document_free(&document);
	}
	free(text);
}

/* spv34_verified.txt: "SHA256 SIZE NAME" lines */
static void read_verified(void)
{
	FILE *file = fopen(SPV3_UPDATE_VERIFIED, "rb");
	char line[256];

	if (!file)
		return;
	while (fgets(line, sizeof(line), file))
	{
		char sha256[65];
		unsigned long long size;
		char name[SPV3_UPDATE_NAME_SIZE];
		struct spv3_update_map *map;
		unsigned long long here;

		if (sscanf(line, "%64s %llu %63s", sha256, &size, name) != 3)
			continue;
		lower_text(name);
		map = map_named(name);
		if (!map || map->state != _map_unknown || size != map->size)
			continue;
		if (!map_file_size(map->name, &here) || here != size)
			continue;
		map->state = !strcmp(sha256, map->sha256) ? _map_same : _map_different;
	}
	fclose(file);
}

static void write_verified(void)
{
	FILE *file = fopen(SPV3_UPDATE_VERIFIED, "wb");
	short index;

	if (!file)
		return;
	/* (only the maps found to be the list's: another's hash is not kept) */
	for (index = 0; index < spv3_update.count; index++)
	{
		struct spv3_update_map const *map = &spv3_update.maps[index];

		if (map->state == _map_same)
			fprintf(file, "%s %llu %s\n", map->sha256, map->size, map->name);
	}
	fclose(file);
}

/* the maps whose size alone tells, or which are not here */
static void compare_sizes(void)
{
	short index;

	for (index = 0; index < spv3_update.count; index++)
	{
		struct spv3_update_map *map = &spv3_update.maps[index];
		unsigned long long here;

		if (map->state != _map_unknown)
			continue;
		if (!map_file_size(map->name, &here))
			map->state = _map_missing;
		else if (here != map->size)
			map->state = _map_different;
	}
}

/* ---------- the maps read */

static void stop_reading(void)
{
	if (spv3_update.file != INVALID_HANDLE_VALUE)
		CloseHandle(spv3_update.file);
	spv3_update.file = INVALID_HANDLE_VALUE;
	spv3_update.reading = NONE;
}

/* reads up to a frame's bytes of the maps still unknown; TRUE once none is */
static boolean read_some(void)
{
	unsigned long budget = SPV3_UPDATE_BYTES_PER_FRAME;

	if (!spv3_update.chunk && !(spv3_update.chunk = malloc(SPV3_UPDATE_CHUNK)))
		return FALSE;
	while (budget > 0)
	{
		struct spv3_update_map *map;
		DWORD got = 0;

		if (spv3_update.reading == NONE)
		{
			char path[256];

			while (spv3_update.next < spv3_update.count && spv3_update.maps[spv3_update.next].state != _map_unknown)
				spv3_update.next++;
			if (spv3_update.next >= spv3_update.count)
				return TRUE;
			map = &spv3_update.maps[spv3_update.next];
			snprintf(path, sizeof(path), "%s%s", SPV3_UPDATE_FOLDER, map->name);
			spv3_update.file = CreateFileA(path, GENERIC_READ, 1, NULL, OPEN_EXISTING,
				FILE_ATTRIBUTE_NORMAL, NULL);
			if (spv3_update.file == INVALID_HANDLE_VALUE)
			{
				map->state = _map_missing;
				continue;
			}
			spv3_update.reading = spv3_update.next;
			spv3_update.read = 0;
			sha256_begin(&spv3_update.hash);
		}
		map = &spv3_update.maps[spv3_update.reading];
		if (!ReadFile(spv3_update.file, spv3_update.chunk, SPV3_UPDATE_CHUNK, &got, NULL))
			got = 0;
		if (got)
		{
			sha256_add(&spv3_update.hash, spv3_update.chunk, (int)got);
			spv3_update.read += got;
			budget = got >= budget ? 0 : budget - got;
		}
		if (!got || spv3_update.read >= map->size)
		{
			unsigned char digest[32];
			char text[65];

			sha256_end(&spv3_update.hash, digest);
			hex_of(digest, text);
			map->state = spv3_update.read == map->size && !strcmp(text, map->sha256) ? _map_same : _map_different;
			if (map->state == _map_same)
				spv3_update.verified_changed = TRUE;
			stop_reading();
		}
	}
	return FALSE;
}

static void finish(void)
{
	short index;
	short different = 0;
	short missing = 0;

	free(spv3_update.chunk);
	spv3_update.chunk = NULL;
	if (spv3_update.verified_changed)
		write_verified();
	spv3_update.verified_changed = FALSE;
	for (index = 0; index < spv3_update.count; index++)
	{
		if (spv3_update.maps[index].state == _map_different)
		{
			different++;
			platform_log("spv3 update: %s is not the newest", spv3_update.maps[index].name);
		}
		else if (spv3_update.maps[index].state == _map_missing)
		{
			missing++;
		}
	}
	platform_log("spv3 update: %d of the list's %d maps differ here, %d are not here", different, spv3_update.count,
		missing);
	spv3_update.state = _spv3_update_done;
}

/* ---------- each frame */

void spv3_update_poll(boolean main_menu)
{
	int status = 0;
	int result;

	switch (spv3_update.state)
	{
	case _spv3_update_unreadable:
		if (system_milliseconds() - spv3_update.asked_at < SPV3_UPDATE_RETRY_MILLISECONDS)
			return;
		/* (fall through: asked again) */
	case _spv3_update_idle:
		if (!main_menu || !custom_edition_spv3_ui_present())
			return;
		spv3_update.answer = malloc(SPV3_UPDATE_NEWS_MAXIMUM);
		spv3_update.ticket = spv3_update.answer ?
			community_net_get(SPV3_UPDATE_NEWS_URL, NULL, SPV3_UPDATE_NEWS_MAXIMUM) : 0;
		spv3_update.asked_at = system_milliseconds();
		if (!spv3_update.ticket)
		{
			free(spv3_update.answer);
			spv3_update.answer = NULL;
			spv3_update.state = _spv3_update_unreadable;
			return;
		}
		spv3_update.state = _spv3_update_asking;
		return;
	case _spv3_update_asking:
		result = community_net_poll(spv3_update.ticket, &status, spv3_update.answer, SPV3_UPDATE_NEWS_MAXIMUM);
		if (result == _community_net_waiting)
			return;
		spv3_update.ticket = 0;
		if (result == _community_net_answered && status == 200 && read_news(spv3_update.answer))
		{
			read_record();
			read_verified();
			compare_sizes();
			spv3_update.next = 0;
			spv3_update.state = _spv3_update_comparing;
		}
		else
		{
			platform_log("spv3 update: the list could not be read (%s %d)",
				result == _community_net_answered ? "HTTP" : "no answer", status);
			spv3_update.state = _spv3_update_unreadable;
		}
		free(spv3_update.answer);
		spv3_update.answer = NULL;
		return;
	case _spv3_update_comparing:
		/* (at the menus only: nothing read during a game) */
		if (main_menu && read_some())
			finish();
		return;
	default:
		return;
	}
}

boolean spv3_update_online_allowed(char *why, int size)
{
	short index;
	short different = 0;
	short known = 0;

	if (why && size > 0)
		why[0] = 0;
	switch (spv3_update.state)
	{
	case _spv3_update_idle:
	case _spv3_update_asking:
		if (why)
			snprintf(why, size, "SPV3.4's update list is still being read. Try again in a moment.");
		return FALSE;
	case _spv3_update_comparing:
		for (index = 0; index < spv3_update.count; index++)
		{
			if (spv3_update.maps[index].state != _map_unknown)
				known++;
		}
		if (why)
		{
			snprintf(why, size, "Your SPV3.4 maps are still being checked against SPV3.4's update list (%d%%). "
				"Try again in a moment.", spv3_update.count ? 100 * known / spv3_update.count : 0);
		}
		return FALSE;
	case _spv3_update_unreadable:
		/* (offline, or GitHub down: nothing to compare with) */
		return TRUE;
	default:
		break;
	}
	for (index = 0; index < spv3_update.count; index++)
	{
		if (spv3_update.maps[index].state == _map_different)
			different++;
	}
	if (!different)
		return TRUE;
	if (why)
	{
		snprintf(why, size, "%d of your SPV3.4 maps %s not the newest. Online play needs SPV3.4's latest files: "
			"update SPV3.4 (the web launcher's SPV3.4 page makes an updated spv34_maps), then try again.",
			different, different == 1 ? "is" : "are");
	}
	return FALSE;
}
