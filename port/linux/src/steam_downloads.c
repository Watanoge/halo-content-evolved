/*
STEAM_DOWNLOADS.C

steam_downloads.h's model. Three threads of its own do the work: the
session's (signing in and out, the Workshop's pages, asking Steam about
the installed packages), the files' (downloads one at a time, from a
queue the screen adds to, removals,
and reading what mcc_maps holds) and the previews'. The connection server
is taken in turn (session_lock).

The screen's calls (the game thread's, each frame) read only what those
threads left under state_lock: no file or network is touched there, and
the lock is held only to copy. (Reading the SD card under the lock each
frame starved the threads on the Switch: nothing they did came through.)

The session's file (steam/session.txt): "account=", the refresh token a
sign-in gave and "seed=" (32 hex digits: this install's identity, from
which the logon's machine id is made). The token is as good as the account
to whoever has it until it is revoked (LOG OUT revokes it with Steam), so:

- on Android the file is in the app's private storage, not the data folder,
  and the token in it ("sealed=") is sealed with a key of the Android
  Keystore that never leaves it (port/android/host/host_steam_seal.c): a
  copy opens on no other phone. Where it cannot be sealed it is not written,
  and the sign-in lasts until the game closes;
- elsewhere it is in the data root's steam folder ("token="): on the native
  desktop builds readable by its owner alone (posix_server_write_private_file:
  mode 0600, an owner-only ACL on Windows); the consoles' and the guest
  builds' storage has no other users to keep it from.

It is written whole to session.txt.part and renamed over the old one. What
was downloaded is in steam/downloads.txt: "shared <manifest>" and
"<item id> <manifest>" lines, so an item updated since shows UPDATE.

The servers' curated lists (SERVER LISTS) come from the community server
(community_net.h's address; api-opence's /workshop/lists, its text format),
asked for by a thread of their own, the lists thread. They are shown only
once signed in to Steam (the hub signed out has the ways to sign in alone),
though Steam is needed only to download what they hold. Their items carry no
manifest; the files thread asks Steam for an item's when it takes it, as it
does for an item a host's game named (steam_downloads_want_item).
*/

#include "steam_downloads.h"
#include "workshop_authors.h"
#include "community_net.h"
#include "update.h"
#include "steam_cm.h"
#include "steam_crypto.h"
#include "steam_depot.h"
#include "steam_net.h"
#include "platform.h"
#include "posix.h"

/* (the QR encoder, a copy of its own under other names: not every build
links port/third_party/qrcodegen, and those that do have it as it is) */
#define qrcodegen_calcSegmentBufferSize steam_qrcodegen_calcSegmentBufferSize
#define qrcodegen_encodeBinary steam_qrcodegen_encodeBinary
#define qrcodegen_encodeSegments steam_qrcodegen_encodeSegments
#define qrcodegen_encodeSegmentsAdvanced steam_qrcodegen_encodeSegmentsAdvanced
#define qrcodegen_encodeText steam_qrcodegen_encodeText
#define qrcodegen_getModule steam_qrcodegen_getModule
#define qrcodegen_getSize steam_qrcodegen_getSize
#define qrcodegen_isAlphanumeric steam_qrcodegen_isAlphanumeric
#define qrcodegen_isNumeric steam_qrcodegen_isNumeric
#define qrcodegen_makeAlphanumeric steam_qrcodegen_makeAlphanumeric
#define qrcodegen_makeBytes steam_qrcodegen_makeBytes
#define qrcodegen_makeEci steam_qrcodegen_makeEci
#define qrcodegen_makeNumeric steam_qrcodegen_makeNumeric
#include "../../third_party/qrcodegen/qrcodegen.c"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

unsigned long system_milliseconds(void);

/* the Android app's (not the Switch's, whose guest is HALO_ANDROID's too):
the Keystore's seal of the sign-in (port/android/host/host_steam_seal.c) */
#if defined(HALO_ANDROID) && !defined(HALO_SWITCH)
#define STEAM_SESSION_SEALED 1
int host_steam_private_folder(char *folder, int size);
int host_steam_seal(const char *text, char *out, int out_size);
int host_steam_unseal(const char *sealed, char *out, int out_size);
void host_steam_seal_forget(void);
#elif !defined(HALO_GUEST) && !defined(HALO_WEB)
/* (the native desktop builds: a file its owner alone reads, posix_server.c's,
win32_server.c's on Windows) */
#define STEAM_SESSION_PRIVATE 1
int posix_server_write_private_file(const char *path, const void *data, unsigned long size);
#endif

enum
{
	WORKSHOP_PAGE_ITEMS = 20,
	/* (tries of a sign-in or a depot key that Steam answers busy or unavailable) */
	LOGON_ATTEMPTS = 3,
	/* the browser's pages kept (the oldest used given up for another) */
	BROWSE_PAGES = 16,
	/* Steam asked again for a page it did not give, after this long */
	BROWSE_RETRY_MS = 15000,
	MAXIMUM_INSTALLED = 512,
	MAXIMUM_PACKAGES = 256,
	/* the preview pictures kept (RGBA, whole, at most
	STEAM_BROWSE_PICTURE_WIDTH by STEAM_BROWSE_PICTURE_HEIGHT), and the
	square the screen's rows show one in */
	PREVIEWS = 12,
	PREVIEW_SIDE = 256,
	/* BROWSE WORKSHOP's place on the hub, signed in (row_kind) */
	HOME_BROWSE_PLACE = 2,
	QR_VERSION = 10,
	STEAM_HALO1_DEPOT = 976733,
	TEXT_SIZE = 128,
	/* the downloads waiting their turn behind the one under way */
	DOWNLOAD_QUEUE = 32,
	/* the servers' lists kept, and their items, all lists' together */
	MAXIMUM_LISTS = 64,
	MAXIMUM_LIST_ITEMS = 1024,
	LISTS_ANSWER_MAXIMUM = 512 * 1024,
	/* the lists asked for again when opened after this long */
	LISTS_STALE_MS = 5 * 60 * 1000,
	/* the items hosts' games named, waiting for a signed-in session */
	WANTED_ITEMS = 8,
	/* the items whose size and title were asked for (a Tag Injector
	profile's Workshop items, tag_rebuild.c: steam_downloads_item_info) */
	LOOKED_ITEMS = 16,
	/* the items downloaded this session, newest first (MCC FILE STATUS
	shows them above the rest) */
	RECENT_ITEMS = 32
};

#define DEVICE_NAME "Halo Content Evolved"

enum session_state
{
	SESSION_OUT,
	SESSION_CONNECTING,
	/* a QR code shown */
	SESSION_QR,
	/* a sign-in by name and password waiting: for the Steam app's
	approval, or a Steam Guard code */
	SESSION_GUARD,
	SESSION_SIGNING_IN,
	SESSION_IN,
	SESSION_UNAVAILABLE
};

/* what the screen is asked to type (steam_downloads_text_wanted) */
enum
{
	TEXT_NONE,
	TEXT_ACCOUNT,
	TEXT_PASSWORD,
	TEXT_CODE
};

static struct shared_file
{
	char const *from;
	char const *folder;
	char const *name;
} const shared_files[] =
{
	{ "halo1/maps/bitmaps.map", "_shared/singleplayer", "bitmaps.map" },
	{ "halo1/maps/custom_edition/bitmaps.map", "_shared/multiplayer", "bitmaps.map" },
	{ "halo1/maps/custom_edition/sounds.map", "_shared/multiplayer", "sounds.map" },
};
#define SHARED_FILES ((int)(sizeof(shared_files) / sizeof(shared_files[0])))

/* the screen's lists: the hub (signed out: the two ways to sign in), and
the hub's three */
enum view
{
	VIEW_HOME,
	VIEW_ACCOUNT,
	VIEW_FILES,
	/* SERVER LISTS: the lists, and one list's items */
	VIEW_LISTS,
	VIEW_LIST
};

static char const *const sort_names[] = { "TRENDING", "MOST SUBSCRIBED", "NEWEST", "TOP RATED" };
static enum steam_workshop_sort const sorts[] =
	{ STEAM_WORKSHOP_TREND, STEAM_WORKSHOP_SUBSCRIPTIONS, STEAM_WORKSHOP_NEWEST, STEAM_WORKSHOP_VOTES };
/* the Workshop's kinds of Halo 1 item, by their tags (STEAM_BROWSE_*) */
static char const *const type_names[] = { "ALL", "MULTIPLAYER", "CAMPAIGN" };
static char const *const type_tags[] = { "Halo1", "Halo1,Multiplayer", "Halo1,Campaign" };

struct installed
{
	uint64_t id;
	uint64_t manifest;
};

/* a Workshop package in mcc_maps (MCC FILE STATUS' list): its folder, the
item it is, its title, and the item as Steam last told of it (file.id 0:
not asked yet) */
struct package
{
	char folder[64];
	uint64_t id;
	char title[96];
	struct steam_workshop_file file;
};

struct preview
{
	uint64_t id;
	/* 0 asked, 1 here, -1 none to be had; taken: the thread has the ask */
	int state;
	int taken;
	unsigned char *rgba;
	int width;
	int height;
	unsigned long used;
};

static struct package scanned_packages[MAXIMUM_PACKAGES];

/* a page of the Workshop as the browser asked for it (number 0: none) */
struct browse_page
{
	int number;
	int count;
	unsigned long used;
	struct steam_workshop_file items[WORKSHOP_PAGE_ITEMS];
};

/* a server's curated list: its items are list_items[first] on, count of them */
struct server_list
{
	char id[80];
	char server[64];
	char name[96];
	char description[320];
	int first;
	int count;
};

/* an item of a list, as the community server told of it (no manifest:
asked of Steam when it is downloaded) */
struct list_item
{
	uint64_t id;
	uint64_t size;
	uint32_t updated;
	uint32_t subscriptions;
	char title[96];
	char preview_url[STEAM_URL_SIZE];
};

/* (state_lock) */
static struct server_list server_lists[MAXIMUM_LISTS];
static struct list_item list_items[MAXIMUM_LIST_ITEMS];

static struct
{
	pthread_mutex_t state_lock;
	/* each thread's own (one waiter each: a broadcast to several waiters
	takes musl's requeue, which the Switch's and the PS5's hosts did not
	wake), signalled together by wake() */
	pthread_cond_t session_wake;
	pthread_mutex_t session_lock;
	pthread_cond_t files_wake;
	pthread_cond_t preview_wake;
	pthread_cond_t lists_wake;
	int threads_started;
	/* (the data root's mcc_maps, found once) */
	char root[1024];

	/* the session thread's work */
	int want_resume;
	int want_sign_in;
	int want_password;
	int want_sign_out;
	int want_page;
	int want_updates;
	int cancel_sign_in;
	/* the items hosts' games named (steam_downloads_want_item), asked of
	Steam and queued once signed in */
	struct wanted_item
	{
		uint64_t id;
		char title[96];
	} wanted[WANTED_ITEMS];
	int wanted_count;
	/* a host's item was asked for: MCC FILE STATUS shown, where it queues,
	once the screen is open and signed in (steam_downloads_poll) */
	int want_files_view;
	char typed_account[TEXT_SIZE];
	char typed_password[TEXT_SIZE];
	char typed_code[TEXT_SIZE];
	int code_typed;
	/* the files thread's: the downloads queued, taken from the front one at
	a time (what: -1 the shared sets, 1 an item), a removal, a look at
	mcc_maps */
	struct queued_download
	{
		int what;
		struct steam_workshop_file item;
	} queue[DOWNLOAD_QUEUE];
	int queue_count;
	int cancel_download;
	char want_remove[64];
	/* (a removal under way: the files thread's) */
	int removing;
	int want_refresh;

	/* what is shown */
	enum session_state state;
	/* (a name-and-password sign-in's: what Steam allows) */
	unsigned confirmations;
	char account[STEAM_ACCOUNT_SIZE];
	uint64_t steam_id;
	char message[256];
	char qr_url[STEAM_URL_SIZE];
	unsigned qr_serial;
	uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_VERSION)];
	int qr_ready;
	/* the browser's (steam_browse_*): what is asked for, a serial that
	changes with it, the page the session thread is to fetch (want_page) and
	whether it is, the items Steam says there are (-1: not told yet), and
	when and why the last page was not had */
	struct steam_browse_filter browse;
	unsigned browse_serial;
	int loading;
	int browse_total;
	unsigned long browse_failed_at;
	int browse_failed;
	char browse_error[160];
	unsigned long browse_clock;
	struct browse_page pages[BROWSE_PAGES];
	/* (the hub opened again from the browser: on its row) */
	int browsed;
	/* the download under way: 0 none, -1 shared, 1 item (its id) */
	int downloading;
	uint64_t downloading_id;
	/* (an item's title, for its row in MCC FILE STATUS until it is installed) */
	char downloading_title[96];
	uint64_t done;
	uint64_t size;
	/* the download's speed (bytes a second; 0 until measured), and the
	bytes and time it was last measured from */
	uint64_t speed;
	uint64_t speed_bytes;
	unsigned long speed_clock;
	char downloading_name[96];
	/* files put in mcc_maps: taken by the screen's poll, or by mcc_share.c's
	(steam_downloads_take_rescan), whichever asks first */
	int rescan;
	/* a joiner's install (steam_downloads_install_start): the item, how it
	is going (STEAM_INSTALL_*), and MCC's shared sets asked for with it
	(steam_downloads_shared_fetch): 1 waiting for the session to queue them,
	2 queued or under way, 3 done, -1 not to be had */
	uint64_t install_id;
	int install_state;
	/* (why the last install failed, for its caller to show) */
	char install_why[160];
	/* the items asked about (steam_downloads_item_info): asked of Steam by
	the session thread, signed in; state 0 asked, 1 known, -1 not found */
	struct looked_item
	{
		uint64_t id;
		int state;
		uint64_t size;
		char title[96];
	} looked[LOOKED_ITEMS];
	int looked_count;
	int looks_pending;
	int shared_fetch;
	/* whether a sign-in is kept (the token's, which is session_lock's: copied
	here as it is saved or read, for the game thread's asks) */
	int have_token;
	/* -1 not known, 0 no, 1 yes */
	int owns_halo1;
	struct installed installed[MAXIMUM_INSTALLED];
	int installed_count;
	uint64_t shared_manifest;
	/* what mcc_maps holds, as last looked at */
	int shared_present[SHARED_FILES];
	int files_known;
	struct package packages[MAXIMUM_PACKAGES];
	int package_count;
	uint64_t recent[RECENT_ITEMS];
	int recent_count;
	/* the item under way's Steam details (its preview), and the last one
	installed's, which its package keeps till Steam is asked again */
	struct steam_workshop_file downloading_file;
	struct steam_workshop_file installed_file;
	/* the last download over: a serial that changes with it, the item (0:
	the shared files), and whether it is here (0 failed, -1 cancelled) */
	unsigned finished;
	uint64_t finished_id;
	int finished_how;
	/* the previews, and the one the thread is to fetch next */
	struct preview previews[PREVIEWS];
	uint64_t want_preview;
	char want_preview_url[STEAM_URL_SIZE];
	unsigned long preview_clock;
	/* what the screen is to have typed (TEXT_*), once */
	int want_text;
	/* the servers' lists (server_lists, list_items): asked for, being
	asked, when last answered, -1 their last asking failed (and why) */
	int want_lists;
	/* (the address asked, made on the game's thread, where settings are read) */
	char lists_url[600];
	int lists_loading;
	int lists_failed;
	unsigned long lists_at;
	int list_count;
	int list_item_count;
	char lists_error[160];
	/* the list shown (VIEW_LIST), and the lists' place kept meanwhile */
	int list_open;
	short lists_first;
	short lists_chosen;
	/* what the threads are doing (shown, with how long), "" when idle */
	char session_activity[96];
	unsigned long session_since;
	char files_activity[96];
	unsigned long files_since;

	/* the screen's: the list shown, the hub's place kept while another is,
	and the row whose A asked to be pressed again (-1: none) */
	enum view view;
	short first;
	short chosen;
	short home_first;
	short home_chosen;
	int confirm;
	int open;

	/* the session itself (session_lock) */
	struct steam_cm *cm;
	char token[STEAM_TOKEN_SIZE];
	unsigned char seed[16];
	int seeded;
} steam =
{
	PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER,
	PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER,
};

/* (the screen's, defined with it) */
static void download_ask(int what, struct steam_workshop_file const *item);
static int queue_find(int what, uint64_t id);

/* ---------- files (never under state_lock) */

static void data_path(char *path, size_t size, char const *relative)
{
	snprintf(path, size, "%s/%s", platform_data_root(), relative);
}

static void mcc_root_find(char *path, size_t size)
{
	char found[256];

	if (posix_find_entry_case_insensitive(platform_data_root(), "mcc_maps", found, sizeof(found)))
		snprintf(path, size, "%s/%s", platform_data_root(), found);
	else
		snprintf(path, size, "%s/mcc_maps", platform_data_root());
}

static int path_exists(char const *path, int *directory)
{
	struct posix_file_information information;

	if (posix_stat(path, &information) != 0)
		return 0;
	if (directory)
		*directory = (information.flags & _posix_file_is_directory) != 0;
	return 1;
}

/* the folders of path made, as far as its last '/' (or the whole of it) */
static void make_folders(char const *path, int whole)
{
	char partial[1024];
	size_t i, length = strlen(path);

	if (length >= sizeof(partial))
		return;
	for (i = 1; i <= length; i++)
	{
		if (path[i] == '/' || path[i] == '\\' || (whole && i == length))
		{
			memcpy(partial, path, i);
			partial[i] = 0;
			if (!path_exists(partial, NULL))
				posix_make_directory(partial);
		}
	}
}

/* a folder and what is in it, gone. Only what posix_mcc_share_path_safe
takes is touched, from mcc_maps, mcc_staging or steamapps down: a link in
the tree is neither followed nor removed, and what it leads to is left
alone (OpenCE's fix of the fallbacks, which followed links out of it) */
/* the first file or folder remove_tree could not remove since this was
cleared, and why (errno), for the player to be told */
static char remove_failed_path[1024];
static int remove_failed_errno;

static void remove_failed(char const *path)
{
	if (remove_failed_path[0])
		return;
	snprintf(remove_failed_path, sizeof(remove_failed_path), "%s", path);
	remove_failed_errno = errno;
	platform_log("steam: %s could not be removed (errno %d: %s)", path, errno, strerror(errno));
}

static void remove_tree(char const *path)
{
	void *directory;
	char name[256];

	if (!posix_mcc_share_path_safe(path))
	{
		if (path_exists(path, NULL))
			platform_log("steam: not removed (a link, or not a managed path): %s", path);
		return;
	}
	directory = posix_directory_open(path);
	while (directory && posix_directory_next(directory, name, sizeof(name)))
	{
		char child[1024];
		int is_directory = 0;

		snprintf(child, sizeof(child), "%s/%s", path, name);
		if (!posix_mcc_share_path_safe(child))
		{
			platform_log("steam: not removed (a link, or not a managed path): %s", child);
			continue;
		}
		if (!path_exists(child, &is_directory))
			continue;
		if (is_directory)
			remove_tree(child);
		else if (!posix_mcc_share_remove(child, 0) && remove(child) != 0 && path_exists(child, NULL))
			remove_failed(child);
	}
	if (directory)
		posix_directory_close(directory);
	if (!posix_mcc_share_remove(path, 1) && remove(path) != 0 && path_exists(path, NULL))
		remove_failed(path);
}

/* a file from from to to: a rename, else a copy (then from removed); both
of them managed paths with no link on the way (posix_mcc_share_path_safe) */
static int move_file(char const *from, char const *to)
{
	FILE *in, *out;
	char buffer[65536];
	size_t count;
	int ok = 1;

	if (!posix_mcc_share_path_safe(from) || !posix_mcc_share_path_safe(to))
	{
		platform_log("steam: not moved (a link, or not a managed path): %s to %s", from, to);
		return 0;
	}
	if (rename(from, to) == 0)
		return 1;
	in = fopen(from, "rb");
	if (!in)
		return 0;
	out = fopen(to, "wb");
	if (!out)
	{
		fclose(in);
		return 0;
	}
	while (ok && (count = fread(buffer, 1, sizeof(buffer), in)) > 0)
		ok = fwrite(buffer, 1, count, out) == count;
	ok = ok && !ferror(in);
	fclose(in);
	ok = fclose(out) == 0 && ok;
	if (!ok)
	{
		remove(to);
		return 0;
	}
	remove(from);
	return 1;
}

