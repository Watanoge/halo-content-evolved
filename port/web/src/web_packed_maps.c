/*
WEB_PACKED_MAPS.C

The maps packed with zstd in the browser's storage, read unpacked: what
port/android/host/host_memory_files.c does on the phones and consoles
(docs/packed_maps.md), for SPV3's folder, which the launcher page fills with
packed files (port/web/site/spv3-worker.js) since a browser gives a site too
little room for the 15 GB they unpack to.

The game, its platform layer and the C library's stdio all reach a file
through the same few calls of WasmFS (Emscripten's system/lib/wasmfs/
syscalls.cpp). The link puts this unit's in their place (--wrap,
tools/web_build.py). A .map or .yelo of spv34_maps opened for reading whose
bytes are a packed map's keeps WasmFS's descriptor, and here its seek table,
its position and its last frames unpacked: a read takes the map's bytes from
those, a seek and a stat use the map's own size. Every other file, and a
plain map, goes on to WasmFS as before.
*/

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wasi/api.h>

#include <emscripten/console.h>

#include "packed_map.h"

#define ZSTD_STATIC_LINKING_ONLY
#include "../../third_party/zstd/lib/zstd.h"

/* ---------- constants */

/* the folder whose maps may be packed (no other is looked into: a stat of
each map of a large custom_maps would open it) */
#define PACKED_FOLDER "/spv34_maps/"
/* (WasmFS gives the lowest descriptor free: the game has a few dozen open) */
#define MAXIMUM_DESCRIPTORS 1024
/* a map's frames kept unpacked, 1 MB each */
#define FRAMES_KEPT 6
/* the sizes kept for stat: SPV3.4 has 34 maps */
#define SIZES_KEPT 64

/* ---------- WasmFS's calls */

int __real___syscall_openat(int directory, const char *path, int flags, ...);
int __real___syscall_stat64(const char *path, struct stat *information);
int __real___syscall_lstat64(const char *path, struct stat *information);
int __real___syscall_fstat64(int descriptor, struct stat *information);
int __real___syscall_newfstatat(int directory, const char *path, struct stat *information, int flags);
__wasi_errno_t __real___wasi_fd_read(__wasi_fd_t descriptor, const __wasi_iovec_t *pieces, size_t count,
	__wasi_size_t *read);
__wasi_errno_t __real___wasi_fd_pread(__wasi_fd_t descriptor, const __wasi_iovec_t *pieces, size_t count,
	__wasi_filesize_t offset, __wasi_size_t *read);
__wasi_errno_t __real___wasi_fd_seek(__wasi_fd_t descriptor, __wasi_filedelta_t offset, __wasi_whence_t whence,
	__wasi_filesize_t *position);
__wasi_errno_t __real___wasi_fd_close(__wasi_fd_t descriptor);

/* ---------- globals */

struct packed_frame
{
	unsigned char *bytes;
	size_t size;
	unsigned long frame;
	unsigned long used;
};

struct packed_open
{
	pthread_mutex_t lock;
	struct packed_map map;
	int descriptor;
	uint64_t position;
	ZSTD_DCtx *dctx;
	unsigned char *scratch;
	size_t frame_room;
	struct packed_frame frames[FRAMES_KEPT];
	unsigned long uses;
};

/* by descriptor; changed as one opens and closes, which no read of it may
cross (as with any file) */
static struct packed_open *packed_opens[MAXIMUM_DESCRIPTORS];

static struct
{
	char path[256];
	uint64_t stored_size, map_size;
} packed_sizes[SIZES_KEPT];
static unsigned packed_sizes_next;
static pthread_mutex_t packed_sizes_lock = PTHREAD_MUTEX_INITIALIZER;

/* ---------- private */

/* the seek table's checksums (packed_map.c): the game's Zstandard's
(port/linux/src/compression_benchmark_zstd.c), which is the one unit of the
library here and has the same hash */
unsigned long long compression_benchmark_hash(void const *data, size_t size);

unsigned long long packed_map_xxh64(const void *data, size_t size)
{
	return compression_benchmark_hash(data, size);
}

/* whether the path is a map's of SPV3's folder */
static int packed_path(const char *path)
{
	size_t length = path ? strlen(path) : 0;

	return length > 5 && strstr(path, PACKED_FOLDER) &&
		(!strcasecmp(path + length - 4, ".map") || !strcasecmp(path + length - 5, ".yelo"));
}

/* (packed_map_read_proc) */
static int stored_read(void *context, uint64_t offset, void *buffer, size_t count)
{
	size_t done = 0;

	while (done < count)
	{
		__wasi_iovec_t piece = { (uint8_t *)buffer + done, count - done };
		__wasi_size_t read = 0;

		if (__real___wasi_fd_pread(*(int *)context, &piece, 1, offset + done, &read) || !read)
			return 0;
		done += read;
	}
	return 1;
}

