/*
FRAME_STALL.H

Slow frames named in debug.txt (port/linux/game/frame_stall.c): outside the
profiling build, profile_sections.h's sections (the main loop's steps, the
game tick's parts, the distributed netcode's) time themselves here, and a
frame longer than debug.slow_frame_ms writes which of them took its time.
*/

#ifndef __FRAME_STALL_H
#define __FRAME_STALL_H

struct frame_stall_section
{
	char const *name;
	/* the performance counter at its start, 0 outside it */
	long long started;
	/* this frame's: its time in counts, its runs, the longest */
	long long total;
	long long longest;
	unsigned long calls;
	/* the sections run this frame, in the order they first ran */
	struct frame_stall_section *next;
	int listed;
	/* a count, not a time (frame_stall_count): its line gives the count */
	int counter;
};

void frame_stall_enter(struct frame_stall_section *section);
void frame_stall_exit(struct frame_stall_section *section);
/* a count for this frame's line, as "name N" (as the textures the SPV3
texture bridge read and let go: spv3_render_disabled.c) */
void frame_stall_count(struct frame_stall_section *section, unsigned long count);

/* once a frame, at its end (main.c) */
void frame_stall_frame_end(void);

#endif
