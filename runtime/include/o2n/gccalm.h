#pragma once

/*
 * P3R fork (sf245 to sf247), collect_calm: the engine's garbage collection when nobody sees it.
 *
 * The game asks for a full collection after nearly every action of a battle and whenever a level goes (UEngine::ForceGarbageCollection), and the engine starts
 * one by itself every 300 s. Each takes the game's thread 30 to 60 ms and three workers 20 ms each at the same time: a frame of 60 to 80 ms. Seen on the
 * console (exp378, a battle): 28 wishes in a minute, in bursts (five levels gone in six frames: five collections), and most of them a few frames up to a second
 * BEFORE the camera's next jump: the picture stops in the middle of a movement.
 *
 * At a jump the picture changes as a whole, and nobody sees that the last one stayed 60 ms longer. So a wish waits for the camera's next jump, 45 frames at the
 * most; with it all that came meanwhile. The engine's own every 120 s waits for one too. As soon as the game can take less than GC_ROOM more, nothing waits.
 *
 * (sf343) "A minute at the most" was the first rule for the engine's own, and whoever walks about for a while had one frame of 100 to 115 ms every three minutes (exp447, the school's corridor: 71 to 87 ms of
 * the game's thread). There is always a better moment before long: it waits for ten minutes now (g_o2n_gc_late), and the pause menu counts as one, once it has covered the world for a second and a half.
 * And a wish that may wait at all waits 300 frames for a jump, not 45 (g_o2n_gc_jump): a battle's camera jumps every few seconds.
 *
 * Not every wish may wait that long, and the settings name those by the place their callers come back to:
 *   now    passes at once. The game's list of loads has 96 places, which come back when a load's object is collected: with fewer than nine free it asks
 *          (main.elf 0xe721c0), and with none it writes through a null pointer.
 *   soon   three frames without another wish, eight at the most: a level streamed out has to be gone before it is asked for again, or the old one comes back
 *          with all that happened to it.
 *
 * Wrapped: UEngine::ConditionalCollectGarbage, once a frame on the game's main thread, and UEngine::ForceGarbageCollection, any place on it. No file, no log, no
 * thread storage there.
 */

#include <stdint.h>

/* The wraps' addresses, and boot's answer: the ways on into the engine's own, main's base, and where gc.TimeBetweenPurgingPendingKillObjects lies (float, s; 0: not
   yet known). */
uint64_t o2n_gc_target(void);
uint64_t o2n_gc_force_target(void);
void o2n_gc_ready(uint64_t engine_fn, uint64_t force_fn, uint64_t base, uint64_t between);

extern volatile uint32_t g_o2n_gc_calm; /* 1 on; a test's switch */
extern volatile uint32_t g_o2n_gc_room; /* MB the game must still be able to take */
#define O2N_GC_CALLERS 8u
extern volatile uint32_t g_o2n_gc_callers[O2N_GC_CALLERS]; /* main's offset the caller comes back to, + 1: now, + 2: soon; 0: none */
extern volatile uint32_t g_o2n_gc_late; /* s the engine's own waits beyond its time at the most */
extern volatile uint32_t g_o2n_gc_jump; /* frames a wish waits for a jump at the most */
/* Wishes that passed at once, wishes that waited; collections of ours: at a jump, after a burst of levels, for want of room, after a while, under the pause menu;
   (sf351) collections one or two frames behind another: a few at a load, never more and more. */
enum { O2N_GCN_PASSED, O2N_GCN_WAITED, O2N_GCN_JUMP, O2N_GCN_LEVELS, O2N_GCN_ROOM, O2N_GCN_LATE, O2N_GCN_MENU, O2N_GCN_ROW, O2N_GCN_COUNT };
extern volatile uint32_t g_o2n_gc_n[O2N_GCN_COUNT];
/* The last wishes and collections: main's offset the caller comes back to (0: a collection was done), the frame, s since the last one x 1000, full. */
#define O2N_GC_RING 256u
extern volatile uint32_t g_o2n_gc_log[O2N_GC_RING][4], g_o2n_gc_log_n;
/* The camera's last jumps: the frame, how far (units), how much it turned (degrees x 10). */
extern volatile uint32_t g_o2n_gc_cuts[64][3], g_o2n_gc_cuts_n;
