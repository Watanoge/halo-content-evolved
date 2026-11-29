/*
HOST_PACKED_MAPS.C

The maps packed with zstd on the storage, made on a thread of the host's
(packed_map.h, where they are read: host_memory_files.c), in every host: the
game's Gameplay setting game.pack_maps says when (the guest tells the host:
host_packed_maps_configure):

- "off": none is packed (those packed stay packed, and read as before);
- "loaded": a map is packed once the game has loaded it
  (host_packed_maps_loaded), if it is not;
- "all": every map of the maps folder and of custom_maps (and of its
  folders, one level) is packed, looked for when the setting is set and at
  each start, then every RESCAN_SECONDS, so maps that arrive (downloads,
  IMPORT, the disc's, copied by hand) are packed too; and as "loaded".

A map is packed into <name>.map.packed beside it (a name no map list
takes), each frame checked by unpacking it again, and then takes the map's
place, with the map's own times. One the game has open, which the Switch
cannot replace, waits until it can (tried again as the others are).
Custom Edition, HaloMD and the resource maps are packed as they are; the
game's own Xbox maps (the maps folder's, zlib-packed) unpacked, since a
packed map's bytes are what the game reads; an Xbox map in custom_maps not
at all (its bytes are its version in network games: map_share.c), nor MCC
maps (the host reads those itself: host_mcc_hash.c, host_mcc_convert.c).

One thread does it, at the system's lowest priority, so it takes only the
time the game's threads leave: on the Switch on the helper core
(host_thread.c), on the PS5 at the title's lowest FIFO priority, on Android
at nice 19 and SCHED_IDLE.
*/

#include "host.h"
#include "packed_map.h"
#include "zlib_prefixed.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#if defined(__SWITCH__)
#include <switch.h>
#elif !defined(HALO_PS5)
#include <sys/resource.h>
#include <sys/syscall.h>
#endif

/* ---------- constants */

enum
{
	_mode_off,
	_mode_loaded,
	_mode_all,
};

enum
{
	PATH_SIZE = 768,
	/* maps asked for and found, waiting */
	QUEUE_SIZE = 4096,
	/* files known not to need packing, by path, size and time */
	KNOWN_SIZE = 8192,
	RESCAN_SECONDS = 300,
	/* how often a packed map waiting for the game to let its map go is tried */
	SWAP_RETRY_SECONDS = 20,
	SWAPS_WAITING = 32,
	/* a map changed more recently is left for the next look (one being
	copied in, over FTP say, is not packed half-written) */
	SETTLE_SECONDS = 120,
	XBOX_MAP_HEADER_SIZE = 0x800,
	READ_CHUNK = 256 * 1024,
};

#define PACKED_SUFFIX ".packed"

/* ---------- the card (the Switch's lock: host_main.c) */

#ifdef __SWITCH__
void host_sd_lock(void);
void host_sd_unlock(void);
void host_sd_defer_to_game(void);
/* (port/switch/host/host_thread.c: this file's host.h is Android's) */
void host_thread_place_on_helper_core(void);
#else
static void host_sd_lock(void) {}
static void host_sd_unlock(void) {}
static void host_sd_defer_to_game(void) {}
#endif

/* ---------- globals */

static struct
{
	pthread_mutex_t lock;
	pthread_cond_t wake;
	int started;
	int mode;
	char folders[2][PATH_SIZE];
	/* a scan of the folders asked for ("all") */
	int scan_wanted;
	time_t last_scan;
	char (*queue)[PATH_SIZE];
	unsigned queue_head, queue_count;
	struct
	{
		uint32_t path_hash;
		long long size;
		long long modified;
	} *known;
	unsigned known_next;
	char swaps[SWAPS_WAITING][PATH_SIZE];
	unsigned swap_count;
	time_t last_swap_try;
	unsigned long packed_count;
} packer = { .lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER };

/* ---------- private */

