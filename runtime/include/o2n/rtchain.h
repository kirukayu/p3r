#pragma once

/*
 * P3R fork, rt_chain: two pieces of work of the render thread moved out of the way between the game thread's draw call and the frame's first command list.
 *
 * bit 0, uniform expressions early. UE4 collects the materials whose parameters changed and evaluates them all in the first command of a frame's drawing
 *   (UpdateDeferredCachedUniformExpressions, main.elf 0x38001e0; exp444, the corridor: 2.27 ms of every frame, right in front of the scene). The parameters
 *   come 4 to 10 ms before that, while the render thread mostly waits. A material that got as many parameters in this frame as in each of the two before is
 *   taken to be through: it is evaluated there and then, by the engine's own function, and taken off the list. One more parameter afterwards puts it on the
 *   list again, as ever: what is drawn has always been evaluated behind the last change.
 * bit 1, the flush in front of the scene. Behind InitViews the engine waits until the RHI thread is through (2.26 ms) and deletes the RHI resources nobody
 *   holds any more (0.61 ms). That needs the RHI thread idle once a frame, not at that place: it is done where the RHI thread idles anyway, in front of the
 *   scene (96 of 100 frames), or already with the material parameters when nothing is queued there.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "o2n/rewrite.h"

#define O2N_RTC_DELTA 0x47B000u /* main.elf's offsets to the module's */

enum {
    O2N_RTC_REQUESTS, /* materials put on the list */
    O2N_RTC_EARLY,    /* evaluated at once */
    O2N_RTC_AGAIN,    /* of those: got another parameter in the same frame (evaluated twice) */
    O2N_RTC_LATE,     /* still on the list when the frame's drawing starts */
    O2N_RTC_FRAMES,   /* times the list was worked off */
    O2N_RTC_FL_EARLY, /* flushes with the parameters */
    O2N_RTC_FL_SCENE, /* flushes in front of a scene */
    O2N_RTC_FL_TICKS, /* ticks (19.2 MHz) of those in front of a scene */
    O2N_RTC_N
};
extern volatile uint32_t g_o2n_rtc_on;           /* a test's switch, at any time */
extern volatile uint32_t g_o2n_rtc_n[O2N_RTC_N]; /* the render thread counts */

uint64_t o2n_rtc_reserve_words(void);
/* Before main's code is mapped; at: the address of its image. False with err set: the engine's own order stays (the switch is 0; hooks in place only forward). */
bool o2n_rtc_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz);
