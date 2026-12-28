#pragma once

/*
 * Graphics: the game's SDK graphics API, implemented on the Switch 1 stack.
 *
 * gfx.c holds the hooks the game calls. They run on game threads, so they use
 * no libnx state (see GAME_THREAD_OBJS in app/Makefile). Work that needs libnx
 * (nvdrv, vi, binder) is handed to the graphics service thread
 * (gfx_service.c) through a one-request mailbox and waited for.
 *
 * nv and nn::vi run for real on the application's own Switch 1 layer; NVN is
 * implemented in nvn.c and nvn_dk.c.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "o2n/hook.h"

/* Operations of the service thread. */
enum {
    O2N_GFX_OP_NONE = 0,
    /* Present solid frames of colour arg0 (0xRRGGBB), brightening over
       arg1 milliseconds, on the current layer. Returns the first failing
       result. */
    O2N_GFX_OP_SHOW,
    /* Create the game's layer through the game's own ISelfController and
       make it the current layer (once; later calls return 0). */
    O2N_GFX_OP_OPEN_LAYER,
    /* Call arg0 (O2nGfxFn) with arg1 on the service thread and return its
       result: the NVN layer's work that needs libnx (gfx_nvn*.c). */
    O2N_GFX_OP_RUN,
};

typedef uint32_t (*O2nGfxFn)(void *ctx);

#define O2N_GFX_SHOW_TIMEOUT_MS 5000u
#define O2N_GFX_OPEN_TIMEOUT_MS 5000u

typedef struct {
    bool ready;      /* service thread up and the framebuffer configured */
    void *window;    /* NWindow of the game's layer, once open */
    uint32_t frames; /* frames presented so far (service thread) */
    bool overlay;        /* overlay setting: status strip over the game's picture */
    uint32_t fps_limit;  /* fps_limit setting: presents a second at most, 0 = off */
    /* P3R fork, game.ini fps_adaptive: the lower rate presents drop to while frames keep missing fps_limit's
       interval (nvn.c present_limit; 0 = off), and the GPU time of the last timed frame in microseconds
       (nvn_dk.c fp_read, service thread). */
    uint32_t fps_low;
    uint32_t gpu_frame_us;
    /* P3R fork (sf107): the GPU time of the runtime's own upscaler passes in the last frame read, which gpu_frame_us leaves
       out, and how many frames were read so far (nvn_taau.c ta_free). */
    uint32_t own_frame_us;
    uint32_t own_frames;
    uint32_t sharp_set;   /* P3R fork (sf108): the slim pass 2's sharpening in thousandths + 1; 0: the 0.3 it was made with */
    uint32_t fps_counter; /* P3R fork (sf108): the port menu's frame counter is shown (nvn_dk.c fpc_draw) */
    uint32_t docked_output; /* docked_output setting: 1080 or 720 */
    /* Present upscaler (o2n/upscale.h O2N_UP_*; upscaling setting, games
       without their own): 0 the 2D engine's bilinear stretch. */
    uint32_t upscale;
    /* Scene upscaler (o2n/upscale.h O2N_UP_*; upscaling setting, games with
       scene_upscale): runs in place of the game's stretch of its scene to
       the picture (nvn_dk.c scene_stretch). 0: the game's own stretch. */
    uint32_t scene_upscale;
    /* scene_fxaa: the runtime's FXAA on the scene before its upscale, in
       the DLSS stand-in (nvn_dk.c dlss_upscale) and in place of the game's
       stretch (nvn_dk.c scene_stretch). */
    bool scene_fxaa;
    bool diagnostics;   /* diagnostics setting: rendering dumps on fixed frames */
    bool draw_timing;    /* draw_timing setting: GPU time by draw in sampled frames */
    bool draw_dump_sticks; /* draw_dump_sticks setting: both sticks start a draw dump */
    uint64_t record_buf; /* video_capture: the recording buffer set aside at boot, 0 if none */
    uint64_t limit_ticks; /* fps_limit: ticks the presenting thread slept so far */
    /* present_pacing: ticks the presenting thread slept after presents so
       far (in limit_ticks too), the presents it slept after, its sleep now
       (microseconds) and how many times it halved the sleep so far. */
    uint64_t pace_ticks, pace_presents;
    uint32_t pace_now_us, pace_backoffs;
    /* The service thread's last wait for a swapchain image in a game
       present (ticks), and how many such waits there were so far (nvn_dk.c
       present_frame; present pacing reads them). */
    uint64_t acq_wait;
    uint32_t acq_seq;
    uint64_t present_cpu; /* CPU ticks the presenting thread ran between its presents so far */
    /* With the present gate: CPU ticks the gate's thread ran from the start
       of each shown frame (the gate's hook) to its present, so far. A frame
       not shown runs the game's step too, so a group's present-to-present
       time holds k steps and one draw; this is one step and its draw. */
    uint64_t present_show_cpu;
    uint64_t present_tid; /* the thread ID of the game thread that presents */
    bool nvn_window;     /* NVN presents on the game layer (service thread) */
} O2nGfxRuntime;

