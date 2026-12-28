#pragma once

/*
 * P3R fork (sf192), tiled_data = use (src/runtime/nvn.c late_*, notes/late_data): what lies in a texture's memory when it is made is
 * put into this console's order only when something is about to read it.
 *
 * Of every 128 bytes of a block-linear texture the second and the third 32 change places between the Switch 2 and the Switch 1. A texture
 * that is made over memory which already holds data may be a finished one from a file, so nvnTextureInitialize exchanged those bytes on the
 * spot (raw_init): for some titles that is right. P3R's textures are filled by GPU copies afterwards, and what lies there at first is what
 * some older texture left: 1266 MiB of it was exchanged in half an hour, eight bytes at a time out of uncached memory, on the render
 * thread, in frames of 70 to 180 ms (exp328). Of 1290 such textures not one kept what it was made over (exp331).
 *
 * Now such a texture is only noted down, with a bit for every level (and layer) that the GPU has not written. A copy over a whole level takes
 * its bit away; when none is left there is nothing to exchange, ever. Whatever else happens first - a shader or a copy reads it, something is
 * written over part of a level, the game flushes its memory - the levels that still have their bit are exchanged before that, as
 * nvnTextureInitialize did.
 */

#include <stdbool.h>
#include <stdint.h>

/* Boot: 0 when the texture is made, 1 when it is first read. */
void o2n_late_set(uint32_t mode);
/* Any thread: whether texture slot waits so. */
bool o2n_late_has(uint32_t slot);
/* A shader is about to read (or write) texture slot, which waits: its levels are exchanged now. */
void o2n_late_read(uint32_t slot);
/* The frame pacing window's line. */
void o2n_late_report(void);
/* n bytes (a multiple of 32) read in vector registers: uncached memory gives 32 bytes for the price of 8. */
void o2n_raw_read(void *to, const void *from, uint32_t n);

/* Textures that wait; 0: the bindings need not be looked at. */
extern uint32_t g_o2n_late_watch;
/* Live, for tests: o2n_late_set's mode. */
extern volatile uint32_t g_o2n_late_on;
/* Counters, for peeks (tools/hitch/late.py). */
enum {
    LATEN_NOTED,      /* textures noted down */
    LATEN_BYTES,      /* their bytes */
    LATEN_WRITTEN,    /* all of whose levels the GPU wrote before anything read them */
    LATEN_GONE,       /* finalized with levels nobody wrote or read */
    LATEN_READ,       /* exchanged because a shader read them */
    LATEN_COPIED,     /* ... because a copy read them */
    LATEN_PART,       /* ... because the GPU was about to write part of a level, or by another way than a copy */
    LATEN_FLUSHED,    /* ... because the game flushed their memory */
    LATEN_FULL,       /* no room to note one: exchanged at once */
    LATEN_DONE_BYTES, /* bytes exchanged after all */
    LATEN_DONE_TICKS, /* the time that took, 19.2 MHz */
    LATEN_LEFT_LEVELS, /* levels that still had their bit when exchanged, of textures the GPU had written in part */
    LATEN_INIT,       /* raw_init: textures exchanged when made (mode 0, or not a kind that waits) */
    LATEN_INIT_BYTES,
    LATEN_INIT_TICKS,
    LATEN_MOST,       /* the most waiting at once */
    LATEN_N
};
extern volatile uint64_t g_o2n_late_n[LATEN_N];
