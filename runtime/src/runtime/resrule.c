/*
 * The size of the view by the port's own rule (resrule.h). rule() runs on the engine's render thread at the start of a frame: no libc, no log, nothing that waits. Offsets are main.elf's.
 */

#include <arm_neon.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "o2n/gfx.h"
#include "o2n/hook.h"
#include "o2n/loadfast.h"
#include "o2n/pacing.h" /* o2n_fp_fresh */
#include "o2n/portmenu.h" /* (sf490) g_o2n_cam_still */
#include "o2n/resrule.h"
#include "o2n/util.h"

#define RR_DELTA 0x47b000u  /* where main.elf's text begins in the main that runs */
#define F_RULE 0x36504a0u   /* FDynamicResolutionHeuristicProxy::RefreshCurentFrameResolutionFraction_RenderThread */
#define F_WORD 0xd503237fu  /* pacibsp */
#define CV_MIN 0x85cab48u   /* r.DynamicRes.MinScreenPercentage, .Max..., .MinResolutionChangePeriod: where the pointer to each lies; its render thread's copy 4 bytes in */
#define CV_MAX 0x85cab60u
#define CV_PERIOD 0x85cac08u
#define FULL 921600.0f      /* 1280 x 720: a fraction of 1 */
#define KEEP 8u
#define UNFED 20u           /* calls without a frame read before the engine's rule may take over again */
#define START 0.7f          /* the size to begin with where none is known */
#define SPAN 32u            /* calls; the least size of the last one or two spans is where another place begins */
#define RESTS 6u             /* (sf490) frames the camera has stood: the goals for one that stands */
#define LATER 90u            /* (sf504) frames behind the last change after which a camera that stands may be given more once again ... */
#define AGAIN 2u             /* ... so many times */
#define STANDS 100.0f       /* a period this long is the camera's that stands (port_menu.c RS_ENDLESS) */

volatile uint32_t g_o2n_rr_set[O2N_RR_SETS] = {27000, 30500, 28200, 376, 5, 1350, 1, 3, 5, 1060, 1, 28500, 31000, 29300, 31500, 33000, 32300, 31500, 75, 1, 2000, 20, 15};
volatile uint32_t g_o2n_rr_on, g_o2n_rr_n[O2N_RRN_N], g_o2n_rr_rough;
volatile O2nRrLog g_o2n_rr_log[O2N_RR_LOG];
volatile uint32_t g_o2n_rr_log_n;
static uint32_t g_scale = 1000;
static uint8_t *g_b;
static void (*g_own)(uint8_t *);

/* The service thread writes, the render thread reads: one word a frame, us << 32 | thousand pixels << 16 | the frame's low bits, so that neither can see half of one. */
static uint64_t g_fed[16];
static uint32_t g_fed_n;

void o2n_rr_scale(uint32_t thousandths)
{
    __atomic_store_n(&g_scale, thousandths, __ATOMIC_RELAXED);
}

#define WHOLE 0x40000000u /* (sf473) of the word's us: the game's work and one made picture's; (sf500) that one apart, here: us of one ahead of a moving camera << 32 | of a standing one */
static uint64_t g_pics;
void o2n_rr_note(uint32_t no, uint32_t us, uint32_t px, uint32_t moving, uint32_t standing)
{
    if (!px || !us || us > 200000u || o2n_lf_lately()) { /* (sf564) nor a frame of a load, nor the first ones behind it: the new place began at the least size for a quarter of a second (sizes.py, exp596) */
        return;
    }
    if (moving) {
        __atomic_store_n(&g_pics, (uint64_t)moving << 32 | standing, __ATOMIC_RELAXED);
        us |= WHOLE;
    }
    const uint32_t n = __atomic_load_n(&g_fed_n, __ATOMIC_RELAXED);
    __atomic_store_n(&g_fed[n % 16u], (uint64_t)us << 32 | (uint64_t)((px + 500u) / 1000u) << 16 | (no & 0xFFFFu), __ATOMIC_RELAXED);
    __atomic_store_n(&g_fed_n, n + 1u, __ATOMIC_RELEASE);
}