extern O2nGfxRuntime g_o2n_gfx;

/* The SDK functions the runtime replaces (gfx.c). */
extern const O2nHookDef g_o2n_gfx_hooks[];
extern const uint32_t g_o2n_gfx_hook_count;

/* Runs op on the service thread and returns its result. Safe on game threads.
   Fails without the service thread. If op has not finished after timeout_ms
   (libnx waits for display buffers without a timeout), presenting is marked
   stuck: this and every later call fail with a timeout result instead of
   blocking. */
uint32_t o2n_gfx_call(uint32_t op, uint64_t arg0, uint64_t arg1, uint32_t timeout_ms);
/* o2n_gfx_call(O2N_GFX_OP_RUN, fn, ctx). ctx must stay valid until it
   returns; after a timeout the service thread may still use it. */
uint32_t o2n_gfx_run(O2nGfxFn fn, void *ctx, uint32_t timeout_ms);

/* Service thread side of the mailbox (gfx.c). o2n_gfx_peek: the waiting
   request's operation, arguments and number (requests so far), or
   O2N_GFX_OP_NONE; it stays waiting until o2n_gfx_serve_done answers it. The doorbell: o2n_gfx_bell before
   looking for work, then o2n_gfx_wait_bell(seen) sleeps until a request or
   queued work rings it (false: timeout_ns passed, UINT64_MAX for none).
   o2n_gfx_kick rings it (any thread, raw SVCs only); true: the service thread was waiting for it. */
uint32_t o2n_gfx_peek(uint64_t arg[2], uint32_t *seq);
void o2n_gfx_serve_done(uint32_t result);
uint32_t o2n_gfx_bell(void);
bool o2n_gfx_wait_bell(uint32_t seen, uint64_t timeout_ns);
bool o2n_gfx_kick(void);

/* Queued NVN work (nvn.c posts, nvn_dk.c runs), service thread only. o2n_nvn_post_step runs the
   oldest queued call and returns false if there was none.
   o2n_nvn_serve_early answers the waiting request ahead of queued work when
   nothing queued can change its answer (a sync wait whose fence has run and
   whose answer is known now) and returns true if it did.
   o2n_nvn_request_ready: the waiting request may be served now: the work
   queued before the service thread first saw it has run (work queued later
   does not hold it up). */
bool o2n_nvn_post_step(void);
bool o2n_nvn_serve_early(void);
/* Queued NVN work has not all run. Any thread (nvn.c). */
bool o2n_nvn_post_busy(void);
bool o2n_nvn_request_ready(void);

/* gfx_service.c, on the launcher's thread before game entry, while the applet
   and sm are still open: nv references, the resource user ID, a framebuffer
   on libnx's default window (the boot layer) and the service thread. Returns
   false (and logs) on failure; the game then runs without graphics and the
   hooks report errors. */
bool o2n_gfx_service_start(void);

/* Service thread: the game layer's NWindow for an NVN swapchain. Opens the
   layer if needed and closes the runtime's framebuffer on it (solid colour
   frames stop working on that layer). NULL if there is no game layer. */
void *o2n_gfx_take_window(void);
/* The runtime's function for an NVN name (nvn.c), or NULL. */
void *o2n_nvn_lookup(const char *name);
unsigned o2n_nvn_implemented(void);
/* The game's folder on the card (for the shader pack); boot, before entry. */
void o2n_nvn_set_game_dir(const char *dir);
/* That folder ("" before boot set it). */
const char *o2n_nvn_game_dir(void);
void o2n_nvn_set_write_dir(const char *dir); /* P3R fork (sf349x) */
const char *o2n_nvn_write_dir(void);
/* The NVN layer's boot self-test (launcher thread, graphics service up). */
void o2n_nvn_selftest(void);
/* Opens the clock sessions the frame pacing summaries read (clkrst). At
   boot, while the runtime's sm session is open; logs the clocks. */
void o2n_nvn_clocks_open(void);

/* Movie frames in native-texture mode (movie.c, game threads). The client
   hands its NVNtexture object and an NVNsync.
   o2n_nvn_movie_texture: size and NVN format of a texture the runtime
   made; false if p is not one.
   o2n_nvn_movie_write: rows of 4-byte pixels, packed at w × 4 bytes, into
   the top-left w × h of the texture; 0 on success (the copy has finished).
   o2n_nvn_movie_signal: signals the sync after that write; 0 on success. */
bool o2n_nvn_movie_texture(const void *p, int *w, int *h, uint32_t *format);
uint32_t o2n_nvn_movie_write(const void *p, const void *rgba, int w, int h);
uint32_t o2n_nvn_movie_signal(void *sync);

/* Packaged-texture diagnostic (nvn.c): re-checks the tracked textures'
   storage and logs a summary if anything changed (always when final).
   Supervisor thread: at each status tick and once at the stop. */
