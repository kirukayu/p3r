/*
 * P3R fork (sf194), pacing: the game's clock goes by the display's refreshes (o2n/pacing.h, notes/pacing; the rule was tried in
 * notes/pacing/pace_sim.py first).
 *
 * Refreshes are numbered since the first one seen. x counts the refreshes the game's frames have covered so far; px how many of those have had
 * their pictures handed to the display (showpic.c), the last of them at refresh pr. A picture comes as many refreshes after the one before as their
 * counts lie apart (sf275, sf289). So a frame that begins now is due at pr plus what the frames since then cover and it itself, and later when one of
 * them is not ready in time: that is worked out frame by frame, from their starts, the ends seen and the time a frame takes.
 */

#include <switch.h>

#include <string.h>

#include "o2n/chainprio.h"
#include "o2n/cheats.h"
#include "o2n/own.h"
#include "o2n/gfx.h"
#include "o2n/loadfast.h"
#include "o2n/log.h"
#include "o2n/menuhold.h"
#include "o2n/pacing.h"
#include "o2n/spin.h"

#define SECOND 19200000ll /* ticks */
#define US(t) ((int64_t)(t) * 5ll / 96ll)
#define TICKS(us) ((int64_t)(us) * 96ll / 5ll)

typedef void (*EngineTime)(void *engine);

#define FLY 16u /* frames under way at most, a power of two */
typedef struct {
    uint64_t x;     /* refreshes covered before it */
    uint64_t start; /* tick: the engine began it, after the sleep */
    uint64_t first, before; /* ticks: its first list to the GPU; the present of the frame before it */
    uint64_t end;   /* tick: the GPU was through with it (0: not yet) */
    uint64_t due;   /* the refresh its first picture was expected at */
    int64_t want;   /* tick: the end expected as it began */
    int64_t left;   /* ticks it was to be left with before the refresh meant */
    int64_t meant;  /* tick: that refresh */
    bool paced;     /* n was chosen by the rule */
    uint32_t n;
    uint32_t made;  /* (sf421) made pictures its lists drew */
    uint32_t log; /* its entry in the log */
    float dt;     /* the engine's step as its View buffer will have it */
} Frame;

static struct {
    /* The display's clock: refresh number vn came at tick vt; per is a refresh in 1/256 ticks. Written by one thread, read with the lock. */
    uint64_t vn, vt, per;
    uint64_t an, at; /* an older pair, for the length of a refresh */

    Frame f[FLY];
    uint32_t begun, shown, ended; /* frames, numbers that only grow: ended <= shown <= begun */
    uint64_t x, px, pr;
    uint64_t next;     /* the next picture cannot be on the screen before this refresh */
    bool set;          /* the last frame was paced */
    uint64_t last_end; /* tick: the GPU was through with frame ended - 1 */
    uint64_t last_go;  /* tick: the last frame's start */
    uint64_t last_put; /* tick: the last present */
    /* Ticks. gpu: a frame on the GPU; cpu: from a frame's start to when the engine can begin the next one; every: from one frame's end to the next
       one's when the engine's threads go from one right into the other (its slowest thread's time); alone: from a frame's start to its end when it
       need not queue anywhere; debt: what the game's clock is behind. */
    int64_t gpu, cpu, every, alone, debt;
    int64_t span; /* what a frame has the GPU for, the waits for the engine's threads in between counted */
    int64_t miss; /* the most a frame's end came later than expected, forgotten by a hundredth a frame */
    int64_t fell; /* the most a frame lately fell short of what it was to be left with (PU_LEARN) */
    int64_t cam;  /* (sf351) pictures ahead of time: from a frame's start to when the picture made with its camera is at the GPU, the most lately; 0: none was made */
    int64_t job;  /* ... and what the GPU has with it */
    int64_t look, behind; /* (7.32) from a frame's start to its first draw of the scene, the most lately; what the GPU has to do for it before it comes to that picture, 0: nothing */
} g = {.per = 320000ull << 8, .gpu = TICKS(30000), .cpu = TICKS(30000), .every = TICKS(30000), .alone = TICKS(70000), .span = TICKS(30000), .miss = TICKS(3000)};
static O2nSpin g_lock = O2N_SPIN_INIT;

static uint32_t g_mode;
static uint32_t g_seen; /* refreshes */
static EngineTime g_engine;
static volatile uint8_t *g_fixed;
static volatile double *g_step;
static uint32_t g_least = 2;
static uint32_t g_pictures = 1; /* (sf223) that a frame can have */
static uint32_t g_ahead;        /* (sf351) a picture is made of the last frame with the next one's camera, and seen before that one's own */
static uint32_t g_early;        /* (sf289) its made pictures come before its own: it is needed for the first of the refreshes it covers, not for the last */

volatile uint32_t g_o2n_pace_on;
/* What the next frame has to be left with before its refresh: BASE and MISS thousandths of g.miss (notes/pacing/rule2.py). A frame that would
   end earlier than that and LIGHT before its refresh starts later; HEAVY instead while a frame takes the GPU or a thread as long as it is shown: then
   the time in hand is what the next one is let to use up. EARLY: how much earlier than needed a frame starts that will have to queue, so that the GPU
   never waits for it. (sf422) 7 ms instead of 10: ten covered what a frame with one made picture more was wrongly expected to take, and lay in the queue otherwise. */
