/*
LAUNCHPAD_BRIDGE.H

Shared platform/game bridge declarations for OpenCE's Unified Launchpad:
Original Xbox, OpenCE, and Halo SPV3.
*/

#ifndef LAUNCHPAD_BRIDGE_H
#define LAUNCHPAD_BRIDGE_H

enum launchpad_title
{
	_launchpad_title_none = 0,
	_launchpad_title_xbox = 1,
	_launchpad_title_opence = 2,
	_launchpad_title_spv3 = 3
};

struct platform_xiso_progress
{
	int state; /* 0 = idle, 1 = running, 2 = done, 3 = error */
	char image[512];
	char destination[512];
	char current_file[128];
	char error[256];
	unsigned long long done;
	unsigned long long total;
};

/* Installation discovery helpers (safe on all platforms). */
int platform_has_xbox_maps(const char *data_root);
int platform_has_spv3_maps(const char *data_root, char *resolved_dir, int cap);
int platform_delete_spv3_maps(const char *data_root, char *note_out, int note_cap);
int platform_delete_xbox_maps(const char *data_root, char *note_out, int note_cap);

/* Content Setup's folders: the Xbox maps (game.maps.path), SPV3's
(paths.spv3), Custom Edition's (game.custom_maps.path), MCC's mcc_maps
(game.mcc.path names the folder holding it) and the OpenSauce .yelo maps'
yelo_maps (paths.yelo_maps); a setting's empty for the data root's own */
enum
{
	_platform_content_xbox,
	_platform_content_spv3,
	_platform_content_custom_edition,
	_platform_content_mcc,
	_platform_content_yelo,
	NUMBER_OF_PLATFORM_CONTENT_KINDS
};

struct platform_content_transfer
{
	int state; /* 0 = idle, 1 = running, 2 = done, 3 = failed or stopped */
	int kind;
	int cancel;
	int keep_from_folder;
	char from[512];
	char to[512];
	char current[128];
	char error[256];
	int files_total, files_done;
	/* files left in the old folder: open in the game, or one of the same
	name already in the new one */
	int files_left;
	unsigned long long bytes_total, bytes_done;
};

/* the kind's folder now (whole), nonzero when a setting names it */
int platform_content_folder(int kind, char *folder, int size);
/* the folder a value of the kind's setting would name ("" its default) */
void platform_content_folder_of(int kind, const char *value, char *folder, int size);
/* whether two folders are the same (case and slashes aside) */
int platform_content_same_folder(const char *a, const char *b);
/* the kind's setting's name, and the value to write for a folder chosen */
const char *platform_content_setting(int kind);
void platform_content_setting_value(int kind, const char *chosen, char *value, int size);
/* whether a folder holds a file, in it or below it */
int platform_content_folder_has_files(const char *folder);
/* whether this device can choose a folder (the desktop's dialog, Android's
picker) */
int platform_content_folder_pickable(void);
/* a folder's files moved into another on a thread (keep_from_folder: the
old folder itself stays, one of the player's choosing); FALSE, and why, if
it cannot start */
int platform_content_transfer_start(int kind, const char *from, const char *to, int keep_from_folder,
	char *why, int why_size);
void platform_content_transfer_poll(struct platform_content_transfer *progress);
void platform_content_transfer_cancel(void);
void platform_content_transfer_reset(void);

/* Desktop native file/folder pickers and background Xbox ISO extractor. */
int platform_pick_file(const char *filter_name, const char *filter_ext,
	const char *default_dir, char *out_path, unsigned long out_cap);
int platform_pick_folder(const char *default_dir, char *out_path, unsigned long out_cap);
int platform_extract_xbox_iso_start(const char *iso_path, const char *destination);
void platform_extract_xbox_iso_poll(struct platform_xiso_progress *out);
void platform_extract_xbox_iso_reset(void);

/* Pre-engine SDL3 Launchpad shown when maps/ is missing at startup. */
int launchpad_pre_run(const char *destination, int *chosen_title_out);
int launchpad_pre_initial_title(void);

/* Cache-bitmap bridge (slot_kind: 0=opence bg, 1=xbox logo, 2=xbox bg) and GL cache reset. */
void launchpad_art_set_haloce_bitmap(int slot_kind, const unsigned char *data,
	unsigned long size, unsigned long width, unsigned long height, int format, int swizzled);
void launchpad_art_clear_cached_sources(void);
void launchpad_art_clear_xbox_sources(void);
void halo_menus_art_invalidate_launchpad(void);
void halo_menus_art_invalidate_themed(void);
int launchpad_is_spv3_theme_active(void);

/* F9 / global return-to-Launchpad signal between platform and game loop. */
void launchpad_request_return(void);
int launchpad_consume_return_request(void);

#endif /* LAUNCHPAD_BRIDGE_H */
