#pragma once

/*
 * P3R fork (7.32): the game's sounds as the builder packs them anew, a tenth to a fifth smaller and to the last byte the same (o2n/hcz.h; evoker: engine/src/sounds.rs). They lie in the game's older archives (.pak) as packed files do;
 * the engine reads them as ever: it asks for a piece of 64 KiB and has it unpacked by the name of zlib. What lies there begins with our mark.
 */

#include <stdbool.h>
#include <stdint.h>

/* Boot, before the engine's unpacking is ours. */
bool o2n_soundpack_start(void);

/* in, in_bytes: a piece that begins with HCZ_MARK; out, out_bytes: where its plain bytes go, all of them. On the engine's threads: no heap, no thread storage; it may wait for another one's room. */
bool o2n_soundpack_give(void *out, uint32_t out_bytes, const uint8_t *in, uint32_t in_bytes);

enum { O2N_SPN_PIECES, O2N_SPN_KIB, O2N_SPN_US, O2N_SPN_WAITS, O2N_SPN_BAD, O2N_SPN_N };
extern volatile uint32_t g_o2n_sp_n[O2N_SPN_N]; /* pieces, KiB that came out, us on all threads together, waits for a room, faults */
