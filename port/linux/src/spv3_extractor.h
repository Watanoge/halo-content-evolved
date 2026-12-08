/*
SPV3_EXTRACTOR.H

Clean-room portable C11 SPV3 distribution extractor & existing-install detector.
Supports:
- Direct streaming from an SPV3 installer .zip (ZIP64 + Stored/Deflate)
- Unpacked SPV3 installer folder containing data/manifest.bin
- Linking an already-installed SPV3 folder (*.yelo + bitmaps.map/sounds.map/loc.map)
*/

#ifndef SPV3_EXTRACTOR_H
#define SPV3_EXTRACTOR_H

#define SPV3_MAX_PLAN_ENTRIES 256
#define SPV3_LOG_LINES 6

enum spv3_extract_state
{
	SPV3_EXTRACT_IDLE = 0,
	SPV3_EXTRACT_PROBING,
	SPV3_EXTRACT_RUNNING,
	SPV3_EXTRACT_DONE,
	SPV3_EXTRACT_CANCELLED,
	SPV3_EXTRACT_ERROR
};

enum spv3_entry_kind
{
	SPV3_ENTRY_MAP = 0,
	SPV3_ENTRY_RESOURCE,
	SPV3_ENTRY_BINK,
	SPV3_ENTRY_LUA
};

struct spv3_extract_entry
{
	char uuid_bin[96];
	char rel_dest[160];
	unsigned long long compressed_size;
	unsigned long long expected_size;
	unsigned long long zip_lfh_offset;
	unsigned long long zip_comp_size;
	unsigned long long zip_uncomp_size;
	unsigned short zip_method;
	unsigned char kind;
	int already_present;
};

struct spv3_extract_plan
{
	char source_data_dir[512];
	char dest_spv3_dir[512];
	int valid;
	int source_is_zip;
	int source_is_existing;
	char error_message[256];
	int total_packages_in_manifest;
	int skipped_non_runtime;
	int entry_count;
	int maps_count;
	int resources_count;
	int bink_count;
	int lua_count;
	int already_present_count;
	int remaining_count;
	unsigned long long total_bytes;
	unsigned long long remaining_bytes;
	unsigned long long disk_free_bytes;
	int insufficient_space;
	int missing_bins;
	struct spv3_extract_entry entries[SPV3_MAX_PLAN_ENTRIES];
};

struct spv3_extract_progress
{
	int state;
	char source_data_dir[512];
	char dest_spv3_dir[512];
	char current_file[128];
	char current_status[96];
	char error_message[256];
	int files_done;
	int files_total;
	unsigned long long bytes_done;
	unsigned long long bytes_total;
	unsigned long long file_bytes_done;
	unsigned long long file_bytes_total;
	int log_count;
	char log_lines[SPV3_LOG_LINES][128];
};

/* Finds an SPV3 .zip, manifest folder, or existing SPV3 install directory. */
int spv3_extract_find_installer(char *out_data_dir, unsigned long cap);

/* Overrides the SPV3 source path (supports .zip, manifest folder, or installed folder). */
int spv3_extract_set_source_dir(char const *picked_path);
void spv3_extract_clear_source_dir(void);

/* Writes the default extraction destination directory (<data_root>/spv3_maps). */
void spv3_extract_default_dest_dir(char *out_dest_dir, unsigned long cap);

/* Probes an SPV3 .zip, installer folder, or existing SPV3 install directory into out_plan. */
int spv3_extract_probe(
	char const *source_path,
	char const *dest_spv3_dir,
	struct spv3_extract_plan *out_plan);

/* Starts background extraction or links an existing SPV3 install cleanly. */
int spv3_extract_start(struct spv3_extract_plan const *plan);
void spv3_extract_poll(struct spv3_extract_progress *out_progress);
void spv3_extract_cancel(void);
void spv3_extract_reset(void);

#endif /* SPV3_EXTRACTOR_H */