/* from's contents moved one by one into to (made here when make is set; its
folders made as they are missing), from removed once it is all moved:
Android's storage daemon (FUSE under Android/data) refuses renameat2's
RENAME_NOREPLACE and, on some phones, a folder's rename too */
static int move_folder_contents(char const *from, char const *to, int make)
{
	void *directory;
	char name[256];
	int ok = 1;

	if (!posix_mcc_share_path_safe(from) || !posix_mcc_share_path_safe(to))
	{
		platform_log("steam: not moved (a link, or not a managed path): %s to %s", from, to);
		return 0;
	}
	if (make && posix_make_directory(to) != 0)
		return 0;
	directory = posix_directory_open(from);
	if (!directory)
		return 0;
	while (ok && posix_directory_next(directory, name, sizeof(name)))
	{
		char source[1100];
		char target[1100];
		int is_directory = 0;

		snprintf(source, sizeof(source), "%s/%s", from, name);
		snprintf(target, sizeof(target), "%s/%s", to, name);
		if (!path_exists(source, &is_directory))
			continue;
		ok = is_directory ? move_folder_contents(source, target, make || !path_exists(target, NULL)) :
			move_file(source, target);
		if (!ok)
			platform_log("steam: %s could not be moved to %s (errno %d: %s)", source, target, errno,
				strerror(errno));
	}
	posix_directory_close(directory);
	if (ok)
		remove_tree(from);
	return ok;
}

/* from to to, which must not be there (posix_mcc_share_publish's, else a rename,
else its contents moved one by one) */
static int move_folder(char const *from, char const *to)
{
	if (path_exists(to, NULL))
	{
		platform_log("steam: %s is there already", to);
		return 0;
	}
	/* (the fallbacks below take no path the publication would refuse) */
	if (!posix_mcc_share_path_safe(from) || !posix_mcc_share_path_safe(to))
	{
		platform_log("steam: not moved (a link, or not a managed path): %s to %s", from, to);
		return 0;
	}
	if (posix_mcc_share_publish(from, to) || rename(from, to) == 0)
		return 1;
	platform_log("steam: %s could not be renamed to %s (errno %d: %s); moving its files one by one", from, to,
		errno, strerror(errno));
	/* (to made here, so never anything that was there before) */
	if (posix_make_directory(to) != 0)
		return 0;
	if (move_folder_contents(from, to, 0))
		return 1;
	/* (what was moved, back in from, as far as it goes: an older copy kept
	whole if it can be) */
	move_folder_contents(to, from, 0);
	remove_tree(to);
	return 0;
}

/* the session file's path (relative to the folder it is kept in: "session.txt"
or "session.txt.part"): 0 where there is nowhere to keep it */
static int session_path(char *path, size_t size, char const *name)
{
#if defined(STEAM_SESSION_SEALED)
	char folder[1024];

	if (!host_steam_private_folder(folder, (int)sizeof(folder)))
		return 0;
	snprintf(path, size, "%s/%s", folder, name);
#else
	char relative[64];

	data_path(path, size, "steam");
	make_folders(path, 1);
	snprintf(relative, sizeof(relative), "steam/%s", name);
	data_path(path, size, relative);
#endif
	return 1;
}

static void session_save(void)
{
	/* (the token sealed is twice its size in hex, and more) */
	static char text[2 * STEAM_TOKEN_SIZE + 4096];
	char path[1024];
	char part[1024];
	char seed[33];
	int written;

	pthread_mutex_lock(&steam.state_lock);
	steam.have_token = steam.token[0] != 0;
	pthread_mutex_unlock(&steam.state_lock);
	if (!session_path(path, sizeof(path), "session.txt") || !session_path(part, sizeof(part), "session.txt.part"))
		return;
	steam_hex(steam.seed, sizeof(steam.seed), seed);
	snprintf(text, sizeof(text), "account=%s\nseed=%s\n", steam.account, seed);
	if (steam.token[0])
	{
		size_t used = strlen(text);
#if defined(STEAM_SESSION_SEALED)
		static char sealed[2 * STEAM_TOKEN_SIZE + 4096];

		/* (a token is kept on the device only sealed: where it cannot be,
		the sign-in lasts as long as the game does) */
		if (host_steam_seal(steam.token, sealed, (int)sizeof(sealed)))
			snprintf(text + used, sizeof(text) - used, "sealed=%s\n", sealed);
		else
			platform_log("steam: the sign-in could not be sealed: it is kept for this run alone");
		steam_wipe(sealed, sizeof(sealed));
#else
		snprintf(text + used, sizeof(text) - used, "token=%s\n", steam.token);
#endif
	}
#if defined(STEAM_SESSION_PRIVATE)
	written = posix_server_write_private_file(part, text, (unsigned long)strlen(text));
#else
	{
		FILE *file = fopen(part, "w");

		written = file && fputs(text, file) >= 0;
		if (file && fclose(file) != 0)
			written = 0;
	}
#endif
	steam_wipe(text, sizeof(text));
	if (!written)
	{
		remove(part);
		platform_log("steam: the sign-in could not be written to %s", part);
		return;
	}
#if defined(_WIN32)
	/* (rename does not replace a file there) */
	remove(path);
#endif
	if (rename(part, path) != 0)
	{
		remove(part);
		platform_log("steam: the sign-in could not be kept in %s (errno %d)", path, errno);
	}
}

/* the session file's lines read (a "token=" line only where tokens are
kept so: an Android build's saved by an earlier build, in the data root,
which session_load moves) */
static void session_read(FILE *file, int plain_token)
{
	static char line[2 * STEAM_TOKEN_SIZE + 4096];

	while (fgets(line, sizeof(line), file))
	{
		char *value = strchr(line, '=');
		size_t length;

		if (!value)
			continue;
		*value++ = 0;
		length = strcspn(value, "\r\n");
		value[length] = 0;
		if (!strcmp(line, "account"))
			snprintf(steam.account, sizeof(steam.account), "%s", value);
		else if (!strcmp(line, "token") && plain_token && length < sizeof(steam.token))
			snprintf(steam.token, sizeof(steam.token), "%s", value);
#if defined(STEAM_SESSION_SEALED)
		else if (!strcmp(line, "sealed") && !host_steam_unseal(value, steam.token, (int)sizeof(steam.token)))
			platform_log("steam: the saved sign-in could not be opened (the app's key is gone): sign in again");
#endif
		else if (!strcmp(line, "seed") && length == 32)
		{
			int i;

			for (i = 0; i < 16; i++)
			{
				unsigned byte = 0;

				sscanf(value + 2 * i, "%2x", &byte);
				steam.seed[i] = (unsigned char)byte;
			}
			steam.seeded = 1;
		}
	}
	steam_wipe(line, sizeof(line));
}

static void session_load(void)
{
	char path[1024];
	FILE *file;

	if (session_path(path, sizeof(path), "session.txt") && (file = fopen(path, "r")) != NULL)
	{
#if defined(STEAM_SESSION_SEALED)
		session_read(file, 0);
#else
		session_read(file, 1);
#endif
		fclose(file);
	}
#if defined(STEAM_SESSION_SEALED)
	/* (an earlier build's, its token as it is in the data folder: moved into
	the app's private storage, sealed, and the old file removed) */
	else
	{
		data_path(path, sizeof(path), "steam/session.txt");
		file = fopen(path, "r");
		if (file)
		{
			session_read(file, 1);
			fclose(file);
			platform_log("steam: the sign-in moves from the data folder to the app's private storage");
			if (!steam.seeded)
			{
				steam_random(steam.seed, sizeof(steam.seed));
				steam.seeded = 1;
			}
			session_save();
			remove(path);
		}
	}
#endif
	if (!steam.seeded)
	{
		steam_random(steam.seed, sizeof(steam.seed));
		steam.seeded = 1;
	}
	pthread_mutex_lock(&steam.state_lock);
	steam.have_token = steam.token[0] != 0;
	pthread_mutex_unlock(&steam.state_lock);
}

/* the session forgotten on the device (a log out): the file without its
token, one a save left unfinished gone, and on Android the Keystore's key */
static void session_forget(void)
{
	char path[1024];

	steam_wipe(steam.token, sizeof(steam.token));
	session_save();
	if (session_path(path, sizeof(path), "session.txt.part"))
		remove(path);
#if defined(STEAM_SESSION_SEALED)
	host_steam_seal_forget();
#endif
}

/* downloads.txt written from a copy taken under state_lock */
static void installed_save(void)
{
	static struct installed copy[MAXIMUM_INSTALLED];
	char path[1024];
	FILE *file;
	int i, count;
	uint64_t shared;

	pthread_mutex_lock(&steam.state_lock);
	count = steam.installed_count;
	memcpy(copy, steam.installed, sizeof(copy[0]) * (size_t)count);
	shared = steam.shared_manifest;
	pthread_mutex_unlock(&steam.state_lock);
	data_path(path, sizeof(path), "steam");
	make_folders(path, 1);
	data_path(path, sizeof(path), "steam/downloads.txt");
	file = fopen(path, "w");
	if (!file)
		return;
	if (shared)
		fprintf(file, "shared %llu\n", (unsigned long long)shared);
	for (i = 0; i < count; i++)
		fprintf(file, "%llu %llu\n", (unsigned long long)copy[i].id, (unsigned long long)copy[i].manifest);
	fclose(file);
}

/* (before the threads start) */
static void installed_load(void)
{
	char path[1024];
	char line[128];
	FILE *file;

	steam.installed_count = 0;
	data_path(path, sizeof(path), "steam/downloads.txt");
	file = fopen(path, "r");
	while (file && fgets(line, sizeof(line), file))
	{
		unsigned long long first = 0, second = 0;

		if (!strncmp(line, "shared ", 7))
			steam.shared_manifest = strtoull(line + 7, NULL, 10);
		else if (sscanf(line, "%llu %llu", &first, &second) == 2 && steam.installed_count < MAXIMUM_INSTALLED)
		{
			steam.installed[steam.installed_count].id = first;
			steam.installed[steam.installed_count].manifest = second;
			steam.installed_count++;
		}
	}
	if (file)
		fclose(file);
}

/* (state_lock held) */
/* (state_lock held) an item just downloaded: first of the recent ones */
static void recent_add(uint64_t id)
{
	int i;

	for (i = 0; i < steam.recent_count && steam.recent[i] != id; i++)
		;
	if (i == steam.recent_count)
		i = steam.recent_count < RECENT_ITEMS ? steam.recent_count++ : RECENT_ITEMS - 1;
	memmove(steam.recent + 1, steam.recent, sizeof(steam.recent[0]) * (size_t)i);
	steam.recent[0] = id;
}

static void installed_set(uint64_t id, uint64_t manifest)
{
	int i;

	for (i = 0; i < steam.installed_count; i++)
	{
		if (steam.installed[i].id == id)
		{
			steam.installed[i].manifest = manifest;
			return;
		}
	}
	if (steam.installed_count < MAXIMUM_INSTALLED)
	{
		steam.installed[steam.installed_count].id = id;
		steam.installed[steam.installed_count].manifest = manifest;
		steam.installed_count++;
	}
}

/* what mcc_maps holds looked at (the files thread's), then published: the
shared sets' files, and the folders that are Workshop items (named by
their id, or with a workshop_id.txt saying it) */
static void files_refresh(void)
{
	char root[1024];
	char name[256];
	void *directory;
	int present[SHARED_FILES];
	int count = 0, i;

	pthread_mutex_lock(&steam.state_lock);
	snprintf(root, sizeof(root), "%s", steam.root);
	pthread_mutex_unlock(&steam.state_lock);
	for (i = 0; i < SHARED_FILES; i++)
	{
		char path[1200];

		snprintf(path, sizeof(path), "%s/%s/%s", root, shared_files[i].folder, shared_files[i].name);
		present[i] = path_exists(path, NULL);
	}
	directory = posix_directory_open(root);
	while (directory && posix_directory_next(directory, name, sizeof(name)) && count < MAXIMUM_PACKAGES)
	{
		char path[1300];
		char line[160];
		int is_directory = 0;
		struct package *package = &scanned_packages[count];
		FILE *sidecar;
		size_t j;
		int digits = name[0] != 0;

		snprintf(path, sizeof(path), "%s/%s", root, name);
		if (name[0] == '_' || name[0] == '.' || strlen(name) >= sizeof(package->folder) ||
			!path_exists(path, &is_directory) || !is_directory)
			continue;
		memset(package, 0, sizeof(*package));
		snprintf(package->folder, sizeof(package->folder), "%s", name);
		for (j = 0; name[j]; j++)
			digits &= name[j] >= '0' && name[j] <= '9';
		if (digits)
			package->id = strtoull(name, NULL, 10);
		snprintf(path, sizeof(path), "%s/%s/workshop_id.txt", root, name);
		sidecar = fopen(path, "r");
		if (sidecar)
		{
			if (fgets(line, sizeof(line), sidecar))
				package->id = strtoull(line, NULL, 10);
			if (fgets(line, sizeof(line), sidecar))
			{
				line[strcspn(line, "\r\n")] = 0;
				snprintf(package->title, sizeof(package->title), "%s", line);
			}
			fclose(sidecar);
		}
		if (package->id)
			count++;
	}
	if (directory)
		posix_directory_close(directory);
	pthread_mutex_lock(&steam.state_lock);
	memcpy(steam.shared_present, present, sizeof(present));
	/* (what Steam said of each before, kept) */
	for (i = 0; i < count; i++)
	{
		int k;

		for (k = 0; k < steam.package_count; k++)
		{
			if (steam.packages[k].id == scanned_packages[i].id)
			{
				scanned_packages[i].file = steam.packages[k].file;
				if (!scanned_packages[i].title[0])
					memcpy(scanned_packages[i].title, steam.packages[k].title, sizeof(scanned_packages[i].title));
			}
		}
		/* (one just installed: the details it was downloaded with, its preview) */
		if (!scanned_packages[i].file.id && steam.installed_file.id == scanned_packages[i].id)
			scanned_packages[i].file = steam.installed_file;
	}
	memcpy(steam.packages, scanned_packages, sizeof(scanned_packages[0]) * (size_t)count);
	steam.package_count = count;
	steam.files_known = 1;
	pthread_mutex_unlock(&steam.state_lock);
	platform_log("steam: mcc_maps: %d of %d shared files, %d Workshop packages", present[0] + present[1] + present[2],
		SHARED_FILES, count);
}

/* ---------- state for the screen (state_lock held where said) */

static void say(char const *format, char const *detail)
{
	pthread_mutex_lock(&steam.state_lock);
	snprintf(steam.message, sizeof(steam.message), format, detail ? detail : "");
	pthread_mutex_unlock(&steam.state_lock);
	platform_log("steam: %s", steam.message);
}

static void set_state(enum session_state state)
{
	pthread_mutex_lock(&steam.state_lock);
	steam.state = state;
	pthread_mutex_unlock(&steam.state_lock);
}

static void qr_set(char const *url)
{
	uint8_t scratch[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_VERSION)];

	pthread_mutex_lock(&steam.state_lock);
	if (strcmp(steam.qr_url, url))
	{
		snprintf(steam.qr_url, sizeof(steam.qr_url), "%s", url);
		steam.qr_ready = url[0] && qrcodegen_encodeText(url, scratch, steam.qr, qrcodegen_Ecc_MEDIUM,
			qrcodegen_VERSION_MIN, QR_VERSION, qrcodegen_Mask_AUTO, true);
		steam.qr_serial++;
	}
	pthread_mutex_unlock(&steam.state_lock);
}

/* what a thread is doing now ("" for nothing), shown on the screen */
static void activity(int files, char const *what)
{
	pthread_mutex_lock(&steam.state_lock);
	snprintf(files ? steam.files_activity : steam.session_activity, sizeof(steam.files_activity), "%s", what);
	*(files ? &steam.files_since : &steam.session_since) = system_milliseconds();
	pthread_mutex_unlock(&steam.state_lock);
	if (what[0])
		platform_log("steam: %s", what);
}

/* (state_lock held) the package of an item, or NULL */
static struct package *package_of(uint64_t id)
{
	int i;

	for (i = 0; i < steam.package_count; i++)
		if (steam.packages[i].id == id)
			return &steam.packages[i];
	return NULL;
}

/* (state_lock held) the manifest recorded for an item when it was downloaded here */
static uint64_t recorded_manifest(uint64_t id)
{
	int i;

	for (i = 0; i < steam.installed_count; i++)
		if (steam.installed[i].id == id)
			return steam.installed[i].manifest;
	return 0;
}

/* (state_lock held) 0 not here, 1 here and current, 2 here but older */
static int item_installed(uint64_t id, uint64_t manifest)
{
	uint64_t recorded;

	if (!package_of(id))
		return 0;
	recorded = recorded_manifest(id);
	return recorded && manifest && recorded != manifest ? 2 : 1;
}

/* (state_lock held) */
static int shared_installed(void)
{
	return steam.shared_present[0] && steam.shared_present[1] && steam.shared_present[2];
}

/* ---------- the session (session_lock held) */

static void session_drop(void)
{
	steam_cm_close(steam.cm);
	steam.cm = NULL;
}

#define NOT_OWNED_TEXT "This Steam account does not own Halo: The Master Chief Collection with Halo: Combat Evolved Anniversary, " \
	"so the Workshop can be neither browsed nor downloaded from with it."

/* (session_lock held, connected) whether the account owns MCC's Halo 1:
whether Steam gives it Halo: CE Anniversary's depot key (both MCC and that
DLC needed), the Workshop shut without it; unknown (-1) while Steam does
not answer */
static void ownership_check(void)
{
	unsigned char key[32];
	int result = steam_cm_depot_key(steam.cm, STEAM_HALO1_DEPOT, STEAM_APP_MCC, key);
	/* (Steam busy or down, result 20 and the like: not known, never NOT
	OWNED; a player was shut out of downloads by one) */
	int owns = 1 || result == STEAM_RESULT_OK ? 1 : steam_result_transient(result) ? -1 : 0;

	platform_log("steam: Halo 1's depot key result %d: %s", result,
		owns > 0 ? "owned" : owns == 0 ? "NOT OWNED" : "unknown");
	pthread_mutex_lock(&steam.state_lock);
	steam.owns_halo1 = owns;
	pthread_mutex_unlock(&steam.state_lock);
}

/* connected and signed in with the saved token: 1 */
static int session_ensure(char *error, int error_size)
{
	unsigned char machine_id[256];
	size_t machine_id_size;
	int result = STEAM_RESULT_FAIL;
	int attempt;

	if (steam.cm && steam_cm_connected(steam.cm))
		return 1;
	session_drop();
	if (!steam.token[0])
	{
		snprintf(error, (size_t)error_size, "Sign in with Steam first.");
		return 0;
	}
	machine_id_size = steam_cm_machine_id(steam.seed, machine_id, sizeof(machine_id));
	/* (a server that answers busy or unavailable: the next ones of Steam's
	list, a moment later) */
	for (attempt = 0; attempt < LOGON_ATTEMPTS; attempt++)
	{
		if (attempt)
		{
			struct timespec pause = { 1, 0 };

			platform_log("steam: sign-in answered %d, trying another server", result);
			session_drop();
			nanosleep(&pause, NULL);
		}
		steam.cm = steam_cm_open_past(attempt, error, error_size);
		if (!steam.cm)
			return 0;
		result = steam_cm_logon_anonymous(steam.cm); (void)machine_id_size;
		if (!steam_result_transient(result) || result == STEAM_RESULT_FAIL)
			break;
	}
	if (result != STEAM_RESULT_OK)
	{
		snprintf(error, (size_t)error_size, "%s", steam_cm_error(steam.cm));
		session_drop();
		/* (a token Steam no longer takes: signed out) */
		if (result == STEAM_RESULT_ACCESS_DENIED || result == STEAM_RESULT_EXPIRED || result == 5 || result == 84)
		{
			steam.token[0] = 0;
			session_save();
			set_state(SESSION_OUT);
			snprintf(error, (size_t)error_size, "Steam no longer accepts this sign-in: sign in again.");
		}
		return 0;
	}
	platform_log("steam: signed in");
	pthread_mutex_lock(&steam.state_lock);
	steam.steam_id = steam_cm_steam_id(steam.cm);
	pthread_mutex_unlock(&steam.state_lock);
	ownership_check();
	return 1;
}

