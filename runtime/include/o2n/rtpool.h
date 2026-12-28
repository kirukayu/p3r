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

extern volatile uint32_t g_o2n_rt_keep;
extern volatile uint32_t g_o2n_rt_n[4]; /* times the pool was left alone, emptied; menus without the room for it; MB in the pool now */
