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
void halo_menus_art_invalidate_launchpad(void);
void halo_menus_art_invalidate_themed(void);
int launchpad_is_spv3_theme_active(void);

/* F9 / global return-to-Launchpad signal between platform and game loop. */
void launchpad_request_return(void);
int launchpad_consume_return_request(void);

#endif /* LAUNCHPAD_BRIDGE_H */