static float cv(uint32_t at, bool whole)
{
    uint64_t p;
    memcpy(&p, g_b + at, 8);
    uint32_t w;
    memcpy(&w, (const uint8_t *)(uintptr_t)p + 4, 4);
    float f;
    memcpy(&f, &w, 4);
    return whole ? (float)(int32_t)w : f;
}

static float most64f(float a, float b)
{
    return a > b ? a : b;
}

/* The pixels at which a frame that took us for px would have taken goal: its time goes with px + base. */
static float fit(float us, float px, float goal, float base)
{
    return (px + base) * goal / us - base;
}

static void put(uint8_t *x, float f)
{
    memcpy(x + 0x20, &f, 4);
    const uint32_t zero = 0;
    memcpy(x + 0x18, &zero, 4); /* the engine's own count since the last change */
}

static void rule(uint8_t *x)
{
    float f;
    memcpy(&f, x + 0x20, 4);
    if (!__atomic_load_n(&g_o2n_rr_on, __ATOMIC_RELAXED) || !(f > 0.05f && f <= 2.0f)) {
        g_own(x);
        return;
    }
    static uint32_t seen, since, have; /* frames read; frames since the last change; how many of us, px are there */
    static float us[KEEP], px[KEEP];   /* the newest first */
    static bool whole;                 /* (sf473) they are the game's work and one made picture's */
    static float rough = 4000.0f;      /* (sf491) */
    static bool rested;                /* (sf500) the camera stood when it was last asked */
    static float still_rough;          /* (sf502) `rough` since it came to rest */
    static uint32_t again;             /* (sf504) steps up in this rest behind the time in which the size settles */
    static uint32_t longs, pushed;     /* (sf511) how many frames were too long lately, in this rest; frames the stick has been pushed */
    g_o2n_rr_n[O2N_RRN_CALLS]++;
    since++;
    o2n_fp_fresh(); /* what the card has finished since the pacing asked, a dozen ms ago */
    const uint32_t n = __atomic_load_n(&g_fed_n, __ATOMIC_ACQUIRE);
    static uint32_t dumb, spell;   /* calls without a frame read; calls with one since the span began */
    static float low, low_before;  /* the least size of this span and of the last */
    const float top = cv(CV_MAX, false) * 0.01f, floor_ = cv(CV_MIN, false) * 0.01f;
    if (top > 0.05f && top <= 2.0f && f > top * 1.0005f) {
        /* (sf349v) More than the player allows: the engine has begun anew, at the full size, as it does where another place is loaded. There the upscaler has nothing to do, so nobody notes a frame's pixels, and this rule would be told nothing any more: 1280x720 at 24 frames
           a second, without a made picture, until the next load (exp473). The size goes on from what the last place needed. */
        float to = low > 0.05f && low_before > 0.05f ? (low < low_before ? low : low_before) : low > 0.05f ? low : START;
        to = to > top ? top : to < floor_ ? floor_ : to;
        put(x, to);
        seen = n;
        have = since = dumb = 0;
        g_o2n_rr_n[O2N_RRN_ANEW]++;
        return;
    }
    if (n - seen > 8u) { /* the first time, or nobody asked for a while (a film, a menu): what is older says nothing */
        seen = n - 1u;
        have = 0;
    }
    const uint32_t from = seen;
    const uint64_t pics = __atomic_load_n(&g_pics, __ATOMIC_RELAXED);
    const float moving = (float)(uint32_t)(pics >> 32), standing = g_o2n_rr_set[O2N_RR_CALM] ? (float)(uint32_t)pics : moving;
    for (; seen != n; seen++) {
        const uint64_t w = __atomic_load_n(&g_fed[seen % 16u], __ATOMIC_RELAXED);
        memmove(us + 1, us, sizeof(us) - sizeof(us[0]));
        memmove(px + 1, px, sizeof(px) - sizeof(px[0]));
        const bool whole_ = ((uint32_t)(w >> 32) & WHOLE) != 0;
        if (whole_ != whole) { /* (sf473) made pictures have come or gone: another measure */
            whole = whole_;
            have = 0;
        }
        us[0] = (float)((uint32_t)(w >> 32) & ~WHOLE);
        px[0] = (float)((uint32_t)(w >> 16) & 0xFFFFu) * 1000.0f;
        have += have < KEEP;
        if (have > 1u) { /* (sf491) at one and the same size: how far over the least of the frames before it, six at the most */
            const float all = (float)g_o2n_rr_set[O2N_RR_BASE] * 1000.0f, at = (400000.0f + all) * 1.0f;
            const float more = whole ? moving : 0.0f, t = (us[0] + more) * at / (px[0] + all);
            float least_ = 1.0e9f;
            for (uint32_t i = 1; i < have && i <= 6u; i++) {
                const float v = (us[i] + more) * at / (px[i] + all);
                least_ = v < least_ ? v : least_;
            }
            const float rise = t > least_ ? t - least_ : 0.0f;
            rough *= 0.985f;
            rough = rise > rough ? rise : rough;
            still_rough = !rested ? 0.0f : rise > still_rough * 0.985f ? rise : still_rough * 0.985f;
            g_o2n_rr_rough = (uint32_t)(rough < 100000.0f ? rough : 100000.0f);
        }
        const uint32_t k = g_o2n_rr_log_n;
        volatile O2nRrLog *const l = &g_o2n_rr_log[k % O2N_RR_LOG];
        l->no = (uint32_t)w & 0xFFFFu;
        l->us = ((uint32_t)(w >> 32) & ~WHOLE) + (whole ? (uint32_t)(rested ? standing : moving) : 0u);
        l->px = (uint32_t)(w >> 16) & 0xFFFFu;
        l->now = (uint32_t)(f * 1000.0f + 0.5f) | since << 16;
        g_o2n_rr_log_n = k + 1u;
    }
    g_o2n_rr_n[O2N_RRN_READ] += n - from;
    dumb = n == from ? dumb + 1u : 0u;
    const uint32_t held = g_o2n_rr_set[O2N_RR_HELD];
    pushed = !o2n_pm_pushed() ? 0u : pushed < 100000u ? pushed + 1u : pushed;
    const bool rests = whole && g_o2n_rr_set[O2N_RR_S_GOAL] && __atomic_load_n(&g_o2n_cam_still, __ATOMIC_RELAXED) >= RESTS && !(g_o2n_rr_set[O2N_RR_CALM] && pushed && (!held || pushed <= held)); /* (sf490), (sf500), (sf511) */
    const bool sets_off = rested && !rests && g_o2n_rr_set[O2N_RR_CALM];
    rested = rests;
    again = rests ? again : 0u;
    longs = rests ? longs : 0u;
    if ((n == from && !sets_off) || !have) {
        /* Nobody has ever told it anything, or nobody does and the frames are long: then the engine's own, which reads its own numbers. */
        if (dumb > UNFED && (!g_o2n_rr_n[O2N_RRN_READ] || (float)__atomic_load_n(&g_o2n_gfx.gpu_frame_us, __ATOMIC_RELAXED) > (float)g_o2n_rr_set[O2N_RR_HIGH] * (float)__atomic_load_n(&g_scale, __ATOMIC_RELAXED) * 0.001f)) {
            g_o2n_rr_n[O2N_RRN_MISSED]++;
            g_own(x);
        }
        return; /* nothing new of the card; in a menu, a film or a load the size stays what it was: the engine's rule would go up to the full 1280x720 there, and the world's next frame take 45 ms */
    }
    if (++spell >= SPAN) {
        spell = 0;
        low_before = low;
        low = f;
    }
    low = low > 0.05f && low < f ? low : f;
    const float scale = (float)__atomic_load_n(&g_scale, __ATOMIC_RELAXED) * 0.001f;
    float goal = (float)g_o2n_rr_set[rests ? O2N_RR_S_GOAL : whole ? O2N_RR_T_GOAL : O2N_RR_GOAL] * scale, high = (float)g_o2n_rr_set[rests ? O2N_RR_S_HIGH : whole ? O2N_RR_T_HIGH : O2N_RR_HIGH] * scale, gentle = (float)g_o2n_rr_set[rests ? O2N_RR_S_GENTLE : whole ? O2N_RR_T_GENTLE : O2N_RR_GENTLE] * scale;
    const float jumps = rests && g_o2n_rr_set[O2N_RR_CALM] ? still_rough : rough, keep_free = jumps > 800.0f ? (jumps - 800.0f) * (float)g_o2n_rr_set[O2N_RR_SPARE] * 0.01f * scale : 0.0f, more = whole ? (rests ? standing : moving) : 0.0f; /* (sf500) more: the made picture's part */
    if (rests && g_o2n_rr_set[O2N_RR_CALM]) { /* (sf500) people walk past a camera that stands as well */
        goal -= keep_free;
        gentle -= keep_free;
    }
    if (whole && !rests && g_o2n_rr_set[O2N_RR_ROOM]) { /* (sf491) */
        const float up_to = (float)g_o2n_rr_set[O2N_RR_ROOM] * scale - keep_free;
        if (up_to > goal) {
            high = high > up_to + 2000.0f * scale ? high : up_to + 2000.0f * scale;
            gentle += up_to - goal;
            goal = up_to;
        }
    }
    const float base = (float)g_o2n_rr_set[O2N_RR_BASE] * 1000.0f, lo = cv(CV_MIN, false) * 0.01f, hi = cv(CV_MAX, false) * 0.01f, now = f * f * FULL;
    if (!(lo > 0.05f && hi >= lo && hi <= 2.0f)) {
        return;
    }
    const float least = lo * lo * FULL, most = hi * hi * FULL;
    const float period = cv(CV_PERIOD, true);
    const uint32_t both_ = g_o2n_rr_set[period > STANDS ? O2N_RR_STILL : O2N_RR_BOTH], both = both_ < 1u ? 1u : both_ > KEEP ? KEEP : both_, keep_ = g_o2n_rr_set[O2N_RR_KEEP], keep = keep_ < 1u ? 1u : keep_ > KEEP ? KEEP : keep_;
    float to = now;
    uint32_t why = 0;
    /* What each frame would have taken at today's size: it was drawn at another, some frames ago. */
    bool over = have >= both;
    float light = 0.0f, heavy = 1.0e12f, mean = 0.0f;
    for (uint32_t i = 0; i < have && i < (keep > both ? keep : both); i++) {
        const float t = (us[i] + more) * (now + base) / (px[i] + base), p = fit(us[i] + more, px[i], goal, base);
        if (i < both) {
            over = over && t > high;
            light = p > light ? p : light;
        }
        if (i < keep) {
            heavy = p < heavy ? p : heavy;
            mean += t;
        }
    }
    const float each = mean / (float)(have < keep ? have : keep);
    const uint32_t long_ = g_o2n_rr_set[O2N_RR_LONG];
    if (rests && long_ && n != from) { /* (sf511) the newest frame's work at today's size */
        const float t = (us[0] + more) * (now + base) / (px[0] + base);
        longs = t > high ? (longs + long_ < 2u * long_ ? longs + long_ : 2u * long_) : longs ? longs - 1u : 0u;
        if (longs >= 2u * long_ && now > least * 1.001f) {
            float most_ = 0.0f;
            for (uint32_t i = 0; i < have; i++) {
                const float v = (us[i] + more) * (now + base) / (px[i] + base);
                most_ = v > most_ ? v : most_;
            }
            put(x, vget_lane_f32(vsqrt_f32(vdup_n_f32(most64f(most64f(fit(most_, now, goal, base), now * 0.85f), least) / FULL)), 0)); /* (a hitch is no reason to stand there at the least size) */
            since = longs = 0;
            again = AGAIN;
            g_o2n_rr_n[O2N_RRN_FELL]++;
            return;
        }
    }
    const float off_ = (float)g_o2n_rr_set[O2N_RR_MORE] * scale;
    if (sets_off && each + off_ > goal && now > least * 1.001f) { /* (sf500) the frame that begins now is the first one the camera moves in */
        to = fit(each + off_, now, goal, base);
        why = O2N_RRN_OFF;
    } else if (over && now > least * 1.001f) {
        to = light < now ? light : now;
        why = O2N_RRN_FELL;
    } else {
        const uint32_t wait = g_o2n_rr_set[O2N_RR_WAIT];
        const bool may = period <= STANDS || (float)since >= period, later = !may && rests && g_o2n_rr_set[O2N_RR_CALM] && since >= LATER && again < AGAIN; /* (sf504) */
        if (have >= keep && since >= wait && (may || later)) {
            mean /= (float)keep;
            if (mean > gentle && now > least * 1.001f && !later) {
                to = fit(mean, now, goal, base);
                why = O2N_RRN_DOWN;
            } else {
                const float step = now * (float)g_o2n_rr_set[O2N_RR_UP] * 0.001f, up = heavy < step ? heavy : step;
                if ((up < most ? up : most) > now * (later ? 1.1f : (float)g_o2n_rr_set[O2N_RR_LEAST] * 0.001f)) {
                    again += later;
                    to = up;
                    why = O2N_RRN_UP;
                }
            }
        }
    }
    to = to < least ? least : to > most ? most : to; /* the player's limits hold whatever the card says */
    if (to == now || (!why && to > now * 0.999f && to < now * 1.001f)) {
        return;
    }
    put(x, vget_lane_f32(vsqrt_f32(vdup_n_f32(to / FULL)), 0));
    since = 0;
    if (why) {
        g_o2n_rr_n[why]++;
    }
}