static uint32_t path_hash(const char *path)
{
	uint32_t hash = 2166136261u;

	while (*path)
		hash = (hash ^ (unsigned char)*path++) * 16777619u;
	return hash;
}

static long long modified_of(const struct stat *information)
{
	return (long long)information->st_mtim.tv_sec * 1000000000LL + information->st_mtim.tv_nsec;
}

/* (with the lock held) whether a file was found not to need packing, as it
is now */
static int known(const char *path, const struct stat *information)
{
	uint32_t hash = path_hash(path);
	unsigned index;

	for (index = 0; index < KNOWN_SIZE; index++)
	{
		if (packer.known[index].path_hash == hash && packer.known[index].size == (long long)information->st_size &&
			packer.known[index].modified == modified_of(information))
		{
			return 1;
		}
	}
	return 0;
}

static void know(const char *path, const struct stat *information)
{
	unsigned index;

	pthread_mutex_lock(&packer.lock);
	index = packer.known_next++ % KNOWN_SIZE;
	packer.known[index].path_hash = path_hash(path);
	packer.known[index].size = (long long)information->st_size;
	packer.known[index].modified = modified_of(information);
	pthread_mutex_unlock(&packer.lock);
}

/* (with the lock held) a map to pack, unless it waits already */
static void enqueue(const char *path)
{
	unsigned index;

	if (strlen(path) >= PATH_SIZE || packer.queue_count == QUEUE_SIZE)
		return;
	for (index = 0; index < packer.queue_count; index++)
	{
		if (!strcmp(packer.queue[(packer.queue_head + index) % QUEUE_SIZE], path))
			return;
	}
	strcpy(packer.queue[(packer.queue_head + packer.queue_count) % QUEUE_SIZE], path);
	packer.queue_count++;
	pthread_cond_signal(&packer.wake);
}

static int ends_with(const char *text, const char *end)
{
	size_t length = strlen(text), end_length = strlen(end);

	return length > end_length && !strcasecmp(text + length - end_length, end);
}

/* which maps folder (0 the maps folder, 1 custom_maps) a path is in, or -1 */
static int folder_of(const char *path)
{
	int index;

	for (index = 0; index < 2; index++)
	{
		size_t length = strlen(packer.folders[index]);

		if (length && !strncmp(path, packer.folders[index], length))
			return index;
	}
	return -1;
}

/* a file's first bytes and its kind (packed_map_kind), and its stat */
static enum packed_map_kind kind_of(const char *path, struct stat *information)
{
	unsigned char head[16];
	ssize_t length = 0;
	int fd;

	host_sd_lock();
	fd = open(path, O_RDONLY);
	if (fd >= 0)
	{
		if (fstat(fd, information) == 0 && S_ISREG(information->st_mode))
			length = read(fd, head, sizeof(head));
		close(fd);
	}
	host_sd_unlock();
	if (fd < 0 || length <= 0)
		return _packed_map_other;
	return packed_map_kind(head, (size_t)length, (uint64_t)information->st_size);
}

/* whether a map is one this packs: as it is, or the maps folder's Xbox maps
unpacked (*unpack) */
static int wants_packing(const char *path, enum packed_map_kind kind, int *unpack)
{
	int folder = folder_of(path);

	*unpack = 0;
	if (folder < 0 || kind == _packed_map_other || kind == _packed_map_packed)
		return 0;
	if (kind == _packed_map_xbox_zlib)
	{
		/* (custom_maps' Xbox maps: their bytes are their version) */
		if (folder != 0)
			return 0;
		*unpack = 1;
	}
	return 1;
}

/* ---------- packing a map */

struct packing
{
	int source;
	uint64_t offset;
	int unpack;
	z_stream stream;
	int stream_ended;
	unsigned char *chunk;
	int sink;
	int failed;
};

