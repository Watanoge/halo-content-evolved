/* debug_report.c

A problem report (debug_report.h): debug.txt (its last DEBUG_REPORT_BYTES
when longer: the newest lines are what a report is about) POSTed as text to
the community server's /reports/debug, with the player's words, this
platform and build in its address. The platforms' HTTPS layers send text
alone, so the file's NUL bytes are left out. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cseries/cseries.h"

#include "../src/community_net.h"
#include "community.h"
#include "debug_report.h"
#include "social.h"

/* (the most of debug.txt sent: the server takes 8 MB of text) */
#define DEBUG_REPORT_BYTES (4L * 1024L * 1024L)
#define DEBUG_REPORT_PATH "d:\\debug.txt"

extern void platform_log(char const *format, ...);

/* (the end said on the popup this long) */
#define DEBUG_REPORT_ENDED_SHOWN 5000UL

static struct
{
	short state;
	int ticket;
	char answer[1024];
	/* (the popup's: what is sent, since when, and how it ended) */
	long size;
	unsigned long began;
	unsigned long ended_at;
	boolean failed;
	char said[160];
} debug_report;

extern unsigned long system_milliseconds(void);

/* `text` as an address's query value (letters, digits and -_.~ as they are) */
static void url_encode(
	char const *text,
	char *encoded,
	size_t size)
{
	static char const digits[] = "0123456789ABCDEF";
	size_t length = 0;

	for (; text && *text && length + 4 < size; text++)
	{
		unsigned char character = (unsigned char)*text;

		if ((character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
			(character >= '0' && character <= '9') || character == '-' || character == '_' || character == '.' ||
			character == '~')
		{
			encoded[length++] = (char)character;
		}
		else
		{
			encoded[length++] = '%';
			encoded[length++] = digits[character >> 4];
			encoded[length++] = digits[character & 15];
		}
	}
	encoded[length] = 0;
}

/* debug.txt's last DEBUG_REPORT_BYTES, its NUL bytes left out (malloc'd: the
caller frees it), NULL when there is none */
static char *debug_report_read(
	long *size)
{
	FILE *file = fopen(DEBUG_REPORT_PATH, "rb");
	long length;
	long start;
	char *text;
	long kept = 0;
	long index;

	*size = 0;
	if (!file)
		return NULL;
	fseek(file, 0, SEEK_END);
	length = ftell(file);
	start = length > DEBUG_REPORT_BYTES ? length - DEBUG_REPORT_BYTES : 0;
	fseek(file, start, SEEK_SET);
	text = length - start > 0 ? (char *)malloc((size_t)(length - start) + 1) : NULL;
	if (!text)
	{
		fclose(file);
		return NULL;
	}
	length = (long)fread(text, 1, (size_t)(length - start), file);
	fclose(file);
	for (index = 0; index < length; index++)
	{
		if (text[index])
			text[kept++] = text[index];
	}
	text[kept] = 0;
	*size = kept;
	return text;
}

boolean debug_report_send(
	char const *reason,
	char *why,
	long why_size)
{
	char clipped[DEBUG_REPORT_REASON_MAXIMUM + 1];
	char encoded[DEBUG_REPORT_REASON_MAXIMUM * 3 + 1];
	char path[768];
	char *text;
	long size;

	why[0] = 0;
	if (debug_report.state == _debug_report_sending)
	{
		snprintf(why, (size_t)why_size, "A report is being sent already.");
		return FALSE;
	}
	if (!social_enabled() || !community_net_enabled())
	{
		snprintf(why, (size_t)why_size, "The community server is not reached.");
		return FALSE;
	}
	if (!reason || !reason[0])
	{
		snprintf(why, (size_t)why_size, "Say what went wrong first.");
		return FALSE;
	}
	text = debug_report_read(&size);
	if (!text || !size)
	{
		if (text)
			free(text);
		snprintf(why, (size_t)why_size, "There is no debug.txt: turn on Write debug.txt in the overlay, play until it "
			"happens again, then report.");
		return FALSE;
	}
	snprintf(clipped, sizeof(clipped), "%s", reason);
	url_encode(clipped, encoded, sizeof(encoded));
	snprintf(path, sizeof(path), "/reports/debug?reason=%s&platform=%s&build=%ld", encoded,
		community_net_platform(), community_build_number());
	debug_report.ticket = community_net_send_text(path, text, "text/plain", NULL);
	free(text);
	if (!debug_report.ticket)
	{
		snprintf(why, (size_t)why_size, "The report could not be sent (too many requests at once): try again.");
		return FALSE;
	}
	platform_log("debug report: sending %ld bytes of debug.txt", size);
	debug_report.state = _debug_report_sending;
	debug_report.size = size;
	debug_report.began = system_milliseconds();
	debug_report.ended_at = 0;
	return TRUE;
}

short debug_report_poll(
	char *message,
	long message_size)
{
	int status = 0;
	int result;

	message[0] = 0;
	if (debug_report.state != _debug_report_sending)
		return _debug_report_idle;
	result = community_net_poll(debug_report.ticket, &status, debug_report.answer, sizeof(debug_report.answer));
	if (result == _community_net_waiting)
		return _debug_report_sending;
	debug_report.ticket = 0;
	debug_report.state = _debug_report_idle;
	debug_report.ended_at = system_milliseconds();
	debug_report.failed = !(result == _community_net_answered && status == 200);
	if (result == _community_net_answered && status == 200)
	{
		snprintf(message, (size_t)message_size, "Report sent. Thanks: we read it with your debug.txt.");
		snprintf(debug_report.said, sizeof(debug_report.said), "%s", message);
		platform_log("debug report: sent");
		return _debug_report_sent;
	}
	if (result == _community_net_answered && status == 429)
		snprintf(message, (size_t)message_size, "A report was sent a moment ago: wait a minute, then send again.");
	else if (result == _community_net_answered)
		snprintf(message, (size_t)message_size, "The server refused the report (%d).", status);
	else
		snprintf(message, (size_t)message_size, "The server did not answer: try again.");
	snprintf(debug_report.said, sizeof(debug_report.said), "%s", message);
	platform_log("debug report: not sent (%d, %d)", result, status);
	return _debug_report_failed;
}

boolean debug_report_status(
	char *line,
	long line_size,
	real *done,
	boolean *failed)
{
	unsigned long now = system_milliseconds();

	*failed = FALSE;
	if (debug_report.state == _debug_report_sending)
	{
		/* (one request: how far it is is not known, so the bar runs) */
		*done = -1.0f;
		snprintf(line, (size_t)line_size, "Sending %ld KB of debug.txt (%lu s)", (debug_report.size + 1023) / 1024,
			(now - debug_report.began) / 1000);
		return TRUE;
	}
	if (!debug_report.ended_at || now - debug_report.ended_at > DEBUG_REPORT_ENDED_SHOWN)
		return FALSE;
	*done = debug_report.failed ? 0.0f : 1.0f;
	*failed = debug_report.failed;
	snprintf(line, (size_t)line_size, "%s", debug_report.said);
	return TRUE;
}
