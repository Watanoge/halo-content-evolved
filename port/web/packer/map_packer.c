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

SPV3.4's update list (its news.json, which spv34-update-worker.js reads)
names each file by its SHA-256: packer_sha_* work it out over the input's
bytes, and packer_unpack puts a packed file's frame back in the input, so
that a map already packed here is checked against the list too.
*/

#include <emscripten.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../../android/host/packed_map.h"
#include "../../third_party/zlib/zlib.h"
#include "../../third_party/zstd/lib/zstd.h"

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

/* ---------- SHA-256 (FIPS 180-4), over the input's bytes */

static const uint32_t sha_k[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static uint32_t sha_state[8];
static unsigned char sha_block[64];
static size_t sha_used;
static uint64_t sha_length;
static unsigned char sha_digest[32];

#define SHA_ROTATE(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_compress(const unsigned char *block)
{
	uint32_t w[64], a, b, c, d, e, f, g, h;
	int i;

	for (i = 0; i < 16; i++)
		w[i] = (uint32_t)block[i * 4] << 24 | (uint32_t)block[i * 4 + 1] << 16 | (uint32_t)block[i * 4 + 2] << 8 |
			block[i * 4 + 3];
	for (i = 16; i < 64; i++)
	{
		uint32_t s0 = SHA_ROTATE(w[i - 15], 7) ^ SHA_ROTATE(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = SHA_ROTATE(w[i - 2], 17) ^ SHA_ROTATE(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = sha_state[0]; b = sha_state[1]; c = sha_state[2]; d = sha_state[3];
	e = sha_state[4]; f = sha_state[5]; g = sha_state[6]; h = sha_state[7];
	for (i = 0; i < 64; i++)
	{
		uint32_t t1 = h + (SHA_ROTATE(e, 6) ^ SHA_ROTATE(e, 11) ^ SHA_ROTATE(e, 25)) + ((e & f) ^ (~e & g)) +
			sha_k[i] + w[i];
		uint32_t t2 = (SHA_ROTATE(a, 2) ^ SHA_ROTATE(a, 13) ^ SHA_ROTATE(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
		h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
	}
	sha_state[0] += a; sha_state[1] += b; sha_state[2] += c; sha_state[3] += d;
	sha_state[4] += e; sha_state[5] += f; sha_state[6] += g; sha_state[7] += h;
}

static void sha_update(const unsigned char *bytes, size_t count)
{
	sha_length += count;
	if (sha_used)
	{
		size_t take = 64 - sha_used < count ? 64 - sha_used : count;
		memcpy(sha_block + sha_used, bytes, take);
		sha_used += take;
		bytes += take;
		count -= take;
		if (sha_used < 64)
			return;
		sha_compress(sha_block);
		sha_used = 0;
	}
	for (; count >= 64; bytes += 64, count -= 64)
		sha_compress(bytes);
	memcpy(sha_block, bytes, count);
	sha_used = count;
}

/* a new SHA-256 */
EMSCRIPTEN_KEEPALIVE void packer_sha_start(void)
{
	static const uint32_t initial[8] = {
		0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
	};

	memcpy(sha_state, initial, sizeof(sha_state));
	sha_used = 0;
	sha_length = 0;
}

/* the input's first `count` bytes, the file's next */
EMSCRIPTEN_KEEPALIVE void packer_sha_input(size_t count)
{
	sha_update(input, count < sizeof(input) ? count : sizeof(input));
}

/* the 32 bytes of the SHA-256 of all given since packer_sha_start */
EMSCRIPTEN_KEEPALIVE const unsigned char *packer_sha_finish(void)
{
	uint64_t bits = sha_length * 8;
	unsigned char pad[72];
	size_t length = (sha_used < 56 ? 56 : 120) - sha_used;
	int i;

	memset(pad, 0, sizeof(pad));
	pad[0] = 0x80;
	for (i = 0; i < 8; i++)
		pad[length + i] = (unsigned char)(bits >> (56 - 8 * i));
	sha_update(pad, length + 8);
	for (i = 0; i < 32; i++)
		sha_digest[i] = (unsigned char)(sha_state[i / 4] >> (24 - 8 * (i % 4)));
	return sha_digest;
}

/* ---------- a packed file's frames, back to the map's bytes */

static unsigned char packed_frame[ZSTD_COMPRESSBOUND(PACKED_MAP_FRAME_SIZE)];
static ZSTD_DCtx *unpacker;

/* where the page puts a frame's packed bytes */
EMSCRIPTEN_KEEPALIVE unsigned char *packer_unpack_input(void)
{
	return packed_frame;
}

EMSCRIPTEN_KEEPALIVE int packer_unpack_input_size(void)
{
	return (int)sizeof(packed_frame);
}

/* unpacks the frame of `count` bytes at packer_unpack_input into the input:
the bytes it holds, or 0 if it is not a frame (or not one of at most
PACKED_MAP_FRAME_SIZE bytes) */
EMSCRIPTEN_KEEPALIVE size_t packer_unpack(size_t count)
{
	size_t result;

	if (count > sizeof(packed_frame))
		return 0;
	if (!unpacker && !(unpacker = ZSTD_createDCtx()))
		return 0;
	result = ZSTD_decompressDCtx(unpacker, input, sizeof(input), packed_frame, count);
	return ZSTD_isError(result) ? 0 : result;
}
