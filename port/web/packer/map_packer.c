/*
MAP_PACKER.C

The launcher page's packer: a map's bytes into a file packed with zstd, as
the phones' and consoles' hosts pack one (port/android/host/packed_map.c,
docs/packed_maps.md), which every host and the web game
(port/web/src/web_packed_maps.c) read. Built alone into map-packer.js
(tools/web_build.py), which the page's workers load
(port/web/site/spv3-worker.js): one map at a time in each.

The page fills packer_input's frame and gives it to packer_frame, whose
packed bytes are then at packer_output; packer_finish leaves the seek table
there after the last. The CRC-32 of the map and of the packed file are
worked out on the way: the first checks the player's zip, the second goes in
the zips the page makes for a console.
*/

#include <emscripten.h>
#include <stdint.h>
#include <stdlib.h>

#include "../../android/host/packed_map.h"
#include "../../third_party/zlib/zlib.h"

static struct packed_map_writer writer;
static unsigned char input[PACKED_MAP_FRAME_SIZE];
static const unsigned char *output;
static uint32_t map_crc, packed_crc;

static size_t give(const unsigned char *bytes, size_t count)
{
	output = bytes;
	packed_crc = (uint32_t)crc32(packed_crc, bytes, (uInt)count);
	return count;
}

/* a new map: 1, or 0 without the memory */
EMSCRIPTEN_KEEPALIVE int packer_start(int level)
{
	packed_map_writer_close(&writer);
	map_crc = packed_crc = 0;
	output = NULL;
	return packed_map_writer_open(&writer, level);
}

EMSCRIPTEN_KEEPALIVE unsigned char *packer_input(void)
{
	return input;
}

EMSCRIPTEN_KEEPALIVE int packer_input_size(void)
{
	return (int)sizeof(input);
}

/* the input's first `count` bytes, the map's next: their packed size */
EMSCRIPTEN_KEEPALIVE size_t packer_frame(size_t count)
{
	size_t packed;

	map_crc = (uint32_t)crc32(map_crc, input, (uInt)count);
	packed = packed_map_writer_frame(&writer, input, count);
	return packed ? give(writer.out, packed) : 0;
}

/* the seek table: its size */
EMSCRIPTEN_KEEPALIVE size_t packer_finish(void)
{
	size_t table = packed_map_writer_table(&writer);

	return table ? give(writer.table, table) : 0;
}

EMSCRIPTEN_KEEPALIVE const unsigned char *packer_output(void)
{
	return output;
}

EMSCRIPTEN_KEEPALIVE uint32_t packer_map_crc(void)
{
	return map_crc;
}

EMSCRIPTEN_KEEPALIVE uint32_t packer_packed_crc(void)
{
	return packed_crc;
}

/* a CRC-32 of the input's first `count` bytes, gone on with: for the files
kept as they are */
EMSCRIPTEN_KEEPALIVE uint32_t packer_crc(uint32_t crc, size_t count)
{
	return (uint32_t)crc32(crc, input, (uInt)count);
}