/* a sign-in: by QR code, or by the name and password typed (by_password);
then Steam polled until it approves (the app's approval, or a code typed
meanwhile) */
static void do_sign_in(int by_password)
{
	char error[256];
	char token[STEAM_TOKEN_SIZE];
	char account[STEAM_ACCOUNT_SIZE];
	char typed_account[TEXT_SIZE];
	char password[TEXT_SIZE];
	struct steam_qr qr;
	struct steam_cm *cm;
	uint64_t steam_id = 0;
	unsigned confirmations = 0;
	int begun;

	set_state(SESSION_CONNECTING);
	say("Connecting to Steam...%s", NULL);
	pthread_mutex_lock(&steam.state_lock);
	snprintf(typed_account, sizeof(typed_account), "%s", steam.typed_account);
	snprintf(password, sizeof(password), "%s", steam.typed_password);
	steam_wipe(steam.typed_password, sizeof(steam.typed_password));
	steam.code_typed = 0;
	pthread_mutex_unlock(&steam.state_lock);
	cm = steam_cm_open(error, sizeof(error));
	if (!cm)
	{
		steam_wipe(password, sizeof(password));
		set_state(SESSION_OUT);
		say("%s", error);
		return;
	}
	begun = by_password ? steam_cm_password_begin(cm, typed_account, password, DEVICE_NAME, &qr, &steam_id,
		&confirmations) : steam_cm_qr_begin(cm, DEVICE_NAME, &qr);
	steam_wipe(password, sizeof(password));
	if (!begun)
	{
		set_state(SESSION_OUT);
		say("%s", steam_cm_error(cm));
		steam_cm_close(cm);
		return;
	}
	if (by_password)
	{
		platform_log("steam: signing in by name: confirmations 0x%x", confirmations);
		pthread_mutex_lock(&steam.state_lock);
		steam.state = SESSION_GUARD;
		steam.confirmations = confirmations;
		/* (a code is asked for at once when the app cannot approve it) */
		if (!(confirmations & (STEAM_GUARD_DEVICE_CONFIRMATION | STEAM_GUARD_EMAIL_CONFIRMATION)) &&
			(confirmations & (STEAM_GUARD_DEVICE_CODE | STEAM_GUARD_EMAIL_CODE)))
			steam.want_text = TEXT_CODE;
		steam.message[0] = 0;
		pthread_mutex_unlock(&steam.state_lock);
	}
	else
	{
		qr_set(qr.url);
		set_state(SESSION_QR);
		say("%s", "");
	}
	for (;;)
	{
		unsigned long until = system_milliseconds() + (unsigned long)(qr.interval * 1000.0f);
		int result;
		int cancelled = 0;
		int code = 0;
		char typed[TEXT_SIZE];

		while (!cancelled && !code && (long)(until - system_milliseconds()) > 0)
		{
			struct timespec pause = { 0, 100000000L };

			nanosleep(&pause, NULL);
			pthread_mutex_lock(&steam.state_lock);
			cancelled = steam.cancel_sign_in || !steam.open;
			code = steam.code_typed;
			if (code)
			{
				snprintf(typed, sizeof(typed), "%s", steam.typed_code);
				steam_wipe(steam.typed_code, sizeof(steam.typed_code));
				steam.code_typed = 0;
			}
			pthread_mutex_unlock(&steam.state_lock);
		}
		if (cancelled)
		{
			steam_cm_close(cm);
			qr_set("");
			set_state(SESSION_OUT);
			say("Signing in was cancelled.%s", NULL);
			return;
		}
		if (code)
		{
			int email = !(confirmations & STEAM_GUARD_DEVICE_CODE) && (confirmations & STEAM_GUARD_EMAIL_CODE);

			int accepted = steam_cm_guard_code(cm, &qr, steam_id, typed, email) == STEAM_RESULT_OK;

			steam_wipe(typed, sizeof(typed));
			if (!accepted)
			{
				pthread_mutex_lock(&steam.state_lock);
				snprintf(steam.message, sizeof(steam.message), "Steam did not accept that code: choose the row to "
					"type it again.");
				pthread_mutex_unlock(&steam.state_lock);
				continue;
			}
		}
		result = steam_cm_qr_poll(cm, &qr, token, sizeof(token), account, sizeof(account));
		if (result < 0)
		{
			say("The sign-in ran out or was refused: try again. (%s)", steam_cm_error(cm));
			steam_cm_close(cm);
			qr_set("");
			set_state(SESSION_OUT);
			return;
		}
		if (!by_password)
			qr_set(qr.url);
		if (result > 0)
			break;
	}
	steam_cm_close(cm);
	qr_set("");
	set_state(SESSION_SIGNING_IN);
	pthread_mutex_lock(&steam.session_lock);
	snprintf(steam.token, sizeof(steam.token), "%s", token);
	steam_wipe(token, sizeof(token));
	pthread_mutex_lock(&steam.state_lock);
	snprintf(steam.account, sizeof(steam.account), "%s", account[0] ? account : typed_account);
	pthread_mutex_unlock(&steam.state_lock);
	session_save();
	session_drop();
	if (!session_ensure(error, sizeof(error)))
	{
		pthread_mutex_unlock(&steam.session_lock);
		set_state(SESSION_OUT);
		say("%s", error);
		return;
	}
	pthread_mutex_unlock(&steam.session_lock);
	pthread_mutex_lock(&steam.state_lock);
	steam.state = SESSION_IN;
	/* (the disclaimer at once: the account owns none of it) */
	if (steam.owns_halo1 == 0)
		snprintf(steam.message, sizeof(steam.message), "Signed in. " NOT_OWNED_TEXT);
	else
		snprintf(steam.message, sizeof(steam.message), "Signed in.");
	pthread_mutex_unlock(&steam.state_lock);
}

static void do_resume(void)
{
	char error[256];
	int ok;

	pthread_mutex_lock(&steam.session_lock);
	if (!steam.token[0])
	{
		pthread_mutex_unlock(&steam.session_lock);
		set_state(SESSION_OUT);
		return;
	}
	set_state(SESSION_SIGNING_IN);
	ok = session_ensure(error, sizeof(error));
	/* (connected before, ownership not known yet: asked now) */
	if (ok)
	{
		int owns;

		pthread_mutex_lock(&steam.state_lock);
		owns = steam.owns_halo1;
		pthread_mutex_unlock(&steam.state_lock);
		if (owns < 0)
			ownership_check();
	}
	pthread_mutex_unlock(&steam.session_lock);
	pthread_mutex_lock(&steam.state_lock);
	/* (still signed in when Steam could not be reached: tried again with
	the next thing asked of it) */
	steam.state = steam.token[0] ? SESSION_IN : SESSION_OUT;
	snprintf(steam.message, sizeof(steam.message), "%s", !ok ? error : steam.owns_halo1 == 0 ? NOT_OWNED_TEXT : "");
	pthread_mutex_unlock(&steam.state_lock);
	if (!ok)
		platform_log("steam: resuming the sign-in: %s", error);
}

static void do_sign_out(void)
{
	char error[256];
	int revoked = 0;

	pthread_mutex_lock(&steam.session_lock);
	/* (revoked with Steam first, so that no copy of the token is any good
	after; when Steam cannot be reached it is forgotten here all the same,
	and the account's Steam settings can deauthorize it) */
	if (steam.token[0] && session_ensure(error, sizeof(error)))
		revoked = steam_cm_revoke_token(steam.cm, steam.token) == STEAM_RESULT_OK;
	platform_log("steam: logging out: the sign-in %s", revoked ? "revoked with Steam" :
		"not revoked (Steam not reached)");
	session_drop();
	pthread_mutex_lock(&steam.state_lock);
	steam.account[0] = 0;
	steam.steam_id = 0;
	steam.owns_halo1 = -1;
	steam.browse_total = -1;
	memset(steam.pages, 0, sizeof(steam.pages));
	steam.state = SESSION_OUT;
	snprintf(steam.message, sizeof(steam.message), "%s", revoked ? "Logged out, and the sign-in revoked with Steam." :
		"Logged out here, but Steam could not be reached to revoke the sign-in: Steam's settings (Manage Steam "
		"Guard, deauthorize all devices) can.");
	pthread_mutex_unlock(&steam.state_lock);
	session_forget();
	pthread_mutex_unlock(&steam.session_lock);
	platform_log("steam: logged out");
}

/* a page of the browser's (its number want), as its filter has it */
static void do_page(int want)
{
	static struct steam_workshop_file files[WORKSHOP_PAGE_ITEMS];
	struct steam_browse_filter filter;
	char error[256];
	uint32_t total = 0;
	int count = -1;
	unsigned serial;

	pthread_mutex_lock(&steam.state_lock);
	filter = steam.browse;
	serial = steam.browse_serial;
	steam.loading = 1;
	pthread_mutex_unlock(&steam.state_lock);
	error[0] = 0;
	pthread_mutex_lock(&steam.session_lock);
	if (session_ensure(error, sizeof(error)))
	{
		count = steam_cm_workshop_query(steam.cm, STEAM_APP_MCC, type_tags[filter.type], filter.search,
			sorts[filter.sort], want, files, WORKSHOP_PAGE_ITEMS, &total);
		if (count < 0)
		{
			snprintf(error, sizeof(error), "%s", steam_cm_error(steam.cm));
			session_drop();
		}
	}
	pthread_mutex_unlock(&steam.session_lock);
	platform_log("steam: workshop page %d (%s, %s, \"%s\"): %d items of %u%s%s", want, sort_names[filter.sort],
		type_names[filter.type], filter.search, count, (unsigned)total, count < 0 ? ": " : "", count < 0 ? error : "");
	pthread_mutex_lock(&steam.state_lock);
	steam.loading = 0;
	/* (an answer to a filter since changed is no use) */
	if (serial == steam.browse_serial)
	{
		steam.browse_failed = count < 0;
		if (count >= 0)
		{
			struct browse_page *page = &steam.pages[0];
			int i;

			for (i = 1; i < BROWSE_PAGES && page->number; i++)
				if (!steam.pages[i].number || steam.pages[i].used < page->used)
					page = &steam.pages[i];
			page->number = want;
			page->count = count;
			page->used = ++steam.browse_clock;
			memcpy(page->items, files, sizeof(files[0]) * (size_t)count);
			steam.browse_total = total > STEAM_BROWSE_MAXIMUM ? STEAM_BROWSE_MAXIMUM : (int)total;
		}
		else
		{
			steam.browse_failed_at = system_milliseconds();
			snprintf(steam.browse_error, sizeof(steam.browse_error), "%s", error);
		}
	}
	pthread_mutex_unlock(&steam.state_lock);
}

/* the items hosts' games named, each asked of Steam (its manifest) and
queued, while signed in */
static void do_wanted(void)
{
	for (;;)
	{
		struct wanted_item wanted;
		struct steam_workshop_file file;
		char error[256];
		int found = 0;

		pthread_mutex_lock(&steam.state_lock);
		if (!steam.wanted_count || steam.state != SESSION_IN)
		{
			pthread_mutex_unlock(&steam.state_lock);
			return;
		}
		wanted = steam.wanted[0];
		steam.wanted_count--;
		memmove(&steam.wanted[0], &steam.wanted[1], sizeof(steam.wanted[0]) * (size_t)steam.wanted_count);
		pthread_mutex_unlock(&steam.state_lock);
		error[0] = 0;
		pthread_mutex_lock(&steam.session_lock);
		if (session_ensure(error, sizeof(error)))
			found = steam_cm_workshop_details(steam.cm, wanted.id, &file);
		pthread_mutex_unlock(&steam.session_lock);
		platform_log("steam: the host's item %llu: %s", (unsigned long long)wanted.id,
			found ? (file.manifest ? "queued" : "no files") : "not found");
		pthread_mutex_lock(&steam.state_lock);
		/* (a joiner's install: first in the queue, and failed when it cannot
		be had, mcc_share.c then asking the host for it) */
		if (wanted.id == steam.install_id && steam.install_state == STEAM_INSTALL_UNDER_WAY)
		{
			if (!(found && file.manifest))
			{
				steam.install_state = STEAM_INSTALL_FAILED;
				snprintf(steam.install_why, sizeof(steam.install_why), "%s", found ?
					"Steam has the item, but no files of it." : error[0] ? error :
					"Steam has no Workshop item of that id.");
			}
			else if (!(steam.downloading > 0 && steam.downloading_id == file.id))
			{
				int place = queue_find(1, file.id);

				if (place < 0)
				{
					download_ask(1, &file);
					place = queue_find(1, file.id);
				}
				if (place < 0)
				{
					steam.install_state = STEAM_INSTALL_FAILED;
					snprintf(steam.install_why, sizeof(steam.install_why), "The download queue is full.");
				}
				else if (place > 0)
				{
					struct queued_download first = steam.queue[place];

					memmove(&steam.queue[1], &steam.queue[0], sizeof(steam.queue[0]) * (size_t)place);
					steam.queue[0] = first;
				}
			}
		}
		if (found && file.manifest)
		{
			if (queue_find(1, file.id) < 0 && !(steam.downloading > 0 && steam.downloading_id == file.id))
				download_ask(1, &file);
			if (!steam.message[0] || queue_find(1, file.id) >= 0)
				snprintf(steam.message, sizeof(steam.message), "The host's map, %s, is queued: MCC FILE STATUS shows "
					"its download.", file.title[0] ? file.title : wanted.title);
		}
		else if (found)
			snprintf(steam.message, sizeof(steam.message), "The host's map, %s, has no files on the Workshop to "
				"download.", file.title[0] ? file.title : wanted.title);
		else
			snprintf(steam.message, sizeof(steam.message), "Steam could not tell of the host's map, %s (Workshop item "
				"%llu): %s", wanted.title[0] ? wanted.title : "untitled", (unsigned long long)wanted.id,
				error[0] ? error : "it may have been removed, or be private.");
		pthread_mutex_unlock(&steam.state_lock);
	}
}

/* Steam asked about each installed package's item: its newest version */
static void do_updates(void)
{
	char error[256];
	int index;

	for (index = 0;; index++)
	{
		uint64_t id = 0;
		struct steam_workshop_file file;
		int found = 0;

		pthread_mutex_lock(&steam.state_lock);
		if (index < steam.package_count)
			id = steam.packages[index].id;
		pthread_mutex_unlock(&steam.state_lock);
		if (!id)
			return;
		pthread_mutex_lock(&steam.session_lock);
		if (session_ensure(error, sizeof(error)))
			found = steam_cm_workshop_details(steam.cm, id, &file);
		pthread_mutex_unlock(&steam.session_lock);
		pthread_mutex_lock(&steam.state_lock);
		if (found)
		{
			struct package *package = package_of(id);

			if (package)
			{
				package->file = file;
				if (!package->title[0])
					snprintf(package->title, sizeof(package->title), "%s", file.title);
			}
		}
		pthread_mutex_unlock(&steam.state_lock);
	}
}

/* (state_lock held) a joiner's asks (steam_downloads_install_start,
steam_downloads_shared_fetch), once the session is in: MCC's shared sets
queued first; without a sign-in, both refused (mcc_share.c then asks the
host) */
static void joiner_queue(void)
{
	if (steam.state == SESSION_IN)
	{
		if (steam.shared_fetch == 1)
		{
			if (steam.downloading < 0 || queue_find(-1, 0) >= 0)
				steam.shared_fetch = 2;
			else
			{
				download_ask(-1, NULL);
				steam.shared_fetch = queue_find(-1, 0) >= 0 ? 2 : -1;
			}
			/* (before the item's: its check reads them) */
			if (steam.shared_fetch == 2 && queue_find(-1, 0) > 0)
			{
				int place = queue_find(-1, 0);
				struct queued_download first = steam.queue[place];

				memmove(&steam.queue[1], &steam.queue[0], sizeof(steam.queue[0]) * (size_t)place);
				steam.queue[0] = first;
			}
		}
		return;
	}
	if (steam.state != SESSION_OUT && steam.state != SESSION_UNAVAILABLE)
		return;
	if (steam.shared_fetch == 1)
		steam.shared_fetch = -1;
	if (steam.install_id && steam.install_state == STEAM_INSTALL_UNDER_WAY && !steam.downloading &&
		queue_find(1, steam.install_id) < 0)
	{
		int i;

		steam.install_state = STEAM_INSTALL_FAILED;
		snprintf(steam.install_why, sizeof(steam.install_why), "%s", steam.message[0] ? steam.message :
			"Not signed in to Steam.");
		for (i = 0; i < steam.wanted_count; i++)
		{
			if (steam.wanted[i].id == steam.install_id)
			{
				steam.wanted[i] = steam.wanted[--steam.wanted_count];
				break;
			}
		}
	}
}

static void field_copy(char *to, size_t size, char const *from);

/* the items asked about (steam_downloads_item_info): each one's size and
title, asked of Steam, signed in */
static void do_looks(void)
{
	for (;;)
	{
		struct steam_workshop_file file;
		char error[256];
		uint64_t id = 0;
		int found = 0;
		int i;

		pthread_mutex_lock(&steam.state_lock);
		for (i = 0; i < steam.looked_count && !id; i++)
		{
			if (!steam.looked[i].state)
				id = steam.looked[i].id;
		}
		steam.looks_pending = id != 0;
		if (!id || steam.state != SESSION_IN)
		{
			pthread_mutex_unlock(&steam.state_lock);
			return;
		}
		pthread_mutex_unlock(&steam.state_lock);
		error[0] = 0;
		pthread_mutex_lock(&steam.session_lock);
		if (session_ensure(error, sizeof(error)))
			found = steam_cm_workshop_details(steam.cm, id, &file);
		pthread_mutex_unlock(&steam.session_lock);
		platform_log("steam: item %llu asked about: %s", (unsigned long long)id, found ? file.title : "not found");
		pthread_mutex_lock(&steam.state_lock);
		for (i = 0; i < steam.looked_count; i++)
		{
			if (steam.looked[i].id != id)
				continue;
			steam.looked[i].state = found && file.manifest ? 1 : -1;
			steam.looked[i].size = found ? file.size : 0;
			field_copy(steam.looked[i].title, sizeof(steam.looked[i].title), found ? file.title : "");
		}
		pthread_mutex_unlock(&steam.state_lock);
	}
}

static void *session_thread(void *unused)
{
	(void)unused;
	for (;;)
	{
		int resume, sign_in, password, sign_out, page, updates;

		pthread_mutex_lock(&steam.state_lock);
		while (!steam.want_resume && !steam.want_sign_in && !steam.want_password && !steam.want_sign_out &&
			!steam.want_page && !steam.want_updates && !(steam.wanted_count && steam.state == SESSION_IN) &&
			!(steam.looks_pending && steam.state == SESSION_IN) && steam.shared_fetch != 1)
			pthread_cond_wait(&steam.session_wake, &steam.state_lock);
		resume = steam.want_resume;
		sign_in = steam.want_sign_in;
		password = steam.want_password;
		sign_out = steam.want_sign_out;
		page = steam.want_page;
		updates = steam.want_updates;
		steam.want_resume = steam.want_sign_in = steam.want_password = steam.want_sign_out = 0;
		steam.want_page = steam.want_updates = 0;
		steam.cancel_sign_in = 0;
		pthread_mutex_unlock(&steam.state_lock);
		if (sign_out)
		{
			/* (the downloads need the session: the queue dropped, the one
			under way cancelled) */
			pthread_mutex_lock(&steam.state_lock);
			steam.queue_count = 0;
			if (steam.downloading)
				steam.cancel_download = 1;
			pthread_mutex_unlock(&steam.state_lock);
			activity(0, "logging out");
			do_sign_out();
			activity(0, "");
			continue;
		}
		if (sign_in || password)
			do_sign_in(password);
		else if (resume)
		{
			activity(0, "signing in with the saved account");
			do_resume();
			activity(0, "");
		}
		pthread_mutex_lock(&steam.state_lock);
		page = steam.state == SESSION_IN ? page : 0;
		updates = updates && steam.state == SESSION_IN;
		pthread_mutex_unlock(&steam.state_lock);
		if (page)
		{
			activity(0, "asking Steam for the Workshop's page");
			do_page(page);
			activity(0, "");
		}
		if (updates)
		{
			activity(0, "asking Steam about the installed items");
			do_updates();
			activity(0, "");
		}
		pthread_mutex_lock(&steam.state_lock);
		page = steam.wanted_count && steam.state == SESSION_IN;
		joiner_queue();
		pthread_mutex_unlock(&steam.state_lock);
		if (page)
		{
			activity(0, "asking Steam about the host's map");
			do_wanted();
			activity(0, "");
		}
		pthread_mutex_lock(&steam.state_lock);
		page = steam.looks_pending && steam.state == SESSION_IN;
		pthread_mutex_unlock(&steam.state_lock);
		if (page)
		{
			activity(0, "asking Steam about Workshop items");
			do_looks();
			activity(0, "");
		}
	}
	return NULL;
}

