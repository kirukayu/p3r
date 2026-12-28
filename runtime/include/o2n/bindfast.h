#pragma once

/*
 * P3R fork (sf184): what a draw of the game binds, with less work (src/runtime/nvn.c, from "bind_fast" on).
 *
 * Before every draw P3R's RHI (main.elf 0x400b480; dispatches: 0x4008ab0) uploads for each shader stage the table of its shader
 * resource views (0x401b6c0) and, when a parameter was set since the last one, the shader's loose constants (0x401ba80): it
 * takes uniform memory, copies the bytes there and binds the place. It never looks whether the same bytes are bound already: in
 * the school corridor 44 % of the tables are, and 80 % of the vertex shaders' constants (exp313's dump). The runtime then read
 * each table back from that uncached memory to record it (OP_SRV_SNAP), and found every buffer's GPU address by way of its
 * pool's windows.
 *
 * Both functions are the runtime's here. Bytes that the same recording has bound at that place already are not uploaded, bound,
 * recorded and replayed again; what the GPU reads is the same. The uniform memory they lie in stays the game's until the GPU is
 * done with the recording, as it does for every constant that is bound once and used by many draws.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "o2n/rewrite.h"

/* g_o2n_bind_on (game.ini bind_fast = off | on | loaded: 0, all but the check, 0 until poked): */
enum {
    O2N_BIND_FLAT = 1,   /* addresses in pools of one GPU block from a flat table (nvn_priv.h g_nvn_flat) */
    O2N_BIND_TABLES = 2, /* the tables by the runtime's function, recorded from the game's own cached copy */
    O2N_BIND_SAME = 4,   /* tables that are bound already are left out */
    O2N_BIND_CONSTS = 8, /* the same for the loose constants */
    O2N_BIND_CHECK = 16, /* a test: what would be left out is compared with the memory bound now, then bound all the same */
    O2N_BIND_ALL = 15
};
extern volatile uint32_t g_o2n_bind_on;
/* Since the start: tables bound, tables left out, constants bound, constants left out, the check's differences, binds without
   a book (more recordings at once than there are books, or more bytes than a book holds). */
enum { O2N_BINDC_TABLE, O2N_BINDC_TABLE_SAME, O2N_BINDC_CONST, O2N_BINDC_CONST_SAME, O2N_BINDC_DIFFERS, O2N_BINDC_NO_BOOK, O2N_BINDC_N };
extern uint64_t g_o2n_bind_n[O2N_BINDC_N];

/* Boot, before main is mapped: puts both functions in (img: main's image, writable; at: its address when it runs). False with
   err set when a word is not the one expected (another build of the game) or a branch does not reach: the game's own stay. */
bool o2n_bind_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz);
/* Words of the patch area o2n_bind_install takes. */
uint64_t o2n_bind_reserve_words(void);

/*
 * gpu_cut: the frame's one long command buffer in pieces.
 *
 * P3R's RHI ends a command buffer four times a frame: at the engine's hint (about 1,350 of the corridor's 14,700 records), at the frame's
 * end (all the others) and twice for the present. The service thread has nothing to read while the RHI thread records the long one, then
 * 13 ms of it at once, and all that time lies in the frame's way to the screen. The engine has the cut: nvn.SubmitPeriodically (off: -1)
 * ends the command buffer after a draw (main.elf 0x400b390, 0x400ba04, 0x400bd08: counter + 1 >= the value: 0x4008560). It reads the value
 * right after the draw's NVN call, on the same thread: so that call (nvn.c cut_ask) says 1 when the service thread is about to run dry and
 * there is enough recorded, and a number no counter reaches otherwise.
 */
extern volatile uint32_t g_o2n_cut_on;    /* 0: the engine's own command buffers; 1: cut (live) */
extern volatile uint32_t g_o2n_cut_min;   /* bytes of records a piece has at least (live) */
extern volatile uint32_t g_o2n_cut_ahead; /* submits queued or running with which the next piece is still cut: 0 only when dry (live) */
enum { O2N_CUTC_CUT, O2N_CUTC_DRY, O2N_CUTC_GOES_ON, O2N_CUTC_NULL_RT, O2N_CUTC_UBO, O2N_CUTC_N };
extern uint32_t g_o2n_cut_n[O2N_CUTC_N];  /* since the start: pieces cut; lists handed over because nothing more was there; pieces that went on
                                             in the list before; unbinds of the targets left out; uniform buffers that were bound already */
/* state_keep: bits. 1: an unbind of the targets that the next bind follows at once is not recorded; 2: a uniform buffer the recording has
   at that place already is not recorded; 4: the replay binds the kept states again with new targets (what the engine did until its cache is
   no longer emptied there: the patch lines at main.elf 0x400a834, 0x400a83c, 0x400a84c, 0x400a854 need this bit). */
extern volatile uint32_t g_o2n_keep_on;
