#pragma once

/*
 * P3R fork (sf544), fast_unlock and fast_unpack: the game's data out of its containers in a third of the processor's time.
 *
 * Every 64 KiB of the game's files is locked (AES-256, each 16 bytes by itself) and packed (zlib). The engine unlocks it with the textbook's tables (FAES::DecryptData, main.elf 0x194db60) and unpacks it with
 * zlib 1.2.11 as it came (FCompression::UncompressMemory, 0x19581ec): on this processor some 60 and 120 MB a second and core. A load brings 250 to 400 MB.
 *
 * The processor has instructions for the first (one round of sixteen bytes a clock), and libdeflate does the second two to three times as fast. The bytes are the same: the first call is worked out both ways and
 * compared, a block that libdeflate cannot unpack to exactly the size asked for (it checks the sum behind the block) goes to the game's own function.
 */

#include <stdbool.h>
#include <stdint.h>

enum { O2N_UP_UNLOCK, O2N_UP_UNPACK, O2N_UP_KINDS };
uint64_t o2n_up_target(uint32_t kind);
void o2n_up_ready(uint32_t kind, uint64_t engine_fn);

extern volatile uint32_t g_o2n_up_on; /* bit 0: unlock, bit 1: unpack; live */
enum { O2N_UPN_CALLS, O2N_UPN_KIB, O2N_UPN_US, O2N_UPN_OWN, O2N_UPN_OWN_KIB, O2N_UPN_OWN_US, O2N_UPN_BAD, O2N_UPN_N };
extern volatile uint32_t g_o2n_up_n[O2N_UP_KINDS][O2N_UPN_N]; /* ours: calls, KiB that came out, us on all threads together; the game's own the same; blocks ours could not do (or the first compare failed) */
