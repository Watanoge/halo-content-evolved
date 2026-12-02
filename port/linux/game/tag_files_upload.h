/* tag_files_upload.h

UPLOAD FILES (a published profile's PUBLISH list, for an account of FILE
publish power: social_publish_power_file): the profile's tags' files sent to
the community server beside its instructions, those of the revision
published, and only those the server has not got (api-opence's
database/halo_tag_files.js). Never sent by itself: only as its owner presses
it. A tag of MCC's own content is never sent (its EULA): it stays an
instruction. */

#ifndef __TAG_FILES_UPLOAD_H
#define __TAG_FILES_UPLOAD_H

#include "cseries/cseries.h"

/* the files of a published profile, its changes sent (no UPDATE CHANGES
waiting), sent: FALSE, and why in `why`, when they cannot be */
boolean tag_files_upload_start(
	long profile,
	char *why,
	long why_size);

/* whether the profile's files are being sent, and how far (0-100) */
boolean tag_files_upload_busy(
	long profile,
	short *percent);

/* the popup's (social_menu.c's): the profile's name, a line of how it goes
(or how it ended, for a while after), and how far (0-1); FALSE when there
is nothing to show */
boolean tag_files_upload_status(
	char *name,
	long name_size,
	char *line,
	long line_size,
	real *done,
	boolean *failed);

/* what the last upload ended with, once (NULL for nothing new) */
char const *tag_files_upload_message(
	void);

/* each frame (tag_publish_tick's) */
void tag_files_upload_tick(
	void);

#endif