void o2n_nvn_pkg_status(bool final);

/* Memory census (nvn_dk.c): per NVN pool in lazy memory, the mapped MiB, the
   GPU windows, the share of all-zero pages in a sample, and what the game
   made there (textures by size, buffers); then the rest of lazy memory.
   Supervisor thread: at each status tick and once at the stop. */
void o2n_nvn_mem_status(bool final);
/* For a memory reclaim: fn(ctx, addr, size) for the CPU memory of every NVN
   memory pool. Any thread; reads the pool table without the service (pool
   set-up and teardown are rare, and a reclaim checks every page with the
   kernel). No locks, no faults: it runs while the game's threads are paused.
   fn is called at most O2N_NVN_MAX_POOLS times. */
#define O2N_NVN_MAX_POOLS 8192 /* NVN memory pools alive at once */
void o2n_nvn_pool_spans(void (*fn)(void *ctx, uint64_t addr, uint64_t size), void *ctx);

/* present_gate (o2n/pgate.h, o2n/config.h). Setup: boot, before the game,
   with the fps_limit setting, the line's max<k> (0: none) and the
   present_gate_keep keys (n 0: frames not shown keep what the last shown
   frames did not all do, nvn_dk.c). The gate: one game frame begins on the
   thread that presents; the low byte of *reg (the game's own choice) becomes
   1 when it is shown, 0 when not (the probe veneer of the gate's
   instruction, o2n/gamelog.h). */
void o2n_nvn_pgate_setup(uint32_t fps_limit, uint32_t k_max, const uint64_t *keep, uint32_t n);
void o2n_nvn_present_gate(uint64_t *reg);

/* frame_steps (o2n/pgate.h, o2n/config.h). Setup: boot, before the game,
   with the fps_limit setting and the line's max<k> (0: none). The hook: a
   frame in which the game runs several of its steps begins on the thread
   that presents; *reg becomes its steps, or 0 when the present gate began
   that frame as not shown (the frame stays the gate's). The present that
   ends a frame of steps is held for the refreshes fps_limit asks for (the
   probe veneer of the line's instruction, o2n/gamelog.h). With *reg >> 32
   at O2N_STEPS_ASK_NOW (any thread) *reg becomes the steps of the frame in
   progress; at O2N_STEPS_ASK_ONE a frame of one step begins and *reg
   becomes 0. */
void o2n_nvn_frame_steps_setup(uint32_t fps_limit, uint32_t k_max);
void o2n_nvn_frame_steps(uint64_t *reg);

/* gpu_swapchain_images: screen images of each game window, 2..4; 0 as many
   as the window has textures (2 or 3). Boot, before the game makes its
   windows. */
void o2n_nvn_set_swapchain_images(uint32_t n);

/* present_pacing (o2n/config.h; nvn.c present_pace): set at boot. */
void o2n_nvn_set_present_pacing(bool on);
bool o2n_nvn_present_pacing(void);

/* scene_gpu_time (o2n/config.h). Setup: boot, before the game, with the
   frame rate dynamic resolution aims for (the fps limit, or with the present
   gate the rate of its least k; 0: dynamic resolution is off, the hook
   leaves the register alone) and the line's hold (NULL or counts of 0:
   none). The hook (the probe veneer of the line's instruction,
   o2n/gamelog.h, on the game thread that runs the controller): *reg becomes
   the GPU time in nanoseconds of the last shown frame the runtime timed
   (with the present gate: all of its group's frames), times that rate / 60:
   a frame that fills its budget reads as one full refresh.
   Unchanged before the first timed frame. With a hold: when the
   controller's count (as the hold describes it) says it acts, *reg is the
   hold figure until the frames presented after that are timed (nvn.c).
   aim: scene_aim (o2n/config.h), 50..100: the figure is times 100 / aim,
   so a frame that fills that share of its budget reads as a full one. */
typedef struct {
    uint32_t over, under, hold; /* per mille of a 60 Hz refresh */
    uint32_t over_n, under_n;   /* frames in a row */
} O2nSceneGpuHold;
void o2n_nvn_scene_gpu_time_setup(uint32_t fps_limit, uint32_t aim, const O2nSceneGpuHold *hold);
void o2n_nvn_scene_gpu_time(uint64_t *reg);

/* The live scene size (scene_size live.lo/live.hi, o2n/livesize.h): the
   address of the 64-bit word the profile's code reads (any time: boot
   builds it into the live words before the setup), and the setup (boot,
   before the game): render size rw x rh, floor fw x fh, steps of sw x sh,
   dynamic: dynamic resolution moves the size (the scene GPU time figure must
   run too: o2n_nvn_scene_gpu_time_setup with the rate aimed for). Without
   it the word holds 0x0. */
uint64_t o2n_nvn_live_addr(void);
void o2n_nvn_live_setup(uint32_t rw, uint32_t rh, uint32_t fw, uint32_t fh, uint32_t sw,
                        uint32_t sh, bool dynamic);