/* (packed_map_source_proc) the map's bytes in order: the file's, or an Xbox
map's header and then its zlib stream inflated */
static long long packing_take(void *context, void *buffer, size_t count)
{
	struct packing *packing = context;
	ssize_t got;

	host_sd_defer_to_game();
	if (!packing->unpack || packing->offset < XBOX_MAP_HEADER_SIZE)
	{
		size_t want = count;

		if (packing->unpack && want > XBOX_MAP_HEADER_SIZE - packing->offset)
			want = (size_t)(XBOX_MAP_HEADER_SIZE - packing->offset);
		got = pread(packing->source, buffer, want, (off_t)packing->offset);
		if (got < 0)
			return -1;
		packing->offset += (uint64_t)got;
		return got;
	}
	if (packing->stream_ended)
		return 0;
	packing->stream.next_out = buffer;
	packing->stream.avail_out = (uInt)count;
	while (packing->stream.avail_out)
	{
		int result;

		if (!packing->stream.avail_in)
		{
			got = pread(packing->source, packing->chunk, READ_CHUNK, (off_t)packing->offset);
			if (got <= 0)
				return -1;
			packing->offset += (uint64_t)got;
			packing->stream.next_in = packing->chunk;
			packing->stream.avail_in = (uInt)got;
		}
		result = inflate(&packing->stream, Z_NO_FLUSH);
		if (result == Z_STREAM_END)
		{
			packing->stream_ended = 1;
			break;
		}
		if (result != Z_OK)
			return -1;
	}
	return (long long)(count - packing->stream.avail_out);
}

/* (packed_map_sink_proc) */
static int packing_put(void *context, const void *buffer, size_t count)
{
	struct packing *packing = context;
	size_t done = 0;

	host_sd_defer_to_game();
	host_sd_lock();
	while (done < count)
	{
		ssize_t written = write(packing->sink, (const char *)buffer + done, count - done);

		if (written <= 0)
			break;
		done += (size_t)written;
	}
	host_sd_unlock();
	return done == count;
}

/* (packed_map_stop_proc) the setting turned off */
static int packing_stop(void *context)
{
	int mode;

	(void)context;
	pthread_mutex_lock(&packer.lock);
	mode = packer.mode;
	pthread_mutex_unlock(&packer.lock);
	return mode == _mode_off;
}

static int packed_read(void *context, uint64_t offset, void *buffer, size_t count)
{
	int fd = *(int *)context;
	size_t done = 0;

	while (done < count)
	{
		ssize_t got = pread(fd, (char *)buffer + done, count - done, (off_t)(offset + done));

		if (got <= 0)
			return 0;
		done += (size_t)got;
	}
	return 1;
}

/* whether a packed file's seek table reads and adds up to it */
static int packed_whole(const char *path)
{
	struct packed_map map;
	struct stat information;
	int fd, whole = 0;

	host_sd_lock();
	fd = open(path, O_RDONLY);
	if (fd >= 0 && fstat(fd, &information) != 0)
	{
		close(fd);
		fd = -1;
	}
	host_sd_unlock();
	if (fd < 0)
		return 0;
	if (packed_map_open(&map, packed_read, &fd, (uint64_t)information.st_size))
	{
		whole = 1;
		packed_map_close(&map);
	}
	host_sd_lock();
	close(fd);
	host_sd_unlock();
	return whole;
}

/* the packed file read back, every frame unpacked and its checksum checked,
and as long as the map */
static int packed_check(const char *path, uint64_t map_size)
{
	struct packed_map map;
	struct stat information;
	unsigned char *scratch = NULL, *out = NULL;
	size_t largest_packed, largest_unpacked;
	unsigned long frame;
	int fd, ok = 0;

	host_sd_lock();
	fd = open(path, O_RDONLY);
	if (fd >= 0 && fstat(fd, &information) != 0)
	{
		close(fd);
		fd = -1;
	}
	host_sd_unlock();
	if (fd < 0)
		return 0;
	if (packed_map_open(&map, packed_read, &fd, (uint64_t)information.st_size))
	{
		packed_map_largest(&map, &largest_packed, &largest_unpacked);
		scratch = malloc(largest_packed);
		out = malloc(largest_unpacked);
		ok = scratch && out && map.map_size == map_size;
		for (frame = 0; ok && frame < map.frame_count; frame++)
		{
			host_sd_defer_to_game();
			ok = packed_map_frame_read(&map, frame, packed_read, &fd, scratch, out, NULL) != 0;
		}
		packed_map_close(&map);
	}
	free(scratch);
	free(out);
	host_sd_lock();
	close(fd);
	host_sd_unlock();
	return ok;
}

