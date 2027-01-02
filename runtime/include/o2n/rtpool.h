#pragma once

/*
 * P3R fork (sf271), keep_targets: the engine's pool of render targets is left alone while the pause menu is open.
 *
 * The engine keeps the targets a frame is done with in a pool (FRenderTargetPool) and finds them there again in the next one. Two things empty that pool of all that is
 * free at the moment (FreeUnusedResources, main.elf 0x1ffb900): the scene's targets change their size, and a world is closed. A page of the pause menu that shows a
 * Persona does both: a picture of 1024 x 1024 makes the scene's targets 1280 x 1024 while it is open, and the Persona stands in a small world of its own that goes when
 * the page does. So all of the scene's targets were made anew when the page opened, when it closed and once more 45 frames later: 14 to 21 blocks of GPU memory, 70 to
 * 121 ms in one frame each time (exp407, exp410).
 *
 * The wrapped function does nothing while g_o2n_rt_keep is set. Both sizes then lie in the pool side by side, some 140 MB more, and a page turns without a new block after
 * the first one. port_menu.c (targets_keep) sets it under the menu, where the game can still take 300 MB, and has the engine give the extra ones back a few a frame
 * once the menu is gone, by its own rule: what has not been used for three frames goes, the oldest first, while the pool is larger than r.RenderTargetPoolMin.
 */

#include <stdbool.h>
#include <stdint.h>

uint64_t o2n_rt_target(void);
void o2n_rt_ready(uint64_t engine_fn);
bool o2n_rt_there(void);

/*
 * (sf440) targets_floor: the scene's targets are never smaller than 1280 x 720. The engine asks for 99 % of the picture in the field (1268 x 716) and for all of it under
 * the pause menu, and made every one of them anew each time one took the other's place, with its whole pool emptied: the menu's opening, its closing, a battle's start, a
 * loading. FSceneRenderTargets::ComputeDesiredSize (main.elf 0x29f9180) is wrapped: the engine's answer, but not less than the floor.
 */
uint64_t o2n_rt_size_target(void);
void o2n_rt_size_ready(uint64_t engine_fn);
extern volatile uint32_t g_o2n_rt_floor;     /* width | height << 16; 0: the engine's own size */
extern volatile uint32_t g_o2n_rt_size_n[4]; /* asked; made larger; changes of the answer; the answer, width | height << 16 */

/*
 * (sf584) Where there is less room than that. Whoever goes through Personas quickly (the pages of the menu; R held in a battle) had the whole set made anew two or three
 * times a second: the engine goes back to 1280 x 720 three frames after a picture of 1024 x 1024, and what it lets go of is deleted three frames later still. Two and
 * three sets lay side by side, 275 MB more than one, and the game asked for memory that was not there and stopped (GitHub, issues 5 and 6). So:
 *   - the large size stays until O2N_RT_HOLD_US after the last such picture (or until the menu closes), and meanwhile a small world that closes does not empty the pool:
 *     what it used is what the next one asks for;
 *   - when the size does change, everything that waits to be deleted goes at once, before the new set is made, by the engine's own function
 *     (FRHIResource::FlushPendingDeletes, main.elf 0x1f79220): it waits for the card first. The game's layer over NVN has a list of its own of what the card may still
 *     read; its RHIFlushResources (0x4021f00) empties that one. And before both the pool itself: what it lets go of lies in a list of its own (DeferredDeleteArray)
 *     until the frame is done, so the new set was made beside the old one whatever came after (sf591: 130 MB).
 */
#define O2N_RT_ROOM 300u        /* MB the game can still take: with less, both sizes never lie side by side */
#define O2N_RT_HOLD_US 1500000u
#define O2N_RT_FLUSH_FROM_EMPTY 0x826E0u /* where that function begins, before FreeUnusedResources */
#define O2N_RT_RHI 0x6520CE0u            /* from there to the engine's GDynamicRHI, */
#define O2N_RT_RHI_FLUSH 0x20A8CE0u      /* and to its RHIFlushResources, */
#define O2N_RT_RHI_SLOT 118u             /* which is this one in its table */
#define O2N_RT_RELEASE 0x82E10u          /* and to FPooledRenderTarget's Release */
#define O2N_RT_POOL_LIST 0x30u           /* the pool's list: a pointer, how many (32 bits) */
void o2n_rt_flush_ready(uint64_t engine_fn);
extern volatile uint32_t g_o2n_rt_hold_us, g_o2n_rt_flush; /* a test's switches: 0: as until sf583; the second: MB of room, with less all is let go of first */
extern volatile uint64_t g_o2n_rt_from[8];  /* who emptied the pool, the last eight (return addresses), g_o2n_rt_from_n so far */
extern volatile uint32_t g_o2n_rt_from_n;
extern volatile uint32_t g_o2n_rt_menu;                    /* port_menu.c: the pause menu is open */
extern volatile uint32_t g_o2n_rt_hold_n[4]; /* answers held; emptyings left out meanwhile; times all was let go of first; the longest of them, us */

extern volatile uint32_t g_o2n_rt_keep;
extern volatile uint32_t g_o2n_rt_n[4]; /* times the pool was left alone, emptied; menus without the room for it; MB in the pool now */