/* (sf223) LAST: what is left at least before a frame covers more refreshes than it has pictures for. That step keeps a picture on the screen longer for
   certain, to spare the next one a delay that may never come: with BASE it did so 15 times in half a minute at Port Island's flower bed (exp360, 47 ms
   a frame; notes/pacing/rule3.py). */
/* (sf227) SPAN: 1 what a frame has the GPU for, its waits for the engine's lists counted, says how many refreshes a frame needs, as before. Those
   waits are there because the frame comes late to a GPU that is free, not because the GPU cannot keep up: in the school corridor (31 ms busy, 34 ms
   with them) they made the rule hold 23 ms in hand, and with less it stretched one frame in twelve that would have been in time (exp362). */
/* LEARN: 1 the time in hand goes by what the place needs. HEAVY held 28 ms before every refresh wherever a frame takes nearly all of the time it is shown for, also in a corridor where no frame in ten seconds had used up
   more than 6 of them (exp444: from a frame's start to the screen 105 ms, 28 of them after the GPU's end). Now a frame is left with KEEP and TIMES thousandths of the most a frame lately fell short of its own time in hand,
   forgotten by FADE ten thousandths a frame: a place that never falls short gives the time back, one that runs into its limits gets it all again within a frame. With it LBASE stands for BASE, a frame's own way is told without
   its wait for the frame before it on the GPU, and of the GPU's waits for lists LSPAN thousandths count in the prediction. A frame that fell short by more than FMOST teaches nothing (a load, a hitch: no time in hand would have caught it; learned, it made the
   20 s after it 5 to 8 ms slower in the town than the old rule). 0: as before.
   SIXTY (sf528): so much more in hand while a frame covers one refresh (menu_hold): with KEEP alone a light menu at 60 missed 100 to 300 refreshes a minute in the model, with 8 ms more none (wave8/hold/host). */
/* (sf421) MADE: a frame that covers n refreshes draws the n - 1 pictures that come before its own (nvn_dk.c ah_look), so each refresh more costs one of them more. Everything here is reckoned as if a frame had one, and what each has on top (its own number is
   known) is added where it falls: MADE thousandths of a made picture's time. Until then a frame of three refreshes, with two pictures in it, passed for what frames cost here now: the next one was given three as well, and so on. School corridor, the camera turning: 30 to
   60 % of the frames went that way at 32 ms a frame with one picture (exp502). 0: as before. */
/* (7.32) BEHIND: where that picture waits for the next frame's velocity pass, so much is to be left between its end and its refresh: the frame before it gets as much more in hand as that takes. */
enum { PU_BASE, PU_MISS, PU_LIGHT, PU_HEAVY, PU_EARLY, PU_LAST, PU_SPAN, PU_LEARN, PU_LBASE, PU_KEEP, PU_TIMES, PU_FADE, PU_LSPAN, PU_FMOST, PU_CAMERA, PU_MADE, PU_LOOK, PU_SIXTY, PU_BEHIND, PU_SPARE, PU_N };
volatile uint32_t g_o2n_pace_us[PU_N] = {7000, 700, 6000, 17000, 7000, 3000, 0, 1, 3500, 5000, 1200, 9985, 600, 28000, 2500, 1200, 1500, 8000, 3000, 0}, g_o2n_pace_most = 4;
#define LEFT_MOST TICKS(28000) /* LEARN: never more in hand than this */
#define NEAR_LIMIT 3000    /* us: a frame that takes this little less than it is shown for cannot make up for a late one soon: the corridor without frame
                              generation, 31.8 of 33.3 on the processor, missed a refresh every 15 to 25 s with LIGHT, none with HEAVY (sf234) */
#define MARGIN TICKS(2000) /* a picture has to be done this long before its refresh (showpic.c g_o2n_show_us[1], and a little) */
#define BACK TICKS(3000)   /* the engine's threads were busy when a frame's first list came this soon after the present before it */
volatile O2nPaceLog g_o2n_pace_log[O2N_PACE_RING];
volatile uint32_t g_o2n_pace_log_n;
volatile uint32_t g_o2n_pace_n[PACEN_N];

static uint64_t g_busy; /* (sf421) the last frame the card is through with: the made pictures in it << 32 | us; one word, so that nobody sees half of it */
/* What a frame with so many made pictures has the GPU for longer than one with one of them, ticks; and one that covers n refreshes: it has a picture of its own and as many made ones as there can be. */
static int64_t extra(uint32_t made)
{
    return made > 1u ? (int64_t)(made - 1u) * g.job * (int64_t)g_o2n_pace_us[PU_MADE] / 1000 : 0;
}

static int64_t extra_of(uint32_t n)
{
    const uint32_t pics = __atomic_load_n(&g_pictures, __ATOMIC_RELAXED);
    return extra((n < pics ? n : pics) - 1u);
}