/* the packed file in the map's place, with the map's times: 1 if it took
it (the Switch cannot remove a file the game has open: tried again later) */
static int swap_in(const char *path)
{
	char packed[PATH_SIZE + 16];
	struct stat information;
	struct timeval times[2];
	int have_times, ok;

	snprintf(packed, sizeof(packed), "%s" PACKED_SUFFIX, path);
	host_sd_lock();
	have_times = stat(path, &information) == 0;
#ifdef __SWITCH__
	/* (its file system renames onto no file, and keeps no times it is
	given: the map lists see the map changed, once) */
	(void)times;
	ok = (!have_times || remove(path) == 0) && rename(packed, path) == 0;
#else
	ok = rename(packed, path) == 0;
	if (ok && have_times)
	{
		times[0].tv_sec = information.st_atim.tv_sec;
		times[0].tv_usec = information.st_atim.tv_nsec / 1000;
		times[1].tv_sec = information.st_mtim.tv_sec;
		times[1].tv_usec = information.st_mtim.tv_nsec / 1000;
		utimes(path, times);
	}
#endif
	host_sd_unlock();
	return ok;
}

/* whether a map's packed file waits for the game to let the map go */
static int swap_waiting(const char *path)
{
	unsigned index;
	int waiting;

	pthread_mutex_lock(&packer.lock);
	for (index = 0; index < packer.swap_count && strcmp(packer.swaps[index], path); index++)
		;
	waiting = index < packer.swap_count;
	pthread_mutex_unlock(&packer.lock);
	return waiting;
}

static void swap_wait(const char *path)
{
	unsigned index;

	pthread_mutex_lock(&packer.lock);
	for (index = 0; index < packer.swap_count && strcmp(packer.swaps[index], path); index++)
		;
	if (index == packer.swap_count && packer.swap_count < SWAPS_WAITING && strlen(path) < PATH_SIZE)
		strcpy(packer.swaps[packer.swap_count++], path);
	pthread_mutex_unlock(&packer.lock);
}

/* the packed maps that waited for their maps, tried again */
static void swaps_retry(void)
{
	char path[PATH_SIZE];
	unsigned index = 0;

	for (;;)
	{
		pthread_mutex_lock(&packer.lock);
		if (index >= packer.swap_count)
		{
			pthread_mutex_unlock(&packer.lock);
			return;
		}
		strcpy(path, packer.swaps[index]);
		pthread_mutex_unlock(&packer.lock);
		if (swap_in(path))
		{
			host_logf(HOST_LOG_INFO, "packed maps: %s packed (it waited for the game to let it go)", path);
			pthread_mutex_lock(&packer.lock);
			memmove(packer.swaps[index], packer.swaps[index + 1],
				(packer.swap_count - index - 1) * sizeof(packer.swaps[0]));
			packer.swap_count--;
			pthread_mutex_unlock(&packer.lock);
		}
		else
			index++;
	}
}

