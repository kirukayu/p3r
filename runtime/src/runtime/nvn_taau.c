/*
 * P3R fork: gpu_taau (o2n/config.h; notes/upscaler, the notes' temporal upscaler v2): two fragment passes
 * in place of UE 4.27's MainUpsampling compute dispatch (TAAStandalone, a plain one-output permutation), on a graphics
 * queue of this module's own, between two of the game's lists as the DLSS stand-in's upscaler runs (nvn_dk.c
 * taau_dispatch ends the list with a fence, waits for this module's fence in the next one): the game's queue keeps its
 * state.
 *
 * Pass 1, over the input view (0, 0 to InputViewSize, P[11].xy): the nearest surface's motion, the scene tone-mapped
 * and the box the history must fit in, into an RGBA16F target (two, used in turn: pass 1 reads last frame's) and
 * three R11G11B10F ones of this module's, sized for the scene colour texture. Pass 2, over the output rectangle
 * (OutputViewportRect, P[8]): the blend with the game's history into the dispatch's own output texture, which is the
 * next frame's history. Both read the dispatch's uniform buffers 0 (the TAA parameters) and 1 (View) where the game
 * left them, and its textures through views made from its texture pool's registrations (nvn_dk.c). Point sampling
 * for colour, depth, velocity, exposure, stencil and the motion targets; bilinear for the toned scene, the box and
 * the history; all clamped to the edge.
 *
 * The passes' binaries are the notes' (notes/upscaler/out2: pass1_frag_5, sha256 71e3f72b...;
 * pass2_frag_1, 20c5d8f8...), built with the P3R uam fork and checked by its scripts, embedded from
 * src/runtime/shaders_bin: the stock uam miscompiles texture-heavy shaders (app/Makefile). The full-screen triangle
 * is the present upscalers' upscale_vsh.
 *
 * At the first use a self-check draws gl_FragCoord.y into an R32F target and 1 + 1.9/64 into an R11G11B10F one,
 * copies both to memory and reads them back. The rows must be memory's rows (row y is what the game's compute shader
 * calls row y), else the passes stay off; the constant tells whether this GPU's R11G11B10F writes truncate (1 + 1/64)
 * or round (1 + 2/64), logged for the notes: pass 1 rounds before it writes, which assumes truncation.
 * Service thread.
 */

#include <switch.h>

#include <deko3d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvn_priv.h"
#include "ownlean.h" /* (sf346) */
#include "o2n/config.h" /* P3R fork (sf87): O2N_PATH_MAX */
#include "o2n/gfx.h"
#include "o2n/log.h"
#include "o2n/portmenu.h" /* (sf346) g_o2n_cam_still */

#include "taau1_fsh_dksh.h"
#include "taau1f_fsh_dksh.h"
#include "taau2_fsh_dksh.h"
#include "taau2f_fsh_dksh.h"
#include "taau2o_fsh_dksh.h"
#include "taau3p1_fsh_dksh.h"
#include "taau3p2_fsh_dksh.h"
#include "taau3p2s_fsh_dksh.h"
#include "taau3p1l_fsh_dksh.h"
#include "taau3p2l_fsh_dksh.h"
#include "taau3p1e_fsh_dksh.h"
#include "taau3p2e_fsh_dksh.h"
#include "taau3p1m_fsh_dksh.h" /* P3R fork (sf72): out3/pass1_slim */
#include "taau3p2m_fsh_dksh.h" /* out3/pass2_slim */
#include "boxe_fsh_dksh.h" /* P3R fork (sf171): notes/box_blur/console */
#include "fgcells_fsh_dksh.h" /* P3R fork (sf163): notes/framegen/console */
#include "fgout_fsh_dksh.h"
#include "fgeven_fsh_dksh.h" /* (sf229) */
#include "fgcells1_fsh_dksh.h" /* (sf233) */
#include "fgcells2_fsh_dksh.h"
#include "fglight_fsh_dksh.h" /* (sf253) */
#include "cmwatch_fsh_dksh.h" /* (sf239) */
#include "cmp2_fsh_dksh.h"
#include "cmp2l_fsh_dksh.h" /* (sf255) */
#include "cmp2c_fsh_dksh.h" /* (sf275) */
#include "fap1_fsh_dksh.h"
#include "fga_mark_fsh_dksh.h"
#include "fga_cells1_fsh_dksh.h"
#include "fga_cells2_fsh_dksh.h"
#include "fga_even_fsh_dksh.h"
#include "fga_out_fsh_dksh.h"
#include "fap1m_fsh_dksh.h" /* (sf278) notes/upscaler/plate */
#include "fap1p_fsh_dksh.h"
#include "people_vsh_dksh.h" /* (sf368) notes/framegen/people */
#include "people_who_fsh_dksh.h"
#include "people_made_fsh_dksh.h"
#include "people_world_fsh_dksh.h"
#include "people_over_fsh_dksh.h"
#include "people_ui_fsh_dksh.h"
#include "fgad_mark_fsh_dksh.h"
#include "fgad_cells1_fsh_dksh.h"
#include "fgad_cells2_fsh_dksh.h"
#include "fad1m_fsh_dksh.h"
#include "fad1p_fsh_dksh.h"
#include "fad1mf_fsh_dksh.h"
#include "people_plate_fsh_dksh.h"
#include "people_fog_fsh_dksh.h"
#include "people_fog2_fsh_dksh.h"
#include "people_light_fsh_dksh.h" /* (sf408) */
#include "people_light_vsh_dksh.h" /* (sf479) */
#include "people_plate_vsh_dksh.h"
#include "people_over2_fsh_dksh.h" /* (sf481) */
#include "people_ui2_fsh_dksh.h"
#include "people_out_fsh_dksh.h" /* (sf416) */
#include "people_who4_fsh_dksh.h" /* (sf417) */
#include "people_made4_fsh_dksh.h"
#include "people_fogfx_fsh_dksh.h" /* (sf419) */
#include "people_cover_fsh_dksh.h" /* (7.32) */
#include "people_stand_fsh_dksh.h" /* (7.32) */
#include "people_calm1_fsh_dksh.h" /* (7.32) */
#include "people_calm2_fsh_dksh.h" /* (7.32) */
#include "people_still_fsh_dksh.h" /* (7.32) */
#include "people_next_fsh_dksh.h" /* (7.32) */
#include "people_next_vsh_dksh.h" /* (7.32) */
#include "people_rims_fsh_dksh.h" /* (7.32) */
#include "people_world_vsh_dksh.h"
#include "people_edge_fsh_dksh.h"
#include "people_pull_vsh_dksh.h" /* (sf519) */
#include "people_pull_fsh_dksh.h"
#include "uix_vsh_dksh.h" /* (7.32) shaders_own */
#include "uix_begin_fsh_dksh.h"
#include "uix_known_fsh_dksh.h"
#include "fgld_mark_fsh_dksh.h"
#include "fgld_cells1_fsh_dksh.h"
#include "fgld_cells2_fsh_dksh.h"
#include "fald1m_fsh_dksh.h"
#include "fald1p_fsh_dksh.h"
#include "fald1mf_fsh_dksh.h" /* (sf512) */
#include "fald1pf_fsh_dksh.h"
#include "people_tiles_fsh_dksh.h"
#include "people_who0_fsh_dksh.h"
#include "people_who2_fsh_dksh.h"
#include "people_who3_fsh_dksh.h"
#include "fad1pf_fsh_dksh.h"
#include "cmp2p_fsh_dksh.h"
#include "cmp2cp_fsh_dksh.h"
#include "fga_cells1p_fsh_dksh.h"
#include "fga_cells2p_fsh_dksh.h"
#include "fga_outp_fsh_dksh.h"
#include "plate_fsh_dksh.h"
#include "ow_p2cp_early_fsh_dksh.h" /* (sf346) notes/upscaler/own */
#include "ow_p2cp_late_fsh_dksh.h"
#include "ow_p2c_early_fsh_dksh.h"
#include "ow_p2c_late_fsh_dksh.h"
#include "ow_p2f_early_fsh_dksh.h"
#include "ow_p2f_late_fsh_dksh.h"
#include "ow_p1p_fsh_dksh.h"
#include "ow_p1m_fsh_dksh.h"
#include "ow_p1f_fsh_dksh.h"
#include "ow_markp_fsh_dksh.h"
#include "ow_mark_fsh_dksh.h"
#include "ow_cells1p_fsh_dksh.h"
#include "ow_cells1_fsh_dksh.h"
#include "ow_cells2p_fsh_dksh.h"
#include "ow_cells2_fsh_dksh.h"
#include "ow_even_fsh_dksh.h"
#include "ow_outp_fsh_dksh.h"
#include "ow_plate_fsh_dksh.h"
#include "veil_vsh_dksh.h"
#include "late_vsh_dksh.h"
#include "late_was_fsh_dksh.h"
#include "late_calm_fsh_dksh.h"
#include "late_zero_fsh_dksh.h"
#include "fga_kinds_fsh_dksh.h"
#include "fga_plain_fsh_dksh.h"
#include "late_mark_fsh_dksh.h"
#include "late_cells1_fsh_dksh.h"
#include "late_cells2_fsh_dksh.h"
#include "late_fx_fsh_dksh.h"
#include "late_body1_fsh_dksh.h"
#include "late_body2_fsh_dksh.h"
#include "fgab_mark_fsh_dksh.h"
#include "fgab_cells1p_fsh_dksh.h"
#include "fgab_cells2p_fsh_dksh.h"
#include "late_out_fsh_dksh.h"
#include "glow_fsh_dksh.h" /* (sf242) */
#include "glowput_fsh_dksh.h"
#include "fastp1_fsh_dksh.h" /* (sf230) notes/upscaler/fast */
#include "fastp2_fsh_dksh.h"
#include "fgp1_fsh_dksh.h"
#include "fgp1b_fsh_dksh.h" /* (sf196) */
#include "fgold_fsh_dksh.h" /* (sf211) */
#include "fgoldb_fsh_dksh.h"
#include "fadeeven_fsh_dksh.h" /* (sf214) */
#include "fadeput_fsh_dksh.h"  /* (sf220) */
#include "fadeseen_fsh_dksh.h" /* (sf222) */
#include "fadetiles_fsh_dksh.h" /* (sf435) */
#include "fadetiles_vsh_dksh.h"
#include "taautest_fsh_dksh.h"
#include "upscale_vsh_dksh.h"

/* Data block: per slice (one frame's passes, reused once its fence has passed) command memory, the image and
   sampler descriptors and three timestamps; then the self-check's read-back. */
#define TA_SLICES 4u /* (sf162) two before: a run recorded into the game's own list is done a frame or two later */
#define TA_SLICE 0x3000u
#define TA_O_CMD 0x0u
#define TA_CMD_SIZE 0x2760u
#define TA_O_IMG 0x2760u /* TA_IMG_N image descriptors */
#define TA_IMG_N 35u     /* P3R fork (sf87): v4 reads 17 (was 12); (sf214) 28; (sf229) 30; (sf255) 33; (sf278) 35 */
#define TA_SMP_N 3u
#define TA_O_SMP 0x2BC0u /* 0 point, 1 bilinear, (sf229) 2 the largest of the bilinear read's four */
#define TA_O_TS 0x2C20u  /* 16 bytes each: start, after pass 1, after pass 2 (this queue); the game queue's pause
                            before the split and its resume after (o2n_taau_begin); (sf163) after the made picture */
#define TA_TS_N 9u
#define TA_O_UBO 0x2D00u /* v3: the passes' own uniform buffer (OUT_SIZE, FLAGS), 256-aligned */
#define TA_UBO_SIZE 0x100u
#define TA_O_UBO2 0x2E00u /* (sf196) the same for the second made picture: another time (TEXEL.zw) */
#define TA_O_UBO3 0x2F00u /* (sf230) Fast, binding 2 of the slim pair's fast forms */
#define TA_O_TEST (TA_SLICES * TA_SLICE)
#define TA_TEST_N 8u     /* the self-check's targets: 8x8 */
#define TA_T_ROWS 0x0u   /* R32F, 4 bytes a texel */
#define TA_T_K 0x100u    /* R11G11B10F, 4 bytes a texel */
#define TA_T_TAB 0x200u  /* P3R fork (sf87): v4's two tables on their way up (2048 + 1024 bytes), after the self-check */
#define TA_DATA_SIZE (TA_O_TEST + 0x1000u)
_Static_assert(TA_O_CMD + TA_CMD_SIZE <= TA_O_IMG, "slice layout");
_Static_assert(TA_O_IMG + TA_IMG_N * DK_IMAGE_DESCRIPTOR_ALIGNMENT <= TA_O_SMP, "slice layout");
_Static_assert(TA_O_SMP + TA_SMP_N * DK_SAMPLER_DESCRIPTOR_ALIGNMENT <= TA_O_TS, "slice layout");
_Static_assert(TA_O_TS + TA_TS_N * 16u <= TA_O_UBO, "slice layout");
_Static_assert(TA_O_UBO + TA_UBO_SIZE <= TA_O_UBO2 && TA_O_UBO % 256u == 0, "slice layout");
_Static_assert(TA_O_UBO2 + TA_UBO_SIZE <= TA_O_UBO3 && TA_O_UBO2 % 256u == 0, "slice layout");
_Static_assert(TA_O_UBO3 + TA_UBO_SIZE <= TA_SLICE && TA_O_UBO3 % 256u == 0, "slice layout");
_Static_assert(TA_T_K + TA_TEST_N * TA_TEST_N * 4u <= TA_T_TAB, "self-check read-back");
_Static_assert(TA_T_TAB + 2048u + 1024u <= 0x1000u, "v4 table staging");
_Static_assert(TA_DATA_SIZE % DK_MEMBLOCK_ALIGNMENT == 0, "data block size");
#define TA_TEST_WAIT_NS 500000000ll
/* Below this much free GPU memory (MiB) the targets are not made and the game's dispatch stays. */
#define TA_MIN_FREE_MIB 64u
#define FG_MIN_FREE_MIB 24u /* (sf163) gpu_framegen's one small target */

/* SH_P1F, SH_P2F: the notes' fetch-only passes (notes/upscaler/floor: the same reads and targets, no
   arithmetic; garbage, measuring only); SH_P2O: pass 2 with one history read instead of five (right, softer). */
enum {
    SH_VS, SH_P1, SH_P2, SH_TEST, SH_P1F, SH_P2F, SH_P2O, SH_P1V3, SH_P2V3, SH_P2V3S, SH_P1V3L, SH_P2V3L, SH_P1V3E,
    SH_P2V3E, SH_P1V3M, SH_P2V3M, SH_BOXE, SH_FASTP1, SH_FASTP2, SH_COUNT
};

/* Image descriptors of a slice: pass 1 reads 0..5, pass 2 reads 6..11 (each pass's texture binding i is descriptor
   base + i). */
enum {
    D_COLOR, D_DEPTH, D_VELOCITY, D_EXPOSURE, D_STENCIL, D_BEFORE,
    D_MOTION, D_TONED, D_BOXMIN, D_BOXMAX, D_HISTORY, D_EXPOSURE2,
    D_RAW, /* (sf121) defade's input, the game's colour, while D_COLOR and D_TONED read defade's output */
    /* (sf163) gpu_framegen: the marks as pass 1 writes them and as the cells' pass reads them, this frame's depth, the
       cells' motion, this frame's picture */
    D_FG_MARK, D_FG_MID, D_FG_DEPTH, D_FG_CELLS, D_FG_NEWER,
    D_FG_MARK2, D_FG_MID2, D_FG_CELLS2, /* (sf196) the second made picture's */
    D_FG_WENT, /* (sf211) the last picture's motion */
    D_FG_EVEN, D_FG_EVEN2, /* (sf229) where four cells are of one motion, for each made picture */
    D_FADE, D_FADE_C, D_FADE_Z, D_FADE_V, /* (sf214) the exact fade's marks, and what it made of the colour, the depth and the motion there */
    D_WATCH, /* (sf239) for how long nothing has happened, cell by cell */
    D_LIGHT_PUT, D_LIGHT_RAW, D_LIGHT, /* (sf255) the light that has no depth: as pass 2 writes it, the same to read, evened out */
    D_BEHIND, D_BEHIND_Z, /* (sf278) the world behind people in the last picture, colour and depth */
    D_FADE_T, /* (sf435) the blocks of the view that hold a mark */
    D_N
};
_Static_assert(D_N <= TA_IMG_N, "descriptors of a slice");

/* P3R fork (sf121), gpu_taau3_defade (note #1137, notes/upscaler/ink/README.md): one pass at the input's
   size before pass 1 that turns the game's fade pattern (people close to the camera leave out pixels in a pattern of nine that
   moves every frame) into an even see-through; passes 1 and 2 then read its output in place of the colour. Its module is
   <game dir>/upscaler/defade.dksh (View at uniform block 0, colour at binding 0, depth at binding 1, both point sampled; one
   output of the colour's format at the view's place). g_o2n_defade_on switches it live (mode 2 starts it off). */
volatile uint32_t g_o2n_defade_on;
static uint32_t g_df_mode;
/* (sf123) up to four modules, all made at set-up and none freed: defade.dksh (needed), then the notes' defade3 at 30, 32
   and 54 registers when they are next to it (msg #1165). A test picks one live (g_o2n_defade_pick, 0 to 3; one not loaded
   is 0), so one boot prices them all by turns (exp249). */
#define DF_MODS 4u
static const char *const k_df_files[DF_MODS] = {"defade.dksh", "defade3_r30.dksh", "defade3_r32.dksh",
                                                "defade3_r54.dksh"};
volatile uint32_t g_o2n_defade_pick;
/* P3R fork (sf129; notes/upscaler/regs2/README.md): pass 1 (slim, 39 registers built in) at the
   compiler's register cap, the same source at 36, 34 and 32 registers (3, 5 and 7 spill stores and loads a pixel;
   exp179 had pass 2 at 32 registers 0.45 ms faster than at 35). Each file in upscaler/ that is there is loaded at v3's
   first slim run (one pixel shader writing as many targets as the built-in); a test picks one live (g_o2n_p1_pick, 0
   the built-in; one not loaded is 0). The arithmetic is the same in all four. The window line counts runs by module. */
#define P1_MODS 4u
static const char *const k_p1_files[P1_MODS] = {NULL, "pass1_r36.dksh", "pass1_r34.dksh", "pass1_r32.dksh"};
volatile uint32_t g_o2n_p1_pick;
static struct {
    bool tried;
    bool have[P1_MODS];
    DkMemBlock code[P1_MODS];
    DkShader sh[P1_MODS];
    uint8_t *mod[P1_MODS]; /* the files as read: the shaders' control parts point into them */
    uint64_t w_pick[P1_MODS];
} g_p1;
static struct {
    bool tried, ready, failed;
    DkMemBlock code[DF_MODS], tmem;
    DkShader sh[DF_MODS];
    bool have[DF_MODS];
    DkImage img;
    uint32_t w, h, fmt;
    uint64_t runs;
    uint64_t w_up, w_ran; /* (sf122) this window: v3 runs with defade set up, and those it ran in (the window line) */
    uint64_t w_pick[DF_MODS]; /* (sf123) this window's runs by module */
} g_df;

/* P3R fork (sf214), gpu_taau3_defade = exact (notes/fade/README.md): what fades close to the camera (people, walls) leaves out pixels in a pattern
   of nine that moves every frame, and the even see-through used to be guessed from that pattern in the finished picture. Now each such draw of the
   scene's depth pass goes out a second time without the pattern, into a target of its own (nvn_dk.c fade_again; the shaders' twins that write it are
   in the fix pack): the whole surface, its depth and how far it has faded. Before pass 1 the pattern there becomes the exact mix of the surface and what is behind it, and both get one depth and one
   motion, those of the one that is seen more. (sf217) Translucent things that have no depth of their own (notes/fade/see_through.txt) are marked too and
   get theirs. (sf220) Only marked pixels are worked on (fade_even.glsl, into targets of its own) and put back into the game's textures (fade_put.glsl): what
   the upscaler reads is mended in place. */
enum { FX_EVEN, FX_PUT, FX_SEEN, FX_TILES, FX_VS, FX_MODS };
#define FX_TILE 16u /* fade_tiles.glsl, fade_vsh.glsl */
volatile uint32_t g_o2n_fade_tiles = 1u; /* (sf435) a test's switch: 0: the exact fade's passes over the whole view */
volatile uint32_t g_o2n_fade_comp = 1u;  /* (sf435) the marks' target compressed; read when it is made */
volatile uint32_t g_o2n_fade_thru = 1u;  /* (sf437) a test's switch: 0: the ground that shows through whoever fades is not remembered */
volatile uint32_t g_o2n_fade_shown;      /* frames in which it was there to be remembered */
static bool g_fx_shows;                  /* this frame's lies in g_fx.seen */
volatile uint32_t g_o2n_fade_exact; /* a test's switch: 0 the old pass, as auto */
volatile uint32_t g_o2n_fade_n[5];  /* draws marked, draws not marked (no target yet, a state in the way), frames evened, frames with marks not evened,
                                       translucent draws marked */
static struct {
    bool tried, failed;
    DkMemBlock code, tmem;
    DkShader sh[FX_MODS];
    uint8_t *file[FX_MODS];
    DkImage mark, color, depth, velocity, tiles, seen, seen_z; /* (sf437) the last two: the ground between the pixels of whoever fades, its depth */
    uint32_t w, h, fmt;
} g_fx;

/* P3R fork (sf163), gpu_framegen (o2n/config.h; notes/framegen): the picture half way between the last frame's and this
   one, out of what the upscaler has: the motion and depth of its first pass, its history. Pass 1 (fgp1: pass1_slim that keeps
   the motion of uncovered texels in a range pass 2 takes for "no history") also marks, for every texel, the cell where its
   surface was at that time, the nearest one winning; the cells' pass (fgcells, input size, into the box target that pass 2 is
   done with) gives every cell one motion, small cracks closed, holes filled from what lies around; the last pass (fgout,
   output size) reads this frame's picture half its motion on, or the last one's where only that shows the place. A file of
   the same name in <game dir>/upscaler (fg_pass1.dksh, fg_cells.dksh, fg_out.dksh) stands in for a built-in shader. */
enum { FG_P1, FG_CELLS, FG_OUT, FG_P1B, FG_OLD, FG_OLDB, FG_EVEN, FG_CELLS1, FG_CELLS2, FG_LIGHT, FG_MODS }; /* (sf196) P1B, (sf211) OLDB: for two made pictures */
static const char *const k_fg_files[FG_MODS] = {"fg_pass1.dksh", "fg_cells.dksh", "fg_out.dksh", "fg_pass1_2.dksh",
                                                "fg_older.dksh", "fg_older_2.dksh", "fg_even.dksh",
                                                "fg_cells_1.dksh", "fg_cells_2.dksh", "fg_light.dksh"};
static uint32_t g_fg_set; /* gpu_framegen is not off */
/* P3R fork (sf239), the calm picture (notes/upscaler/fast/README.md). While nothing moved, every edge still went up and down with the jitter, 2 to 4 of 100 pixels by more than 4 of 255 from
   frame to frame: a new sample counted 0.3 however many there were, the box of allowed colours is one frame's, and so was what the sharpening took off. The jitter goes round in sixteen
   frames, and a picture in which nothing happens is then the same to the bit: cmwatch looks at the frame in 176 x 99 cells, compares each with itself a round ago and counts for how long that has been so. In pass 2
   (cmp2) a new sample counts the less, the longer; after a second the box is not asked any more and the sharpening goes by the history. Where anybody moves or a light changes it is all as before. The map keeps its last
   32 frames, one below the other. Without memory for it: SH_FASTP2. */
enum { CM_WATCH, CM_P2, CM_P2L, CM_P2C, CM_MODS }; /* (sf255) P2L: P2 that leaves frame generation's light behind; (sf275) P2C: that writes the picture twice */
#define CM_W 176u
#define CM_H 99u
#define CM_KEEP 32u  /* frames in the map */
#define CM_ROUND 16u /* frames in which the jitter goes round */
volatile uint32_t g_o2n_ta_calm = 1u; /* a test's switch */
volatile uint32_t g_o2n_ta_calm_n[2]; /* frames whose map a round ago was of another view or jitter, and of the same */
static struct {
    bool tried, failed;
    DkMemBlock code, tmem;
    DkShader sh[CM_MODS];
    uint8_t *file[CM_MODS];
    DkImage watch;
    float seen[CM_KEEP][4]; /* each map's view size and jitter ... */
    uint32_t since, cur;    /* ... how many there are one after another, and which is this frame's */
    bool ran;               /* the last run left its map */
} g_cm;
static struct {
    bool tried, have;
    DkMemBlock code, tmem;
    DkShader sh[FG_MODS];
    uint8_t *file[FG_MODS]; /* a file as read: the shader's control part points into it */
    DkImage mid[NVN_FG_MADE]; /* the marks, R32_Uint at the input targets' size, a target for each made picture */
    /* (sf229) R8 at that size: 1 where a cell and its neighbours to the right and below have one motion. fgout asked that for every pixel, with two
       gathers and forty steps; now once a cell, and most pixels are two reads and the sharp filter. */
    DkImage even[NVN_FG_MADE];
    DkImage light[2]; /* (sf253) how much brighter this picture is than the last one, an eighth of the output's size, as pass 2 leaves it (sf255); evened out */
    /* (sf233) S8: which cells the short step has done. The long way is left to a draw of its own: the GPU hands its pixels on in order, and one group of 32
       with a cell of the long way held up all behind it (notes/framegen/console/fg_cells.glsl): 1.06 to 0.68 ms a made picture. For fg_out the same
       cost more than it saved (1.42 to 1.50, exp369). */
    DkImage done;
    /* P3R fork (sf211), fg_older: what the last picture shows and this one hides marks its cell too, at the place its own depth and motion and the
       camera's two moves give. So pass 1's motion has two targets in turn (g_ta.m3; until sf270 the second was here), and the matrices of the last
       picture are kept. went_ok: the last run left all that. */
    float was[16];
    bool went_ok, was_ok; /* (sf357) was_ok: was is the last run's */
    uint32_t w, h;
    float last[4];          /* the last run's view size and jitter ... */
    bool last_ok;           /* ... known */
    uint64_t runs, w_n, w_ticks;
} g_fg;

/* (sf275) Pictures ahead of time (notes/framegen/ahead). A picture between two frames can only be drawn when the later one is there, so the later one waits for a refresh and for the drawing: 20 ms more from the
   stick to the screen. Here the game's newest picture goes to the screen at once, and the one after it is made of it alone: every pixel moved on to where its surface will be, by the camera of the next frame, which has begun meanwhile
   and has its camera in its first lists. What nobody has seen yet, beside somebody walking or at the picture's edge, is filled from around, for one refresh.
   A queue of its own does it, before the game's, whose next frame is on the GPU by then. */
enum { FA_MARK, FA_CELLS1, FA_CELLS2, FA_EVEN, FA_OUT, FA_P1, FA_TILES, FA_MARKL, FA_CELLS1L, FA_CELLS2L, FA_FX, FA_OUTL, FA_BODY1, FA_BODY2, FA_MARKB, FA_CELLS1B, FA_CELLS2B, FA_WAS, FA_CALM, FA_ZERO, FA_KINDS, FA_PLAIN, FA_MODS }; /* (sf352) from FA_TILES on for people between two poses: the vertex shader that draws the tiles they are in and land in, their marks, the cells, what changes without moving, the
   picture; (sf353) the mean way of the whole of somebody in two steps, and the passes of the picture ahead that go by it */
#define FA_SLICES 8u /* (sf352) two a frame, people between two poses and the picture ahead of time; was 4 for the one */
#define FA_IMG_N 29u
#define FA_O_SMP 0xA00u /* behind the numbers: (sf368c) five of them */
#define FA_O_UBO 0x400u
#define FA_O_TS 0x600u
#define FA_O_NUM 0x700u /* (sf352) the vertex shader's numbers: for all but the last pass, for the last one */
#define FA_O_CMD 0x1000u
#define FA_CMD_SIZE 0x2F000u /* (sf584) all of PE_DRAWS four times over, some 200 bytes a draw: with 0xF000 a crowd of 90 draws and more ran out of it (GitHub, issue 5) */
#define FA_SLICE 0x30000u
enum { FA_AHEAD, FA_OWN, FA_STANDS };
static struct {
    bool tried, have;
    DkMemBlock code, data, tmem;
    DkShader sh[FA_MODS];
    uint8_t *file[FA_MODS];
    DkQueue q;
    DkCmdBuf cb;
    DkFence fence[FA_SLICES];
    bool armed[FA_SLICES], stuck;
    uint8_t held[FA_SLICES]; /* (sf352) what each slice was for: FA_AHEAD, FA_OWN, FA_STANDS */
    uint32_t slice, w, h;
    DkImage sums, whole; /* (sf353) a pixel for 8 x 8 texels of the largest view: late_body.glsl */
    uint32_t bw, bh;
    bool body; /* whole is the last picture's */
    DkImage lands, fx; /* (sf352) of the tiles of 32 x 32 output pixels: whether somebody lands there; how much of it has changed without having moved */
    DkImage kind[2]; /* (sf361) the tiles whose cells all go as one, and the others: fga_kinds.glsl */
    DkImage calm; /* (sf358) the tiles somebody is in, but for those whose light has changed: late_calm.glsl */
    bool calmed;  /* ... and it is the last picture's */
    DkImage marks[2];  /* (sf358) the marks and who has come from where, of a frame's own picture alone: nothing but 0 outside the tiles that the last one's maps name, so only those are wiped */
    bool marked;       /* they hold a picture's marks ... */
    uint64_t marked_run; /* ... of the upscaler's run before this one: its number, which of g_pl.any it had, its view */
    uint32_t marked_k, marked_w, marked_h;
    bool came_clean; /* marks[1] is 0 everywhere */
    DkImage clean, ui, white; /* the newest picture without the interface, the interface over black, and what it lets through of what is under it (sf289; sf283: the interface over white) */
    bool left;         /* the last run of the upscaler left a picture to go on from: its motion, depth, history before, view (size, jitter), its clip space to the last one's */
    uint32_t m, d, older;
    DkImageFormat fmt;
    float view[4], back[16];
    bool past2;                /* (sf469) and so does the one before it; its clip space to this one's */
    float ere[16];
    bool past;                 /* (sf357) the last picture counts: its motion, depth and history are those of the picture just before, no cut lies between ... */
    float on[16], back2[16];   /* ... its clip space to this one's, and to that of the one before it */
    uint64_t runs;
} g_fa;

/* (7.32) The interface over a made picture, exact (shaders_own/fga_out_fsh.glsl, adds()). It goes into two layers, what it adds and what it lets through; a colour that goes over 1 is cut at that draw in the frame's own picture and was not over black. So the first layer
   begins as the newest picture itself in the tiles that the interface was in in the last frame, 40 x 30 of them; the job that makes a picture ahead of time writes the map for the next frame. */
#define UX_X 40u
#define UX_Y 30u
#define UX_O_SMP 0x100u /* behind the four pictures: the nearest texel; the smallest of a bilinear read's four */
enum { UX_VS, UX_BEGIN, UX_KNOWN, UX_MODS };
enum { UI_CLEAN, UI_THROUGH, UI_KNOWN, UI_IMAGES = UI_KNOWN + 2 };
volatile uint32_t g_o2n_ui_exact = 1u; /* a test's switch */
volatile uint32_t g_o2n_ui_exact_n[2]; /* frames whose first layer began so; maps */
static struct {
    bool tried, have;
    bool begun;  /* the first layer of the frame in hand did, in the tiles of known[cur] */
    bool told;   /* the other map is this frame's */
    uint8_t cur;
    DkMemBlock code, data, tmem;
    DkShader sh[UX_MODS];
    uint8_t *file[UX_MODS];
    DkImage known[2];
    DkImageFormat fmt; /* the newest picture's, as it is described there */
} g_ux;

/* (sf278) The world behind people (notes/upscaler/plate/README.md). The ground beside somebody who moves is new in every picture: the upscaler had one frame's samples of it, jagged, and a made picture had nothing at all and took what lay around. So what the picture last showed
   of the world where somebody stands in front of it now is kept, colour and depth, and moved on with the camera frame by frame; only the tiles of 32 x 32 pixels with somebody in them are drawn. Passes 1 and 2 (PL_P1, PL_P2) take it for the past of whatever comes out again, a
   made picture shows it. It is moved on to a frame after that frame's passes: by the job that makes the picture ahead of time, else before the next frame's. */
enum { PL_VS, PL_PUT, PL_LIVES, PL_P1, PL_P2, PL_P2C, PL_CELLS1, PL_CELLS2, PL_OUT, PL_MODS };
volatile uint32_t g_o2n_pl_stands = 1u; /* (sf413) a test's switch: the plate reads what it knows once while the camera stands */
volatile uint32_t g_o2n_pl_scan = 3u; /* (sf471) ground the last picture showed is looked for at so many places of its line there; 0: a test: not at all */
volatile uint32_t g_o2n_pl_beside = 1u; /* (sf470) a test's switch: a guess of the ground behind people goes on with what lies beside it */
volatile uint32_t g_o2n_pl_vote = 24u; /* (sf410) what is known by itself among guesses behind people is none: the four taps' sum it needs, tenths; 0: no vote */
volatile uint32_t g_o2n_pp_lit = 1u; /* (sf404) a test's switch: a flash's light on the ground behind people: people_plate.glsl */
volatile uint32_t g_o2n_light_stays; /* (7.32) nvn_dk.c: somebody close to the camera has just gone: the glow that was round him goes with him */
volatile uint32_t g_o2n_pl_all = 5u; /* (7.32) hundredths: so much of all the ground in the picture has become another one since the last frame, and nothing that is remembered behind anybody counts. 0: a test: not asked */
volatile uint32_t g_o2n_pl_deep = 1u; /* (7.32) what is remembered behind somebody is forgotten once the nearest ground has become another one (people_plate_vsh.glsl). 0: a test: as until 7.31, light blue rags behind the common attack */
#define PL_SLICES 6u
#define PL_IMG_N 20u
#define PL_O_UBO 0x400u
#define PL_O_UBO2 0x500u /* the tiles' vertex shader's */
#define PL_O_SMP 0x580u /* (sf408) behind the numbers */
_Static_assert(PL_IMG_N * 32u <= PL_O_UBO, "a slice of the plate's");
#define PL_SLICE 0x800u
#define PL_TILE 32u
volatile uint32_t g_o2n_plate_on;   /* gpu_plate; a test's switch */
volatile uint32_t g_o2n_plate_n[4]; /* frames it was moved on to, of those by the job ahead of time; frames whose passes read it; begun anew */
static struct {
    bool tried, have;
    DkMemBlock code, data, tmem;
    DkShader sh[PL_MODS];
    uint8_t *file[PL_MODS];
    bool shows; /* (sf437) the ground between the pixels of whoever fades is there (g_fx.seen) */
    DkImage any[2], colour[2], depth[2]; /* the tiles that hold something, the world in them, its depth */
    uint32_t blast; /* (7.32) which of the last two of them is the newest frame's */
    DkImage fog[10]; /* (7.32) the last two: whether a blast has gone off, of two frames; (sf408) the one before them: the changing light in cells of 8 x 8 output pixels; (sf404) the last: by how much a tile's ground has changed since the last picture; (sf376) the newest picture's ground in small, without anybody, a pixel a tile, and its depth; the same four and sixteen times smaller, 16 x 6: people_fog.glsl, people_fog2.glsl; (sf378) and its people, as the first two */
    uint32_t w, h, slice, cur; /* cur: the ones written last */
    bool fogged;               /* (sf376) fog is the newest picture's */
    bool there, due, cut;      /* it holds something; the upscaler's last run left a frame it has not been moved on to; nothing before that frame counts */
    uint32_t m, d, hist;       /* that frame's motion, depth and history (m3, dep3, hist3) ... */
    float view[4], was[4], back[16]; /* ... view (size, jitter), the last one's, its clip space to the last one's */
} g_pl;

/* --- P3R fork (sf368), people drawn once more (notes/framegen/people; people.h has the list of who and what) ---------------------------------------------------------------------------------------------------------------------------------
 *
 * A frame's own picture: whoever is in the list is taken out of it, the ground they stand in front of is remembered (g_pl), and drawn over it half way between their last two poses. The picture ahead of time: the world goes on by the camera without them, and they are drawn over
 * it at the newest pose. Their colours are the upscaler's, each pixel from where that spot of them is in the newest picture, or in the last one where the newest hides it. */
enum { PP_VS, PP_WHO, PP_WHO_MADE, PP_WORLD, PP_OVER, PP_OVER_UI, PP_MARK, PP_CELLS1, PP_CELLS2, PP_P1M, PP_P1P, PP_P1MF, PP_P1PF, PP_PLATE, PP_MARKL, PP_CELLS1L, PP_CELLS2L, PP_P1ML, PP_P1PL, PP_TILES, PP_WHO_T0, PP_WHO_T2, PP_WHO_T3, PP_FOG, PP_FOG2, PP_EDGE, PP_LIGHT, PP_OUT, PP_WHO4, PP_WHO4_MADE, PP_FOGFX, PP_WORLD_VS, PP_PLATE_VS, PP_LIGHT_VS, PP_OVER2, PP_OVER2_UI, PP_P1MFL, PP_P1PFL, PP_PULL_VS, PP_PULL, PP_COVER, PP_STAND, PP_NEXT, PP_NEXT_VS, PP_CALM1, PP_CALM2, PP_STILL, PP_RIMS, PP_MODS };
/* (sf519) The rim of a made picture gives way where the camera brings in ground that nobody has seen (notes/framegen/people/people_out.glsl, PULL). Left, top, right, bottom each time. px: where it begins; by how much for every pixel farther out, squared, where the side begins; how much more of that with every pixel along
 * the side. ndc: the same for a vertex, half the picture is 1: how far out it begins; by how much in the middle of the side; how much more along it. */
volatile uint32_t g_o2n_pp_pull = 0u; /* (sf526) off: the side stood still in every made picture and jumped in the next one. A test's switch: 1 */
volatile uint32_t g_o2n_pp_pull_n[2]; /* pictures with it; the widest strip of the last one, tenths of a pixel */
static struct {
    bool on;
    float px[12], ndc[12], in[4], least[4]; /* in: how far in from each side what is shown at the very edge lies, at the most, at the least */
} g_pull;
volatile uint32_t g_o2n_pp_faint = 1u; /* (sf512) a test's switch: 0: the short form of pass 1 not in frames in which somebody fades */
static uint32_t g_pp_set;      /* gpu_framegen's word "drawn" */
volatile uint32_t g_o2n_pp_pick;        /* a test's: which module says who is where in a frame's own picture: 1 the first one (sf368a), 2 without the tiles, 3 nothing asked at all */
volatile uint32_t g_o2n_fa_mirror = 1u; /* (sf368c) a test's switch: 0: a read past the edge of the newest picture finds its last pixel, 1: it comes back from the edge */
volatile uint32_t g_o2n_pp_us; /* what they take in the picture ahead of time, us on average */
static struct {
    bool tried, have;
    DkMemBlock code, data, tmem;
    DkShader sh[PP_MODS];
    uint8_t *file[PP_MODS];
    DkImage who, depth, lands;
    DkImage rims; /* (7.32) what the game lays over its whole picture, by the place: people_rims.glsl's */
    DkImage some, goes; /* (7.32) tiles, as lands: who is in them, whether they go */
    bool still; /* ... this made picture asks for them: the camera stands */
    DkImage who4; /* (sf417) the memory of who as it is drawn into: half the size, four samples a pixel; depth is of that kind too */
    DkMultisampleState four_ms;
    bool four;
    bool told; /* the upscaler's last first pass says who is in the list (DRAWN) */
    bool faded; /* (sf407) ... and somebody fades before the camera: g_fx.mark has his marks */
} g_pp;

static bool pp_prepare(uint32_t w, uint32_t h);

volatile uint32_t g_o2n_fa_t[8];  /* jobs by their time on the GPU: under 2.5, 3, 4, 6, 9, 13, 17 ms, more */
volatile uint32_t g_o2n_fa_avg;
volatile uint32_t g_o2n_late_tiles = 1u; /* (sf352) a test's switch: 0: people between two poses by the passes of the picture ahead of time, over the whole picture */
volatile uint32_t g_o2n_late_part[8]; /* (sf357) GPU us of a frame's own picture: the world behind people, targets and maps, the whole of somebody, marks, what is hidden, cells, even, the picture */
volatile uint32_t g_o2n_fa_kinds; /* (sf361) a test's switch: 1: the picture ahead of time's last pass by two modules, tile by tile, while the camera moves too: 0.08 ms less at 704x396, 0.29 more at 960x540 (exp469) */
volatile uint32_t g_o2n_late_thrift = 7u; /* (sf358) a test's switch: bit 0: only the tiles that held marks are wiped, bit 1: one texel in four names its tiles, bit 2 (sf359): the whole of somebody only where somebody is */
volatile uint32_t g_o2n_late_wiped; /* frames whose marks' targets were wiped by tiles */
volatile uint32_t g_o2n_late_calm = 1u; /* (sf358) a test's switch: 0: the world right beside somebody comes from the plate even where the light has just changed */
volatile uint32_t g_o2n_late_was = 1u; /* (sf357) a test's switch: 0: what this picture hides of people is not taken from the last one */
volatile uint32_t g_o2n_late_fx = 1u; /* (sf352) a test's switch: 0: what changes without moving, shadows, flames, flashes, is shown at once */
volatile uint32_t g_o2n_fa_stands = 1u, g_o2n_fa_stood; /* (sf352) a test's switch, how many: pictures ahead of a camera that stands go the short way */
volatile uint32_t g_o2n_late_us; /* (sf352) what people between two poses take in the frame's own picture, us on average */
volatile uint32_t g_o2n_fa_part[7]; /* us on average: the world behind people, the marks, the cells, where they agree, (sf416) who is where, the world, people over it */
volatile uint32_t g_o2n_view_now[2]; /* (sf280) the last view's size, for tests */
volatile uint32_t g_o2n_fa_us[4]; /* the last job read back: us on the GPU, from its wait's end; the most so far; jobs; jobs whose slice was not free */

void o2n_taau3_set_framegen(uint32_t mode)
{
    g_fg_set = mode;
}

void o2n_taau3_set_plate(uint32_t mode)
{
    g_o2n_plate_on = mode == 1u ? 1u : 0u;
}

void o2n_taau3_set_defade(uint32_t mode)
{
    g_df_mode = mode <= 4u ? mode : 0u;
    g_o2n_fade_exact = g_df_mode == 4u ? 1u : 0u; /* (sf214) */
    g_o2n_defade_on = g_df_mode && g_df_mode != 2u ? 1u : 0u; /* (sf122) 3 auto: on, and asked each frame */
}

typedef struct {
    bool tried, ready;
    bool stuck; /* the self-check's GPU work did not finish: nothing is freed */
    DkMemBlock code, data, tmem;
    DkShader sh[SH_COUNT];
    DkQueue q;
    DkCmdBuf cb;
    /* The targets, made for the largest scene colour texture so far (tw x th). */
    DkImage motion[2], toned, boxmin, boxmax;
    uint32_t tw, th, cur; /* cur: the motion target this frame writes */
    DkFence fence[TA_SLICES];
    bool armed[TA_SLICES];
    bool inl[TA_SLICES]; /* (sf162) the slice's run went into the game's own list (o2n_taau3_record) */
    uint32_t slice;
    bool prepared; /* o2n_taau_begin took g_ta.slice: o2n_taau_run uses it as it is */
    DkRasterizerState rs;
    DkColorState cs;
    DkColorWriteState cws;
    DkDepthStencilState ds;
    bool rounds; /* the self-check: R11G11B10F writes round (else truncate) */
    /* Since the last frame pacing summary (o2n_taau_window_log): runs, those timed, and their GPU ticks (pass 1,
       pass 2); those with the game queue's timestamps and its waits (pause to this queue's start, pass 2's end to its
       resume). */
    uint64_t w_runs, w_timed, w_p1, w_p2, w_gtimed, w_gin, w_gout;
    uint64_t w_inl; /* (sf162) of w_runs, those in the game's own list: their time is in GPU busy already */
    uint64_t runs;
    /* v3 (o2n_taau3_run): motion (two, in turn) and the box at the scene texture's size (t3w x t3h), the history (two,
       in turn) at the output's (o3w x o3h). */
    DkMemBlock tmem3;
    DkImage m3[2], bmin3, bmax3, hist3[2];
    /* P3R fork (sf171), o2n_taau3_spare: one RGBA16_Unorm image over both box targets (there with rows3_ok); lent: it was handed
       out once, so what lies past the view in the box targets is no box any more (ta3_passes puts the view's edge there). */
    DkImage rows3;
    bool rows3_ok, lent;
    uint32_t t3w, t3h, o3w, o3h, cur3, hcur3;
    uint64_t runs3;
    /* P3R fork (o2n_taau3_reserve): tmem3 was made ahead at the device's start and no run has used it yet. */
    bool t3_reserved;
    /* P3R fork (sf72), gpu_taau3_lock = slim: tmem3 holds slim's targets (m3[0] the RG16F motion, dep3 the R16F depth
       in turn, dcur3 this frame's), and the passes are out3/pass1_slim + pass2_slim. */
    bool slim3;
    DkImage dep3[2];
    uint32_t dcur3;
    /* P3R fork (sf87), gpu_taau4: the notes' learned upscaler (notes/upscaler/learned/BINDINGS.md), its two
       passes and two tables read from the card (o2n_nvn_game_dir()/upscaler/v4_*), its code block, its targets (the
       input side at the scene texture's size t4w x t4h, the output side at o4w x o4h) and the tables. turn4: pass 1
       writes the edge direction too (seven targets, from its program header's output map). new4: the targets were just
       made, so the first run starts over (FLAGS.x = 1) whatever the caller's fresh says (sf89; history and memory hold
       nothing yet, and the memory's neutral is 0.5, not the zero a new block may hold). */
    bool tried4, ready4, turn4, reserved4, new4;
    /* (sf92) v5 (notes/upscaler/learned/BINDINGS5.md) in v4's place: the network decides at the input's size and
       pass 2 applies it. The same slots: guide4 holds pass 1's answers, mem4 the gathered weight (R8, two in turn),
       turnimg4/state52 the state (RG8, two in turn, scur5 the one to write next); no tables. */
    bool v5;
    DkImage state52;
    uint32_t scur5;
    DkMemBlock code4, tmem4;
    DkShader sh4[2];
    uint8_t *mod4[2];
    DkImage m4, bmin4, bmax4, dep4[2], guide4, smooth4, turnimg4, hist4[2], mem4[2], tab4, tab24;
    uint32_t t4w, t4h, o4w, o4h, dcur4, hcur4, mcur4;
    uint64_t runs4;
} Taau;

static Taau g_ta;
static bool g_ta_slim_cfg; /* P3R fork (sf72): gpu_taau3_lock = slim, set at boot (o2n_taau3_set_slim) */

void o2n_taau3_set_slim(bool on)
{
    g_ta_slim_cfg = on;
}

static uint32_t ta_align(uint32_t v, uint32_t a)
{
    return (v + a - 1) & ~(a - 1);
}

static uint8_t *ta_cpu(uint32_t off)
{
    return (uint8_t *)dkMemBlockGetCpuAddr(g_ta.data) + off;
}

static DkGpuAddr ta_gpu(uint32_t off)
{
    return dkMemBlockGetGpuAddr(g_ta.data) + off;
}

/* The process's free memory in MiB, as the overlay counts it (game and GPU memory come from it). */
static uint64_t ta_free_mib(void)
{
    uint64_t total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    return (total > used ? total - used : 0) >> 20;
}

volatile uint32_t g_o2n_own_comp; /* (sf294) */
void o2n_nvn_set_own_compression(uint32_t bits)
{
    g_o2n_own_comp = bits;
}

static bool ta_layout_for(uint32_t w, uint32_t h, DkImageFormat format, uint32_t comp, DkImageLayout *l)
{
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
    lm.flags = DkImageFlags_UsageRender | (g_o2n_own_comp & comp ? DkImageFlags_HwCompression : 0u);
    lm.format = format;
    lm.dimensions[0] = w;
    lm.dimensions[1] = h;
    const uint32_t e0 = o2n_nvn_dk_errors();
    dkImageLayoutInitialize(l, &lm);
    return o2n_nvn_dk_errors() == e0;
}
static bool ta_layout(uint32_t w, uint32_t h, DkImageFormat format, DkImageLayout *l)
{
    return ta_layout_for(w, h, format, 0u, l);
}

/* (sf228) For tools/hitch/passes.py: GPU ticks (614.4 a microsecond) of the passes by the number of made pictures: the exact fade's, pass 1, fg_older, pass 2,
   the cells, the pictures; and how many runs. */
volatile uint64_t g_o2n_ta_ticks[NVN_FG_MADE + 1u][6];
volatile uint32_t g_o2n_ta_runs[NVN_FG_MADE + 1u];
static uint8_t g_ta_made[TA_SLICES];
/* (sf230) A test's switch: 0 the slim pair as before (notes/upscaler/out3), 1 its fast forms: the same picture (notes/upscaler/fast/same_gl.py)
   without the conversions, divisions and questions for sizes that every pixel used to make. */
volatile uint32_t g_o2n_ta_fast = 1u;

/* Waits until slice s is free (its passes done) and adds up their times; its timestamps are cleared. */
static void ta_free(uint32_t s)
{
    volatile uint64_t *ts = (volatile uint64_t *)ta_cpu(s * TA_SLICE + TA_O_TS);
    if (g_ta.armed[s]) {
        dkFenceWait(&g_ta.fence[s], -1);
        g_ta.armed[s] = false;
        const uint64_t t0 = ts[1], t1 = ts[3], t2 = ts[5], pause = ts[7], resume = ts[9];
        if (t0 && t1 >= t0 && t2 >= t1) {
            g_ta.w_timed++;
            if (!g_ta.inl[s]) {
                /* (sf107) for fps_adaptive (nvn.c present_limit): 614.4 ticks a microsecond; (sf162) not for a run in the
                   game's own list, whose time the frame's has already */
                __atomic_store_n(&g_o2n_gfx.own_frame_us, (uint32_t)((t2 - t0) * 10u / 6144u), __ATOMIC_RELAXED);
                __atomic_add_fetch(&g_o2n_gfx.own_frames, 1u, __ATOMIC_RELEASE);
            }
            g_ta.w_p1 += t1 - t0;
            g_ta.w_p2 += t2 - t1;
            const uint32_t m = g_ta_made[s];
            if (m <= NVN_FG_MADE) {
                const uint64_t fade = ts[13] > t0 && ts[13] < t1 ? ts[13] : t0, old = ts[15] > t1 && ts[15] < t2 ? ts[15] : t1;
                const uint64_t end = m && ts[11] > t2 ? ts[11] : t2, cells = ts[17] > t2 && ts[17] < end ? ts[17] : t2;
                const uint64_t d[6] = {fade - t0, t1 - fade, old - t1, t2 - old, cells - t2, end - cells};
                for (uint32_t i = 0; i < 6u; i++) {
                    g_o2n_ta_ticks[m][i] += d[i];
                }
                g_o2n_ta_runs[m]++;
            }
            if (ts[11] >= t2) { /* (sf163) the made picture's passes */
                g_fg.w_n++;
                g_fg.w_ticks += ts[11] - t2;
            }
            if (pause && resume && t0 >= pause && resume >= t2) {
                g_ta.w_gtimed++;
                g_ta.w_gin += t0 - pause;
                g_ta.w_gout += resume - t2;
            }
        }
    }
    for (uint32_t i = 0; i < 2u * TA_TS_N; i++) {
        ts[i] = 0;
    }
}

/* (sf163) Every run so far is done, on this module's queue and in the game's own list: a run there is one of an earlier frame,
   whose lists went out before this frame's (a second run in one frame goes to this module's queue, after a submit). */
static void ta_idle(void)
{
    dkQueueWaitIdle(g_ta.q);
    for (uint32_t s = 0; s < TA_SLICES; s++) {
        if (g_ta.armed[s]) {
            ta_free(s);
        }
    }
}

/* Takes slice g_ta.slice for a run (o2n_taau_begin may have freed it already). inl: (sf162) the run goes into the game's own
   list, else into this module's, which gets the slice's command memory. */
static uint32_t ta_slice(bool inl)
{
    const uint32_t s = g_ta.slice;
    if (!g_ta.prepared) {
        ta_free(s);
    }
    g_ta.prepared = false;
    g_ta.slice = (s + 1) % TA_SLICES;
    g_ta.inl[s] = inl;
    if (!inl) {
        dkCmdBufClear(g_ta.cb);
        dkCmdBufAddMemory(g_ta.cb, g_ta.data, s * TA_SLICE + TA_O_CMD, TA_CMD_SIZE);
    }
    return s;
}

static uint32_t ta_take(void)
{
    return ta_slice(false);
}

/* The states the passes draw with: slice s's descriptor sets, no blending, no depth. */
static void ta_states(DkCmdBuf cb, uint32_t s)
{
    dkCmdBufBindImageDescriptorSet(cb, ta_gpu(s * TA_SLICE + TA_O_IMG), TA_IMG_N);
    dkCmdBufBindSamplerDescriptorSet(cb, ta_gpu(s * TA_SLICE + TA_O_SMP), TA_SMP_N);
    dkCmdBufBindRasterizerState(cb, &g_ta.rs);
    dkCmdBufBindColorState(cb, &g_ta.cs);
    dkCmdBufBindColorWriteState(cb, &g_ta.cws);
    dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
}

/* The states every list of this module's starts with: those, and no vertex input. */
static void ta_begin(uint32_t s)
{
    DkCmdBuf cb = g_ta.cb;
    dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    ta_states(cb, s);
    dkCmdBufBindVtxAttribState(cb, NULL, 0);
    dkCmdBufBindVtxBufferState(cb, NULL, 0);
}

static void ta_rect(DkCmdBuf cb, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    const DkViewport vp = {(float)x, (float)y, (float)w, (float)h, 0.0f, 1.0f};
    dkCmdBufSetViewports(cb, 0, &vp, 1);
    const DkScissor sc = {x, y, w, h};
    dkCmdBufSetScissors(cb, 0, &sc, 1);
}

/* The self-check (see the top): true when the rows are memory's rows. */
static bool ta_selftest(void)
{
    const uint32_t N = TA_TEST_N;
    DkImageLayout lr, lk;
    if (!ta_layout(N, N, DkImageFormat_R32_Float, &lr) || !ta_layout(N, N, DkImageFormat_RG11B10_Float, &lk)) {
        O2N_ERR("NVN: taau: the self-check's image layouts: failed");
        return false;
    }
    const uint32_t ok_ = ta_align((uint32_t)dkImageLayoutGetSize(&lr), dkImageLayoutGetAlignment(&lk));
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev,
                            ta_align(ok_ + (uint32_t)dkImageLayoutGetSize(&lk), DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    DkMemBlock mem = o2n_nvn_memblock(&mm);
    if (!mem) {
        O2N_ERR("NVN: taau: the self-check's memory: failed");
        return false;
    }
    DkImage ir, ik;
    dkImageInitialize(&ir, &lr, mem, 0);
    dkImageInitialize(&ik, &lk, mem, ok_);
    DkImageView vr, vk;
    dkImageViewDefaults(&vr, &ir);
    dkImageViewDefaults(&vk, &ik);
    volatile uint32_t *rows = (volatile uint32_t *)ta_cpu(TA_O_TEST + TA_T_ROWS);
    volatile uint32_t *kw = (volatile uint32_t *)ta_cpu(TA_O_TEST + TA_T_K);
    for (uint32_t i = 0; i < N * N; i++) {
        rows[i] = kw[i] = 0xFFFFFFFFu;
    }
    const uint32_t s = ta_take();
    DkCmdBuf cb = g_ta.cb;
    ta_begin(s);
    const DkImageView *rt[2] = {&vr, &vk};
    dkCmdBufBindRenderTargets(cb, rt, 2, NULL);
    ta_rect(cb, 0, 0, N, N);
    const DkShader *pair[2] = {&g_ta.sh[SH_VS], &g_ta.sh[SH_TEST]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pair, 2);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    /* As nvn_upscale.c's self-check reads back: the L2 written back around the copies (the data block is uncached
       for the CPU), rows packed tight (0, 0). */
    dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
    const DkImageRect rect = {0, 0, 0, N, N, 1};
    const DkCopyBuf br = {ta_gpu(TA_O_TEST + TA_T_ROWS), 0, 0}, bk = {ta_gpu(TA_O_TEST + TA_T_K), 0, 0};
    dkCmdBufCopyImageToBuffer(cb, &vr, &rect, &br, 0);
    dkCmdBufCopyImageToBuffer(cb, &vk, &rect, &bk, 0);
    dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_L2Cache);
    dkCmdBufSignalFence(cb, &g_ta.fence[s], true);
    dkQueueSubmitCommands(g_ta.q, dkCmdBufFinishList(cb));
    dkQueueFlush(g_ta.q);
    if (dkFenceWait(&g_ta.fence[s], TA_TEST_WAIT_NS) != DkResult_Success) {
        O2N_ERR("NVN: taau: the self-check's GPU work did not finish in %u ms; the game's dispatch stays",
                (unsigned)(TA_TEST_WAIT_NS / 1000000));
        g_ta.stuck = true; /* the queue may still run: its memory stays */
        return false;
    }
    /* Row y of memory holds y + 0.5 when gl_FragCoord's rows are memory's rows; 7.5 - y when they run the other way. */
    bool same = true, flipped = true;
    uint32_t bad_y = N, bad_w = 0; /* the first row that is not memory's row, and what it holds */
    for (uint32_t y = 0; y < N; y++) {
        float f;
        const uint32_t w = rows[y * N + 1];
        memcpy(&f, &w, sizeof(f));
        if (f != (float)y + 0.5f && bad_y == N) {
            bad_y = y;
            bad_w = w;
        }
        same = same && f == (float)y + 0.5f;
        flipped = flipped && f == (float)(N - 1u - y) + 0.5f;
    }
    /* R11G11B10F: red in bits 0..10, 5 exponent bits over 6 mantissa bits; 1 + 1.9/64 is 1 + 1/64 truncated, 1 + 2/64
       rounded. */
    const uint32_t red = kw[0] & 0x7FFu, mant = red & 0x3Fu, expo = red >> 6;
    g_ta.rounds = expo == 15u && mant == 2u;
    const bool truncates = expo == 15u && mant == 1u;
    const uint32_t r0 = rows[1], r7 = rows[(N - 1u) * N + 1];
    dkMemBlockDestroy(mem);
    O2N_INFO("NVN: taau: self-check: fragment rows %s (row 0 holds 0x%08x, row %u 0x%08x); R11G11B10F writes %s "
             "(red 0x%03x)",
             same ? "are memory's rows" : flipped ? "run the other way" : "are neither way", r0, N - 1u, r7,
             g_ta.rounds ? "round" : truncates ? "truncate" : "neither round nor truncate", red);
    if (!same) {
        O2N_ERR("NVN: taau: the passes address texels by gl_FragCoord, whose rows are not memory's here (row %u holds "
                "0x%08x); the game's dispatch stays",
                bad_y, bad_w);
        return false;
    }
    return true;
}

/* Code and data blocks, the queue, the states, the self-check. */
static bool ta_setup(void)
{
    DkDevice dev = g_nvn.dev;
    const struct {
        const uint8_t *data;
        uint32_t size;
    } k_mods[SH_COUNT] = {
        {upscale_vsh_dksh, upscale_vsh_dksh_size},
        {taau1_fsh_dksh, taau1_fsh_dksh_size},
        {taau2_fsh_dksh, taau2_fsh_dksh_size},
        {taautest_fsh_dksh, taautest_fsh_dksh_size},
        {taau1f_fsh_dksh, taau1f_fsh_dksh_size},
        {taau2f_fsh_dksh, taau2f_fsh_dksh_size},
        {taau2o_fsh_dksh, taau2o_fsh_dksh_size},
        {taau3p1_fsh_dksh, taau3p1_fsh_dksh_size},
        {taau3p2_fsh_dksh, taau3p2_fsh_dksh_size},
        {taau3p2s_fsh_dksh, taau3p2s_fsh_dksh_size},
        {taau3p1l_fsh_dksh, taau3p1l_fsh_dksh_size},
        {taau3p2l_fsh_dksh, taau3p2l_fsh_dksh_size},
        {taau3p1e_fsh_dksh, taau3p1e_fsh_dksh_size},
        {taau3p2e_fsh_dksh, taau3p2e_fsh_dksh_size},
        {taau3p1m_fsh_dksh, taau3p1m_fsh_dksh_size},
        {taau3p2m_fsh_dksh, taau3p2m_fsh_dksh_size},
        {boxe_fsh_dksh, boxe_fsh_dksh_size}, /* (sf171) */
        {fastp1_fsh_dksh, fastp1_fsh_dksh_size}, /* (sf230) */
        {fastp2_fsh_dksh, fastp2_fsh_dksh_size},
    };
    uint32_t ctl[SH_COUNT], csz[SH_COUNT], off[SH_COUNT], total = 0;
    for (uint32_t i = 0; i < SH_COUNT; i++) {
        uint32_t h[4];
        memcpy(h, k_mods[i].data, sizeof(h));
        if (h[0] != 0x48534B44u || (uint64_t)h[2] + h[3] > k_mods[i].size || !h[3]) {
            O2N_ERR("NVN: taau: built-in shader %u is not a DKSH module", i);
            return false;
        }
        ctl[i] = h[2];
        csz[i] = h[3];
        off[i] = total;
        total = ta_align(total + h[3], DK_SHADER_CODE_ALIGNMENT);
    }
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, dev, ta_align(total + DK_SHADER_CODE_UNUSABLE_SIZE, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    g_ta.code = o2n_nvn_memblock(&mm);
    dkMemBlockMakerDefaults(&mm, dev, TA_DATA_SIZE);
    g_ta.data = g_ta.code ? o2n_nvn_memblock(&mm) : NULL;
    if (!g_ta.data) {
        O2N_ERR("NVN: taau: memory blocks (code 0x%x, data 0x%x): failed", total, TA_DATA_SIZE);
        return false;
    }
    uint8_t *code = dkMemBlockGetCpuAddr(g_ta.code);
    const uint32_t e0 = o2n_nvn_dk_errors();
    for (uint32_t i = 0; i < SH_COUNT; i++) {
        memcpy(code + off[i], k_mods[i].data + ctl[i], csz[i]);
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm, g_ta.code, off[i]);
        sm.control = k_mods[i].data;
        dkShaderInitialize(&g_ta.sh[i], &sm);
        if (o2n_nvn_dk_errors() != e0 || !dkShaderIsValid(&g_ta.sh[i])) {
            O2N_ERR("NVN: taau: deko3d refused built-in shader %u", i);
            return false;
        }
    }
    memset(dkMemBlockGetCpuAddr(g_ta.data), 0, TA_DATA_SIZE);
    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, dev);
    /* P3R fork: medium priority (sf152's high priority left the two channel switches of the hand-off at 0.09 + 0.10 ms,
       exp293) */
    qm.flags = DkQueueFlags_Graphics | DkQueueFlags_MediumPrio | DkQueueFlags_DisableZcull;
    g_ta.q = dkQueueCreate(&qm);
    DkCmdBufMaker cbm;
    dkCmdBufMakerDefaults(&cbm, dev);
    g_ta.cb = g_ta.q ? dkCmdBufCreate(&cbm) : NULL;
    if (!g_ta.cb || o2n_nvn_dk_errors() != e0) {
        O2N_ERR("NVN: taau: queue or command buffer: failed");
        return false;
    }
    dkRasterizerStateDefaults(&g_ta.rs);
    g_ta.rs.cullMode = DkFace_None;
    dkColorStateDefaults(&g_ta.cs);
    dkColorWriteStateDefaults(&g_ta.cws);
    dkDepthStencilStateDefaults(&g_ta.ds);
    g_ta.ds.depthTestEnable = false;
    g_ta.ds.depthWriteEnable = false;
    /* Every slice's samplers once: point and bilinear, clamped to the edge. */
    for (uint32_t s = 0; s < TA_SLICES; s++) {
        DkSamplerDescriptor *d = (DkSamplerDescriptor *)ta_cpu(s * TA_SLICE + TA_O_SMP);
        DkSampler smp;
        dkSamplerDefaults(&smp);
        smp.minFilter = smp.magFilter = DkFilter_Nearest;
        smp.wrapMode[0] = smp.wrapMode[1] = smp.wrapMode[2] = DkWrapMode_ClampToEdge;
        dkSamplerDescriptorInitialize(&d[0], &smp);
        smp.minFilter = smp.magFilter = DkFilter_Linear;
        dkSamplerDescriptorInitialize(&d[1], &smp);
        smp.reductionMode = DkSamplerReduction_Max;
        dkSamplerDescriptorInitialize(&d[2], &smp);
    }
    return ta_selftest();
}

/* The targets for a scene colour texture of w x h: made once, for the first size (a larger one later is refused). */
static bool ta_targets(uint32_t w, uint32_t h)
{
    if (g_ta.tmem) {
        return w <= g_ta.tw && h <= g_ta.th;
    }
    DkImageLayout lm, lc;
    if (!ta_layout(w, h, DkImageFormat_RGBA16_Float, &lm) || !ta_layout(w, h, DkImageFormat_RG11B10_Float, &lc)) {
        return false;
    }
    const uint32_t am = dkImageLayoutGetAlignment(&lm), ac = dkImageLayoutGetAlignment(&lc);
    const uint32_t sm = ta_align((uint32_t)dkImageLayoutGetSize(&lm), am > ac ? am : ac);
    const uint32_t sc = ta_align((uint32_t)dkImageLayoutGetSize(&lc), am > ac ? am : ac);
    const uint32_t total = ta_align(2u * sm + 3u * sc, DK_MEMBLOCK_ALIGNMENT);
    const uint64_t free_mib = ta_free_mib();
    if (free_mib < TA_MIN_FREE_MIB + (total >> 20)) {
        O2N_ERR("NVN: taau: %u KiB of targets for %ux%u with %lu MiB free (%u MiB must stay free); the game's dispatch "
                "stays",
                total >> 10, w, h, (unsigned long)free_mib, TA_MIN_FREE_MIB);
        return false;
    }
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, total);
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_ta.tmem = o2n_nvn_memblock(&mm);
    if (!g_ta.tmem) {
        O2N_ERR("NVN: taau: no memory for the %ux%u targets (%u KiB); the game's dispatch stays", w, h, total >> 10);
        return false;
    }
    dkImageInitialize(&g_ta.motion[0], &lm, g_ta.tmem, 0);
    dkImageInitialize(&g_ta.motion[1], &lm, g_ta.tmem, sm);
    dkImageInitialize(&g_ta.toned, &lc, g_ta.tmem, 2u * sm);
    dkImageInitialize(&g_ta.boxmin, &lc, g_ta.tmem, 2u * sm + sc);
    dkImageInitialize(&g_ta.boxmax, &lc, g_ta.tmem, 2u * sm + 2u * sc);
    g_ta.tw = w;
    g_ta.th = h;
    O2N_INFO("NVN: taau: targets for %ux%u: two RGBA16F motion targets and three R11G11B10F ones, %u KiB", w, h,
             total >> 10);
    return true;
}

bool o2n_taau_ready(uint32_t tex_w, uint32_t tex_h)
{
    if (!g_ta.tried) {
        g_ta.tried = true;
        g_ta.ready = ta_setup();
        if (g_ta.ready) {
            O2N_INFO("NVN: taau: set up; MainUpsampling dispatches go through the port's passes (gpu_taau)");
        }
    }
    return g_ta.ready && !g_ta.stuck && ta_targets(tex_w, tex_h);
}

DkGpuAddr o2n_taau_begin(void)
{
    if (!g_ta.ready || g_ta.stuck) {
        return 0;
    }
    if (!g_ta.prepared) {
        ta_free(g_ta.slice);
        g_ta.prepared = true;
    }
    return ta_gpu(g_ta.slice * TA_SLICE + TA_O_TS + 48u);
}

bool o2n_taau_run(const DkFence *before, const O2nTaauIn *in, DkFence *done)
{
    if (!g_ta.ready || g_ta.stuck || !in->in_w || !in->in_h || in->in_w > g_ta.tw || in->in_h > g_ta.th ||
        in->ox1 <= in->ox0 || in->oy1 <= in->oy0 || in->ox1 > in->out_w || in->oy1 > in->out_h) {
        if (g_ta.prepared && !g_ta.stuck) {
            /* Not run after o2n_taau_begin (nvn_dk.c checks the same first): its slice is cleared, and at worst one
               sample of the waits is off if the game queue's pause lands after this. */
            ta_free(g_ta.slice);
            g_ta.prepared = false;
        }
        return false;
    }
    const uint32_t s = ta_take();
    DkCmdBuf cb = g_ta.cb;
    dkCmdBufWaitFence(cb, (DkFence *)before);
    const uint32_t cur = g_ta.cur, prev = cur ^ 1u;
    DkImageView vmc, vmp, vt, vmin, vmax;
    dkImageViewDefaults(&vmc, &g_ta.motion[cur]);
    dkImageViewDefaults(&vmp, &g_ta.motion[prev]);
    dkImageViewDefaults(&vt, &g_ta.toned);
    dkImageViewDefaults(&vmin, &g_ta.boxmin);
    dkImageViewDefaults(&vmax, &g_ta.boxmax);
    DkImageDescriptor *d = (DkImageDescriptor *)ta_cpu(s * TA_SLICE + TA_O_IMG);
    dkImageDescriptorInitialize(&d[D_COLOR], &in->color, false, false);
    dkImageDescriptorInitialize(&d[D_DEPTH], &in->depth, false, false);
    dkImageDescriptorInitialize(&d[D_VELOCITY], &in->velocity, false, false);
    dkImageDescriptorInitialize(&d[D_EXPOSURE], &in->exposure, false, false);
    dkImageDescriptorInitialize(&d[D_STENCIL], &in->stencil, false, false);
    dkImageDescriptorInitialize(&d[D_BEFORE], &vmp, false, false);
    dkImageDescriptorInitialize(&d[D_MOTION], &vmc, false, false);
    dkImageDescriptorInitialize(&d[D_TONED], &vt, false, false);
    dkImageDescriptorInitialize(&d[D_BOXMIN], &vmin, false, false);
    dkImageDescriptorInitialize(&d[D_BOXMAX], &vmax, false, false);
    dkImageDescriptorInitialize(&d[D_HISTORY], &in->history, false, false);
    dkImageDescriptorInitialize(&d[D_EXPOSURE2], &in->exposure, false, false);
    ta_begin(s);
    const DkGpuAddr tsg = ta_gpu(s * TA_SLICE + TA_O_TS);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg);
    if (in->fresh) {
        /* The frame before did not run these passes: last frame's motion target says nothing stood in front. */
        const DkImageView *bt[1] = {&vmp};
        dkCmdBufBindRenderTargets(cb, bt, 1, NULL);
        ta_rect(cb, 0, 0, g_ta.tw, g_ta.th);
        dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    }
    /* Pass 1, over the input view. */
    const DkImageView *t1[4] = {&vmc, &vt, &vmin, &vmax};
    dkCmdBufBindRenderTargets(cb, t1, 4, NULL);
    ta_rect(cb, 0, 0, in->in_w, in->in_h);
    const DkShader *p1[2] = {&g_ta.sh[SH_VS], &g_ta.sh[in->variant == 1 ? SH_P1F : SH_P1]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p1, 2);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, in->ubo[0], in->ubo_size[0]);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 1, in->ubo[1], in->ubo_size[1]);
    const DkResHandle h1[6] = {dkMakeTextureHandle(D_COLOR, 0),    dkMakeTextureHandle(D_DEPTH, 0),
                               dkMakeTextureHandle(D_VELOCITY, 0), dkMakeTextureHandle(D_EXPOSURE, 0),
                               dkMakeTextureHandle(D_STENCIL, 0),  dkMakeTextureHandle(D_BEFORE, 0)};
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h1, 6);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg + 16);
    /* Pass 1's targets are read now. */
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    /* Pass 2, over the output rectangle, into the dispatch's output texture. */
    const DkImageView *t2[1] = {&in->out};
    dkCmdBufBindRenderTargets(cb, t2, 1, NULL);
    ta_rect(cb, in->ox0, in->oy0, in->ox1 - in->ox0, in->oy1 - in->oy0);
    const DkShader *p2[2] = {&g_ta.sh[SH_VS], &g_ta.sh[in->variant == 1 ? SH_P2F : in->variant == 2 ? SH_P2O : SH_P2]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p2, 2);
    const DkResHandle h2[6] = {dkMakeTextureHandle(D_MOTION, 0),  dkMakeTextureHandle(D_TONED, 1),
                               dkMakeTextureHandle(D_BOXMIN, 1),  dkMakeTextureHandle(D_BOXMAX, 1),
                               dkMakeTextureHandle(D_HISTORY, 1), dkMakeTextureHandle(D_EXPOSURE2, 0)};
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h2, 6);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg + 32);
    /* The game's next list waits for done (all of this list's work, flushed), then invalidates its texture cache. */
    dkCmdBufSignalFence(cb, done, true);
    dkCmdBufSignalFence(cb, &g_ta.fence[s], false);
    g_ta.armed[s] = true;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    dkQueueSubmitCommands(g_ta.q, dkCmdBufFinishList(cb));
    dkQueueFlush(g_ta.q);
    g_ta.cur = prev;
    g_ta.runs++;
    g_ta.w_runs++;
    if (g_ta.runs == 1) {
        O2N_INFO("NVN: taau: first run: input view %ux%u (targets %ux%u), output %u,%u to %u,%u of %ux%u",
                 in->in_w, in->in_h, g_ta.tw, g_ta.th, in->ox0, in->oy0, in->ox1, in->oy1, in->out_w, in->out_h);
    }
    return true;
}

/* GPU timestamp ticks (614.4 MHz: 625/384 ns each, as nvn_upscale.c reads them) to hundredths of a millisecond. */
static uint64_t ta_cms(uint64_t ticks)
{
    return ticks / 6144u;
}

void o2n_taau_window_log(uint64_t frames, uint64_t kept, const char *mode)
{
    if (!g_ta.tried || !frames) {
        return;
    }
    const uint64_t n = g_ta.w_timed ? g_ta.w_timed : 1u, ng = g_ta.w_gtimed ? g_ta.w_gtimed : 1u;
    const uint64_t p1 = ta_cms(g_ta.w_p1 / n), p2 = ta_cms(g_ta.w_p2 / n);
    const uint64_t gi = ta_cms(g_ta.w_gin / ng), go = ta_cms(g_ta.w_gout / ng);
    /* Their queue's GPU time per frame of this window: the frame pacing "GPU busy" counts the game's queue only, so
       this has to be added to it before an on window is compared with an off one (the notes, exp147). */
    const uint64_t qf =
        g_ta.w_timed ? ta_cms((g_ta.w_p1 + g_ta.w_p2) * (g_ta.w_runs - g_ta.w_inl) / g_ta.w_timed / frames) : 0;
    O2N_INFO_LONG("frame pacing: taau: %lu.%02lu runs a frame of the port's passes (MainUpsampling or v3) "
                  "(pass 1 %lu.%02lu ms, pass 2 %lu.%02lu ms each, %lu timed; the game queue's pause to their start "
                  "%lu.%02lu ms, their end to its resume %lu.%02lu ms, %lu timed; their queue's GPU time %lu.%02lu ms "
                  "a frame, not in GPU busy), %lu.%lu kept the game's; %lu of the runs in the game's own list, their time "
                  "in GPU busy; set up %s (gpu_taau %s)",
                  (unsigned long)(g_ta.w_runs * 100 / frames / 100), (unsigned long)(g_ta.w_runs * 100 / frames % 100),
                  (unsigned long)(p1 / 100), (unsigned long)(p1 % 100), (unsigned long)(p2 / 100),
                  (unsigned long)(p2 % 100), (unsigned long)g_ta.w_timed, (unsigned long)(gi / 100),
                  (unsigned long)(gi % 100), (unsigned long)(go / 100), (unsigned long)(go % 100),
                  (unsigned long)g_ta.w_gtimed, (unsigned long)(qf / 100), (unsigned long)(qf % 100),
                  (unsigned long)(kept * 10 / frames / 10),
                  (unsigned long)(kept * 10 / frames % 10), (unsigned long)g_ta.w_inl,
                  g_ta.ready ? (g_ta.rounds ? "(R11G11B10F writes round)" : "(R11G11B10F writes truncate)")
                             : "no",
                  mode);
    g_ta.w_runs = g_ta.w_timed = g_ta.w_p1 = g_ta.w_p2 = g_ta.w_gtimed = g_ta.w_gin = g_ta.w_gout = 0;
    g_ta.w_inl = 0;
    if (g_df_mode) { /* (sf122) */
        O2N_INFO("frame pacing: taau v3: defade ran in %lu of %lu runs with it set up (gpu_taau3_defade %s); by module "
                 "%lu/%lu/%lu/%lu (defade.dksh, defade3 r30/r32/r54; sf123)",
                 (unsigned long)g_df.w_ran, (unsigned long)g_df.w_up,
                 g_df_mode == 1u ? "on" : g_df_mode == 3u ? "auto" : g_df_mode == 4u ? "exact" : "loaded", (unsigned long)g_df.w_pick[0],
                 (unsigned long)g_df.w_pick[1], (unsigned long)g_df.w_pick[2], (unsigned long)g_df.w_pick[3]);
        g_df.w_up = g_df.w_ran = 0;
        memset(g_df.w_pick, 0, sizeof(g_df.w_pick));
    }
    if (g_p1.tried) { /* (sf129) */
        O2N_INFO("frame pacing: taau v3: pass 1 by module %lu/%lu/%lu/%lu (built-in 39 registers, r36 %s, r34 %s, r32 %s)",
                 (unsigned long)g_p1.w_pick[0], (unsigned long)g_p1.w_pick[1], (unsigned long)g_p1.w_pick[2],
                 (unsigned long)g_p1.w_pick[3], g_p1.have[1] ? "loaded" : "absent", g_p1.have[2] ? "loaded" : "absent",
                 g_p1.have[3] ? "loaded" : "absent");
        memset(g_p1.w_pick, 0, sizeof(g_p1.w_pick));
    }
}

/* ---- v3: after the tone mapper (notes/upscaler/v3-after-tonemap.md) ---------------------------------------- */

/* v3's targets: two RGBA16F motion targets and the RGB10A2 box at the scene texture's size (tw x th), two RGB10A2
   history targets at the output's (ow x oh); made once, for the first sizes (larger ones later are refused). */
static bool fg_prepare(void); /* (sf163) */
static const DkShader *fg_sh(uint32_t which); /* (sf231) */
static bool fa_prepare(uint32_t w, uint32_t h); /* (sf275) */
static bool pl_prepare(uint32_t w, uint32_t h); /* (sf278) */
static void pl_record(DkCmdBuf cb, bool ahead);
static void fg_step(DkCmdBuf cb, uint32_t k); /* (sf233) */
extern volatile uint32_t g_o2n_fg_steps;
static uint8_t *ta4_read(const char *name, size_t *n);
static uint32_t ta4_targets_written(const uint8_t *m);
static bool df_exists(const char *name);
static bool ow_next(void); /* (sf346) */
static void ow_gone(void);
static bool ow_pass1(DkCmdBuf cb, uint32_t s, const O2nTaau3In *in, const DkShader *const old[2], uint32_t w, uint32_t h);
static bool ow_pass2(DkCmdBuf cb, uint32_t s, const O2nTaau3In *in, const DkShader *const old[2]);
static bool ta_targets3(uint32_t tw, uint32_t th, uint32_t ow, uint32_t oh)
{
    if (g_ta.tmem3) {
        const bool fits = tw <= g_ta.t3w && th <= g_ta.t3h && ow == g_ta.o3w && oh == g_ta.o3h;
        if (fits || !g_ta.t3_reserved) {
            return fits;
        }
        /* P3R fork: made ahead for the output's size (o2n_taau3_reserve) and never used: made again for the
           game's first sizes, as before the reserve. */
        O2N_INFO("NVN: taau v3: the targets made ahead (%ux%u, history %ux%u) do not fit %ux%u, history %ux%u: "
                 "made again",
                 g_ta.t3w, g_ta.t3h, g_ta.o3w, g_ta.o3h, tw, th, ow, oh);
        dkMemBlockDestroy(g_ta.tmem3);
        g_ta.tmem3 = NULL;
        g_ta.t3_reserved = false;
    }
    /* P3R fork (sf72): slim's motion is one RG16F target and its depth two R16F targets in turn (ld). */
    const bool slim = g_ta_slim_cfg;
    DkImageLayout lm, lb, lh, ld;
    if (!ta_layout_for(tw, th, slim ? DkImageFormat_RG16_Float : DkImageFormat_RGBA16_Float, OWN_COMP_TAAU, &lm) ||
        !ta_layout_for(tw, th, DkImageFormat_RGB10A2_Unorm, OWN_COMP_TAAU, &lb) || !ta_layout_for(ow, oh, DkImageFormat_RGB10A2_Unorm, OWN_COMP_TAAU, &lh) ||
        (slim && !ta_layout(tw, th, DkImageFormat_R16_Float, &ld))) {
        return false;
    }
    uint32_t a = dkImageLayoutGetAlignment(&lm);
    a = dkImageLayoutGetAlignment(&lb) > a ? dkImageLayoutGetAlignment(&lb) : a;
    a = dkImageLayoutGetAlignment(&lh) > a ? dkImageLayoutGetAlignment(&lh) : a;
    if (slim) {
        a = dkImageLayoutGetAlignment(&ld) > a ? dkImageLayoutGetAlignment(&ld) : a;
    }
    const uint32_t sm = ta_align((uint32_t)dkImageLayoutGetSize(&lm), a);
    const uint32_t sb = ta_align((uint32_t)dkImageLayoutGetSize(&lb), a);
    const uint32_t sh = ta_align((uint32_t)dkImageLayoutGetSize(&lh), a);
    const uint32_t sd = slim ? ta_align((uint32_t)dkImageLayoutGetSize(&ld), a) : 0u;
    const uint32_t total =
        ta_align((slim ? 2u * sm + 2u * sd : 2u * sm) + 2u * sb + 2u * sh, DK_MEMBLOCK_ALIGNMENT);
    const uint64_t free_mib = ta_free_mib();
    if (free_mib < TA_MIN_FREE_MIB + (total >> 20)) {
        O2N_ERR("NVN: taau v3: %u KiB of targets with %lu MiB free (%u MiB must stay free); the game's path stays",
                total >> 10, (unsigned long)free_mib, TA_MIN_FREE_MIB);
        return false;
    }
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, total);
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_ta.tmem3 = o2n_nvn_memblock(&mm);
    if (!g_ta.tmem3) {
        O2N_ERR("NVN: taau v3: no memory for the targets (%u KiB); the game's path stays", total >> 10);
        return false;
    }
    uint32_t o = 0;
    if (slim) {
        dkImageInitialize(&g_ta.m3[0], &lm, g_ta.tmem3, o);
        dkImageInitialize(&g_ta.dep3[0], &ld, g_ta.tmem3, o += sm);
        dkImageInitialize(&g_ta.dep3[1], &ld, g_ta.tmem3, o += sd);
        dkImageInitialize(&g_ta.bmin3, &lb, g_ta.tmem3, o += sd);
    } else {
        dkImageInitialize(&g_ta.m3[0], &lm, g_ta.tmem3, o);
        dkImageInitialize(&g_ta.m3[1], &lm, g_ta.tmem3, o += sm);
        dkImageInitialize(&g_ta.bmin3, &lb, g_ta.tmem3, o += sm);
    }
    dkImageInitialize(&g_ta.bmax3, &lb, g_ta.tmem3, o += sb);
    dkImageInitialize(&g_ta.hist3[0], &lh, g_ta.tmem3, o += sb);
    dkImageInitialize(&g_ta.hist3[1], &lh, g_ta.tmem3, o += sh);
    if (slim) {
        dkImageInitialize(&g_ta.m3[1], &lm, g_ta.tmem3, o += sh); /* (sf270) the motion in turn with m3[0]: pass 1 asks where the last picture's moved */
    }
    DkImageLayout lr; /* (sf171) */
    g_ta.lent = false;
    /* (sf295) Never packed: it lies over both box targets, and deko3d gives a packed image's pages its own kind, whoever else has them (exp432: every tile of the box targets that did not pack came out black). Plain, it goes by the
       block's other mapping and theirs keep their kind. */
    g_ta.rows3_ok = slim && ta_layout(tw, th, DkImageFormat_RGBA16_Unorm, &lr) && dkImageLayoutGetSize(&lr) <= 2u * sb &&
                    dkImageLayoutGetAlignment(&lr) <= a;
    if (g_ta.rows3_ok) {
        dkImageInitialize(&g_ta.rows3, &lr, g_ta.tmem3, sm + 2u * sd); /* where bmin3 starts */
    }
    g_ta.slim3 = slim;
    g_ta.dcur3 = 0;
    g_ta.cur3 = 0;
    g_ta.t3w = tw;
    g_ta.t3h = th;
    g_ta.o3w = ow;
    g_ta.o3h = oh;
    if (slim) {
        O2N_INFO("NVN: taau v3: targets (slim): two RG16F motion, two R16F depth and two RGB10A2 box targets for "
                 "%ux%u, two RGB10A2 history targets for %ux%u, %u KiB",
                 tw, th, ow, oh, total >> 10);
    } else {
        O2N_INFO("NVN: taau v3: targets: two RGBA16F motion and two RGB10A2 box targets for %ux%u, two RGB10A2 "
                 "history targets for %ux%u, %u KiB",
                 tw, th, ow, oh, total >> 10);
    }
    return true;
}

bool o2n_taau3_spare(DkImage *img, uint32_t *w, uint32_t *h)
{
    if (!g_ta.ready || g_ta.stuck || !g_ta.tmem3 || !g_ta.rows3_ok) {
        return false;
    }
    *img = g_ta.rows3;
    *w = g_ta.t3w;
    *h = g_ta.t3h;
    g_ta.lent = true;
    return true;
}

/* (sf160) Whether scene textures of this size could go through v3's passes: nothing made yet, made ahead and not used yet
   (made again for the first sizes that come), or they fit the targets. Asked before the game's TAA is put aside. */
bool o2n_taau3_takes(uint32_t tex_w, uint32_t tex_h)
{
    return !g_ta.tmem3 || g_ta.t3_reserved || (tex_w <= g_ta.t3w && tex_h <= g_ta.t3h);
}

bool o2n_taau3_ready(uint32_t tex_w, uint32_t tex_h, uint32_t out_w, uint32_t out_h)
{
    if (!g_ta.tried) {
        g_ta.tried = true;
        g_ta.ready = ta_setup();
        if (g_ta.ready) {
            O2N_INFO("NVN: taau v3: set up; FUpscalePS's draw goes through the port's passes (gpu_taau v3)");
        }
    }
    return g_ta.ready && !g_ta.stuck && ta_targets3(tex_w, tex_h, out_w, out_h);
}

/* P3R fork (12-16, sf75): the device goes (nvn_dk.c's device close; the start-up self-test closes its device before
   the game makes its own). Everything made on it goes with it: the queue, the command buffer, the shaders' code and
   data, the targets. Made ahead on the self-test's device (sf70's o2n_taau3_reserve), they were kept for the game's,
   and v3's first run in the room used a queue of a closed device: exp199's three crashes in deko3d's checkError at
   o2n_taau3_run's flush. After the reset the next device's start (or the first FUpscalePS draw) sets v3 up again.
   With the self-check's GPU work not finished (stuck) nothing is freed, only forgotten. */
void o2n_taau3_device_gone(void)
{
    if (!g_ta.tried) {
        return;
    }
    if (!g_ta.stuck) {
        if (g_ta.q) {
            dkQueueWaitIdle(g_ta.q);
        }
        if (g_ta.cb) {
            dkCmdBufDestroy(g_ta.cb);
        }
        if (g_ta.q) {
            dkQueueDestroy(g_ta.q);
        }
        if (g_ta.tmem3) {
            dkMemBlockDestroy(g_ta.tmem3);
        }
        if (g_ta.tmem4) {
            dkMemBlockDestroy(g_ta.tmem4); /* P3R fork (sf87) */
        }
        if (g_ta.code4) {
            dkMemBlockDestroy(g_ta.code4);
        }
        if (g_ta.tmem) {
            dkMemBlockDestroy(g_ta.tmem);
        }
        if (g_ta.data) {
            dkMemBlockDestroy(g_ta.data);
        }
        if (g_ta.code) {
            dkMemBlockDestroy(g_ta.code);
        }
    }
    for (uint32_t i = 1; i < P1_MODS; i++) { /* (sf129) pass 1's register-cap modules go with the device too */
        if (g_p1.code[i] && !g_ta.stuck) {
            dkMemBlockDestroy(g_p1.code[i]);
        }
        free(g_p1.mod[i]);
    }
    memset(&g_p1, 0, sizeof(g_p1));
    if (!g_ta.stuck) { /* (sf163) */
        if (g_fg.tmem) {
            dkMemBlockDestroy(g_fg.tmem);
        }
        if (g_fg.code) {
            dkMemBlockDestroy(g_fg.code);
        }
    }
    for (uint32_t i = 0; i < FG_MODS; i++) {
        free(g_fg.file[i]);
    }
    memset(&g_fg, 0, sizeof(g_fg));
    if (!g_ta.stuck && !g_fa.stuck) { /* (sf275) */
        if (g_fa.q) {
            dkQueueWaitIdle(g_fa.q);
        }
        if (g_fa.cb) {
            dkCmdBufDestroy(g_fa.cb);
        }
        if (g_fa.q) {
            dkQueueDestroy(g_fa.q);
        }
        DkMemBlock const b[3] = {g_fa.tmem, g_fa.data, g_fa.code};
        for (uint32_t i = 0; i < 3u; i++) {
            if (b[i]) {
                dkMemBlockDestroy(b[i]);
            }
        }
    }
    for (uint32_t i = 0; i < FA_MODS; i++) {
        free(g_fa.file[i]);
    }
    ow_gone(); /* (sf346) while g_fa still knows whether its queue is stuck */
    memset(&g_fa, 0, sizeof(g_fa));
    if (!g_ta.stuck) { /* (sf278) */
        DkMemBlock const b[3] = {g_pl.tmem, g_pl.data, g_pl.code};
        for (uint32_t i = 0; i < 3u; i++) {
            if (b[i]) {
                dkMemBlockDestroy(b[i]);
            }
        }
    }
    for (uint32_t i = 0; i < PL_MODS; i++) {
        free(g_pl.file[i]);
    }
    memset(&g_pl, 0, sizeof(g_pl));
    free(g_ta.mod4[0]); /* P3R fork (sf87): the v4 modules as read, kept for their control sections */
    free(g_ta.mod4[1]);
    memset(&g_ta, 0, sizeof(g_ta));
    O2N_INFO("NVN: taau: the device closed; the upscaler's queue, code and targets went with it");
}

/* P3R fork (12-16, sf70): v3's set-up and targets made ahead, at the device's start, for the output's size (w x h,
   the scene texture taken as large). Made at the first FUpscalePS draw instead, the 30 MiB of targets landed above a
   movie's decoder buffers in the GPU arena when a movie played first (exp194), and the arena, which gives back only
   its free end, kept the 40 MiB under them for the rest of the run: 4 MiB least free in the process instead of 50.
   Made first, they lie at the arena's bottom. Sizes that do not fit at the first draw make them again (ta_targets3). */
bool o2n_taau3_reserve(uint32_t w, uint32_t h)
{
    if (g_ta.tmem3 || !o2n_taau3_ready(w, h, w, h)) {
        return false;
    }
    g_ta.t3_reserved = true;
    if (g_fg_set && g_o2n_fg_on) {
        (void)fg_prepare(); /* (sf163) its memory too, at the arena's bottom; (sf179) switched on later: made then */
    }
    while (ow_next()) { /* (sf346) all of its modules, before there is a frame to wait for them */
    }
    O2N_INFO("NVN: taau v3: set up and targets made ahead at the device's start (%ux%u)", w, h);
    return true;
}

static bool df_prepare(const O2nTaau3In *in); /* (sf121) */
static bool fx_prepare(uint32_t fmt, bool *made); /* (sf214) */
static bool cm_prepare(void); /* (sf239) */
static void p1_prepare(void);                 /* (sf129) */

/* (sf163) The made picture is drawn in this run: asked for, and everything is there (fg_prepare says so once a frame). */
static bool fg_runs(const O2nTaau3In *in);
/* (sf211) The inverse of a 4x4 matrix in columns, in doubles (false: it has none). */
static bool fg_inverse(const float *m, float *o)
{
    double a[4][8];
    for (uint32_t r = 0; r < 4u; r++) {
        for (uint32_t c = 0; c < 4u; c++) {
            a[r][c] = (double)m[c * 4u + r];
            a[r][4u + c] = r == c ? 1.0 : 0.0;
        }
    }
    for (uint32_t c = 0; c < 4u; c++) {
        uint32_t p = c;
        for (uint32_t r = c + 1u; r < 4u; r++) {
            p = __builtin_fabs(a[r][c]) > __builtin_fabs(a[p][c]) ? r : p;
        }
        if (!(__builtin_fabs(a[p][c]) > 1e-12)) {
            return false;
        }
        for (uint32_t k = 0; k < 8u; k++) {
            const double x = a[p][k];
            a[p][k] = a[c][k];
            a[c][k] = x;
        }
        const double d = 1.0 / a[c][c];
        for (uint32_t k = 0; k < 8u; k++) {
            a[c][k] *= d;
        }
        for (uint32_t r = 0; r < 4u; r++) {
            const double f = a[r][c];
            for (uint32_t k = 0; r != c && k < 8u; k++) {
                a[r][k] -= f * a[c][k];
            }
        }
    }
    for (uint32_t r = 0; r < 4u; r++) {
        for (uint32_t c = 0; c < 4u; c++) {
            o[c * 4u + r] = (float)a[r][4u + c];
        }
    }
    return true;
}

static bool fg_runs(const O2nTaau3In *in)
{
    return in->fg && in->fg <= NVN_FG_MADE && !in->fresh && g_ta.slim3 && g_fg.have && g_fg.tmem && g_fg.w == g_ta.t3w && g_fg.h == g_ta.t3h &&
           g_fg.last_ok && in->jit_ok;
}

/* (sf163) The marks' target empty over the view and one texel more (the cells' gathers read past its right and lower edge). The
   work after it needs a barrier. */
static void fg_clear(DkCmdBuf cb, const O2nTaau3In *in)
{
    DkImageView v[NVN_FG_MADE];
    const DkImageView *t[NVN_FG_MADE];
    for (uint32_t i = 0; i < in->fg; i++) {
        dkImageViewDefaults(&v[i], &g_fg.mid[i]);
        t[i] = &v[i];
    }
    dkCmdBufBindRenderTargets(cb, t, in->fg, NULL);
    ta_rect(cb, 0, 0, in->in_w < g_fg.w ? in->in_w + 1u : g_fg.w, in->in_h < g_fg.h ? in->in_h + 1u : g_fg.h);
    for (uint32_t i = 0; i < in->fg; i++) {
        dkCmdBufClearColorUint(cb, i, 0xF, 0, 0, 0, 0);
    }
}

/* Whether v3's passes can run on these inputs; if not, a slice o2n_taau_begin took goes back. */
static bool ta3_ok(const O2nTaau3In *in)
{
    if (!g_ta.ready || g_ta.stuck || !g_ta.tmem3 || in->slim != g_ta.slim3 || !in->in_w || !in->in_h ||
        in->in_w > g_ta.t3w ||
        in->in_h > g_ta.t3h || in->out_w != g_ta.o3w || in->out_h != g_ta.o3h || in->ox1 <= in->ox0 ||
        in->oy1 <= in->oy0 || in->ox1 > in->out_w || in->oy1 > in->out_h || !in->view || in->view_size < 160u * 16u) {
        if (g_ta.prepared && !g_ta.stuck) {
            ta_free(g_ta.slice);
            g_ta.prepared = false;
        }
        return false;
    }
    g_ta.t3_reserved = false; /* P3R fork: in use from here on, never made again (o2n_taau3_reserve) */
    return true;
}

static void ux_states(DkCmdBuf cb)
{
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(g_ux.data);
    dkCmdBufBindImageDescriptorSet(cb, gpu, UI_IMAGES);
    dkCmdBufBindSamplerDescriptorSet(cb, gpu + UX_O_SMP, 2u);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    dkCmdBufBindRasterizerState(cb, &g_ta.rs);
    dkCmdBufBindColorState(cb, &g_ta.cs);
    dkCmdBufBindColorWriteState(cb, &g_ta.cws);
    dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
}

/* (7.32) Both layers have just been wiped and the newest picture is whole: the first one begins as that picture where the interface was. */
static void ux_begin(DkCmdBuf cb)
{
    g_ux.begun = false;
    if (!g_ux.have || !g_ux.told || g_ux.fmt != g_fa.fmt || !__atomic_load_n(&g_o2n_ui_exact, __ATOMIC_RELAXED)) {
        return;
    }
    g_ux.cur ^= 1u;
    g_ux.told = false;
    DkImageView v;
    dkImageViewDefaults(&v, &g_fa.ui);
    const DkImageView *const t[1] = {&v};
    ux_states(cb);
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, g_fa.w, g_fa.h);
    const DkShader *const p[2] = {&g_ux.sh[UX_VS], &g_ux.sh[UX_BEGIN]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    const DkResHandle map = dkMakeTextureHandle(UI_KNOWN + g_ux.cur, 0), clean = dkMakeTextureHandle(UI_CLEAN, 0);
    dkCmdBufBindTextures(cb, DkStage_Vertex, 0, &map, 1);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &clean, 1);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, UX_X * UX_Y * 6u, 1, 0, 0);
    g_ux.begun = true;
    g_o2n_ui_exact_n[0]++;
}

/* What of the newest picture is in the first layer from the start, where the map says so. */
static float ux_share(void)
{
    return g_ux.begun ? 1.0f : 0.0f;
}

/* The interface is drawn: where is it? For the next frame. */
static void ux_prepare(void);
static void ux_known(DkCmdBuf cb)
{
    if (!g_ux.tried) { /* (by now the newest picture's format is known) */
        g_ux.tried = true;
        ux_prepare();
    }
    if (!g_ux.have || g_ux.told) {
        return;
    }
    DkImageView v;
    dkImageViewDefaults(&v, &g_ux.known[g_ux.cur ^ 1u]);
    const DkImageView *const t[1] = {&v};
    ux_states(cb);
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, UX_X, UX_Y);
    const DkShader *const p[2] = {&g_ta.sh[SH_VS], &g_ux.sh[UX_KNOWN]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    const DkResHandle through = dkMakeTextureHandle(UI_THROUGH, 1);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &through, 1);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    g_ux.told = true;
    g_o2n_ui_exact_n[1]++;
}

/* The passes, into cb: this module's list or (sf162) the game's own, with slice s's descriptors, uniform buffer and
   timestamps. Afterwards this frame's depth and history are the last frame's. */
static void ta3_passes(DkCmdBuf cb, uint32_t s, const O2nTaau3In *in)
{
    (void)ow_next(); /* (sf346) what the device's start has not loaded, a set a frame */
    const bool fg = fg_runs(in); /* (sf163) */
    const uint32_t cur = g_ta.cur3, prev = cur ^ 1u, hcur = g_ta.hcur3, hprev = hcur ^ 1u;
    const uint32_t dcur = g_ta.dcur3, dprev = dcur ^ 1u;
    const bool fast = g_ta.slim3 && in->col_w && in->col_h && __atomic_load_n(&g_o2n_ta_fast, __ATOMIC_RELAXED);
    const bool calm = fast && __atomic_load_n(&g_o2n_ta_calm, __ATOMIC_RELAXED) && cm_prepare(); /* (sf239) */
    const bool ahead = in->ahead && !fg && calm && g_ta.slim3 && g_fg.have && fa_prepare(in->out_w, in->out_h); /* (sf275) */
    /* (sf278) lives: pass 1 says in the depth's last bit what moves by itself, and marks the tiles; plate: there is a world behind people to read. Only beside pictures ahead of time: that is what needs it; without frame generation the upscaler is as it was. */
    const bool lives = ahead && __atomic_load_n(&g_o2n_plate_on, __ATOMIC_RELAXED) && pl_prepare(in->out_w, in->out_h);
    const bool plate = lives && g_pl.there && !in->fresh; /* (the job, or this run's start, has moved it on to the last frame) */
    const bool drawn = lives && g_pp_set && g_o2n_pe_on && pp_prepare(in->out_w, in->out_h); /* (sf368) */
    g_pp.told = drawn;
    DkImageView vmc, vmp, vmin, vmax, vhc, vhp, vdc, vwatch, vwent, vclean, vpl[2];
    dkImageViewDefaults(&vwent, &g_ta.m3[prev]); /* the last picture's motion */
    if (g_ta.slim3) {
        /* P3R fork (sf72), slim: BEFORE is last frame's depth, this frame's goes to location 3. (sf270) two motion targets in turn; until then only while pictures were made. */
        dkImageViewDefaults(&vmc, &g_ta.m3[cur]);
        dkImageViewDefaults(&vmp, &g_ta.dep3[dprev]);
        dkImageViewDefaults(&vdc, &g_ta.dep3[dcur]);
    } else {
        dkImageViewDefaults(&vmc, &g_ta.m3[cur]);
        dkImageViewDefaults(&vmp, &g_ta.m3[prev]);
    }
    dkImageViewDefaults(&vmin, &g_ta.bmin3);
    dkImageViewDefaults(&vmax, &g_ta.bmax3);
    dkImageViewDefaults(&vhc, &g_ta.hist3[hcur]);
    dkImageViewDefaults(&vhp, &g_ta.hist3[hprev]);
    DkImageDescriptor *d = (DkImageDescriptor *)ta_cpu(s * TA_SLICE + TA_O_IMG);
    dkImageDescriptorInitialize(&d[D_COLOR], &in->color, false, false);
    dkImageDescriptorInitialize(&d[D_DEPTH], &in->depth, false, false);
    dkImageDescriptorInitialize(&d[D_VELOCITY], &in->velocity, false, false);
    dkImageDescriptorInitialize(&d[D_EXPOSURE], g_ta.slim3 ? &vwent : &in->depth, false, false); /* v3's pass 1 has no binding 3; (sf270) the fast one: LAST */
    dkImageDescriptorInitialize(&d[D_STENCIL], &in->stencil, false, false);
    dkImageDescriptorInitialize(&d[D_BEFORE], &vmp, false, false);
    dkImageDescriptorInitialize(&d[D_MOTION], &vmc, false, false);
    dkImageDescriptorInitialize(&d[D_TONED], &in->color, false, false);
    dkImageDescriptorInitialize(&d[D_BOXMIN], &vmin, false, false);
    dkImageDescriptorInitialize(&d[D_BOXMAX], &vmax, false, false);
    dkImageDescriptorInitialize(&d[D_HISTORY], &vhp, false, false);
    dkImageDescriptorInitialize(&d[D_EXPOSURE2], &in->color, false, false);
    DkImageView vcells[NVN_FG_MADE], veven[NVN_FG_MADE], vlight[2];
    if (fg) {
        /* the cells: four bytes a texel like the box's targets, and pass 2 has read those by then */
        const DkImage *const box[NVN_FG_MADE] = {&g_ta.bmax3, &g_ta.bmin3};
        for (uint32_t i = 0; i < in->fg; i++) {
            DkImageView vmid;
            dkImageViewDefaults(&vmid, &g_fg.mid[i]);
            dkImageDescriptorInitialize(&d[i ? D_FG_MARK2 : D_FG_MARK], &vmid, true, false);
            dkImageDescriptorInitialize(&d[i ? D_FG_MID2 : D_FG_MID], &vmid, false, false);
            dkImageViewDefaults(&vcells[i], box[i]);
            vcells[i].format = DkImageFormat_RG16_Float;
            dkImageDescriptorInitialize(&d[i ? D_FG_CELLS2 : D_FG_CELLS], &vcells[i], false, false);
            dkImageViewDefaults(&veven[i], &g_fg.even[i]);
            dkImageDescriptorInitialize(&d[i ? D_FG_EVEN2 : D_FG_EVEN], &veven[i], false, false);
        }
        dkImageDescriptorInitialize(&d[D_FG_WENT], &vwent, false, false);
        dkImageDescriptorInitialize(&d[D_FG_DEPTH], &vdc, false, false);
        dkImageDescriptorInitialize(&d[D_FG_NEWER], &in->out, false, false);
        for (uint32_t i = 0; i < 2u; i++) { /* (sf253) */
            dkImageViewDefaults(&vlight[i], &g_fg.light[i]);
            dkImageDescriptorInitialize(&d[i ? D_LIGHT : D_LIGHT_RAW], &vlight[i], false, false);
        }
        dkImageDescriptorInitialize(&d[D_LIGHT_PUT], &vlight[0], true, false);
    }
    if (calm) {
        dkImageViewDefaults(&vwatch, &g_cm.watch);
        dkImageDescriptorInitialize(&d[D_WATCH], &vwatch, false, false);
    }
    DkImageView vtiles;
    if (lives) { /* pass 1 marks this frame's tiles; the slot is frame generation's marks', and there are none here */
        dkImageViewDefaults(&vtiles, &g_pl.any[g_pl.cur ^ 1u]);
        dkImageDescriptorInitialize(&d[D_FG_MARK], &vtiles, true, false);
    }
    if (plate) {
        dkImageViewDefaults(&vpl[0], &g_pl.colour[g_pl.cur]);
        dkImageViewDefaults(&vpl[1], &g_pl.depth[g_pl.cur]);
        dkImageDescriptorInitialize(&d[D_BEHIND], &vpl[0], false, false);
        dkImageDescriptorInitialize(&d[D_BEHIND_Z], &vpl[1], false, false);
        g_o2n_plate_n[2]++;
    }
    /* (sf121) defade: passes 1 and 2 read its output. (sf122) auto: set up at v3's first run as with on, then it runs only
       in frames whose depth prepass had a fading draw and the 3 after (o2n_nvn_fade_recent); the others read the game's
       colour as with off. */
    bool fx_made;
    const bool fxp = fx_prepare(in->color_fmt, &fx_made), exact = g_df_mode == 4u && __atomic_load_n(&g_o2n_fade_exact, __ATOMIC_RELAXED);
    const bool fx = fxp && exact && in->marks && !fx_made; /* (sf214) */
    g_fx_shows = false; /* (sf437) */
    if (in->marks) {
        g_o2n_fade_n[fx ? 2 : 3]++;
    }
    const bool dfp = !exact && __atomic_load_n(&g_o2n_defade_on, __ATOMIC_RELAXED) && df_prepare(in);
    const bool df = dfp && (g_df_mode < 3u || o2n_nvn_fade_recent());
    g_df.w_up += dfp ? 1u : 0u;
    g_df.w_ran += df ? 1u : 0u;
    DkImageView vdf;
    if (df) {
        dkImageViewDefaults(&vdf, &g_df.img);
        dkImageDescriptorInitialize(&d[D_RAW], &in->color, false, false);
        dkImageDescriptorInitialize(&d[D_COLOR], &vdf, false, false);
        dkImageDescriptorInitialize(&d[D_TONED], &vdf, false, false);
    }
    DkImageView vfc, vfz, vfv, vft;
    if (fx) {
        DkImageView vfm;
        dkImageViewDefaults(&vfm, &g_fx.mark);
        dkImageViewDefaults(&vfc, &g_fx.color);
        dkImageViewDefaults(&vfz, &g_fx.depth);
        dkImageViewDefaults(&vfv, &g_fx.velocity);
        dkImageDescriptorInitialize(&d[D_FADE], &vfm, false, false);
        dkImageDescriptorInitialize(&d[D_FADE_C], &vfc, false, false);
        dkImageDescriptorInitialize(&d[D_FADE_Z], &vfz, false, false);
        dkImageDescriptorInitialize(&d[D_FADE_V], &vfv, false, false);
        dkImageViewDefaults(&vft, &g_fx.tiles);
        dkImageDescriptorInitialize(&d[D_FADE_T], &vft, false, false);
    }
    /* Ours (binding 1): the output's size and inverse, and FLAGS.x = no usable history. */
    volatile float *u = (volatile float *)ta_cpu(s * TA_SLICE + TA_O_UBO);
    u[0] = (float)in->out_w;
    u[1] = (float)in->out_h;
    u[2] = 1.0f / (float)in->out_w;
    u[3] = 1.0f / (float)in->out_h;
    u[4] = in->fresh ? 1.0f : 0.0f;
    /* P3R fork (sf108): FLAGS.y, the sharpening's strength (the notes' pass2_slim_sharp, msg #1087; the other pairs have
       their own built in and do not read it). */
    const uint32_t sharp = __atomic_load_n(&g_o2n_gfx.sharp_set, __ATOMIC_RELAXED);
    u[5] = sharp ? (float)(sharp - 1u) * 0.001f : 0.3f;
    u[6] = u[7] = 0.0f;
    bool older = false;
    if (fg) {
        /* (sf196) made picture i of n is at (i + 1) / (n + 1) of the way from the last frame to this one: TEXEL.z is half of what is left
           of the way, .w half of what is behind (a motion in NDC times that is a way in uv); pass 1 has both pictures' z in FLAGS.zw */
        const float part = 0.5f / (float)(in->fg + 1u);
        const float u6 = part * (float)in->fg, u7 = part * (float)(in->fg - 1u);
        float fwd[16];
        older = g_fg.went_ok && in->c2p_ok && fg_inverse(in->c2p, fwd); /* (sf211) */
        volatile float *const uu[NVN_FG_MADE] = {u, (volatile float *)ta_cpu(s * TA_SLICE + TA_O_UBO2)};
        for (uint32_t k = 0; k < in->fg; k++) {
            volatile float *const x = uu[k];
            x[0] = (float)in->out_w;
            x[1] = (float)in->out_h;
            x[2] = 1.0f / (float)in->out_w;
            x[3] = 1.0f / (float)in->out_h;
            for (uint32_t i = 0; i < 4u; i++) {
                x[8u + i] = g_fg.last[i]; /* LAST: the last view's size and jitter */
            }
            x[12] = 1.0f / (float)g_ta.t3w; /* TEXEL */
            x[13] = 1.0f / (float)g_ta.t3h;
            x[14] = part * (float)(in->fg - k);
            x[15] = part * (float)(k + 1u);
            x[6] = u6;
            x[7] = u7;
            for (uint32_t i = 0; i < 16u; i++) { /* (sf211) FWD, WAS */
                x[20u + i] = older ? fwd[i] : 0.0f;
                x[36u + i] = g_fg.was[i];
            }
            x[52] = x[2] * (float)in->in_w * x[12]; /* (sf229) SCALE: fg_out.glsl */
            x[53] = x[3] * (float)in->in_h * x[13];
            x[54] = x[14] * x[0];
            x[55] = -x[14] * x[1];
            x[56] = ((float)in->in_w - 0.5f) * x[12]; /* REST */
            x[57] = ((float)in->in_h - 0.5f) * x[13];
            x[58] = -0.5f * x[12];
            x[59] = -0.5f * x[13];
        }
    }
    {
        volatile float *const x = (volatile float *)ta_cpu(s * TA_SLICE + TA_O_UBO3);
        const float iw = (float)in->in_w, ih = (float)in->in_h, tw = (float)g_ta.t3w, th = (float)g_ta.t3h;
        x[0] = iw / (float)in->out_w; /* INPUT */
        x[1] = ih / (float)in->out_h;
        x[2] = 1.0f / tw;
        x[3] = 1.0f / th;
        x[4] = iw - 1.001f; /* COLOUR */
        x[5] = ih - 1.001f;
        x[6] = in->col_w ? 1.0f / (float)in->col_w : 0.0f;
        x[7] = in->col_h ? 1.0f / (float)in->col_h : 0.0f;
        x[8] = ((float)(g_ta.runs3 & 7u) * 5.588238f - 0.5f) * (0.06711056f + 0.00583715f); /* MORE: the noise's shift */
        x[9] = 0.0f;
        x[10] = 2.0f / (float)in->out_w;
        x[11] = 2.0f / (float)in->out_h;
        /* SHARE: the last frame's depth is asked at its own view's size (sf239). It was this one's: in a frame whose resolution had just changed, a band along everything near passed for uncovered. */
        x[12] = (g_fg.last_ok ? g_fg.last[0] : iw) / tw;
        x[13] = (g_fg.last_ok ? g_fg.last[1] : ih) / th;
        x[14] = x[15] = 0.0f;
        if (calm) {
            const float now[4] = {iw, ih, in->jit[0], in->jit[1]};
            g_cm.since = g_cm.ran && in->jit_ok ? g_cm.since + 1u : 0u;
            x[14] = (float)g_cm.cur; /* this frame's map, and whether the one a round ago is of the same view and jitter */
            x[15] = g_cm.since >= CM_ROUND && !memcmp(now, g_cm.seen[(g_cm.cur + CM_KEEP - CM_ROUND) % CM_KEEP], sizeof(now)) ? 1.0f : 0.0f;
            memcpy(g_cm.seen[g_cm.cur], now, sizeof(now));
            g_o2n_ta_calm_n[x[15] > 0.5f ? 1 : 0]++;
        }
    }
    const DkGpuAddr tsg = ta_gpu(s * TA_SLICE + TA_O_TS);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg);
    if (in->fresh) {
        /* No usable history: last frame's motion target says nothing stood in front (the shader ignores the
           history while FLAGS.x is set). */
        const DkImageView *bt[1] = {&vmp};
        dkCmdBufBindRenderTargets(cb, bt, 1, NULL);
        ta_rect(cb, 0, 0, g_ta.t3w, g_ta.t3h);
        dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    }
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, in->view, in->view_size);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 1, ta_gpu(s * TA_SLICE + TA_O_UBO), TA_UBO_SIZE);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 2, ta_gpu(s * TA_SLICE + TA_O_UBO3), TA_UBO_SIZE);
    if (fx) {
        /* (sf214) the exact fade over the view's place in the scene's textures: what is marked, made anew; then (sf220) put into the game's own colour, motion
           (two of its four channels) and depth. (sf222) While nothing fades, things without depth alone go there in one pass. */
        const DkResHandle h0[4] = {dkMakeTextureHandle(D_COLOR, 0), dkMakeTextureHandle(D_DEPTH, 0), dkMakeTextureHandle(D_VELOCITY, 0),
                                   dkMakeTextureHandle(D_FADE, 0)};
        const DkResHandle h1_[4] = {dkMakeTextureHandle(D_FADE_C, 0), dkMakeTextureHandle(D_FADE_Z, 0), dkMakeTextureHandle(D_FADE_V, 0),
                                    dkMakeTextureHandle(D_FADE, 0)};
        const bool tiled = __atomic_load_n(&g_o2n_fade_tiles, __ATOMIC_RELAXED) != 0;
        const uint32_t nx = (in->in_w + FX_TILE - 1u) / FX_TILE, ny = (in->in_h + FX_TILE - 1u) / FX_TILE, corners = tiled ? nx * ny * 6u : 3u;
        const DkShader *const over = tiled ? &g_fx.sh[FX_VS] : &g_ta.sh[SH_VS];
        if (tiled) { /* (sf435) which blocks of the view hold a mark: the passes go over those alone */
            volatile float *const x = (volatile float *)ta_cpu(s * TA_SLICE + TA_O_UBO3);
            x[56] = (float)FX_TILE;
            x[57] = 0.0f;
            x[58] = 1.0f / (float)in->in_w;
            x[59] = 1.0f / (float)in->in_h;
            x[60] = (float)nx;
            x[61] = (float)in->in_w;
            x[62] = (float)in->in_h;
            x[63] = 1.0f / (float)nx;
            const DkImageView *const tt[1] = {&vft};
            const DkShader *const pt[2] = {&g_ta.sh[SH_VS], &g_fx.sh[FX_TILES]};
            const DkResHandle blocks = dkMakeTextureHandle(D_FADE_T, 0);
            dkCmdBufBindRenderTargets(cb, tt, 1, NULL);
            ta_rect(cb, 0, 0, nx, ny);
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pt, 2);
            dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h0, 4);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
            dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image); /* the next vertices read it */
            dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, ta_gpu(s * TA_SLICE + TA_O_UBO3), TA_UBO_SIZE);
            dkCmdBufBindTextures(cb, DkStage_Vertex, 0, &blocks, 1);
        }
        ta_rect(cb, in->in_x, in->in_y, in->in_w, in->in_h);
        if (in->fades) {
            DkImageView vs[2]; /* (sf437) */
            dkImageViewDefaults(&vs[0], &g_fx.seen);
            dkImageViewDefaults(&vs[1], &g_fx.seen_z);
            const DkImageView *t0[5] = {&vfc, &vfz, &vfv, &vs[0], &vs[1]};
            dkCmdBufBindRenderTargets(cb, t0, 5, NULL);
            dkCmdBufClearColorFloat(cb, 3, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
            dkCmdBufClearColorFloat(cb, 4, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
            g_fx_shows = !in->in_x && !in->in_y;
            g_o2n_fade_shown += g_fx_shows;
            const DkShader *p0[2] = {over, &g_fx.sh[FX_EVEN]};
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p0, 2);
            dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h0, 4);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, corners, 1, 0, 0);
            dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        }
        DkImageView gc, gv, gz;
        dkImageViewDefaults(&gc, in->color.pImage);
        gc.format = (DkImageFormat)in->color_fmt;
        dkImageViewDefaults(&gv, in->velocity.pImage);
        dkImageViewDefaults(&gz, in->depth.pImage);
        const DkImageView *t1_[2] = {in->fades ? &gc : &gv, &gv};
        dkCmdBufBindRenderTargets(cb, t1_, in->fades ? 2u : 1u, &gz);
        DkColorWriteState cw = g_ta.cws;
        cw.masks = in->fades ? (DkColorMask_R | DkColorMask_G | DkColorMask_B) | (DkColorMask_R | DkColorMask_G) << 4 : (DkColorMask_R | DkColorMask_G);
        cw.masks |= in->fades ? (DkColorMask_B | DkColorMask_A) << 4 : 0u; /* (sf372) and whose it is: people.h, fade_put.glsl */
        dkCmdBufBindColorWriteState(cb, &cw);
        DkDepthStencilState ds = g_ta.ds;
        ds.depthTestEnable = 1;
        ds.depthWriteEnable = 1;
        ds.depthCompareOp = DkCompareOp_Always;
        dkCmdBufBindDepthStencilState(cb, &ds);
        const DkShader *p1_[2] = {over, &g_fx.sh[in->fades ? FX_PUT : FX_SEEN]};
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p1_, 2);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, in->fades ? h1_ : h0, 4);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, corners, 1, 0, 0);
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        dkCmdBufBindColorWriteState(cb, &g_ta.cws);
        dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
    } else if (df) {
        /* (sf121) defade over the view's place in the colour texture: the game's colour (binding 0) and depth (binding 1),
           both point sampled, the View buffer at block 0 */
        const DkImageView *t0[1] = {&vdf};
        dkCmdBufBindRenderTargets(cb, t0, 1, NULL);
        ta_rect(cb, in->in_x, in->in_y, in->in_w, in->in_h);
        uint32_t pk = __atomic_load_n(&g_o2n_defade_pick, __ATOMIC_RELAXED); /* (sf123) the module a test picks */
        pk = pk < DF_MODS && g_df.have[pk] ? pk : 0u;
        g_df.w_pick[pk]++;
        const DkShader *p0[2] = {&g_ta.sh[SH_VS], &g_df.sh[pk]};
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p0, 2);
        const DkResHandle h0[2] = {dkMakeTextureHandle(D_RAW, 0), dkMakeTextureHandle(D_DEPTH, 0)};
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h0, 2);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        if (++g_df.runs == 1u) {
            O2N_INFO("NVN: taau v3: defade's first run, %ux%u at %u,%u", in->in_w, in->in_h, in->in_x, in->in_y);
        }
    }
    if (lives) { /* no tile marked yet */
        const DkImageView *tm[1] = {&vtiles};
        dkCmdBufBindRenderTargets(cb, tm, 1, NULL);
        ta_rect(cb, 0, 0, (in->out_w + PL_TILE - 1u) / PL_TILE, (in->out_h + PL_TILE - 1u) / PL_TILE);
        dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    }
    g_ta_made[s] = fg ? (uint8_t)in->fg : 0u;
    if (fx) {
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg + 96);
    }
    if (calm) {
        /* (sf239) for how long nothing has happened, cell by cell; pass 2 reads it, after pass 1's barrier */
        const DkImageView *tw[1] = {&vwatch};
        dkCmdBufBindRenderTargets(cb, tw, 1, NULL);
        if (!g_cm.ran) {
            ta_rect(cb, 0, 0, CM_W, CM_H * CM_KEEP);
            dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
            dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        }
        ta_rect(cb, 0, CM_H * g_cm.cur, CM_W, CM_H);
        const DkShader *pw[2] = {&g_ta.sh[SH_VS], &g_cm.sh[CM_WATCH]};
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pw, 2);
        const DkResHandle hw[2] = {dkMakeTextureHandle(D_TONED, 1), dkMakeTextureHandle(D_WATCH, 0)};
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, hw, 2);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    }
    /* Pass 1, over the input view: motion, the box (slim: and the depth at location 3). */
    const DkImageView *t1[4] = {&vmc, &vmin, &vmax, &vdc};
    dkCmdBufBindRenderTargets(cb, t1, g_ta.slim3 ? 4u : 3u, NULL);
    /* (sf289) What makes the pictures ahead of time and moves the world behind people on reads motion and depth between texels, up to the view's edge: the texel after it had what a larger view left there before the resolution went
       down, somebody's depth and motion of long ago. The pass keeps its reads inside the view, so that texel is the edge's once more. */
    const uint32_t p1w = ahead && in->in_w < g_ta.t3w ? in->in_w + 1u : in->in_w, p1h = ahead && in->in_h < g_ta.t3h ? in->in_h + 1u : in->in_h;
    ta_rect(cb, 0, 0, p1w, p1h);
    uint32_t p1k = 0; /* (sf129) the pass 1 module a test picks */
    if (g_ta.slim3) {
        p1_prepare();
        p1k = __atomic_load_n(&g_o2n_p1_pick, __ATOMIC_RELAXED);
        p1k = p1k < P1_MODS && g_p1.have[p1k] ? p1k : 0u;
        g_p1.w_pick[p1k]++;
    }
    const DkShader *p1[2] = {&g_ta.sh[SH_VS],
                             fg    ? fg_sh(in->fg > 1u ? FG_P1B : FG_P1) /* (sf163) */
                             : drawn ? &g_pp.sh[fx && in->somebody ? plate ? PP_P1PF : PP_P1MF : plate ? PP_P1P : PP_P1M] /* (sf368) */
                             : lives ? &g_pl.sh[plate ? PL_P1 : PL_LIVES] /* (sf278) */
                             : ahead ? &g_fa.sh[FA_P1] /* (sf275) */
                             : p1k ? &g_p1.sh[p1k]
                             : fast ? &g_ta.sh[SH_FASTP1] /* (sf230) */
                                   : &g_ta.sh[g_ta.slim3 ? SH_P1V3M : in->edge ? SH_P1V3E : in->lock ? SH_P1V3L : SH_P1V3]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p1, 2);
    const DkResHandle h1[7] = {dkMakeTextureHandle(D_COLOR, 0),    dkMakeTextureHandle(D_DEPTH, 0),
                               dkMakeTextureHandle(D_VELOCITY, 0), dkMakeTextureHandle(D_EXPOSURE, 0),
                               dkMakeTextureHandle(D_STENCIL, 0),  dkMakeTextureHandle(D_BEFORE, 0),
                               dkMakeTextureHandle(D_BEHIND_Z, 0)};
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h1, plate ? 7u : 6u);
    g_pp.faded = drawn && fx && in->somebody; /* (sf407) */
    if (g_pp.faded) { /* (sf368) all of whoever fades */
        const DkResHandle faded = dkMakeTextureHandle(D_FADE, 0);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 7, &faded, 1);
    }
    if (fg) {
        const DkResHandle mark[NVN_FG_MADE] = {dkMakeImageHandle(D_FG_MARK), dkMakeImageHandle(D_FG_MARK2)};
        dkCmdBufBindImages(cb, DkStage_Fragment, 0, mark, in->fg);
    } else if (lives) {
        const DkResHandle mark = dkMakeImageHandle(D_FG_MARK);
        dkCmdBufBindImages(cb, DkStage_Fragment, 0, &mark, 1);
    }
    if (!ow_pass1(cb, s, in, p1, p1w, p1h)) { /* (sf346) */
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    }
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg + 16);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    if (g_ta.lent && g_ta.slim3 && (in->in_w < g_ta.t3w || in->in_h < g_ta.t3h)) {
        /* (sf171) the box's memory was lent: its first column and row past the view, which pass 2's bilinear reads reach */
        u[16] = (float)(in->in_w - 1u); /* EDGE */
        u[17] = (float)(in->in_h - 1u);
        u[18] = u[19] = 0.0f;
        const DkImageView *te[2] = {&vmin, &vmax};
        dkCmdBufBindRenderTargets(cb, te, 2, NULL);
        const DkShader *pe[2] = {&g_ta.sh[SH_VS], &g_ta.sh[SH_BOXE]};
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pe, 2);
        const DkResHandle he[2] = {dkMakeTextureHandle(D_BOXMIN, 0), dkMakeTextureHandle(D_BOXMAX, 0)};
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, he, 2);
        if (in->in_w < g_ta.t3w) {
            ta_rect(cb, in->in_w, 0, 1, in->in_h < g_ta.t3h ? in->in_h + 1u : in->in_h);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        }
        if (in->in_h < g_ta.t3h) {
            ta_rect(cb, 0, in->in_h, in->in_w, 1);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        }
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    }
    if (fg && older) {
        /* (sf211) what the last picture alone shows, over its own view; a target for the raster's sake, nothing is written into it. The marks
           are the largest of all that is written, so this needs no order against pass 1. */
        DkColorWriteState none = g_ta.cws;
        none.masks = 0;
        dkCmdBufBindColorWriteState(cb, &none);
        const DkImageView *to[1] = {&vhc};
        dkCmdBufBindRenderTargets(cb, to, 1, NULL);
        ta_rect(cb, 0, 0, (uint32_t)g_fg.last[0], (uint32_t)g_fg.last[1]);
        const DkShader *po[2] = {&g_ta.sh[SH_VS], fg_sh(in->fg > 1u ? FG_OLDB : FG_OLD)};
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, po, 2);
        const DkResHandle ho[3] = {dkMakeTextureHandle(D_BEFORE, 0), dkMakeTextureHandle(D_FG_WENT, 0), dkMakeTextureHandle(D_FG_DEPTH, 0)};
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, ho, 3);
        const DkResHandle mark[NVN_FG_MADE] = {dkMakeImageHandle(D_FG_MARK), dkMakeImageHandle(D_FG_MARK2)};
        dkCmdBufBindImages(cb, DkStage_Fragment, 0, mark, in->fg);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg + 112);
        dkCmdBufBindColorWriteState(cb, &g_ta.cws);
    }
    /* Pass 2, over the output rectangle: the picture into the draw's target, our history next to it. */
    if (ahead) { /* (sf275) the picture once more, for the interface goes over the first one */
        dkImageViewDefaults(&vclean, &g_fa.clean);
        vclean.format = in->out.format;
    }
    const DkImageView *t2[3] = {&in->out, &vhc, &vclean};
    dkCmdBufBindRenderTargets(cb, t2, ahead ? 3u : 2u, NULL);
    ta_rect(cb, in->ox0, in->oy0, in->ox1 - in->ox0, in->oy1 - in->oy0);
    const DkShader *p2[2] = {&g_ta.sh[SH_VS],
                             plate ? &g_pl.sh[ahead ? PL_P2C : PL_P2] /* (sf278) */
                             : calm ? &g_cm.sh[fg ? CM_P2L : ahead ? CM_P2C : CM_P2] /* (sf239, sf255) */
                             : &g_ta.sh[fast         ? SH_FASTP2
                                      : g_ta.slim3 ? SH_P2V3M
                                      : in->edge  ? SH_P2V3E
                                      : in->lock  ? SH_P2V3L
                                      : in->sharp ? SH_P2V3S
                                                  : SH_P2V3]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p2, 2);
    const DkResHandle h2[8] = {dkMakeTextureHandle(D_MOTION, 0), dkMakeTextureHandle(D_TONED, 1),
                               dkMakeTextureHandle(D_BOXMIN, 1), dkMakeTextureHandle(D_BOXMAX, 1),
                               dkMakeTextureHandle(D_HISTORY, 1), dkMakeTextureHandle(D_TONED, 0),
                               dkMakeTextureHandle(calm ? D_WATCH : D_TONED, 1), dkMakeTextureHandle(D_BEHIND, 1)};
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h2, plate ? 8u : 7u);
    if (fg && calm) {
        const DkResHandle put = dkMakeImageHandle(D_LIGHT_PUT);
        dkCmdBufBindImages(cb, DkStage_Fragment, 0, &put, 1);
    }
    if (!ow_pass2(cb, s, in, p2)) { /* (sf346) */
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    }
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg + 32);
    if (fg) {
        /* (sf163) one motion a cell, then the made picture; (sf196) the cells of both, then both pictures */
        const DkGpuAddr ubo[NVN_FG_MADE] = {ta_gpu(s * TA_SLICE + TA_O_UBO), ta_gpu(s * TA_SLICE + TA_O_UBO2)};
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        {
            /* (sf253, sf255) The light of blows, flames and flashes: how much brighter this picture is than the last one, as pass 2 has left it in one pixel of 8x8,
               evened out and its holes filled. Without the calm form of pass 2 there is none. */
            const DkImageView *tl[1] = {&vlight[1]};
            dkCmdBufBindRenderTargets(cb, tl, 1, NULL);
            ta_rect(cb, 0, 0, (in->out_w + 7u) / 8u, (in->out_h + 7u) / 8u);
            if (calm) {
                const DkShader *pl[2] = {&g_ta.sh[SH_VS], fg_sh(FG_LIGHT)};
                const DkResHandle hl[2] = {dkMakeTextureHandle(D_LIGHT_RAW, 1), dkMakeTextureHandle(D_MOTION, 0)}; /* (sf263) whose last bit says that both pictures show a place */
                dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pl, 2);
                dkCmdBufBindTextures(cb, DkStage_Fragment, 0, hl, 2);
                dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 1, ubo[0], TA_UBO_SIZE);
                dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
            } else {
                dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
            }
        }
        const DkShader *p3[2] = {&g_ta.sh[SH_VS], fg_sh(FG_CELLS)};
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p3, 2);
        const bool steps = __atomic_load_n(&g_o2n_fg_steps, __ATOMIC_RELAXED) != 0;
        DkImageView vdone;
        dkImageViewDefaults(&vdone, &g_fg.done);
        for (uint32_t i = 0; i < in->fg; i++) {
            const DkImageView *t3[1] = {&vcells[i]};
            dkCmdBufBindRenderTargets(cb, t3, 1, steps ? &vdone : NULL);
            ta_rect(cb, 0, 0, in->in_w, in->in_h);
            const DkResHandle h3[7] = {dkMakeTextureHandle(i ? D_FG_MID2 : D_FG_MID, 0), dkMakeTextureHandle(D_MOTION, 0),
                                       dkMakeTextureHandle(D_FG_DEPTH, 0), dkMakeTextureHandle(D_BEFORE, 0), dkMakeTextureHandle(D_FG_WENT, 0),
                                       dkMakeTextureHandle(D_FG_DEPTH, 2), dkMakeTextureHandle(D_BOXMIN, 0)};
            dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h3, 7);
            dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 1, ubo[i], TA_UBO_SIZE);
            for (uint32_t k = 1; k <= 2u && steps; k++) { /* (sf233) */
                const DkShader *const ps[2] = {&g_ta.sh[SH_VS], fg_sh(k == 1u ? FG_CELLS1 : FG_CELLS2)};
                fg_step(cb, k);
                dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, ps, 2);
                dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
            }
            if (steps) {
                continue;
            }
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        }
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg + 128);
        dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
        const DkShader *pv[2] = {&g_ta.sh[SH_VS], fg_sh(FG_EVEN)}; /* (sf229) */
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pv, 2);
        for (uint32_t i = 0; i < in->fg; i++) {
            const DkImageView *tv[1] = {&veven[i]};
            dkCmdBufBindRenderTargets(cb, tv, 1, NULL);
            ta_rect(cb, 0, 0, in->in_w, in->in_h);
            const DkResHandle hv = dkMakeTextureHandle(i ? D_FG_CELLS2 : D_FG_CELLS, 0);
            dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &hv, 1);
            dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 1, ubo[i], TA_UBO_SIZE);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        }
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        const DkShader *p4[2] = {&g_ta.sh[SH_VS], fg_sh(FG_OUT)};
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p4, 2);
        for (uint32_t i = 0; i < in->fg; i++) {
            const DkImageView *t4[1] = {&in->made[i]};
            dkCmdBufBindRenderTargets(cb, t4, 1, NULL);
            ta_rect(cb, 0, 0, in->out_w, in->out_h);
            const DkResHandle h4[6] = {dkMakeTextureHandle(i ? D_FG_CELLS2 : D_FG_CELLS, 0), dkMakeTextureHandle(D_FG_NEWER, 1),
                                       dkMakeTextureHandle(D_HISTORY, 1), dkMakeTextureHandle(i ? D_FG_EVEN2 : D_FG_EVEN, 0),
                                       dkMakeTextureHandle(i ? D_FG_CELLS2 : D_FG_CELLS, 1), dkMakeTextureHandle(D_LIGHT, 1)};
            dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h4, 6);
            dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 1, ubo[i], TA_UBO_SIZE);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        }
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg + 80);
        if (++g_fg.runs == 1u) {
            O2N_INFO("NVN: gpu_framegen: first made picture, %ux%u out of a view of %ux%u (the last one's %ux%u)", in->out_w,
                     in->out_h, in->in_w, in->in_h, (uint32_t)g_fg.last[0], (uint32_t)g_fg.last[1]);
        }
    }
    g_fa.left = ahead && in->c2p_ok && in->jit_ok;
    if (g_fa.left) { /* (sf275) what the job in the next frame's time reads: these stay as they are until the frame after that one */
        g_fa.m = cur;
        g_fa.d = dcur;
        g_fa.older = hprev;
        g_fa.fmt = in->out.format;
        g_fa.view[0] = (float)in->in_w;
        g_fa.view[1] = (float)in->in_h;
        g_fa.view[2] = in->jit[0];
        g_fa.view[3] = in->jit[1];
        memcpy(g_fa.back, in->c2p, sizeof(g_fa.back));
        g_fa.calmed = false; /* (sf358) o2n_fga_own makes it for this picture */
        const bool went = g_fa.past; /* (sf469) */
        float on[16];
        memcpy(on, g_fa.on, sizeof(on));
        g_fa.past = !in->fresh && g_fg.last_ok && g_fg.was_ok && fg_inverse(in->c2p, g_fa.on); /* (sf357) */
        g_fa.past2 = went && g_fa.past;
        for (uint32_t i = 0; i < 16u; i++) { /* columns: the last one's to this one's, behind the one's before to the last one's */
            const float *const v = &on[i & ~3u];
            g_fa.ere[i] = g_fa.on[i & 3u] * v[0] + g_fa.on[4u + (i & 3u)] * v[1] + g_fa.on[8u + (i & 3u)] * v[2] + g_fa.on[12u + (i & 3u)] * v[3];
        }
        memcpy(g_fa.back2, g_fg.was, sizeof(g_fa.back2));
        /* The interface's two layers: what it adds, from black, and what it lets through (sf289), from 1; as opaque as the picture is, since the interface keeps its masks in the picture's own alpha. */
        DkImageView vui[2];
        dkImageViewDefaults(&vui[0], &g_fa.ui);
        dkImageViewDefaults(&vui[1], &g_fa.white);
        const DkImageView *tu[2] = {&vui[0], &vui[1]};
        dkCmdBufBindRenderTargets(cb, tu, 2, NULL);
        ta_rect(cb, 0, 0, in->out_w, in->out_h);
        dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 1.0f);
        dkCmdBufClearColorFloat(cb, 1, 0xF, 1.0f, 1.0f, 1.0f, 1.0f);
        ux_begin(cb); /* (7.32) */
    }
    if (lives) { /* (sf278) what the world behind people is moved on with */
        g_pl.due = true;
        g_pl.shows = g_fx_shows && __atomic_load_n(&g_o2n_fade_thru, __ATOMIC_RELAXED) != 0; /* (sf437) */
        g_pl.cut = in->fresh || !g_fg.last_ok || !in->jit_ok || !in->c2p_ok;
        g_pl.m = cur;
        g_pl.d = dcur;
        g_pl.hist = hcur;
        const float now[4] = {(float)in->in_w, (float)in->in_h, in->jit[0], in->jit[1]};
        memcpy(g_pl.view, now, sizeof(now));
        memcpy(g_pl.was, g_fg.last, sizeof(g_pl.was));
        memcpy(g_pl.back, in->c2p, sizeof(g_pl.back));
    } else {
        g_pl.there = g_pl.due = false;
    }
    g_o2n_view_now[0] = in->in_w;
    g_o2n_view_now[1] = in->in_h;
    g_fg.last[0] = (float)in->in_w;
    g_fg.last[1] = (float)in->in_h;
    g_fg.last[2] = in->jit[0];
    g_fg.last[3] = in->jit[1];
    g_fg.last_ok = in->jit_ok;
    g_fg.went_ok = fg && in->c2p_ok;
    g_cm.cur = calm ? (g_cm.cur + 1u) % CM_KEEP : 0u;
    g_cm.ran = calm;
    memcpy(g_fg.was, in->c2p, sizeof(g_fg.was));
    g_fg.was_ok = in->c2p_ok;
    if (g_ta.slim3) {
        g_ta.dcur3 = dprev;
    }
    g_ta.cur3 = prev;
    g_ta.hcur3 = hprev;
    g_ta.runs3++;
    g_ta.w_runs++;
    if (g_ta.runs3 == 1) {
        O2N_INFO("NVN: taau v3: first run: input view %ux%u (targets %ux%u), output %u,%u to %u,%u of %ux%u", in->in_w,
                 in->in_h, g_ta.t3w, g_ta.t3h, in->ox0, in->oy0, in->ox1, in->oy1, in->out_w, in->out_h);
    }
}

/* (sf163) The shaders, once, and the marks' target for the input targets' size. */
/* Modules of the runtime's own, one pixel shader each: the built-in ones, or a file of the name in upscaler/ in place of one; all in one block. */
typedef struct {
    const uint8_t *data;
    uint32_t size;
    const char *file;
    uint32_t targets; /* how many colour targets it writes (the compiler counts one for a shader that writes none, too) */
} OwnMod;
#define OWN_MODS 48u
_Static_assert(PP_MODS <= OWN_MODS && FA_MODS <= OWN_MODS && PL_MODS <= OWN_MODS, "more modules than own_load takes");
static bool own_load(const char *what, const OwnMod *mods, uint32_t count, DkMemBlock *code, DkShader *sh, uint8_t **file)
{
    const uint8_t *m[OWN_MODS];
    uint32_t h[OWN_MODS][6], off[OWN_MODS], total = 0;
    if (count > OWN_MODS) {
        O2N_ERR("NVN: %s: %u modules, %u at most", what, count, OWN_MODS);
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        m[i] = mods[i].data;
        size_t n = mods[i].size;
        if (df_exists(mods[i].file)) {
            size_t fn = 0;
            file[i] = ta4_read(mods[i].file, &fn);
            if (file[i]) {
                m[i] = file[i];
                n = fn;
                O2N_INFO("NVN: %s: %s from the card (%lu bytes)", what, mods[i].file, (unsigned long)fn);
            }
        }
        if (n < sizeof(h[i])) {
            return false;
        }
        const uint32_t targets = mods[i].targets ? mods[i].targets : ta4_targets_written(m[i]); /* 0: a test's, whatever it writes */
        memcpy(h[i], m[i], sizeof(h[i]));
        if (h[i][0] != 0x48534B44u || (uint64_t)h[i][2] + h[i][3] > n || !h[i][3] || h[i][5] != 1 ||
            ta4_targets_written(m[i]) != targets) {
            O2N_ERR("NVN: %s: %s is not one pixel shader writing %u targets", what, mods[i].file, mods[i].targets);
            return false;
        }
        off[i] = total;
        total = ta_align(total + h[i][3], DK_SHADER_CODE_ALIGNMENT);
    }
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(total + DK_SHADER_CODE_UNUSABLE_SIZE, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    *code = o2n_nvn_memblock(&mm);
    if (!*code) {
        O2N_ERR("NVN: %s: no memory for its shaders", what);
        return false;
    }
    const uint32_t e0 = o2n_nvn_dk_errors();
    for (uint32_t i = 0; i < count; i++) {
        memcpy((uint8_t *)dkMemBlockGetCpuAddr(*code) + off[i], m[i] + h[i][2], h[i][3]);
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm, *code, off[i]);
        sm.control = m[i];
        dkShaderInitialize(&sh[i], &sm);
        if (o2n_nvn_dk_errors() != e0 || !dkShaderIsValid(&sh[i])) {
            O2N_ERR("NVN: %s: deko3d refused %s", what, mods[i].file);
            return false;
        }
    }
    return true;
}

/* --- P3R fork (sf346), gpu_own_lean (o2n/config.h; ownlean.h; notes/upscaler/own) --------------------------------------------------------------------------------------------------------------------------------------------------------
 *
 * Shorter modules for the runtime's own passes, the same pictures to the bit. The modules that were there stay: they are the way back (each bit of g_o2n_ow_on is looked at in every frame), and they draw whatever a short one is not right for: a picture's rim,
 * where a read has to stop at the view's edge, and all of a frame whose numbers do not pass the questions below. Every question is asked before the first command of a pass goes into the list. Service thread. */
enum { OWS_PASS2, OWS_PASS1, OWS_WAYS, OWS_OUT, OWS_PLATE, OWS_N }; /* the switch's bits, each with a set of modules of its own */
enum {
    OWM_P2CP, OWM_P2CP_LATE, OWM_P2C, OWM_P2C_LATE, OWM_P2F, OWM_P2F_LATE, /* a _LATE one behind each: it asks the map of what is calm only for a pixel that stands still. Which of the two draws makes no difference to the picture. */
    OWM_P1P, OWM_P1M, OWM_P1F, OWM_MARKP, OWM_MARK, OWM_CELLS1P, OWM_CELLS1, OWM_CELLS2P, OWM_CELLS2, OWM_EVEN, OWM_OUTP, OWM_PLATE, OWM_N
};
static const uint8_t k_ow_at[OWS_N + 1u] = {OWM_P2CP, OWM_P1P, OWM_MARKP, OWM_OUTP, OWM_PLATE, OWM_N}; /* where each set begins */
enum { /* g_o2n_ow_n, by its place */
    OWN_PASS2,    /*  0 frames whose second pass went the short way */
    OWN_PASS1,    /*  1 ... whose first did */
    OWN_WAYS,     /*  2 pictures ahead of time whose marks and cells did */
    OWN_OUT,      /*  3 ... whose last pass did */
    OWN_PLATE,    /*  4 records of the world behind people that did */
    OWN_STANDS,   /*  5 of 0: in the form for a camera that stands */
    OWN_EVEN,     /*  6 of 2: with the short "even" as well */
    /* The switch asks for it, and the old module drew all of that pass: */
    OWN_NO_SET,   /*  7 the short modules are not there */
    OWN_NO_CARD,  /*  8 a test's module from the card stands in the old one's place, and the short one is not its equal */
    OWN_NO_FORM2, /*  9 second pass: there is no short form of what draws (no calm picture; a picture between two frames) */
    OWN_NO_RIM2,  /* 10 second pass: the output does not begin at 0, 0, or a read would reach the view's edge */
    OWN_NO_FORM1, /* 11 first pass: no short form of what draws (pictures between two frames, or ahead without the world behind people; a test's module) */
    OWN_NO_RIM1,  /* 12 first pass: the view does not begin at the textures' corner, the textures are of two sizes, or the view is tiny */
    OWN_NO_VIEW,  /* 13 either: the processor cannot read the View buffer now */
    OWN_NO_COVER, /* 14 marks and cells: the next frame's view is smaller, its first pass would not write over all of the ways */
    OWN_NO_OUT,   /* 15 last pass: no short form without the world behind people, or a read would reach the view's edge */
    OWN_LEFT,     /* 16 must stay 0: a first pass that goes on from the last frame has left some of the ways standing */
    OWN_N
};
static uint32_t g_ow_cfg;            /* 0 off: nothing is loaded; 1 on; 2 loaded */
volatile uint32_t g_o2n_ow_on;       /* the switch: 1 the upscaler's second pass, 2 its first, 4 a picture ahead of time: marks, cells, where they agree, 8 its last pass, 16 the world behind people */
volatile uint32_t g_o2n_ow_n[OWN_N]; /* counts, above */
volatile uint32_t g_o2n_ow_rim = 8u; /* a test's: how wide the rim of pass 2 and of a made picture is, output pixels, even. 4 does as well; 8 leaves the blocks whole in which the GPU packs a picture. */
volatile uint32_t g_o2n_ow_even;     /* whether the texture unit gives the largest and the smallest of pairs: 0 not asked yet, 1 asked, 2 yes, 3 no: "even" stays the old one */
static struct {
    uint32_t tried, have; /* a bit a set */
    DkMemBlock code[OWS_N], ask, ask_mem;
    DkShader sh[OWM_N];
    uint8_t *file[OWM_N];
    DkFence asked;
    uint32_t way_w, way_h; /* how far the last picture's ways reach in the motion target that the next first pass writes; 0: none */
} g_ow;

void o2n_taau3_set_own_lean(uint32_t mode)
{
    g_ow_cfg = mode <= 2u ? mode : 0u;
    g_o2n_ow_on = g_ow_cfg == 1u ? (1u << OWS_N) - 1u : 0u;
}

/* The next set not asked for yet; false: there is none. */
static bool ow_next(void)
{
    uint32_t set = 0;
    while (set < OWS_N && (g_ow.tried >> set & 1u)) {
        set++;
    }
    if (!g_ow_cfg || set == OWS_N) {
        return false;
    }
    const uint32_t p1 = ta4_targets_written(taau3p1m_fsh_dksh);
    const OwnMod mods[OWM_N] = {
        [OWM_P2CP] = {ow_p2cp_early_fsh_dksh, ow_p2cp_early_fsh_dksh_size, "own_p2cp_early.dksh", 3},
        [OWM_P2CP_LATE] = {ow_p2cp_late_fsh_dksh, ow_p2cp_late_fsh_dksh_size, "own_p2cp_late.dksh", 3},
        [OWM_P2C] = {ow_p2c_early_fsh_dksh, ow_p2c_early_fsh_dksh_size, "own_p2c_early.dksh", 3},
        [OWM_P2C_LATE] = {ow_p2c_late_fsh_dksh, ow_p2c_late_fsh_dksh_size, "own_p2c_late.dksh", 3},
        [OWM_P2F] = {ow_p2f_early_fsh_dksh, ow_p2f_early_fsh_dksh_size, "own_p2f_early.dksh", 2},
        [OWM_P2F_LATE] = {ow_p2f_late_fsh_dksh, ow_p2f_late_fsh_dksh_size, "own_p2f_late.dksh", 2},
        [OWM_P1P] = {ow_p1p_fsh_dksh, ow_p1p_fsh_dksh_size, "own_p1p.dksh", p1},
        [OWM_P1M] = {ow_p1m_fsh_dksh, ow_p1m_fsh_dksh_size, "own_p1m.dksh", p1},
        [OWM_P1F] = {ow_p1f_fsh_dksh, ow_p1f_fsh_dksh_size, "own_p1f.dksh", p1},
        [OWM_MARKP] = {ow_markp_fsh_dksh, ow_markp_fsh_dksh_size, "own_markp.dksh", 1},
        [OWM_MARK] = {ow_mark_fsh_dksh, ow_mark_fsh_dksh_size, "own_mark.dksh", 1},
        [OWM_CELLS1P] = {ow_cells1p_fsh_dksh, ow_cells1p_fsh_dksh_size, "own_cells1p.dksh", 1},
        [OWM_CELLS1] = {ow_cells1_fsh_dksh, ow_cells1_fsh_dksh_size, "own_cells1.dksh", 1},
        [OWM_CELLS2P] = {ow_cells2p_fsh_dksh, ow_cells2p_fsh_dksh_size, "own_cells2p.dksh", 1},
        [OWM_CELLS2] = {ow_cells2_fsh_dksh, ow_cells2_fsh_dksh_size, "own_cells2.dksh", 1},
        [OWM_EVEN] = {ow_even_fsh_dksh, ow_even_fsh_dksh_size, "own_even.dksh", 1},
        [OWM_OUTP] = {ow_outp_fsh_dksh, ow_outp_fsh_dksh_size, "own_outp.dksh", 1},
        [OWM_PLATE] = {ow_plate_fsh_dksh, ow_plate_fsh_dksh_size, "own_plate.dksh", 2},
    };
    const uint32_t at = k_ow_at[set];
    g_ow.tried |= 1u << set;
    if (own_load("gpu_own_lean", mods + at, k_ow_at[set + 1u] - at, &g_ow.code[set], g_ow.sh + at, g_ow.file + at)) {
        g_ow.have |= 1u << set;
    } else {
        O2N_ERR("NVN: gpu_own_lean: set %u of its modules is not there; that pass stays as it was", set);
    }
    if (set == OWS_N - 1u) {
        O2N_INFO("NVN: gpu_own_lean: the short modules are set up (sets 0x%x of 0x%x)", g_ow.have, (1u << OWS_N) - 1u);
    }
    return true;
}

/* The device goes, and both queues that these ran on have been waited for. */
static void ow_gone(void)
{
    if (!g_ta.stuck && !g_fa.stuck) {
        for (uint32_t i = 0; i < OWS_N; i++) {
            if (g_ow.code[i]) {
                dkMemBlockDestroy(g_ow.code[i]);
            }
        }
        if (g_ow.ask) {
            dkMemBlockDestroy(g_ow.ask);
        }
        if (g_ow.ask_mem) {
            dkMemBlockDestroy(g_ow.ask_mem);
        }
    }
    for (uint32_t i = 0; i < OWM_N; i++) {
        free(g_ow.file[i]);
    }
    memset(&g_ow, 0, sizeof(g_ow));
    g_o2n_ow_even = 0;
}

/* Does this set draw now? on: the switch, read once by whoever asks. card: a file stands in the old module's place. */
static bool ow_may(uint32_t on, uint32_t set, bool card)
{
    if (!(on >> set & 1u)) {
        return false;
    }
    if (!(g_ow.have >> set & 1u)) {
        g_o2n_ow_n[OWN_NO_SET]++;
        return false;
    }
    g_o2n_ow_n[OWN_NO_CARD] += card;
    return !card;
}

static uint32_t ow_rim(void)
{
    const uint32_t m = __atomic_load_n(&g_o2n_ow_rim, __ATOMIC_RELAXED) & ~1u;
    return m < 2u ? 2u : m > 64u ? 64u : m;
}

/* One pass in five draws: the rim by the old module, which is bound with all it reads and writes, then the rest by its short twin. No two of them share a pixel and none reads what another wrote: no barrier. */
static void ow_draw(DkCmdBuf cb, const DkShader *const old[2], const DkShader *twin, const OwRect r[5])
{
    for (uint32_t i = 0; i < 5u; i++) {
        if (i == 4u) {
            const DkShader *const p[2] = {old[0], twin};
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
        }
        ta_rect(cb, r[i].x, r[i].y, r[i].w, r[i].h);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    }
}

/* The upscaler's first pass over w x h (a column and a row more than the view beside pictures ahead of time), old bound: true: it is drawn. */
static bool ow_pass1(DkCmdBuf cb, uint32_t s, const O2nTaau3In *in, const DkShader *const old[2], uint32_t w, uint32_t h)
{
    if (g_ow.way_w) { /* it writes where the last picture's ways lie (o2n_fga_run) */
        g_o2n_ow_n[OWN_LEFT] += !in->fresh && (w < g_ow.way_w || h < g_ow.way_h);
        g_ow.way_w = g_ow.way_h = 0;
    }
    const bool p = old[1] == &g_pl.sh[PL_P1], m = old[1] == &g_pl.sh[PL_LIVES], f = old[1] == &g_ta.sh[SH_FASTP1];
    const bool faint = g_o2n_pp_faint != 0u, dpf = faint && old[1] == &g_pp.sh[PP_P1PF], dmf = faint && old[1] == &g_pp.sh[PP_P1MF]; /* (sf512) */
    const bool dp = dpf || old[1] == &g_pp.sh[PP_P1P], dm = dmf || old[1] == &g_pp.sh[PP_P1M];                                          /* (sf368) */
    if (!ow_may(in->lean, OWS_PASS1, (p && g_pl.file[PL_P1]) || (m && g_pl.file[PL_LIVES]))) {
        return false;
    }
    OwRect r[5];
    uint32_t no = OWN_N;
    if (!p && !m && !f && !dp && !dm) {
        no = OWN_NO_FORM1;
    } else if (!in->num_ok) {
        no = OWN_NO_VIEW;
    } else if (!ow_five(r, w, h, in->in_w, in->in_h, 2u) || !ow_free1(&r[4], in->num, in->in_w, in->in_h, in->col_w, in->col_h)) {
        no = OWN_NO_RIM1;
    }
    if (no != OWN_N) {
        g_o2n_ow_n[no]++;
        return false;
    }
    volatile float *const x = (volatile float *)ta_cpu(s * TA_SLICE + TA_O_UBO3);
    float q[16];
    ow_fast1(q, in->num, x[12], x[13], in->out_w, in->out_h);
    for (uint32_t i = 0; i < 16u; i++) {
        x[36u + i] = q[i];
    }
    ow_draw(cb, old, dp || dm ? &g_pp.sh[dpf ? PP_P1PFL : dmf ? PP_P1MFL : dp ? PP_P1PL : PP_P1ML] : &g_ow.sh[p ? OWM_P1P : m ? OWM_P1M : OWM_P1F], r);
    g_o2n_ow_n[OWN_PASS1]++;
    return true;
}

/* The second, over the output's rectangle. */
static bool ow_pass2(DkCmdBuf cb, uint32_t s, const O2nTaau3In *in, const DkShader *const old[2])
{
    const bool p = old[1] == &g_pl.sh[PL_P2C], c = old[1] == &g_cm.sh[CM_P2C], f = old[1] == &g_cm.sh[CM_P2];
    if (!ow_may(in->lean, OWS_PASS2, (p && g_pl.file[PL_P2C]) || (c && g_cm.file[CM_P2C]) || (f && g_cm.file[CM_P2]))) {
        return false;
    }
    volatile float *const x = (volatile float *)ta_cpu(s * TA_SLICE + TA_O_UBO3);
    const float input[2] = {x[0], x[1]}, colour[2] = {x[4], x[5]};
    OwRect r[5];
    uint32_t no = OWN_N;
    if (!p && !c && !f) {
        no = OWN_NO_FORM2;
    } else if (!in->num_ok) {
        no = OWN_NO_VIEW;
    } else if (in->ox0 || in->oy0 || !ow_five(r, in->ox1, in->oy1, in->ox1, in->oy1, ow_rim()) || !ow_free2(&r[4], in->num, input, colour, in->out_h)) {
        no = OWN_NO_RIM2;
    }
    if (no != OWN_N) {
        g_o2n_ow_n[no]++;
        return false;
    }
    float k[16];
    ow_fast2(k, in->out_w, in->out_h);
    for (uint32_t i = 0; i < 16u; i++) {
        x[20u + i] = k[i];
    }
    const bool stands = __atomic_load_n(&g_o2n_cam_still, __ATOMIC_RELAXED) != 0; /* (nvn_dk.c has just said so of this frame) */
    ow_draw(cb, old, &g_ow.sh[(p ? OWM_P2CP : c ? OWM_P2C : OWM_P2F) + (stands ? 0u : 1u)], r);
    g_o2n_ow_n[OWN_PASS2]++;
    g_o2n_ow_n[OWN_STANDS] += stands;
    return true;
}

/* The short "even" takes the largest and the smallest of four pairs of numbers from the texture unit. Of single numbers it has given the largest since sf233; that it does so for pairs is asked once, of 8 x 8 cells whose answer is known (ownlean.h), on the queue
   of the pictures ahead of time and before the first of them. Nobody waits for the answer. */
enum { OW_ASK_SMP = 0x80, OW_ASK_UBO = 0x100, OW_ASK_CELLS = 0x400, OW_ASK_GOT = 0x600, OW_ASK_CMD = 0x1000, OW_ASK_SIZE = 0x3000 };
static bool ow_ask(void)
{
    DkImageLayout lc, la;
    if (!ta_layout(OW_ASK, OW_ASK, DkImageFormat_RG16_Float, &lc) || !ta_layout(OW_ASK, OW_ASK, DkImageFormat_R8_Unorm, &la)) {
        return false;
    }
    const uint32_t at = ta_align((uint32_t)dkImageLayoutGetSize(&lc), dkImageLayoutGetAlignment(&la)), e0 = o2n_nvn_dk_errors();
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(at + (uint32_t)dkImageLayoutGetSize(&la), DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_ow.ask_mem = o2n_nvn_memblock(&mm);
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, OW_ASK_SIZE);
    g_ow.ask = g_ow.ask_mem ? o2n_nvn_memblock(&mm) : NULL;
    if (!g_ow.ask) {
        return false;
    }
    uint8_t *const cpu = (uint8_t *)dkMemBlockGetCpuAddr(g_ow.ask);
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(g_ow.ask);
    memset(cpu, 0, OW_ASK_CMD);
    uint16_t cells[OW_ASK * OW_ASK * 2u];
    ow_ask_cells(cells);
    memcpy(cpu + OW_ASK_CELLS, cells, sizeof(cells));
    const float n = (float)OW_ASK, u[16] = {1280.0f, 720.0f, 1.0f / 1280.0f, 1.0f / 720.0f, n, n, 1.0f / n, 1.0f / n, 1.0f / n, 1.0f / n, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}; /* fga_common.glsl's block as far as this pass reads it */
    memcpy(cpu + OW_ASK_UBO, u, sizeof(u));
    DkImage ic, ia;
    DkImageView vc, va;
    dkImageInitialize(&ic, &lc, g_ow.ask_mem, 0);
    dkImageInitialize(&ia, &la, g_ow.ask_mem, at);
    dkImageViewDefaults(&vc, &ic);
    dkImageViewDefaults(&va, &ia);
    dkImageDescriptorInitialize((DkImageDescriptor *)cpu, &vc, false, false);
    DkSampler smp;
    dkSamplerDefaults(&smp);
    smp.wrapMode[0] = smp.wrapMode[1] = smp.wrapMode[2] = DkWrapMode_ClampToEdge;
    smp.minFilter = smp.magFilter = DkFilter_Linear;
    smp.reductionMode = DkSamplerReduction_Max;
    dkSamplerDescriptorInitialize((DkSamplerDescriptor *)(cpu + OW_ASK_SMP), &smp);
    smp.reductionMode = DkSamplerReduction_Min;
    dkSamplerDescriptorInitialize((DkSamplerDescriptor *)(cpu + OW_ASK_SMP) + 1, &smp);
    DkCmdBuf cb = g_fa.cb;
    dkCmdBufClear(cb);
    dkCmdBufAddMemory(cb, g_ow.ask, OW_ASK_CMD, OW_ASK_SIZE - OW_ASK_CMD);
    const DkImageRect rect = {0, 0, 0, OW_ASK, OW_ASK, 1};
    const DkCopyBuf from = {gpu + OW_ASK_CELLS, 0, 0}, to = {gpu + OW_ASK_GOT, 0, 0};
    dkCmdBufCopyBufferToImage(cb, &from, &vc, &rect, 0);
    dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    dkCmdBufBindVtxAttribState(cb, NULL, 0);
    dkCmdBufBindVtxBufferState(cb, NULL, 0);
    dkCmdBufBindImageDescriptorSet(cb, gpu, 1);
    dkCmdBufBindSamplerDescriptorSet(cb, gpu + OW_ASK_SMP, 2);
    dkCmdBufBindRasterizerState(cb, &g_ta.rs);
    dkCmdBufBindColorState(cb, &g_ta.cs);
    dkCmdBufBindColorWriteState(cb, &g_ta.cws);
    dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + OW_ASK_UBO, 0x200);
    const DkImageView *t[1] = {&va};
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, OW_ASK, OW_ASK);
    const DkShader *const p[2] = {&g_ta.sh[SH_VS], &g_ow.sh[OWM_EVEN]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    const DkResHandle h[2] = {dkMakeTextureHandle(0, 0), dkMakeTextureHandle(0, 1)};
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h, 2);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache); /* as ta_selftest reads back */
    dkCmdBufCopyImageToBuffer(cb, &va, &rect, &to, 0);
    dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_L2Cache);
    dkCmdBufSignalFence(cb, &g_ow.asked, true);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    dkQueueSubmitCommands(g_fa.q, dkCmdBufFinishList(cb));
    dkQueueFlush(g_fa.q);
    return o2n_nvn_dk_errors() == e0;
}

static bool ow_even(void)
{
    if (!g_o2n_ow_even) {
        g_o2n_ow_even = g_ow.ask || ow_ask() ? 1u : 3u; /* (asked already, and a test has written 0: the answer is still there) */
    }
    if (g_o2n_ow_even == 1u && dkFenceWait(&g_ow.asked, 0) == DkResult_Success) {
        const volatile uint8_t *const a = (const volatile uint8_t *)dkMemBlockGetCpuAddr(g_ow.ask) + OW_ASK_GOT;
        uint16_t cells[OW_ASK * OW_ASK * 2u];
        uint64_t got = 0;
        for (uint32_t i = 0; i < OW_ASK * OW_ASK; i++) {
            got |= (uint64_t)(a[i] > 127u) << i;
        }
        ow_ask_cells(cells);
        const uint64_t want = ow_ask_answer(cells);
        g_o2n_ow_even = got == want ? 2u : 3u;
        O2N_INFO("NVN: gpu_own_lean: the texture unit gives the largest and the smallest of pairs: %s (0x%016lx, 0x%016lx expected)", got == want ? "yes" : "no, the pass that asks where cells agree stays as it was", (unsigned long)got,
                 (unsigned long)want);
    }
    return g_o2n_ow_even == 2u;
}

/* A picture ahead of time: which of its passes go the short way. z: its numbers from float 48 on (SCALE, REST); r: its last pass in five parts. The marks also leave behind where every texel goes, in the motion's other target: that one is idle from the last
   frame's first pass to the next one's, which waits for this job (nvn_dk.c ah_settle) and writes over it: covered, or what it leaves would be read as motion where the view ends. */
enum { OWA_WAYS = 1, OWA_EVEN = 2, OWA_OUT = 4 };
static uint32_t ow_ahead(bool plate, bool covered, const float z[8], OwRect r[5])
{
    const uint32_t on = __atomic_load_n(&g_o2n_ow_on, __ATOMIC_RELAXED);
    uint32_t a = 0;
    if (ow_may(on, OWS_WAYS, g_fa.file[FA_MARK] || g_fa.file[FA_EVEN] || (plate ? g_pl.file[PL_CELLS1] || g_pl.file[PL_CELLS2] : g_fa.file[FA_CELLS1] || g_fa.file[FA_CELLS2]))) {
        a = !covered ? 0u : ow_even() ? OWA_WAYS | OWA_EVEN : OWA_WAYS;
        g_o2n_ow_n[covered ? OWN_WAYS : OWN_NO_COVER]++;
        g_o2n_ow_n[OWN_EVEN] += (a & OWA_EVEN) != 0;
    }
    if (ow_may(on, OWS_OUT, plate && g_pl.file[PL_OUT])) {
        const bool ok = plate && ow_five(r, g_fa.w, g_fa.h, g_fa.w, g_fa.h, ow_rim()) && ow_free3(&r[4], z, z + 4);
        a |= ok ? OWA_OUT : 0u;
        g_o2n_ow_n[ok ? OWN_OUT : OWN_NO_OUT]++;
    }
    return a;
}

/* (sf231) For tests: modules upscaler/fg_try_1.dksh to _8 on the card, and which of them runs in place of a pass (g_o2n_fg_try[its FG_ number], 0: the
   pass's own), switched live. */
#define FG_TRIES 8u
volatile uint32_t g_o2n_fg_try[FG_MODS];
static struct {
    DkMemBlock code[FG_TRIES];
    DkShader sh[FG_TRIES];
    uint8_t *file[FG_TRIES];
    bool have[FG_TRIES];
} g_try;

static void fg_try_load(void)
{
    static const char *const k_files[FG_TRIES] = {"fg_try_1.dksh", "fg_try_2.dksh", "fg_try_3.dksh", "fg_try_4.dksh",
                                                  "fg_try_5.dksh", "fg_try_6.dksh", "fg_try_7.dksh", "fg_try_8.dksh"};
    for (uint32_t i = 0; i < FG_TRIES; i++) {
        if (df_exists(k_files[i])) {
            const OwnMod mod = {NULL, 0, k_files[i], 0};
            g_try.have[i] = own_load("gpu_framegen, a test's module", &mod, 1, &g_try.code[i], &g_try.sh[i], &g_try.file[i]);
        }
    }
}

/* (sf233) A test's switch: 1 the long way in a draw of its own, 0 both in one. */
volatile uint32_t g_o2n_fg_steps = 1u;

/* Step k (1, 2) of a pass over a target with g_fg.done, 0 where step 1 has left something out. The first clears it. */
static void fg_step(DkCmdBuf cb, uint32_t k)
{
    DkDepthStencilState d = g_ta.ds;
    d.stencilTestEnable = 1;
    d.stencilFrontCompareOp = d.stencilBackCompareOp = k == 1u ? DkCompareOp_Always : DkCompareOp_Equal;
    d.stencilFrontPassOp = d.stencilBackPassOp = k == 1u ? DkStencilOp_Replace : DkStencilOp_Keep;
    if (k == 1u) {
        dkCmdBufClearDepthStencil(cb, false, 0.0f, 0xFF, 0);
    }
    dkCmdBufBindDepthStencilState(cb, &d);
    dkCmdBufSetStencil(cb, DkFace_FrontAndBack, 0xFF, k == 1u ? 1u : 0u, 0xFF);
}

static const DkShader *fg_sh(uint32_t which)
{
    const uint32_t k = __atomic_load_n(&g_o2n_fg_try[which], __ATOMIC_RELAXED);
    return k && k <= FG_TRIES && g_try.have[k - 1u] ? &g_try.sh[k - 1u] : &g_fg.sh[which];
}

static bool fg_load(void)
{
    fg_try_load();
    const uint32_t p1 = ta4_targets_written(taau3p1m_fsh_dksh);
    const OwnMod k_mods[FG_MODS] = {{fgp1_fsh_dksh, fgp1_fsh_dksh_size, k_fg_files[FG_P1], p1},
                                    {fgcells_fsh_dksh, fgcells_fsh_dksh_size, k_fg_files[FG_CELLS], 1},
                                    {fgout_fsh_dksh, fgout_fsh_dksh_size, k_fg_files[FG_OUT], 1},
                                    {fgp1b_fsh_dksh, fgp1b_fsh_dksh_size, k_fg_files[FG_P1B], p1},
                                    {fgold_fsh_dksh, fgold_fsh_dksh_size, k_fg_files[FG_OLD], 1},
                                    {fgoldb_fsh_dksh, fgoldb_fsh_dksh_size, k_fg_files[FG_OLDB], 1},
                                    {fgeven_fsh_dksh, fgeven_fsh_dksh_size, k_fg_files[FG_EVEN], 1}, /* (sf229) */
                                    {fgcells1_fsh_dksh, fgcells1_fsh_dksh_size, k_fg_files[FG_CELLS1], 1}, /* (sf233) */
                                    {fgcells2_fsh_dksh, fgcells2_fsh_dksh_size, k_fg_files[FG_CELLS2], 1},
                                    {fglight_fsh_dksh, fglight_fsh_dksh_size, k_fg_files[FG_LIGHT], 1}}; /* (sf253) */
    return own_load("gpu_framegen", k_mods, FG_MODS, &g_fg.code, g_fg.sh, g_fg.file);
}

/* (sf214) The exact fade's module and its targets, for the input's size and the colour's format. *made: the targets are new (what
   was marked before is not in them). Service thread. */
static bool fx_prepare(uint32_t fmt, bool *made)
{
    *made = false;
    if (g_df_mode != 4u || g_fx.failed || !fmt || !g_ta.tmem3) {
        return false;
    }
    if (!g_fx.tried) {
        g_fx.tried = true;
        const OwnMod mods[FX_MODS] = {{fadeeven_fsh_dksh, fadeeven_fsh_dksh_size, "fade_even.dksh", 5},
                                      {fadeput_fsh_dksh, fadeput_fsh_dksh_size, "fade_put.dksh", 2},
                                      {fadeseen_fsh_dksh, fadeseen_fsh_dksh_size, "fade_seen.dksh", 1},
                                      {fadetiles_fsh_dksh, fadetiles_fsh_dksh_size, "fade_tiles.dksh", 1},
                                      {fadetiles_vsh_dksh, fadetiles_vsh_dksh_size, "fade_vsh.dksh", ta4_targets_written(fadetiles_vsh_dksh)}};
        g_fx.failed = !own_load("the exact fade", mods, FX_MODS, &g_fx.code, g_fx.sh, g_fx.file);
        if (g_fx.failed) {
            O2N_ERR("NVN: the exact fade is not set up; the fade pattern stays");
        }
    }
    if (g_fx.failed) {
        return false;
    }
    if (g_fx.tmem && g_fx.w == g_ta.t3w && g_fx.h == g_ta.t3h && g_fx.fmt == fmt) {
        return true;
    }
    if (g_fx.tmem) {
        ta_idle(); /* the last passes may still read them */
        dkMemBlockDestroy(g_fx.tmem);
        g_fx.tmem = NULL;
    }
    enum { FX_IMGS = 7 };
    DkImage *const img[FX_IMGS] = {&g_fx.mark, &g_fx.color, &g_fx.depth, &g_fx.velocity, &g_fx.tiles, &g_fx.seen, &g_fx.seen_z};
    const DkImageFormat f[FX_IMGS] = {DkImageFormat_R32_Float, (DkImageFormat)fmt, DkImageFormat_R32_Float, DkImageFormat_RG16_Unorm, DkImageFormat_R8_Unorm, DkImageFormat_RGBA8_Unorm, DkImageFormat_R16_Float};
    DkImageLayout l[FX_IMGS];
    uint32_t at[FX_IMGS], size = 0;
    for (uint32_t i = 0; i < FX_IMGS; i++) {
        DkImageLayoutMaker lm;
        dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
        lm.flags = DkImageFlags_UsageRender | ((i == 0u || i > 4u) && g_o2n_fade_comp ? DkImageFlags_HwCompression : 0u); /* wiped in every frame */
        lm.format = f[i];
        lm.dimensions[0] = i == 4u ? (g_ta.t3w + FX_TILE - 1u) / FX_TILE : g_ta.t3w;
        lm.dimensions[1] = i == 4u ? (g_ta.t3h + FX_TILE - 1u) / FX_TILE : g_ta.t3h;
        const uint32_t e0 = o2n_nvn_dk_errors();
        dkImageLayoutInitialize(&l[i], &lm);
        if (o2n_nvn_dk_errors() != e0) {
            O2N_ERR("NVN: the exact fade: no render target of format %u; the pattern stays", (uint32_t)f[i]);
            g_fx.failed = true;
            return false;
        }
        at[i] = ta_align(size, dkImageLayoutGetAlignment(&l[i]));
        size = at[i] + (uint32_t)dkImageLayoutGetSize(&l[i]);
    }
    size = ta_align(size, DK_MEMBLOCK_ALIGNMENT);
    if (ta_free_mib() < TA_MIN_FREE_MIB + (size >> 20)) {
        return false;
    }
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, size);
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_fx.tmem = o2n_nvn_memblock(&mm);
    if (!g_fx.tmem) {
        return false;
    }
    for (uint32_t i = 0; i < FX_IMGS; i++) {
        dkImageInitialize(img[i], &l[i], g_fx.tmem, at[i]);
    }
    g_fx.w = g_ta.t3w;
    g_fx.h = g_ta.t3h;
    g_fx.fmt = fmt;
    *made = true;
    O2N_INFO("NVN: the exact fade is set up: %ux%u, %u KiB", g_fx.w, g_fx.h, size >> 10);
    return true;
}

/* (sf239) The calm picture's two modules and its map, once. Service thread. */
static bool cm_prepare(void)
{
    if (g_cm.tried) {
        return !g_cm.failed;
    }
    if (ta_free_mib() < FG_MIN_FREE_MIB) {
        return false;
    }
    g_cm.tried = g_cm.failed = true;
    const OwnMod mods[CM_MODS] = {{cmwatch_fsh_dksh, cmwatch_fsh_dksh_size, "calm_watch.dksh", 1},
                                  {cmp2_fsh_dksh, cmp2_fsh_dksh_size, "calm_pass2.dksh", 2},
                                  {cmp2l_fsh_dksh, cmp2l_fsh_dksh_size, "calm_pass2_light.dksh", 2},
                                  {cmp2c_fsh_dksh, cmp2c_fsh_dksh_size, "calm_pass2_clean.dksh", 3}};
    DkImageLayout l;
    if (!own_load("the calm picture", mods, CM_MODS, &g_cm.code, g_cm.sh, g_cm.file) || !ta_layout(CM_W, CM_H * CM_KEEP, DkImageFormat_RG16_Float, &l)) {
        O2N_ERR("NVN: the calm picture is not set up; what stands still goes on blinking with the jitter");
        return false;
    }
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align((uint32_t)dkImageLayoutGetSize(&l), DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_cm.tmem = o2n_nvn_memblock(&mm);
    if (!g_cm.tmem) {
        return false;
    }
    dkImageInitialize(&g_cm.watch, &l, g_cm.tmem, 0);
    g_cm.failed = false;
    O2N_INFO("NVN: the calm picture is set up: %u frames of %ux%u cells", CM_KEEP, CM_W, CM_H);
    return true;
}

/* P3R fork (sf242), the glow of small bright things, steady (notes/upscaler/glow/README.md). The game makes its bloom of the scene after its own temporal antialiasing;
   with gpu_taau3 there is none before it, so a lamp or an eye smaller than a texel was in one frame's samples and not in the next one's, and its glow, some fifty texels wide, went on and
   off with it. The game's own picture of the scene at half its size is mixed with the last frame's, moved along, before the smaller ones are made of it. Two passes: the mix into a
   target of ours, and that back into the game's. */
enum { GL_MIX, GL_PUT, GL_MODS };
_Static_assert(FG_MODS <= OWN_MODS && FX_MODS <= OWN_MODS && CM_MODS <= OWN_MODS && GL_MODS <= OWN_MODS && FA_MODS <= OWN_MODS && PL_MODS <= OWN_MODS && OWM_N <= OWN_MODS, "own_load's lists"); /* (sf356: the seventeenth went past twelve, exp460) */
#define GL_SLICES 16u
#define GL_SLICE 0x400u
#define GL_O_SMP 0x100u
#define GL_O_UBO 0x200u
static struct {
    bool tried, failed;
    DkMemBlock code, data, tmem;
    DkShader sh[GL_MODS];
    uint8_t *file[GL_MODS];
    DkImage old[2];
    uint32_t w, h, cur, at;
    float last[2]; /* the last frame's view in old[cur ^ 1] */
} g_gl;

static bool gl_prepare(uint32_t w, uint32_t h)
{
    if (g_gl.failed) {
        return false;
    }
    if (g_gl.tmem) {
        return w <= g_gl.w && h <= g_gl.h;
    }
    if (ta_free_mib() < FG_MIN_FREE_MIB) {
        return false;
    }
    g_gl.failed = true;
    const OwnMod mods[GL_MODS] = {{glow_fsh_dksh, glow_fsh_dksh_size, "glow.dksh", 1}, {glowput_fsh_dksh, glowput_fsh_dksh_size, "glow_put.dksh", 1}};
    DkImageLayout l;
    if (!own_load("the steady glow", mods, GL_MODS, &g_gl.code, g_gl.sh, g_gl.file) || !ta_layout(w, h, DkImageFormat_RGBA16_Float, &l)) {
        O2N_ERR("NVN: the steady glow is not set up; small lamps go on blinking");
        return false;
    }
    const uint32_t one = ta_align((uint32_t)dkImageLayoutGetSize(&l), dkImageLayoutGetAlignment(&l));
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(GL_SLICES * GL_SLICE, DK_MEMBLOCK_ALIGNMENT));
    g_gl.data = o2n_nvn_memblock(&mm);
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(2u * one, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_gl.tmem = g_gl.data ? o2n_nvn_memblock(&mm) : NULL;
    if (!g_gl.tmem) {
        return false;
    }
    dkImageInitialize(&g_gl.old[0], &l, g_gl.tmem, 0);
    dkImageInitialize(&g_gl.old[1], &l, g_gl.tmem, one);
    g_gl.w = w;
    g_gl.h = h;
    g_gl.failed = false;
    O2N_INFO("NVN: the steady glow is set up: %ux%u", w, h);
    return true;
}

bool o2n_glow_record(DkCmdBuf cb, const O2nGlowIn *in)
{
    if (!g_ta.ready || g_ta.stuck || !in->w || !in->h || in->w > in->tw || in->h > in->th || in->view_size < 160u * 16u || !gl_prepare(in->tw, in->th)) {
        return false;
    }
    const uint32_t s = g_gl.at * GL_SLICE;
    g_gl.at = (g_gl.at + 1u) % GL_SLICES;
    uint8_t *cpu = (uint8_t *)dkMemBlockGetCpuAddr(g_gl.data) + s;
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(g_gl.data) + s;
    DkImageView vnew, vold;
    dkImageViewDefaults(&vnew, &g_gl.old[g_gl.cur]);
    dkImageViewDefaults(&vold, &g_gl.old[g_gl.cur ^ 1u]);
    const DkImageView *const v[5] = {&in->level, &vold, &in->depth, &in->velocity, &vnew};
    for (uint32_t i = 0; i < 5u; i++) {
        dkImageDescriptorInitialize((DkImageDescriptor *)cpu + i, v[i], false, false);
    }
    DkSampler sm;
    dkSamplerDefaults(&sm);
    sm.wrapMode[0] = sm.wrapMode[1] = sm.wrapMode[2] = DkWrapMode_ClampToEdge;
    dkSamplerDescriptorInitialize((DkSamplerDescriptor *)(cpu + GL_O_SMP), &sm);
    sm.minFilter = sm.magFilter = DkFilter_Linear;
    dkSamplerDescriptorInitialize((DkSamplerDescriptor *)(cpu + GL_O_SMP) + 1, &sm);
    dkCmdBufBindImageDescriptorSet(cb, gpu, 5);
    dkCmdBufBindSamplerDescriptorSet(cb, gpu + GL_O_SMP, 2);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    dkCmdBufBindRasterizerState(cb, &g_ta.rs);
    dkCmdBufBindColorState(cb, &g_ta.cs);
    dkCmdBufBindColorWriteState(cb, &g_ta.cws);
    dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
    const bool fresh = in->fresh || g_gl.last[0] < 1.0f;
    const float num[12] = {(float)in->w, (float)in->h, 1.0f / (float)in->tw, 1.0f / (float)in->th, g_gl.last[0], g_gl.last[1], 1.0f / (float)g_gl.w, 1.0f / (float)g_gl.h, fresh ? 1.0f : 0.0f};
    dkCmdBufPushConstants(cb, gpu + GL_O_UBO, 0x100, 0, sizeof(num), num);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, in->view, in->view_size);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 1, gpu + GL_O_UBO, 0x100);
    const DkImageView *t[1] = {&vnew};
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, in->w, in->h);
    const DkShader *sh[2] = {&g_ta.sh[SH_VS], &g_gl.sh[GL_MIX]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, sh, 2);
    const DkResHandle a[4] = {dkMakeTextureHandle(0, 0), dkMakeTextureHandle(1, 1), dkMakeTextureHandle(2, 0), dkMakeTextureHandle(3, 0)};
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, a, 4);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    t[0] = &in->level;
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    sh[1] = &g_gl.sh[GL_PUT];
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, sh, 2);
    const DkResHandle b = dkMakeTextureHandle(4, 0);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &b, 1);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    g_gl.last[0] = (float)in->w;
    g_gl.last[1] = (float)in->h;
    g_gl.cur ^= 1u;
    return true;
}

/* (sf216) The marks, for gpu_rawcap; NULL: no target of that size yet. */
const DkImage *o2n_taau3_fade_image(uint32_t w, uint32_t h)
{
    return g_fx.tmem && g_fx.w >= w && g_fx.h >= h ? &g_fx.mark : NULL;
}

/* (sf214) nvn_dk.c, right after a draw of the scene's depth pass that fades: the target and the states the same draw goes out with once more, through the
   twin of its pixel shader (notes/fade/make_fade.py); its vertex stage and all bindings stay the game's. first: the frame's first one, on an empty
   target (w, h: the view's far corner). False: nothing was sent. The caller binds the twin, draws and puts the game's states back. */
bool o2n_taau3_fade_mark(DkCmdBuf cb, bool first, const DkScissor *sc, uint32_t w, uint32_t h)
{
    if (!g_fx.tmem || !__atomic_load_n(&g_o2n_fade_exact, __ATOMIC_RELAXED)) {
        return false;
    }
    DkImageView v;
    dkImageViewDefaults(&v, &g_fx.mark);
    const DkImageView *t[1] = {&v};
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    dkCmdBufBindColorWriteState(cb, &g_ta.cws);
    if (first) {
        const DkScissor all = {0, 0, w < g_fx.w ? w : g_fx.w, h < g_fx.h ? h : g_fx.h};
        dkCmdBufSetScissors(cb, 0, &all, 1);
        dkCmdBufClearColorFloat(cb, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 0.0f);
        dkCmdBufSetScissors(cb, 0, sc, 1);
    }
    DkColorState cs = g_ta.cs;
    cs.blendEnableMask = 1u;
    dkCmdBufBindColorState(cb, &cs);
    DkBlendState b; /* the nearest (reversed depth: the largest) wins */
    dkBlendStateDefaults(&b);
    dkBlendStateSetFactors(&b, DkBlendFactor_One, DkBlendFactor_One, DkBlendFactor_One, DkBlendFactor_One);
    dkBlendStateSetOps(&b, DkBlendOp_Max, DkBlendOp_Max);
    dkCmdBufBindBlendStates(cb, 0, &b, 1);
    dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
    return true;
}

static bool fg_prepare(void)
{
    if (!g_fg.tried) {
        g_fg.tried = true;
        g_fg.have = fg_load();
    }
    if (!g_fg.have || !g_ta.tmem3 || !g_ta.slim3) {
        return false;
    }
    if (g_fg.tmem && g_fg.w == g_ta.t3w && g_fg.h == g_ta.t3h) {
        return true;
    }
    if (g_fg.tmem) {
        if (g_fg.runs) {
            return false; /* the GPU may still use it (the input targets keep their size once they are used) */
        }
        dkMemBlockDestroy(g_fg.tmem);
        g_fg.tmem = NULL;
    }
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
    lm.flags = DkImageFlags_UsageRender | DkImageFlags_UsageLoadStore;
    lm.format = DkImageFormat_R32_Uint;
    lm.dimensions[0] = g_ta.t3w;
    lm.dimensions[1] = g_ta.t3h;
    DkImageLayout l;
    const uint32_t e0 = o2n_nvn_dk_errors();
    dkImageLayoutInitialize(&l, &lm);
    const uint32_t one = ta_align((uint32_t)dkImageLayoutGetSize(&l), dkImageLayoutGetAlignment(&l));
    DkImageLayout lv; /* (sf229) */
    lm.flags = DkImageFlags_UsageRender;
    lm.format = DkImageFormat_R8_Unorm;
    dkImageLayoutInitialize(&lv, &lm);
    const uint32_t onev = ta_align((uint32_t)dkImageLayoutGetSize(&lv), dkImageLayoutGetAlignment(&lv));
    const uint32_t at_even = ta_align(one * NVN_FG_MADE, dkImageLayoutGetAlignment(&lv));
    DkImageLayout ls; /* (sf233) */
    lm.flags = DkImageFlags_UsageRender | DkImageFlags_HwCompression;
    lm.format = DkImageFormat_S8;
    dkImageLayoutInitialize(&ls, &lm);
    const uint32_t at_s = ta_align(at_even + onev * NVN_FG_MADE, dkImageLayoutGetAlignment(&ls));
    DkImageLayout ll; /* (sf253) */
    lm.flags = DkImageFlags_UsageRender | DkImageFlags_UsageLoadStore;
    lm.format = DkImageFormat_RGBA16_Float;
    lm.dimensions[0] = (g_ta.o3w + 7u) / 8u;
    lm.dimensions[1] = (g_ta.o3h + 7u) / 8u;
    dkImageLayoutInitialize(&ll, &lm);
    const uint32_t onel = ta_align((uint32_t)dkImageLayoutGetSize(&ll), dkImageLayoutGetAlignment(&ll));
    const uint32_t at_l = ta_align(at_s + (uint32_t)dkImageLayoutGetSize(&ls), dkImageLayoutGetAlignment(&ll));
    const uint32_t size = ta_align(at_l + 2u * onel, DK_MEMBLOCK_ALIGNMENT);
    if (o2n_nvn_dk_errors() != e0) {
        g_fg.have = false;
        return false;
    }
    if (ta_free_mib() < FG_MIN_FREE_MIB + (size >> 20)) { /* (sf289) asked again at every frame: a level that loads beside the old one is done soon */
        static bool told;
        if (!told) {
            told = true;
            O2N_ERR("NVN: gpu_framegen: no room for its %u KiB of targets now (%lu MiB free)", size >> 10, (unsigned long)ta_free_mib());
        }
        return false;
    }
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, size);
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_fg.tmem = o2n_nvn_memblock(&mm);
    if (!g_fg.tmem) {
        g_fg.have = false;
        return false;
    }
    for (uint32_t i = 0; i < NVN_FG_MADE; i++) {
        dkImageInitialize(&g_fg.mid[i], &l, g_fg.tmem, i * one);
        dkImageInitialize(&g_fg.even[i], &lv, g_fg.tmem, at_even + i * onev);
    }
    dkImageInitialize(&g_fg.done, &ls, g_fg.tmem, at_s);
    dkImageInitialize(&g_fg.light[0], &ll, g_fg.tmem, at_l);
    dkImageInitialize(&g_fg.light[1], &ll, g_fg.tmem, at_l + onel);
    g_fg.went_ok = false;
    g_fg.w = g_ta.t3w;
    g_fg.h = g_ta.t3h;
    O2N_INFO("NVN: gpu_framegen: set up: three passes, two R32 targets of %ux%u, %u KiB", g_fg.w, g_fg.h, size >> 10);
    return true;
}

bool o2n_taau3_fg_ready(void)
{
    return g_ta.ready && !g_ta.stuck && fg_prepare() && g_fg.last_ok;
}

uint32_t o2n_taau3_fg_time(uint32_t *n)
{
    const uint64_t k = g_fg.w_n, t = g_fg.w_ticks;
    g_fg.w_n = g_fg.w_ticks = 0;
    *n = (uint32_t)k;
    return k ? (uint32_t)ta_cms(t / k) : 0u;
}

/* (7.32) The modules, two maps, and what the passes read: it is the same in every frame. */
static void ux_prepare(void)
{
    if (g_fa.w % UX_X || g_fa.h % UX_Y) {
        return;
    }
    const OwnMod mods[UX_MODS] = {{uix_vsh_dksh, uix_vsh_dksh_size, "uix_vsh.dksh", ta4_targets_written(uix_vsh_dksh)}, {uix_begin_fsh_dksh, uix_begin_fsh_dksh_size, "uix_begin.dksh", 1}, {uix_known_fsh_dksh, uix_known_fsh_dksh_size, "uix_known.dksh", 1}};
    DkImageLayout l;
    if (!own_load("the interface over a made picture", mods, UX_MODS, &g_ux.code, g_ux.sh, g_ux.file) || !ta_layout(UX_X, UX_Y, DkImageFormat_R8_Unorm, &l)) {
        return;
    }
    const uint32_t one = ta_align((uint32_t)dkImageLayoutGetSize(&l), dkImageLayoutGetAlignment(&l));
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, DK_MEMBLOCK_ALIGNMENT);
    g_ux.data = o2n_nvn_memblock(&mm);
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(2u * one, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_ux.tmem = g_ux.data ? o2n_nvn_memblock(&mm) : NULL;
    if (!g_ux.tmem) {
        O2N_ERR("NVN: the interface over a made picture: no memory; it goes over black, as until 7.31");
        return;
    }
    dkImageInitialize(&g_ux.known[0], &l, g_ux.tmem, 0);
    dkImageInitialize(&g_ux.known[1], &l, g_ux.tmem, one);
    uint8_t *const cpu = dkMemBlockGetCpuAddr(g_ux.data);
    memset(cpu, 0, DK_MEMBLOCK_ALIGNMENT);
    const DkImage *const im[UI_IMAGES] = {&g_fa.clean, &g_fa.white, &g_ux.known[0], &g_ux.known[1]};
    g_ux.fmt = g_fa.fmt;
    for (uint32_t i = 0; i < UI_IMAGES; i++) {
        DkImageView v;
        dkImageViewDefaults(&v, im[i]);
        if (i == UI_CLEAN) {
            v.format = g_ux.fmt;
        }
        dkImageDescriptorInitialize((DkImageDescriptor *)cpu + i, &v, false, false);
    }
    DkSampler smp;
    dkSamplerDefaults(&smp);
    smp.minFilter = smp.magFilter = DkFilter_Nearest;
    smp.wrapMode[0] = smp.wrapMode[1] = smp.wrapMode[2] = DkWrapMode_ClampToEdge;
    dkSamplerDescriptorInitialize((DkSamplerDescriptor *)(cpu + UX_O_SMP), &smp);
    smp.minFilter = smp.magFilter = DkFilter_Linear;
    smp.reductionMode = DkSamplerReduction_Min;
    dkSamplerDescriptorInitialize((DkSamplerDescriptor *)(cpu + UX_O_SMP) + 1, &smp);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    g_ux.have = true;
}

/* (sf275) The modules, a queue before the game's own, and the two pictures it needs beside those of the upscaler and of frame generation. */
static bool fa_prepare(uint32_t w, uint32_t h)
{
    if (g_fa.tried) {
        return g_fa.have && !g_fa.stuck && g_fa.w == w && g_fa.h == h;
    }
    if (ta_free_mib() < FG_MIN_FREE_MIB + 8u) {
        return false;
    }
    g_fa.tried = true;
    const uint32_t p1 = ta4_targets_written(taau3p1m_fsh_dksh);
    const OwnMod mods[FA_MODS] = {{fga_mark_fsh_dksh, fga_mark_fsh_dksh_size, "fga_mark.dksh", 1},
                                  {fga_cells1_fsh_dksh, fga_cells1_fsh_dksh_size, "fga_cells1.dksh", 1},
                                  {fga_cells2_fsh_dksh, fga_cells2_fsh_dksh_size, "fga_cells2.dksh", 1},
                                  {fga_even_fsh_dksh, fga_even_fsh_dksh_size, "fga_even.dksh", 1},
                                  {fga_out_fsh_dksh, fga_out_fsh_dksh_size, "fga_out.dksh", 1},
                                  {fap1_fsh_dksh, fap1_fsh_dksh_size, "fga_pass1.dksh", p1},
                                  {late_vsh_dksh, late_vsh_dksh_size, "late_vsh.dksh", ta4_targets_written(late_vsh_dksh)},
                                  {late_mark_fsh_dksh, late_mark_fsh_dksh_size, "late_mark.dksh", ta4_targets_written(late_mark_fsh_dksh)},
                                  {late_cells1_fsh_dksh, late_cells1_fsh_dksh_size, "late_cells1.dksh", 1},
                                  {late_cells2_fsh_dksh, late_cells2_fsh_dksh_size, "late_cells2.dksh", 1},
                                  {late_fx_fsh_dksh, late_fx_fsh_dksh_size, "late_fx.dksh", 1},
                                  {late_out_fsh_dksh, late_out_fsh_dksh_size, "late_out.dksh", 1},
                                  {late_body1_fsh_dksh, late_body1_fsh_dksh_size, "late_body1.dksh", 1},
                                  {late_body2_fsh_dksh, late_body2_fsh_dksh_size, "late_body2.dksh", 1},
                                  {fgab_mark_fsh_dksh, fgab_mark_fsh_dksh_size, "fgab_mark.dksh", ta4_targets_written(fgab_mark_fsh_dksh)},
                                  {fgab_cells1p_fsh_dksh, fgab_cells1p_fsh_dksh_size, "fgab_cells1.dksh", 1},
                                  {fgab_cells2p_fsh_dksh, fgab_cells2p_fsh_dksh_size, "fgab_cells2.dksh", 1},
                                  {late_was_fsh_dksh, late_was_fsh_dksh_size, "late_was.dksh", ta4_targets_written(late_was_fsh_dksh)},
                                  {late_calm_fsh_dksh, late_calm_fsh_dksh_size, "late_calm.dksh", 1},
                                  {late_zero_fsh_dksh, late_zero_fsh_dksh_size, "late_zero.dksh", ta4_targets_written(late_zero_fsh_dksh)},
                                  {fga_kinds_fsh_dksh, fga_kinds_fsh_dksh_size, "fga_kinds.dksh", ta4_targets_written(fga_kinds_fsh_dksh)},
                                  {fga_plain_fsh_dksh, fga_plain_fsh_dksh_size, "fga_plain.dksh", 1}};
    DkImageLayout l, ll, lb;
    DkImageLayoutMaker lm; /* (sf352) marked as an image, as g_pl.any */
    dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
    lm.flags = DkImageFlags_UsageRender | DkImageFlags_UsageLoadStore;
    lm.format = DkImageFormat_R8_Unorm;
    lm.dimensions[0] = (w + PL_TILE - 1u) / PL_TILE;
    lm.dimensions[1] = (h + PL_TILE - 1u) / PL_TILE;
    dkImageLayoutInitialize(&ll, &lm);
    DkImageLayout lk; /* (sf358) */
    lm.format = DkImageFormat_R32_Uint;
    lm.dimensions[0] = g_ta.t3w;
    lm.dimensions[1] = g_ta.t3h;
    dkImageLayoutInitialize(&lk, &lm);
    g_fa.bw = (g_ta.t3w + 7u) / 8u;
    g_fa.bh = (g_ta.t3h + 7u) / 8u;
    if (!own_load("a picture ahead of time", mods, FA_MODS, &g_fa.code, g_fa.sh, g_fa.file) || !ta_layout_for(w, h, DkImageFormat_RGBA8_Unorm, OWN_COMP_UI, &l) || !ta_layout(g_fa.bw, g_fa.bh, DkImageFormat_RGBA16_Float, &lb)) {
        O2N_ERR("NVN: pictures ahead of time are not set up");
        return false;
    }
    const uint32_t e0 = o2n_nvn_dk_errors(), one = ta_align((uint32_t)dkImageLayoutGetSize(&l), dkImageLayoutGetAlignment(&l));
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(FA_SLICES * FA_SLICE, DK_MEMBLOCK_ALIGNMENT));
    g_fa.data = o2n_nvn_memblock(&mm);
    const uint32_t lands = ta_align(3u * one, dkImageLayoutGetAlignment(&ll)), small = ta_align((uint32_t)dkImageLayoutGetSize(&ll), dkImageLayoutGetAlignment(&ll));
    const uint32_t bodies = ta_align(lands + 5u * small, dkImageLayoutGetAlignment(&lb)), body = ta_align((uint32_t)dkImageLayoutGetSize(&lb), dkImageLayoutGetAlignment(&lb));
    const uint32_t marks = ta_align(bodies + 2u * body, dkImageLayoutGetAlignment(&lk)), mark = ta_align((uint32_t)dkImageLayoutGetSize(&lk), dkImageLayoutGetAlignment(&lk));
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(marks + 2u * mark, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_fa.tmem = g_fa.data ? o2n_nvn_memblock(&mm) : NULL;
    if (!g_fa.tmem) {
        O2N_ERR("NVN: pictures ahead of time: no memory");
        return false;
    }
    dkImageInitialize(&g_fa.clean, &l, g_fa.tmem, 0);
    dkImageInitialize(&g_fa.ui, &l, g_fa.tmem, one);
    dkImageInitialize(&g_fa.white, &l, g_fa.tmem, 2u * one);
    dkImageInitialize(&g_fa.lands, &ll, g_fa.tmem, lands);
    dkImageInitialize(&g_fa.fx, &ll, g_fa.tmem, lands + small);
    dkImageInitialize(&g_fa.calm, &ll, g_fa.tmem, lands + 2u * small);
    dkImageInitialize(&g_fa.kind[0], &ll, g_fa.tmem, lands + 3u * small);
    dkImageInitialize(&g_fa.kind[1], &ll, g_fa.tmem, lands + 4u * small);
    dkImageInitialize(&g_fa.sums, &lb, g_fa.tmem, bodies);
    dkImageInitialize(&g_fa.whole, &lb, g_fa.tmem, bodies + body);
    dkImageInitialize(&g_fa.marks[0], &lk, g_fa.tmem, marks);
    dkImageInitialize(&g_fa.marks[1], &lk, g_fa.tmem, marks + mark);
    g_fa.marked = false;
    memset(dkMemBlockGetCpuAddr(g_fa.data), 0, FA_SLICES * FA_SLICE);
    for (uint32_t s = 0; s < FA_SLICES; s++) {
        DkSamplerDescriptor *d = (DkSamplerDescriptor *)((uint8_t *)dkMemBlockGetCpuAddr(g_fa.data) + s * FA_SLICE + FA_O_SMP);
        DkSampler smp;
        dkSamplerDefaults(&smp);
        smp.minFilter = smp.magFilter = DkFilter_Nearest;
        smp.wrapMode[0] = smp.wrapMode[1] = smp.wrapMode[2] = DkWrapMode_ClampToEdge;
        dkSamplerDescriptorInitialize(&d[0], &smp);
        smp.minFilter = smp.magFilter = DkFilter_Linear;
        dkSamplerDescriptorInitialize(&d[1], &smp);
        smp.reductionMode = DkSamplerReduction_Max;
        dkSamplerDescriptorInitialize(&d[2], &smp);
        smp.reductionMode = DkSamplerReduction_Min; /* (sf346) */
        dkSamplerDescriptorInitialize(&d[3], &smp);
        smp.reductionMode = DkSamplerReduction_WeightedAverage;
        smp.wrapMode[0] = smp.wrapMode[1] = DkWrapMode_MirroredRepeat; /* (sf368c) */
        dkSamplerDescriptorInitialize(&d[4], &smp);
    }
    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, g_nvn.dev);
    qm.flags = DkQueueFlags_Graphics | DkQueueFlags_HighPrio | DkQueueFlags_DisableZcull;
    g_fa.q = dkQueueCreate(&qm);
    DkCmdBufMaker cbm;
    dkCmdBufMakerDefaults(&cbm, g_nvn.dev);
    g_fa.cb = g_fa.q ? dkCmdBufCreate(&cbm) : NULL;
    if (!g_fa.cb || o2n_nvn_dk_errors() != e0) {
        O2N_ERR("NVN: pictures ahead of time: no queue");
        return false;
    }
    g_fa.w = w;
    g_fa.h = h;
    g_fa.have = true;
    O2N_INFO("NVN: pictures ahead of time are set up: %ux%u, %u KiB", w, h, 3u * one >> 10);
    return true;
}

/* (sf278) The modules, and two each of colour and depth of the output's size. */
static bool pl_prepare(uint32_t w, uint32_t h)
{
    if (g_pl.tried) {
        return g_pl.have && g_pl.w == w && g_pl.h == h;
    }
    if (ta_free_mib() < FG_MIN_FREE_MIB + 12u) {
        return false;
    }
    g_pl.tried = true;
    const uint32_t p1 = ta4_targets_written(taau3p1m_fsh_dksh);
    const OwnMod mods[PL_MODS] = {{veil_vsh_dksh, veil_vsh_dksh_size, "plate_vsh.dksh", ta4_targets_written(veil_vsh_dksh)},
                                  {plate_fsh_dksh, plate_fsh_dksh_size, "plate.dksh", 2},                 {fap1m_fsh_dksh, fap1m_fsh_dksh_size, "plate_pass1_first.dksh", p1},
                                  {fap1p_fsh_dksh, fap1p_fsh_dksh_size, "plate_pass1.dksh", p1},          {cmp2p_fsh_dksh, cmp2p_fsh_dksh_size, "plate_pass2.dksh", 2},
                                  {cmp2cp_fsh_dksh, cmp2cp_fsh_dksh_size, "plate_pass2_clean.dksh", 3},   {fga_cells1p_fsh_dksh, fga_cells1p_fsh_dksh_size, "plate_cells1.dksh", 1},
                                  {fga_cells2p_fsh_dksh, fga_cells2p_fsh_dksh_size, "plate_cells2.dksh", 1}, {fga_outp_fsh_dksh, fga_outp_fsh_dksh_size, "plate_out.dksh", 1}};
    DkImageLayoutMaker lm; /* pass 1 marks them as an image */
    dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
    lm.flags = DkImageFlags_UsageRender | DkImageFlags_UsageLoadStore;
    lm.format = DkImageFormat_R8_Unorm;
    lm.dimensions[0] = (w + PL_TILE - 1u) / PL_TILE;
    lm.dimensions[1] = (h + PL_TILE - 1u) / PL_TILE;
    DkImageLayout la, lc, lz;
    dkImageLayoutInitialize(&la, &lm);
    if (!own_load("the world behind people", mods, PL_MODS, &g_pl.code, g_pl.sh, g_pl.file) || !ta_layout_for(w, h, DkImageFormat_RGB10A2_Unorm, OWN_COMP_PLATE, &lc) || !ta_layout(w, h, DkImageFormat_R16_Float, &lz)) {
        O2N_ERR("NVN: the world behind people is not set up");
        return false;
    }
    DkImageLayout lf[10]; /* (sf376) */
    lm.flags = DkImageFlags_UsageRender;
    for (uint32_t i = 0; i < 10u; i++) {
        lm.format = DkImageFormat_RGBA16_Float; /* (7.32) 5 as well: how much of somebody is covered */ /* (sf476) 1: the nearest piece's depth as well; (7.32) and how much of it stands in another one's place */
        lm.dimensions[0] = i < 2u || i > 3u ? (w + PL_TILE - 1u) / PL_TILE : 16u;
        lm.dimensions[1] = i < 2u || i > 3u ? (h + PL_TILE - 1u) / PL_TILE : 16u; /* (sf411) six rows are drawn; a picture of eight rows or fewer has no right half: its targets and its textures do not agree how high a block is */
        if (i == 7u) {
            lm.dimensions[0] = (w + 7u) / 8u;
            lm.dimensions[1] = (h + 7u) / 8u;
        }
        if (i >= 8u) {
            lm.dimensions[0] = lm.dimensions[1] = 16u; /* (one pixel is drawn; sixteen: as above) */
        }
        dkImageLayoutInitialize(&lf[i], &lm);
    }
    const DkImageLayout *const l[16] = {&lc, &lc, &lz, &lz, &la, &la, &lf[0], &lf[1], &lf[2], &lf[3], &lf[4], &lf[5], &lf[6], &lf[7], &lf[8], &lf[9]};
    DkImage *const m[16] = {&g_pl.colour[0], &g_pl.colour[1], &g_pl.depth[0], &g_pl.depth[1], &g_pl.any[0], &g_pl.any[1], &g_pl.fog[0], &g_pl.fog[1], &g_pl.fog[2], &g_pl.fog[3], &g_pl.fog[4], &g_pl.fog[5], &g_pl.fog[6], &g_pl.fog[7], &g_pl.fog[8], &g_pl.fog[9]};
    uint32_t at[16], size = 0;
    for (uint32_t i = 0; i < 16u; i++) {
        at[i] = ta_align(size, dkImageLayoutGetAlignment(l[i]));
        size = at[i] + (uint32_t)dkImageLayoutGetSize(l[i]);
    }
    const uint32_t e0 = o2n_nvn_dk_errors();
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(PL_SLICES * PL_SLICE, DK_MEMBLOCK_ALIGNMENT));
    g_pl.data = o2n_nvn_memblock(&mm);
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(size, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_pl.tmem = g_pl.data ? o2n_nvn_memblock(&mm) : NULL;
    if (!g_pl.tmem || o2n_nvn_dk_errors() != e0) {
        O2N_ERR("NVN: the world behind people: no memory");
        return false;
    }
    for (uint32_t i = 0; i < 16u; i++) {
        dkImageInitialize(m[i], l[i], g_pl.tmem, at[i]);
    }
    for (uint32_t s = 0; s < PL_SLICES; s++) {
        DkSamplerDescriptor *d = (DkSamplerDescriptor *)((uint8_t *)dkMemBlockGetCpuAddr(g_pl.data) + s * PL_SLICE + PL_O_SMP);
        DkSampler smp;
        dkSamplerDefaults(&smp);
        smp.minFilter = smp.magFilter = DkFilter_Nearest;
        smp.wrapMode[0] = smp.wrapMode[1] = smp.wrapMode[2] = DkWrapMode_ClampToEdge;
        dkSamplerDescriptorInitialize(&d[0], &smp);
        smp.minFilter = smp.magFilter = DkFilter_Linear;
        dkSamplerDescriptorInitialize(&d[1], &smp);
    }
    g_pl.w = w;
    g_pl.h = h;
    g_pl.have = true;
    O2N_INFO("NVN: the world behind people is set up: %ux%u, %u KiB", w, h, size >> 10);
    return true;
}

/* It is moved on to the upscaler's last frame, where that is still to be done. The caller binds everything of its own again after it, and what this reads and writes is no other queue's meanwhile. */
/* (sf414) Where the small passes' times go: a frame's own picture's, 0: nobody asks. */
static DkGpuAddr g_sub_ts;
volatile uint32_t g_o2n_sub_part[8]; /* us on average: the ground in small, smaller still, the light by cells, the world behind people; the sets, what has changed, the barrier, the calm tiles */
static void sub_mark(DkCmdBuf cb, uint32_t k)
{
    if (g_sub_ts) {
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, g_sub_ts + 16u * k);
    }
}

volatile uint32_t g_o2n_pl_side = 1u; /* (sf414) a test's switch: 0: each of the small passes waits for the one before */
static bool g_pl_beside; /* a pass is under way whose target nothing in pl_record reads */
volatile uint32_t g_o2n_pl_fx = 1u; /* (sf419) a test's switch: 0: what has changed has a pass of its own */
static bool g_pl_fx; /* the ground's pass says it, this time */
static void pl_light(DkCmdBuf cb, DkResHandle any, DkGpuAddr num, uint32_t tiles)
{
    DkImageView vc;
    const DkShader *const p8[2] = {&g_pp.sh[PP_LIGHT_VS], &g_pp.sh[PP_LIGHT]}; /* (sf408) by how much the light on the ground has changed, in cells of 8 x 8; (sf479) in the tiles somebody is in and those round them */
    const DkResHandle h8[3] = {dkMakeTextureHandle(0, 0), dkMakeTextureHandle(3, 1), dkMakeTextureHandle(4, 1)}, v8[2] = {any, dkMakeTextureHandle(13, 1)};
    const DkImageView *const t8[1] = {&vc};
    dkImageViewDefaults(&vc, &g_pl.fog[7]);
    dkCmdBufBindRenderTargets(cb, t8, 1, NULL);
    ta_rect(cb, 0, 0, (g_pl.w + 7u) / 8u, (g_pl.h + 7u) / 8u);
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p8, 2);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h8, 3);
    dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, num, 0x100);
    dkCmdBufBindTextures(cb, DkStage_Vertex, 0, v8, 2);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, tiles * 6u, 1, 0, 0);
}

static void pl_record(DkCmdBuf cb, bool ahead)
{
    if (!g_pl.due || !g_pl.have) {
        return;
    }
    g_pl.due = false;
    const uint32_t s = g_pl.slice, from = g_pl.cur, to = from ^ 1u, nx = (g_pl.w + PL_TILE - 1u) / PL_TILE, ny = (g_pl.h + PL_TILE - 1u) / PL_TILE;
    g_pl.slice = (s + 1u) % PL_SLICES;
    uint8_t *const cpu = (uint8_t *)dkMemBlockGetCpuAddr(g_pl.data) + s * PL_SLICE;
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(g_pl.data) + s * PL_SLICE;
    const DkShader *const lean = g_pp.have && g_pp.told ? &g_pp.sh[PP_PLATE] /* (sf368) people_plate.glsl: of the same make */
                                 : ow_may(__atomic_load_n(&g_o2n_ow_on, __ATOMIC_RELAXED), OWS_PLATE, g_pl.file[PL_PUT] != NULL) ? &g_ow.sh[OWM_PLATE] : NULL; /* (sf346) */
    const DkImage *const im[PL_IMG_N] = {&g_ta.m3[g_pl.m], &g_ta.dep3[g_pl.d], &g_ta.dep3[g_pl.d ^ 1u], &g_ta.hist3[g_pl.hist], &g_ta.hist3[g_pl.hist ^ 1u], &g_pl.colour[from], &g_pl.depth[from], &g_pl.any[from], &g_pl.any[to], &g_pl.fog[0], &g_pl.fog[1], &g_pl.fog[2], &g_pl.fog[3], &g_pl.fog[6], &g_pl.fog[7],
                                         g_pl.shows ? &g_fx.seen : &g_pl.fog[0], g_pl.shows ? &g_fx.seen_z : &g_pl.fog[1], &g_pl.fog[5], &g_pl.fog[8u + g_pl.blast], &g_pl.fog[8u + (g_pl.blast ^ 1u)]};
    const bool fog = lean && lean == &g_pp.sh[PP_PLATE]; /* (sf376) */
    for (uint32_t i = 0; i < PL_IMG_N; i++) {
        DkImageView v;
        dkImageViewDefaults(&v, im[i]);
        if (lean && !i) {
            v.format = DkImageFormat_RG16_Uint; /* (sf346) the motion's last bits as they are */
        }
        dkImageDescriptorInitialize((DkImageDescriptor *)cpu + i, &v, false, false);
    }
    volatile float *const u = (volatile float *)(cpu + PL_O_UBO), *const n = (volatile float *)(cpu + PL_O_UBO2);
    const float w = (float)g_pl.w, h = (float)g_pl.h;
    const float a[16] = {w, h, 1.0f / w, 1.0f / h, g_pl.view[0] / w, g_pl.view[1] / h, g_pl.view[2], g_pl.view[3], g_pl.was[0] / w, g_pl.was[1] / h, g_pl.was[2], g_pl.was[3], 1.0f / (float)g_ta.t3w, 1.0f / (float)g_ta.t3h, 1.0f / (float)(nx * PL_TILE), 1.0f / (float)(ny * PL_TILE)};
    const float t[12] = {(float)PL_TILE, 0.0f, 1.0f / w, 1.0f / h, (float)nx, w, h, 1.0f / (float)nx, a[14], a[15], (float)g_o2n_pl_deep * 0.01f, (float)g_o2n_pl_all * 0.01f}; /* notes/menu_blur/console/veil_vsh.glsl; (sf479), (7.32) people_plate_vsh.glsl */
    u[32] = g_pl.cut || !g_pl.there ? 1.0f : 0.0f;
    u[33] = __atomic_load_n(&g_o2n_pp_lit, __ATOMIC_RELAXED) ? 1.0f : 0.0f; /* (sf404) people_plate.glsl's WHAT.y */
    u[34] = (float)__atomic_load_n(&g_o2n_pl_vote, __ATOMIC_RELAXED) * 0.1f; /* (sf410) WHAT.z */
    u[35] = g_o2n_pl_stands && __atomic_load_n(&g_o2n_cam_still, __ATOMIC_RELAXED) ? 1.0f : 0.0f; /* (sf413) WHAT.w: the camera stands: what is behind somebody is where it was */
    if (lean) {
        float half[4];
        ow_plate_half(half, g_pl.w, g_pl.h);
        for (uint32_t i = 0; i < 4u; i++) {
            u[36u + i] = half[i];
        }
        g_o2n_ow_n[OWN_PLATE]++;
    }
    if (fog) {
        u[36] = g_pl.shows ? 1.0f : 0.0f; /* (sf437) people_plate.glsl's HALF.x */
        { /* (sf470), (sf471) HALF.y */
            const uint32_t scan = __atomic_load_n(&g_o2n_pl_scan, __ATOMIC_RELAXED);
            u[37] = __atomic_load_n(&g_o2n_pl_beside, __ATOMIC_RELAXED) ? 1.0f + (float)(scan < 32u ? scan : 32u) : 0.0f;
        }
    }
    g_o2n_plate_n[3] += !g_pl.there;
    g_pl.there = true;
    for (uint32_t i = 0; i < 16u; i++) {
        u[i] = a[i];
        u[16u + i] = g_pl.back[i];
        n[i] = i < 12u ? t[i] : 0.0f;
    }
    const bool side = fog && g_pl_beside;
    dkCmdBufBarrier(cb, side ? DkBarrier_None : DkBarrier_Primitives, side ? DkInvalidateFlags_Descriptors : DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    dkCmdBufBindImageDescriptorSet(cb, gpu, PL_IMG_N);
    dkCmdBufBindSamplerDescriptorSet(cb, gpu + PL_O_SMP, 2);
    dkCmdBufBindRasterizerState(cb, &g_ta.rs);
    dkCmdBufBindColorState(cb, &g_ta.cs);
    dkCmdBufBindColorWriteState(cb, &g_ta.cws);
    dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + PL_O_UBO, 0x100);
    DkImageView vz, vc;
    const DkResHandle any = dkMakeTextureHandle(8, 0); /* the tiles that somebody is in, as pass 1 has marked them */
    const DkResHandle h1[8] = {dkMakeTextureHandle(0, 0), dkMakeTextureHandle(1, 0), dkMakeTextureHandle(2, 0), dkMakeTextureHandle(3, 1), dkMakeTextureHandle(4, 1), dkMakeTextureHandle(5, 1), dkMakeTextureHandle(6, 0), dkMakeTextureHandle(7, 0)};
    const DkImageView *t2[2] = {&vc, &vz};
    g_pl.fogged = fog;
    if (fog) { /* the ground in small, without anybody: what the plate takes where nobody has seen what is behind them */
        const DkResHandle hf[2][6] = {{dkMakeTextureHandle(0, 0), dkMakeTextureHandle(1, 0), dkMakeTextureHandle(3, 1), any, dkMakeTextureHandle(4, 1), dkMakeTextureHandle(2, 0)}, {dkMakeTextureHandle(9, 1), dkMakeTextureHandle(10, 1), dkMakeTextureHandle(17, 1)}};
        const DkResHandle hg[6] = {dkMakeTextureHandle(9, 1), dkMakeTextureHandle(10, 1), dkMakeTextureHandle(11, 1), dkMakeTextureHandle(12, 1), dkMakeTextureHandle(13, 1), dkMakeTextureHandle(14, 1)};
        for (uint32_t i = 0; i < 2u; i++) {
            if (i) { /* (sf479) behind the ground in small, which says where the light has changed; beside the smaller one, which asks nothing of it */
                pl_light(cb, any, gpu + PL_O_UBO2, nx * ny);
            }
            const bool fx = !i && g_pl_fx;
            const DkShader *const pf[2] = {&g_ta.sh[SH_VS], &g_pp.sh[i ? PP_FOG2 : fx ? PP_FOGFX : PP_FOG]};
            dkImageViewDefaults(&vc, &g_pl.fog[2u * i]);
            dkImageViewDefaults(&vz, &g_pl.fog[2u * i + 1u]);
            DkImageView vq, vy, vg, vx; /* (sf378) people in small */
            dkImageViewDefaults(&vx, &g_fa.fx);
            dkImageViewDefaults(&vg, &g_pl.fog[6]);
            dkImageViewDefaults(&vq, &g_pl.fog[4]);
            dkImageViewDefaults(&vy, &g_pl.fog[5]);
            const DkImageView *const t4[6] = {&vc, &vz, &vq, &vy, &vg, &vx};
            dkCmdBufBindRenderTargets(cb, t4, i ? 2u : fx ? 6u : 5u, NULL);
            ta_rect(cb, 0, 0, i ? 16u : nx, i ? 6u : ny);
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pf, 2);
            dkCmdBufBindTextures(cb, DkStage_Fragment, 0, hf[i], i ? 3u : 6u);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
            dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
            sub_mark(cb, 9u + i);
        }
        { /* (7.32) has a blast gone off (people_cover.glsl)? */
            const DkShader *const pc[2] = {&g_ta.sh[SH_VS], &g_pp.sh[PP_COVER]};
            const DkResHandle hc[3] = {dkMakeTextureHandle(12, 0), dkMakeTextureHandle(18, 0), dkMakeTextureHandle(17, 0)};
            const DkImageView *const t1[1] = {&vc};
            dkImageViewDefaults(&vc, &g_pl.fog[8u + (g_pl.blast ^ 1u)]);
            dkCmdBufBindRenderTargets(cb, t1, 1, NULL);
            ta_rect(cb, 0, 0, 1u, 1u);
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pc, 2);
            dkCmdBufBindTextures(cb, DkStage_Fragment, 0, hc, 3);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
            dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        }
        sub_mark(cb, 11u);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 8, hg, 6);
        const DkResHandle hs[2] = {dkMakeTextureHandle(15, 1), dkMakeTextureHandle(16, 0)}; /* (sf437) */
        dkCmdBufBindTextures(cb, DkStage_Fragment, 14, hs, 2);
    }
    dkImageViewDefaults(&vc, &g_pl.colour[to]);
    dkImageViewDefaults(&vz, &g_pl.depth[to]);
    dkCmdBufBindRenderTargets(cb, t2, 2, NULL);
    ta_rect(cb, 0, 0, g_pl.w, g_pl.h);
    dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, gpu + PL_O_UBO2, 0x100);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h1, 8);
    const DkResHandle hv[6] = {any, dkMakeTextureHandle(13, 1), dkMakeTextureHandle(10, 0), dkMakeTextureHandle(12, 0), dkMakeTextureHandle(19, 0), dkMakeTextureHandle(17, 0)}; /* (sf479) and by how much the light on the ground has changed; (7.32) and whether it is another ground */
    dkCmdBufBindTextures(cb, DkStage_Vertex, 0, hv, fog ? 6u : 1u);
    const DkShader *const p[2] = {fog ? &g_pp.sh[PP_PLATE_VS] : &g_pl.sh[PL_VS], lean ? lean : &g_pl.sh[PL_PUT]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, nx * ny * 6u, 1, 0, 0);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    g_pl.cur = to;
    g_pl.blast ^= 1u;
    g_o2n_plate_n[0]++;
    g_o2n_plate_n[1] += ahead ? 1u : 0u;
}

/* (7.32) For the ring of the last pictures (nvn_dk.c): the newest picture without the interface, the world behind people. */
bool o2n_fga_look(uint32_t what, DkImageView *v, uint32_t *w, uint32_t *h)
{
    if (!g_fa.left || (what && !g_pl.have)) {
        return false;
    }
    dkImageViewDefaults(v, what ? &g_pl.colour[g_pl.cur] : &g_fa.clean);
    *w = g_fa.w;
    *h = g_fa.h;
    return true;
}

bool o2n_fga_ready(void)
{
    return g_ta.ready && !g_ta.stuck && fg_prepare() && g_fg.last_ok && fa_prepare(g_ta.o3w, g_ta.o3h);
}

bool o2n_fga_layer(DkImageView *v, uint32_t white)
{
    if (!g_fa.left) {
        return false;
    }
    dkImageViewDefaults(v, white ? &g_fa.white : &g_fa.ui);
    return true;
}

/* The parts of a slice's time, smoothed. The reports: 0 start, 2 the world behind people, 3 marks, 4 cells, 5 even, 1 end; (sf358) a frame's own picture: 6 the targets and the tiles' maps, 7 the whole of somebody, 8 the marks alone, 3 what is hidden. */
static void fa_parts(const volatile uint64_t *t, volatile uint32_t *part, const uint8_t *at, uint32_t n)
{
    for (uint32_t k = 0; k < n; k++) {
        const uint64_t ticks = t[2u * at[k + 1u] + 1u] - t[2u * at[k] + 1u];
        const uint32_t us = ticks < 614400000ull ? (uint32_t)(ticks * 10u / 6144u) : 0u;
        part[k] = part[k] ? (uint32_t)((int32_t)part[k] + ((int32_t)us - (int32_t)part[k]) / 8) : us;
    }
}

/* (sf352) A slice of the job's memory, once the GPU is through with what it held; and what that took. what: what it is for now. False: the GPU does not come through. */
volatile uint32_t g_o2n_fa_calm; /* (sf500) us of a picture ahead of a camera that stands, smoothed */
static bool fa_take(uint8_t what)
{
    const uint32_t s = g_fa.slice;
    const uint8_t *const cpu = (const uint8_t *)dkMemBlockGetCpuAddr(g_fa.data) + s * FA_SLICE;
    if (g_fa.armed[s]) {
        if (dkFenceWait(&g_fa.fence[s], 0) != DkResult_Success) {
            g_o2n_fa_us[3]++;
            if (dkFenceWait(&g_fa.fence[s], 500000000ll) != DkResult_Success) {
                g_fa.stuck = true;
                O2N_ERR("NVN: pictures ahead of time: the GPU does not come through with one; off for this boot");
                return false;
            }
        }
        const volatile uint64_t *const t = (const volatile uint64_t *)(cpu + FA_O_TS);
        const uint64_t ticks = t[3] - t[1];
        const uint32_t us = ticks < 614400000ull ? (uint32_t)(ticks * 10u / 6144u) : 0u; /* 614.4 MHz */
        if (g_fa.held[s] != FA_AHEAD) { /* (one of a camera that stands is not counted: the pacing and the resolution's budget go by what a picture takes as soon as it moves again) */
            if (g_fa.held[s] == FA_STANDS && us && us < 8000u) { /* (sf500) but the size of the view while it stands does go by it */
                g_o2n_fa_calm = g_o2n_fa_calm ? (uint32_t)((int32_t)g_o2n_fa_calm + ((int32_t)us - (int32_t)g_o2n_fa_calm) / 16) : us;
            }
            if (g_fa.held[s] == FA_OWN) {
                g_o2n_late_us = us && us < 8000u ? g_o2n_late_us ? (uint32_t)((int32_t)g_o2n_late_us + ((int32_t)us - (int32_t)g_o2n_late_us) / 16) : us : g_o2n_late_us;
                if (us && us < 8000u) {
                    fa_parts(t, g_o2n_late_part, (const uint8_t[9]){0, 2, 6, 7, 8, 3, 4, 5, 1}, 8); /* (sf357) */
                    fa_parts(t, g_o2n_sub_part, (const uint8_t[9]){0, 9, 10, 11, 2, 12, 13, 14, 6}, 8); /* (sf414) */
                }
            }
            g_fa.held[s] = what;
            g_fa.slice = (s + 1u) % FA_SLICES;
            return true;
        }
        g_o2n_fa_us[0] = us;
        g_o2n_fa_us[1] = us > g_o2n_fa_us[1] ? us : g_o2n_fa_us[1];
        g_o2n_fa_us[2]++;
        if (us && us < 8000u) { /* one that another queue's work was in between says nothing */
            g_o2n_fa_avg = g_o2n_fa_avg ? (uint32_t)((int32_t)g_o2n_fa_avg + ((int32_t)us - (int32_t)g_o2n_fa_avg) / 16) : us;
        }
        static const uint32_t k_at[7] = {2500, 3000, 4000, 6000, 9000, 13000, 17000};
        uint32_t i = 0;
        while (i < 7u && us > k_at[i]) {
            i++;
        }
        g_o2n_fa_t[i]++;
        if (us < 8000u) {
            fa_parts(t, g_o2n_fa_part, (const uint8_t[8]){0, 2, 3, 4, 5, 6, 7, 1}, 7);
        }
    }
    g_fa.held[s] = what;
    g_fa.slice = (s + 1u) % FA_SLICES;
    return true;
}

/* A job's pictures by their descriptors. */
enum { A_MID, A_MARK, A_MOTION, A_DEPTH, A_CELLS, A_EVEN, A_CLEAN, A_OLDER, A_UI, A_WHITE, A_BEHIND, A_BEHIND_Z, A_TILES, A_LANDS, A_COUNT, A_WAY = A_COUNT, A_RAW, A_FX, A_HIST, A_VEL, A_SUMS, A_WHOLE, A_WASM, A_CAME, A_PUT, A_CALM, A_THEN, A_KIND, A_KIND2, A_SHOWN, A_ALL }; /* A_WAY, A_RAW (sf346): the short modules; from A_FX on (sf352): people between two poses */
_Static_assert(A_ALL <= FA_IMG_N && FA_IMG_N * 32u <= FA_O_SMP && FA_O_NUM + 0x200u <= FA_O_CMD, "a job's slice");
#define FA_TEX(i, smp) dkMakeTextureHandle(i, smp)
enum { PI_WHO, PI_LANDS_PUT /* (7.32) in a made picture while the camera stands: some; PI_CHANGE: goes */, PI_LANDS, PI_DEPTH, PI_BEFORE, PI_CLEAN, PI_OLDER, PI_BEHIND, PI_FX, PI_HISTORY, PI_MOTION, PI_UI, PI_THROUGH, PI_MID, PI_TILES, PI_RAW, PI_CELLS, PI_FOG, PI_FOG_Z, PI_FOG2, PI_FOG2_Z, PI_CROWD, PI_CROWD_Z, PI_BEHIND_Z, PI_CHANGE, PI_FADED, PI_LIGHT, PI_SHOWN, PI_BLAST, PI_RIMS, PI_NEXT, PI_NEXT_Z, PI_NEXT_LIT, PI_TONE, PI_EXPO, PI_CLOUDS, PI_N };
#define PP_O_SMP 0x800u /* (7.32) behind the numbers: a texture more than there was room for before them */
#define PP_O_WAY 0xC00u  /* people_vsh.glsl's (until 7.31 at 0x400: there are more pictures than thirty-two) */
#define PP_O_RIMS 0xD00u /* (7.32) rims.glsl's */
#define PP_RIMS_W 64u    /* people_rims.glsl's picture */
#define PP_RIMS_H 36u
#define PP_O_OURS 0x500u /* the pixel shaders' */
#define PP_O_NUM 0x600u  /* late_vsh.glsl's, twice */
#define PP_O_WHOSE 0x900u /* (7.32) people_world.glsl's: whose shadows go along */
#define PP_O_NEXT 0xB00u /* (7.32) people_next.glsl's */
#define PP_O_SETS 0x1000u
#define PP_SETS 224u /* (7.32) the next list and what is left of the last one */
#define PP_SLICE 0x10000u
_Static_assert(PI_N * 32u <= PP_O_OURS && PP_O_NEXT + 0x100u <= PP_O_WAY && PP_O_WAY + 0x100u <= PP_O_RIMS && PP_O_RIMS + 0x100u <= PP_O_SETS && PP_O_NUM + 0x200u <= PP_O_SMP && PP_O_SMP + 4u * 32u <= PP_O_WHOSE && PP_O_WHOSE + 0x200u <= PP_O_NEXT && PP_O_NEXT + 0x100u <= PP_O_SETS && PP_O_SETS + PP_SETS * 256u <= PP_SLICE, "a slice of people's");

void o2n_taau3_set_people(uint32_t mode)
{
    g_pp_set = mode;
}

bool o2n_people_ready(void)
{
    return g_pp.have && !g_fa.stuck;
}

static bool pp_prepare(uint32_t w, uint32_t h)
{
    if (g_pp.tried) {
        return g_pp.have && g_fa.w == w && g_fa.h == h;
    }
    if (!g_pp_set || ta_free_mib() < FG_MIN_FREE_MIB + 20u) {
        return false;
    }
    g_pp.tried = true;
    const uint32_t p1 = ta4_targets_written(taau3p1m_fsh_dksh);
#define PP_MOD(n, t) {n##_dksh, n##_dksh_size, #n ".dksh", t}
    const OwnMod mods[PP_MODS] = {PP_MOD(people_vsh, ta4_targets_written(people_vsh_dksh)), PP_MOD(people_who_fsh, 1), PP_MOD(people_made_fsh, 1), PP_MOD(people_world_fsh, 1), PP_MOD(people_over_fsh, 1), PP_MOD(people_ui_fsh, 1),
                                  PP_MOD(fgad_mark_fsh, ta4_targets_written(fgad_mark_fsh_dksh)), PP_MOD(fgad_cells1_fsh, 1), PP_MOD(fgad_cells2_fsh, 1), PP_MOD(fad1m_fsh, p1), PP_MOD(fad1p_fsh, p1), PP_MOD(fad1mf_fsh, p1), PP_MOD(fad1pf_fsh, p1), PP_MOD(people_plate_fsh, 2),
                                  PP_MOD(fgld_mark_fsh, 1), PP_MOD(fgld_cells1_fsh, 1), PP_MOD(fgld_cells2_fsh, 1), PP_MOD(fald1m_fsh, p1), PP_MOD(fald1p_fsh, p1), PP_MOD(people_tiles_fsh, 1), PP_MOD(people_who0_fsh, 1), PP_MOD(people_who2_fsh, 1), PP_MOD(people_who3_fsh, 1),
                                  PP_MOD(people_fog_fsh, 5), PP_MOD(people_fog2_fsh, 2), PP_MOD(people_edge_fsh, 1), PP_MOD(people_light_fsh, 1), PP_MOD(people_out_fsh, 1), PP_MOD(people_who4_fsh, 1), PP_MOD(people_made4_fsh, 1), PP_MOD(people_fogfx_fsh, 6), PP_MOD(people_world_vsh, ta4_targets_written(people_world_vsh_dksh)),
                                  PP_MOD(people_plate_vsh, ta4_targets_written(people_plate_vsh_dksh)), PP_MOD(people_light_vsh, ta4_targets_written(people_light_vsh_dksh)), PP_MOD(people_over2_fsh, 1), PP_MOD(people_ui2_fsh, 1), PP_MOD(fald1mf_fsh, p1), PP_MOD(fald1pf_fsh, p1), PP_MOD(people_pull_vsh, ta4_targets_written(people_pull_vsh_dksh)), PP_MOD(people_pull_fsh, 1), PP_MOD(people_cover_fsh, 1), PP_MOD(people_stand_fsh, 2), PP_MOD(people_next_fsh, 1), PP_MOD(people_next_vsh, ta4_targets_written(people_next_vsh_dksh)), PP_MOD(people_calm1_fsh, 2), PP_MOD(people_calm2_fsh, 3), PP_MOD(people_still_fsh, 1), PP_MOD(people_rims_fsh, 1)};
#undef PP_MOD
    DkImageLayoutMaker lm;
    DkImageLayout lw, lz, ll;
    dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
    lm.flags = DkImageFlags_UsageRender | DkImageFlags_UsageLoadStore;
    lm.format = DkImageFormat_R8_Unorm;
    lm.dimensions[0] = (w + PL_TILE - 1u) / PL_TILE;
    lm.dimensions[1] = (h + PL_TILE - 1u) / PL_TILE;
    dkImageLayoutInitialize(&ll, &lm);
    lm.flags = DkImageFlags_UsageRender | DkImageFlags_HwCompression; /* both are wiped whole every time: compressed that costs next to nothing */
    lm.format = DkImageFormat_ZF32;
    lm.dimensions[0] = w;
    lm.dimensions[1] = h;
    dkImageLayoutInitialize(&lz, &lm);
    lm.format = DkImageFormat_RGBA16_Unorm;
    dkImageLayoutInitialize(&lw, &lm);
    if (!own_load("people drawn once more", mods, PP_MODS, &g_pp.code, g_pp.sh, g_pp.file)) {
        O2N_ERR("NVN: people drawn once more are not set up");
        return false;
    }
    const bool four = !(w & 1u) && !(h & 1u); /* (sf417) half the size, four samples a pixel; the same memory read as the picture of the output's size that it is */
    DkImageLayout l4;
    if (four) {
        lm.type = DkImageType_2DMS;
        lm.msMode = DkMsMode_4x;
        lm.dimensions[0] = w / 2u;
        lm.dimensions[1] = h / 2u;
        dkImageLayoutInitialize(&l4, &lm);
        lm.format = DkImageFormat_ZF32;
        dkImageLayoutInitialize(&lz, &lm);
    }
    const uint32_t first = four && dkImageLayoutGetSize(&l4) > dkImageLayoutGetSize(&lw) ? (uint32_t)dkImageLayoutGetSize(&l4) : (uint32_t)dkImageLayoutGetSize(&lw);
    const uint32_t e0 = o2n_nvn_dk_errors(), z = ta_align(first, dkImageLayoutGetAlignment(&lz)), l = ta_align(z + (uint32_t)dkImageLayoutGetSize(&lz), dkImageLayoutGetAlignment(&ll));
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(FA_SLICES * PP_SLICE, DK_MEMBLOCK_ALIGNMENT));
    g_pp.data = o2n_nvn_memblock(&mm);
    const uint32_t one = ta_align((uint32_t)dkImageLayoutGetSize(&ll), dkImageLayoutGetAlignment(&ll)); /* (7.32) three of them */
    DkImageLayout lr; /* (7.32) */
    dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
    lm.flags = DkImageFlags_UsageRender;
    lm.format = DkImageFormat_RGBA16_Float;
    lm.dimensions[0] = PP_RIMS_W;
    lm.dimensions[1] = PP_RIMS_H;
    dkImageLayoutInitialize(&lr, &lm);
    const uint32_t rims = ta_align(l + 3u * one, dkImageLayoutGetAlignment(&lr));
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(rims + (uint32_t)dkImageLayoutGetSize(&lr), DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_pp.tmem = g_pp.data ? o2n_nvn_memblock(&mm) : NULL;
    if (!g_pp.tmem) {
        O2N_ERR("NVN: people drawn once more: no memory");
        return false;
    }
    dkImageInitialize(&g_pp.who, &lw, g_pp.tmem, 0); /* as others read it; first: the memory is of the kind it is told last, the one drawn into */
    if (four) {
        dkImageInitialize(&g_pp.who4, &l4, g_pp.tmem, 0);
        static const DkSampleLocation k_at[4] = {{0.25f, 0.25f}, {0.75f, 0.25f}, {0.25f, 0.75f}, {0.75f, 0.75f}}; /* the four pixels' middles, as the card lays its samples down */
        dkMultisampleStateDefaults(&g_pp.four_ms);
        g_pp.four_ms.mode = g_pp.four_ms.rasterizerMode = DkMsMode_4x;
        dkMultisampleStateSetLocations(&g_pp.four_ms, k_at, 4);
    }
    g_pp.four = four;
    dkImageInitialize(&g_pp.depth, &lz, g_pp.tmem, z);
    dkImageInitialize(&g_pp.lands, &ll, g_pp.tmem, l);
    dkImageInitialize(&g_pp.some, &ll, g_pp.tmem, l + one);
    dkImageInitialize(&g_pp.goes, &ll, g_pp.tmem, l + 2u * one);
    dkImageInitialize(&g_pp.rims, &lr, g_pp.tmem, rims);
    memset(dkMemBlockGetCpuAddr(g_pp.data), 0, FA_SLICES * PP_SLICE);
    for (uint32_t s = 0; s < FA_SLICES; s++) {
        DkSamplerDescriptor *const d = (DkSamplerDescriptor *)((uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE + PP_O_SMP);
        DkSampler smp;
        dkSamplerDefaults(&smp);
        smp.minFilter = smp.magFilter = DkFilter_Nearest;
        smp.wrapMode[0] = smp.wrapMode[1] = smp.wrapMode[2] = DkWrapMode_ClampToEdge;
        dkSamplerDescriptorInitialize(&d[0], &smp);
        smp.minFilter = smp.magFilter = DkFilter_Linear;
        dkSamplerDescriptorInitialize(&d[1], &smp);
        smp.reductionMode = DkSamplerReduction_Max;
        dkSamplerDescriptorInitialize(&d[2], &smp);
        smp.reductionMode = DkSamplerReduction_WeightedAverage;
        smp.wrapMode[0] = smp.wrapMode[1] = DkWrapMode_MirroredRepeat; /* (sf368c) somebody who came in over the edge */
        dkSamplerDescriptorInitialize(&d[3], &smp);
    }
    if (o2n_nvn_dk_errors() != e0) {
        O2N_ERR("NVN: people drawn once more: deko3d refused something");
        return false;
    }
    g_pp.have = true;
    O2N_INFO("NVN: people drawn once more are set up: %ux%u, %u KiB", w, h, (l + (uint32_t)dkImageLayoutGetSize(&ll)) >> 10);
    return true;
}

/* Everything the passes read, by slice s of the job's. to: the made picture's clip space from the newest one's; own, body: as fa_record's. */
static void pp_bind(DkCmdBuf cb, DkGpuAddr gpu)
{
    dkCmdBufBindImageDescriptorSet(cb, gpu, PI_N);
    dkCmdBufBindSamplerDescriptorSet(cb, gpu + PP_O_SMP, 4);
    dkCmdBufBarrier(cb, DkBarrier_None, DkInvalidateFlags_Descriptors);
    dkCmdBufBindRasterizerState(cb, &g_ta.rs);
    dkCmdBufBindColorState(cb, &g_ta.cs);
    dkCmdBufBindColorWriteState(cb, &g_ta.cws);
    dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + PP_O_OURS, 0x100u); /* late_fx.glsl's block begins as this one */
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 2, gpu + PP_O_OURS, 0x100u);
}

volatile uint32_t g_o2n_pp_inside = 50u; /* (sf484) people_fsh.glsl, INSIDE: so much farther in their colour is taken where their outline runs in the picture it comes from; hundredths of an output pixel */
static struct {
    bool on;
    O2nNext n;
} g_next; /* (7.32) */
volatile uint32_t g_o2n_pp_next = 1u; /* a test's switch: 0: the sides as until 7.31 */
void o2n_fga_next(const O2nNext *n)
{
    g_next.on = n != NULL;
    if (n) {
        g_next.n = *n;
    }
}

extern volatile uint32_t g_o2n_pp_calm;
/* (7.32) What the game lays over its whole picture, by the place on the screen (notes/framegen/people/rims.glsl): its numbers, and for a made picture what they come to, in a small picture of 64 x 36. */
volatile uint32_t g_o2n_rims_side = 3u; /* a test's switch: 2: people_next.glsl foretells the light as before */
volatile uint32_t g_o2n_rims_made;      /* made pictures with any of it */
extern volatile float g_o2n_blur;       /* port_menu.c: how much of a frame's way the game smears its pictures by */
static void pp_rims_fill(uint32_t s)
{
    volatile float *const r = (volatile float *)((uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE + PP_O_RIMS);
    const O2nRims *const g = &g_o2n_rims;
    const float v[28] = {g->hour ? 2.0f : g->k > 0.0f ? 1.0f : 0.0f, (float)__atomic_load_n(&g_o2n_rims_side, __ATOMIC_RELAXED), g->grad ? 1.0f : 0.0f, g->k, g->dark, g->q, g->sharp, g->scale, g->cloud[0], g->cloud[1], g->cloud[2], g->scroll,
                         g->left[0], g->left[1], g->left[2], 0.0f, g->across[0], g->across[1], g->across[2], 0.0f, g->down[0], g->down[1], g->down[2], 0.0f, g->glow[0], g->glow[1], g->glow[2], 0.0f};
    for (uint32_t i = 0; i < 28u; i++) {
        r[i] = v[i];
    }
}
static void pp_rims(DkCmdBuf cb, DkGpuAddr gpu) /* behind pp_begin; a made picture's */
{
    const O2nRims *const g = &g_o2n_rims;
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 4, gpu + PP_O_RIMS, 0x100u);
    if (!(g->k > 0.0f || g->hour)) {
        g_o2n_rims_made += g->grad;
        return;
    }
    DkImageView v;
    dkImageViewDefaults(&v, &g_pp.rims);
    const DkImageView *const t[1] = {&v};
    const DkShader *const p[2] = {&g_ta.sh[SH_VS], &g_pp.sh[PP_RIMS]};
    const DkResHandle clouds = FA_TEX(PI_CLOUDS, 1);
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, PP_RIMS_W, PP_RIMS_H);
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &clouds, 1);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    g_o2n_rims_made++;
}

static DkGpuAddr pp_begin(DkCmdBuf cb, uint32_t s, const float to[16], float own, float body, const O2nPeople *who)
{
    o2n_people_at(g_fa.past || who->next ? own : 0.0f, body); /* (sf460) */
    o2n_people_next(who->next); /* (7.32) */
    uint8_t *const cpu = (uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE;
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(g_pp.data) + s * PP_SLICE;
    const uint32_t k = g_pl.due ? g_pl.cur ^ 1u : g_pl.cur, nx = (g_fa.w + PL_TILE - 1u) / PL_TILE, ny = (g_fa.h + PL_TILE - 1u) / PL_TILE; /* where pl_record leaves it */
    const DkImage *const im[PI_N] = {&g_pp.who, &g_pp.lands, &g_pp.lands, &g_ta.dep3[g_fa.d], &g_ta.dep3[g_fa.d ^ 1u], &g_fa.clean, &g_ta.hist3[g_fa.older], &g_pl.colour[k], &g_fa.fx, &g_ta.hist3[g_fa.older ^ 1u], &g_ta.m3[g_fa.m], &g_fa.ui, &g_fa.white, &g_fg.mid[0], &g_pl.any[k], &g_ta.dep3[g_fa.d], &g_fg.mid[1], &g_pl.fog[0], &g_pl.fog[1], &g_pl.fog[2], &g_pl.fog[3], &g_pl.fog[4], &g_pl.fog[5], &g_pl.depth[k], &g_pl.fog[6], g_pp.faded ? &g_fx.mark : &g_ta.dep3[g_fa.d], &g_pl.fog[7], &g_fa.clean, &g_pl.fog[8u + (g_pl.due ? g_pl.blast ^ 1u : g_pl.blast)], &g_pp.rims, &g_pp.who, &g_pp.who, &g_pp.who, &g_pp.who, &g_pp.who, &g_pp.who};
    for (uint32_t i = 0; i < PI_N; i++) {
        DkImageView v;
        dkImageViewDefaults(&v, !g_pp.still ? im[i] : i == PI_LANDS_PUT ? &g_pp.some : i == PI_CHANGE ? &g_pp.goes : im[i]);
        if (i == PI_SHOWN && g_ux.have) { /* (7.32) */
            dkImageViewDefaults(&v, &g_ux.known[g_ux.cur]);
        } else if (i == PI_CLEAN || i == PI_SHOWN) {
            v.format = g_fa.fmt;
        } else if (i >= PI_NEXT) { /* (7.32) */
            v = i == PI_CLOUDS ? g_o2n_rims.hour && g_o2n_rims.hazed ? g_o2n_rims.clouds : v : !g_next.on ? v : i == PI_NEXT ? g_next.n.colour : i == PI_NEXT_Z ? g_next.n.depth : i == PI_NEXT_LIT ? g_next.n.lit : i == PI_TONE && g_next.n.by[3] > 0.0f ? g_next.n.tone : i == PI_EXPO && g_next.n.by[3] > 1.5f ? g_next.n.expo : v;
        } else if (i == PI_RAW) {
            v.format = DkImageFormat_R16_Uint; /* the depth as whole numbers */
        } else if (i == PI_CELLS) {
            v.format = DkImageFormat_RG16_Float; /* as fa_record has them */
        }
        dkImageDescriptorInitialize((DkImageDescriptor *)cpu + i, &v, i == PI_LANDS_PUT && !g_pp.still, false);
    }
    const float ow = (float)g_fa.w, oh = (float)g_fa.h, past = g_fa.past ? 1.0f : 0.0f;
    volatile float *const w = (volatile float *)(cpu + PP_O_WAY), *const u = (volatile float *)(cpu + PP_O_OURS), *const n = (volatile float *)(cpu + PP_O_NUM);
    for (uint32_t i = 0; i < 16u; i++) {
        w[i] = who->next ? who->to[i] : to[i];
        w[16u + i] = who->next ? who->on[i] : g_fa.past ? g_fa.on[i] : i % 5u ? 0.0f : 1.0f;
    }
    for (uint32_t i = 0; i < 4u; i++) {
        w[32u + i] = who->jit[i];
    }
    w[36] = who->next ? own : own * past;
    w[37] = who->near_;
    { /* (sf469) people_arc_vsh.glsl's */
        float jit[4] = {0.0f, 0.0f, 0.0f, 0.0f}, step[2] = {0.0f, 0.0f};
        const float *clip = NULL;
        const bool ere = o2n_people_ere(jit, step, &clip) && (who->next ? g_fa.past : g_fa.past2);
        w[38] = 1.0f / clip[0];
        w[39] = 1.0f / clip[5];
        for (uint32_t i = 0; i < 16u; i++) {
            w[40u + i] = !ere ? 0.0f : !who->next ? g_fa.ere[i] /* (7.32) the last picture's clip space by way of this one's to the next frame's */
                         : g_fa.on[i & ~3u] * who->on[i & 3u] + g_fa.on[(i & ~3u) + 1u] * who->on[4u + (i & 3u)] + g_fa.on[(i & ~3u) + 2u] * who->on[8u + (i & 3u)] + g_fa.on[(i & ~3u) + 3u] * who->on[12u + (i & 3u)];
        }
        for (uint32_t i = 0; i < 4u; i++) {
            w[56u + i] = jit[i];
        }
        w[60] = step[0];
        w[61] = ere ? step[1] : 0.0f; /* no share, no bend */
        w[62] = who->next ? 1.0f : 0.0f; /* STEP.z */
        w[63] = 0.0f;
    }
    const float a[24] = {ow, oh, 1.0f / ow, 1.0f / oh, g_fa.view[0], g_fa.view[1], 1.0f / g_fa.view[0], 1.0f / g_fa.view[1], 1.0f / (float)g_ta.t3w, 1.0f / (float)g_ta.t3h, g_fa.view[2], g_fa.view[3], g_pl.was[0], g_pl.was[1], g_pl.was[2], g_pl.was[3], who->near_, past, 0.0f, 0.0f,
                         1.0f / (float)(nx * PL_TILE), 1.0f / (float)(ny * PL_TILE), -own, 0.0f};
    for (uint32_t i = 0; i < 24u; i++) {
        u[i] = a[i];
    }
    if (g_pp.still) { /* (7.32) NEAR_.z: so far and farther from where he was: he goes (as in the frame's own picture, by how much of the way this one has him on); NEAR_.w: somebody fades */
        u[18] = (float)g_o2n_pp_calm * 0.1f * (own < 0.0f && own > -1.0f ? 1.0f + own : 1.0f);
        u[19] = g_pp.faded ? 1.0f : 0.0f;
    }
    u[32] = g_pp.four ? 1.0f : 0.0f; /* (sf417) FOUR_.x */
    u[33] = (float)g_o2n_pp_inside * 0.01f; /* (sf484) FOUR_.y */
    u[34] = o2n_people_pale() ? 249.0f : 125.0f; /* (sf487) FOUR_.z */
    u[35] = ux_share(); /* (7.32) FOUR_.w */
    for (uint32_t i = 0; i < 24u; i++) { /* (sf519) PULL0_ to PULL5_ */
        u[36u + i] = g_pull.on ? (i < 12u ? g_pull.px[i] : g_pull.ndc[i - 12u]) : i == 2u ? ow : i == 3u ? oh : i >= 12u && i < 16u ? 1.0f : 0.0f;
    }
    if (!g_pull.on) { /* (7.32) PULL5_.w: of whoever comes in from the side the next frame has what he is made of: his place is all that is asked for */
        u[59] = g_next.on && who->next && __atomic_load_n(&g_o2n_pp_next, __ATOMIC_RELAXED) ? 1.0f : 0.0f;
    }
    const float num[12] = {(float)PL_TILE, 0.0f, 1.0f / ow, 1.0f / oh, (float)nx, ow, oh, 1.0f / (float)nx, 1.0f / (float)nx, 1.0f / (float)ny, 0.15f, 0.0f}; /* notes/framegen/ahead/late_vsh.glsl */
    for (uint32_t i = 0; i < 12u; i++) {
        n[i] = num[i];
        n[64u + i] = i == 1u ? 1.0f : num[i]; /* where the light has changed, too */
    }
    pp_rims_fill(s); /* (7.32) */
    pp_bind(cb, gpu);
    (void)body;
    return gpu;
}

/* Who is where: every pixel's place in the pictures there are, the nearest of them all. */
static void pp_who(DkCmdBuf cb, uint32_t s, DkGpuAddr gpu, float body, bool made, uint32_t layers, bool beside) /* beside: (sf418) the world comes next, and asks nothing of the tiles */
{
    DkImageView vw, vz, vl;
    dkImageViewDefaults(&vw, g_pp.four ? &g_pp.who4 : &g_pp.who);
    dkImageViewDefaults(&vz, &g_pp.depth);
    dkImageViewDefaults(&vl, &g_pp.lands);
    const DkImageView *t[1] = {&vw};
    dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image | DkInvalidateFlags_Shader | (layers & 1u ? 0u : DkInvalidateFlags_Zcull)); /* the vertices the game's list has left */
    dkCmdBufBindRenderTargets(cb, t, 1, &vz);
    ta_rect(cb, 0, 0, g_pp.four ? g_fa.w / 2u : g_fa.w, g_pp.four ? g_fa.h / 2u : g_fa.h);
    if (g_pp.four) {
        dkCmdBufBindMultisampleState(cb, &g_pp.four_ms);
    }
    if (layers & 1u) { /* (sf481) whoever fades goes over the first layer's: who is there already counts as somebody beside him */
        dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    if (layers & 1u) { /* (sf388) whoever fades goes out behind the others, and those who are nearer than he is hide him: their depth stays */
        dkCmdBufClearDepthStencil(cb, true, 0.0f, 0, 0);
    }
    DkDepthStencilState ds = g_ta.ds;
    ds.depthTestEnable = 1;
    ds.depthWriteEnable = 1;
    ds.depthCompareOp = DkCompareOp_Greater;
    dkCmdBufBindDepthStencilState(cb, &ds);
    const uint32_t pick = g_o2n_pp_pick;
    const DkShader *const p[2] = {&g_pp.sh[made && g_pull.on ? PP_PULL_VS : PP_VS], &g_pp.sh[g_pp.four ? made ? PP_WHO4_MADE : PP_WHO4 : made ? PP_WHO_MADE : pick && pick <= 3u ? PP_WHO_T0 + pick - 1u : PP_WHO]};
    const DkResHandle h[4] = {FA_TEX(PI_DEPTH, 0), FA_TEX(PI_BEFORE, 0), FA_TEX(PI_MID, 0), FA_TEX(PI_RAW, 0)}, put = dkMakeImageHandle(PI_LANDS_PUT);
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    const DkResHandle crowd[4] = {FA_TEX(PI_CROWD, 1), FA_TEX(PI_CROWD_Z, 1), made ? FA_TEX(PI_CELLS, 0) : FA_TEX(PI_BLAST, 0), FA_TEX(PI_BEHIND_Z, 0)}; /* (7.32) whether a blast has gone off; (sf378); (sf387) and what the made picture shows of the world */
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h, 4);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 4, crowd, 4u);
    if (!made) {
        const DkResHandle calm[2] = {FA_TEX(PI_MOTION, 0), FA_TEX(PI_FADED, 0)}; /* (sf401), (sf407) */
        dkCmdBufBindTextures(cb, DkStage_Fragment, 8, calm, 2);
    } else {
        const DkResHandle motion = FA_TEX(PI_MOTION, 0); /* (sf481) */
        dkCmdBufBindTextures(cb, DkStage_Fragment, 8, &motion, 1);
    }
    dkCmdBufBindImages(cb, DkStage_Fragment, 0, &put, 1);
    dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, gpu + PP_O_WAY, 0x100u);
    if (made && g_pull.on) {
        dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 2, gpu + PP_O_OURS, 0x100u); /* (sf519) */
    }
    o2n_people_send(cb, (volatile uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE + PP_O_SETS, gpu + PP_O_SETS, body, layers);
    if (g_pp.four) {
        DkMultisampleState one;
        dkMultisampleStateDefaults(&one);
        dkCmdBufBindMultisampleState(cb, &one);
    }
    dkCmdBufBindRasterizerState(cb, &g_ta.rs);
    dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
    /* (sf382) The tiles they are in, read off what was drawn (people_tiles.glsl). "Who" named them itself: a shader that writes beside its targets gets no depth test before it runs. */
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    if (made && g_pp.still && (layers & 1u)) { /* (7.32) people_calm.glsl */
        DkImageView v2[4];
        dkImageViewDefaults(&v2[0], &g_pp.some);
        dkImageViewDefaults(&v2[1], &g_pp.goes);
        dkImageViewDefaults(&v2[2], &g_fa.kind[0]);
        dkImageViewDefaults(&v2[3], &g_fa.kind[1]);
        const DkImageView *const t1[2] = {&v2[0], &v2[1]}, *const t2[3] = {&vl, &v2[2], &v2[3]};
        const DkResHandle h1[3] = {FA_TEX(PI_TILES, 0), FA_TEX(PI_WHO, 2), FA_TEX(PI_FADED, 0)}, h2[2] = {FA_TEX(PI_LANDS_PUT, 0), FA_TEX(PI_CHANGE, 0)};
        const DkShader *pc[2] = {&g_ta.sh[SH_VS], &g_pp.sh[PP_CALM1]};
        dkCmdBufBindRenderTargets(cb, t1, 2, NULL);
        ta_rect(cb, 0, 0, (g_fa.w + PL_TILE - 1u) / PL_TILE, (g_fa.h + PL_TILE - 1u) / PL_TILE);
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pc, 2);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h1, 3);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        dkCmdBufBindRenderTargets(cb, t2, 3, NULL);
        pc[1] = &g_pp.sh[PP_CALM2];
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pc, 2);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h2, 2);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image); /* the next vertices ask which tiles */
        return;
    }
    t[0] = &vl;
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, (g_fa.w + PL_TILE - 1u) / PL_TILE, (g_fa.h + PL_TILE - 1u) / PL_TILE);
    const DkShader *const pt[2] = {&g_ta.sh[SH_VS], &g_pp.sh[PP_TILES]};
    const DkResHandle ht[2] = {FA_TEX(PI_TILES, 0), FA_TEX(PI_WHO, 0)};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pt, 2);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, ht, 2);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    if (!beside) {
        dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image); /* the next vertices ask which tiles they are in */
    }
}

/* Colours alone go into a picture: its alpha is the interface's (it keeps masks there). */
static void pp_colours(DkCmdBuf cb, bool alone)
{
    DkColorWriteState w = g_ta.cws;
    w.masks = alone ? (w.masks & ~0xFu) | DkColorMask_R | DkColorMask_G | DkColorMask_B : w.masks;
    dkCmdBufBindColorWriteState(cb, &w);
}

/* Over the world, in the tiles they are in. */
volatile uint32_t g_o2n_pp_none; /* a test's switch: 1: nobody: the world as it is remembered behind them */
static void pp_over(DkCmdBuf cb, DkGpuAddr gpu, const DkImageView *to, bool made, bool second)
{
    if (__atomic_load_n(&g_o2n_pp_none, __ATOMIC_RELAXED)) {
        return;
    }
    const DkImageView *const t[1] = {to};
    const DkShader *const p[2] = {&g_fa.sh[FA_TILES], &g_pp.sh[made ? second ? PP_OVER2_UI : PP_OVER_UI : second ? PP_OVER2 : PP_OVER]};
    const DkResHandle hv[2] = {FA_TEX(PI_LANDS, 0), FA_TEX(PI_FX, 2)}, h[5] = {FA_TEX(PI_WHO, 0), FA_TEX(PI_CLEAN, g_o2n_fa_mirror ? 3 : 1), FA_TEX(PI_OLDER, g_o2n_fa_mirror ? 3 : 1), FA_TEX(PI_UI, 0), FA_TEX(PI_THROUGH, 0)}, behind = FA_TEX(PI_BEHIND, 1);
    DkColorState c = g_ta.cs;
    c.blendEnableMask = 1u;
    DkBlendState b;
    dkBlendStateDefaults(&b);
    b.srcColorBlendFactor = DkBlendFactor_One; /* (the shader has it times how much of them there is) */
    b.dstColorBlendFactor = DkBlendFactor_InvSrcAlpha;
    b.srcAlphaBlendFactor = DkBlendFactor_Zero;
    b.dstAlphaBlendFactor = DkBlendFactor_One;
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, g_fa.w, g_fa.h);
    dkCmdBufBindColorState(cb, &c);
    dkCmdBufBindBlendStates(cb, 0, &b, 1);
    pp_colours(cb, true);
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    dkCmdBufBindTextures(cb, DkStage_Vertex, 1, hv, 2);
    dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, gpu + PP_O_NUM, 0x100u);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h, made ? 5u : 3u);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 5, &behind, 1);
    const DkResHandle between = FA_TEX(PI_WHO, 1); /* (sf420) */
    dkCmdBufBindTextures(cb, DkStage_Fragment, 6, &between, 1);
    if (made) { /* (sf528) */
        const DkResHandle shown = FA_TEX(PI_SHOWN, 0);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 7, &shown, 1);
        const DkResHandle rims = FA_TEX(PI_RIMS, 1); /* (7.32) */
        dkCmdBufBindTextures(cb, DkStage_Fragment, 20, &rims, 1);
    }
    dkCmdBufDraw(cb, DkPrimitive_Triangles, ((g_fa.w + PL_TILE - 1u) / PL_TILE) * ((g_fa.h + PL_TILE - 1u) / PL_TILE) * 6u, 1, 0, 0);
    dkCmdBufBindColorState(cb, &g_ta.cs);
    pp_colours(cb, false);
}

/* (sf377) A camera that turns brings ground into the made picture that nobody has seen: a strip at its side, or at two. It is the ground there in small (people_edge.glsl). to: the newest picture's clip space to the made one's. */
volatile uint32_t g_o2n_pp_edge = 1u; /* a test's switch: 0: the picture mirrored in its edge; 2: strips for what is eight metres away and more alone */
volatile uint32_t g_o2n_pp_edge_n[2]; /* strips drawn; their pixels, of the last picture with any */
/* reach: for the far wall and what is eight metres away, for what is two metres away, for what is one: output pixels in from the left, the top, the right, the bottom. false: another place altogether. */
static bool pp_reach(const float to[16], float reach[3][4])
{
    /* Where the newest picture's own sides come to lie: those of the far wall and of what is eight metres away; (sf409) of what is two metres away, and one. */
    static const float far_off[4] = {0.0f, 0.0125f, 0.05f, 0.1f};
    float sides[3][4] = {{-1.0f, -1.0f, 1.0f, 1.0f}, {-1.0f, -1.0f, 1.0f, 1.0f}, {-1.0f, -1.0f, 1.0f, 1.0f}}; /* left, low, right, high */
    for (uint32_t i = 0; i < 16u; i++) {
        const float x = i & 1u ? 1.0f : -1.0f, y = i & 2u ? 1.0f : -1.0f, z = far_off[i >> 2];
        float *const side = sides[i < 8u ? 0 : (i >> 2) - 1u];
        const float w = to[3] * x + to[7] * y + to[11] * z + to[15];
        if (!(w > 0.2f)) {
            if (i >= 8u) {
                continue;
            }
            return false; /* another place altogether */
        }
        const float px = (to[0] * x + to[4] * y + to[8] * z + to[12]) / w, py = (to[1] * x + to[5] * y + to[9] * z + to[13]) / w;
        float *const h = &side[i & 1u ? 2 : 0], *const v = &side[i & 2u ? 3 : 1];
        *h = i & 1u ? (px < *h ? px : *h) : (px > *h ? px : *h);
        *v = i & 2u ? (py < *v ? py : *v) : (py > *v ? py : *v);
    }
    const float W = (float)g_fa.w, H = (float)g_fa.h;
    for (uint32_t k = 0; k < 3u; k++) {
        const float *const side = sides[k];
        reach[k][0] = (side[0] + 1.0f) * 0.5f * W;
        reach[k][1] = (1.0f - side[3]) * 0.5f * H;
        reach[k][2] = (1.0f - side[2]) * 0.5f * W;
        reach[k][3] = (side[1] + 1.0f) * 0.5f * H;
    }
    return true;
}

/* (sf519) Which sides of the picture that is made with `to` give way, and how far: by where the newest picture's corners come to lie, along a side as a straight line from the one to the other (a camera that turns to the side: all of that side alike, above and below a wedge that begins in the middle). The last pixel shows the last
 * one the newest picture has, and up to two to spare. Of what is far away; of what is two metres away as well where that comes in on the same side (a camera that goes back). Nothing here jumps: a camera that hardly moves has a rim that hardly gives way. */
static bool pp_pull(const float to[16])
{
    static const float far_off[3] = {0.0f, 0.0125f, 0.05f}; /* pp_reach's */
    const float W = (float)g_fa.w, H = (float)g_fa.h;
    float come[4][2]; /* the corners, low left, low right, high left, high right: how far each has come in from its own two sides; less than nothing: gone out */
    g_pull.on = false;
    if (!__atomic_load_n(&g_o2n_pp_pull, __ATOMIC_RELAXED)) {
        return false;
    }
    for (uint32_t c = 0; c < 4u; c++) {
        const float x = c & 1u ? 1.0f : -1.0f, y = c & 2u ? 1.0f : -1.0f;
        float there[2] = {-1e9f, -1e9f}, near_[2] = {-1e9f, -1e9f};
        for (uint32_t k = 0; k < 3u; k++) {
            const float z = far_off[k], w = to[3] * x + to[7] * y + to[11] * z + to[15];
            if (!(w > 0.2f)) {
                if (k == 2u) {
                    break;
                }
                return false; /* another place altogether */
            }
            const float d[2] = {(1.0f - x * (to[0] * x + to[4] * y + to[8] * z + to[12]) / w) * 0.5f * W, (1.0f - y * (to[1] * x + to[5] * y + to[9] * z + to[13]) / w) * 0.5f * H};
            for (uint32_t a = 0; a < 2u; a++) {
                if (k < 2u) {
                    there[a] = d[a] > there[a] ? d[a] : there[a];
                } else {
                    near_[a] = d[a] < 64.0f ? d[a] : 64.0f;
                }
            }
        }
        for (uint32_t a = 0; a < 2u; a++) {
            const float most = there[a] > near_[a] ? there[a] : near_[a], five = there[a] * 5.0f;
            come[c][a] = there[a] > 0.0f ? (most < five ? most : five) : there[a];
        }
    }
    static const uint8_t k_from[4] = {2u, 2u, 3u, 0u}, k_to[4] = {0u, 3u, 1u, 1u}; /* the corners a side begins and ends with: from the top down, from the left to the right */
    float all = 0.0f;
    for (uint32_t i = 0; i < 4u; i++) {
        const uint32_t a = i & 1u;
        const float half = (a ? H : W) * 0.5f, len = a ? W : H;
        float r0 = come[k_from[i]][a], r1 = come[k_to[i]][a], most = r0 > r1 ? r0 : r1, k0 = 0.0f, k1 = 0.0f, wide = 0.0f;
        g_pull.in[i] = g_pull.least[i] = 0.0f;
        if (most > 0.05f) {
            float m = 1.0f + (most > 2.0f ? 2.0f / most : 1.0f);
            m = most * m < half * 0.4f ? m : half * 0.4f / most; /* (more than that is another view) */
            r0 *= m;
            r1 *= m;
            most *= m;
            wide = most * 8.0f > 48.0f ? most * 8.0f : 48.0f;
            wide = wide < half - 8.0f ? wide : half - 8.0f;
            k0 = r0 / (wide * wide);
            k1 = (r1 - r0) / (len * wide * wide);
            g_pull.in[i] = most;
            g_pull.least[i] = r0 < r1 ? (r0 > 0.0f ? r0 : 0.0f) : r1 > 0.0f ? r1 : 0.0f;
            all = all > most ? all : most;
        }
        g_pull.px[i] = i < 2u ? wide : half * 2.0f - wide;
        g_pull.px[4u + i] = k0;
        g_pull.px[8u + i] = k1;
        g_pull.ndc[i] = 1.0f - wide / half;
        g_pull.ndc[4u + i] = (k0 + k1 * len * 0.5f) * half;
        g_pull.ndc[8u + i] = (a ? 0.5f : -0.5f) * k1 * len * half; /* (a vertex counts upwards) */
    }
    g_pull.on = all > 0.0f;
    g_o2n_pp_pull_n[0] += g_pull.on;
    g_o2n_pp_pull_n[1] = (uint32_t)(all * 10.0f);
    return g_pull.on;
}

/* The last pass of such a picture: the rim that gives way by a module of its own; what is left of the five parts as they were (ow_draw). Above and below only where the wedge is. */
static void pp_out_pull(DkCmdBuf cb, const DkShader *const old[2], const OwRect r[5])
{
    typedef struct {
        uint32_t x0, y0, x1, y1;
    } Part;
    const uint32_t W = g_fa.w, H = g_fa.h, x0 = (uint32_t)(g_pull.px[0] + 0.999f), x1 = (uint32_t)g_pull.px[2];
    Part give[4] = {{0, 0, x0, H}, {x1, 0, W, H}}, keep[5];
    uint32_t n = 0;
    uint32_t mid[2] = {(uint32_t)(g_pull.px[1] + 0.999f), (uint32_t)g_pull.px[3]};
    for (uint32_t i = 0; i < 2u; i++) { /* the top, the bottom */
        const float k0 = g_pull.px[5u + 2u * i], k1 = g_pull.px[9u + 2u * i], zero = k1 != 0.0f ? -k0 / k1 : -1.0f; /* where along the side the wedge begins or ends */
        uint32_t from = x0, to = x1;
        if (k1 > 0.0f && zero > (float)x0) {
            from = zero < (float)x1 ? (uint32_t)zero : x1;
        } else if (k1 < 0.0f && zero < (float)x1) {
            to = zero > (float)x0 ? (uint32_t)zero + 1u : x0;
        }
        const uint32_t ya = i ? mid[1] : 0u, yb = i ? H : mid[0];
        give[2u + i] = (Part){from, ya, to, yb};
        keep[n++] = (Part){x0, ya, from, yb};
        keep[n++] = (Part){to, ya, x1, yb};
    }
    keep[n++] = (Part){x0, mid[0], x1, mid[1]};
    for (uint32_t i = 0; i < 5u; i++) {
        if (i == 4u) {
            const DkShader *const p[2] = {old[0], &g_pp.sh[PP_OUT]};
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
        }
        for (uint32_t j = 0; j < n; j++) {
            const uint32_t a = r[i].x > keep[j].x0 ? r[i].x : keep[j].x0, b = r[i].y > keep[j].y0 ? r[i].y : keep[j].y0, c = r[i].x + r[i].w < keep[j].x1 ? r[i].x + r[i].w : keep[j].x1, d = r[i].y + r[i].h < keep[j].y1 ? r[i].y + r[i].h : keep[j].y1;
            if (c > a && d > b) {
                ta_rect(cb, a, b, c - a, d - b);
                dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
            }
        }
    }
    const DkShader *const p[2] = {old[0], &g_pp.sh[PP_PULL]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    for (uint32_t i = 0; i < 4u; i++) {
        if (give[i].x1 > give[i].x0 && give[i].y1 > give[i].y0) {
            ta_rect(cb, give[i].x0, give[i].y0, give[i].x1 - give[i].x0, give[i].y1 - give[i].y0);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        }
    }
}

static void pp_edge(DkCmdBuf cb, uint32_t s, const DkImageView *out, const float to[16], bool next)
{
    float in[4], reach[3][4]; /* how far in from the left, the top, the right, the bottom */
    if (!g_pl.fogged || next || !__atomic_load_n(&g_o2n_pp_edge, __ATOMIC_RELAXED) || !pp_reach(to, reach)) { /* (7.32) next: pp_next does it */
        return;
    }
    const bool nigh = __atomic_load_n(&g_o2n_pp_edge, __ATOMIC_RELAXED) == 1u;
    volatile float *const own = (volatile float *)((uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE + PP_O_OURS) + 24; /* common.glsl's SIDE_, behind what pp_begin has written */
    for (uint32_t i = 0; i < 4u; i++) {
        const float a = reach[0][i] > 0.0f ? reach[0][i] : 0.0f, b = !nigh ? 0.0f : reach[1][i] < 64.0f ? reach[1][i] : 64.0f, c = !nigh ? 0.0f : reach[2][i] < 128.0f ? reach[2][i] : 128.0f; /* (what is near goes a long way: so much and no more) */
        own[i] = a;
        own[4u + i] = b > a ? b : a; /* NIGH_ */
        in[i] = c > own[4u + i] ? c : own[4u + i];
        in[i] = g_pull.on && in[i] <= g_pull.in[i] ? 0.0f : in[i]; /* (sf519) that side gives way */
    }
    uint32_t px = 0, n = 0;
    for (uint32_t i = 0; i < 4u; i++) {
        if (!(in[i] > 5.0f)) { /* so little is not seen, and 0.25 ms for it are */
            continue;
        }
        const uint32_t most = (i & 1u ? g_fa.h : g_fa.w) / 2u;
        uint32_t d = in[i] < (float)most ? (uint32_t)in[i] + 3u : most;
        d = d < most ? d : most;
        if (!n++) {
            const DkImageView *const t[1] = {out};
            const DkShader *const p[2] = {&g_ta.sh[SH_VS], &g_pp.sh[PP_EDGE]};
            const DkResHandle h[5] = {FA_TEX(PI_CELLS, 1), FA_TEX(PI_UI, 0), FA_TEX(PI_THROUGH, 0), FA_TEX(PI_CLEAN, 0), FA_TEX(PI_SHOWN, 0)}, f[4] = {FA_TEX(PI_FOG, 1), FA_TEX(PI_FOG_Z, 1), FA_TEX(PI_FOG2, 1), FA_TEX(PI_FOG2_Z, 1)};
            DkColorState c = g_ta.cs;
            c.blendEnableMask = 1u;
            DkBlendState b;
            dkBlendStateDefaults(&b);
            b.srcColorBlendFactor = DkBlendFactor_One; /* (the shader has it times how much of it there is) */
            b.dstColorBlendFactor = DkBlendFactor_InvSrcAlpha;
            b.srcAlphaBlendFactor = DkBlendFactor_Zero;
            b.dstAlphaBlendFactor = DkBlendFactor_One;
            dkCmdBufBindRenderTargets(cb, t, 1, NULL);
            ta_rect(cb, 0, 0, g_fa.w, g_fa.h);
            dkCmdBufBindColorState(cb, &c);
            dkCmdBufBindBlendStates(cb, 0, &b, 1);
            pp_colours(cb, true);
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
            dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h, 5);
            dkCmdBufBindTextures(cb, DkStage_Fragment, 8, f, 4);
            const DkResHandle rims = FA_TEX(PI_RIMS, 1); /* (7.32) */
            dkCmdBufBindTextures(cb, DkStage_Fragment, 20, &rims, 1);
        }
        const DkScissor sc = {i == 2u ? g_fa.w - d : 0u, i == 3u ? g_fa.h - d : 0u, i & 1u ? g_fa.w : d, i & 1u ? d : g_fa.h};
        dkCmdBufSetScissors(cb, 0, &sc, 1);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        px += sc.width * sc.height;
    }
    if (n) {
        g_o2n_pp_edge_n[0] += n;
        g_o2n_pp_edge_n[1] = px;
        ta_rect(cb, 0, 0, g_fa.w, g_fa.h);
        dkCmdBufBindColorState(cb, &g_ta.cs);
        pp_colours(cb, false);
    }
}

/* (7.32) The same sides out of the next frame's own materials (people_next.glsl), over whoever is drawn once more as well: he has a place of his own there. */
volatile uint32_t g_o2n_pp_next_n; /* pictures with such sides */
static void pp_next(DkCmdBuf cb, uint32_t s, const DkImageView *out, const float to[16], const O2nPeople *who, float left)
{
    float reach[3][4];
    if (!g_next.on || !who->next || !__atomic_load_n(&g_o2n_pp_next, __ATOMIC_RELAXED) || !pp_reach(to, reach)) {
        return;
    }
    volatile float *const u = (volatile float *)((uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE + PP_O_NEXT);
    for (uint32_t i = 0; i < 16u; i++) {
        u[i] = who->to[i];
        u[16u + i] = g_next.n.back[i];
        u[32u + i] = who->on[i];
    }
    for (uint32_t i = 0; i < 4u; i++) {
        u[48u + i] = g_next.n.view[i];
    }
    u[52] = g_next.n.tex[0];
    u[53] = g_next.n.tex[1];
    u[54] = left;
    u[55] = g_o2n_blur; /* TEX1.w */
    for (uint32_t i = 0; i < 4u; i++) { /* TONE_ */
        u[56u + i] = g_next.n.by[i];
    }
    bool any = false;
    for (uint32_t i = 0; i < 12u; i++) {
        any = any || reach[i >> 2][i & 3u] > 2.0f;
    }
    if (!any) {
        return;
    }
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(g_pp.data) + s * PP_SLICE;
    const DkImageView *const t[1] = {out};
    const DkShader *const p[2] = {&g_pp.sh[PP_NEXT_VS], &g_pp.sh[PP_NEXT]};
    const DkResHandle h[10] = {FA_TEX(PI_NEXT, 1), FA_TEX(PI_UI, 0), FA_TEX(PI_THROUGH, 0), FA_TEX(PI_CLEAN, 1), FA_TEX(PI_SHOWN, 0), FA_TEX(PI_NEXT_Z, 0), FA_TEX(PI_WHO, 0), FA_TEX(PI_NEXT_LIT, 1), FA_TEX(PI_TONE, 1), FA_TEX(PI_EXPO, 0)}, deep = FA_TEX(PI_NEXT_Z, 0), rims = FA_TEX(PI_RIMS, 1);
    DkColorState c = g_ta.cs;
    c.blendEnableMask = 1u;
    DkBlendState b;
    dkBlendStateDefaults(&b);
    b.srcColorBlendFactor = DkBlendFactor_One; /* (the shader has it times how much of it there is) */
    b.dstColorBlendFactor = DkBlendFactor_InvSrcAlpha;
    b.srcAlphaBlendFactor = DkBlendFactor_Zero;
    b.dstAlphaBlendFactor = DkBlendFactor_One;
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, g_fa.w, g_fa.h);
    dkCmdBufBindColorState(cb, &c);
    dkCmdBufBindBlendStates(cb, 0, &b, 1);
    pp_colours(cb, true);
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    dkCmdBufBindTextures(cb, DkStage_Vertex, 0, &deep, 1);
    dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 2, gpu + PP_O_OURS, 0x100u);
    dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 3, gpu + PP_O_NEXT, 0x100u);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h, 10);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 20, &rims, 1);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 3, gpu + PP_O_NEXT, 0x100u);
    dkCmdBufDraw(cb, DkPrimitive_TriangleStrip, 2u * (((g_fa.w > g_fa.h ? g_fa.w : g_fa.h) + 63u) / 64u + 1u), 4, 0, 0); /* a ribbon along each side */
    dkCmdBufBindColorState(cb, &g_ta.cs);
    pp_colours(cb, false);
    g_o2n_pp_next_n++;
}

/* (sf372) Who is all there first, and over them whoever fades before the camera: he lets through who stands behind him. */
volatile uint32_t g_o2n_pp_layers = 1u; /* a test's switch: 0: all in one, the nearest of them all */
volatile uint32_t g_o2n_pp_two;         /* pictures with both */
static bool pp_two(void)
{
    return o2n_people_layers() == 3u && __atomic_load_n(&g_o2n_pp_layers, __ATOMIC_RELAXED);
}

/* (sf416) Who is where comes before the world, and the world is not worked out where somebody hides it, through and through (notes/framegen/people/people_out.glsl, people_world.glsl). The same picture to the bit. */
volatile uint32_t g_o2n_pp_in = 1u; /* a test's switch: 0: the world first, the whole of it */
static bool pp_in_may(void)
{
    return __atomic_load_n(&g_o2n_pp_in, __ATOMIC_RELAXED) && !__atomic_load_n(&g_o2n_pp_none, __ATOMIC_RELAXED);
}

/* in: pp_who has been. */
static void pp_people(DkCmdBuf cb, uint32_t s, DkGpuAddr gpu, float body, const DkImageView *to, bool made, bool in)
{
    const bool two = pp_two();
    if (!in) {
        pp_who(cb, s, gpu, body, made, two ? 1u : 3u, false);
    }
    if (!made) {
        for (uint32_t i = 0; i < 4u; i++) { /* the parts of fa_take's reading: the list is one, what is not there takes nothing */
            dkCmdBufReportCounter(cb, DkCounter_Timestamp, dkMemBlockGetGpuAddr(g_fa.data) + s * FA_SLICE + FA_O_TS + (i ? 32u + 16u * i : 128u));
        }
    }
    if (in) {
        dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image); /* the tiles */
    }
    pp_over(cb, gpu, to, made, false);
    if (two) {
        g_o2n_pp_two++;
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        pp_who(cb, s, gpu, body, made, 2u, false);
        pp_over(cb, gpu, to, made, true);
    }
}

/* (sf401) While the camera stands the picture ahead of time is the newest one as it is. Drawn anew, somebody's edge is a little softer than the upscaler's: in every second picture, all round whoever stood there. So those who go less than this a frame are left as they are. */
volatile uint32_t g_o2n_pp_calm = 10u; /* tenths of an output pixel; 0: everybody is drawn anew */
/* The frame's own picture. */
static void pp_own(DkCmdBuf cb, uint32_t s, const DkImageView *to, float own, float body, const O2nPeople *who)
{
    static const float k_same[16] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    const DkGpuAddr ts = dkMemBlockGetGpuAddr(g_fa.data) + s * FA_SLICE + FA_O_TS;
    const uint32_t nx = (g_fa.w + PL_TILE - 1u) / PL_TILE, ny = (g_fa.h + PL_TILE - 1u) / PL_TILE;
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, ts);
    dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    g_sub_ts = ts;
    const bool side = __atomic_load_n(&g_o2n_pl_side, __ATOMIC_RELAXED) != 0;
    if (!side) {
        pl_record(cb, true);
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, ts + 32u);
    }
    const DkGpuAddr gpu = pp_begin(cb, s, k_same, own, body, who);
    if (!side) {
        sub_mark(cb, 12u);
    }
    { /* (7.32) */
        volatile float *const f = (volatile float *)((uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE + PP_O_WHOSE);
        const uint32_t n = who->light > 0.0f ? who->shades : 0u;
        f[0] = (float)n;
        f[1] = n ? who->unit[0] : 1.0f;
        f[2] = n ? who->unit[1] : 1.0f;
        f[3] = n ? who->near_ : 1.0f;
        for (uint32_t i = 0; i < n * 8u; i++) {
            f[4u + i] = who->shade[i / 8u][i % 8u];
        }
    }
    ((volatile float *)((uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE + PP_O_OURS))[18] = __atomic_load_n(&g_o2n_cam_still, __ATOMIC_RELAXED) ? (float)g_o2n_pp_calm * 0.1f : 0.0f; /* common.glsl's NEAR_.z */
    ((volatile float *)((uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE + PP_O_OURS))[19] = g_pp.faded ? 1.0f : 0.0f; /* NEAR_.w (sf407) */
    ((volatile float *)((uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE + PP_O_OURS))[23] = __atomic_load_n(&g_o2n_pp_lit, __ATOMIC_RELAXED) ? 1.0f : 0.0f; /* MAP_.w (sf404) */
    { /* (7.32) MAP_.z: what changes on the spot is taken half way; less of it from four degrees a frame on, none from eight: only what both pictures show can be, and whoever has just gone stood there as a dark shape */
        const float turned = (float)__atomic_load_n(&g_o2n_cam_turned, __ATOMIC_RELAXED) * 0.01f, went = (float)__atomic_load_n(&g_o2n_cam_went, __ATOMIC_RELAXED), still = went <= 30.0f ? 1.0f : went >= 60.0f ? 0.0f : (60.0f - went) * (1.0f / 30.0f), part = g_o2n_light_stays ? 0.0f : still * (turned <= 4.0f ? 1.0f : turned >= 8.0f ? 0.0f : (8.0f - turned) * 0.25f);
        ((volatile float *)((uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE + PP_O_OURS))[22] = who->light * part;
    }
    /* what has changed without having moved, by tiles: late_fx.glsl */
    DkImageView vf;
    dkImageViewDefaults(&vf, &g_fa.fx);
    const DkImageView *t[1] = {&vf};
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, nx, ny);
    const bool fx = __atomic_load_n(&g_o2n_late_fx, __ATOMIC_RELAXED) && g_fa.past, along = fx && side && g_pl.due && g_pl.have && g_pp.told && __atomic_load_n(&g_o2n_pl_fx, __ATOMIC_RELAXED); /* (sf419) */
    if (along) { /* the ground's pass, below */
    } else if (fx) {
        const DkShader *const pf[2] = {&g_ta.sh[SH_VS], &g_fa.sh[FA_FX]};
        const DkResHandle hf[3] = {FA_TEX(PI_HISTORY, 1), FA_TEX(PI_OLDER, 1), FA_TEX(PI_MOTION, 0)};
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pf, 2);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, hf, 3);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    } else {
        dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    if (side) { /* (sf414) beside it the light by cells and the ground in small, and behind those the world behind people */
        g_pl_beside = true;
        g_pl_fx = along;
        pl_record(cb, true);
        g_pl_beside = g_pl_fx = false;
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, ts + 32u);
        pp_bind(cb, gpu);
        sub_mark(cb, 12u);
    }
    sub_mark(cb, 13u);
    dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image);
    sub_mark(cb, 14u);
    g_sub_ts = 0;
    /* the tiles somebody is in and whose light has not changed: late_calm.glsl, for the world's rim beside them in the picture ahead of time */
    DkImageView vc;
    dkImageViewDefaults(&vc, &g_fa.calm);
    const DkShader *const pc[2] = {&g_ta.sh[SH_VS], &g_fa.sh[FA_CALM]};
    const DkResHandle hc[2] = {FA_TEX(PI_TILES, 0), FA_TEX(PI_FX, 0)};
    t[0] = &vc;
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pc, 2);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, hc, 2);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    g_fa.calmed = true;
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, ts + 96u);
    if (who->keep) { /* (7.32) the picture stays as it is: the pictures made of it need the ground behind people, and where the light has changed */
        for (uint32_t i = 0; i < 6u; i++) {
            static const uint32_t k_rest[6] = {112u, 128u, 48u, 64u, 80u, 16u};
            dkCmdBufReportCounter(cb, DkCounter_Timestamp, ts + k_rest[i]);
        }
        return;
    }
    const bool in = pp_in_may();
    ((volatile float *)((uint8_t *)dkMemBlockGetCpuAddr(g_pp.data) + s * PP_SLICE + PP_O_OURS))[24] = in ? 1.0f : 0.0f; /* common.glsl's SIDE_.x, here: who is where is known */
    if (in) {
        pp_who(cb, s, gpu, body, false, pp_two() ? 1u : 3u, true);
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, ts + 112u);
    }
    /* the world without them */
    const DkShader *const pw[2] = {&g_pp.sh[PP_WORLD_VS], &g_pp.sh[PP_WORLD]};
    const DkResHandle hv[3] = {FA_TEX(PI_TILES, 0), FA_TEX(PI_FX, 2), FA_TEX(PI_FOG_Z, 0)}; /* (7.32) and where one ground has taken another one's place */
    const DkResHandle hw[10] = {FA_TEX(PI_CLEAN, 0), FA_TEX(PI_DEPTH, 0), FA_TEX(PI_BEHIND, 1), FA_TEX(PI_FX, 1), FA_TEX(PI_OLDER, 1), FA_TEX(PI_HISTORY, 1), FA_TEX(PI_MOTION, 0), FA_TEX(PI_CHANGE, 1), FA_TEX(PI_FADED, 0), FA_TEX(PI_LIGHT, 1)};
    t[0] = to;
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, g_fa.w, g_fa.h);
    pp_colours(cb, true);
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pw, 2);
    dkCmdBufBindTextures(cb, DkStage_Vertex, 1, hv, 3);
    dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, gpu + PP_O_NUM + 0x100u, 0x100u);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 1, gpu + PP_O_WHOSE, 0x200u); /* (7.32) */
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, hw, 10);
    const DkResHandle whose[2] = {FA_TEX(PI_BLAST, 0), FA_TEX(PI_WHO, 0)}; /* (7.32) the first */
    dkCmdBufBindTextures(cb, DkStage_Fragment, 10, whose, 2);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, nx * ny * 6u, 1, 0, 0);
    pp_colours(cb, false);
    if (!in) {
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, ts + 112u); /* (sf416: the third of g_o2n_late_part is who, the fourth the world, where who comes first) */
    }
    pp_people(cb, s, gpu, body, to, false, in);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, ts + 16u);
}

/* (7.32) Where everything goes while the camera stands: nowhere. Who stands before what, and where four cells agree on that (people_stand.glsl). */
volatile uint32_t g_o2n_pp_stand = 1u, g_o2n_pp_stood; /* a test's switch; pictures made that way */
static void fa_stand(DkCmdBuf cb, DkGpuAddr gpu, const DkImageView *v, uint32_t w, uint32_t h, uint32_t lean)
{
    const DkImageView *t[2] = {&v[A_CELLS], &v[A_MID]}; /* (the marks: who stands before whom is asked of them) */
    const DkShader *p[2] = {&g_ta.sh[SH_VS], &g_pp.sh[PP_STAND]};
    const DkResHandle h2[3] = {FA_TEX(A_DEPTH, 0), FA_TEX(A_DEPTH, 2), FA_TEX(A_BEHIND_Z, 0)}, h3[2] = {FA_TEX(A_CELLS, lean & OWA_EVEN ? 2 : 0), FA_TEX(A_CELLS, 3)};
    dkCmdBufBindRenderTargets(cb, t, 2, NULL);
    ta_rect(cb, 0, 0, w < g_fg.w ? w + 1u : g_fg.w, h < g_fg.h ? h + 1u : g_fg.h); /* a texel more: they are read past the view's edge */
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 48u);
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 2, h2, 3);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 64u);
    t[0] = &v[A_EVEN];
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, w, h);
    p[1] = lean & OWA_EVEN ? &g_ow.sh[OWM_EVEN] : &g_fa.sh[FA_EVEN];
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h3, lean & OWA_EVEN ? 2u : 1u);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 80u);
    g_o2n_pp_stood++;
}

/* Where everything goes: the marks, the cells' ways, where four of them agree. */
static void fa_search(DkCmdBuf cb, DkGpuAddr gpu, const DkImageView *v, uint32_t w, uint32_t h, uint32_t nx, uint32_t ny, uint32_t corners, uint32_t lean, bool plate, bool tiles, bool body, bool drawn)
{
    DkImageView vdone;
    dkImageViewDefaults(&vdone, &g_fg.done);
    /* 1. the marks, on an empty target (a texel more than the view: the cells' gathers read past its edge) */
    const DkImageView *t[1] = {&v[A_MID]};
    bool known = false; /* (sf358) the last picture's maps are those of the last picture's marks */
    if (!tiles) {
        dkCmdBufBindRenderTargets(cb, t, 1, NULL);
        ta_rect(cb, 0, 0, w < g_fg.w ? w + 1u : g_fg.w, h < g_fg.h ? h + 1u : g_fg.h);
        dkCmdBufClearColorUint(cb, 0, 0xF, 0, 0, 0, 0);
    } else {
        /* (sf358) The marks, a frame's own picture's alone: 0 everywhere but in the tiles that the last picture's maps name (somebody was in them; somebody landed in them, and a tile round those). Those are wiped; all of them, 1 to 4 MiB a frame, only when
           what they hold is not the last picture's. (Who came from where is wiped as soon as it was read.) */
        const uint32_t k = g_pl.due ? g_pl.cur ^ 1u : g_pl.cur;
        known = g_fa.marked && g_fa.marked_run + 1u == g_ta.runs3 && g_fa.marked_k == (k ^ 1u) && (__atomic_load_n(&g_o2n_late_thrift, __ATOMIC_RELAXED) & 1u);
        /* (The cells and "even" with them, three targets at once, was tried in sf361: 0.3 ms more here, 0.11 less there. Those two are plain targets, which the card clears whole for next to nothing; the marks are written as images and are not. exp469) */
        dkCmdBufBindRenderTargets(cb, t, 1, NULL);
        if (known) {
            const DkShader *const pz[2] = {&g_fa.sh[FA_TILES], &g_fa.sh[FA_ZERO]};
            const DkResHandle hz[2] = {FA_TEX(A_THEN, 0), FA_TEX(A_RAW, 2)};
            ta_rect(cb, 0, 0, g_fa.marked_w, g_fa.marked_h);
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pz, 2);
            dkCmdBufBindTextures(cb, DkStage_Vertex, 1, hz, 2);
            dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, gpu + FA_O_NUM + 0x100u, 0x100u); /* the second map counts */
            dkCmdBufDraw(cb, DkPrimitive_Triangles, corners, 1, 0, 0);
            dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image); /* the maps are read: they are made anew */
            g_o2n_late_wiped++;
        } else {
            ta_rect(cb, 0, 0, g_ta.t3w, g_ta.t3h);
            dkCmdBufClearColorUint(cb, 0, 0xF, 0, 0, 0, 0);
        }
        if (!g_fa.came_clean) {
            t[0] = &v[A_CAME];
            dkCmdBufBindRenderTargets(cb, t, 1, NULL);
            ta_rect(cb, 0, 0, g_ta.t3w, g_ta.t3h);
            dkCmdBufClearColorUint(cb, 0, 0xF, 0, 0, 0, 0);
        }
        g_fa.marked = true;
        g_fa.marked_run = g_ta.runs3;
        g_fa.marked_k = k;
        t[0] = &v[A_LANDS];
        dkCmdBufBindRenderTargets(cb, t, 1, NULL);
        ta_rect(cb, 0, 0, nx, ny);
        dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
        t[0] = &v[A_FX];
        dkCmdBufBindRenderTargets(cb, t, 1, NULL);
        if (__atomic_load_n(&g_o2n_late_fx, __ATOMIC_RELAXED)) {
            const DkShader *const pf[2] = {&g_ta.sh[SH_VS], &g_fa.sh[FA_FX]};
            const DkResHandle hf[3] = {FA_TEX(A_HIST, 1), FA_TEX(A_OLDER, 1), FA_TEX(A_MOTION, 0)};
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pf, 2);
            dkCmdBufBindTextures(cb, DkStage_Fragment, 0, hf, 3);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        } else {
            dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
        }
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        const DkShader *const pc[2] = {&g_ta.sh[SH_VS], &g_fa.sh[FA_CALM]}; /* (sf358) */
        const DkResHandle hc[2] = {FA_TEX(A_TILES, 0), FA_TEX(A_FX, 0)};
        t[0] = &v[A_CALM];
        dkCmdBufBindRenderTargets(cb, t, 1, NULL);
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pc, 2);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, hc, 2);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        g_fa.calmed = true;
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 96u);
        /* (sf353) The mean way of the whole of somebody; (sf359) in the tiles somebody is in: over the whole of the picture it was 0.7 ms, more than all the marks. */
        const bool some = (__atomic_load_n(&g_o2n_late_thrift, __ATOMIC_RELAXED) & 4u) != 0;
        const DkResHandle hb0[2] = {FA_TEX(A_TILES, 0), FA_TEX(A_TILES, 2)}; /* and a tile round those: a pixel here is 8 x 8 texels, its middle may lie in the next one */
        dkCmdBufBindTextures(cb, DkStage_Vertex, 1, hb0, 2);
        dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, gpu + FA_O_NUM + 0x100u, 0x100u);
        for (uint32_t k = 0; k < 2u; k++) {
            const DkShader *const pb[2] = {some ? &g_fa.sh[FA_TILES] : &g_ta.sh[SH_VS], &g_fa.sh[k ? FA_BODY2 : FA_BODY1]};
            const DkResHandle hb[3] = {FA_TEX(k ? A_SUMS : A_MOTION, 0), FA_TEX(A_DEPTH, 0), FA_TEX(A_VEL, 0)};
            t[0] = &v[k ? A_WHOLE : A_SUMS];
            dkCmdBufBindRenderTargets(cb, t, 1, NULL);
            ta_rect(cb, 0, 0, g_fa.bw, g_fa.bh);
            dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
            ta_rect(cb, 0, 0, (w + 7u) / 8u, (h + 7u) / 8u);
            if (some) { /* the tiles' corners lie between the pixels; and half a pixel more: the last row and column stand for less than 8 texels, and their middles lie on the view's edge or past it */
                const DkViewport vb = {0.0f, 0.0f, (float)w * 0.125f + 0.51f, (float)h * 0.125f + 0.51f, 0.0f, 1.0f};
                dkCmdBufSetViewports(cb, 0, &vb, 1);
            }
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pb, 2);
            dkCmdBufBindTextures(cb, DkStage_Fragment, 0, hb, k ? 1u : 3u);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, some ? corners : 3u, 1, 0, 0);
            if (!k) {
                dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
            }
        }
    }
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    if (tiles) {
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 112u);
    }
    DkColorWriteState none = g_ta.cws;
    none.masks = lean & OWA_WAYS ? none.masks : 0u;
    dkCmdBufBindColorWriteState(cb, &none);
    t[0] = &v[tiles ? A_EVEN : lean & OWA_WAYS ? A_WAY : A_CELLS]; /* a target for the raster's sake; (sf346) or for the ways */
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, w, h);
    const DkShader *p[2] = {tiles ? &g_fa.sh[FA_TILES] : &g_ta.sh[SH_VS], tiles ? &g_fa.sh[FA_MARKL] : drawn ? &g_pp.sh[lean & OWA_WAYS ? PP_MARKL : PP_MARK] : body ? &g_fa.sh[FA_MARKB] : lean & OWA_WAYS ? &g_ow.sh[plate ? OWM_MARKP : OWM_MARK] : &g_fa.sh[FA_MARK]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    if (tiles) { /* the marks where somebody is, the rest where they land as well */
        const DkResHandle hv[3] = {FA_TEX(A_TILES, 0), FA_TEX(A_TILES, 0), FA_TEX(A_FX, 2)}, put[2] = {dkMakeImageHandle(A_LANDS), dkMakeImageHandle(A_PUT)};
        dkCmdBufBindTextures(cb, DkStage_Vertex, 0, hv, 3);
        dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, gpu + FA_O_NUM, 0x100u);
        dkCmdBufBindImages(cb, DkStage_Fragment, 1, put, 2);
    }
    const DkResHandle h1[3] = {FA_TEX(A_MOTION, 0), FA_TEX(A_DEPTH, 0), FA_TEX(A_VEL, 0)}, mark = dkMakeImageHandle(A_MARK);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h1, tiles ? 3u : 2u);
    if (tiles || body) { /* (sf353) */
        const DkResHandle whole = FA_TEX(A_WHOLE, 1), was = FA_TEX(A_WAY, 0);
        dkCmdBufBindTextures(cb, DkStage_Fragment, tiles ? 3u : 2u, &whole, 1);
        if (tiles) {
            dkCmdBufBindTextures(cb, DkStage_Fragment, 4, &was, 1);
        }
        dkCmdBufBindTextures(cb, DkStage_Fragment, 7, &whole, 1); /* the cells' */
    }
    if (lean & OWA_WAYS) { /* (sf346) units 3 and 7 */
        const DkResHandle there = FA_TEX(plate ? A_TILES : A_DEPTH, 0), raw = FA_TEX(A_RAW, 0);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 3, &there, 1);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 7, &raw, 1);
    }
    dkCmdBufBindImages(cb, DkStage_Fragment, 0, &mark, 1);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, corners, 1, 0, 0);
    dkCmdBufBarrier(cb, tiles ? DkBarrier_Primitives : DkBarrier_Fragments, DkInvalidateFlags_Image); /* (sf352) the next vertices ask where somebody lands */
    if (tiles) {
        dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 128u);
    }
    if (tiles && g_fa.past && __atomic_load_n(&g_o2n_late_was, __ATOMIC_RELAXED)) { /* (sf357) what this picture hides and the last one still showed, in the tiles somebody was in: notes/framegen/ahead/late_was.glsl */
        const DkResHandle hl = FA_TEX(A_THEN, 0), hw[3] = {FA_TEX(A_WASM, 0), FA_TEX(A_WAY, 0), FA_TEX(A_CAME, 0)};
        p[1] = &g_fa.sh[FA_WAS];
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
        dkCmdBufBindTextures(cb, DkStage_Vertex, 1, &hl, 1);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 4, hw, 3);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, corners, 1, 0, 0);
        dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image); /* (sf358) it names tiles as well */
    }
    if (tiles) {
        g_fa.came_clean = known;
        if (known) { /* (sf358) */
            const DkShader *const pz[2] = {&g_fa.sh[FA_TILES], &g_fa.sh[FA_ZERO]};
            const DkResHandle hl = FA_TEX(A_THEN, 0);
            dkCmdBufBindColorWriteState(cb, &g_ta.cws);
            t[0] = &v[A_CAME];
            dkCmdBufBindRenderTargets(cb, t, 1, NULL);
            ta_rect(cb, 0, 0, g_fa.marked_w, g_fa.marked_h);
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pz, 2);
            dkCmdBufBindTextures(cb, DkStage_Vertex, 1, &hl, 1);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, corners, 1, 0, 0);
            ta_rect(cb, 0, 0, w, h);
        }
        g_fa.marked_w = w;
        g_fa.marked_h = h;
    }
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 48u);
    dkCmdBufBindColorWriteState(cb, &g_ta.cws);
    /* 2. one way a cell: the short way everywhere, then the rest */
    t[0] = &v[A_CELLS];
    dkCmdBufBindRenderTargets(cb, t, 1, &vdone);
    if (tiles) {
        dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f); /* beside the tiles nothing goes anywhere */
    }
    const DkResHandle h2[6] = {FA_TEX(A_MID, 0), FA_TEX(A_MOTION, 0), FA_TEX(A_DEPTH, 0), FA_TEX(A_DEPTH, 2), FA_TEX(A_BEHIND_Z, 0), FA_TEX(g_fa.calmed && __atomic_load_n(&g_o2n_late_calm, __ATOMIC_RELAXED) ? A_CALM : A_TILES, 0)};
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h2, plate ? 6u : 4u);
    if (lean & OWA_WAYS) { /* (sf346) units 6 and 7 */
        const DkResHandle h6[2] = {FA_TEX(A_WAY, 0), FA_TEX(A_RAW, 0)};
        dkCmdBufBindTextures(cb, DkStage_Fragment, 6, h6, 2);
    }
    if (tiles) {
        const DkResHandle before = FA_TEX(A_WAY, 0), hl = FA_TEX(A_RAW, 0);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 6, &before, 1);
        dkCmdBufBindTextures(cb, DkStage_Vertex, 1, &hl, 1);
    }
    for (uint32_t k = 1; k <= 2u; k++) {
        fg_step(cb, k);
        p[1] = tiles             ? &g_fa.sh[k == 1u ? FA_CELLS1L : FA_CELLS2L]
               : drawn           ? &g_pp.sh[(k == 1u ? PP_CELLS1 : PP_CELLS2) + (lean & OWA_WAYS ? PP_CELLS1L - PP_CELLS1 : 0u)] /* (sf368) */
               : body            ? &g_fa.sh[k == 1u ? FA_CELLS1B : FA_CELLS2B]
               : lean & OWA_WAYS ? &g_ow.sh[(k == 1u ? OWM_CELLS1P : OWM_CELLS2P) + (plate ? 0u : 1u)]
               : plate       ? &g_pl.sh[k == 1u ? PL_CELLS1 : PL_CELLS2]
                             : &g_fa.sh[k == 1u ? FA_CELLS1 : FA_CELLS2];
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, corners, 1, 0, 0);
    }
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 64u);
    /* 3. where four of them agree */
    t[0] = &v[A_EVEN];
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    if (tiles) {
        dkCmdBufClearColorFloat(cb, 0, 0xF, 1.0f, 0.0f, 0.0f, 0.0f); /* ... and all of it as one */
    }
    p[1] = lean & OWA_EVEN ? &g_ow.sh[OWM_EVEN] : &g_fa.sh[FA_EVEN];
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    const DkResHandle h3[2] = {FA_TEX(A_CELLS, lean & OWA_EVEN ? 2 : 0), FA_TEX(A_CELLS, 3)}; /* (sf346) the largest and the smallest of four */
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h3, lean & OWA_EVEN ? 2u : 1u);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, corners, 1, 0, 0);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 80u);
}

/* The passes that make a picture of the upscaler's last one, into list cb with slice s: to: where it goes; ahead: that picture's clip space to the made one's; own: how many of its last frame's ways what moves by itself goes on (less than 0: back). */
volatile uint32_t g_o2n_pp_calms = 1u, g_o2n_pp_calms_n; /* (7.32) a test's switch: 0: the whole of a made picture is made anew while the camera stands; pictures with tiles that were not */
static void fa_still(DkCmdBuf cb, DkGpuAddr gpu, DkGpuAddr mine, const DkShader *const old[2], const DkShader *twin, const OwRect *r, uint32_t corners)
{
    const DkShader *p[2] = {&g_fa.sh[FA_TILES], twin ? twin : old[1]};
    const DkResHandle hr[2] = {FA_TEX(A_KIND2, 0), FA_TEX(A_KIND2, 2)}, hc = FA_TEX(A_KIND, 0), h[4] = {FA_TEX(A_CLEAN, 0), FA_TEX(A_UI, 0), FA_TEX(A_WHITE, 0), FA_TEX(A_SHOWN, 0)};
    for (uint32_t i = 0; twin && i < 4u; i++) { /* the picture's rim, by the module that asks for the view's edge */
        ta_rect(cb, r[i].x, r[i].y, r[i].w, r[i].h);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    }
    ta_rect(cb, 0, 0, g_fa.w, g_fa.h);
    if (twin) {
        const DkScissor sc = {r[4].x, r[4].y, r[4].w, r[4].h};
        dkCmdBufSetScissors(cb, 0, &sc, 1);
    }
    dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, gpu + FA_O_NUM, 0x100u);
    dkCmdBufBindTextures(cb, DkStage_Vertex, 1, hr, 2);
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, corners, 1, 0, 0);
    ta_rect(cb, 0, 0, g_fa.w, g_fa.h);
    p[1] = &g_pp.sh[PP_STILL];
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    dkCmdBufBindTextures(cb, DkStage_Vertex, 1, &hc, 1);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h, 4);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 2, mine + PP_O_OURS, 0x100u);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, corners, 1, 0, 0);
    g_o2n_pp_calms_n++;
}

static bool fa_same(const float to[16])
{
    for (uint32_t i = 0; i < 16u; i++) {
        const float d = to[i] - (i % 5u ? 0.0f : 1.0f);
        if (!(d < 1e-6f && d > -1e-6f)) {
            return false;
        }
    }
    return true;
}

static void fa_record(DkCmdBuf cb, uint32_t s, const DkImageView *to, const float ahead[16], float own, float body, bool covered, const O2nTaau3In *late, bool stands, const O2nPeople *who)
{
    const float who_own = own, who_body = body;
    if (who) { /* (sf368) whoever moves by itself and is not in the list stays as the frame has them */
        own = body = 0.0f;
    }
    uint8_t *const cpu = (uint8_t *)dkMemBlockGetCpuAddr(g_fa.data) + s * FA_SLICE;
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(g_fa.data) + s * FA_SLICE;
    DkImageView v[A_ALL];
    dkImageViewDefaults(&v[A_MID], &g_fg.mid[0]);
    v[A_MARK] = v[A_MID];
    dkImageViewDefaults(&v[A_MOTION], &g_ta.m3[g_fa.m]);
    dkImageViewDefaults(&v[A_DEPTH], &g_ta.dep3[g_fa.d]);
    dkImageViewDefaults(&v[A_CELLS], &g_fg.mid[1]); /* the marks' second target: four bytes a texel, too */
    v[A_CELLS].format = DkImageFormat_RG16_Float;
    dkImageViewDefaults(&v[A_EVEN], &g_fg.even[0]);
    dkImageViewDefaults(&v[A_CLEAN], &g_fa.clean);
    v[A_CLEAN].format = g_fa.fmt;
    dkImageViewDefaults(&v[A_OLDER], &g_ta.hist3[g_fa.older]);
    dkImageViewDefaults(&v[A_UI], &g_fa.ui);
    dkImageViewDefaults(&v[A_WHITE], &g_fa.white);
    v[A_SHOWN] = v[A_CLEAN];
    if (g_ux.have) { /* (7.32) */
        dkImageViewDefaults(&v[A_SHOWN], &g_ux.known[g_ux.cur]);
    }
    dkImageDescriptorInitialize((DkImageDescriptor *)cpu + A_SHOWN, &v[A_SHOWN], false, false);
    const bool plate = g_pl.have && (g_pl.due || g_pl.there); /* (sf278) */
    if (plate) {
        const uint32_t k = g_pl.due ? g_pl.cur ^ 1u : g_pl.cur; /* where pl_record leaves it */
        dkImageViewDefaults(&v[A_BEHIND], &g_pl.colour[k]);
        dkImageViewDefaults(&v[A_BEHIND_Z], &g_pl.depth[k]);
        dkImageViewDefaults(&v[A_TILES], &g_pl.any[k]);
        dkImageViewDefaults(&v[A_LANDS], &g_fa.lands); /* (sf352) */
    }
    const bool tiles = late && plate && late->col_w && late->col_h && !late->in_x && !late->in_y && __atomic_load_n(&g_o2n_late_tiles, __ATOMIC_RELAXED); /* (sf352) */
    if (tiles) { /* (sf358) */
        dkImageViewDefaults(&v[A_MID], &g_fa.marks[0]);
        v[A_MARK] = v[A_MID];
    }
    for (uint32_t i = 0; i < (plate ? A_COUNT : A_BEHIND); i++) {
        dkImageDescriptorInitialize((DkImageDescriptor *)cpu + i, &v[i], i == A_MARK || i == A_LANDS, false);
    }
    volatile float *const u = (volatile float *)(cpu + FA_O_UBO);
    const float ow = (float)g_fa.w, oh = (float)g_fa.h, iw = g_fa.view[0], ih = g_fa.view[1], tx = 1.0f / (float)g_ta.t3w, ty = 1.0f / (float)g_ta.t3h;
    const float a[16] = {ow, oh, 1.0f / ow, 1.0f / oh, iw, ih, 1.0f / iw, 1.0f / ih, tx, ty, g_fa.view[2], g_fa.view[3], own, 1.0f, body, ux_share()};
    const float z[8] = {iw / ow * tx, ih / oh * ty, ow * 0.5f, oh * -0.5f, (iw - 0.5f) * tx, (ih - 0.5f) * ty, -0.5f * tx, -0.5f * ty};
    for (uint32_t i = 0; i < 16u; i++) {
        u[i] = a[i];
        u[16u + i] = g_fa.back[i];
        u[32u + i] = ahead[i];
        u[48u + (i & 7u)] = z[i & 7u];
    }
    u[56] = ow / iw / (float)((g_fa.w + PL_TILE - 1u) / PL_TILE * PL_TILE); /* TILE_ */
    u[57] = oh / ih / (float)((g_fa.h + PL_TILE - 1u) / PL_TILE * PL_TILE);
    u[58] = u[59] = 0.0f;
    OwRect five[5];
    const uint32_t lean = late || (who && !plate) ? 0u : ow_ahead(plate, covered, z, five); /* (sf346) */
    const uint32_t nx = (g_fa.w + PL_TILE - 1u) / PL_TILE, ny = (g_fa.h + PL_TILE - 1u) / PL_TILE, corners = tiles ? nx * ny * 6u : 3u;
    const bool kinds = !tiles && (stands || __atomic_load_n(&g_o2n_fa_kinds, __ATOMIC_RELAXED)); /* (sf361) */
    const bool still = who && who->next && plate && !tiles && !stands && g_o2n_pp_stand && g_o2n_pp_calms && pp_in_may() && fa_same(ahead); /* (7.32) */
    if (kinds || still) {
        for (uint32_t i = 0; i < 2u; i++) {
            dkImageViewDefaults(&v[A_KIND + i], &g_fa.kind[i]);
            dkImageDescriptorInitialize((DkImageDescriptor *)cpu + A_KIND + i, &v[A_KIND + i], false, false);
        }
    }
    if (tiles || kinds || still) { /* (sf352) notes/framegen/ahead/late_vsh.glsl */
        volatile float *const n = (volatile float *)(cpu + FA_O_NUM);
        const float num[12] = {(float)PL_TILE, 0.0f, 1.0f / ow, 1.0f / oh, (float)nx, ow, oh, 1.0f / (float)nx, 1.0f / (float)nx, 1.0f / (float)ny, 0.15f, 0.0f};
        for (uint32_t i = 0; i < 12u; i++) {
            n[i] = num[i];
            n[64u + i] = i == 1u ? 1.0f : num[i]; /* the last pass: the tiles where something has changed, too */
        }
    }
    if (tiles) {
        u[64] = 1.0f / (float)(nx * PL_TILE); /* MAP_ */
        u[65] = 1.0f / (float)(ny * PL_TILE);
        u[66] = 1.0f / (float)late->col_w; /* the velocity is as large as the colour */
        u[67] = 1.0f / (float)late->col_h;
    }
    if (lean) {
        float l[8];
        ow_made(l, g_fa.w, g_fa.h);
        for (uint32_t i = 0; i < 8u; i++) {
            u[60u + i] = l[i];
        }
        u[80] = u[81] = -1.0f; /* (sf519) LOOKED: all of them */
        u[82] = u[83] = 1e9f;
    }
    if (lean & OWA_WAYS) {
        dkImageViewDefaults(&v[A_WAY], &g_ta.m3[g_fa.m ^ 1u]); /* where each texel goes */
        dkImageViewDefaults(&v[A_RAW], &g_ta.dep3[g_fa.d]);
        v[A_RAW].format = DkImageFormat_R16_Uint; /* the depth's last bits as they are */
        for (uint32_t i = A_WAY; i <= A_RAW; i++) {
            dkImageDescriptorInitialize((DkImageDescriptor *)cpu + i, &v[i], false, false);
        }
        g_ow.way_w = (uint32_t)iw;
        g_ow.way_h = (uint32_t)ih;
    }
    if (tiles) { /* (sf358) the tiles the last picture's marks are in */
        dkImageViewDefaults(&v[A_THEN], &g_pl.any[(g_pl.due ? g_pl.cur ^ 1u : g_pl.cur) ^ 1u]);
        dkImageDescriptorInitialize((DkImageDescriptor *)cpu + A_THEN, &v[A_THEN], false, false);
    }
    if (tiles || g_fa.calmed) { /* (sf358) */
        dkImageViewDefaults(&v[A_CALM], &g_fa.calm);
        dkImageDescriptorInitialize((DkImageDescriptor *)cpu + A_CALM, &v[A_CALM], false, false);
    }
    if (tiles || body != 0.0f) { /* (sf353) */
        dkImageViewDefaults(&v[A_WHOLE], &g_fa.whole);
        dkImageDescriptorInitialize((DkImageDescriptor *)cpu + A_WHOLE, &v[A_WHOLE], false, false);
        u[68] = 1.0f / (float)(8u * g_fa.bw); /* PACE_ */
        u[69] = 1.0f / (float)(8u * g_fa.bh);
        u[70] = (float)(__atomic_load_n(&g_o2n_late_thrift, __ATOMIC_RELAXED) >> 1 & 1u); /* (sf358) late_mark.glsl: not every texel names its tiles */
        u[71] = 0.0f;
    }
    if (tiles) { /* (sf352) in the places of what only the short modules leave: the last picture's depth, and its view; the landing tiles to be read */
        dkImageViewDefaults(&v[A_WAY], &g_ta.dep3[g_fa.d ^ 1u]);
        v[A_RAW] = v[A_LANDS];
        dkImageViewDefaults(&v[A_FX], &g_fa.fx);
        dkImageViewDefaults(&v[A_HIST], &g_ta.hist3[g_fa.older ^ 1u]);
        v[A_VEL] = late->velocity;
        dkImageViewDefaults(&v[A_SUMS], &g_fa.sums);
        dkImageViewDefaults(&v[A_WASM], &g_ta.m3[g_fa.m ^ 1u]); /* (sf357) the last picture's motion */
        dkImageViewDefaults(&v[A_CAME], &g_fa.marks[1]); /* which texel has come from each of its own */
        v[A_PUT] = v[A_CAME];
        for (uint32_t i = A_WAY; i < A_CALM; i++) {
            dkImageDescriptorInitialize((DkImageDescriptor *)cpu + i, &v[i], i == A_PUT, false);
        }
        for (uint32_t i = 0; i < 4u; i++) {
            u[60u + i] = g_pl.was[i];
        }
        for (uint32_t i = 0; i < 16u; i++) { /* ON, WAS_BACK */
            u[72u + i] = g_fa.on[i];
            u[88u + i] = g_fa.back2[i];
        }
    }
    const bool in = who && pp_in_may();
    g_pull.on = false;
    if (in && !stands && !kinds && !tiles && (lean & OWA_OUT) && pp_pull(ahead)) { /* (sf519) before anything of this picture's is written */
        for (uint32_t i = 0; i < 12u; i++) {
            u[68u + i] = g_pull.px[i];
        }
        for (uint32_t i = 0; i < 4u; i++) { /* LOOKED: three cells to spare, for what is read between them */
            const float cells = i & 1u ? ih : iw, r = g_pull.least[i] * cells / (i & 1u ? oh : ow) - 3.0f;
            u[80u + i] = r > 0.0f ? (i < 2u ? r : cells - r) : i < 2u ? -1.0f : 1e9f;
        }
    }
    if (in) { /* (sf416) the last pass asks who hides a place */
        dkImageViewDefaults(&v[A_FX], &g_pp.who);
        dkImageDescriptorInitialize((DkImageDescriptor *)cpu + A_FX, &v[A_FX], false, false);
        if (!tiles) { /* (7.32) in a place that only the marks by tiles need */
            dkImageViewDefaults(&v[A_HIST], &g_pp.rims);
            dkImageDescriptorInitialize((DkImageDescriptor *)cpu + A_HIST, &v[A_HIST], false, false);
        }
    }
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS);
    dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    g_pl.shows = false; /* (sf437) on another queue, while the next frame may be at the fade's targets */
    pl_record(cb, true); /* (sf278) */
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 32u);
    dkCmdBufBindImageDescriptorSet(cb, gpu, FA_IMG_N);
    dkCmdBufBindSamplerDescriptorSet(cb, gpu + FA_O_SMP, 5u);
    dkCmdBufBindRasterizerState(cb, &g_ta.rs);
    dkCmdBufBindColorState(cb, &g_ta.cs);
    dkCmdBufBindColorWriteState(cb, &g_ta.cws);
    dkCmdBufBindDepthStencilState(cb, &g_ta.ds);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + FA_O_UBO, lean || tiles || body != 0.0f ? FA_O_TS - FA_O_UBO : 0x100u); /* (sf346) 72 floats at most; (sf357) 104 */
    const uint32_t w = (uint32_t)iw, h = (uint32_t)ih;
    const DkShader *p[2] = {tiles ? &g_fa.sh[FA_TILES] : &g_ta.sh[SH_VS], NULL};
    const DkImageView *t[1];
    ta_rect(cb, 0, 0, w, h);
    if (stands) { /* (sf352) nothing goes anywhere, and all of it as one: the last pass takes the picture as it is, and the interface over it */
        t[0] = &v[A_CELLS];
        dkCmdBufBindRenderTargets(cb, t, 1, NULL);
        dkCmdBufClearColorFloat(cb, 0, 0xF, 0.0f, 0.0f, 0.0f, 0.0f);
        t[0] = &v[A_EVEN];
        dkCmdBufBindRenderTargets(cb, t, 1, NULL);
        dkCmdBufClearColorFloat(cb, 0, 0xF, 1.0f, 0.0f, 0.0f, 0.0f);
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        for (uint32_t i = 3; i < 6u; i++) {
            dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 16u * i);
        }
    } else if (who && who->next && plate && !tiles && g_o2n_pp_stand && fa_same(ahead)) { /* (7.32) */
        fa_stand(cb, gpu, v, w, h, lean);
        g_fa.body = g_fa.body && !late;
        g_pp.still = still; /* until this picture is done */
    } else {
        fa_search(cb, gpu, v, w, h, nx, ny, corners, lean, plate, tiles, body != 0.0f, who != NULL);
        g_fa.body = tiles || (g_fa.body && !late);
    }
    if (kinds && !stands) { /* (sf361) which tiles go as one */
        const DkImageView *const tk[2] = {&v[A_KIND], &v[A_KIND2]};
        const DkShader *const pk[2] = {&g_ta.sh[SH_VS], &g_fa.sh[FA_KINDS]};
        const DkResHandle hk = FA_TEX(A_EVEN, 3);
        dkCmdBufBindRenderTargets(cb, tk, 2, NULL);
        ta_rect(cb, 0, 0, nx, ny);
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pk, 2);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &hk, 1);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image);
    }
    /* 4. the picture, the interface over it */
    DkGpuAddr mine = 0;
    if (in) { /* (sf416) who is where, first; then this picture's own sets again */
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        mine = pp_begin(cb, s, ahead, who_own, who_body, who);
        pp_rims(cb, mine); /* (7.32) */
        pp_who(cb, s, mine, who_body, true, pp_two() ? 1u : 3u, true);
        dkCmdBufBindImageDescriptorSet(cb, gpu, FA_IMG_N);
        dkCmdBufBindSamplerDescriptorSet(cb, gpu + FA_O_SMP, 5u);
        dkCmdBufBarrier(cb, DkBarrier_None, DkInvalidateFlags_Descriptors);
        dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + FA_O_UBO, lean || tiles || body != 0.0f ? FA_O_TS - FA_O_UBO : 0x100u);
        const DkResHandle whose = FA_TEX(A_FX, 0), rims = FA_TEX(A_HIST, 1);
        dkCmdBufBindTextures(cb, DkStage_Fragment, 9, &whose, 1);
        if (!tiles) { /* (7.32) */
            dkCmdBufBindTextures(cb, DkStage_Fragment, 20, &rims, 1);
        }
    }
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 96u);
    t[0] = to;
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    ta_rect(cb, 0, 0, g_fa.w, g_fa.h);
    p[1] = tiles ? &g_fa.sh[FA_OUTL] : plate ? &g_pl.sh[PL_OUT] : &g_fa.sh[FA_OUT];
    if (tiles) {
        const DkResHandle h9[3] = {FA_TEX(A_FX, 1), FA_TEX(A_HIST, 1), FA_TEX(A_VEL, 0)}; /* (sf362) the last: whose a pixel is, for their edge */
        dkCmdBufBindTextures(cb, DkStage_Fragment, 9, h9, 3);
        dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, gpu + FA_O_NUM + 0x100u, 0x100u);
    }
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p, 2);
    const DkResHandle h4[9] = {FA_TEX(A_CELLS, 0), FA_TEX(A_CLEAN, who && g_o2n_fa_mirror ? 4 : 1), FA_TEX(A_OLDER, 1), FA_TEX(A_EVEN, 0), FA_TEX(A_CELLS, 1), FA_TEX(A_MOTION, 0), FA_TEX(A_UI, 0), FA_TEX(A_WHITE, 0), FA_TEX(A_BEHIND, who && g_o2n_fa_mirror ? 4 : 1)};
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h4, plate ? 9u : 8u);
    const DkResHandle shown = FA_TEX(A_SHOWN, 0); /* (sf528) */
    dkCmdBufBindTextures(cb, DkStage_Fragment, 12, &shown, 1);
    if (kinds) { /* (sf361) a short module where all goes as one, the whole of a camera that stands included */
        const DkShader *const pp[2] = {stands ? &g_ta.sh[SH_VS] : &g_fa.sh[FA_TILES], &g_fa.sh[FA_PLAIN]};
        dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pp, 2);
        if (stands) {
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        } else {
            const DkShader *const pr[2] = {&g_fa.sh[FA_TILES], p[1]};
            const DkResHandle hp[2] = {FA_TEX(A_KIND, 0), FA_TEX(A_KIND, 2)}, hr = FA_TEX(A_KIND2, 0);
            dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, gpu + FA_O_NUM, 0x100u);
            dkCmdBufBindTextures(cb, DkStage_Vertex, 1, hp, 2);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, nx * ny * 6u, 1, 0, 0);
            dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, pr, 2);
            dkCmdBufBindTextures(cb, DkStage_Vertex, 1, &hr, 1);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, nx * ny * 6u, 1, 0, 0);
        }
    } else if (g_pp.still) { /* (7.32) */
        fa_still(cb, gpu, mine, p, lean & OWA_OUT ? &g_pp.sh[PP_OUT] : NULL, five, nx * ny * 6u);
    } else if (lean & OWA_OUT) {
        if (g_pull.on) {
            pp_out_pull(cb, p, five);
        } else {
            ow_draw(cb, p, in ? &g_pp.sh[PP_OUT] : &g_ow.sh[OWM_OUTP], five); /* (sf346), (sf416) */
        }
    } else {
        dkCmdBufDraw(cb, DkPrimitive_Triangles, corners, 1, 0, 0);
    }
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 112u);
    if (who) { /* (sf368) and people over it */
        dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        if (in) {
            pp_bind(cb, mine);
        } else {
            mine = pp_begin(cb, s, ahead, who_own, who_body, who);
            pp_rims(cb, mine); /* (7.32) */
        }
        pp_edge(cb, s, to, ahead, g_next.on && who->next && __atomic_load_n(&g_o2n_pp_next, __ATOMIC_RELAXED)); /* (sf377) */
        pp_people(cb, s, mine, who_body, to, true, in);
        pp_next(cb, s, to, ahead, who, who_own < 0.0f ? -who_own / (1.0f + who_own) : 1.0f); /* (7.32) own: so much of the way to the next frame is left, less than nothing */
    }
    g_pull.on = false; /* (a frame's own picture has seen all of its ground) */
    g_pp.still = false;
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, gpu + FA_O_TS + 16u);
}

static bool fa_there(void)
{
    return g_fa.left && !g_fa.stuck && g_fg.tmem && g_fg.w == g_ta.t3w && g_fg.h == g_ta.t3h;
}

/* (sf352) People between two poses. A frame's own picture goes to the screen at once, and the one after it is made of it: the world by the camera of the next frame, which is known. But where somebody's leg will be a sixtieth of a second later nobody
   knows, and at 30 frames a second a leg that swings is centimetres off: whoever walked shook at every second picture (a player, 12-24). So nothing is guessed any more: in the frame's own picture what moves by itself is drawn on its way from the pose
   before to this one, with the pictures after it it arrives. The world, the camera and whatever stands are shown as before, without a delay.
   Into the game's own list, right behind the upscaler's passes (in: what they were given) and before the interface: over the picture they have just drawn, of the same picture as it lies in g_fa.clean. own: less than 0; body: O2nAheadIn. */
bool o2n_fga_own(DkCmdBuf cb, const O2nTaau3In *in, float own, float body, const O2nPeople *who)
{
    static const float k_same[16] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    if (!fa_there()) {
        return false;
    }
    const uint32_t s = g_fa.slice;
    if (!fa_take(FA_OWN)) {
        return false;
    }
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    g_fa.body = false;
    if (who && g_pp.have && g_pp.told && g_pl.have && (g_pl.due || g_pl.there)) { /* (sf368) */
        pp_own(cb, s, &in->out, own, body, who);
    } else {
        fa_record(cb, s, &in->out, k_same, own, body, false, in, false, NULL);
    }
    dkCmdBufSignalFence(cb, &g_fa.fence[s], false);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    g_fa.armed[s] = true;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return true;
}

static uint64_t g_fa_ran; /* (sf473) when the last one went out */

/* (sf473) The game's queue waits for a picture ahead of time at its first draw. Where its list was there before that picture was done, the picture's time lies inside of the list's. The stamps are the card's own (FA_O_TS: 0 the start, behind the fences it waits for, 1 the end); any thread. */
uint64_t o2n_fga_within(uint64_t from, uint64_t to)
{
    uint64_t in = 0;
    if (!g_fa.have || g_fa.stuck || to <= from) {
        return 0;
    }
    const uint64_t most = (uint64_t)(g_o2n_fa_avg ? g_o2n_fa_avg : 4000u) * 6144u / 10u * 3u / 2u; /* where the card went to and fro between the two queues the stamps say more than the picture had */
    const uint8_t *const data = (const uint8_t *)dkMemBlockGetCpuAddr(g_fa.data);
    for (uint32_t s = 0; s < FA_SLICES; s++) {
        if (g_fa.held[s] == FA_OWN) {
            continue; /* in the game's own list: its work */
        }
        const volatile uint64_t *const t = (const volatile uint64_t *)(data + s * FA_SLICE + FA_O_TS);
        const uint64_t a = t[1], b = t[3], a_ = a > from ? a : from, b_ = b < to ? b : to;
        if (a && b > a && b_ > a_) {
            in += b_ - a_ < most ? b_ - a_ : most;
        }
    }
    return in;
}

uint32_t o2n_fga_costs(void)
{
    const uint64_t ran = __atomic_load_n(&g_fa_ran, __ATOMIC_RELAXED);
    return g_fa.have && !g_fa.stuck && ran && armGetSystemTick() - ran < 9600000ull ? g_o2n_fa_avg : 0u; /* half a second */
}

/* (sf500) ... of a camera that stands; until one was measured, as much as of one that moves. */
uint32_t o2n_fga_costs_still(void)
{
    const uint32_t moving = o2n_fga_costs(), calm = g_o2n_fa_calm;
    return calm && calm < moving ? calm : moving;
}

/* (sf584) The game's queue is idle and the game is about to throw things away: the pictures ahead of time draw people with the game's own index buffers, on a queue of
   their own, so they have to be through as well. Service thread. */
void o2n_fga_settle(void)
{
    for (uint32_t s = 0; s < FA_SLICES && g_fa.q && !g_fa.stuck; s++) {
        if (g_fa.armed[s] && g_fa.held[s] != FA_OWN) {
            dkFenceWait(&g_fa.fence[s], 50000000);
        }
    }
}

bool o2n_fga_run(const O2nAheadIn *in, DkFence *done)
{
    __atomic_store_n(&g_fa_ran, armGetSystemTick(), __ATOMIC_RELAXED);
    if (!fa_there()) {
        return false;
    }
    const uint32_t s = g_fa.slice;
    /* (sf352) The camera stands and people are where they are: the picture is the frame's own once more, with the interface of its time. Nothing has to be looked for then; and the rims of people who move stay whole. */
    const O2nPeople *who = g_pp.have && g_pp.told && g_pl.have && g_pl.there ? in->who : NULL; /* (sf368) */
    const float body = (g_fa.body || who) && g_pl.have && g_pl.there ? in->body : 0.0f; /* (sf353) the frame's own picture has left it, and the passes that go by it are those with the plate */
    bool stands = in->own == 0.0f && body == 0.0f && __atomic_load_n(&g_o2n_fa_stands, __ATOMIC_RELAXED);
    for (uint32_t i = 0; i < 16u && stands; i++) {
        const float d = in->ahead[i] - (i % 5u ? 0.0f : 1.0f);
        stands = d < 1e-6f && d > -1e-6f;
    }
    if (!fa_take(stands ? FA_STANDS : FA_AHEAD)) {
        return false;
    }
    g_o2n_fa_stood += stands;
    DkCmdBuf cb = in->cb ? in->cb : g_fa.cb;
    if (!in->cb) {
        dkCmdBufClear(cb);
        dkCmdBufAddMemory(cb, g_fa.data, s * FA_SLICE + FA_O_CMD, FA_CMD_SIZE);
    }
    for (uint32_t i = 0; i < in->waits; i++) {
        dkCmdBufWaitFence(cb, in->wait[i]);
    }
    dkCmdBufBindVtxAttribState(cb, NULL, 0); /* (the game's list keeps its own) */
    dkCmdBufBindVtxBufferState(cb, NULL, 0);
    ux_known(cb); /* (7.32) */
    fa_record(cb, s, &in->out, in->ahead, in->own, body, in->covered && !stands && (body == 0.0f || who), NULL, stands, stands ? NULL : who);
    const bool pack = (g_o2n_own_comp & OWN_COMP_WINDOW) != 0; /* (sf294) */
    if (!pack) {
        dkCmdBufSignalFence(cb, done, true);
    }
    dkCmdBufSignalFence(cb, &g_fa.fence[s], false);
    g_fa.armed[s] = true;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (in->cb) { /* (7.32) */
        g_fa.runs++;
        return true;
    }
    dkQueueSubmitCommands(g_fa.q, dkCmdBufFinishList(cb));
    if (pack) {
        o2n_dk_unpack(g_fa.q, in->out.pImage);
        dkQueueSignalFence(g_fa.q, done, true);
    }
    dkQueueFlush(g_fa.q);
    if (++g_fa.runs == 1u) {
        O2N_INFO("NVN: the first picture ahead of time, %ux%u out of a view of %ux%u", g_fa.w, g_fa.h, (uint32_t)g_fa.view[0], (uint32_t)g_fa.view[1]);
    }
    return true;
}

/* On this module's queue, between two of the game's lists. */
bool o2n_taau3_run(const DkFence *before, const O2nTaau3In *in, DkFence *done)
{
    if (!ta3_ok(in)) {
        return false;
    }
    const uint32_t s = ta_take();
    DkCmdBuf cb = g_ta.cb;
    dkCmdBufWaitFence(cb, (DkFence *)before);
    dkCmdBufBindVtxAttribState(cb, NULL, 0);
    dkCmdBufBindVtxBufferState(cb, NULL, 0);
    pl_record(cb, false); /* (sf278) where no picture ahead of time did it */
    ta_begin(s);
    ta3_passes(cb, s, in);
    dkCmdBufSignalFence(cb, done, true); /* (sf153's no-flush signal changed nothing, exp294) */
    dkCmdBufSignalFence(cb, &g_ta.fence[s], false);
    g_ta.armed[s] = true;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    dkQueueSubmitCommands(g_ta.q, dkCmdBufFinishList(cb));
    dkQueueFlush(g_ta.q);
    return true;
}

/* P3R fork (sf162): the same passes recorded into the game's own list cb, where its FUpscalePS draw stands: no second channel
   (its two switches took 0.19 ms of the GPU a frame, exp293), no submit in the middle of the frame. The caller puts the game's
   graphics state back after it (nvn_dk.c own_end); the vertex input stays the game's (the full-screen triangle's shader reads
   none). The slice's fence is signalled in the same list. */
bool o2n_taau3_record(DkCmdBuf cb, const O2nTaau3In *in)
{
    if (!ta3_ok(in)) {
        return false;
    }
    const uint32_t s = ta_slice(true);
    pl_record(cb, false); /* (sf278) where no picture ahead of time did it */
    ta_states(cb, s);
    if (fg_runs(in)) {
        fg_clear(cb, in); /* (sf163) before the barrier the passes start with */
    }
    /* Everything drawn so far is done with the game's descriptor pools and with what the passes read. */
    dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    ta3_passes(cb, s, in);
    dkCmdBufSignalFence(cb, &g_ta.fence[s], false);
    g_ta.armed[s] = true;
    g_ta.w_inl++;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return true;
}

/* ---- v4: the notes' learned upscaler (P3R fork, sf87; notes/upscaler/learned/BINDINGS.md) --------------- */

/* Its files on the card, next to the game's: <dir>/upscaler/v4_pass1.dksh, v4_pass2.dksh, v4_table.rgba8 (8x8x8 RGBA8,
   2048 bytes, x fastest, then y, then z), v4_table2.rg8 (the same in RG8, 1024 bytes). */
#define T4_TAB 8u
static bool g_taau_v5; /* (sf92) gpu_taau4 = v5 */

static uint8_t *ta4_read(const char *name, size_t *n)
{
    char path[O2N_PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/upscaler/%s", o2n_nvn_game_dir(), name) >= (int)sizeof(path)) {
        return NULL;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        O2N_ERR("NVN: taau v4: no %s", path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = size > 0 && size < (1l << 20) ? malloc((size_t)size) : NULL;
    if (!b || fread(b, 1, (size_t)size, f) != (size_t)size) {
        free(b);
        b = NULL;
        O2N_ERR("NVN: taau v4: %s could not be read", path);
    }
    fclose(f);
    *n = b ? (size_t)size : 0;
    return b;
}

/* A pixel shader module's render targets: the nibbles set in its program header's output map (SPH word 18). */
static uint32_t ta4_targets_written(const uint8_t *m)
{
    uint32_t h[6];
    memcpy(h, m, sizeof(h));
    uint32_t prog[2];
    memcpy(prog, m + h[4], sizeof(prog));
    uint32_t omap;
    memcpy(&omap, m + h[2] + prog[1] + 18u * 4u, 4);
    uint32_t n = 0;
    for (uint32_t i = 0; i < 8; i++) {
        n += ((omap >> (4u * i)) & 0xFu) != 0;
    }
    return n;
}

/* (sf123) Whether an optional module's file is there, asked quietly (ta4_read logs a missing file as an error). */
static bool df_exists(const char *name)
{
    char path[O2N_PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/upscaler/%s", o2n_nvn_game_dir(), name) >= (int)sizeof(path)) {
        return false;
    }
    FILE *f = fopen(path, "rb");
    if (f) {
        fclose(f);
    }
    return f != NULL;
}

/* (sf121, sf123 for module i) One module into g_df.code[i] and g_df.sh[i]. Its file stays allocated: the shader's control
   part points into it. */
static bool df_load(uint32_t i)
{
    size_t n = 0;
    uint8_t *m = ta4_read(k_df_files[i], &n);
    uint32_t h[6] = {0, 0, 0, 0, 0, 0};
    if (m && n >= sizeof(h)) {
        memcpy(h, m, sizeof(h));
    }
    const bool ok = m && h[0] == 0x48534B44u && (uint64_t)h[2] + h[3] <= n && h[3] && h[5] == 1 &&
                    ta4_targets_written(m) == 1u;
    if (!ok) {
        O2N_ERR("NVN: taau v3: %s is missing or not one pixel shader with one output", k_df_files[i]);
        free(m);
        return false;
    }
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(h[3] + DK_SHADER_CODE_UNUSABLE_SIZE, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    g_df.code[i] = o2n_nvn_memblock(&mm);
    if (!g_df.code[i]) {
        O2N_ERR("NVN: taau v3: no code block for %s", k_df_files[i]);
        free(m);
        return false;
    }
    memcpy(dkMemBlockGetCpuAddr(g_df.code[i]), m + h[2], h[3]);
    DkShaderMaker sm;
    dkShaderMakerDefaults(&sm, g_df.code[i], 0);
    sm.control = m;
    const uint32_t e0 = o2n_nvn_dk_errors();
    dkShaderInitialize(&g_df.sh[i], &sm);
    if (o2n_nvn_dk_errors() != e0 || !dkShaderIsValid(&g_df.sh[i])) {
        O2N_ERR("NVN: taau v3: deko3d refused %s", k_df_files[i]);
        return false; /* m stays: the shader may point into it */
    }
    g_df.have[i] = true;
    O2N_INFO("NVN: taau v3: defade module %u set up: %s, %u bytes of code", i, k_df_files[i], h[3]);
    return true;
}

/* (sf129) Pass 1's register-cap modules, once: each file in upscaler/ that is there. Service thread. */
static void p1_prepare(void)
{
    if (g_p1.tried) {
        return;
    }
    g_p1.tried = true;
    const uint32_t want = ta4_targets_written(taau3p1m_fsh_dksh);
    for (uint32_t i = 1; i < P1_MODS; i++) {
        if (!df_exists(k_p1_files[i])) {
            continue;
        }
        size_t n = 0;
        uint8_t *m = ta4_read(k_p1_files[i], &n);
        uint32_t h[6] = {0, 0, 0, 0, 0, 0};
        if (m && n >= sizeof(h)) {
            memcpy(h, m, sizeof(h));
        }
        if (!m || h[0] != 0x48534B44u || (uint64_t)h[2] + h[3] > n || !h[3] || h[5] != 1 ||
            ta4_targets_written(m) != want) {
            O2N_ERR("NVN: taau v3: %s is not one pixel shader writing %u targets", k_p1_files[i], want);
            free(m);
            continue;
        }
        DkMemBlockMaker mm;
        dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(h[3] + DK_SHADER_CODE_UNUSABLE_SIZE, DK_MEMBLOCK_ALIGNMENT));
        mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
        g_p1.code[i] = o2n_nvn_memblock(&mm);
        if (!g_p1.code[i]) {
            O2N_ERR("NVN: taau v3: no code block for %s", k_p1_files[i]);
            free(m);
            continue;
        }
        g_p1.mod[i] = m;
        memcpy(dkMemBlockGetCpuAddr(g_p1.code[i]), m + h[2], h[3]);
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm, g_p1.code[i], 0);
        sm.control = m;
        const uint32_t e0 = o2n_nvn_dk_errors();
        dkShaderInitialize(&g_p1.sh[i], &sm);
        if (o2n_nvn_dk_errors() != e0 || !dkShaderIsValid(&g_p1.sh[i])) {
            O2N_ERR("NVN: taau v3: deko3d refused %s", k_p1_files[i]);
            continue;
        }
        g_p1.have[i] = true;
        O2N_INFO("NVN: taau v3: pass 1 module %u set up: %s, %u bytes of code (picked by g_o2n_p1_pick)", i,
                 k_p1_files[i], h[3]);
    }
}

/* (sf121) defade: its modules once (after v3's set-up), and its target for the colour's size and format. False: v3 reads
   the game's colour as before. Service thread. */
static bool df_prepare(const O2nTaau3In *in)
{
    if (!g_df_mode || g_df.failed) {
        return false;
    }
    if (!g_df.tried) {
        g_df.tried = true;
        if (!df_load(0)) {
            O2N_ERR("NVN: taau v3: no defade");
            g_df.failed = true;
            return false;
        }
        for (uint32_t i = 1; i < DF_MODS; i++) { /* (sf123) the others only when their files are there */
            if (df_exists(k_df_files[i])) {
                (void)df_load(i);
            }
        }
        g_df.ready = true;
        O2N_INFO("NVN: taau v3: defade set up; %s",
                 g_o2n_defade_on ? "on" : "off until switched on (gpu_taau3_defade loaded)");
    }
    if (!g_df.ready || !in->color_fmt) {
        return false;
    }
    if ((in->col_w && in->col_w != g_ta.t3w) || (in->col_h && in->col_h != g_ta.t3h)) {
        return false; /* (sf264) its target stands in for the game's picture, and the passes look into that by the size of the scene's textures */
    }
    if (!g_df.tmem || g_df.w != g_ta.t3w || g_df.h != g_ta.t3h || g_df.fmt != in->color_fmt) {
        if (g_df.tmem) {
            ta_idle(); /* the last passes may still read it */
            dkMemBlockDestroy(g_df.tmem);
            g_df.tmem = NULL;
        }
        DkImageLayout l;
        if (!ta_layout(g_ta.t3w, g_ta.t3h, (DkImageFormat)in->color_fmt, &l)) {
            O2N_ERR("NVN: taau v3: defade: no render target of format %u; no defade", in->color_fmt);
            g_df.failed = true;
            return false;
        }
        const uint32_t size = ta_align((uint32_t)dkImageLayoutGetSize(&l), DK_MEMBLOCK_ALIGNMENT);
        if (ta_free_mib() < TA_MIN_FREE_MIB + (size >> 20)) {
            return false;
        }
        DkMemBlockMaker mm;
        dkMemBlockMakerDefaults(&mm, g_nvn.dev, size);
        mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
        g_df.tmem = o2n_nvn_memblock(&mm);
        if (!g_df.tmem) {
            return false;
        }
        dkImageInitialize(&g_df.img, &l, g_df.tmem, 0);
        g_df.w = g_ta.t3w;
        g_df.h = g_ta.t3h;
        g_df.fmt = in->color_fmt;
        O2N_INFO("NVN: taau v3: defade's target %ux%u (format %u), %u KiB", g_df.w, g_df.h, g_df.fmt, size >> 10);
    }
    return in->in_x + in->in_w <= g_df.w && in->in_y + in->in_h <= g_df.h;
}

/* The two passes and the tables, once (after v3's set-up: the queue, the data block, the samplers). */
static bool ta4_setup(void)
{
    const char *const vn = g_ta.v5 ? "v5" : "v4"; /* (sf92) */
    size_t n1 = 0, n2 = 0, nt = 0, nt2 = 0;
    g_ta.mod4[0] = ta4_read(g_ta.v5 ? "v5_pass1.dksh" : "v4_pass1.dksh", &n1);
    g_ta.mod4[1] = ta4_read(g_ta.v5 ? "v5_pass2.dksh" : "v4_pass2.dksh", &n2);
    uint8_t *tab = g_ta.v5 ? NULL : ta4_read("v4_table.rgba8", &nt);
    uint8_t *tab2 = g_ta.v5 ? NULL : ta4_read("v4_table2.rg8", &nt2);
    bool ok = g_ta.mod4[0] && g_ta.mod4[1] &&
              (g_ta.v5 || (tab && tab2 && nt == T4_TAB * T4_TAB * T4_TAB * 4u && nt2 == T4_TAB * T4_TAB * T4_TAB * 2u));
    uint32_t ctl[2] = {0, 0}, csz[2] = {0, 0}, off[2] = {0, 0}, total = 0;
    for (uint32_t i = 0; ok && i < 2; i++) {
        uint32_t h[6];
        memcpy(h, g_ta.mod4[i], sizeof(h));
        const size_t n = i ? n2 : n1;
        ok = h[0] == 0x48534B44u && (uint64_t)h[2] + h[3] <= n && h[3] && h[5] == 1;
        ctl[i] = h[2];
        csz[i] = h[3];
        off[i] = total;
        total = ta_align(total + h[3], DK_SHADER_CODE_ALIGNMENT);
    }
    const uint32_t rt1 = ok ? ta4_targets_written(g_ta.mod4[0]) : 0, rt2 = ok ? ta4_targets_written(g_ta.mod4[1]) : 0;
    if (ok && !(((rt1 == 6 && !g_ta.v5) || rt1 == 7) && rt2 == 3)) {
        O2N_ERR("NVN: taau %s: pass 1 writes %u targets (%s expected), pass 2 %u (3 expected)", vn, rt1,
                g_ta.v5 ? "7" : "6 or 7", rt2);
        ok = false;
    }
    if (!ok) {
        O2N_ERR("NVN: taau %s: its files are missing or not what its binding sheet says; the game's path stays", vn);
        free(tab);
        free(tab2);
        return false;
    }
    g_ta.turn4 = rt1 == 7;
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, ta_align(total + DK_SHADER_CODE_UNUSABLE_SIZE, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    g_ta.code4 = o2n_nvn_memblock(&mm);
    if (!g_ta.code4) {
        O2N_ERR("NVN: taau v4: no code block (0x%x)", total);
        free(tab);
        free(tab2);
        return false;
    }
    uint8_t *code = dkMemBlockGetCpuAddr(g_ta.code4);
    const uint32_t e0 = o2n_nvn_dk_errors();
    for (uint32_t i = 0; i < 2; i++) {
        memcpy(code + off[i], g_ta.mod4[i] + ctl[i], csz[i]);
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm, g_ta.code4, off[i]);
        sm.control = g_ta.mod4[i];
        dkShaderInitialize(&g_ta.sh4[i], &sm);
        if (o2n_nvn_dk_errors() != e0 || !dkShaderIsValid(&g_ta.sh4[i])) {
            O2N_ERR("NVN: taau v4: deko3d refused pass %u", i + 1);
            free(tab);
            free(tab2);
            return false;
        }
    }
    if (g_ta.v5) {
        O2N_INFO("NVN: taau v5: the learned passes are set up (pass 1 writes 7 targets, pass 2 three)");
        return true;
    }
    /* The tables wait in the self-check's area until the targets' block exists (ta_targets4 copies them up). */
    memcpy(ta_cpu(TA_O_TEST + TA_T_TAB), tab, nt);
    memcpy(ta_cpu(TA_O_TEST + TA_T_TAB + 2048u), tab2, nt2);
    free(tab);
    free(tab2);
    O2N_INFO("NVN: taau v4: the learned passes are set up (pass 1 writes %u targets%s, pass 2 three); tables 8x8x8",
             rt1, g_ta.turn4 ? ", the edge direction included" : "");
    return true;
}

static uint32_t ta4_max(uint32_t a, uint32_t b)
{
    return a > b ? a : b;
}

/* v4's targets: the input side at the scene texture's size (tw x th: motion RG16F, the box in two RGB10A2, depth R16F
   two in turn, guide RGBA8, smoothed colour RGB10A2, edge direction RG8 when pass 1 writes it), the output side at the
   output's (history RGB10A2 and memory RGBA8, each two in turn), and the two 3-D tables; made once, for the first sizes
   (a later larger or other output size is refused), and again once if made ahead for other sizes. */
static bool ta_targets4(uint32_t tw, uint32_t th, uint32_t ow, uint32_t oh)
{
    if (g_ta.tmem4) {
        const bool fits = tw <= g_ta.t4w && th <= g_ta.t4h && ow == g_ta.o4w && oh == g_ta.o4h;
        if (fits || !g_ta.reserved4) {
            return fits;
        }
        O2N_INFO("NVN: taau v4: the targets made ahead (%ux%u, output %ux%u) do not fit %ux%u, output %ux%u: made "
                 "again",
                 g_ta.t4w, g_ta.t4h, g_ta.o4w, g_ta.o4h, tw, th, ow, oh);
        dkMemBlockDestroy(g_ta.tmem4);
        g_ta.tmem4 = NULL;
        g_ta.reserved4 = false;
    }
    DkImageLayout lm, lb, ld, lg, lt, lh, lmem, ltab, ltab2;
    if (!ta_layout(tw, th, DkImageFormat_RG16_Float, &lm) || !ta_layout(tw, th, DkImageFormat_RGB10A2_Unorm, &lb) ||
        !ta_layout(tw, th, DkImageFormat_R16_Float, &ld) || !ta_layout(tw, th, DkImageFormat_RGBA8_Unorm, &lg) ||
        !ta_layout(tw, th, DkImageFormat_RG8_Unorm, &lt) || !ta_layout(ow, oh, DkImageFormat_RGB10A2_Unorm, &lh) ||
        !ta_layout(ow, oh, g_ta.v5 ? DkImageFormat_R8_Unorm : DkImageFormat_RGBA8_Unorm, &lmem)) {
        return false;
    }
    DkImageLayoutMaker tm;
    dkImageLayoutMakerDefaults(&tm, g_nvn.dev);
    tm.type = DkImageType_3D;
    tm.format = DkImageFormat_RGBA8_Unorm;
    tm.dimensions[0] = tm.dimensions[1] = tm.dimensions[2] = T4_TAB;
    dkImageLayoutInitialize(&ltab, &tm);
    tm.format = DkImageFormat_RG8_Unorm;
    dkImageLayoutInitialize(&ltab2, &tm);
    const DkImageLayout *all[9] = {&lm, &lb, &ld, &lg, &lt, &lh, &lmem, &ltab, &ltab2};
    uint32_t a = 0;
    for (uint32_t i = 0; i < 9; i++) {
        a = ta4_max(a, dkImageLayoutGetAlignment(all[i]));
    }
    uint32_t sz[9];
    for (uint32_t i = 0; i < 9; i++) {
        sz[i] = ta_align((uint32_t)dkImageLayoutGetSize(all[i]), a);
    }
    /* motion, box x2, depth x2, guide, smoothed (as the box), turn, history x2, memory x2, the tables; (sf92) v5: the
       turn's place is the state, two in turn, and there are no tables */
    const uint32_t total = ta_align(sz[0] + 3u * sz[1] + 2u * sz[2] + sz[3] +
                                        (g_ta.v5 ? 2u * sz[4] : g_ta.turn4 ? sz[4] : 0u) + 2u * sz[5] + 2u * sz[6] +
                                        (g_ta.v5 ? 0u : sz[7] + sz[8]),
                                    DK_MEMBLOCK_ALIGNMENT);
    const uint64_t free_mib = ta_free_mib();
    if (free_mib < TA_MIN_FREE_MIB + (total >> 20)) {
        O2N_ERR("NVN: taau v4: %u KiB of targets with %lu MiB free (%u MiB must stay free); the game's path stays",
                total >> 10, (unsigned long)free_mib, TA_MIN_FREE_MIB);
        return false;
    }
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, total);
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_ta.tmem4 = o2n_nvn_memblock(&mm);
    if (!g_ta.tmem4) {
        O2N_ERR("NVN: taau v4: no memory for the targets (%u KiB); the game's path stays", total >> 10);
        return false;
    }
    uint32_t o = 0;
    dkImageInitialize(&g_ta.m4, &lm, g_ta.tmem4, o);
    dkImageInitialize(&g_ta.bmin4, &lb, g_ta.tmem4, o += sz[0]);
    dkImageInitialize(&g_ta.bmax4, &lb, g_ta.tmem4, o += sz[1]);
    dkImageInitialize(&g_ta.smooth4, &lb, g_ta.tmem4, o += sz[1]);
    dkImageInitialize(&g_ta.dep4[0], &ld, g_ta.tmem4, o += sz[1]);
    dkImageInitialize(&g_ta.dep4[1], &ld, g_ta.tmem4, o += sz[2]);
    dkImageInitialize(&g_ta.guide4, &lg, g_ta.tmem4, o += sz[2]);
    o += sz[3];
    if (g_ta.turn4) {
        dkImageInitialize(&g_ta.turnimg4, &lt, g_ta.tmem4, o);
        o += sz[4];
    }
    if (g_ta.v5) {
        dkImageInitialize(&g_ta.state52, &lt, g_ta.tmem4, o);
        o += sz[4];
    }
    dkImageInitialize(&g_ta.hist4[0], &lh, g_ta.tmem4, o);
    dkImageInitialize(&g_ta.hist4[1], &lh, g_ta.tmem4, o += sz[5]);
    dkImageInitialize(&g_ta.mem4[0], &lmem, g_ta.tmem4, o += sz[5]);
    dkImageInitialize(&g_ta.mem4[1], &lmem, g_ta.tmem4, o += sz[6]);
    if (!g_ta.v5) {
        dkImageInitialize(&g_ta.tab4, &ltab, g_ta.tmem4, o += sz[6]);
        dkImageInitialize(&g_ta.tab24, &ltab2, g_ta.tmem4, o += sz[7]);
        /* The tables up from the staging area, on our queue, waited for. */
        DkCmdBuf cb = g_ta.cb;
        dkCmdBufClear(cb);
        dkCmdBufAddMemory(cb, g_ta.data, 0, TA_CMD_SIZE);
        DkImageView tv;
        const DkImageRect r = {0, 0, 0, T4_TAB, T4_TAB, T4_TAB};
        const DkCopyBuf s1 = {ta_gpu(TA_O_TEST + TA_T_TAB), 0, 0}, s2 = {ta_gpu(TA_O_TEST + TA_T_TAB + 2048u), 0, 0};
        dkImageViewDefaults(&tv, &g_ta.tab4);
        dkCmdBufCopyBufferToImage(cb, &s1, &tv, &r, 0);
        dkImageViewDefaults(&tv, &g_ta.tab24);
        dkCmdBufCopyBufferToImage(cb, &s2, &tv, &r, 0);
        dkQueueSubmitCommands(g_ta.q, dkCmdBufFinishList(cb));
        dkQueueWaitIdle(g_ta.q);
    }
    g_ta.dcur4 = g_ta.hcur4 = g_ta.mcur4 = g_ta.scur5 = 0;
    g_ta.new4 = true;
    g_ta.t4w = tw;
    g_ta.t4h = th;
    g_ta.o4w = ow;
    g_ta.o4h = oh;
    if (g_ta.v5) {
        O2N_INFO("NVN: taau v5: targets for %ux%u (motion, box, depth x2, answers, smoothed, state x2) and %ux%u (history "
                 "x2, weight x2): %u KiB",
                 tw, th, ow, oh, total >> 10);
    } else {
        O2N_INFO("NVN: taau v4: targets for %ux%u (motion, box, depth x2, guide, smoothed%s) and %ux%u (history x2, "
                 "memory x2), the tables: %u KiB",
                 tw, th, g_ta.turn4 ? ", edge direction" : "", ow, oh, total >> 10);
    }
    return true;
}

void o2n_taau4_use_v5(void)
{
    g_taau_v5 = true;
}

bool o2n_taau4_ready(uint32_t tex_w, uint32_t tex_h, uint32_t out_w, uint32_t out_h)
{
    g_ta.v5 = g_taau_v5; /* (sf92) kept outside g_ta: the device's end clears that */
    if (!g_ta.tried) {
        g_ta.tried = true;
        g_ta.ready = ta_setup();
    }
    if (g_ta.ready && !g_ta.tried4) {
        g_ta.tried4 = true;
        g_ta.ready4 = ta4_setup();
    }
    return g_ta.ready && g_ta.ready4 && !g_ta.stuck && ta_targets4(tex_w, tex_h, out_w, out_h);
}

/* As o2n_taau3_reserve, for v4. */
bool o2n_taau4_reserve(uint32_t w, uint32_t h)
{
    if (g_ta.tmem4 || !o2n_taau4_ready(w, h, w, h)) {
        return false;
    }
    g_ta.reserved4 = true;
    O2N_INFO("NVN: taau v4: set up and targets made ahead at the device's start (%ux%u)", w, h);
    return true;
}

bool o2n_taau4_run(const DkFence *before, const O2nTaau3In *in, DkFence *done)
{
    if (!g_ta.ready || !g_ta.ready4 || g_ta.stuck || !g_ta.tmem4 || !in->in_w || !in->in_h || in->in_w > g_ta.t4w ||
        in->in_h > g_ta.t4h || in->out_w != g_ta.o4w || in->out_h != g_ta.o4h || in->ox1 <= in->ox0 ||
        in->oy1 <= in->oy0 || in->ox1 > in->out_w || in->oy1 > in->out_h || !in->view || in->view_size < 160u * 16u) {
        if (g_ta.prepared && !g_ta.stuck) {
            ta_free(g_ta.slice);
            g_ta.prepared = false;
        }
        return false;
    }
    g_ta.reserved4 = false; /* in use from here on */
    const uint32_t s = ta_take();
    DkCmdBuf cb = g_ta.cb;
    dkCmdBufWaitFence(cb, (DkFence *)before);
    const uint32_t dc = g_ta.dcur4, dp = dc ^ 1u, hc = g_ta.hcur4, hp = hc ^ 1u, mc = g_ta.mcur4, mp = mc ^ 1u;
    DkImageView vm, vbn, vbx, vdc, vdp, vg, vs, vt, vhc, vhp, vmc, vmp, vtab, vtab2;
    dkImageViewDefaults(&vm, &g_ta.m4);
    dkImageViewDefaults(&vbn, &g_ta.bmin4);
    dkImageViewDefaults(&vbx, &g_ta.bmax4);
    dkImageViewDefaults(&vdc, &g_ta.dep4[dc]);
    dkImageViewDefaults(&vdp, &g_ta.dep4[dp]);
    dkImageViewDefaults(&vg, &g_ta.guide4);
    dkImageViewDefaults(&vs, &g_ta.smooth4);
    const uint32_t sc = g_ta.scur5, sp = sc ^ 1u; /* (sf92) v5's state: the one written this frame, last frame's */
    DkImageView vsp;
    dkImageViewDefaults(&vsp, sp ? &g_ta.state52 : &g_ta.turnimg4);
    dkImageViewDefaults(&vt, g_ta.v5 ? (sc ? &g_ta.state52 : &g_ta.turnimg4)
                                     : g_ta.turn4 ? &g_ta.turnimg4 : &g_ta.guide4);
    dkImageViewDefaults(&vhc, &g_ta.hist4[hc]);
    dkImageViewDefaults(&vhp, &g_ta.hist4[hp]);
    dkImageViewDefaults(&vmc, &g_ta.mem4[mc]);
    dkImageViewDefaults(&vmp, &g_ta.mem4[mp]);
    /* Pass 1 reads descriptors 0..5 (binding i = descriptor i; 3 and 4 are unused there), pass 2 reads 6..16. (sf92)
       v5: pass 1 also reads 17..19 (bindings 6..8: last frame's picture, weight and state), pass 2's two tables and the
       edge direction (11, 12, 16) are nothing it reads: any live image stands there. */
    if (g_ta.v5) {
        dkImageViewDefaults(&vtab, &g_ta.guide4);
        dkImageViewDefaults(&vtab2, &g_ta.guide4);
    } else {
        dkImageViewDefaults(&vtab, &g_ta.tab4);
        dkImageViewDefaults(&vtab2, &g_ta.tab24);
    }
    DkImageDescriptor *d = (DkImageDescriptor *)ta_cpu(s * TA_SLICE + TA_O_IMG);
    const DkImageView *dv[20] = {&in->color, &in->depth, &in->velocity, &in->depth, &in->stencil, &vdp,
                                 &vm,        &in->color, &vbn,          &vbx,       &vhp,         &vtab,
                                 &vtab2,     &vg,        &vs,           &vmp,       g_ta.v5 ? &vg : &vt,
                                 &vhp,       &vmp,       &vsp};
    for (uint32_t i = 0; i < (g_ta.v5 ? 20u : 17u); i++) {
        dkImageDescriptorInitialize(&d[i], dv[i], false, false);
    }
    volatile float *u = (volatile float *)ta_cpu(s * TA_SLICE + TA_O_UBO);
    u[0] = (float)in->out_w;
    u[1] = (float)in->out_h;
    u[2] = 1.0f / (float)in->out_w;
    u[3] = 1.0f / (float)in->out_h;
    u[4] = in->fresh || g_ta.new4 ? 1.0f : 0.0f; /* FLAGS.x: start over */
    u[5] = u[6] = u[7] = 0.0f;
    g_ta.new4 = false;
    ta_begin(s);
    const DkGpuAddr tsg = ta_gpu(s * TA_SLICE + TA_O_TS);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, in->view, in->view_size);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 1, ta_gpu(s * TA_SLICE + TA_O_UBO), TA_UBO_SIZE);
    /* Pass 1, over the input view: motion, the box, depth, guide, smoothed colour (and the edge direction). */
    const DkImageView *t1[7] = {&vm, &vbn, &vbx, &vdc, &vg, &vs, &vt};
    dkCmdBufBindRenderTargets(cb, t1, g_ta.turn4 ? 7u : 6u, NULL);
    ta_rect(cb, 0, 0, in->in_w, in->in_h);
    const DkShader *p1[2] = {&g_ta.sh[SH_VS], &g_ta.sh4[0]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p1, 2);
    const DkResHandle h1[9] = {dkMakeTextureHandle(0, 0),  dkMakeTextureHandle(1, 0),  dkMakeTextureHandle(2, 0),
                               dkMakeTextureHandle(3, 0),  dkMakeTextureHandle(4, 0),  dkMakeTextureHandle(5, 0),
                               dkMakeTextureHandle(17, 1), dkMakeTextureHandle(18, 1), dkMakeTextureHandle(19, 1)};
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h1, g_ta.v5 ? 9 : 6); /* (sf92) v5: 6..8 bilinear, clamped */
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg + 16);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    /* Pass 2, over the output rectangle: the picture into the draw's target, history and memory next to it. */
    const DkImageView *t2[3] = {&in->out, &vhc, &vmc};
    dkCmdBufBindRenderTargets(cb, t2, 3, NULL);
    ta_rect(cb, in->ox0, in->oy0, in->ox1 - in->ox0, in->oy1 - in->oy0);
    const DkShader *p2[2] = {&g_ta.sh[SH_VS], &g_ta.sh4[1]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, p2, 2);
    DkResHandle h2[11];
    h2[0] = dkMakeTextureHandle(6, 0); /* motion: point */
    for (uint32_t i = 1; i < 11; i++) {
        h2[i] = dkMakeTextureHandle(6u + i, 1); /* the rest: bilinear (trilinear for the tables), clamped */
    }
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h2, 11);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    dkCmdBufReportCounter(cb, DkCounter_Timestamp, tsg + 32);
    dkCmdBufSignalFence(cb, done, true); /* (sf153's no-flush signal changed nothing, exp294) */
    dkCmdBufSignalFence(cb, &g_ta.fence[s], false);
    g_ta.armed[s] = true;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    dkQueueSubmitCommands(g_ta.q, dkCmdBufFinishList(cb));
    dkQueueFlush(g_ta.q);
    g_ta.dcur4 = dp;
    g_ta.hcur4 = hp;
    g_ta.mcur4 = mp;
    g_ta.scur5 = sp;
    g_ta.runs4++;
    g_ta.w_runs++;
    if (g_ta.runs4 == 1) {
        O2N_INFO("NVN: taau %s: first run: input view %ux%u (targets %ux%u), output %u,%u to %u,%u of %ux%u",
                 g_ta.v5 ? "v5" : "v4", in->in_w, in->in_h, g_ta.t4w, g_ta.t4h, in->ox0, in->oy0, in->ox1, in->oy1, in->out_w, in->out_h);
    }
    return true;
}