/* nvn_discard_pool (o2n/config.h): the pool slot whose textures that are not
   render targets are discarded, 0 for none. Boot, before the game. */
void o2n_nvn_set_discard_pool(uint32_t slot);

/* gpu_barrier_l2 (o2n/config.h, O2N_BARRIER_L2_*). Boot, before the game. */
void o2n_nvn_set_barrier_l2(uint32_t mode);
/* gpu_barrier_elide (o2n/config.h, O2N_BARRIER_ELIDE_*). Boot, before the game. */
void o2n_nvn_set_barrier_elide(uint32_t mode);
void o2n_nvn_set_barrier_merge(uint32_t mode);
void o2n_nvn_set_compute_inval(uint32_t mode);

/* gpu_bind_cache (o2n/config.h, O2N_BIND_CACHE_*). Boot, before the game. */
void o2n_nvn_set_bind_cache(uint32_t mode);

/* gpu_gs_fold (o2n/config.h, O2N_GS_FOLD_*). Boot, before the game. */
void o2n_nvn_set_gs_fold(uint32_t mode);


/* gpu_async_submit (o2n/config.h): queued queue work on or off. Boot, before
   the game, with the service thread up. */
void o2n_nvn_set_async_submit(bool on);

/* gpu_render_condition (o2n/config.h, O2N_RENDER_COND_*). Boot, before the
   game. */
void o2n_nvn_set_render_cond(uint32_t mode);

/* gpu_sync_ahead (o2n/config.h, O2N_SYNC_AHEAD_*). Boot, before the game. */
void o2n_nvn_set_sync_ahead(uint32_t mode);

/* gpu_clear_skip (o2n/config.h, O2N_CLEAR_SKIP_*). Boot, before the game. */
void o2n_nvn_set_clear_skip(uint32_t mode);

/* gpu_tiled_cache (o2n/config.h, O2N_TILED_CACHE_*). Boot, before the game. */
void o2n_nvn_set_tiled_cache(uint32_t mode);
/* gpu_mark_targets (o2n/config.h, O2N_MARK_TARGETS_*): the window texture
   marks, vertex probe and blending switch. Boot, before the game. */
void o2n_nvn_set_mark_targets(uint32_t mode);
/* gpu_zcull (o2n/config.h, O2N_ZCULL_*). Boot, before the game's queues. */
void o2n_nvn_set_zcull(uint32_t mode);
/* clock_line (P3R fork, o2n/config.h): before o2n_nvn_clocks_open. */
void o2n_nvn_set_clock_line(uint32_t mode);
/* gpu_compression (P3R fork, o2n/config.h): before the first texture. */
void o2n_nvn_set_compression(uint32_t mode);
/* gpu_cached_pools (o2n/config.h, O2N_CACHED_POOLS_*). Boot, before the game. */
void o2n_nvn_set_cached_pools(uint32_t mode);

/* gpu_ordered_dither (o2n/config.h, O2N_DITHER_*). Boot, before the game. */
void o2n_nvn_set_dither(uint32_t mode);
/* gpu_timestamps (o2n/config.h, O2N_TS_*). Boot, before the game. */
void o2n_nvn_set_timestamps(uint32_t mode);
/* Shader swaps in effect (game.ini shader_swap lines whose option is on):
   the game's shader with key from[i] is loaded as the pack's module to[i]. */
void o2n_nvn_set_shader_swaps(const uint64_t *from, const uint64_t *to, uint32_t n);
/* Pixel shaders loaded without their depth output (game.ini
   shader_depth_off lines whose option is on, o2n/config.h). Boot, before
   the game. */
void o2n_nvn_set_shader_depth_off(const uint64_t *keys, uint32_t n);
/* gpu_bisect (o2n/bisect.h): the listed shaders and the phase length. Boot,
   before the game. */
void o2n_nvn_set_bisect(const uint64_t *keys, uint32_t n, uint32_t phase_ms);

/* texture_size (o2n/config.h O2nConfig): the longest texture side drawn, 0
   for full detail. Boot, before the game runs. */
void o2n_nvn_set_texture_size(uint32_t size);
/* gpu_max_anisotropy (o2n/config.h): 0 for the game's own. Boot. */
void o2n_nvn_set_max_anisotropy(uint32_t max);
/* P3R fork: the cores the runtime's own busy threads (the graphics service thread, the shader prefetch)
   run on: core 3 as their ideal core and every core in their mask when the process may use core 3
   (an NPDM with highest_cpu_id 3), which leaves the game's cores 0-2 to the game; else cores 0-2.
   *ideal gets the ideal core (-1: keep the one the thread was made with). */