static void pack(const char *path)
{
	char packed[PATH_SIZE + 16];
	struct stat information;
	struct packing packing;
	enum packed_map_kind kind = kind_of(path, &information);
	uint64_t map_size = 0, expected;
	struct timespec started, ended;
	int unpack, ok;

	if (swap_waiting(path))
		return;
	if (!wants_packing(path, kind, &unpack))
	{
		if (kind != _packed_map_other || information.st_size)
			know(path, &information);
		return;
	}
	snprintf(packed, sizeof(packed), "%s" PACKED_SUFFIX, path);
	memset(&packing, 0, sizeof(packing));
	packing.unpack = unpack;
	packing.chunk = malloc(READ_CHUNK);
	if (!packing.chunk || (unpack && inflateInit(&packing.stream) != Z_OK))
	{
		free(packing.chunk);
		return;
	}
	host_sd_lock();
	packing.source = open(path, O_RDONLY);
	packing.sink = open(packed, O_CREAT | O_WRONLY | O_TRUNC, 0644);
	host_sd_unlock();
	clock_gettime(CLOCK_MONOTONIC, &started);
	ok = packing.source >= 0 && packing.sink >= 0 &&
		packed_map_write(packing_take, packing_put, packing_stop, &packing, PACKED_MAP_LEVEL, &map_size);
	if (unpack)
		inflateEnd(&packing.stream);
	free(packing.chunk);
	host_sd_lock();
	if (packing.source >= 0)
		close(packing.source);
	if (packing.sink >= 0)
		close(packing.sink);
	host_sd_unlock();
	/* (the Xbox map's size its header's; any other map's the file's) */
	expected = (uint64_t)information.st_size;
	if (unpack)
	{
		unsigned char head[12];
		int fd;

		host_sd_lock();
		fd = open(path, O_RDONLY);
		host_sd_unlock();
		expected = 0;
		if (fd >= 0 && packed_read(&fd, 0, head, sizeof(head)))
			expected = (uint64_t)head[8] | (uint64_t)head[9] << 8 | (uint64_t)head[10] << 16 | (uint64_t)head[11] << 24;
		if (fd >= 0)
		{
			host_sd_lock();
			close(fd);
			host_sd_unlock();
		}
	}
	/* (the map as it was when it was read: one that changed meanwhile is
	packed again, as it is now, at the next look) */
	{
		struct stat now;
		int same;

		host_sd_lock();
		same = stat(path, &now) == 0 && now.st_size == information.st_size &&
			modified_of(&now) == modified_of(&information);
		host_sd_unlock();
		if (!same)
		{
			host_sd_lock();
			remove(packed);
			host_sd_unlock();
			return;
		}
	}
	ok = ok && map_size == expected && packed_check(packed, map_size);
	if (!ok)
	{
		host_sd_lock();
		remove(packed);
		host_sd_unlock();
		if (!packing_stop(NULL))
		{
			host_logf(HOST_LOG_WARN, "packed maps: %s did not pack (%llu of %llu bytes); left as it is", path,
				(unsigned long long)map_size, (unsigned long long)expected);
			know(path, &information);
		}
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &ended);
	{
		struct stat packed_information;
		long long packed_size = 0;

		host_sd_lock();
		if (stat(packed, &packed_information) == 0)
			packed_size = (long long)packed_information.st_size;
		host_sd_unlock();
		host_logf(HOST_LOG_INFO, "packed maps: %s, %.1f MB to %.1f MB in %.0f s%s", path,
			(double)map_size / 1e6, (double)packed_size / 1e6,
			(double)(ended.tv_sec - started.tv_sec) + (double)(ended.tv_nsec - started.tv_nsec) / 1e9,
			unpack ? " (an Xbox map, unpacked)" : "");
	}
	if (!swap_in(path))
	{
		host_logf(HOST_LOG_INFO, "packed maps: %s is in use: it takes its place once the game lets it go", path);
		swap_wait(path);
	}
	pthread_mutex_lock(&packer.lock);
	packer.packed_count++;
	pthread_mutex_unlock(&packer.lock);
}

/* ---------- looking for maps ("all") */

