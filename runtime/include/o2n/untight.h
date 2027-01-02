#pragma once

/*
 * P3R fork (7.32): the game's newer archives (.utoc, .ucas) as the builder packs them anew, a third smaller (evoker: engine/src/tight.rs). The engine reads them as ever: it asks for a block, and has the block unpacked by the name of zlib.
 * What lies there is ours: a mark, a way of sorting, which piece it is, where an earlier piece lies that this one was packed after (or not), a frame of Zstandard (1.6, by Meta, BSD; third_party/zstd) without its magic number.
 * What the port changes in the game's packages is laid over a piece once it is unpacked (o2n/puts.h).
 */

#include <stdbool.h>
#include <stdint.h>

#define O2N_UT_MARK 0x5Au /* a zlib stream's first byte ends in 8 */

/* in, in_bytes: a block that begins with the mark; out, out_bytes: where its plain bytes go, all of them. On the engine's threads: no heap, no thread storage; it may wait for another thread's piece and read the card. */
bool o2n_untight(void *out, uint32_t out_bytes, const uint8_t *in, uint32_t in_bytes);

enum { O2N_UTN_PIECES, O2N_UTN_KIB, O2N_UTN_US, O2N_UTN_AFTER, O2N_UTN_READ, O2N_UTN_HAD, O2N_UTN_WAITS, O2N_UTN_BAD, O2N_UTN_N };
extern volatile uint32_t g_o2n_ut_n[O2N_UTN_N]; /* pieces, KiB that came out, us on all threads together; pieces after an earlier one, earlier ones read from the card, found still unpacked; waits for a room; faults */
