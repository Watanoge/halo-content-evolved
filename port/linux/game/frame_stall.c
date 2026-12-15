/*
FRAME_STALL.C

Slow frames named in debug.txt, for finding where a device's frame goes
when nothing can be attached to it (the Switch): outside the profiling
build (configure.py --profile), profile_sections.h's sections time
themselves here with the performance counter (on the Switch and Android
the CPU's own timer, xbox_kernel.c: no system call), and a frame of a game
in progress longer than debug.slow_frame_ms writes one line:

  slow frame: 1180 ms, 8 ticks, connection 1, tick #1830: game_time_update
  1020 ms; game_tick.ai 700 ms x8 (longest 120); render 90 ms; ...

its length, the ticks it ran, the game's connection (0 alone, 1 a client,
2 the host), and its sections by their time, the longest first, each with
its runs and longest run when it ran more than once (none of under a
millisecond). Sections nest
(game_time_update holds the game ticks' parts, which hold none of the
others), so their times overlap. At most one line a second: a frame of a
second a line.

The sections are once a frame or once a tick, never in a loop over objects,
so the clock is read about a hundred times a tick.
*/

#include "cseries.h"
#include "cseries/errors.h"
#include "game/game.h"

#include "frame_stall.h"

#include <stdio.h>
#include <string.h>
#include <xtl.h>

long config_integer(char const *name);

enum
{
	/* the sections a line names, the longest first */
	FRAME_STALL_LINE_SECTIONS = 12,
	/* the threshold read again this often (frames), so the setting can change */
	FRAME_STALL_SETTING_FRAMES = 300
};

static struct
{
	struct frame_stall_section *first;
	struct frame_stall_section *last;
	long long frequency;
	long long frame_start;
	long long last_line;
	long threshold_ms;
	long setting_frames;
} frame_stall = { 0 };

static void frame_stall_list(struct frame_stall_section *section);

static long long frame_stall_now(void)
{
	LARGE_INTEGER now;

	QueryPerformanceCounter(&now);
	return (long long)now.QuadPart;
}

void frame_stall_enter(
	struct frame_stall_section *section)
{
	section->started = frame_stall_now();
}

/* (an exit without its enter, as a branch that leaves twice, counts nothing) */
void frame_stall_exit(
	struct frame_stall_section *section)
{
	long long elapsed;

	if (!section->started)
		return;
	elapsed = frame_stall_now() - section->started;
	section->started = 0;
	section->total += elapsed;
	section->calls++;
	if (elapsed > section->longest)
		section->longest = elapsed;
	frame_stall_list(section);
}

static void frame_stall_list(
	struct frame_stall_section *section)
{
	if (section->listed)
		return;
	section->listed = TRUE;
	section->next = NULL;
	if (frame_stall.last)
		frame_stall.last->next = section;
	else
		frame_stall.first = section;
	frame_stall.last = section;
}

void frame_stall_count(
	struct frame_stall_section *section,
	unsigned long count)
{
	section->counter = TRUE;
	section->calls += count;
	frame_stall_list(section);
}

static long frame_stall_ms(
	long long counts)
{
	return (long)(counts * 1000 / frame_stall.frequency);
}

static void frame_stall_write(
	long long frame_counts)
{
	struct frame_stall_section *chosen[FRAME_STALL_LINE_SECTIONS];
	struct frame_stall_section *section;
	char line[900];
	long chosen_count = 0;
	long index;
	int length;

	/* the longest sections, by insertion into a short sorted list (none of
	under a millisecond) */
	for (section = frame_stall.first; section; section = section->next)
	{
		long at = chosen_count;

		if (frame_stall_ms(section->total) < 1 || section->counter)
			continue;

		while (at > 0 && chosen[at - 1]->total < section->total)
			at--;
		if (at >= FRAME_STALL_LINE_SECTIONS)
			continue;
		if (chosen_count < FRAME_STALL_LINE_SECTIONS)
			chosen_count++;
		for (index = chosen_count - 1; index > at; index--)
			chosen[index] = chosen[index - 1];
		chosen[at] = section;
	}
	length = snprintf(line, sizeof(line), "slow frame: %ld ms, %d ticks, connection %d, tick #%ld:",
		frame_stall_ms(frame_counts), (int)game_time_get_elapsed(), (int)game_connection(), game_time_get());
	for (index = 0; index < chosen_count && length > 0 && length < (int)sizeof(line) - 1; index++)
	{
		section = chosen[index];
		if (section->calls > 1)
			length += snprintf(line + length, sizeof(line) - (size_t)length, "%s %s %ld ms x%lu (longest %ld)",
				index ? ";" : "", section->name, frame_stall_ms(section->total), section->calls,
				frame_stall_ms(section->longest));
		else
			length += snprintf(line + length, sizeof(line) - (size_t)length, "%s %s %ld ms",
				index ? ";" : "", section->name, frame_stall_ms(section->total));
	}
	/* (the counts after the times) */
	for (section = frame_stall.first; section && length > 0 && length < (int)sizeof(line) - 1; section = section->next)
	{
		if (section->counter && section->calls)
			length += snprintf(line + length, sizeof(line) - (size_t)length, "; %s %lu", section->name,
				section->calls);
	}
	error(_error_silent, "%s", line);
}

void frame_stall_frame_end(
	void)
{
	struct frame_stall_section *section;
	struct frame_stall_section *next;
	long long now = frame_stall_now();
	long long frame_counts;

	if (!frame_stall.frequency)
	{
		LARGE_INTEGER frequency;

		QueryPerformanceFrequency(&frequency);
		frame_stall.frequency = frequency.QuadPart > 0 ? (long long)frequency.QuadPart : 1;
	}
	if (frame_stall.setting_frames-- <= 0)
	{
		frame_stall.threshold_ms = config_integer("debug.slow_frame_ms");
		frame_stall.setting_frames = FRAME_STALL_SETTING_FRAMES;
	}
	frame_counts = frame_stall.frame_start ? now - frame_stall.frame_start : 0;
	frame_stall.frame_start = now;

	/* (a frame of a game, not of a map's loading: the frame a level loads in
	is as long as its loading, and runs no tick) */
	if (frame_stall.threshold_ms > 0 && frame_counts > 0 && game_in_progress() && game_time_get_elapsed() > 0 &&
		frame_stall_ms(frame_counts) >= frame_stall.threshold_ms &&
		now - frame_stall.last_line >= frame_stall.frequency)
	{
		frame_stall.last_line = now;
		frame_stall_write(frame_counts);
	}

	for (section = frame_stall.first; section; section = next)
	{
		next = section->next;
		section->total = 0;
		section->longest = 0;
		section->calls = 0;
		section->listed = FALSE;
		section->next = NULL;
	}
	frame_stall.first = frame_stall.last = NULL;
}