/* a folder's maps that want packing queued (and those of its folders, to
`depth`); <name>.map.packed files of a run that stopped: put in their maps'
place if their maps are gone, else removed (packed again) */
static void scan_folder(const char *folder, int depth)
{
	char path[PATH_SIZE];
	DIR *directory;
	struct dirent *entry;

	host_sd_lock();
	directory = opendir(folder);
	host_sd_unlock();
	if (!directory)
		return;
	for (;;)
	{
		struct stat information;
		enum packed_map_kind kind;
		int unpack, is_known;
		int map_there;

		if (packing_stop(NULL))
			break;
		host_sd_lock();
		entry = readdir(directory);
		host_sd_unlock();
		if (!entry)
			break;
		if (entry->d_name[0] == '.' ||
			(size_t)snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name) >= sizeof(path))
		{
			continue;
		}
		host_sd_lock();
		if (stat(path, &information) != 0)
		{
			host_sd_unlock();
			continue;
		}
		host_sd_unlock();
		if (S_ISDIR(information.st_mode))
		{
			if (depth > 0)
				scan_folder(path, depth - 1);
			continue;
		}
		if (ends_with(path, ".map" PACKED_SUFFIX))
		{
			char map[PATH_SIZE];
			struct stat map_information;

			snprintf(map, sizeof(map), "%.*s", (int)(strlen(path) - strlen(PACKED_SUFFIX)), path);
			if (swap_waiting(map))
				continue;
			host_sd_lock();
			map_there = stat(map, &map_information) == 0;
			host_sd_unlock();
			/* (its map gone, between the two steps of the Switch's swap_in:
			it, if it reads whole; else a pack that stopped, made again) */
			if (!map_there && packed_whole(path))
			{
				host_sd_lock();
				rename(path, map);
				host_sd_unlock();
			}
			else
			{
				host_sd_lock();
				remove(path);
				host_sd_unlock();
			}
			continue;
		}
		if (!ends_with(path, ".map") || swap_waiting(path) ||
			time(NULL) - information.st_mtim.tv_sec < SETTLE_SECONDS)
		{
			continue;
		}
		pthread_mutex_lock(&packer.lock);
		is_known = known(path, &information);
		pthread_mutex_unlock(&packer.lock);
		if (is_known)
			continue;
		kind = kind_of(path, &information);
		if (!wants_packing(path, kind, &unpack))
		{
			know(path, &information);
			continue;
		}
		pthread_mutex_lock(&packer.lock);
		enqueue(path);
		pthread_mutex_unlock(&packer.lock);
	}
	host_sd_lock();
	closedir(directory);
	host_sd_unlock();
}

/* ---------- the thread */

static void lowest_priority(void)
{
#if defined(__SWITCH__)
	/* (off the game thread's core, below everything on its own) */
	host_thread_place_on_helper_core();
	svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3F);
#elif defined(HALO_PS5)
	/* (the title's policy is FIFO, its lowest priority the largest number:
	host_vk_shaders.c) */
	struct sched_param parameters;
	int policy = 0;

	if (pthread_getschedparam(pthread_self(), &policy, &parameters) == 0)
	{
		parameters.sched_priority = sched_get_priority_max(policy);
		pthread_setschedparam(pthread_self(), policy, &parameters);
	}
#else
	struct sched_param parameters;

	setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 19);
	memset(&parameters, 0, sizeof(parameters));
#ifdef SCHED_IDLE
	sched_setscheduler(0, SCHED_IDLE, &parameters);
#endif
#endif
}

