/*
HALO_PACKED_MAPS.H

The game's side of the maps packed with zstd on the storage
(port/linux/game/packed_maps.c).
*/

#ifndef __HALO_PACKED_MAPS_H
#define __HALO_PACKED_MAPS_H

/* the Gameplay setting game.pack_maps told to the host when it changes (and
at the start): each frame */
void packed_maps_update(void);
/* a map the game loaded (scenario_tags_load), its file packed if the
setting says so */
void packed_maps_map_loaded(char const *scenario_name);

/* Content Setup's COMPRESS: the install (the maps folder's Xbox maps and
SPV3's folder) packed there and then by the host, whatever game.pack_maps
says. Only where the host reads packed maps (Android, the Switch, the PS5):
packed_maps_install_available says so. */
struct packed_maps_install_progress
{
	int active;
	/* (its folders looked through: files_total counts all of them) */
	int scanned;
	int files_total, files_done, files_failed, files_already;
	/* the files packed, before and after */
	unsigned long megabytes_before, megabytes_after;
	char current[64];
};

int packed_maps_install_available(void);
/* starts it (spv3_folder: SPV3's maps folder, or NULL): FALSE if it cannot */
int packed_maps_install_start(char const *spv3_folder);
/* one part of it (Content Setup's MANAGE XBOX MAPS and MANAGE SPV3 MAPS): 0
the whole install, 1 the Xbox maps alone, 2 SPV3's folder alone */
int packed_maps_install_start_part(int part, char const *spv3_folder);
void packed_maps_install_cancel(void);
/* FALSE where it is not available */
int packed_maps_install_poll(struct packed_maps_install_progress *progress);

#endif
