#pragma once

/*
 * Loading game code into the launcher's own process (process model A).
 *
 * The image is built in heap memory, then aliased into the code region with
 * svcMapProcessCodeMemory and given per-segment permissions with
 * svcSetProcessMemoryPermission, the same primitive nx-hbloader uses for
 * NROs. Both SVCs need a real handle to our own process (the pseudo-handle
 * is rejected), which is obtained by sending CUR_PROCESS_HANDLE to ourselves
 * as a copied handle over a private session.
 *
 * Heap layout while a game is loaded (one contiguous heap):
 *
 *   [launcher heap, O2N_LAUNCHER_HEAP][arena source][game stack source]
 *   [pad to 2 MiB][game heap, created by the game's SetHeapSize]
 *
 * The heap can only grow and shrink at its end, so the arena source stays
 * where it is for as long as the game runs.
 */

#include <stdbool.h>
#include <stdint.h>

#include "o2n/nso.h"

/* The runtime's newlib heap. It also holds the GPU driver's transfer
   memory (O2N_NV_TRANSFERMEM, src/runtime/gfx_service.c). P3R fork: 64 MiB,
   not 80: svcSetHeapSize commits all of it, and the most malloc took in the
   2026-12-14 runs (boot, movies, the prologue, the school) was 44.5 MiB with
   the 24 MiB transfer memory, so 16 MiB more is left to the game. (sf179) 48:
   the transfer memory is 8 MiB now; the rest took 34.5 MiB at most (exp320 to
   exp322, a peak while the packs are opened), so 5.5 MiB stay, as before. (12-24) 64 again: what came since (frame generation, the interface's motion,
   lean meshes, the kept world) took it to 48.9 of 48 MiB and 48.3 in the last two long runs (exp420, exp444). A malloc that fails there loses a shader or
   the driver's memory; the first start with two more modules in it (exp446) hung the console. */
#define O2N_LAUNCHER_HEAP (64ULL << 20)
#define O2N_HEAP_ALIGN 0x200000ULL

/* Real handle to our own process; cached after the first call. */
uint32_t o2n_loader_self(uint32_t *out_rc);
/* Connects to sm: again after it was released; retries while the session
   slot is still being freed. Returns the last result. */
uint32_t o2n_sm_reopen(void);

/* Resizes the heap to O2N_LAUNCHER_HEAP + extra (extra 2 MiB aligned) and
 * returns the address right after the launcher heap. */
uint32_t o2n_heap_set_extra(uint64_t extra, uint64_t *extra_base);
uint64_t o2n_heap_base(void);

/* Our own NSO's mapped range (text through BSS). */
void o2n_loader_launcher_image(uint64_t *start, uint64_t *end);

/* Applies text RX, rodata R, data+BSS RW to one module mapped at base. */
uint32_t o2n_loader_protect_module(uint64_t base, const O2nNsoHeader *h, uint64_t size);

/* Unmaps one module (per segment, as nx-hbloader does). */
uint32_t o2n_loader_unmap_module(uint64_t dst, uint64_t src, const O2nNsoHeader *h,
                                 uint64_t size);