uint64_t o2n_runtime_cores(int32_t *ideal);
/* P3R fork: game.ini service_core3 (0 off, 1 on, 2 alternate; see config.h). */
void o2n_nvn_set_service_core3(uint32_t mode);
/* P3R fork: service_core3_priority (o2n/config.h; 0 = the thread's own 26). Boot, before the service thread runs. */
void o2n_nvn_set_service_core3_priority(uint32_t prio);
/* P3R fork: game.ini gpu_quad_clear (0 off, 1 on, 2 alternate; see config.h). */
void o2n_nvn_set_quad_clear(uint32_t mode);
/* P3R fork: fps_adaptive_alt; low: the fps_adaptive rate the alternate switches on (0: no alternate). */
void o2n_nvn_set_fps_adaptive_alt(uint32_t low);
/* P3R fork (sf73): fps_adaptive_up (o2n/config.h; 0: 15/16, else the percent of the interval). Boot. */
void o2n_nvn_set_fps_adaptive_up(uint32_t pct);
/* P3R fork (sf86): fps_adaptive_up's second number (0: FA_RING). Boot. */
void o2n_nvn_set_fps_adaptive_up_frames(uint32_t frames);
/* P3R fork: gpu_point_fold (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_point_fold(uint32_t mode);
/* P3R fork: gpu_dither_skip (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_dither_skip(uint32_t mode);
/* P3R fork: gpu_vs_probe (o2n/config.h; 0 off, 1 on, 2 alternate, 3 split). Boot, before the game. */
void o2n_nvn_set_vs_probe(uint32_t mode);
/* P3R fork: gpu_fs_split (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_fs_split(uint32_t mode);
/* P3R fork: gpu_alpha_scissor (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_alpha_scissor(uint32_t mode);
/* P3R fork: gpu_taau (o2n/config.h; 0 off, 1 on, 2 alternate, 3 measure). Boot, before the game. */
void o2n_nvn_set_taau(uint32_t mode);
/* P3R fork: gpu_taau3 (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_taau3(uint32_t mode);
/* P3R fork: gpu_taau3_alias (o2n/config.h; 0 off, 1 on). Boot, before the game. */
void o2n_nvn_set_taau3_alias(uint32_t on);
/* P3R fork: gpu_taau3_sharp (o2n/config.h; 0 off, 1 on). Boot, before the game. */
void o2n_nvn_set_taau3_sharp(uint32_t on);
/* P3R fork: gpu_ilist (o2n/config.h; 0 off, 1 a, 2 b, 3 cycle). Boot, before the game. */
void o2n_nvn_set_ilist(uint32_t mode);
/* P3R fork: gpu_lut_keep (o2n/config.h; 0 off, 1 count, 2 on, 3 cycle). Boot, before the game. */
void o2n_nvn_set_lut_keep(uint32_t mode);
/* P3R fork: gpu_shadow_census (o2n/config.h; 0 off, 1 on). Boot, before the game. */
void o2n_nvn_set_shadow_census(uint32_t mode);
/* P3R fork: gpu_shadow_copy (o2n/config.h; 0 off, 1 on, 2 check). Boot, before the game. */
void o2n_nvn_set_shadow_copy(uint32_t mode);
/* P3R fork: gpu_tlv_half (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_tlv_half(uint32_t mode);
/* P3R fork (sf71): gpu_cut_outlines (o2n/config.h; 0 off, 1 on, 2 alternate, 3 velocity, 4 velocity_alternate).
   Boot, before the game. */
void o2n_nvn_set_cut_outlines(uint32_t mode, uint32_t small_percent); /* (sf108) 5 small, 6 small_alternate */
/* P3R fork (sf163): gpu_framegen (o2n/config.h; 0 off, 1 on, 2 loaded). Boot, before the game. (sf165) Whether it is set up, and
   its switch while the game runs (the port menu's row). */
void o2n_nvn_set_framegen(uint32_t mode);
void o2n_nvn_set_framegen_ahead(bool on); /* (sf275) */
void o2n_nvn_set_framegen_late(bool on); /* (sf352) */
void o2n_nvn_set_framegen_people(uint32_t mode); /* (sf368) 0 off, 1 on, 2 loaded */
void o2n_taau3_set_people(uint32_t mode);
bool o2n_nvn_framegen_there(void);
/* P3R fork (sf171): gpu_box_blur (o2n/config.h; 0 off, 1 on, 2 loaded, 3 even). Boot, before the game. */
void o2n_nvn_set_box_blur(uint32_t mode);
/* P3R fork (sf187): gpu_menu_blur (o2n/config.h; 0 off, 1 on, 2 loaded). Boot, before the game. */
void o2n_nvn_set_menu_blur(uint32_t mode);
/* P3R fork (sf265): gpu_unseen (o2n/config.h; 0 off, 1 on, 2 loaded). Boot, before the game. */
void o2n_nvn_set_unseen(uint32_t mode);
/* P3R fork (sf180): a draw dump is being written (nvn_dk.c). Any thread. */
bool o2n_nvn_dump_on(void);
/* P3R fork (sf172): gpu_early_z (o2n/config.h; 0 off, 1 on, 2 loaded). Boot, before the game. */
void o2n_nvn_set_early_z(uint32_t mode);
/* P3R fork (sf173): gpu_lod (o2n/config.h; 0 off, 1 on, 2 loaded) and gpu_inst_prefetch (0 off, 1 on). Boot, before the game. */
void o2n_nvn_set_lod(uint32_t mode);
/* (sf224) The port menu's Geometry row: gpu_lod's pack is there; its lists (light), or the game's own. */
bool o2n_nvn_lod_there(void);
void o2n_nvn_lod_pick(bool light);
void o2n_nvn_set_inst_prefetch(uint32_t mode);
extern volatile uint32_t g_o2n_fg_on;
extern volatile uint32_t g_o2n_fg_late, g_o2n_late_us; /* (sf352) people between two poses in the frame's own picture; what that takes the GPU, us, on average */
extern volatile uint32_t g_o2n_fg_ahead, g_o2n_fa_avg; /* (sf280) the made pictures come after the frame's own; what one takes the GPU, us, on average */
/* P3R fork (sf164, sf165): gpu_sun_cache (o2n/config.h; 0 off, 1 probe, 2 loaded, 3 on; runtime/suncache.c). Boot, before the
   game: the function that stands in for the engine's, then where the engine's own is reached (0: not wrapped, the feature is
   off); and the replay's side (nvn_dk.c). */