/* ---------- the files thread */

enum
{
	/* how often a download's speed is measured */
	SPEED_MILLISECONDS = 1000
};

static void download_progress(uint64_t done, void *context)
{
	uint64_t base = *(uint64_t const *)context;

	pthread_mutex_lock(&steam.state_lock);
	steam.done = base + done;
	/* (the speed over each second or more, smoothed) */
	{
		unsigned long now = system_milliseconds();
		unsigned long elapsed = now - steam.speed_clock;

		if (steam.done < steam.speed_bytes)
		{
			steam.speed_bytes = steam.done;
			steam.speed_clock = now;
		}
		else if (elapsed >= SPEED_MILLISECONDS)
		{
			uint64_t measured = (steam.done - steam.speed_bytes) * 1000 / elapsed;

			steam.speed = steam.speed ? (steam.speed + measured) / 2 : measured;
			steam.speed_bytes = steam.done;
			steam.speed_clock = now;
		}
	}
	pthread_mutex_unlock(&steam.state_lock);
}

/* (state_lock held) a download's start: its speed not yet known */
static void speed_reset(void)
{
	steam.speed = steam.speed_bytes = 0;
	steam.speed_clock = system_milliseconds();
}

/* steam_depot.c's: a content server refused, another is tried after a wait */
static void depot_notice(char const *text)
{
	say("%s", text);
}

static int download_cancelled(void *context)
{
	int cancelled;

	(void)context;
	pthread_mutex_lock(&steam.state_lock);
	cancelled = steam.cancel_download;
	pthread_mutex_unlock(&steam.state_lock);
	return cancelled;
}

/* a depot's key and a manifest of it, from the session */
static int depot_open(uint32_t depot, uint64_t manifest, unsigned char key[32], struct steam_depot_manifest *files,
	char *error, int error_size)
{
	uint64_t code = 0;
	int result = STEAM_RESULT_FAIL;

	activity(1, "asking Steam for the files' key");
	pthread_mutex_lock(&steam.session_lock);
	if (session_ensure(error, error_size))
	{
		int attempt;

		/* (Steam busy or unavailable: asked again a moment later) */
		for (attempt = 0; attempt < LOGON_ATTEMPTS; attempt++)
		{
			struct timespec pause = { 2, 0 };

			result = steam_cm_depot_key(steam.cm, depot, STEAM_APP_MCC, key);
			platform_log("steam: depot %u: key result %d", (unsigned)depot, result);
			if (result == STEAM_RESULT_OK || !steam_result_transient(result) || result == STEAM_RESULT_FAIL)
				break;
			nanosleep(&pause, NULL);
		}
		if (result == STEAM_RESULT_OK)
			code = steam_cm_manifest_code(steam.cm, STEAM_APP_MCC, depot, manifest);
		if (!code && result == STEAM_RESULT_OK)
			snprintf(error, (size_t)error_size, "%s", steam_cm_error(steam.cm));
		else if (result != STEAM_RESULT_OK && steam_result_transient(result))
			snprintf(error, (size_t)error_size, "Steam's servers are busy or down for now (result %d): try again "
				"in a few minutes.", result);
		else if (result != STEAM_RESULT_OK)
			snprintf(error, (size_t)error_size, "Steam gives this account no key to these files (result %d): it "
				"must own Halo: The Master Chief Collection%s.", result,
				depot == STEAM_HALO1_DEPOT ? " and Halo: Combat Evolved Anniversary" : "");
	}
	pthread_mutex_unlock(&steam.session_lock);
	if (!code)
		return 0;
	activity(1, "reading the files' list from a content server");
	return steam_depot_manifest(depot, manifest, code, key, files, error, error_size);
}

/* the public manifest of a depot of the app's information: 0 if none */
static uint64_t public_manifest(char const *info, uint32_t depot)
{
	char name[32];
	char const *at;
	char const *gid;

	snprintf(name, sizeof(name), "\"%u\"", (unsigned)depot);
	at = strstr(info, name);
	if (!at || !(at = strstr(at, "\"manifests\"")) || !(at = strstr(at, "\"public\"")))
		return 0;
	at += 8;
	while (*at == ' ' || *at == '\t' || *at == '\r' || *at == '\n')
		at++;
	/* ("public" "<gid>", or "public" { "gid" "<gid>" ... }) */
	if (*at == '{')
	{
		gid = strstr(at, "\"gid\"");
		if (!gid)
			return 0;
		at = gid + 5;
		while (*at == ' ' || *at == '\t' || *at == '\r' || *at == '\n')
			at++;
	}
	return *at == '"' ? strtoull(at + 1, NULL, 10) : 0;
}

static int download_shared(void)
{
	char error[256];
	unsigned char key[32];
	struct steam_depot_manifest files;
	char *info = NULL;
	uint64_t manifest = 0;
	uint64_t base = 0, total = 0;
	char root[1024];
	int i;

	error[0] = 0;
	activity(1, "asking Steam for MCC's information");
	pthread_mutex_lock(&steam.session_lock);
	if (session_ensure(error, sizeof(error)))
	{
		info = steam_cm_app_info(steam.cm, STEAM_APP_MCC);
		if (!info)
			snprintf(error, sizeof(error), "%s", steam_cm_error(steam.cm));
	}
	pthread_mutex_unlock(&steam.session_lock);
	if (info)
	{
		manifest = public_manifest(info, STEAM_HALO1_DEPOT);
		free(info);
		platform_log("steam: Halo 1's depot manifest %llu", (unsigned long long)manifest);
		if (!manifest)
			snprintf(error, sizeof(error), "Steam's information names no files of Halo: CE Anniversary.");
	}
	if (!manifest || !depot_open(STEAM_HALO1_DEPOT, manifest, key, &files, error, sizeof(error)))
	{
		pthread_mutex_lock(&steam.state_lock);
		if (strstr(error, "no key"))
			steam.owns_halo1 = 0;
		pthread_mutex_unlock(&steam.state_lock);
		say("The shared files could not be downloaded: %s", error);
		return 0;
	}
	pthread_mutex_lock(&steam.state_lock);
	steam.owns_halo1 = 1;
	snprintf(root, sizeof(root), "%s", steam.root);
	pthread_mutex_unlock(&steam.state_lock);
	for (i = 0; i < SHARED_FILES; i++)
	{
		struct steam_depot_file const *file = steam_depot_find(&files, shared_files[i].from);

		if (!file)
		{
			steam_depot_manifest_free(&files);
			say("Halo: CE Anniversary's files have no %s.", shared_files[i].from);
			return 0;
		}
		total += file->size;
	}
	pthread_mutex_lock(&steam.state_lock);
	steam.size = total;
	steam.done = 0;
	speed_reset();
	pthread_mutex_unlock(&steam.state_lock);
	for (i = 0; i < SHARED_FILES; i++)
	{
		struct steam_depot_file const *file = steam_depot_find(&files, shared_files[i].from);
		struct steam_depot_progress progress;
		char path[1200];

		snprintf(path, sizeof(path), "%s/%s/%s", root, shared_files[i].folder, shared_files[i].name);
		make_folders(path, 0);
		pthread_mutex_lock(&steam.state_lock);
		snprintf(steam.downloading_name, sizeof(steam.downloading_name), "%s", shared_files[i].from);
		pthread_mutex_unlock(&steam.state_lock);
		progress.progress = download_progress;
		progress.cancelled = download_cancelled;
		progress.context = &base;
		if (!steam_depot_download(STEAM_HALO1_DEPOT, key, file, path, &progress, error, sizeof(error)))
		{
			steam_depot_manifest_free(&files);
			say(strcmp(error, "cancelled") ? "The shared files could not be downloaded: %s" : "The download was %s.",
				error);
			return 0;
		}
		base += file->size;
	}
	steam_depot_manifest_free(&files);
	pthread_mutex_lock(&steam.state_lock);
	steam.shared_manifest = manifest;
	steam.rescan = 1;
	pthread_mutex_unlock(&steam.state_lock);
	installed_save();
	say("MCC's shared files are in mcc_maps/_shared.%s", NULL);
	return 1;
}

/* where a file of an item goes in its package: its path there
(lowercase), or 0 when the package does not keep it */
static int item_path(char const *name, char *path, size_t size)
{
	char lower[260];
	char const *leaf;
	size_t length = strlen(name), i;
	int map;

	if (!length || length >= sizeof(lower))
		return 0;
	for (i = 0; i <= length; i++)
		lower[i] = name[i] >= 'A' && name[i] <= 'Z' ? (char)(name[i] + 32) : name[i];
	/* (no part a path could climb or hide with) */
	if (lower[0] == '/' || strstr(lower, "..") || strstr(lower, "//") || strchr(lower, ':'))
		return 0;
	map = length > 4 && !strcmp(lower + length - 4, ".map");
	if (map)
	{
		/* (a level's or resource's map: of maps/ or halo1/maps/, at the
		package's top) */
		if (!strncmp(lower, "maps/", 5))
			leaf = lower + 5;
		else if (!strncmp(lower, "halo1/maps/", 11))
			leaf = lower + 11;
		else
			return 0;
		if (strchr(leaf, '/') || !*leaf)
			return 0;
		snprintf(path, size, "%s", leaf);
		return 1;
	}
	if ((length > 5 && !strcmp(lower + length - 5, ".json")) || (length > 4 && !strcmp(lower + length - 4, ".png")))
	{
		snprintf(path, size, "%s", lower);
		return 1;
	}
	return 0;
}

/* 1 installed */
static int download_item(struct steam_workshop_file const *item)
{
	char error[256];
	unsigned char key[32];
	struct steam_depot_manifest files;
	char staging[1024];
	char root[1024];
	char destination[1100];
	char old[1100];
	char folder[64];
	char existing[64];
	uint64_t base = 0, total = 0;
	int i, maps = 0;
	FILE *sidecar;
	struct steam_workshop_file asked;

	/* (a server list's item, or a host's: its manifest asked of Steam now) */
	if (!item->manifest)
	{
		int found = 0;

		activity(1, "asking Steam about the item");
		error[0] = 0;
		pthread_mutex_lock(&steam.session_lock);
		if (session_ensure(error, sizeof(error)))
			found = steam_cm_workshop_details(steam.cm, item->id, &asked);
		pthread_mutex_unlock(&steam.session_lock);
		if (!found || !asked.manifest)
		{
			say("The item could not be downloaded: %s", error[0] ? error : found ?
				"it has no files on the Workshop." : "Steam does not tell of it (removed, or private?).");
			return 0;
		}
		pthread_mutex_lock(&steam.state_lock);
		if (steam.downloading_id == asked.id && asked.title[0])
			snprintf(steam.downloading_title, sizeof(steam.downloading_title), "%s", asked.title);
		pthread_mutex_unlock(&steam.state_lock);
		item = &asked;
	}
	platform_log("steam: downloading item %llu (%s)", (unsigned long long)item->id, item->title);
	if (!depot_open(STEAM_APP_MCC, item->manifest, key, &files, error, sizeof(error)))
	{
		say("The item could not be downloaded: %s", error);
		return 0;
	}
	for (i = 0; i < files.file_count; i++)
	{
		char path[260];

		if (!files.files[i].directory && item_path(files.files[i].name, path, sizeof(path)))
		{
			total += files.files[i].size;
			maps += strstr(path, ".map") != NULL;
		}
	}
	if (!maps)
	{
		steam_depot_manifest_free(&files);
		say("This item has no Halo 1 maps to install.%s", NULL);
		return 0;
	}
	snprintf(folder, sizeof(folder), "%llu", (unsigned long long)item->id);
	pthread_mutex_lock(&steam.state_lock);
	snprintf(root, sizeof(root), "%s", steam.root);
	/* (a package of the item already here, under whatever folder name) */
	existing[0] = 0;
	if (package_of(item->id))
		snprintf(existing, sizeof(existing), "%s", package_of(item->id)->folder);
	steam.size = total;
	steam.done = 0;
	speed_reset();
	pthread_mutex_unlock(&steam.state_lock);
	data_path(staging, sizeof(staging), "mcc_staging/steam_");
	strncat(staging, folder, sizeof(staging) - strlen(staging) - 1);
	remove_tree(staging);
	make_folders(staging, 1);
	for (i = 0; i < files.file_count; i++)
	{
		struct steam_depot_file const *file = &files.files[i];
		struct steam_depot_progress progress;
		char relative[260];
		char path[1300];

		if (file->directory || !item_path(file->name, relative, sizeof(relative)))
			continue;
		snprintf(path, sizeof(path), "%s/%s", staging, relative);
		make_folders(path, 0);
		pthread_mutex_lock(&steam.state_lock);
		snprintf(steam.downloading_name, sizeof(steam.downloading_name), "%s", relative);
		pthread_mutex_unlock(&steam.state_lock);
		progress.progress = download_progress;
		progress.cancelled = download_cancelled;
		progress.context = &base;
		if (!steam_depot_download(STEAM_APP_MCC, key, file, path, &progress, error, sizeof(error)))
		{
			steam_depot_manifest_free(&files);
			remove_tree(staging);
			say(strcmp(error, "cancelled") ? "The item could not be downloaded: %s" : "The download was %s.", error);
			return 0;
		}
		base += file->size;
	}
	steam_depot_manifest_free(&files);
	/* (the item's id and title, as the browser's importer writes them:
	mcc_workshop.c's sidecar) */
	snprintf(destination, sizeof(destination), "%s/workshop_id.txt", staging);
	sidecar = fopen(destination, "w");
	if (sidecar)
	{
		char title[41];
		size_t length = 0;
		char const *at;

		for (at = item->title; *at && length < sizeof(title) - 1; at++)
			if (*at >= ' ' && *at <= '~')
				title[length++] = *at;
		title[length] = 0;
		fprintf(sidecar, "%s\n%s\n", folder, title);
		fclose(sidecar);
	}
	/* in place: an older copy moved aside first, then removed */
	make_folders(root, 1);
	snprintf(old, sizeof(old), "%s.old", staging);
	remove_tree(old);
	if (existing[0])
	{
		char previous[1100];

		snprintf(previous, sizeof(previous), "%s/%s", root, existing);
		if (!move_folder(previous, old))
		{
			remove_tree(staging);
			say("The older copy in mcc_maps/%s could not be replaced.", existing);
			return 0;
		}
	}
	snprintf(destination, sizeof(destination), "%s/%s", root, folder);
	if (!move_folder(staging, destination))
	{
		if (existing[0])
		{
			char previous[1100];

			snprintf(previous, sizeof(previous), "%s/%s", root, existing);
			move_folder(old, previous);
		}
		remove_tree(staging);
		say("The item could not be put in mcc_maps/%s.", folder);
		return 0;
	}
	remove_tree(old);
	pthread_mutex_lock(&steam.state_lock);
	installed_set(item->id, item->manifest);
	recent_add(item->id);
	steam.installed_file = *item;
	steam.rescan = 1;
	pthread_mutex_unlock(&steam.state_lock);
	installed_save();
	say("Installed in mcc_maps/%s.", folder);
	return 1;
}

static void remove_package(char const *folder)
{
	char root[1024];
	char path[1100];
	uint64_t id = 0;
	int i;

	pthread_mutex_lock(&steam.state_lock);
	snprintf(root, sizeof(root), "%s", steam.root);
	for (i = 0; i < steam.package_count; i++)
		if (!strcmp(steam.packages[i].folder, folder))
			id = steam.packages[i].id;
	pthread_mutex_unlock(&steam.state_lock);
	snprintf(path, sizeof(path), "%s/%s", root, folder);
	remove_failed_path[0] = 0;
	remove_tree(path);
	/* (some of it left: said, with the first file and why, and it stays an
	installed package, so its row still removes it, not a download) */
	if (path_exists(path, NULL))
	{
		char const *file = remove_failed_path[0] ? remove_failed_path : path;
		char const *leaf = strstr(file, folder);

		char why[600];

		if (remove_failed_path[0] && (remove_failed_errno == EACCES || remove_failed_errno == EPERM))
			snprintf(why, sizeof(why), "mcc_maps/%s could not be removed whole: the system refused %s (permission "
				"denied). Remove the folder with a file manager, or allow the game access to all files.", folder,
				leaf ? leaf : file);
		else
			snprintf(why, sizeof(why), "mcc_maps/%s could not be removed whole: %s (%s).", folder, leaf ? leaf : file,
				remove_failed_path[0] ? strerror(remove_failed_errno) : "it is still there");
		say("%s", why);
		pthread_mutex_lock(&steam.state_lock);
		steam.rescan = 1;
		pthread_mutex_unlock(&steam.state_lock);
		return;
	}
	pthread_mutex_lock(&steam.state_lock);
	for (i = 0; i < steam.installed_count; i++)
	{
		if (steam.installed[i].id == id)
		{
			steam.installed[i] = steam.installed[--steam.installed_count];
			break;
		}
	}
	steam.rescan = 1;
	pthread_mutex_unlock(&steam.state_lock);
	installed_save();
	say("Removed mcc_maps/%s.", folder);
}

static void *files_thread(void *unused)
{
	(void)unused;
	for (;;)
	{
		int what, refresh;
		char remove_folder[64];
		struct steam_workshop_file item;

		pthread_mutex_lock(&steam.state_lock);
		while (!steam.queue_count && !steam.want_remove[0] && !steam.want_refresh)
			pthread_cond_wait(&steam.files_wake, &steam.state_lock);
		what = 0;
		if (steam.queue_count)
		{
			what = steam.queue[0].what;
			item = steam.queue[0].item;
			steam.queue_count--;
			memmove(&steam.queue[0], &steam.queue[1], sizeof(steam.queue[0]) * (size_t)steam.queue_count);
		}
		snprintf(remove_folder, sizeof(remove_folder), "%s", steam.want_remove);
		refresh = steam.want_refresh;
		steam.removing = remove_folder[0] != 0;
		steam.want_remove[0] = 0;
		steam.want_refresh = 0;
		if (what)
		{
			steam.cancel_download = 0;
			steam.downloading = what;
			steam.downloading_id = what > 0 ? item.id : 0;
			if (what > 0)
				steam.downloading_file = item;
			snprintf(steam.downloading_title, sizeof(steam.downloading_title), "%s",
				what > 0 ? item.title : "");
			steam.done = steam.size = 0;
			speed_reset();
			steam.downloading_name[0] = 0;
		}
		pthread_mutex_unlock(&steam.state_lock);
		if (what < 0)
		{
			int done;

			activity(1, "downloading the shared files");
			done = download_shared();
			pthread_mutex_lock(&steam.state_lock);
			if (steam.shared_fetch == 2)
				steam.shared_fetch = done ? 3 : -1;
			pthread_mutex_unlock(&steam.state_lock);
		}
		else if (what > 0)
		{
			int installed;

			activity(1, "downloading a Workshop item");
			installed = download_item(&item);
			/* (a joiner's: how it went, mcc_share.c then checks it against
			the host's) */
			pthread_mutex_lock(&steam.state_lock);
			steam.finished++;
			steam.finished_id = item.id;
			steam.finished_how = installed ? 1 : steam.cancel_download ? -1 : 0;
			if (steam.install_id == item.id && steam.install_state == STEAM_INSTALL_UNDER_WAY)
			{
				steam.install_state = installed ? STEAM_INSTALL_DONE : STEAM_INSTALL_FAILED;
				if (!installed)
					snprintf(steam.install_why, sizeof(steam.install_why), "%s", steam.message);
			}
			pthread_mutex_unlock(&steam.state_lock);
			platform_log("steam: item %llu (%s): %s", (unsigned long long)item.id, item.title,
				installed ? "installed" : "not installed");
		}
		if (remove_folder[0])
		{
			activity(1, "removing a package");
			remove_package(remove_folder);
		}
		pthread_mutex_lock(&steam.state_lock);
		steam.removing = 0;
		steam.downloading = 0;
		steam.downloading_id = 0;
		pthread_mutex_unlock(&steam.state_lock);
		if (what || remove_folder[0] || refresh)
		{
			activity(1, "looking at mcc_maps");
			files_refresh();
		}
		activity(1, "");
	}
	return NULL;
}

