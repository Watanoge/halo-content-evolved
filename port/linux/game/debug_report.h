/* debug_report.h

A problem report: this machine's debug.txt sent to the community server
with the player's words of what went wrong (Social > MY ACCOUNT > REPORT A
PROBLEM, social_menu.c). The server keeps the account's last file and every
report's words with when it came (api-opence's database/halo_reports.js). */

#ifndef __DEBUG_REPORT_H
#define __DEBUG_REPORT_H

#include "cseries/cseries.h"

enum
{
	_debug_report_idle,
	_debug_report_sending,
	_debug_report_sent,
	_debug_report_failed
};

/* the debug.txt sent with `reason` (UTF-8, at most DEBUG_REPORT_REASON_MAXIMUM
characters kept): FALSE, and why in `why`, when it cannot be (no debug.txt,
offline, one being sent) */
#define DEBUG_REPORT_REASON_MAXIMUM 160
boolean debug_report_send(
	char const *reason,
	char *why,
	long why_size);

/* the report's state: sending, else idle; sent or failed once, as its
answer comes, with what to tell the player in `message` */
short debug_report_poll(
	char *message,
	long message_size);

/* the popup's (social_menu.c's): a line of how it goes (or how it ended, for
a while after), how far (0-1; below 0: not known, the bar runs), and
whether it failed; FALSE when there is nothing to show */
boolean debug_report_status(
	char *line,
	long line_size,
	real *done,
	boolean *failed);

#endif