uint32_t o2n_pace_busy(uint32_t us, uint32_t made)
{
    __atomic_store_n(&g_busy, (uint64_t)made << 32 | us, __ATOMIC_RELAXED);
    const uint32_t more = (uint32_t)US(extra(made));
    return us > more ? us - more : us;
}

void o2n_pace_set(uint32_t mode)
{
    g_mode = mode <= 2u ? mode : 0u;
    g_o2n_pace_on = g_mode == 1u;
}

uint32_t o2n_pace_mode(void)
{
    return g_mode;
}

void o2n_pace_least(uint32_t n)
{
    g_least = n < 2u ? 2u : n > 4u ? 4u : n;
}

void o2n_pace_pictures(uint32_t n)
{
    __atomic_store_n(&g_pictures, n, __ATOMIC_RELAXED);
}

void o2n_pace_early(bool on)
{
    __atomic_store_n(&g_early, on ? 1u : 0u, __ATOMIC_RELAXED);
}

void o2n_pace_ahead(bool on)
{
    __atomic_store_n(&g_ahead, on ? 1u : 0u, __ATOMIC_RELAXED);
}

/* --- the display's clock --------------------------------------------------------------------------------------------- */

void o2n_pace_refresh(uint64_t tick)
{
    o2n_spin_lock(&g_lock);
    g_seen++;
    if (!g.vt) {
        g.vn = g.an = 1;
        g.vt = g.at = tick;
        o2n_spin_unlock(&g_lock);
        return;
    }
    const int64_t per = (int64_t)(g.per >> 8), d = (int64_t)(tick - g.vt);
    const int64_t n = (d + per / 2) / per;
    if (n >= 1) {
        const int64_t off = d - (int64_t)((uint64_t)n * g.per >> 8);
        /* The thread wakes a little after the refresh, sometimes much later, never before: what comes early counts more. */
        g.vt += (uint64_t)(((uint64_t)n * g.per >> 8)) + (uint64_t)(n > 60 ? off : off < 0 ? off / 4 : off / 64);
        g.vn += (uint64_t)n;
        if (g.vn - g.an >= 2048u) { /* half a minute: its length to a millionth */
            const uint64_t q = ((g.vt - g.at) << 8) / (g.vn - g.an);
            if (q > (310000ull << 8) && q < (330000ull << 8)) {
                g.per = q;
            }
            g.an = g.vn;
            g.at = g.vt;
        }
    }
    o2n_spin_unlock(&g_lock);
}

/* The tick refresh number n comes at. Lock held. */
static int64_t refresh_at(uint64_t n)
{
    return (int64_t)g.vt + (int64_t)(n - g.vn) * (int64_t)g.per / 256;
}

/* The first refresh after tick t. Lock held. */
static uint64_t refresh_after(int64_t t)
{
    const int64_t d = t - (int64_t)g.vt, per = (int64_t)(g.per >> 8);
    return d < 0 ? g.vn - (uint64_t)(-d / per) : g.vn + (uint64_t)(d / per) + 1u;
}

bool o2n_pace_clocked(void)
{
    return __atomic_load_n(&g_seen, __ATOMIC_RELAXED) > 30u;
}

bool o2n_pace_next(uint64_t after, uint64_t *v, int64_t *tick)
{
    o2n_spin_lock(&g_lock);
    const bool known = g.vt != 0;
    if (known) {
        const uint64_t n = refresh_after((int64_t)armGetSystemTick() + TICKS(300));
        *v = n > after ? n : after + 1u;
        *tick = refresh_at(*v);
    }
    o2n_spin_unlock(&g_lock);
    return known;
}

/* A picture has been handed over: on the screen from refresh r on, for cover of them. */
void o2n_pace_handed(uint64_t r, uint32_t cover, uint64_t x)
{
    o2n_spin_lock(&g_lock);
    if (x) {
        g.pr = r;
        g.px = x > g.px ? x : g.px;
    }
    g.next = x ? 0u : r + cover; /* one of no frame has its refreshes, and nothing says when the next comes */
    o2n_spin_unlock(&g_lock);
}

/* A picture of a frame (x: 0 of none) came n refreshes later than it was due. */
void o2n_pace_held(uint32_t n, uint64_t x, uint32_t frame)
{
    o2n_spin_lock(&g_lock);
    g_o2n_pace_n[PACEN_HELD] += n;
    g.debt = n <= 15u && g.set ? g.debt + (int64_t)n * (int64_t)(g.per >> 8) : 0; /* a long one was a load */
    g.debt = g.debt > SECOND / 2 ? SECOND / 2 : g.debt;
    const Frame *f = &g.f[frame % FLY];
    if (x && g.begun - frame <= FLY && g_o2n_pace_log_n - f->log < O2N_PACE_RING) {
        g_o2n_pace_log[f->log % O2N_PACE_RING].held += n;
    }
    o2n_spin_unlock(&g_lock);
}

/* The next picture cannot be on the screen before refresh n. */
void o2n_pace_slip(uint64_t n)
{
    o2n_spin_lock(&g_lock);
    g.next = n > g.next ? n : g.next;
    o2n_spin_unlock(&g_lock);
}

/* --- a frame begins (the game's thread) ------------------------------------------------------------------------------- */