static void packed_free(struct packed_open *packed)
{
	int index;

	packed_map_close(&packed->map);
	ZSTD_freeDCtx(packed->dctx);
	free(packed->scratch);
	for (index = 0; index < FRAMES_KEPT; index++)
		free(packed->frames[index].bytes);
	pthread_mutex_destroy(&packed->lock);
	free(packed);
}

static struct packed_open *packed_of(int descriptor)
{
	if (descriptor < 0 || descriptor >= MAXIMUM_DESCRIPTORS)
		return NULL;
	return __atomic_load_n(&packed_opens[descriptor], __ATOMIC_ACQUIRE);
}

/* (with its lock held) a frame unpacked, from those kept or read now: NULL
if it cannot be */
static const struct packed_frame *packed_frame_get(struct packed_open *packed, unsigned long frame)
{
	struct packed_frame *oldest = packed->frames;
	int index;

	packed->uses++;
	for (index = 0; index < FRAMES_KEPT; index++)
	{
		struct packed_frame *kept = &packed->frames[index];

		if (kept->size && kept->frame == frame)
		{
			kept->used = packed->uses;
			return kept;
		}
		if (kept->used < oldest->used)
			oldest = kept;
	}
	oldest->size = 0;
	if (!oldest->bytes && !(oldest->bytes = malloc(packed->frame_room)))
		return NULL;
	oldest->size = packed_map_frame_read(&packed->map, frame, stored_read, &packed->descriptor, packed->scratch,
		oldest->bytes, packed->dctx);
	oldest->frame = frame;
	oldest->used = packed->uses;
	return oldest->size ? oldest : NULL;
}

/* (with its lock held) the map's bytes at offset into the pieces */
static __wasi_errno_t packed_read(struct packed_open *packed, const __wasi_iovec_t *pieces, size_t count,
	uint64_t offset, __wasi_size_t *read)
{
	size_t piece, total = 0;

	for (piece = 0; piece < count; piece++)
	{
		size_t done = 0;

		while (done < pieces[piece].buf_len && offset < packed->map.map_size)
		{
			unsigned long index = packed_map_frame_of(&packed->map, offset);
			const struct packed_frame *frame = packed_frame_get(packed, index);
			size_t within, taken;

			if (!frame)
			{
				emscripten_console_errorf("packed maps: frame %lu did not unpack (is the copy damaged?)", index);
				return __WASI_ERRNO_IO;
			}
			within = (size_t)(offset - packed->map.map_offsets[index]);
			taken = frame->size - within;
			if (taken > pieces[piece].buf_len - done)
				taken = pieces[piece].buf_len - done;
			memcpy(pieces[piece].buf + done, frame->bytes + within, taken);
			done += taken;
			total += taken;
			offset += taken;
		}
	}
	*read = total;
	return __WASI_ERRNO_SUCCESS;
}

/* a stat's size made the map's, for a path of SPV3's folder: the packed
file's table read once for each */
static void stat_packed(const char *path, struct stat *information)
{
	uint64_t map_size = 0;
	unsigned index;
	int descriptor;

	if (!packed_path(path) || !S_ISREG(information->st_mode) || strlen(path) >= sizeof(packed_sizes[0].path))
		return;
	pthread_mutex_lock(&packed_sizes_lock);
	for (index = 0; index < SIZES_KEPT; index++)
	{
		if (packed_sizes[index].stored_size == (uint64_t)information->st_size && !strcmp(packed_sizes[index].path, path))
		{
			map_size = packed_sizes[index].map_size;
			break;
		}
	}
	if (index == SIZES_KEPT)
	{
		map_size = (uint64_t)information->st_size;
		descriptor = __real___syscall_openat(AT_FDCWD, path, O_RDONLY);
		if (descriptor >= 0)
		{
			struct packed_map map;

			if (packed_map_open(&map, stored_read, &descriptor, map_size))
			{
				map_size = map.map_size;
				packed_map_close(&map);
			}
			__real___wasi_fd_close(descriptor);
			index = packed_sizes_next++ % SIZES_KEPT;
			strcpy(packed_sizes[index].path, path);
			packed_sizes[index].stored_size = (uint64_t)information->st_size;
			packed_sizes[index].map_size = map_size;
		}
	}
	pthread_mutex_unlock(&packed_sizes_lock);
	information->st_size = (off_t)map_size;
}

/* ---------- the calls, in place of WasmFS's */

