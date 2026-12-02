/* tag_files_upload.c

UPLOAD FILES (tag_files_upload.h). The profile's files named first (POST
/tag-profiles/<id>/files: each tag's fingerprint, size, group and path, of
the revision published), the server answering those it has not got and how
much of each it has (a part sent before goes on from there); then each sent
in parts of TAG_FILES_PART_BYTES as base64 text (the platforms' HTTPS layers
send text alone), one request at a time, in order (POST /tag-profiles/<id>/
files/<fingerprint>?offset=). A part the server is not at says where it is
(409, error.have) and the next goes from there. A tag's file is its bundle
as the profile store gives it (port_tag_profiles_bundle_open), whose bytes
its fingerprint is of. */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cseries/cseries.h"

#include "../src/community_net.h"
#include "../src/server_json.h"
#include "social.h"
#include "tag_files_upload.h"
#include "tag_publish.h"

/* (a part's bytes: its base64 is 4 MB, under the server's 8 MB) */
#define TAG_FILES_PART_BYTES (3L * 1024L * 1024L)
#define TAG_FILES_MAXIMUM 256
#define TAG_FILES_ANSWER_SIZE COMMUNITY_NET_ANSWER_MAXIMUM

extern char const *port_tag_profiles_name(long profile);
extern char const *port_tag_profiles_id(long profile);
extern long port_tag_profiles_tag_count(long profile);
extern unsigned long port_tag_profiles_tag_group(long profile, long tag);
extern char const *port_tag_profiles_tag_name(long profile, long tag);
extern int port_tag_profiles_tag_is_stock(long profile, long tag);
extern int port_tag_profiles_tag_mcc_own(long profile, long tag);
extern int port_tag_profiles_tag_fingerprint(long profile, long tag, char *digits, unsigned long size);
extern char const *port_tag_profiles_published(long profile, long *revision);
extern int port_tag_profiles_downloaded(long profile);
extern long port_tag_profiles_bundle_open(long profile, long tag, unsigned long *size);
extern int port_tag_profiles_bundle_read_at(long handle, unsigned long offset, void *buffer, unsigned long size);
extern void port_tag_profiles_bundle_close(long handle);
extern void platform_log(char const *format, ...);

enum
{
	_upload_idle,
	/* the files named, waiting for those missing */
	_upload_listing,
	/* a part sent, waiting for its answer */
	_upload_sending,
};

struct upload_file
{
	long tag;
	char fingerprint[33];
	unsigned long size;
	unsigned long have;
};

static struct
{
	short state;
	long profile;
	char id[40];
	int ticket;
	struct upload_file files[TAG_FILES_MAXIMUM];
	short file_count;
	/* those missing, by their index in files */
	short missing[TAG_FILES_MAXIMUM];
	short missing_count;
	short current;
	unsigned long total;
	unsigned long sent;
	/* (the part asked: its bytes, sent once answered; parts answered in a
	row without the server getting further) */
	unsigned long part;
	short stalls;
	char message[200];
	boolean message_new;
	char answer[TAG_FILES_ANSWER_SIZE];
} upload;

static void group_text(
	unsigned long group,
	char text[5])
{
	short index;

	for (index = 0; index < 4; index++)
	{
		char character = (char)(group >> (24 - 8 * index));

		text[index] = character >= 0x20 && character < 0x7F ? character : '?';
	}
	text[4] = 0;
}

static void upload_end(
	char const *format,
	...)
{
	va_list arguments;

	va_start(arguments, format);
	vsnprintf(upload.message, sizeof(upload.message), format, arguments);
	va_end(arguments);
	upload.message_new = TRUE;
	upload.state = _upload_idle;
	upload.ticket = 0;
	platform_log("tag files: %s", upload.message);
}

/* the answer's data's token, else -1 (and the server's error.have, when it says one, in *have) */
static int upload_answer_data(
	struct server_json_document *document,
	int status,
	unsigned long *have)
{
	int data;
	int error;
	int token;
	double number = 0.0;

	memset(document, 0, sizeof(*document));
	if (!server_json_parse(document, upload.answer, (int)strlen(upload.answer), 16))
	{
		memset(document, 0, sizeof(*document));
		return -1;
	}
	data = status == 200 ? server_json_member(document, 0, "data") : -1;
	error = server_json_member(document, 0, "error");
	token = error >= 0 ? server_json_member(document, error, "have") : -1;
	if (have && token >= 0 && server_json_get_number(document, token, &number) && number >= 0.0)
		*have = (unsigned long)number;
	return data;
}