/* The engine's step, s: in 1/10 us, the last four bits the frame's number (1.5 us at most, made up for in the next one), so that no two
   frames under way have the same: o2n_pace_seen knows a frame by it. */
volatile uint32_t g_o2n_pace_stand; /* (sf526) a test's switch: 1: the world stands: the step is a frame's number and next to nothing, 1.6 to 3.1 us */
static double step_marked(int64_t ticks, uint32_t no)
{
    static double left;
    const double want = (double)ticks / (double)SECOND + left;
    const int64_t k = ((int64_t)(want * 1e7) & ~15ll) | (no & 15u);
    const double step = (double)k * 1e-7;
    left = want - step;
    left = left > 1e-5 || left < -1e-5 ? 0 : left;
    return step;
}

static int64_t least64(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

static int64_t most64(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

static volatile double g_step_now;
static void frame_begins(void *engine)
{
    o2n_chain_here(O2N_CHAIN_GAME); /* (sf444) */
    static uint64_t last; /* the frame before began */
    o2n_fp_fresh(); /* (sf362) */
    o2n_cheats_tick(); /* (7.32) */
    o2n_own_tick();
    const bool freed = o2n_lf_frame(); /* (sf555) a place is being loaded behind a filled screen: nobody sees this frame. (sf572) Before the time is read: it takes some */
    uint64_t now = armGetSystemTick();
    /* What the engine would have measured. */
    int64_t real = last ? least64((int64_t)(now - last), SECOND * 2 / 5) : SECOND / 30;
    int64_t step = real, sleep = 0;
    const bool on = g_o2n_pace_on != 0;
    o2n_spin_lock(&g_lock);
    /* Frames come through and their ends are seen: the rule knows where it stands. */
    const bool sound = on && !freed && g.vt && g.last_end && (int64_t)(now - g.last_end) < SECOND * 2 / 5 && g.begun - g.ended <= 8u;
    const uint32_t least = freed ? 1u : o2n_mh_least(g_least, sound, (uint32_t)US(most64(g.gpu, g_o2n_mh_sixty ? g.every : g.cpu)) /* (sf572) at 30 `every` has the wait for the display in it */, g_o2n_pace_n[PACEN_HELD], g_o2n_pace_n[PACEN_MORE]); /* (sf528) 1 in the open pause menu; else g_least. (At 60 the game's thread waits for the render thread, and its time comes to a refresh by that alone: there late pictures tell.) */
    uint32_t n = least;
    O2nPaceLog l;
    memset(&l, 0, sizeof(l));
    uint64_t due = 0;
    int64_t want = 0, left = 0, meant = 0;
    if (!sound) {
        g_o2n_pace_n[PACEN_ANEW] += g.set;
        g.set = false;
        g.debt = 0;
        if (g.begun - g.ended > 8u) {
            g.shown = g.ended = g.begun; /* nothing of them came out */
        }
    } else {
        const int64_t per = (int64_t)(g.per >> 8);
        g.set = true;
        if (g.last_go) {
            g.cpu += (least64((int64_t)(now - g.last_go), SECOND / 10) - g.cpu) / 5; /* what the engine's threads need, its waits included */
        }
        /* What a frame keeps the GPU busy (not from its start to its end: that has the waits for the engine's threads in it, which starting later makes
           longer, and the rule would run after its own tail, exp346). A rise counts at once. */
        const uint64_t told = __atomic_load_n(&g_busy, __ATOMIC_RELAXED);
        const int64_t busy = most64(least64(TICKS(told ? (uint32_t)told : __atomic_load_n(&g_o2n_gfx.gpu_frame_us, __ATOMIC_RELAXED)), SECOND / 10) - extra((uint32_t)(told >> 32)), 0);
        g.gpu += busy > g.gpu ? (busy - g.gpu) / 2 : (busy - g.gpu) * 3 / 20;
        const bool learn = g_o2n_pace_us[PU_LEARN] != 0;
        const int64_t tq = most64(g.gpu, g.cpu), t0 = most64(tq, g.every);
        const int64_t t = g.span <= t0 ? t0 : learn ? t0 + (g.span - t0) * (int64_t)g_o2n_pace_us[PU_LSPAN] / 1000 : g.span;
        const int64_t pace = g_o2n_pace_us[PU_SPAN] ? t : most64(tq, g.every); /* a frame after another, as fast as they can come */
        const int64_t low = TICKS(g_o2n_pace_us[learn ? PU_LBASE : PU_BASE]) + g.miss * (int64_t)g_o2n_pace_us[PU_MISS] / 1000;
        const int64_t kept = TICKS(g_o2n_pace_us[PU_KEEP] + (least == 1u ? g_o2n_pace_us[PU_SIXTY] : 0u)) + g.fell * (int64_t)g_o2n_pace_us[PU_TIMES] / 1000;
        /* (sf528) At a refresh a frame always the same in hand, SIXTY and KEEP: with more of it (28 ms after one hitch) every one of the window's images was drawn into, waiting or shown, the next frame waited a whole refresh for one, its end came late by
           that, and so the time in hand never went down again (exp573: every fourth frame 25 to 28 ms on the game's thread instead of 7, the menu back at 30 after seconds; no picture had been late). */
        const int64_t wait = g.behind && __atomic_load_n(&g_ahead, __ATOMIC_RELAXED) ? g.behind + g.job + TICKS(g_o2n_pace_us[PU_BEHIND]) + g.miss * (int64_t)g_o2n_pace_us[PU_MISS] / 1000 - per : 0; /* (7.32) (the ends come later than expected by up to miss) */
        const int64_t need = least64(most64(most64(kept, low), wait), least == 1u ? TICKS(g_o2n_pace_us[PU_KEEP] + g_o2n_pace_us[PU_SIXTY]) : LEFT_MOST), over = pace - (int64_t)least * per; /* over: what a frame takes longer than it is shown for: then the time in hand is used up on purpose, see HEAVY */
        const int64_t most_left = learn ? need + (LEFT_MOST - need) * (over <= 0 ? 0 : least64(over, TICKS(1000))) / TICKS(1000)
                                        : low + TICKS(g_o2n_pace_us[pace > (int64_t)least * per - TICKS(NEAR_LIMIT) ? PU_HEAVY : PU_LIGHT]);
        left = most_left;
        const uint32_t fly = g.begun - g.ended;
        /* The frames before this one, in turn: when the GPU will be through with each, when its pictures can be seen, for how long. */
        int64_t e = (int64_t)g.last_end, eq = e; /* eq: as if the GPU never had to wait for a list; the start goes by it, or it would come later and make those
                                                     waits longer (exp346) */
        const uint64_t soon = refresh_after((int64_t)now + MARGIN); /* what is handed over from now on */
        /* (sf289) A frame's own picture comes as many refreshes after the last one as their counts lie apart (showpic.c due_of, sf275: the time between two pictures is the game's between their frames), with made pictures and
           without. This went on predicting by the refreshes the last picture had itself, and by a flag for pictures ahead of time: one refresh off wherever frames cover 2 and 3 in turn, after a cut, and for as long as no scene
           was drawn (notes/pacing/rule4.py: 27 and 174 held refreshes a minute at 37 and 42 ms a frame, where it was 0 and 4; now 0 and 2). */
        const bool early = __atomic_load_n(&g_early, __ATOMIC_RELAXED) != 0;
        const uint64_t first = g.next > soon ? g.next : soon;
        const bool more_pictures = g_o2n_pace_us[PU_MADE] && !early && __atomic_load_n(&g_ahead, __ATOMIC_RELAXED); /* (sf421) */
        uint64_t own = g.pr, px = g.px; /* the refresh the last picture came at, and its count; then those of each frame under way */
        for (uint32_t k = g.begun > FLY ? g.begun - FLY : 0u; k != g.begun; k++) {
            const Frame *b = &g.f[k % FLY];
            const uint64_t to = b->x + b->n;
            if ((int32_t)(k - g.ended) >= 0) {
                const int64_t on_top = more_pictures ? extra_of(b->n) : 0;
                e = most64(most64(e + t, (int64_t)b->start + g.alone) + on_top, (int64_t)now);
                eq = most64(eq + tq + on_top, (int64_t)now);
            } else if (b->end) {
                e = eq = (int64_t)b->end;
            }
            if (to > px) {
                const uint64_t r = refresh_after(e + MARGIN), rest = early ? to - px - 1u : 0u; /* of its refreshes those after the one it is needed for */
                own += to - px - rest;
                own = own > r ? own : r;
                own = (own > first ? own : first) + rest;
                px = to;
            }
        }
        due = own + (early ? 1u : least);
        due = due > first ? due : first;
        const int64_t queued = e + t;                                              /* the GPU through with it if nothing waits */
        int64_t go = most64(refresh_at(due) - MARGIN - most_left, eq + tq - TICKS(g_o2n_pace_us[PU_EARLY])) - g.alone;
        if (g_o2n_pace_us[PU_CAMERA] && g.cam && __atomic_load_n(&g_ahead, __ATOMIC_RELAXED)) { /* (sf351) the made picture for the refresh after the last frame's own */
            go = least64(go, refresh_at(own + 1u > first ? own + 1u : first) - MARGIN - g.job - (g.behind ? most64(g.cam, g.look + g.behind) : g.cam) - TICKS(g_o2n_pace_us[PU_CAMERA]));
        }
        sleep = most64(0, least64(go - (int64_t)now, SECOND / 25));
        const int64_t end = most64(queued, (int64_t)now + sleep + g.alone);
        want = end;
        meant = refresh_at(due);
        const uint64_t there = refresh_after(end + MARGIN);
        due = there > due ? there : due;
        const int64_t spare = refresh_at(due) - MARGIN - end;
        const uint32_t most = g_o2n_pace_most < n ? n : g_o2n_pace_most > 4u ? 4u : g_o2n_pace_most;
        /* One picture is there for two refreshes as the game means it, more for one each. */
        const uint32_t pics = __atomic_load_n(&g_pictures, __ATOMIC_RELAXED), full = pics > 2u ? pics : 2u;
        const int64_t last = least64(low, TICKS(g_o2n_pace_us[PU_LAST])), next = most64(low, wait ? wait + TICKS(g_o2n_pace_us[PU_SPARE]) : 0); /* (7.32) next: and so much is to be left of this one that the picture behind it is there at its refresh, SPARE more than it is meant to have */
        while (n < most && spare + (int64_t)n * per - pace - (more_pictures ? extra_of(n) - extra_of(least) : 0) < (n < full && least != 1u ? next : last)) { /* (sf528) one refresh goes by what is left, not by what was missed */
            n++;
        }
        if (more_pictures) { /* its own end moves by the pictures it draws, and the refresh it is meant for by those it covers */
            want += extra_of(n) - extra_of(least);
            meant += (int64_t)(n - least) * per;
        }
        g_o2n_pace_n[PACEN_MORE] += n > least;
        due += early ? 0u : n - least; /* the refresh it is needed for */
        step = (int64_t)n * per;
        /* Refreshes at which nothing new came: the game's clock fell behind by them; it makes that up a twentieth faster. */
        const int64_t more = least64(g.debt, step / 20);
        g.debt -= more;
        step += more;
        l.sleep = (int32_t)US(sleep);
        l.spare = (int32_t)US(spare);
        l.gpu = (int32_t)US(g.gpu);
        l.cpu = (int32_t)US(g.cpu);
        l.alone = (int32_t)US(g.alone);
        l.every = (int32_t)US(g.every);
        l.miss = (int32_t)US(g.miss);
        l.span = (int32_t)US(g.span);
        l.fly = fly;
        g_o2n_pace_n[PACEN_DEEP] = fly > g_o2n_pace_n[PACEN_DEEP] ? fly : g_o2n_pace_n[PACEN_DEEP];
    }
    const uint32_t no = g.begun;
    Frame *f = &g.f[no % FLY];
    f->x = g.x;
    f->n = n;
    f->made = 0;
    f->end = f->first = f->before = 0;
    f->due = due;
    f->want = want;
    f->left = left;
    f->meant = meant;
    f->paced = sound;
    f->start = now + (uint64_t)sleep;
    f->log = g_o2n_pace_log_n;
    const double step_s = __builtin_expect(g_o2n_pace_stand != 0u, 0) ? (double)(16u | (no & 15u)) * 1e-7 : step_marked(step, no); /* (sf526) never nothing: the hair's physics divide by it (exp567 stopped there) */
    f->dt = on ? (float)step_s : -1.0f;
    g.x += n;
    g.begun = no + 1u;
    g.last_go = f->start;
    l.no = no;
    l.n = n;
    l.step = (uint32_t)US(step);
    l.start = (uint32_t)US(f->start);
    memcpy((void *)(uintptr_t)&g_o2n_pace_log[g_o2n_pace_log_n % O2N_PACE_RING], &l, sizeof(l));
    __atomic_store_n(&g_o2n_pace_log_n, g_o2n_pace_log_n + 1u, __ATOMIC_RELEASE);
    o2n_spin_unlock(&g_lock);
    if (sleep > 0) {
        svcSleepThread(sleep * 625ll / 12ll);
    }
    last = armGetSystemTick();
    *g_step = on ? step_s : (double)step / (double)SECOND;
    g_step_now = sound ? step_s : 0;
    *g_fixed = 1;
    g_engine(engine);
}

/* The engine's interface toolkit has a clock of its own: FSlateApplication::Tick reads the system's time (its CurrentTime at 0x350, the one before at
   0x358) and moves the interface's animations on by what lies between. The game's thread reaches that sooner or later after a frame's start, so the
   steps were uneven. While frames are paced, that clock goes on by the engine's own step. */
#define SLATE_NOW 0x350u
typedef void (*SlateTick)(void *app, uint32_t type);
static SlateTick g_slate;
static volatile double g_step_now; /* the step of the frame that runs now, s; 0: not paced */
static void slate_ticks(void *app, uint32_t type)
{
    static double clock;
    g_slate(app, type);
    if (!(type & 1u)) { /* ESlateTickType::Time */
        return;
    }
    volatile double *const t = (volatile double *)((uint8_t *)app + SLATE_NOW);
    const double step = g_step_now;
    if (step <= 0 || t[0] - clock > 0.6 || clock - t[0] > 0.1) { /* begins, or far from the system's time after a load */
        clock = step > 0 ? t[0] : 0;
        return;
    }
    t[1] = clock;
    clock += step;
    t[0] = clock;
}

uint64_t o2n_pace_slate_target(void)
{
    return (uint64_t)(uintptr_t)slate_ticks;
}

void o2n_pace_slate_ready(uint64_t engine_fn)
{
    g_slate = (SlateTick)(uintptr_t)engine_fn;
}

uint64_t o2n_pace_target(void)
{
    return (uint64_t)(uintptr_t)frame_begins;
}

void o2n_pace_ready(uint64_t engine_fn, uint64_t fixed_at, uint64_t step_at)
{
    g_fixed = (volatile uint8_t *)(uintptr_t)fixed_at;
    g_step = (volatile double *)(uintptr_t)step_at;
    g_engine = (EngineTime)(uintptr_t)engine_fn;
}

bool o2n_pace_live(void)
{
    if (!g_o2n_pace_on) {
        return false;
    }
    o2n_spin_lock(&g_lock);
    const bool live = g.set && armGetSystemTick() - g.last_go < (uint64_t)SECOND / 4;
    o2n_spin_unlock(&g_lock);
    return live;
}

/* --- its pictures (the graphics service thread), its end (the meter's thread) --------------------------------------------- */

uint32_t o2n_pace_frame(void)
{
    uint32_t n = 0;
    o2n_spin_lock(&g_lock);
    if (g_o2n_pace_on && g.begun != g.shown && g.f[g.shown % FLY].paced) {
        n = g.f[g.shown % FLY].n;
    }
    o2n_spin_unlock(&g_lock);
    return n;
}

/* (sf422) The lists of the next frame to be shown begin to run: how many refreshes it covers. The last moment at which that can change, for the pictures before its own are drawn now. LOOK: it gets one more, as long as there is a picture for it, when it will not be done
   so many us before its refresh. The game's clock falls behind by that refresh and makes it up a twentieth faster, as with a picture that stayed too long; but nothing stands still: the way to it is shown in three steps instead of two. */
uint32_t o2n_pace_look(void)
{
    uint32_t n = 0;
    o2n_spin_lock(&g_lock);
    Frame *const f = &g.f[g.shown % FLY];
    if (g_o2n_pace_on && g.begun != g.shown && f->paced) {
        n = f->n;
        if (g_o2n_pace_us[PU_LOOK] && g.vt && g.last_end && g.shown - g.ended < 4u && f->x + n > g.px && f->x + n - g.px <= 8u && n < __atomic_load_n(&g_pictures, __ATOMIC_RELAXED) && !__atomic_load_n(&g_early, __ATOMIC_RELAXED) && __atomic_load_n(&g_ahead, __ATOMIC_RELAXED)) {
            const int64_t now = (int64_t)armGetSystemTick(), t = most64(g.gpu, g.span);
            int64_t e = (int64_t)g.last_end;
            for (uint32_t k = g.ended; k != g.shown; k++) { /* what the GPU still has of the frames before it */
                const Frame *const b = &g.f[k % FLY];
                e = most64(most64(e, (int64_t)b->first) + t + extra(b->made), now);
            }
            e = most64(e, now) + t + extra_of(n);
            if (refresh_at(g.pr + (f->x + n - g.px)) - MARGIN - e < TICKS(g_o2n_pace_us[PU_LOOK])) {
                const int64_t per = (int64_t)(g.per >> 8);
                f->want += extra_of(n + 1u) - extra_of(n);
                f->meant += per;
                f->due++;
                f->n = ++n;
                if (g_o2n_pace_log_n - f->log < O2N_PACE_RING) {
                    g_o2n_pace_log[f->log % O2N_PACE_RING].n = n;
                }
                for (uint32_t k = g.shown + 1u; k != g.begun; k++) {
                    g.f[k % FLY].x++;
                    g.f[k % FLY].due++;
                    g.f[k % FLY].meant += per;
                }
                g.x++;
                g.debt = least64(g.debt + per, SECOND / 2);
                g_o2n_pace_n[PACEN_LATER]++;
            }
        }
    }
    o2n_spin_unlock(&g_lock);
    return n;
}

void o2n_pace_camera(uint64_t tick, uint32_t job_us, uint32_t made)
{
    o2n_spin_lock(&g_lock);
    Frame *f = &g.f[g.shown % FLY];
    if (g.begun != g.shown) {
        f->made = made;
    }
    if (g.begun != g.shown && f->paced && tick > f->start) {
        const int64_t way = least64((int64_t)(tick - f->start), SECOND / 10);
        g.cam += way > g.cam ? (way - g.cam) / 2 : (way - g.cam) / 32;
        g.job = TICKS(least64(job_us, 10000));
    }
    o2n_spin_unlock(&g_lock);
}

void o2n_pace_behind(uint64_t tick, uint32_t us)
{
    o2n_spin_lock(&g_lock);
    const Frame *const f = &g.f[g.shown % FLY];
    if (!us) {
        g.behind = g.look = 0;
    } else if (g.begun != g.shown && f->paced && tick > f->start) {
        const int64_t way = least64((int64_t)(tick - f->start), SECOND / 10), b = TICKS(least64(us, 30000));
        g.look += way > g.look ? (way - g.look) / 2 : (way - g.look) / 32;
        g.behind += b > g.behind ? (b - g.behind) / 2 : (b - g.behind) / 32;
        g.behind = g.behind ? g.behind : 1;
    }
    o2n_spin_unlock(&g_lock);
}

uint32_t o2n_pace_after(void)
{
    uint32_t n = g_least;
    o2n_spin_lock(&g_lock);
    if (g.begun - g.shown >= 2u && g.f[(g.shown + 1u) % FLY].paced) {
        n = g.f[(g.shown + 1u) % FLY].n;
    }
    o2n_spin_unlock(&g_lock);
    return n < 2u ? 2u : n;
}

/* The frame whose lists run now has the step dt (its View buffer's DeltaTime): which of the game's frames it is, when that is not the next one
   in turn. A frame that showed nothing was begun before it, or a picture was shown that no frame began. */
void o2n_pace_seen(float dt)
{
    o2n_spin_lock(&g_lock);
    const uint32_t from = g.begun - g.ended > FLY - 2u ? g.begun - (FLY - 2u) : g.ended;
    for (uint32_t no = from; no != g.begun; no++) {
        const float d = g.f[no % FLY].dt - dt;
        if (d > 3e-8f || d < -3e-8f) {
            continue;
        }
        while ((int32_t)(no - g.shown) > 0) {
            g.shown++;
            g_o2n_pace_n[PACEN_LOST]++;
        }
        while ((int32_t)(no - g.shown) < 0) {
            g.shown--;
            g_o2n_pace_n[PACEN_TWICE]++;
        }
        g_o2n_pace_n[PACEN_KNOWN]++;
        break;
    }
    o2n_spin_unlock(&g_lock);
}

uint32_t o2n_pace_present(uint32_t *no, uint64_t *x)
{
    uint32_t n = 0;
    *no = UINT32_MAX;
    *x = 0;
    o2n_spin_lock(&g_lock);
    if (g.begun == g.shown) {
        g_o2n_pace_n[PACEN_ALIEN]++;
    } else {
        /* More under way than the engine can have: some showed nothing. */
        while (g.begun - g.shown > 5u) {
            g.shown++;
            g_o2n_pace_n[PACEN_LOST]++;
        }
        *no = g.shown++;
        const Frame *f = &g.f[*no % FLY];
        n = g_o2n_pace_on && f->paced ? f->n : 0u;
        *x = f->x;
    }
    o2n_spin_unlock(&g_lock);
    return n;
}

/* Frame no has been presented: its first list went to the GPU at tick first, its last one now. */
void o2n_pace_put(uint32_t no, uint64_t first)
{
    o2n_spin_lock(&g_lock);
    if (no != UINT32_MAX && (int32_t)(no - g.ended) >= 0 && (int32_t)(g.begun - no) > 0) {
        g.f[no % FLY].first = first;
        g.f[no % FLY].before = g.last_put;
    }
    g.last_put = armGetSystemTick();
    o2n_spin_unlock(&g_lock);
}

void o2n_pace_done(uint32_t no, uint64_t tick)
{
    if (no == UINT32_MAX) {
        return;
    }
    o2n_spin_lock(&g_lock);
    if ((int32_t)(no - g.ended) < 0 || (int32_t)(g.begun - no) <= 0) {
        o2n_spin_unlock(&g_lock);
        return;
    }
    Frame *f = &g.f[no % FLY];
    const int64_t end = (int64_t)tick, before = (int64_t)g.last_end;
    const int64_t on_top = extra(f->made); /* (sf421) */
    const int64_t a = least64(end - on_top - (int64_t)f->start, SECOND / 5);
    const bool full = f->first && f->before && (int64_t)(f->first - f->before) < BACK; /* the engine's threads were busy: it had to queue there */
    const bool idle = !before || (int64_t)f->first > before + TICKS(500);              /* the GPU had been waiting for it */
    if (g_o2n_pace_us[PU_LEARN]) { /* its way without the wait for the frame before it on the GPU: with it the rule started frames so early that they waited, and learned that they take that long */
        const int64_t wait = f->first && before > (int64_t)f->first ? before - (int64_t)f->first : 0, own = a - wait;
        if (own < g.alone || !full) {
            g.alone += (own - g.alone) * 3 / 10;
        }
    } else if (a < g.alone) {
        g.alone += !idle || full ? (a - g.alone) * 3 / 10 : (a - g.alone) / 20;
    } else if (idle && !full) {
        g.alone += (a - g.alone) * 3 / 10;
    }
    g.every += ((full && before ? least64(end - on_top - before, SECOND / 10) : g.gpu) - g.every) * 3 / 20;
    if (f->first) {
        const int64_t span = least64(end - on_top - (before > (int64_t)f->first ? before : (int64_t)f->first), SECOND / 10);
        g.span += span > g.span ? (span - g.span) * 3 / 10 : (span - g.span) * 3 / 20;
    }
    if (f->want) {
        const int64_t miss = least64(end - f->want, TICKS(25000));
        g.miss = miss > g.miss * 99 / 100 ? miss : g.miss * 99 / 100;
    }
    if (f->left) {
        const int64_t fell = f->left - (f->meant - MARGIN - end), was = g.fell * (int64_t)g_o2n_pace_us[PU_FADE] / 10000;
        g.fell = fell > was && fell <= TICKS(g_o2n_pace_us[PU_FMOST]) ? least64(fell, TICKS(40000)) : was;
    }
    g.last_end = f->end = tick;
    g.ended = no + 1u;
    if (f->due && g_o2n_pace_log_n - f->log < O2N_PACE_RING) {
        g_o2n_pace_log[f->log % O2N_PACE_RING].late = (int32_t)US(end + MARGIN - refresh_at(f->due));
        g_o2n_pace_log[f->log % O2N_PACE_RING].back = f->first && f->before ? (int32_t)US((int64_t)(f->first - f->before)) : 0;
    }
    o2n_spin_unlock(&g_lock);
}