int __wrap___syscall_openat(int directory, const char *path, int flags, ...)
{
	struct packed_open *packed;
	struct stat information;
	size_t largest_packed;
	va_list arguments;
	int descriptor, mode, index;

	va_start(arguments, flags);
	mode = va_arg(arguments, int);
	va_end(arguments);
	descriptor = __real___syscall_openat(directory, path, flags, mode);
	if (descriptor < 0 || (flags & (O_ACCMODE | O_DIRECTORY)) != O_RDONLY || !packed_path(path))
		return descriptor;
	if (__real___syscall_fstat64(descriptor, &information) || !S_ISREG(information.st_mode))
		return descriptor;
	packed = calloc(1, sizeof(*packed));
	if (!packed)
		goto no_memory;
	packed->descriptor = descriptor;
	pthread_mutex_init(&packed->lock, NULL);
	if (!packed_map_open(&packed->map, stored_read, &packed->descriptor, (uint64_t)information.st_size))
	{
		/* a plain map */
		packed_free(packed);
		return descriptor;
	}
	packed_map_largest(&packed->map, &largest_packed, &packed->frame_room);
	packed->scratch = malloc(largest_packed);
	packed->dctx = ZSTD_createDCtx();
	for (index = 0; index < FRAMES_KEPT; index++)
		packed->frames[index].used = 0;
	if (!packed->scratch || !packed->dctx || descriptor >= MAXIMUM_DESCRIPTORS)
		goto no_memory;
	__atomic_store_n(&packed_opens[descriptor], packed, __ATOMIC_RELEASE);
	return descriptor;

no_memory:
	/* (its packed bytes are never given as the map's) */
	emscripten_console_errorf("packed maps: no memory to read %s", path);
	if (packed)
		packed_free(packed);
	__real___wasi_fd_close(descriptor);
	return -ENOMEM;
}

__wasi_errno_t __wrap___wasi_fd_read(__wasi_fd_t descriptor, const __wasi_iovec_t *pieces, size_t count,
	__wasi_size_t *read)
{
	struct packed_open *packed = packed_of(descriptor);
	__wasi_errno_t error;

	if (!packed)
		return __real___wasi_fd_read(descriptor, pieces, count, read);
	pthread_mutex_lock(&packed->lock);
	error = packed_read(packed, pieces, count, packed->position, read);
	if (!error)
		packed->position += *read;
	pthread_mutex_unlock(&packed->lock);
	return error;
}

__wasi_errno_t __wrap___wasi_fd_pread(__wasi_fd_t descriptor, const __wasi_iovec_t *pieces, size_t count,
	__wasi_filesize_t offset, __wasi_size_t *read)
{
	struct packed_open *packed = packed_of(descriptor);
	__wasi_errno_t error;

	if (!packed)
		return __real___wasi_fd_pread(descriptor, pieces, count, offset, read);
	pthread_mutex_lock(&packed->lock);
	error = packed_read(packed, pieces, count, offset, read);
	pthread_mutex_unlock(&packed->lock);
	return error;
}

__wasi_errno_t __wrap___wasi_fd_seek(__wasi_fd_t descriptor, __wasi_filedelta_t offset, __wasi_whence_t whence,
	__wasi_filesize_t *position)
{
	struct packed_open *packed = packed_of(descriptor);
	__wasi_errno_t error = __WASI_ERRNO_SUCCESS;
	int64_t from;

	if (!packed)
		return __real___wasi_fd_seek(descriptor, offset, whence, position);
	pthread_mutex_lock(&packed->lock);
	from = whence == __WASI_WHENCE_SET ? 0 : whence == __WASI_WHENCE_CUR ? (int64_t)packed->position :
		(int64_t)packed->map.map_size;
	if (whence > __WASI_WHENCE_END || from + offset < 0)
		error = __WASI_ERRNO_INVAL;
	else
	{
		packed->position = (uint64_t)(from + offset);
		if (position)
			*position = packed->position;
	}
	pthread_mutex_unlock(&packed->lock);
	return error;
}

__wasi_errno_t __wrap___wasi_fd_close(__wasi_fd_t descriptor)
{
	struct packed_open *packed = descriptor >= 0 && descriptor < MAXIMUM_DESCRIPTORS ?
		__atomic_exchange_n(&packed_opens[descriptor], NULL, __ATOMIC_ACQ_REL) : NULL;

	if (packed)
		packed_free(packed);
	return __real___wasi_fd_close(descriptor);
}

int __wrap___syscall_stat64(const char *path, struct stat *information)
{
	int error = __real___syscall_stat64(path, information);

	if (!error)
		stat_packed(path, information);
	return error;
}

int __wrap___syscall_lstat64(const char *path, struct stat *information)
{
	int error = __real___syscall_lstat64(path, information);

	if (!error)
		stat_packed(path, information);
	return error;
}

int __wrap___syscall_fstat64(int descriptor, struct stat *information)
{
	struct packed_open *packed = packed_of(descriptor);
	int error = __real___syscall_fstat64(descriptor, information);

	if (!error && packed)
		information->st_size = (off_t)packed->map.map_size;
	return error;
}

int __wrap___syscall_newfstatat(int directory, const char *path, struct stat *information, int flags)
{
	int error = __real___syscall_newfstatat(directory, path, information, flags);

	if (!error)
		stat_packed(path, information);
	return error;
}