uint64_t o2n_suncache_target(void);
void o2n_suncache_set(uint32_t mode, uint64_t orig);
/* (sf167) gpu_sun_cull (0 off, 1 loaded, 2 on), after the one above: its own wrap's target, where the function wrapped is
   reached, and the address of the function table of FSkeletalMeshSceneProxy. */
uint64_t o2n_suncull_target(void);
void o2n_suncull_set(uint32_t mode, uint64_t orig, uint64_t skinned);
void o2n_nvn_set_sun_cache(uint32_t mode);
/* P3R fork (sf121): gpu_taau3_defade (o2n/config.h; 0 off, 1 on, 2 loaded). Boot, before the game. */
void o2n_taau3_set_defade(uint32_t mode);
void o2n_taau3_set_plate(uint32_t mode); /* P3R fork (sf278): gpu_plate, at boot */
void o2n_taau3_set_own_lean(uint32_t mode); /* P3R fork (sf346): gpu_own_lean, at boot */
void o2n_nvn_set_late_prepass(uint32_t mode);    /* P3R fork (sf316): gpu_late_prepass, at boot */
void o2n_nvn_set_sun_late(uint32_t mode);        /* P3R fork (sf320): gpu_sun_late, at boot */
void o2n_nvn_set_lean(uint32_t mode);            /* P3R fork (sf327): gpu_lean, at boot */
void o2n_nvn_set_shader_warm(uint32_t on);       /* P3R fork (sf323): gpu_shader_warm, at boot */
void o2n_nvn_set_box_ask(uint32_t mode);         /* P3R fork (sf315): gpu_box_ask, at boot */
void o2n_nvn_set_volumes(uint32_t mode);         /* P3R fork (sf312): gpu_volumes, at boot */
void o2n_nvn_set_sun_ask(uint32_t mode);         /* P3R fork (sf311): gpu_sun_ask, at boot */
void o2n_nvn_set_fs_mat(uint32_t mode);          /* P3R fork (sf307): gpu_fs_mat, at boot */
void o2n_nvn_set_lamp_join(uint32_t mode);       /* P3R fork: gpu_lamp_join, at boot */
void o2n_nvn_set_menu_lean(uint32_t mode);       /* P3R fork (sf528): gpu_menu_lean, at boot */
void o2n_nvn_set_lights(uint32_t mode);          /* P3R fork (sf332): gpu_lights, at boot */
void o2n_nvn_set_portrait(uint32_t mode);        /* P3R fork (sf349): gpu_portrait, at boot */
void o2n_nvn_set_marks(uint32_t mode);           /* P3R fork (sf337): gpu_marks, at boot */
void o2n_nvn_set_own_compression(uint32_t bits); /* P3R fork (sf294): gpu_own_compression, at boot */
void o2n_nvn_set_skin_cull(uint32_t mode);       /* P3R fork (sf296): gpu_skin_cull, at boot */
void o2n_nvn_set_lamp_keep(uint32_t mode);       /* P3R fork: gpu_lamp_keep, at boot */
void o2n_nvn_set_ui_even(uint32_t mode); /* (sf279) gpu_ui_even */
void o2n_nvn_set_fig_even(uint32_t mode); /* (sf363) gpu_fig_even */
/* P3R fork (sf110): gpu_cond_skip (o2n/config.h; 0 off, 1 on, 2 alternate, 3 count; bits 4 and 5: the prepass's). Boot, before the game. */
void o2n_nvn_set_cond_skip(uint32_t mode);
/* P3R fork (sf74): gpu_bench (o2n/config.h; 0 off, 1 fp16). Boot, before the game. */
void o2n_nvn_set_gpu_bench(uint32_t mode);
/* P3R fork (sf76): gpu_ring_mib (o2n/config.h; 0: 16 MiB). Boot, before the game. */
void o2n_nvn_set_ring_mib(uint32_t mib);
/* P3R fork (sf80): gpu_burst (o2n/config.h; 0 off, else the frames a burst takes). Boot, before the game. */
void o2n_nvn_set_burst(uint32_t frames);
/* P3R fork (sf81): gpu_fs_ubo (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_fs_ubo(uint32_t mode);
/* P3R fork (sf83): gpu_slist (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_slist(uint32_t mode);
/* P3R fork (sf84): gpu_rawcap (o2n/config.h; frames 0 off or 2..32, out 0 or 1). Boot, before the game. */
void o2n_nvn_set_rawcap(uint32_t frames, uint32_t out);
/* P3R fork (sf102): gpu_present_nearest (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_present_nearest(uint32_t mode);
/* P3R fork (sf99): gpu_vs_set (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_vs_set(uint32_t mode);
/* P3R fork (sf98): gpu_fs_set (o2n/config.h; 0 off, 1 a, 2 b, 3 cycle). Boot, before the game. */
void o2n_nvn_set_fs_set(uint32_t mode);
/* P3R fork (sf124): gpu_sun_gate (o2n/config.h; 0 off, 1 count, 2 on, 3 sparse (sf125)): the sun's light draw counted.
   Boot, before the game. */
