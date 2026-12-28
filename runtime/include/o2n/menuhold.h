#pragma once

/*
 * P3R fork, menu_hold: the pause menu without the world behind it, and at 60 frames a second.
 *
 * What the game does by itself (main.elf, ACmpMainActor, the menu's actor; its state stands at +0x288): state 4 takes one picture of the field into a texture, state 5 hides every actor of the field
 * (0xd3d760), states 8 and 9 are the open menu, and only the step that begins in state 0xc shows the field again (8, now and then 0xa, 0xb, 0xc, a step each). The corridor one sees behind the letters is that one picture. But the engine
 * goes on rendering the main view: a scene with nothing in it, set up, lit, smoothed, toned (2.1 ms of the render thread a frame, 1.7 to 5 of the GPU), black, and the menu's background lies over all of it.
 *
 * bit 1, the main view is not rendered. The engine has a way out for it: FEngineShowFlags::Rendering off, and FDeferredShadingSceneRenderer::Render does its bookkeeping (new and gone primitives, the
 *   pool's targets) and returns. The bit is cleared in the renderer's own copy of the flags, for that one frame. Pictures taken of other scenes (the hero, a Persona) are renderers of their own and go on.
 *   It takes: the menu's actor in state 8 or 9; the last O2N_MH_SETTLE_US with an empty main view under the menu's background, as the replay saw it (gpu_unseen); the same primitives in the scene for
 *   O2N_MH_SAME frames and none waiting to be added. When the state leaves 8 the view is rendered again, empty: two frames before the field comes back where the actor's own step closes the
 *   menu, one where a page does (0xf5b8f4 has fifteen other callers, and they run after the step). One is enough: the last camera is that frame's, the upscaler begins anew behind an empty view in any case, and the
 *   exposure is fixed (its least and its most are the same number) in every field of the 36 dumps that show it.
 *   The window's picture, which the main view would have begun with a clear, is cleared by the replay (nvn_dk.c mh_*).
 * bit 2, the open menu runs at a refresh a frame (pacing.c), as long as it holds that; else at two, evenly (menupace.h). The menu's own clocks go by seconds.
 * bit 4, the menu's background is found wherever it stands among the draws into the window (a line of text of the field's drawn before it made gpu_unseen miss it: exp453, all of the menu).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "o2n/rewrite.h"

#define O2N_MH_HOLD 1u
#define O2N_MH_SIXTY 2u
#define O2N_MH_COVER 4u
#define O2N_MH_ALL 7u

enum {
    O2N_MHN_HELD,     /* main views not rendered */
    O2N_MHN_VIEWS,    /* main views asked for while the switch was on */
    O2N_MHN_NO_MENU,  /* rendered: the menu's actor is not in its open state */
    O2N_MHN_NO_PROOF, /* rendered: the replay has not seen an empty, covered view for long enough */
    O2N_MHN_CHANGED,  /* rendered: the scene's primitives changed lately */
    O2N_MHN_OTHER,    /* rendered: the scene was not to be read, or another view family follows at once */
    O2N_MHN_FRAMES,   /* the replay: frames without a main view, told by the render thread */
    O2N_MHN_BARE,     /* the replay: of those, frames whose window the menu's background did not cover (0 is expected; where it is missing the player sees black, as the empty view is) */
    O2N_MHN_LOST,     /* the replay: marks no frame came for (has to stay 0; also: a picture beside the main view that has a pyramid of depth of its own) */
    O2N_MHN_FLUSHES,  /* held frames in which nobody else had flushed the RHI thread */
    O2N_MHN_LATE,     /* the background found behind other draws into the window, frames with a main view (in one without nothing tells) */
    O2N_MHN_SIXTY,    /* frames begun for one refresh */
    O2N_MHN_IN,       /* times the menu went to 60 */
    O2N_MHN_OUT_MENU, /* times it went back: the menu closes, or its background is gone */
    O2N_MHN_OUT_MISS, /* ... pictures came late */
    O2N_MHN_OUT_NEED, /* ... a frame needs more than a refresh */
    O2N_MHN_NEED,     /* now: what a frame needs, us (the longest of the GPU, the game's thread, the slowest thread) */
    O2N_MHN_REST,     /* now: refreshes until 60 may be tried again */
    O2N_MHN_STATE,    /* now: the menu's state */
    O2N_MHN_PRIMS,    /* now: primitives in the scene */
    O2N_MHN_COUNT
};
extern volatile uint32_t g_o2n_mh_on;              /* the bits above, at any time */
extern volatile uint32_t g_o2n_mh_n[O2N_MHN_COUNT];
extern volatile uint32_t g_o2n_mh_mark;            /* the render thread to the replay: main views not rendered. Not a counter: O2N_MHN_HELD may be set to 0 at any time, this may not */
extern volatile uint32_t g_o2n_mh_settle_us;       /* bit 1: how long the view has to have been empty */
extern volatile uint32_t g_o2n_mh_sixty;           /* 1 while frames are begun for one refresh */
extern volatile uint32_t g_o2n_mh_since;           /* the replay: ms since the console started at which the view was seen empty under the background first, 0 while it is not */

#define O2N_MH_DELTA 0x47B000u /* main.elf's offsets to the module's */
#define O2N_MH_SAME 8u         /* frames: more than ever lie between the render thread and the replay */

/* Boot. mode: 0 off, 1 on, 2 loaded (hooks in place, off until poked). */
uint64_t o2n_mh_reserve_words(void);
bool o2n_mh_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz);

/* The render thread, at the start of every FDeferredShadingSceneRenderer::Render (rtchain.c): back is where it was called from, a main.elf offset. True: this one returns before it renders anything. */
bool o2n_mh_scene(uint8_t *renderer, uint64_t back);

/* The game's thread, as a frame begins (pacing.c, its lock held): the least refreshes it covers. least: without this; sound: the pacing knows where it stands; need: us; held, more: pacing.c's
   counts of late refreshes and of frames that took more than the least. */
uint32_t o2n_mh_least(uint32_t least, bool sound, uint32_t need, uint32_t held, uint32_t more);