boolean tag_files_upload_start(
	long profile,
	char *why,
	long why_size)
{
	struct server_json json;
	long revision = 0;
	long tag;
	char path[96];
	long left_out = 0;

	why[0] = 0;
	if (upload.state != _upload_idle)
	{
		snprintf(why, (size_t)why_size, "Files are being sent already.");
		return FALSE;
	}
	if (!social_enabled() || !community_net_enabled())
	{
		snprintf(why, (size_t)why_size, "The community server is not reached.");
		return FALSE;
	}
	if (!social_publish_power_file())
	{
		snprintf(why, (size_t)why_size, "This account publishes recipes alone.");
		return FALSE;
	}
	if (port_tag_profiles_downloaded(profile) || !port_tag_profiles_published(profile, &revision)[0])
	{
		snprintf(why, (size_t)why_size, "Publish it first: its files go with a published revision.");
		return FALSE;
	}
	if (tag_publish_sending(profile) || tag_publish_changes(profile))
	{
		snprintf(why, (size_t)why_size, "UPDATE CHANGES first: the files sent are the published revision's.");
		return FALSE;
	}
	memset(upload.files, 0, sizeof(upload.files));
	upload.file_count = 0;
	upload.profile = profile;
	snprintf(upload.id, sizeof(upload.id), "%s", port_tag_profiles_id(profile));
	server_json_begin(&json);
	server_json_object_begin(&json, NULL);
	server_json_integer(&json, "revision", revision);
	server_json_array_begin(&json, "files");
	for (tag = 0; tag < port_tag_profiles_tag_count(profile) && upload.file_count < TAG_FILES_MAXIMUM; tag++)
	{
		struct upload_file *file = &upload.files[upload.file_count];
		long handle;
		char group[5];

		/* (a stock tag is the campaign's; MCC's own content never leaves) */
		if (port_tag_profiles_tag_is_stock(profile, tag))
			continue;
		if (port_tag_profiles_tag_mcc_own(profile, tag))
		{
			left_out++;
			continue;
		}
		if (!port_tag_profiles_tag_fingerprint(profile, tag, file->fingerprint, sizeof(file->fingerprint)) ||
			!file->fingerprint[0])
		{
			continue;
		}
		handle = port_tag_profiles_bundle_open(profile, tag, &file->size);
		if (handle < 0 || !file->size)
		{
			if (handle >= 0)
				port_tag_profiles_bundle_close(handle);
			continue;
		}
		port_tag_profiles_bundle_close(handle);
		file->tag = tag;
		group_text(port_tag_profiles_tag_group(profile, tag), group);
		server_json_object_begin(&json, NULL);
		server_json_string(&json, "fingerprint", file->fingerprint);
		server_json_integer(&json, "size", (long long)file->size);
		server_json_string(&json, "group", group);
		server_json_string(&json, "path", port_tag_profiles_tag_name(profile, tag));
		server_json_object_end(&json);
		upload.file_count++;
	}
	server_json_array_end(&json);
	server_json_object_end(&json);
	if (!upload.file_count)
	{
		server_json_free(&json);
		snprintf(why, (size_t)why_size, left_out ? "Its tags are MCC's own content, which is never uploaded." :
			"It has no tag files to send.");
		return FALSE;
	}
	snprintf(path, sizeof(path), "/tag-profiles/%s/files", upload.id);
	upload.ticket = json.failed ? 0 : social_send(path, server_json_text(&json));
	server_json_free(&json);
	if (!upload.ticket)
	{
		snprintf(why, (size_t)why_size, "It cannot be sent now (too many requests at once): try again.");
		return FALSE;
	}
	if (left_out)
		platform_log("tag files: %ld tags of MCC's own content left out of %s", left_out, port_tag_profiles_name(profile));
	upload.state = _upload_listing;
	upload.total = 0;
	upload.sent = 0;
	upload.missing_count = 0;
	upload.current = 0;
	upload.stalls = 0;
	return TRUE;
}

/* the next part of the file sent, else FALSE (ended, its message said) */
static boolean upload_part_send(
	void)
{
	struct upload_file *file;
	unsigned long count;
	unsigned char *bytes;
	char *text;
	char path[128];
	long handle;
	unsigned long size = 0;

	while (upload.current < upload.missing_count &&
		upload.files[upload.missing[upload.current]].have >= upload.files[upload.missing[upload.current]].size)
	{
		upload.current++;
	}
	if (upload.current >= upload.missing_count)
	{
		upload_end("%s: its %d file%s sent.", port_tag_profiles_name(upload.profile), upload.missing_count,
			upload.missing_count == 1 ? "" : "s");
		return FALSE;
	}
	file = &upload.files[upload.missing[upload.current]];
	count = file->size - file->have < (unsigned long)TAG_FILES_PART_BYTES ? file->size - file->have :
		(unsigned long)TAG_FILES_PART_BYTES;
	bytes = (unsigned char *)malloc(count);
	text = (char *)malloc(4 * ((count + 2) / 3) + 1);
	handle = bytes && text ? port_tag_profiles_bundle_open(upload.profile, file->tag, &size) : -1;
	if (handle < 0 || size != file->size || !port_tag_profiles_bundle_read_at(handle, file->have, bytes, count))
	{
		if (handle >= 0)
			port_tag_profiles_bundle_close(handle);
		if (bytes)
			free(bytes);
		if (text)
			free(text);
		upload_end("%s: a file could not be read (it changed since; publish its changes, then send again).",
			port_tag_profiles_name(upload.profile));
		return FALSE;
	}
	port_tag_profiles_bundle_close(handle);
	server_base64_encode(bytes, (int)count, text);
	free(bytes);
	snprintf(path, sizeof(path), "/tag-profiles/%s/files/%s?offset=%lu", upload.id, file->fingerprint, file->have);
	upload.ticket = social_enabled() ? community_net_send_text(path, text, "text/plain", NULL) : 0;
	free(text);
	if (!upload.ticket)
	{
		upload_end("%s: the files stopped (the community server is not reached). Send again to go on.",
			port_tag_profiles_name(upload.profile));
		return FALSE;
	}
	upload.part = count;
	upload.state = _upload_sending;
	return TRUE;
}