static void *packer_main(void *unused)
{
	(void)unused;
	lowest_priority();
	pthread_mutex_lock(&packer.lock);
	for (;;)
	{
		char path[PATH_SIZE];
		time_t now = time(NULL);

		if (packer.swap_count && now - packer.last_swap_try >= SWAP_RETRY_SECONDS)
		{
			packer.last_swap_try = now;
			pthread_mutex_unlock(&packer.lock);
			swaps_retry();
			pthread_mutex_lock(&packer.lock);
			continue;
		}
		if (packer.mode == _mode_all && (packer.scan_wanted || now - packer.last_scan >= RESCAN_SECONDS))
		{
			char folders[2][PATH_SIZE];
			unsigned long before = packer.queue_count;

			packer.scan_wanted = 0;
			packer.last_scan = now;
			memcpy(folders, packer.folders, sizeof(folders));
			pthread_mutex_unlock(&packer.lock);
			if (folders[0][0])
				scan_folder(folders[0], 0);
			if (folders[1][0])
				scan_folder(folders[1], 1);
			pthread_mutex_lock(&packer.lock);
			if (packer.queue_count > before)
				host_logf(HOST_LOG_INFO, "packed maps: %lu maps to pack", (unsigned long)packer.queue_count);
			continue;
		}
		if (packer.queue_count && packer.mode != _mode_off)
		{
			strcpy(path, packer.queue[packer.queue_head]);
			packer.queue_head = (packer.queue_head + 1) % QUEUE_SIZE;
			packer.queue_count--;
			pthread_mutex_unlock(&packer.lock);
			pack(path);
			pthread_mutex_lock(&packer.lock);
			continue;
		}
		{
			struct timespec until;

			clock_gettime(CLOCK_REALTIME, &until);
			until.tv_sec += SWAP_RETRY_SECONDS;
			pthread_cond_timedwait(&packer.wake, &packer.lock, &until);
		}
	}
	return NULL;
}

/* (with the lock held) the thread, made the first time it is wanted */
static void start(void)
{
	pthread_attr_t attributes;
	pthread_t thread;

	if (packer.started)
		return;
	packer.queue = calloc(QUEUE_SIZE, sizeof(*packer.queue));
	packer.known = calloc(KNOWN_SIZE, sizeof(*packer.known));
	if (!packer.queue || !packer.known)
	{
		free(packer.queue);
		free(packer.known);
		packer.queue = NULL;
		packer.known = NULL;
		return;
	}
	pthread_attr_init(&attributes);
	/* (Zstandard's highest levels want more than a small default stack) */
	pthread_attr_setstacksize(&attributes, 1024 * 1024);
	pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
	packer.started = pthread_create(&thread, &attributes, packer_main, NULL) == 0;
	pthread_attr_destroy(&attributes);
	if (!packer.started)
		host_logf(HOST_LOG_WARN, "packed maps: no thread to pack them");
}

static void copy_folder(char *to, const char *from)
{
	size_t length;

	snprintf(to, PATH_SIZE, "%s", from ? from : "");
	/* (without the separator it may end in: scan_folder adds one) */
	length = strlen(to);
	while (length > 1 && (to[length - 1] == '/' || to[length - 1] == '\\'))
		to[--length] = 0;
}

/* ---------- public: the guest's (port/android/host_imports.list) */

int host_packed_maps_configure(unsigned int mode, unsigned int maps_folder, unsigned int custom_maps_folder)
{
	const char *maps = maps_folder ? (const char *)(uintptr_t)maps_folder : "";
	const char *custom = custom_maps_folder ? (const char *)(uintptr_t)custom_maps_folder : "";

	if (mode > _mode_all)
		return 0;
	pthread_mutex_lock(&packer.lock);
	if ((int)mode != packer.mode)
		host_logf(HOST_LOG_INFO, "packed maps: %s", mode == _mode_all ? "every map is packed" :
			mode == _mode_loaded ? "maps are packed once loaded" : "no map is packed");
	if (mode == _mode_all && packer.mode != _mode_all)
		packer.scan_wanted = 1;
	packer.mode = (int)mode;
	copy_folder(packer.folders[0], maps);
	copy_folder(packer.folders[1], custom);
	if (mode != _mode_off)
		start();
	pthread_cond_signal(&packer.wake);
	pthread_mutex_unlock(&packer.lock);
	return 1;
}

int host_packed_maps_loaded(unsigned int path_address)
{
	const char *path = path_address ? (const char *)(uintptr_t)path_address : "";
	char file[PATH_SIZE];

	if (!path[0] || !ends_with(path, ".map"))
		return 0;
	snprintf(file, sizeof(file), "%s", path);
	pthread_mutex_lock(&packer.lock);
	if (packer.mode != _mode_off && packer.started && folder_of(file) >= 0)
		enqueue(file);
	pthread_mutex_unlock(&packer.lock);
	return 1;
}