void o2n_nvn_set_sun_gate(uint32_t mode);
/* P3R fork (sf124): gpu_sun_gate's counts, a whole frame each (the pixels the sun lit; ~0u: that frame has none), oldest
   first, from *seen on (moved on; a reader more than 16 behind skips to the oldest kept); at most max. Any thread. */
uint32_t o2n_nvn_sun_take(uint32_t *seen, uint32_t *out, uint32_t max);
/* P3R fork (sf125): gpu_sun_gate = sparse: whether the gate holds a step now (the replay goes sparse from its next
   present). Any thread. */
void o2n_nvn_sun_blocked(bool blocked);
/* P3R fork (sf97): gpu_equal_bias (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_equal_bias(uint32_t mode);
/* P3R fork (sf96, sf100): gpu_split_idle (o2n/config.h; 0 off, 1 on, 2 alternate, 3 only, 4 only_alternate). Boot,
   before the game. */
void o2n_nvn_set_split_idle(uint32_t mode);
/* P3R fork (sf95): fps_adaptive_down (o2n/config.h) in microseconds; 0 the old rule. Boot, before the game. */
void o2n_nvn_set_fps_adaptive_down(uint32_t us);
/* P3R fork (sf105): engine_slack (o2n/config.h), at: the offset in main of the pointer to the setting's data (0: off), the
   least and the most in microseconds; alternate. Boot, before the game. flip: the next state of alternate; report: the
   line of a frame pacing summary (both on the service thread). */
void o2n_nvn_set_engine_slack(uint64_t at, uint32_t least_us, uint32_t most_us, bool alternate);
bool o2n_nvn_engine_slack_alternates(void);
void o2n_nvn_engine_slack_flip(void);
void o2n_nvn_engine_slack_report(void);
/* P3R fork (sf129): engine_sync (o2n/config.h), at: the offset in main of the pointer to r.GTSyncType's data (0: off).
   Boot, before the game. g_o2n_es_sync_off, a run's live switch: not 0 = the game's own value. */
void o2n_nvn_set_engine_sync(uint64_t at);
extern volatile uint32_t g_o2n_es_sync_off;
/* P3R fork (sf94): gpu_velocity_bias (o2n/config.h; 0 off, 1 on, 2 alternate; the constant and the slope factor).
   Boot, before the game. */
void o2n_nvn_set_velocity_bias(uint32_t mode, float constant, float slope);
/* P3R fork (sf87): gpu_taau4 (o2n/config.h; 0 off, 1 on, 2 v5 (sf92)). Boot, before the game. */
void o2n_nvn_set_taau4(uint32_t on);
/* P3R fork: gpu_texinit_early (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_texinit_early(uint32_t mode);
/* P3R fork: gpu_rec_copy (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_rec_copy(uint32_t mode);
/* P3R fork (sf132): gpu_rec_mirror (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_rec_mirror(uint32_t mode);
/* P3R fork (sf135): gpu_draw_stats (o2n/config.h). Boot, before the game. */
void o2n_nvn_set_draw_stats(bool on);
/* P3R fork (sf141): gpu_present_direct (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_present_direct(uint32_t mode);
/* P3R fork: gpu_texinit_post (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_texinit_post(uint32_t mode);
/* P3R fork: gpu_kind_cache (o2n/config.h; 1 on, the default, 0 off). Boot, before the game. */
void o2n_nvn_set_kind_cache(uint32_t on);
/* P3R fork: gpu_overlap_census (o2n/config.h; 0 off, the default, 1 on). Boot, before the game. */
void o2n_nvn_set_overlap_census(uint32_t on);
/* P3R fork: cvar_alt (o2n/config.h): one line, at its runtime address. Boot, before the game. */
void o2n_nvn_cvar_alt_add(uint64_t addr, const char *module, uint32_t offset, uint32_t is_float, uint32_t a,
                          uint32_t b);