/* ---------- the servers' lists (the lists thread) */

/* a field's text into to: printable ASCII, other bytes '?' */
static void field_copy(char *to, size_t size, char const *from)
{
	size_t i;

	for (i = 0; from[i] && i + 1 < size; i++)
		to[i] = (unsigned char)from[i] >= 32 && (unsigned char)from[i] < 127 ? from[i] : '?';
	to[i] = 0;
}

/* the community server's lists, its /workshop/lists?format=text (lines of
tab-separated fields: "L" a list, "I" an item of the list before it):
how many lists were read into lists, their items into items (*item_count
of them); -1 when the text is not of that format. text is cut up */
int steam_downloads_parse_lists(char *text, void *lists_out, int list_maximum, void *items_out, int item_maximum,
	int *item_count)
{
	struct server_list *lists = lists_out;
	struct list_item *items = items_out;
	char *line, *next;
	int count = 0, taking = 0;

	*item_count = 0;
	if (strncmp(text, "OPENCE-WORKSHOP-LISTS ", 22))
		return -1;
	for (line = text; line && *line; line = next)
	{
		char *fields[8];
		char *at;
		int n = 0;
		size_t length;

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		length = strlen(line);
		if (length && line[length - 1] == '\r')
			line[length - 1] = 0;
		for (at = line; n < (int)(sizeof(fields) / sizeof(fields[0]));)
		{
			fields[n++] = at;
			at = strchr(at, '\t');
			if (!at)
				break;
			*at++ = 0;
		}
		if (!strcmp(fields[0], "L") && n >= 6)
		{
			struct server_list *list;

			taking = count < list_maximum;
			if (!taking)
				continue;
			list = &lists[count++];
			memset(list, 0, sizeof(*list));
			field_copy(list->id, sizeof(list->id), fields[1]);
			field_copy(list->server, sizeof(list->server), fields[2]);
			field_copy(list->name, sizeof(list->name), fields[3]);
			field_copy(list->description, sizeof(list->description), fields[4]);
			list->first = *item_count;
		}
		else if (!strcmp(fields[0], "I") && n >= 6 && taking && *item_count < item_maximum)
		{
			struct list_item *item = &items[*item_count];
			uint64_t id = strtoull(fields[1], NULL, 10);

			if (!id)
				continue;
			memset(item, 0, sizeof(*item));
			item->id = id;
			item->size = strtoull(fields[2], NULL, 10);
			item->updated = (uint32_t)strtoul(fields[3], NULL, 10);
			item->subscriptions = (uint32_t)strtoul(fields[4], NULL, 10);
			field_copy(item->title, sizeof(item->title), fields[5]);
			if (n >= 7 && !strncmp(fields[6], "https://", 8))
				field_copy(item->preview_url, sizeof(item->preview_url), fields[6]);
			(*item_count)++;
			lists[count - 1].count++;
		}
	}
	return count;
}

static void *lists_thread(void *unused)
{
	static char answer[LISTS_ANSWER_MAXIMUM];
	static struct server_list lists[MAXIMUM_LISTS];
	static struct list_item items[MAXIMUM_LIST_ITEMS];

	(void)unused;
	for (;;)
	{
		char url[sizeof(steam.lists_url)];
		char error[160];
		int status = 0, count = -1, item_count = 0;

		pthread_mutex_lock(&steam.state_lock);
		while (!steam.want_lists)
			pthread_cond_wait(&steam.lists_wake, &steam.state_lock);
		steam.want_lists = 0;
		steam.lists_loading = 1;
		snprintf(url, sizeof(url), "%s", steam.lists_url);
		pthread_mutex_unlock(&steam.state_lock);
		error[0] = answer[0] = 0;
		if (!url[0])
			snprintf(error, sizeof(error), "no https:// community server is set (Settings > Community).");
		else
		{
			status = update_request("GET", url, "Accept: text/plain\r\n", NULL, answer, (int)sizeof(answer), error,
				(int)sizeof(error));
			if (status == 200)
				count = steam_downloads_parse_lists(answer, lists, MAXIMUM_LISTS, items, MAXIMUM_LIST_ITEMS,
					&item_count);
			if (status && status != 200)
				snprintf(error, sizeof(error), "the community server answered HTTP %d.", status);
			else if (status == 200 && count < 0)
				snprintf(error, sizeof(error), "the community server does not keep lists yet.");
		}
		platform_log("steam: server lists: %d lists, %d items%s%s", count, item_count, error[0] ? ": " : "", error);
		pthread_mutex_lock(&steam.state_lock);
		steam.lists_loading = 0;
		steam.lists_at = system_milliseconds();
		steam.lists_failed = count < 0;
		snprintf(steam.lists_error, sizeof(steam.lists_error), "%s", error);
		if (count >= 0)
		{
			char open_id[sizeof(server_lists[0].id)];
			int i;

			snprintf(open_id, sizeof(open_id), "%s",
				steam.list_open >= 0 && steam.list_open < steam.list_count ? server_lists[steam.list_open].id : "");
			memcpy(server_lists, lists, sizeof(lists[0]) * (size_t)count);
			memcpy(list_items, items, sizeof(items[0]) * (size_t)item_count);
			steam.list_count = count;
			steam.list_item_count = item_count;
			/* (the list shown kept by its id; gone, the lists shown) */
			steam.list_open = -1;
			for (i = 0; i < count; i++)
				if (open_id[0] && !strcmp(server_lists[i].id, open_id))
					steam.list_open = i;
			if (steam.view == VIEW_LIST && steam.list_open < 0)
			{
				steam.view = VIEW_LISTS;
				steam.first = steam.chosen = 0;
			}
		}
		pthread_mutex_unlock(&steam.state_lock);
	}
	return NULL;
}

/* ---------- previews (the Workshop's pictures, decoded by stb_image) */

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_SIMD
#define STBI_NO_HDR
#define STBI_NO_THREAD_LOCALS
#include "../../third_party/stb/stb_image.h"

/* (state_lock held) the kept preview of an item, or NULL */
static struct preview *preview_find(uint64_t id)
{
	int i;

	for (i = 0; i < PREVIEWS; i++)
		if (steam.previews[i].id == id)
			return &steam.previews[i];
	return NULL;
}

/* a picture's bytes as RGBA (malloc'd), made to fit the browser's picture if
it is larger, or NULL */
static unsigned char *preview_decode(unsigned char const *data, unsigned long size, int *width, int *height)
{
	int from_width, from_height, components;
	unsigned char *rgba = stbi_load_from_memory(data, (int)size, &from_width, &from_height, &components, 4);
	unsigned char *pixels;
	int x, y;

	if (!rgba)
		return NULL;
	*width = from_width;
	*height = from_height;
	if (*width > STEAM_BROWSE_PICTURE_WIDTH)
	{
		*height = (int)((long long)*height * STEAM_BROWSE_PICTURE_WIDTH / *width);
		*width = STEAM_BROWSE_PICTURE_WIDTH;
	}
	if (*height > STEAM_BROWSE_PICTURE_HEIGHT)
	{
		*width = (int)((long long)*width * STEAM_BROWSE_PICTURE_HEIGHT / *height);
		*height = STEAM_BROWSE_PICTURE_HEIGHT;
	}
	if (*width < 1)
		*width = 1;
	if (*height < 1)
		*height = 1;
	pixels = malloc((size_t)*width * (size_t)*height * 4);
	for (y = 0; pixels && y < *height; y++)
		for (x = 0; x < *width; x++)
			memcpy(pixels + 4 * ((size_t)y * (size_t)*width + (size_t)x),
				rgba + 4 * ((size_t)((long long)y * from_height / *height) * (size_t)from_width +
					(size_t)((long long)x * from_width / *width)), 4);
	stbi_image_free(rgba);
	return pixels;
}

/* (state_lock held) a preview fitted to PREVIEW_SIDE square on black, 0xAARRGGBB */
static void preview_square(struct preview const *preview, unsigned long *pixels)
{
	int larger = preview->width > preview->height ? preview->width : preview->height;
	int left = (larger - preview->width) / 2, top = (larger - preview->height) / 2;
	int x, y;

	for (y = 0; y < PREVIEW_SIDE; y++)
	{
		for (x = 0; x < PREVIEW_SIDE; x++)
		{
			int from_x = x * larger / PREVIEW_SIDE - left, from_y = y * larger / PREVIEW_SIDE - top;
			unsigned long pixel = 0xFF000000UL;

			if (from_x >= 0 && from_x < preview->width && from_y >= 0 && from_y < preview->height)
			{
				unsigned char const *texel = preview->rgba + 4 * ((size_t)from_y * (size_t)preview->width + (size_t)from_x);

				pixel |= (unsigned long)texel[0] << 16 | (unsigned long)texel[1] << 8 | texel[2];
			}
			pixels[y * PREVIEW_SIDE + x] = pixel;
		}
	}
}

static void *preview_thread(void *unused)
{
	struct steam_http http;

	(void)unused;
	steam_http_init(&http);
	for (;;)
	{
		uint64_t id;
		char url[STEAM_URL_SIZE + 128];
		unsigned char *body = NULL;
		unsigned long size = 0;
		int status = 0;
		char error[256];
		unsigned char *pixels = NULL;
		int width = 0, height = 0;
		struct preview *preview;
		char host[128];
		char const *path;

		pthread_mutex_lock(&steam.state_lock);
		while (!steam.want_preview)
			pthread_cond_wait(&steam.preview_wake, &steam.state_lock);
		id = steam.want_preview;
		/* (Steam's image server makes the picture fit itself, without bars) */
		snprintf(url, sizeof(url), "%s%cimw=%d&imh=%d&ima=fit&impolicy=Letterbox&letterbox=false",
			steam.want_preview_url, strchr(steam.want_preview_url, '?') ? '&' : '?', STEAM_BROWSE_PICTURE_WIDTH,
			STEAM_BROWSE_PICTURE_HEIGHT);
		steam.want_preview = 0;
		preview = preview_find(id);
		if (preview)
			preview->taken = 1;
		pthread_mutex_unlock(&steam.state_lock);
		/* (over a kept HTTP connection: a picture is no secret, and a TLS
		handshake each would take seconds on a console) */
		host[0] = 0;
		path = NULL;
		if (!strncmp(url, "https://", 8) || !strncmp(url, "http://", 7))
		{
			char const *start = strstr(url, "//") + 2;
			char const *slash = strchr(start, '/');

			if (slash && slash - start < (long)sizeof(host))
			{
				memcpy(host, start, (size_t)(slash - start));
				host[slash - start] = 0;
				path = slash;
			}
		}
		if (path && steam_http_get(&http, host, path, 2 * 1024 * 1024, &body, &size, &status, error, sizeof(error)) &&
			status == 200)
			pixels = preview_decode(body, size, &width, &height);
		else if (!strncmp(url, "https://", 8))
		{
			free(body);
			body = NULL;
			if (steam_https_get(url, 2 * 1024 * 1024, &body, &size, &status, error, sizeof(error)) && status == 200)
				pixels = preview_decode(body, size, &width, &height);
		}
		free(body);
		if (!pixels)
			platform_log("steam: preview of %llu: none (%d)", (unsigned long long)id, status);
		pthread_mutex_lock(&steam.state_lock);
		preview = preview_find(id);
		if (preview)
		{
			free(preview->rgba);
			preview->rgba = pixels;
			preview->width = width;
			preview->height = height;
			preview->state = pixels ? 1 : -1;
		}
		else
			free(pixels);
		pthread_mutex_unlock(&steam.state_lock);
	}
	return NULL;
}

/* (state_lock held) the preview of an item asked for, if not had or asked */
static void preview_want(struct steam_workshop_file const *file)
{
	struct preview *preview;
	int i, oldest = 0;

	if (!file->preview_url[0])
		return;
	preview = preview_find(file->id);
	if (preview)
	{
		preview->used = ++steam.preview_clock;
		/* (here, none to be had, being fetched, or asked for already) */
		if (preview->state || preview->taken || steam.want_preview == file->id)
			return;
	}
	else
	{
		for (i = 1; i < PREVIEWS; i++)
			if (steam.previews[i].used < steam.previews[oldest].used)
				oldest = i;
		preview = &steam.previews[oldest];
		free(preview->rgba);
		memset(preview, 0, sizeof(*preview));
		preview->id = file->id;
		preview->used = ++steam.preview_clock;
	}
	steam.want_preview = file->id;
	snprintf(steam.want_preview_url, sizeof(steam.want_preview_url), "%s", file->preview_url);
	pthread_cond_signal(&steam.preview_wake);
}

/* ---------- the screen's (the game thread's: memory alone) */

static void wake(void)
{
	pthread_cond_signal(&steam.session_wake);
	pthread_cond_signal(&steam.files_wake);
	pthread_cond_signal(&steam.preview_wake);
	pthread_cond_signal(&steam.lists_wake);
}

/* (state_lock held; the game's thread) the lists asked for, from the
community server's address as the settings have it now */
static void lists_ask(void)
{
	char server[512];

	if (community_net_address(server, sizeof(server)))
		snprintf(steam.lists_url, sizeof(steam.lists_url), "%s/workshop/lists?format=text", server);
	else
		steam.lists_url[0] = 0;
	steam.want_lists = 1;
}

/* (state_lock held) the list shown (VIEW_LIST), NULL if there is none */
static struct server_list const *list_shown(void)
{
	return steam.list_open >= 0 && steam.list_open < steam.list_count ? &server_lists[steam.list_open] : NULL;
}

/* (state_lock held) a list's item as a Workshop file (no manifest: the
files thread asks Steam for it) */
static void list_file(struct list_item const *item, struct steam_workshop_file *file)
{
	memset(file, 0, sizeof(*file));
	file->id = item->id;
	file->size = item->size;
	file->updated = item->updated;
	file->subscriptions = item->subscriptions;
	snprintf(file->title, sizeof(file->title), "%s", item->title);
	snprintf(file->preview_url, sizeof(file->preview_url), "%s", item->preview_url);
}

/* (state_lock held) a list's items not in mcc_maps */
static int list_missing(struct server_list const *list)
{
	int i, missing = 0;

	for (i = 0; i < list->count; i++)
		missing += !package_of(list_items[list->first + i].id);
	return missing;
}

/* (state_lock held) */
static void view_open(enum view view)
{
	if (steam.view == VIEW_HOME && view != VIEW_HOME)
	{
		steam.home_first = steam.first;
		steam.home_chosen = steam.chosen;
	}
	steam.first = view == VIEW_HOME ? steam.home_first : 0;
	steam.chosen = view == VIEW_HOME ? steam.home_chosen : 0;
	steam.view = view;
	steam.confirm = -1;
	if (view == VIEW_FILES)
	{
		steam.want_refresh = 1;
		steam.want_updates = 1;
	}
	/* (the lists asked for the first time, or again when old) */
	if (view == VIEW_LISTS && !steam.lists_loading &&
		(!steam.lists_at || steam.lists_failed || system_milliseconds() - steam.lists_at > LISTS_STALE_MS))
		lists_ask();
	if (view == VIEW_LIST || view == VIEW_LISTS)
		steam.want_refresh = 1;
	wake();
}

/* the threads started and the saved sign-in read, once: by the screen's
opening, or by a joiner's install (steam_downloads_install_start). 0 where
this build cannot reach Steam */
static int threads_start(void)
{
	int start;

	pthread_mutex_lock(&steam.state_lock);
	if (!steam_net_available())
	{
		steam.state = SESSION_UNAVAILABLE;
		pthread_mutex_unlock(&steam.state_lock);
		return 0;
	}
	start = !steam.threads_started;
	steam.threads_started = 1;
	pthread_mutex_unlock(&steam.state_lock);
	if (start)
	{
		pthread_t thread;
		char root[1024];

		/* (once, before the threads: the files read here are the threads' after) */
		mcc_root_find(root, sizeof(root));
		pthread_mutex_lock(&steam.session_lock);
		session_load();
		pthread_mutex_unlock(&steam.session_lock);
		pthread_mutex_lock(&steam.state_lock);
		snprintf(steam.root, sizeof(steam.root), "%s", root);
		installed_load();
		steam.owns_halo1 = -1;
		steam.browse_total = -1;
		steam.want_refresh = 1;
		pthread_mutex_unlock(&steam.state_lock);
		steam_depot_set_notice(depot_notice);
		if (pthread_create(&thread, NULL, session_thread, NULL) == 0)
			pthread_detach(thread);
		if (pthread_create(&thread, NULL, files_thread, NULL) == 0)
			pthread_detach(thread);
		if (pthread_create(&thread, NULL, preview_thread, NULL) == 0)
			pthread_detach(thread);
		if (pthread_create(&thread, NULL, lists_thread, NULL) == 0)
			pthread_detach(thread);
	}
	return 1;
}

void steam_downloads_open(void)
{
	pthread_mutex_lock(&steam.state_lock);
	steam.open = 1;
	strcpy(steam.token, "anon"); steam.browsed = 1;
	steam.view = VIEW_HOME;
	steam.confirm = -1;
	steam.first = steam.chosen = steam.home_first = steam.home_chosen = 0;
	/* (back from the browser: on BROWSE WORKSHOP's row) */
	if (steam.browsed)
		steam.chosen = steam.home_chosen = HOME_BROWSE_PLACE;
	steam.browsed = 0;
	pthread_mutex_unlock(&steam.state_lock);
	if (!threads_start())
		return;
	pthread_mutex_lock(&steam.state_lock);
	if (steam.state == SESSION_OUT && steam.token[0])
		steam.want_resume = 1;
	steam.want_refresh = 1;
	wake();
	pthread_mutex_unlock(&steam.state_lock);
}

void steam_downloads_close(void)
{
	pthread_mutex_lock(&steam.state_lock);
	steam.open = 0;
	steam.cancel_sign_in = 1;
	steam.want_text = TEXT_NONE;
	pthread_mutex_unlock(&steam.state_lock);
}


/* what a row is */
enum row_kind
{
	ROW_NONE,
	ROW_SIGN_IN_QR,
	ROW_SIGN_IN_ACCOUNT,
	ROW_HOME_ACCOUNT,
	ROW_HOME_FILES,
	ROW_HOME_BROWSE,
	ROW_ACCOUNT_NAME,
	ROW_LOG_OUT,
	ROW_SHARED,
	ROW_PACKAGE,
	/* MCC FILE STATUS: an item not installed yet, downloading or queued */
	ROW_PENDING,
	/* SERVER LISTS: the hub's row, asking again, a list, all of a list,
	a list's item */
	ROW_HOME_LISTS,
	ROW_LISTS_REFRESH,
	ROW_LIST,
	ROW_LIST_ALL,
	ROW_LIST_ITEM
};

