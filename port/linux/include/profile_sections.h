/*
PROFILE_SECTIONS.H

The profiling build's CPU sections around the game's steps (configure.py
--profile, port/linux/src/profile_trace.c): in a normal build each wraps
its statement and times it for the slow frames' lines (frame_stall.c).
*/

#ifndef __PROFILE_SECTIONS_H
#define __PROFILE_SECTIONS_H

#include "frame_stall.h"

#ifdef HALO_PROFILE

#include "cseries/profile.h"

/* call sites have no trailing semicolon. a call site may be an unbraced
if-branch: profile_scope is one braced statement in either build. */
#define PROFILE_SECTION(variable, name) static struct profile_section variable = { name, NONE, TRUE };
#define profile_scope_enter(variable) profile_enter(variable)
#define profile_scope_exit(variable) profile_exit(variable)
#define profile_scope(variable, statement) { profile_enter(variable) statement profile_exit(variable) }

#else

/* port: outside the profiling build, the sections time themselves for the
slow frames' lines in debug.txt (port/linux/game/frame_stall.c,
debug.slow_frame_ms): a counter read at each end, nothing else */
#define PROFILE_SECTION(variable, name) static struct frame_stall_section variable = { name };
#define profile_scope_enter(variable) frame_stall_enter(&variable);
#define profile_scope_exit(variable) frame_stall_exit(&variable);
#define profile_scope(variable, statement) { frame_stall_enter(&variable); statement frame_stall_exit(&variable); }

#endif

#endif