uint64_t o2n_rr_reserve_words(void)
{
    return o2n_hook_reserve_words(1) + O2N_WRAP_FAR_WORDS;
}

bool o2n_rr_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz)
{
    /* What is relied on: where the function keeps the size, the count since the last change, and which settings it reads. */
    static const struct {
        uint32_t off, word;
    } k_is[] = {
        {F_RULE, F_WORD},         {0x3650a50u, 0xf9400d15u}, /* ldr x21, [x8, #0x18]: the most */
        {0x3650ab8u, 0xb9401a68u}, /* ldr w8, [x19, #0x18] */
        {0x3650abcu, 0xf9460529u}, /* ldr x9, [x9, #0xc08]: the period */
        {0x3650ae4u, 0xbd002260u}, /* str s0, [x19, #0x20] */
    };
    for (uint32_t k = 0; k < sizeof(k_is) / sizeof(k_is[0]); k++) {
        const uint64_t off = k_is[k].off + RR_DELTA;
        const uint32_t have = off + 4u <= text_size ? o2n_rd32(img + off) : 0;
        if (have != k_is[k].word) {
            o2n_snprintf(err, errsz, "0x%08x at +0x%lx, not 0x%08x", have, (unsigned long)off, k_is[k].word);
            return false;
        }
    }
    if (t->patch_used + o2n_rr_reserve_words() > t->patch_cap) {
        o2n_snprintf(err, errsz, "patch area full");
        return false;
    }
    uint64_t own = 0;
    if (!o2n_hook_install_wrap_at(img, text_size, at, t, F_RULE + RR_DELTA, (uint64_t)(uintptr_t)rule, &own, err, errsz)) {
        return false;
    }
    g_own = (void (*)(uint8_t *))(uintptr_t)own;
    g_b = (uint8_t *)(uintptr_t)(at + RR_DELTA);
    g_o2n_rr_on = on;
    return true;
}