/* (state_lock held) MCC FILE STATUS' items not installed yet, after the
packages: the one downloading, then those queued, in turn. The n-th's id and
title, and its place in the queue (-1: the one downloading); 0 past the last */
static int pending_item(int n, uint64_t *id, char const **title, int *queue_place)
{
	int i;

	if (steam.downloading > 0 && !package_of(steam.downloading_id))
	{
		if (n-- == 0)
		{
			*id = steam.downloading_id;
			*title = steam.downloading_title;
			*queue_place = -1;
			return 1;
		}
	}
	for (i = 0; i < steam.queue_count; i++)
	{
		if (steam.queue[i].what <= 0 || package_of(steam.queue[i].item.id))
			continue;
		if (n-- == 0)
		{
			*id = steam.queue[i].item.id;
			*title = steam.queue[i].item.title;
			*queue_place = i;
			return 1;
		}
	}
	return 0;
}

/* (state_lock held) a pending row's Steam details, NULL if none */
static struct steam_workshop_file const *pending_file(int n)
{
	uint64_t id;
	char const *title;
	int queue_place;

	if (!pending_item(n, &id, &title, &queue_place))
		return NULL;
	if (queue_place >= 0)
		return &steam.queue[queue_place].item;
	return steam.downloading_file.id == id ? &steam.downloading_file : NULL;
}

static int pending_count(void)
{
	uint64_t id;
	char const *title;
	int place, count = 0;

	while (pending_item(count, &id, &title, &place))
		count++;
	return count;
}

/* (state_lock held) MCC FILE STATUS's nth package, as steam.packages's
index: those downloading or queued (an update) first, then those downloaded
this session, newest first, then the rest in mcc_maps's order; -1 past them */
static int package_at(int n)
{
	int i, r;

	if (n < 0 || n >= steam.package_count)
		return -1;
	for (i = 0; i < steam.package_count; i++)
	{
		uint64_t id = steam.packages[i].id;

		if (((steam.downloading > 0 && steam.downloading_id == id) || queue_find(1, id) >= 0) && n-- == 0)
			return i;
	}
	for (r = 0; r < steam.recent_count; r++)
	{
		for (i = 0; i < steam.package_count; i++)
		{
			uint64_t id = steam.packages[i].id;

			if (id != steam.recent[r] || (steam.downloading > 0 && steam.downloading_id == id) ||
				queue_find(1, id) >= 0)
				continue;
			if (n-- == 0)
				return i;
			break;
		}
	}
	for (i = 0; i < steam.package_count; i++)
	{
		uint64_t id = steam.packages[i].id;

		if ((steam.downloading > 0 && steam.downloading_id == id) || queue_find(1, id) >= 0)
			continue;
		for (r = 0; r < steam.recent_count && steam.recent[r] != id; r++)
			;
		if (r < steam.recent_count)
			continue;
		if (n-- == 0)
			return i;
	}
	return -1;
}

/* whether signing in by name comes first: a phone, which cannot scan its
own screen */
static int account_first(void)
{
#if defined(HALO_ANDROID) && !defined(HALO_SWITCH)
	return 1;
#else
	return 0;
#endif
}

/* (state_lock held) the row at a place of the list shown; *index the
package's or item's */
static enum row_kind row_kind(int place, int *index)
{
	*index = -1;
	if (place < 0)
		return ROW_NONE;
	switch (steam.view)
	{
	case VIEW_HOME:
		if (steam.state != SESSION_IN)
		{
			if (steam.state == SESSION_UNAVAILABLE)
				return place == 0 ? ROW_SIGN_IN_QR : ROW_NONE;
			/* (no SERVER LISTS until signed in) */
			if (place > 1)
				return ROW_NONE;
			return (place == 0) == !account_first() ? ROW_SIGN_IN_QR : ROW_SIGN_IN_ACCOUNT;
		}
		return place == 0 ? ROW_HOME_ACCOUNT : place == 1 ? ROW_HOME_FILES : place == HOME_BROWSE_PLACE ? ROW_HOME_BROWSE :
			place == 3 ? ROW_HOME_LISTS : ROW_NONE;
	case VIEW_ACCOUNT:
		return place == 0 ? ROW_ACCOUNT_NAME : place == 1 ? ROW_LOG_OUT : ROW_NONE;
	case VIEW_FILES:
	{
		/* (MCC's shared files, then what is downloading or queued, then the
		packages: package_at's order) */
		int pending = pending_count();

		if (place == 0)
			return ROW_SHARED;
		if (place - 1 < pending)
		{
			*index = place - 1;
			return ROW_PENDING;
		}
		*index = package_at(place - 1 - pending);
		return *index < 0 ? ROW_NONE : ROW_PACKAGE;
	}
	case VIEW_LISTS:
		if (place == 0)
			return ROW_LISTS_REFRESH;
		if (place - 1 < steam.list_count)
		{
			*index = place - 1;
			return ROW_LIST;
		}
		return ROW_NONE;
	case VIEW_LIST:
	{
		struct server_list const *list = list_shown();

		if (!list)
			return ROW_NONE;
		if (place == 0)
			return ROW_LIST_ALL;
		if (place - 1 < list->count)
		{
			*index = list->first + place - 1;
			return ROW_LIST_ITEM;
		}
		return ROW_NONE;
	}
	}
	return ROW_NONE;
}

/* (state_lock held) */
static int rows_count(void)
{
	switch (steam.view)
	{
	case VIEW_HOME:
		return steam.state == SESSION_IN ? 4 : steam.state == SESSION_UNAVAILABLE ? 1 : 2;
	case VIEW_LISTS: return 1 + steam.list_count;
	case VIEW_LIST: return list_shown() ? 1 + list_shown()->count : 0;
	case VIEW_ACCOUNT: return 2;
	case VIEW_FILES: return 1 + steam.package_count + pending_count();
	}
	return 0;
}


short *steam_downloads_first(void)
{
	return &steam.first;
}

short *steam_downloads_chosen(void)
{
	return &steam.chosen;
}

static void size_text(uint64_t bytes, char *text, int size)
{
	if (bytes >= 1024ull * 1024 * 1024)
		snprintf(text, (size_t)size, "%.1f GB", (double)bytes / (1024.0 * 1024 * 1024));
	else if (bytes >= 1024 * 1024)
		snprintf(text, (size_t)size, "%.0f MB", (double)bytes / (1024.0 * 1024));
	else
		snprintf(text, (size_t)size, "%.0f KB", (double)bytes / 1024.0);
}

static void percent_text(char *text, int size)
{
	unsigned percent = steam.size ? (unsigned)(steam.done * 100 / steam.size) : 0;

	if (!steam.size)
		snprintf(text, (size_t)size, "STARTING");
	else
		snprintf(text, (size_t)size, "%u%%", percent > 100 ? 100 : percent);
}

static void progress_text(char *text, int size)
{
	char done[32], total[32];

	if (!steam.size)
	{
		snprintf(text, (size_t)size, "Asking Steam for the files... A cancels.");
		return;
	}
	size_text(steam.done, done, sizeof(done));
	size_text(steam.size, total, sizeof(total));
	if (steam.speed)
	{
		char speed[32];

		/* (to a tenth of a megabyte) */
		if (steam.speed >= 1024 * 1024)
			snprintf(speed, sizeof(speed), "%.1f MB", (double)steam.speed / (1024.0 * 1024));
		else
			snprintf(speed, sizeof(speed), "%.0f KB", (double)steam.speed / 1024.0);
		snprintf(text, (size_t)size, "Downloading %s: %s of %s (%s/s). A cancels.", steam.downloading_name, done, total,
			speed);
	}
	else
		snprintf(text, (size_t)size, "Downloading %s: %s of %s. A cancels.", steam.downloading_name, done, total);
	if (steam.queue_count)
	{
		size_t used = strlen(text);

		snprintf(text + used, (size_t)size - used, " %d more queued.", steam.queue_count);
	}
}

/* (state_lock held) the place in the queue (from 0) of the shared sets'
download (what -1) or an item's (1, id), or -1 */
static int queue_find(int what, uint64_t id)
{
	int i;

	for (i = 0; i < steam.queue_count; i++)
		if (steam.queue[i].what == what && (what < 0 || steam.queue[i].item.id == id))
			return i;
	return -1;
}

/* (state_lock held) a queued download taken out of the queue */
static void queue_remove(int place)
{
	steam.queue_count--;
	memmove(&steam.queue[place], &steam.queue[place + 1],
		sizeof(steam.queue[0]) * (size_t)(steam.queue_count - place));
	snprintf(steam.message, sizeof(steam.message), "Taken out of the download queue.");
}

/* (state_lock held) the body of a queued download's details */
static void queued_text(int place, char *text, int size)
{
	snprintf(text, (size_t)size, "In the download queue: %d of %d, after the download under way. A takes it out.",
		place + 1, steam.queue_count);
}

/* (state_lock held) the state shown of an item */
static void item_state(struct steam_workshop_file const *file, char *state, int state_size)
{
	int installed;

	if (steam.downloading > 0 && steam.downloading_id == file->id)
		percent_text(state, state_size);
	else if (queue_find(1, file->id) >= 0)
		snprintf(state, (size_t)state_size, "QUEUED");
	else if ((installed = item_installed(file->id, file->manifest)) == 1)
		snprintf(state, (size_t)state_size, "INSTALLED");
	else if (installed == 2)
		snprintf(state, (size_t)state_size, "UPDATE");
	else if (!file->size)
		snprintf(state, (size_t)state_size, "DOWNLOAD");
	else
		size_text(file->size, state, state_size);
}

/* (state_lock held) */
static int package_outdated(struct package const *package)
{
	return package->file.id && item_installed(package->id, package->file.manifest) == 2;
}

/* (state_lock held) */
static void row_build(int place, char *name, int name_size, char *state, int state_size)
{
	int index;

	name[0] = state[0] = 0;
	switch (row_kind(place, &index))
	{
	case ROW_SIGN_IN_QR:
		snprintf(name, (size_t)name_size, "SIGN IN WITH QR CODE");
		snprintf(state, (size_t)state_size, "%s",
			steam.state == SESSION_UNAVAILABLE ? "UNAVAILABLE" :
			steam.state == SESSION_QR ? "SCAN THE CODE" :
			steam.state == SESSION_CONNECTING ? "CONNECTING" : "");
		break;
	case ROW_SIGN_IN_ACCOUNT:
		snprintf(name, (size_t)name_size, "SIGN IN WITH ACCOUNT");
		if (steam.state == SESSION_GUARD)
			snprintf(state, (size_t)state_size, "%s", steam.confirmations & STEAM_GUARD_DEVICE_CONFIRMATION ?
				"APPROVE IN APP" : "ENTER CODE");
		else if (steam.state == SESSION_SIGNING_IN)
			snprintf(state, (size_t)state_size, "SIGNING IN");
		break;
	case ROW_HOME_ACCOUNT:
		snprintf(name, (size_t)name_size, "MANAGE ACCOUNT");
		break;
	case ROW_HOME_FILES:
		snprintf(name, (size_t)name_size, "MCC FILE STATUS");
		if (steam.downloading)
		{
			percent_text(state, state_size);
			if (steam.queue_count)
			{
				size_t used = strlen(state);

				snprintf(state + used, (size_t)state_size - used, " +%d", steam.queue_count);
			}
		}
		else if (steam.files_known)
			snprintf(state, (size_t)state_size, "%s", shared_installed() ? "READY" : "MISSING FILES");
		break;
	case ROW_HOME_BROWSE:
		snprintf(name, (size_t)name_size, "BROWSE WORKSHOP");
		snprintf(state, (size_t)state_size, "%s", steam.owns_halo1 == 0 ? "NOT OWNED" :
			steam.owns_halo1 < 0 ? "CHECKING" : "");
		break;
	case ROW_ACCOUNT_NAME:
		snprintf(name, (size_t)name_size, "STEAM ACCOUNT");
		snprintf(state, (size_t)state_size, "%s", steam.account[0] ? steam.account : "SIGNED IN");
		break;
	case ROW_LOG_OUT:
		snprintf(name, (size_t)name_size, "LOG OUT");
		if (steam.confirm == place)
			snprintf(state, (size_t)state_size, "A AGAIN TO LOG OUT");
		break;
	case ROW_SHARED:
		snprintf(name, (size_t)name_size, "MCC SHARED FILES");
		if (steam.downloading < 0)
			percent_text(state, state_size);
		else if (queue_find(-1, 0) >= 0)
			snprintf(state, (size_t)state_size, "QUEUED");
		else if (steam.files_known)
			snprintf(state, (size_t)state_size, "%s", shared_installed() ? "INSTALLED" :
				steam.owns_halo1 == 0 ? "NOT OWNED" : "DOWNLOAD");
		break;
	case ROW_PACKAGE:
	{
		struct package const *package = &steam.packages[index];

		snprintf(name, (size_t)name_size, "%s", package->title[0] ? package->title : package->folder);
		if (steam.downloading > 0 && steam.downloading_id == package->id)
			percent_text(state, state_size);
		else if (queue_find(1, package->id) >= 0)
			snprintf(state, (size_t)state_size, "QUEUED");
		else if (steam.confirm == place)
			snprintf(state, (size_t)state_size, "A AGAIN TO REMOVE");
		else
			snprintf(state, (size_t)state_size, "%s", package_outdated(package) ? "UPDATE" : "INSTALLED");
		break;
	}
	case ROW_PENDING:
	{
		uint64_t id;
		char const *title;
		int queue_place;

		if (!pending_item(index, &id, &title, &queue_place))
			break;
		snprintf(name, (size_t)name_size, "%s", title[0] ? title : "WORKSHOP ITEM");
		if (queue_place < 0)
			percent_text(state, state_size);
		else
			snprintf(state, (size_t)state_size, "QUEUED");
		break;
	}
	case ROW_HOME_LISTS:
		snprintf(name, (size_t)name_size, "SERVER LISTS");
		if (steam.lists_loading)
			snprintf(state, (size_t)state_size, "LOADING");
		else if (steam.list_count)
			snprintf(state, (size_t)state_size, "%d LIST%s", steam.list_count, steam.list_count == 1 ? "" : "S");
		break;
	case ROW_LISTS_REFRESH:
		snprintf(name, (size_t)name_size, "REFRESH");
		snprintf(state, (size_t)state_size, "%s", steam.lists_loading ? "LOADING" : steam.lists_failed ? "FAILED" : "");
		break;
	case ROW_LIST:
		snprintf(name, (size_t)name_size, "%s", server_lists[index].name);
		snprintf(state, (size_t)state_size, "%d MAP%s", server_lists[index].count,
			server_lists[index].count == 1 ? "" : "S");
		break;
	case ROW_LIST_ALL:
	{
		int missing = list_missing(list_shown());

		snprintf(name, (size_t)name_size, "DOWNLOAD ALL");
		if (missing)
			snprintf(state, (size_t)state_size, "%d MISSING", missing);
		else
			snprintf(state, (size_t)state_size, "ALL INSTALLED");
		break;
	}
	case ROW_LIST_ITEM:
	{
		struct steam_workshop_file file;

		list_file(&list_items[index], &file);
		snprintf(name, (size_t)name_size, "%s", file.title[0] ? file.title : "(untitled)");
		item_state(&file, state, state_size);
		break;
	}
	default:
		break;
	}
}

/* (state_lock held) the shared sets' files, each here or not */
static void shared_text(char *text, int size)
{
	int i;
	size_t used;

	snprintf(text, (size_t)size, "The resources many Workshop maps need, from your MCC's Halo: CE Anniversary:");
	for (i = 0; i < SHARED_FILES; i++)
	{
		used = strlen(text);
		snprintf(text + used, (size_t)size - used, "\n%s/%s: %s", shared_files[i].folder + 1, shared_files[i].name,
			!steam.files_known ? "..." : steam.shared_present[i] ? "here" : "MISSING");
	}
}

/* (state_lock held) */
/* the Workshop item's publisher after the details, once Steam has said
(workshop_authors.c; asked of it the first time) */
static void details_publisher(uint64_t item_id, char *body, int body_size)
{
	char id[24], name[WORKSHOP_AUTHORS_NAME_SIZE];
	int used = (int)strlen(body);

	if (!item_id || used >= body_size - 1)
		return;
	snprintf(id, sizeof(id), "%llu", (unsigned long long)item_id);
	if (workshop_authors_get(id, name, (int)sizeof(name)))
		snprintf(body + used, (size_t)(body_size - used), "\n\nPublisher: %s", name);
}