/* P3R fork: gpu_taau3_lock (o2n/config.h; 0 off, 1 on, 2 edge). Boot, before the game. */
void o2n_nvn_set_taau3_lock(uint32_t on);
/* P3R fork (sf108): whether the upscaler runs its slim pair, the one whose sharpening can be set (sharp_set). */
bool o2n_nvn_taau3_slim(void);
/* P3R fork (sf122): the port menu's Outlines row: the characters' outline copies cut (all of them, as
   gpu_cut_outlines = on) or drawn. Any thread; the replay reads it at its next draw. */
void o2n_nvn_set_outlines_cut(bool cut);
/* (sf130) the port menu: the Frame rate row (0 the boot's limit and drop, 1 the limit alone, 2 the lower rate alone), and
   whether game.ini set engine_sync (the Pacing row; g_o2n_es_sync_off switches it) */
void o2n_nvn_set_fps_mode(uint32_t mode);
bool o2n_nvn_engine_sync_set(void);
/* P3R fork: gpu_cuts (o2n/config.h; 0 off, 1 velocity, 2 hulls, 3 both, 4 cycle). Boot, before the game. */
void o2n_nvn_set_cuts(uint32_t mode);
/* P3R fork: gpu_vtg_test (o2n/config.h): presents a and b, 0 0 off. Boot, before the game. */
void o2n_nvn_set_vtg_test(uint32_t a, uint32_t b);
/* P3R fork: gpu_sync_cb_fence (o2n/config.h; 0 off, 1 on, 2 alternate). Boot, before the game. */
void o2n_nvn_set_sync_cb_fence(uint32_t mode);
/* P3R fork: gpu_ubo_snap (o2n/config.h; 0 off, 1 check, 2 fix). Boot, before the game. */
void o2n_nvn_set_ubo_snap(uint32_t mode);
void o2n_nvn_set_lod_bias_aniso(int32_t x100);

/* Stall report (nvn_dk.c), run on the graphics service thread through
   o2n_gfx_run: logs the NVN service calls since the last report, each
   queue's GPU progress and the syncs the GPU has not passed. Waits at most
   1 us per fence. */
uint32_t o2n_nvn_health(void *ctx);
/* Frame pacing (nvn_dk.c), run on the graphics service thread through
   o2n_gfx_run when the game goes to the background: logs the summary of the
   frames since the last one (at least 60), which a run ended from HOME
   would otherwise never log. */
uint32_t o2n_nvn_window_flush(void *ctx);
/* Overlay (nvn_dk.c), graphics service thread, between requests: when the
   game has not presented for a second, presents its last picture again with
   the status strip and a stall banner. Cheap when there is nothing to do. */
void o2n_nvn_idle(void);
/* The graphics service thread's handle (0 before it starts). */
uint32_t o2n_gfx_service_handle(void);

/* The GPU driver's memory for this process (gfx_service.c): the transfer
   memory nvdrv got at its Initialize. nvdrv's GetStatus (command 6) answers
   0x20 bytes of status, whose first four words the Switch 1 SDK passes on in
   nv::GetGraphicsMemoryInfo (their meaning is unverified; sizes gets them),
   and an nv error: O2N_NV_OUT_OF_MEMORY when that memory is used up.
   Returns the IPC result. Any thread. */
#define O2N_NV_OUT_OF_MEMORY 0x1000u
uint32_t o2n_nv_status(uint32_t sizes[4], uint32_t *nv_error);
/* "24 MiB, GetStatus a/b/c/d KiB" for the log. */
void o2n_nv_status_text(char *buf, size_t cap);
/* After a GPU memory block or nvmap call failed: true if GetStatus says the
   GPU driver's memory is used up. Then the game stops (O2N_STOP_GPU_MEMORY,
   once, with the log line naming what), as the Switch 1 SDK stops a game;
   carrying on makes the GPU driver's own process stop, which takes the
   whole system down. */
bool o2n_nv_out_of_memory(const char *what);
/* True while a caller holds the service mailbox, queued NVN work has not
   all run (a request now would wait for it), or the service is stuck; *op
   is the last operation posted. Any thread. */
bool o2n_gfx_busy(uint32_t *op);
/* A service operation overran its deadline: graphics calls fail from now on. */
bool o2n_gfx_stuck(void);

/* asm (hook_asm.s): the shared entries of unimplemented hooks and NVN
   functions. Both take the index in w17. */
void o2n_hook_missing_entry(void);
#define O2N_NVN_STUBS 1024
#define O2N_NVN_STUB_BYTES 8
extern const uint8_t o2n_nvn_missing_stubs[];
