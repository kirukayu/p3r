#pragma once

/*
 * P3R fork (sf194), pacing: the game's clock goes by the display's refreshes (src/runtime/pacing.c, notes/pacing).
 *
 * The display takes one picture every 1/60 s. Before, the presenting thread let a frame out every 33.33 ms by a clock of its own, and the engine
 * stepped by whatever time its last frame had taken (30 to 36 ms). The average was right and the motion was not: a step of 35 ms was shown for
 * 33, and whenever the GPU needed a little more than 33.3 ms, the picture before stayed a refresh longer, some four times a second.
 *
 * Now every frame of the game covers a whole number n of refreshes: 2, or 3 (4) when it could not be ready in time otherwise. The engine steps by
 * exactly that much (its own fixed time step, FApp::bUseFixedTimeStep, set anew before every frame), and the frame's pictures take n refreshes: the
 * one picture stays that long, or with frame generation there are n of them, each for its own refresh. Motion and display cannot come apart.
 *
 * n and the frame's start are chosen on the game's thread as the frame begins, from what is known: the display's refresh the frame's first
 * picture is due at, when the GPU will be through with the frames under way, how long a frame takes on the GPU and on the processor, how long
 * one takes from its start to its end when it need not queue. When there is time to spare, the frame starts later, so that the buttons are read
 * as late as possible; when the next frame would be left with too little, this one covers one refresh more.
 */

#include <stdbool.h>
#include <stdint.h>

/* Boot: 0 off, 1 on, 2 ready, off until g_o2n_pace_on is set. */
void o2n_pace_set(uint32_t mode);
uint32_t o2n_pace_mode(void);
/* (sf362; nvn_dk.c) Brings g_o2n_gfx.gpu_frame_us up to the last frame the card is through with. Any thread. */
void o2n_fp_fresh(void);
/* (sf421) A frame has had the GPU for so long, and so many made pictures were in it. Says how long with one of them. Any thread. */
uint32_t o2n_pace_busy(uint32_t us, uint32_t made);
/* Boot: what the wrap of the engine's UpdateTimeAndHandleMaxTickRate jumps to; then the function itself (its trampoline), the engine's switch for
   a fixed step and that step (seconds). */
uint64_t o2n_pace_target(void);
void o2n_pace_ready(uint64_t engine_fn, uint64_t fixed_at, uint64_t step_at);

/* The same for the interface toolkit's own clock (FSlateApplication::Tick). */
uint64_t o2n_pace_slate_target(void);
void o2n_pace_slate_ready(uint64_t engine_fn);

/* The game's frames begin through here: the presents need no limit of their own. */
bool o2n_pace_live(void);
/* The least refreshes a frame covers: 2 for 30 frames a second, 3 for 20. */
void o2n_pace_least(uint32_t n);
/* (sf223) How many pictures a frame can have now: 1, or with frame generation the made ones and its own. */
void o2n_pace_pictures(uint32_t n);
/* (sf289) A frame's made pictures come before its own and need it (true: between two frames): the frame has to be done for the first of the refreshes it covers; else (no made pictures, or ahead of time) for the last. Every present. */
void o2n_pace_early(bool on);
/* (sf351) Pictures ahead of time: the last frame's own goes to the screen, and the one after it is made with the next frame's camera (every present). camera: that picture has gone to the GPU at this tick, which has so
   many us with it: the frame whose lists run now has to begin early enough for it. */
void o2n_pace_ahead(bool on);
void o2n_pace_camera(uint64_t tick, uint32_t job_us, uint32_t made);
/* (7.32) Those pictures wait for that frame's velocity pass (people.h, g_o2n_fg_next). tick: its first draw of the scene; us: what the card has to do for it before it comes to them. 0, 0: they wait for nothing. */
void o2n_pace_behind(uint64_t tick, uint32_t us);
/* (sf422) The lists of the next frame to be shown begin to run: the refreshes it covers; it may get one more here (0: not paced). Service thread. */
uint32_t o2n_pace_look(void);

/* The display's refresh came (its thread). Its clock is known; the first refresh to come (after number `after`) and its tick (false: not known). */
void o2n_pace_refresh(uint64_t tick);
bool o2n_pace_clocked(void);
bool o2n_pace_next(uint64_t after, uint64_t *v, int64_t *tick);
/* showpic.c: a picture has been handed over, on the screen from refresh r on for cover refreshes; x: the game's count after it (0: not known); a
   picture of that frame came n refreshes later than it was due; the next one cannot be there before refresh n. */
void o2n_pace_handed(uint64_t r, uint32_t cover, uint64_t x);
void o2n_pace_held(uint32_t n, uint64_t x, uint32_t frame);
void o2n_pace_slip(uint64_t n);
/* The graphics service thread. frame: the refreshes covered by the frame whose lists run now (0: not known). present: the same at its present, which
   ends it; *no is its number for o2n_pace_done, *x the game's count of refreshes covered before it. */
uint32_t o2n_pace_frame(void);
uint32_t o2n_pace_after(void); /* (sf352) the same of the frame behind it, when it has begun; else the least (2 at least) */
void o2n_pace_seen(float dt); /* the engine's step in that frame's View buffer, s: which frame it is */
uint32_t o2n_pace_present(uint32_t *no, uint64_t *x);
void o2n_pace_put(uint32_t no, uint64_t first); /* its lists are all at the GPU, the first since that tick */
/* The GPU is through with frame no (the meter's thread). */
void o2n_pace_done(uint32_t no, uint64_t tick);

/* Live. */
extern volatile uint32_t g_o2n_pace_on;
/* For tests: the rule's times in us (pacing.c PU_BASE and on), and the most refreshes a frame covers. */
extern volatile uint32_t g_o2n_pace_us[], g_o2n_pace_most;
/* The last frames, for reads from the PC (tools/hitch/pace.py). */
#define O2N_PACE_RING 2048u
typedef struct {
    uint32_t no, n;
    int32_t sleep, spare, gpu, cpu, alone; /* us: slept first; expected between its end and its refresh; a frame on the GPU, on the processor; from
                                              its start to its end when it need not queue */
    uint32_t fly;                          /* frames under way before it */
    int32_t late;                          /* us its end came after its refresh (less than 0: before), once known */
    uint32_t step;                         /* the engine's step, us */
    uint32_t start;                        /* it began, us since the console started, low 32 bits */
    uint32_t held;                         /* refreshes the picture before stayed longer because of it */
    int32_t every, back;                   /* us: the engine's slowest thread for a frame; from the present before to its first list */
    int32_t miss, span;                    /* us: what the ends expected lately missed by at most; what a frame has the GPU for, its waits counted */
} O2nPaceLog;
extern volatile O2nPaceLog g_o2n_pace_log[O2N_PACE_RING];
extern volatile uint32_t g_o2n_pace_log_n;
/* Refreshes a picture stayed too long; frames that covered more than the least; frames begun that showed nothing; presents nobody had begun; times
   the pacing stopped (a load); the most frames under way; frames known by their step; presents taken for a frame's that were not; frames given a refresh more when their lists began (sf422). */
enum { PACEN_HELD, PACEN_MORE, PACEN_LOST, PACEN_ALIEN, PACEN_ANEW, PACEN_DEEP, PACEN_KNOWN, PACEN_TWICE, PACEN_LATER, PACEN_N };
extern volatile uint32_t g_o2n_pace_n[PACEN_N];