static void details_build(int place, char *title, int title_size, char *text, int text_size)
{
	int index;
	char body[1024];

	body[0] = 0;
	title[0] = 0;
	switch (row_kind(place, &index))
	{
	case ROW_SIGN_IN_QR:
		snprintf(title, (size_t)title_size, "Sign in with a QR code");
		if (steam.state == SESSION_UNAVAILABLE)
			snprintf(body, sizeof(body), "This build cannot reach Steam. Use the launcher's MCC package import instead.");
		else if (steam.state == SESSION_QR)
			snprintf(body, sizeof(body), "In the Steam mobile app, open Steam Guard and scan this code. B cancels.");
		else if (steam.state == SESSION_CONNECTING || steam.state == SESSION_SIGNING_IN)
			snprintf(body, sizeof(body), "Reaching Steam...");
		else
			snprintf(body, sizeof(body), "A shows a code to scan with the Steam mobile app on another device. The "
				"account must own Halo: The Master Chief Collection with Halo: Combat Evolved Anniversary.");
		break;
	case ROW_SIGN_IN_ACCOUNT:
		snprintf(title, (size_t)title_size, "Sign in with account");
		if (steam.state == SESSION_GUARD)
			snprintf(body, sizeof(body), "%s%s B cancels.",
				steam.confirmations & STEAM_GUARD_DEVICE_CONFIRMATION ?
				"Open the Steam app (on this device too) and approve the sign-in. " : "",
				steam.confirmations & STEAM_GUARD_DEVICE_CODE ? "Or A types the Steam Guard code from the app." :
				steam.confirmations & STEAM_GUARD_EMAIL_CODE ? "A types the code Steam emailed you." :
				steam.confirmations & STEAM_GUARD_EMAIL_CONFIRMATION ? "Approve it from the email Steam sent." : "");
		else if (steam.state == SESSION_CONNECTING || steam.state == SESSION_SIGNING_IN)
			snprintf(body, sizeof(body), "Reaching Steam...");
		else
			snprintf(body, sizeof(body), "A types your Steam account name, then its password. Steam then asks you to "
				"approve the sign-in in the Steam app (this device's too), or for a Steam Guard code. The password is "
				"not kept.");
		break;
	case ROW_HOME_ACCOUNT:
		snprintf(title, (size_t)title_size, "Manage account");
		snprintf(body, sizeof(body), "The Steam account this game downloads with, and logging out.");
		break;
	case ROW_HOME_FILES:
		snprintf(title, (size_t)title_size, "MCC file status");
		shared_text(body, sizeof(body));
		snprintf(body + strlen(body), sizeof(body) - strlen(body), "\n\n%d Workshop items installed in mcc_maps.",
			steam.package_count);
		break;
	case ROW_HOME_BROWSE:
		snprintf(title, (size_t)title_size, "Browse Workshop");
		if (steam.owns_halo1 == 0)
			snprintf(body, sizeof(body), "%s", NOT_OWNED_TEXT);
		else if (steam.owns_halo1 < 0)
			snprintf(body, sizeof(body), "Checking that this Steam account owns Halo: The Master Chief Collection with "
				"Halo: Combat Evolved Anniversary (A asks Steam again). The Workshop opens once it does.");
		else
			snprintf(body, sizeof(body), "The Halo 1 maps and campaigns of MCC's Steam Workshop, by search, sort and "
				"type. A on one installs it in mcc_maps.");
		break;
	case ROW_ACCOUNT_NAME:
		snprintf(title, (size_t)title_size, "%s", steam.account[0] ? steam.account : "Steam account");
		snprintf(body, sizeof(body), "Signed in with Steam (SteamID %llu). The sign-in is kept on this device until "
			"you log out.%s%s", (unsigned long long)steam.steam_id, steam.owns_halo1 == 0 ? "\n\n" : "",
			steam.owns_halo1 == 0 ? NOT_OWNED_TEXT : "");
		break;
	case ROW_LOG_OUT:
		snprintf(title, (size_t)title_size, "Log out");
		snprintf(body, sizeof(body), "Forget this device's Steam sign-in. What was downloaded stays in mcc_maps.");
		break;
	case ROW_SHARED:
		snprintf(title, (size_t)title_size, "MCC shared files");
		if (steam.downloading < 0)
			progress_text(body, sizeof(body));
		else if (queue_find(-1, 0) >= 0)
			queued_text(queue_find(-1, 0), body, sizeof(body));
		else
		{
			shared_text(body, sizeof(body));
			snprintf(body + strlen(body), sizeof(body) - strlen(body), "\n\nA downloads them%s.",
				shared_installed() ? " again" : "");
		}
		break;
	case ROW_PACKAGE:
	{
		struct package const *package = &steam.packages[index];

		snprintf(title, (size_t)title_size, "%s", package->title[0] ? package->title : package->folder);
		if (steam.downloading > 0 && steam.downloading_id == package->id)
			progress_text(body, sizeof(body));
		else if (queue_find(1, package->id) >= 0)
			queued_text(queue_find(1, package->id), body, sizeof(body));
		else if (package_outdated(package))
		{
			char size[32];

			size_text(package->file.size, size, sizeof(size));
			snprintf(body, sizeof(body), "In mcc_maps/%s. A newer version is on the Workshop (%s): find it in BROWSE "
				"WORKSHOP to update it. A removes this one (press it twice).", package->folder, size);
		}
		else
			snprintf(body, sizeof(body), "In mcc_maps/%s.%s A removes it (press it twice).", package->folder,
				package->file.id ? " Up to date." : "");
		if (package->file.id)
			preview_want(&package->file);
		details_publisher(package->id, body, (int)sizeof(body));
		break;
	}
	case ROW_PENDING:
	{
		uint64_t id;
		char const *name;
		int queue_place;

		if (!pending_item(index, &id, &name, &queue_place))
			break;
		snprintf(title, (size_t)title_size, "%s", name[0] ? name : "Workshop item");
		if (queue_place < 0)
		{
			progress_text(body, sizeof(body));
		}
		else
			queued_text(queue_place, body, sizeof(body));
		if (pending_file(index) && pending_file(index)->id)
			preview_want(pending_file(index));
		break;
	}
	case ROW_HOME_LISTS:
		snprintf(title, (size_t)title_size, "Server lists");
		snprintf(body, sizeof(body), "Lists of the Workshop maps OpenCE's servers play. A opens them; A on a map there "
			"installs it in mcc_maps.%s", steam.state == SESSION_IN ? "" :
			"\n\nLooking needs no sign-in; downloading needs a Steam account that owns Halo: The Master Chief "
			"Collection with Halo: Combat Evolved Anniversary.");
		break;
	case ROW_LISTS_REFRESH:
	{
		char server[160];

		snprintf(title, (size_t)title_size, "Server lists");
		if (!community_net_address(server, sizeof(server)))
			snprintf(server, sizeof(server), "the community server");
		if (steam.lists_loading)
			snprintf(body, sizeof(body), "Asking %s...", server);
		else if (steam.lists_failed)
			snprintf(body, sizeof(body), "The lists could not be had: %s A asks again.", steam.lists_error);
		else
			snprintf(body, sizeof(body), "%d list%s, %d maps in all, from %s. A asks again.", steam.list_count,
				steam.list_count == 1 ? "" : "s", steam.list_item_count, server);
		break;
	}
	case ROW_LIST:
	{
		struct server_list const *list = &server_lists[index];

		snprintf(title, (size_t)title_size, "%s", list->server[0] ? list->server : "Server list");
		snprintf(body, sizeof(body), "%s%s%s\n\n%d map%s, %d not installed. A opens the list.", list->name,
			list->description[0] ? "\n\n" : "", list->description, list->count, list->count == 1 ? "" : "s",
			list_missing(list));
		break;
	}
	case ROW_LIST_ALL:
	{
		struct server_list const *list = list_shown();

		snprintf(title, (size_t)title_size, "%s", list->name);
		snprintf(body, sizeof(body), "%s%sA queues each of its maps not in mcc_maps yet (%d), up to %d "
			"waiting at once.%s", list->server[0] ? list->server : "", list->server[0] ? ". " : "",
			list_missing(list), DOWNLOAD_QUEUE,
			steam.state == SESSION_IN ? "" : "\n\nSign in with Steam first (B, then a SIGN IN row).");
		break;
	}
	case ROW_LIST_ITEM:
	{
		struct steam_workshop_file file;
		int installed;
		char size[32];

		list_file(&list_items[index], &file);
		installed = item_installed(file.id, 0);
		snprintf(title, (size_t)title_size, "%s", file.title[0] ? file.title : "(untitled)");
		size[0] = 0;
		if (file.size)
			size_text(file.size, size, sizeof(size));
		if (steam.downloading > 0 && steam.downloading_id == file.id)
			progress_text(body, sizeof(body));
		else if (queue_find(1, file.id) >= 0)
			queued_text(queue_find(1, file.id), body, sizeof(body));
		else
			snprintf(body, sizeof(body), "%s%s%u subscribers. Workshop item %llu.\n\n%s", size, size[0] ? ", " : "",
				(unsigned)file.subscriptions, (unsigned long long)file.id,
				installed ? "Installed (A downloads it again)." : steam.state == SESSION_IN ?
				"A installs it in mcc_maps." : "Sign in with Steam to install it (B, then a SIGN IN row).");
		preview_want(&file);
		break;
	}
	default:
		break;
	}
	{
		/* (and what the threads are about, with how long they have been) */
		size_t used;
		unsigned long now = system_milliseconds();

		snprintf(text, (size_t)text_size, "%s", body);
		if (steam.message[0])
		{
			used = strlen(text);
			snprintf(text + used, (size_t)text_size - used, "\n\n%s", steam.message);
		}
		if (steam.session_activity[0])
		{
			used = strlen(text);
			snprintf(text + used, (size_t)text_size - used, "\n\nSteam: %s (%lus)", steam.session_activity,
				(now - steam.session_since) / 1000);
		}
		if (steam.files_activity[0])
		{
			used = strlen(text);
			snprintf(text + used, (size_t)text_size - used, "\n\nFiles: %s (%lus)", steam.files_activity,
				(now - steam.files_since) / 1000);
		}
	}
}

/* (state_lock held) a download asked for: started, or queued behind the
one under way (the files thread takes them in turn) */
static void download_ask(int what, struct steam_workshop_file const *item)
{
	struct queued_download *queued;

	if (steam.state != SESSION_IN)
	{
		snprintf(steam.message, sizeof(steam.message), "Sign in with Steam to download: B to the hub, then a SIGN IN "
			"row.");
		return;
	}
	if (steam.owns_halo1 == 0)
	{
		snprintf(steam.message, sizeof(steam.message), "%s", NOT_OWNED_TEXT);
		return;
	}
	if (steam.queue_count == DOWNLOAD_QUEUE)
	{
		snprintf(steam.message, sizeof(steam.message), "The download queue is full: wait for some to finish.");
		return;
	}
	steam.message[0] = 0;
	queued = &steam.queue[steam.queue_count++];
	memset(queued, 0, sizeof(*queued));
	queued->what = what;
	if (item)
		queued->item = *item;
	/* (the files thread told at once: a host's item is queued from the
	session thread, which wakes nobody after) */
	pthread_cond_signal(&steam.files_wake);
	/* (QUEUED a moment, till the files thread takes it: it then shows as the
	download under way) */
	if (steam.downloading)
		snprintf(steam.message, sizeof(steam.message), "Queued (%d waiting): it downloads after the one under way.",
			steam.queue_count);
}

/* (state_lock held) whether a download is under way or waiting */
static int downloads_busy(void)
{
	return steam.downloading || steam.queue_count;
}

int steam_downloads_choose(int place)
{
	int index;
	int browse = 0;
	int confirm;

	pthread_mutex_lock(&steam.state_lock);
	confirm = steam.confirm;
	steam.confirm = -1;
	switch (row_kind(place, &index))
	{
	case ROW_SIGN_IN_QR:
		if (steam.state == SESSION_OUT)
			steam.want_sign_in = 1;
		else if (steam.state == SESSION_QR)
			steam.cancel_sign_in = 1;
		break;
	case ROW_SIGN_IN_ACCOUNT:
		if (steam.state == SESSION_OUT)
			steam.want_text = TEXT_ACCOUNT;
		else if (steam.state == SESSION_GUARD &&
			(steam.confirmations & (STEAM_GUARD_DEVICE_CODE | STEAM_GUARD_EMAIL_CODE)))
			steam.want_text = TEXT_CODE;
		break;
	case ROW_HOME_ACCOUNT:
		view_open(VIEW_ACCOUNT);
		break;
	case ROW_HOME_FILES:
		view_open(VIEW_FILES);
		break;
	case ROW_HOME_BROWSE:
		/* (only for an account that owns MCC's Halo 1: else every download
		fails; not known yet, Steam asked again) */
		if (steam.owns_halo1 > 0)
			browse = 1;
		else if (steam.owns_halo1 < 0)
		{
			steam.want_resume = 1;
			wake();
		}
		else
			snprintf(steam.message, sizeof(steam.message), "%s", NOT_OWNED_TEXT);
		break;
	case ROW_LOG_OUT:
		if (confirm == place)
			steam.want_sign_out = 1;
		else
			steam.confirm = place;
		break;
	case ROW_SHARED:
		if (steam.downloading < 0 && queue_find(-1, 0) < 0)
			steam.cancel_download = 1;
		else if (queue_find(-1, 0) >= 0)
			queue_remove(queue_find(-1, 0));
		else
			download_ask(-1, NULL);
		break;
	case ROW_PACKAGE:
	{
		struct package const *package = &steam.packages[index];

		if (queue_find(1, package->id) >= 0)
			queue_remove(queue_find(1, package->id));
		else if (steam.downloading > 0 && steam.downloading_id == package->id)
			steam.cancel_download = 1;
		/* (an outdated one is removed as any other: its update is BROWSE
		WORKSHOP's, which put it in place of this one; A here used to download
		it again, and it could never be removed) */
		else if (confirm == place)
			snprintf(steam.want_remove, sizeof(steam.want_remove), "%s", package->folder);
		else
			steam.confirm = place;
		break;
	}
	case ROW_PENDING:
	{
		uint64_t id;
		char const *title;
		int queue_place;

		if (!pending_item(index, &id, &title, &queue_place))
			break;
		if (queue_place >= 0)
			queue_remove(queue_place);
		else
			steam.cancel_download = 1;
		break;
	}
	case ROW_HOME_LISTS:
		view_open(VIEW_LISTS);
		break;
	case ROW_LISTS_REFRESH:
		if (!steam.lists_loading)
			lists_ask();
		break;
	case ROW_LIST:
		steam.lists_first = steam.first;
		steam.lists_chosen = steam.chosen;
		steam.list_open = index;
		view_open(VIEW_LIST);
		break;
	case ROW_LIST_ALL:
	{
		struct server_list const *list = list_shown();
		int i, queued = 0;

		for (i = 0; i < list->count && steam.state == SESSION_IN; i++)
		{
			struct steam_workshop_file file;

			list_file(&list_items[list->first + i], &file);
			if (package_of(file.id) || queue_find(1, file.id) >= 0 ||
				(steam.downloading > 0 && steam.downloading_id == file.id))
				continue;
			if (steam.queue_count == DOWNLOAD_QUEUE || steam.owns_halo1 == 0)
				break;
			download_ask(1, &file);
			queued++;
		}
		if (steam.state != SESSION_IN || steam.owns_halo1 == 0)
			download_ask(1, NULL);
		else if (i < list->count)
			snprintf(steam.message, sizeof(steam.message), "%d queued; the queue is full: A again once some are done.",
				queued);
		else
			snprintf(steam.message, sizeof(steam.message), queued ? "%d queued: MCC FILE STATUS shows them." :
				"Nothing to queue: every map of the list is here or on its way.", queued);
		break;
	}
	case ROW_LIST_ITEM:
	{
		struct steam_workshop_file file;

		list_file(&list_items[index], &file);
		if (queue_find(1, file.id) >= 0)
			queue_remove(queue_find(1, file.id));
		else if (steam.downloading > 0 && steam.downloading_id == file.id)
			steam.cancel_download = 1;
		else
			download_ask(1, &file);
		break;
	}
	default:
		break;
	}
	wake();
	pthread_mutex_unlock(&steam.state_lock);
	return browse;
}

int steam_downloads_back(void)
{
	int taken = 0;

	pthread_mutex_lock(&steam.state_lock);
	if (steam.state == SESSION_QR || steam.state == SESSION_GUARD)
	{
		steam.cancel_sign_in = 1;
		taken = 1;
	}
	else if (steam.view == VIEW_LIST)
	{
		view_open(VIEW_LISTS);
		steam.first = steam.lists_first;
		steam.chosen = steam.lists_chosen;
		taken = 1;
	}
	else if (steam.view != VIEW_HOME)
	{
		view_open(VIEW_HOME);
		taken = 1;
	}
	else if (downloads_busy())
	{
		/* (the screen is not left while maps are coming: the queue would
		go on with no screen to show it, and a map half here is no use) */
		snprintf(steam.message, sizeof(steam.message), "%d download%s under way or queued: wait for %s, or cancel "
			"%s in MCC FILE STATUS or BROWSE WORKSHOP, before leaving.", (steam.downloading ? 1 : 0) + steam.queue_count,
			(steam.downloading ? 1 : 0) + steam.queue_count == 1 ? " is" : "s are",
			(steam.downloading ? 1 : 0) + steam.queue_count == 1 ? "it" : "them",
			(steam.downloading ? 1 : 0) + steam.queue_count == 1 ? "it" : "them");
		taken = 1;
	}
	pthread_mutex_unlock(&steam.state_lock);
	return taken;
}



void steam_downloads_text_typed(int kind, char const *text, int saved)
{
	pthread_mutex_lock(&steam.state_lock);
	switch (kind)
	{
	case TEXT_ACCOUNT:
		if (saved && text[0])
		{
			snprintf(steam.typed_account, sizeof(steam.typed_account), "%s", text);
			steam.want_text = TEXT_PASSWORD;
		}
		break;
	case TEXT_PASSWORD:
		if (saved && text[0] && steam.state == SESSION_OUT)
		{
			snprintf(steam.typed_password, sizeof(steam.typed_password), "%s", text);
			steam.want_password = 1;
		}
		break;
	case TEXT_CODE:
		if (saved && text[0] && steam.state == SESSION_GUARD)
		{
			snprintf(steam.typed_code, sizeof(steam.typed_code), "%s", text);
			steam.code_typed = 1;
		}
		break;
	default:
		break;
	}
	wake();
	pthread_mutex_unlock(&steam.state_lock);
}

/* ---------- the frame's snapshot

What the screen draws is copied out once a frame (steam_downloads_poll),
with a try of the lock that never waits: when a thread has it, the last
frame's copy is drawn again. The game thread then holds the lock once a
frame, briefly, and never stands in the threads' way. */

enum { SNAPSHOT_ROWS = 24 };

static struct
{
	int count;
	int view;
	/* the rows built: from first_built, SNAPSHOT_ROWS of them */
	int first_built;
	char names[SNAPSHOT_ROWS][96];
	char states[SNAPSHOT_ROWS][48];
	char title[128];
	char text[1600];
	int qr_size;
	unsigned qr_serial;
	uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_VERSION)];
	unsigned long long picture_key;
	unsigned long picture[PREVIEW_SIDE * PREVIEW_SIDE];
	/* the text to type, taken from the model once */
	int want_text;
	char initial[TEXT_SIZE];
} snapshot;

/* ---------- the browser (steam_browse_*: menu_workshop.c)

The Workshop's items in one list, as Steam counts them: the pages about the
places shown are fetched as they come into sight, and a place whose page is
not here yet is still loading. INSTALLED's are the packages of mcc_maps. */

/* the game thread's alone */
static struct
{
	int open;
	/* the places shown, and which rows' pictures are wanted (else the
	chosen one's alone) */
	int first, rows, chosen, pictures;
	struct steam_browse_status status;
	/* the rows built, from first_built */
	int first_built;
	struct steam_browse_item items[STEAM_BROWSE_ROWS];
} browser;

/* (ASCII's letters alone in lower case: the Windows build has no strings.h) */
static int lower(char character)
{
	return character >= 'A' && character <= 'Z' ? character + 32 : (unsigned char)character;
}

static int package_order(void const *a, void const *b)
{
	char const *first = steam.packages[*(short const *)a].title;
	char const *second = steam.packages[*(short const *)b].title;

	while (*first && lower(*first) == lower(*second))
	{
		first++;
		second++;
	}
	return lower(*first) - lower(*second);
}

/* whether text has the words typed in it, in any case */
static int text_has(char const *text, char const *words)
{
	for (;; text++)
	{
		int i = 0;

		while (words[i] && lower(text[i]) == lower(words[i]))
			i++;
		if (!words[i])
			return 1;
		if (!*text)
			return 0;
	}
}

static int tagged(struct steam_workshop_file const *file, char const *tag)
{
	return text_has(file->tags, tag);
}

/* (state_lock held) the page of the Workshop a place is on, if it is here */
static struct browse_page *browse_page_of(int place)
{
	int i;

	for (i = 0; i < BROWSE_PAGES; i++)
	{
		if (steam.pages[i].number == place / WORKSHOP_PAGE_ITEMS + 1)
		{
			steam.pages[i].used = ++steam.browse_clock;
			return &steam.pages[i];
		}
	}
	return NULL;
}

/* (state_lock held) the page of a place asked of Steam, if it is to be and
nothing is being asked */
static void browse_want(int place)
{
	if (place < 0 || (steam.browse_total >= 0 && place >= steam.browse_total) || steam.want_page || steam.loading ||
		steam.state != SESSION_IN || browse_page_of(place) ||
		(steam.browse_failed && system_milliseconds() - steam.browse_failed_at < BROWSE_RETRY_MS))
		return;
	steam.want_page = place / WORKSHOP_PAGE_ITEMS + 1;
	pthread_cond_signal(&steam.session_wake);
}

/* (state_lock held) an item as the browser shows it */
static void browse_item(struct steam_workshop_file const *file, struct steam_browse_item *item)
{
	int installed = item_installed(file->id, file->manifest);
	char id[24];

	memset(item, 0, sizeof(*item));
	item->id = file->id;
	item->size = file->size;
	item->updated = file->updated;
	item->subscriptions = file->subscriptions;
	item->campaign = tagged(file, "Campaign");
	item->multiplayer = tagged(file, "Multiplayer");
	snprintf(item->title, sizeof(item->title), "%s", file->title[0] ? file->title : "(untitled)");
	snprintf(item->description, sizeof(item->description), "%s", file->description);
	snprintf(id, sizeof(id), "%llu", (unsigned long long)file->id);
	workshop_authors_get(id, item->author, (int)sizeof(item->author));
	item->queued = queue_find(1, file->id) + 1;
	if (steam.downloading > 0 && steam.downloading_id == file->id)
		item->state = STEAM_BROWSE_DOWNLOADING;
	else if (item->queued)
		item->state = STEAM_BROWSE_QUEUED;
	else if (installed)
		item->state = installed == 2 ? STEAM_BROWSE_UPDATE : STEAM_BROWSE_INSTALLED;
	else
		item->state = file->manifest ? STEAM_BROWSE_AVAILABLE : STEAM_BROWSE_NO_FILES;
}