/* the server's list of those missing, taken */
static void upload_listed(
	int status)
{
	struct server_json_document document;
	int data = upload_answer_data(&document, status, NULL);
	int missing = data >= 0 ? server_json_member(&document, data, "missing") : -1;
	int index;

	if (data < 0 || missing < 0)
	{
		char type[32] = "";
		int error = data < 0 && document.tokens ? server_json_member(&document, 0, "error") : -1;
		int token = error >= 0 ? server_json_member(&document, error, "type") : -1;

		if (token >= 0)
			server_json_get_string(&document, token, type, sizeof(type));
		if (document.tokens)
			server_json_document_free(&document);
		upload_end("%s", !strcmp(type, "no_file_power") ? "This account publishes recipes alone." :
			!strcmp(type, "not_published_revision") ? "UPDATE CHANGES first: the server has another revision." :
			status ? "The server refused the files." : "The server did not answer: try again.");
		return;
	}
	for (index = 0; ; index++)
	{
		int element = server_json_element(&document, missing, index);
		int token;
		char fingerprint[40];
		double have = 0.0;
		short file;

		if (element < 0)
			break;
		token = server_json_member(&document, element, "fingerprint");
		if (token < 0 || !server_json_get_string(&document, token, fingerprint, sizeof(fingerprint)))
			continue;
		token = server_json_member(&document, element, "have");
		if (token >= 0)
			server_json_get_number(&document, token, &have);
		for (file = 0; file < upload.file_count; file++)
		{
			if (!strcmp(upload.files[file].fingerprint, fingerprint) && upload.missing_count < TAG_FILES_MAXIMUM)
			{
				upload.files[file].have = have > 0.0 && (unsigned long)have < upload.files[file].size ?
					(unsigned long)have : 0;
				upload.missing[upload.missing_count++] = file;
				upload.total += upload.files[file].size;
				upload.sent += upload.files[file].have;
				break;
			}
		}
	}
	server_json_document_free(&document);
	if (!upload.missing_count)
	{
		upload_end("%s: the server has all its files already.", port_tag_profiles_name(upload.profile));
		return;
	}
	platform_log("tag files: %d of %d files of %s to send, %lu bytes", upload.missing_count, upload.file_count,
		port_tag_profiles_name(upload.profile), upload.total - upload.sent);
	upload.current = 0;
	upload_part_send();
}

/* a part's answer: the next sent, or from where the server is */
static void upload_part_answered(
	int status)
{
	struct server_json_document document;
	struct upload_file *file = &upload.files[upload.missing[upload.current]];
	unsigned long have = file->have;
	int data = upload_answer_data(&document, status, &have);
	int token = data >= 0 ? server_json_member(&document, data, "have") : -1;
	double number = 0.0;

	if (data >= 0 && token >= 0 && server_json_get_number(&document, token, &number))
		have = (unsigned long)number;
	if (document.tokens)
		server_json_document_free(&document);
	if (data < 0 && status != 409)
	{
		upload_end("%s: the files stopped (%d). Send again to go on from there.",
			port_tag_profiles_name(upload.profile), status);
		return;
	}
	if (have > file->size)
		have = file->size;
	/* (a refusal that says no new place: tried again a few times, then ended) */
	upload.stalls = (short)(have == file->have ? upload.stalls + 1 : 0);
	if (upload.stalls >= 3)
	{
		upload_end("%s: the server keeps refusing a file (%d). Send again later.",
			port_tag_profiles_name(upload.profile), status);
		return;
	}
	upload.sent = upload.sent - file->have + have;
	file->have = have;
	upload_part_send();
}

void tag_files_upload_tick(
	void)
{
	int status = 0;
	int result;

	if (upload.state == _upload_idle || !upload.ticket)
		return;
	result = community_net_poll(upload.ticket, &status, upload.answer, sizeof(upload.answer));
	if (result == _community_net_waiting)
		return;
	upload.ticket = 0;
	if (result != _community_net_answered)
	{
		upload_end("%s: the server did not answer. Send again to go on from there.",
			port_tag_profiles_name(upload.profile));
		return;
	}
	if (upload.state == _upload_listing)
		upload_listed(status);
	else
		upload_part_answered(status);
}

boolean tag_files_upload_busy(
	long profile,
	short *percent)
{
	if (upload.state == _upload_idle || upload.profile != profile)
		return FALSE;
	if (percent)
		*percent = (short)(upload.total ? (unsigned long long)upload.sent * 100 / upload.total : 0);
	return TRUE;
}

char const *tag_files_upload_message(
	void)
{
	if (!upload.message_new)
		return NULL;
	upload.message_new = FALSE;
	return upload.message;
}