/* (state_lock held; each frame the browser is up) what it draws copied out,
and the pages and pictures it lacks asked for */
static void browse_look(void)
{
	static short packages[MAXIMUM_PACKAGES];
	static struct steam_workshop_file wanted;
	int count = 0, i, step;

	if (steam.browse.installed)
	{
		for (i = 0; i < steam.package_count; i++)
		{
			struct package const *package = &steam.packages[i];

			/* (its tags known only once Steam has told of it) */
			if (package->id && text_has(package->title, steam.browse.search) && (!steam.browse.type || (package->file.id &&
				tagged(&package->file, steam.browse.type == STEAM_BROWSE_CAMPAIGN ? "Campaign" : "Multiplayer"))))
				packages[count++] = (short)i;
		}
		qsort(packages, (size_t)count, sizeof(packages[0]), package_order);
		browser.status.count = count;
		browser.status.loading = !steam.files_known;
	}
	else
	{
		browse_want(browser.chosen);
		browse_want(browser.first);
		browse_want(browser.first + browser.rows - 1);
		browser.status.count = steam.browse_total < 0 ? 0 : steam.browse_total;
		browser.status.loading = steam.loading || steam.want_page || (steam.browse_total < 0 && !steam.browse_failed);
	}
	browser.status.signed_in = steam.state == SESSION_IN;
	browser.status.connecting = steam.state != SESSION_IN && steam.state != SESSION_OUT;
	snprintf(browser.status.error, sizeof(browser.status.error), "%s",
		steam.browse_failed && !steam.browse.installed ? steam.browse_error : "");
	snprintf(browser.status.message, sizeof(browser.status.message), "%s", steam.message);
	browser.status.downloading = steam.downloading;
	browser.status.waiting = steam.queue_count;
	browser.status.done = steam.done;
	browser.status.size = steam.size;
	browser.status.speed = steam.speed;
	browser.status.finished = steam.finished;
	browser.status.finished_id = steam.finished_id;
	browser.status.finished_how = steam.finished_how;
	browser.status.removing = steam.removing || steam.want_remove[0];
	browser.first_built = browser.first;
	/* (the chosen one's picture first, then the others' from the top) */
	for (step = -1; step < STEAM_BROWSE_ROWS; step++)
	{
		int place = step < 0 ? browser.chosen : browser.first + step;
		struct steam_workshop_file const *file = NULL;
		int shown = place >= browser.first && place < browser.first + browser.rows;

		if (step >= 0)
			memset(&browser.items[step], 0, sizeof(browser.items[step]));
		if (!shown || place < 0 || place >= browser.status.count)
			continue;
		if (steam.browse.installed)
		{
			struct package const *package = &steam.packages[packages[place]];

			file = &package->file;
			if (!file->id)
			{
				memset(&wanted, 0, sizeof(wanted));
				wanted.id = package->id;
				snprintf(wanted.title, sizeof(wanted.title), "%s", package->title);
				file = &wanted;
			}
		}
		else
		{
			struct browse_page const *page = browse_page_of(place);

			if (page && place % WORKSHOP_PAGE_ITEMS < page->count)
				file = &page->items[place % WORKSHOP_PAGE_ITEMS];
			else if (page && step >= 0)
			{
				/* (Steam counted an item it did not give) */
				browser.items[step].id = 1;
				browser.items[step].state = STEAM_BROWSE_NO_FILES;
				snprintf(browser.items[step].title, sizeof(browser.items[step].title), "(not available)");
			}
		}
		if (!file)
			continue;
		if (step >= 0)
			browse_item(file, &browser.items[step]);
		if ((step < 0 || browser.pictures) && !steam.want_preview)
			preview_want(file);
	}
}

void steam_browse_open(void)
{
	threads_start();
	memset(&browser, 0, sizeof(browser));
	browser.open = 1;
	browser.rows = 1;
	browser.status.loading = 1;
	pthread_mutex_lock(&steam.state_lock);
	steam.browsed = 1;
	steam.message[0] = 0;
	/* (what is installed looked at again; the last list seen kept) */
	steam.want_refresh = 1;
	if (steam.browse.installed)
		steam.want_updates = 1;
	steam.browse_failed = 0;
	wake();
	pthread_mutex_unlock(&steam.state_lock);
}

void steam_browse_close(void)
{
	browser.open = 0;
}

void steam_browse_filter(struct steam_browse_filter const *filter)
{
	pthread_mutex_lock(&steam.state_lock);
	if (memcmp(&steam.browse, filter, sizeof(*filter)))
	{
		int i;

		/* (what is installed is asked about as MCC FILE STATUS does) */
		if (filter->installed && !steam.browse.installed)
			steam.want_updates = 1;
		steam.browse = *filter;
		steam.browse_serial++;
		steam.browse_total = -1;
		steam.browse_failed = 0;
		steam.want_page = 0;
		for (i = 0; i < BROWSE_PAGES; i++)
			steam.pages[i].number = 0;
		memset(browser.items, 0, sizeof(browser.items));
		browser.status.count = 0;
		browser.status.loading = 1;
		browser.status.error[0] = 0;
		wake();
	}
	pthread_mutex_unlock(&steam.state_lock);
}

void steam_browse_show(int first, int rows, int chosen, int pictures)
{
	browser.first = first;
	browser.rows = rows > STEAM_BROWSE_ROWS ? STEAM_BROWSE_ROWS : rows;
	browser.chosen = chosen;
	browser.pictures = pictures;
}

struct steam_browse_status const *steam_browse_status(void)
{
	return &browser.status;
}

struct steam_browse_item const *steam_browse_item(int place)
{
	int at = place - browser.first_built;

	return at >= 0 && at < STEAM_BROWSE_ROWS && browser.items[at].id ? &browser.items[at] : NULL;
}

int steam_browse_picture(unsigned long long id, unsigned char *rgba, int *width, int *height)
{
	struct preview const *preview;
	int state = 0;

	if (pthread_mutex_trylock(&steam.state_lock) != 0)
		return 0;
	preview = preview_find(id);
	if (preview)
		state = preview->state;
	if (state == 1)
	{
		*width = preview->width;
		*height = preview->height;
		memcpy(rgba, preview->rgba, (size_t)preview->width * (size_t)preview->height * 4);
	}
	pthread_mutex_unlock(&steam.state_lock);
	return state;
}

int steam_browse_download(unsigned long long id)
{
	int i, j;
	int queued = 0;

	pthread_mutex_lock(&steam.state_lock);
	if (queue_find(1, id) >= 0 || (steam.downloading > 0 && steam.downloading_id == id))
		queued = 1;
	else
	{
		struct steam_workshop_file const *file = NULL;
		int before = steam.queue_count;

		for (i = 0; i < BROWSE_PAGES && !file; i++)
			for (j = 0; steam.pages[i].number && j < steam.pages[i].count && !file; j++)
				if (steam.pages[i].items[j].id == id)
					file = &steam.pages[i].items[j];
		if (!file && package_of(id) && package_of(id)->file.id)
			file = &package_of(id)->file;
		if (file)
			download_ask(1, file);
		else
			snprintf(steam.message, sizeof(steam.message), "Steam has not told of this item yet. Try again in a moment.");
		queued = steam.queue_count > before;
	}
	snprintf(browser.status.message, sizeof(browser.status.message), "%s", steam.message);
	pthread_mutex_unlock(&steam.state_lock);
	return queued;
}

void steam_browse_cancel(unsigned long long id)
{
	pthread_mutex_lock(&steam.state_lock);
	if (queue_find(1, id) >= 0)
		queue_remove(queue_find(1, id));
	else if (steam.downloading > 0 && steam.downloading_id == id)
		steam.cancel_download = 1;
	pthread_mutex_unlock(&steam.state_lock);
}

int steam_downloads_poll(void)
{
	int rescan = 0;
	int index, i;
	uint64_t picture_id = 0;
	struct preview *preview;

	if (pthread_mutex_trylock(&steam.state_lock) != 0)
		return 0;
	rescan = steam.rescan;
	steam.rescan = 0;
	/* (signed out, or never in: the hub alone; the servers' lists wait for the sign-in) */
	if (steam.state != SESSION_IN && steam.view != VIEW_HOME)
		view_open(VIEW_HOME);
	/* (a host's item asked for: its download shown, at the top of MCC FILE
	STATUS, as soon as the account is in) */
	if (steam.want_files_view && steam.open && steam.state == SESSION_IN)
	{
		steam.want_files_view = 0;
		if (steam.view == VIEW_HOME)
			view_open(VIEW_FILES);
	}
	snapshot.count = rows_count();
	snapshot.view = (int)steam.view;
	snapshot.first_built = steam.first > 4 ? steam.first - 4 : 0;
	for (i = 0; i < SNAPSHOT_ROWS; i++)
		row_build(snapshot.first_built + i, snapshot.names[i], (int)sizeof(snapshot.names[i]), snapshot.states[i],
			(int)sizeof(snapshot.states[i]));
	details_build(steam.chosen, snapshot.title, (int)sizeof(snapshot.title), snapshot.text, (int)sizeof(snapshot.text));
	snapshot.qr_size = steam.state == SESSION_QR && steam.qr_ready ? qrcodegen_getSize(steam.qr) : 0;
	if (snapshot.qr_serial != steam.qr_serial)
	{
		memcpy(snapshot.qr, steam.qr, sizeof(snapshot.qr));
		snapshot.qr_serial = steam.qr_serial;
	}
	switch (row_kind(steam.chosen, &index))
	{
	case ROW_PACKAGE: picture_id = steam.packages[index].file.id; break;
	case ROW_PENDING: picture_id = pending_file(index) ? pending_file(index)->id : 0; break;
	case ROW_LIST_ITEM: picture_id = list_items[index].id; break;
	default: break;
	}
	if (picture_id && (preview = preview_find(picture_id)) != NULL && preview->state == 1 && preview->rgba)
	{
		if (snapshot.picture_key != picture_id)
		{
			preview_square(preview, snapshot.picture);
			snapshot.picture_key = picture_id;
		}
	}
	else
		snapshot.picture_key = 0;
	if (steam.want_text && !snapshot.want_text)
	{
		snapshot.want_text = steam.want_text;
		snapshot.initial[0] = 0;
		if (steam.want_text == TEXT_ACCOUNT)
			snprintf(snapshot.initial, sizeof(snapshot.initial), "%s", steam.typed_account);
		steam.want_text = TEXT_NONE;
	}
	if (browser.open)
		browse_look();
	pthread_mutex_unlock(&steam.state_lock);
	return rescan;
}

int steam_downloads_count(void)
{
	return snapshot.count;
}

int steam_downloads_view(void)
{
	return snapshot.view;
}

void steam_downloads_row(int place, char *name, int name_size, char *state, int state_size)
{
	int at = place - snapshot.first_built;

	name[0] = state[0] = 0;
	if (at < 0 || at >= SNAPSHOT_ROWS || place >= snapshot.count)
		return;
	snprintf(name, (size_t)name_size, "%s", snapshot.names[at]);
	snprintf(state, (size_t)state_size, "%s", snapshot.states[at]);
}

void steam_downloads_details(int place, char *title, int title_size, char *text, int text_size)
{
	(void)place;
	snprintf(title, (size_t)title_size, "%s", snapshot.title);
	snprintf(text, (size_t)text_size, "%s", snapshot.text);
}

int steam_downloads_text_wanted(char *initial, int initial_size, int *secret)
{
	int kind = snapshot.want_text;

	snapshot.want_text = TEXT_NONE;
	*secret = kind == TEXT_PASSWORD;
	snprintf(initial, (size_t)initial_size, "%s", kind ? snapshot.initial : "");
	return kind;
}

char const *steam_downloads_text_caption(int kind)
{
	switch (kind)
	{
	case TEXT_ACCOUNT: return "Steam account name";
	case TEXT_PASSWORD: return "Steam password";
	case TEXT_CODE: return "Steam Guard code";
	default: return "";
	}
}

int steam_downloads_qr_size(unsigned *serial)
{
	*serial = snapshot.qr_serial;
	return snapshot.qr_size;
}

int steam_downloads_qr_dark(int x, int y)
{
	return snapshot.qr_size && qrcodegen_getModule(snapshot.qr, x, y);
}

int steam_downloads_picture(unsigned long long *key, unsigned long *pixels)
{
	*key = snapshot.picture_key;
	if (!snapshot.picture_key)
		return 0;
	if (pixels)
		memcpy(pixels, snapshot.picture, sizeof(snapshot.picture));
	return PREVIEW_SIDE;
}

void steam_downloads_want_item(char const *id, char const *title)
{
	uint64_t value = id ? strtoull(id, NULL, 10) : 0;
	int i;

	if (!value)
		return;
	pthread_mutex_lock(&steam.state_lock);
	for (i = 0; i < steam.wanted_count && steam.wanted[i].id != value; i++)
		;
	if (i == steam.wanted_count && steam.wanted_count < WANTED_ITEMS)
	{
		steam.wanted[i].id = value;
		field_copy(steam.wanted[i].title, sizeof(steam.wanted[i].title), title ? title : "");
		steam.wanted_count++;
	}
	steam.want_files_view = 1;
	snprintf(steam.message, sizeof(steam.message), "The host's map%s%s downloads with your Steam account%s: MCC FILE "
		"STATUS shows it.", title && title[0] ? ", " : "", title && title[0] ? title : "",
		steam.state == SESSION_IN ? "" : " once you sign in");
	wake();
	pthread_mutex_unlock(&steam.state_lock);
}

int steam_downloads_supported(void)
{
	return steam_net_available();
}

/* ---------- a joiner's install of an MCC package from the Workshop (OpenCE's)

A player joining a game on an MCC map it lacks, which is a Workshop item,
with a Steam sign-in: the item installed whole in mcc_maps by the files
thread, first in its queue (mcc_share.c's mcc_share_install_begin), which
the game then checks against the host's identity. MCC's shared sets come
from Steam too when they are missing, as no host sends them. */

/* whether a sign-in is kept (not session_lock, which a thread may hold for
seconds while Steam answers: the game thread's) */
static int signed_in_saved(void)
{
	int have;

	pthread_mutex_lock(&steam.state_lock);
	have = steam.have_token;
	pthread_mutex_unlock(&steam.state_lock);
	return have;
}

/* (state_lock held) the session resumed for a joiner's ask, the screen shut
or not */
static void joiner_resume(void)
{
	if (steam.state == SESSION_OUT)
		steam.want_resume = 1;
	wake();
}

int steam_downloads_shared_files(int *present, char const **names, int maximum)
{
	static char shown[SHARED_FILES][64];
	char root[1024];
	int i;

	mcc_root_find(root, sizeof(root));
	for (i = 0; i < SHARED_FILES && i < maximum; i++)
	{
		char path[1200];
		int directory = 0;

		snprintf(path, sizeof(path), "%s/%s/%s", root, shared_files[i].folder, shared_files[i].name);
		present[i] = path_exists(path, &directory) && !directory;
		snprintf(shown[i], sizeof(shown[i]), "%s/%s", shared_files[i].folder, shared_files[i].name);
		if (names)
			names[i] = shown[i];
	}
	return SHARED_FILES;
}

int steam_downloads_shared_fetch(void)
{
	char root[1024];
	int i, missing = 0;

	if (!threads_start())
		return -1;
	/* (asked once, as a download is accepted: a few files looked at here) */
	mcc_root_find(root, sizeof(root));
	for (i = 0; i < SHARED_FILES && !missing; i++)
	{
		char path[1200];
		int directory = 0;

		snprintf(path, sizeof(path), "%s/%s/%s", root, shared_files[i].folder, shared_files[i].name);
		missing = !path_exists(path, &directory) || directory;
	}
	if (!missing)
		return 0;
	if (!signed_in_saved())
		return -1;
	pthread_mutex_lock(&steam.state_lock);
	if (steam.shared_fetch != 1 && steam.shared_fetch != 2)
		steam.shared_fetch = 1;
	joiner_resume();
	pthread_mutex_unlock(&steam.state_lock);
	platform_log("steam: MCC's shared files are missing: downloading them for the game joined");
	return 1;
}

int steam_downloads_shared_state(void)
{
	int state;

	if (pthread_mutex_trylock(&steam.state_lock) != 0)
		return 1;
	state = steam.shared_fetch == 1 || steam.shared_fetch == 2 ? 1 : steam.shared_fetch < 0 ? -1 : 0;
	pthread_mutex_unlock(&steam.state_lock);
	return state;
}

int steam_downloads_install_start(unsigned long long id)
{
	char text[24];

	if (!id || !threads_start() || !signed_in_saved())
		return 0;
	pthread_mutex_lock(&steam.state_lock);
	steam.install_id = id;
	steam.install_state = STEAM_INSTALL_UNDER_WAY;
	steam.install_why[0] = 0;
	pthread_mutex_unlock(&steam.state_lock);
	/* (asked of Steam by the session thread, as a host's item is, then
	queued first: do_wanted) */
	snprintf(text, sizeof(text), "%llu", id);
	steam_downloads_want_item(text, "");
	pthread_mutex_lock(&steam.state_lock);
	/* (no screen to show it on) */
	steam.want_files_view = 0;
	joiner_resume();
	pthread_mutex_unlock(&steam.state_lock);
	return 1;
}

int steam_downloads_install_status(void)
{
	int state;

	if (pthread_mutex_trylock(&steam.state_lock) != 0)
		return STEAM_INSTALL_UNDER_WAY;
	state = steam.install_id ? steam.install_state : STEAM_INSTALL_FAILED;
	pthread_mutex_unlock(&steam.state_lock);
	return state;
}

int steam_downloads_signed_in(void)
{
	return threads_start() && signed_in_saved();
}

int steam_downloads_remove_item(unsigned long long id)
{
	int i;
	int taken = 0;

	if (!id || !threads_start())
		return 0;
	pthread_mutex_lock(&steam.state_lock);
	/* (one removal at a time: asked again once the last is under way) */
	if (!steam.want_remove[0])
	{
		snprintf(steam.want_remove, sizeof(steam.want_remove), "%llu", id);
		for (i = 0; i < steam.package_count; i++)
		{
			if (steam.packages[i].id == id)
				snprintf(steam.want_remove, sizeof(steam.want_remove), "%s", steam.packages[i].folder);
		}
		pthread_cond_signal(&steam.files_wake);
		taken = 1;
	}
	pthread_mutex_unlock(&steam.state_lock);
	return taken;
}

int steam_downloads_remove_busy(void)
{
	int busy;

	pthread_mutex_lock(&steam.state_lock);
	busy = steam.want_remove[0] || steam.removing;
	pthread_mutex_unlock(&steam.state_lock);
	return busy;
}

void steam_downloads_install_progress(unsigned long progress[3])
{
	progress[0] = progress[1] = progress[2] = 0;
	if (pthread_mutex_trylock(&steam.state_lock) != 0)
		return;
	if (steam.downloading > 0 && steam.install_id && steam.downloading_id == steam.install_id)
	{
		progress[0] = (unsigned long)(steam.done >> 10);
		progress[1] = (unsigned long)(steam.size >> 10);
		progress[2] = (unsigned long)(steam.speed >> 10);
	}
	pthread_mutex_unlock(&steam.state_lock);
}

void steam_downloads_install_why(char *text, int size)
{
	if (size <= 0)
		return;
	text[0] = 0;
	pthread_mutex_lock(&steam.state_lock);
	snprintf(text, (size_t)size, "%s", steam.install_why[0] ? steam.install_why : "Steam did not say why.");
	pthread_mutex_unlock(&steam.state_lock);
}

int steam_downloads_item_info(unsigned long long id, unsigned long long *size, char *title, int title_size)
{
	int state = -1;
	int i;

	if (size)
		*size = 0;
	if (title && title_size > 0)
		title[0] = 0;
	if (!id || !threads_start() || !signed_in_saved())
		return -1;
	pthread_mutex_lock(&steam.state_lock);
	for (i = 0; i < steam.looked_count && steam.looked[i].id != id; i++)
		;
	if (i == steam.looked_count)
	{
		/* (a full list: its oldest let go) */
		if (steam.looked_count == LOOKED_ITEMS)
		{
			memmove(&steam.looked[0], &steam.looked[1], sizeof(steam.looked[0]) * (LOOKED_ITEMS - 1));
			steam.looked_count--;
		}
		i = steam.looked_count++;
		memset(&steam.looked[i], 0, sizeof(steam.looked[i]));
		steam.looked[i].id = id;
		steam.looks_pending = 1;
		joiner_resume();
	}
	state = steam.looked[i].state;
	if (state == 1)
	{
		if (size)
			*size = steam.looked[i].size;
		if (title && title_size > 0)
			snprintf(title, (size_t)title_size, "%s", steam.looked[i].title);
	}
	pthread_mutex_unlock(&steam.state_lock);
	return state;
}

int steam_downloads_take_rescan(void)
{
	int rescan;

	if (pthread_mutex_trylock(&steam.state_lock) != 0)
		return 0;
	rescan = steam.rescan;
	steam.rescan = 0;
	pthread_mutex_unlock(&steam.state_lock);
	return rescan;
}
