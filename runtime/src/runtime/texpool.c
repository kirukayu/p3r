/* P3R fork (sf180): the game's texture pool follows the memory that is free. See o2n/texpool.h. */

#include <switch.h>

#include "o2n/gfx.h"
#include "o2n/log.h"
#include "o2n/pagecache.h"
#include "o2n/texpool.h"

/* Looked at this often; the engine reads the pool once a frame and goes through its textures in a few frames. */
#define TP_EVERY_NS (100ull * 1000000ull)
/* The pool moves in steps. (sf477) A texture that streams in needs room for its old and its new levels until it is there, up to 50 MB
   more than it will take (r.Streaming.MaxTempMemoryAllowed): what is missing for less than TP_SOFT looks is that, and the pool falls
   to the most there was in that time. It falls at once only when less than 9/16 of the reserve is left. It rises to the least there
   was in the last TP_LOOKS looks, by two steps or more, and not before TP_CALM_NS have passed since it last fell. Until then it fell
   at once and rose after two seconds: where memory was short every rise made the next fall, all day long. A fall within TP_AGAIN_NS of
   a rise doubles the wait for the next one, up to 32 times; TP_FORGET_NS without a fall, or a lot more room, and it is as before. */
#define TP_STEP_MB 16u
#define TP_LOOKS 20u
#define TP_SOFT 15u
#define TP_CALM_NS (2000ull * 1000000ull)
#define TP_AGAIN_NS (10000ull * 1000000ull)
#define TP_FORGET_NS (90000ull * 1000000ull)
#define TP_ELSEWHERE_MB 128u
/* Of the process's free memory this much is the runtime's and the system's, never counted as the game's (with page_cache on:
   what that keeps free). */
#define TP_OURS (96ull << 20)
/* The page cache's object (P3R's main 0x1839f60 sets it up): bytes it may still map, bytes mapped but not in use. */
#define TP_CACHE_LEFT 0x20u
#define TP_CACHE_HELD 0x28u
/* A value outside of this is not the variable (MB). */
#define TP_SANE_MIN 16
#define TP_SANE_MAX 16384

volatile uint32_t g_o2n_texpool_fix;
volatile uint32_t g_o2n_texpool_now[3];
volatile uint32_t g_o2n_texpool_calm = 1u; /* (sf477) a test's switch: 0: falls at once and rises after two seconds */
volatile uint32_t g_o2n_texpool_n[4];     /* (sf477) falls, those at once, rises, how often the wait was doubled */

static struct {
    bool on;
    uint64_t pool_ptr, cache, used_ptr;
    uint32_t least, most, spare; /* MB */
    u64 last, fell, rose;        /* ticks */
    uint32_t low, high, falls, rises, seen; /* since the last report */
    uint32_t told;               /* the pool the last report named */
    bool odd;                    /* the variable held something else: hands off */
    uint16_t look[TP_LOOKS];     /* (sf477) what the pool could have been, the last looks */
    uint32_t looks, again;
    uint64_t boost_ptr; /* (sf527) */
    uint32_t boost;     /* per cent */
} g_tp;

void o2n_texpool_setup(uint64_t pool_ptr, uint64_t cache, uint64_t used_ptr, uint32_t least_mb, uint32_t most_mb,
                       uint32_t spare_mb)
{
    g_tp.pool_ptr = pool_ptr;
    g_tp.cache = cache;
    g_tp.used_ptr = used_ptr;
    g_tp.least = least_mb;
    g_tp.most = most_mb;
    g_tp.spare = spare_mb;
    g_tp.on = true;
    O2N_INFO("textures: the game's pool follows the free memory: %u to %u MB, %u MB kept free (texture_pool)", least_mb,
             most_mb, spare_mb);
}

/* (sf527) The streamer reckons with the width of the view the game draws; the upscaler shows more than that. */
volatile uint32_t g_o2n_texboost;
void o2n_texpool_boost(uint64_t boost_ptr, uint32_t pct)
{
    g_tp.boost_ptr = boost_ptr;
    g_tp.boost = pct;
    O2N_INFO("textures: the game's streamer asks for %u per cent of what it reckons (texture_boost)", pct);
}

static void boost_keep(void)
{
    if (!g_tp.boost_ptr) {
        return;
    }
    volatile uint32_t *const v = (volatile uint32_t *)*(volatile uint64_t *)g_tp.boost_ptr; /* floats, by their bits: the game thread's copy, the render thread's */
    const uint32_t pct = g_o2n_texboost ? g_o2n_texboost : g_tp.boost;
    const union {
        float f;
        uint32_t u;
    } want = {.f = (float)pct * 0.01f};
    if (!v || v[0] == want.u) {
        return;
    }
    const union {
        uint32_t u;
        float f;
    } have = {.u = v[0]};
    if (!(have.f >= 0.05f && have.f <= 64.0f)) {
        g_tp.boost_ptr = 0;
        O2N_ERR("textures: texture_boost's place holds no such number (0x%x): it stays as the game has it", v[0]);
        return;
    }
    v[0] = want.u;
    v[1] = want.u;
}

static uint64_t process_free(void)
{
    u64 used = 0, total = 0;
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    return total > used ? total - used : 0;
}

static uint32_t step_down(uint32_t mb)
{
    mb -= mb % TP_STEP_MB;
    return mb < g_tp.least ? g_tp.least : mb > g_tp.most ? g_tp.most : mb;
}

/* (sf477) The pool it is to have, from the one it has: want is what there is for it now, raw the same to the megabyte. */
static uint32_t calm(uint32_t set, uint32_t want, uint32_t raw, uint32_t room_mb, u64 now)
{
    g_tp.look[g_tp.looks % TP_LOOKS] = (uint16_t)(raw < 0xFFFFu ? raw : 0xFFFFu);
    g_tp.looks++;
    uint32_t most = 0, least = 0xFFFFu;
    for (uint32_t i = 0; i < TP_LOOKS && i < g_tp.looks; i++) {
        const uint32_t v = g_tp.look[(g_tp.looks - 1u - i) % TP_LOOKS];
        most = i < TP_SOFT && v > most ? v : most;
        least = v < least ? v : least;
    }
    most = step_down(most);
    least = step_down(least);
    if (g_tp.again && armTicksToNs(now - g_tp.fell) >= TP_FORGET_NS) {
        g_tp.again = 0;
    }
    const bool at_once = room_mb < g_tp.spare * 9u / 16u && want < set, soon = g_tp.looks >= TP_SOFT && most < set;
    if (at_once || soon) {
        if (g_tp.rose && armTicksToNs(now - g_tp.rose) < TP_AGAIN_NS) {
            g_tp.again += g_tp.again < 5u;
            g_o2n_texpool_n[3]++;
        }
        g_tp.fell = now;
        g_tp.falls++;
        g_o2n_texpool_n[0]++;
        g_o2n_texpool_n[1] += at_once;
        return at_once ? want : most;
    }
    if (g_tp.looks >= TP_LOOKS && least >= set + 2u * TP_STEP_MB &&
        (armTicksToNs(now - g_tp.fell) >= TP_CALM_NS << g_tp.again || (least >= set + TP_ELSEWHERE_MB && armTicksToNs(now - g_tp.fell) >= TP_CALM_NS))) {
        g_tp.rose = now;
        g_tp.rises++;
        g_o2n_texpool_n[2]++;
        return least;
    }
    return set;
}

void o2n_texpool_tick(void)
{
    /* The game's static constructors set the two pointers; by its first presents they have long run. */
    if (!g_tp.on || g_tp.odd || __atomic_load_n(&g_o2n_gfx.frames, __ATOMIC_RELAXED) < 30u) {
        return;
    }
    const u64 now = armGetSystemTick();
    if (armTicksToNs(now - g_tp.last) < TP_EVERY_NS) {
        return;
    }
    g_tp.last = now;
    volatile int32_t *var = (volatile int32_t *)*(volatile uint64_t *)g_tp.pool_ptr;
    const volatile int32_t *used = (const volatile int32_t *)*(volatile uint64_t *)g_tp.used_ptr;
    if (!var || !used) {
        return;
    }
    boost_keep();
    const int32_t have = var[0], kb = used[0];
    const uint64_t left = *(const volatile uint64_t *)(g_tp.cache + TP_CACHE_LEFT);
    const uint64_t held = *(const volatile uint64_t *)(g_tp.cache + TP_CACHE_HELD);
    if (have < TP_SANE_MIN || have > TP_SANE_MAX || kb < 0 || left > (8ull << 30) || held > (8ull << 30)) {
        g_tp.odd = true;
        O2N_ERR("textures: texture_pool's places do not hold what they should (pool %d, textures %d KB, page cache 0x%lx "
                "0x%lx): the pool stays as the game has it", have, kb, (unsigned long)left, (unsigned long)held);
        return;
    }
    const uint64_t kept = o2n_pagecache_keep(), ours = kept ? kept : TP_OURS;
    uint64_t room = process_free();
    room = room > ours ? room - ours : 0;
    room = (left < room ? left : room) + held;
    const uint32_t tex_mb = (uint32_t)kb >> 10, room_mb = (uint32_t)(room >> 20);
    uint32_t want = tex_mb + room_mb;
    want = want > g_tp.spare ? want - g_tp.spare : 0;
    const uint32_t raw = want;
    want = step_down(want);
    const uint32_t fix = g_o2n_texpool_fix;
    if (fix >= (uint32_t)TP_SANE_MIN && fix <= (uint32_t)TP_SANE_MAX) {
        want = fix;
    }
    uint32_t set = (uint32_t)have;
    if (g_o2n_texpool_calm && !fix) {
        set = calm(set, want, raw, room_mb, now);
    } else if (want < set) {
        g_tp.fell = now;
        g_tp.falls++;
        set = want;
    } else if (want > set && (fix || (want >= set + 2u * TP_STEP_MB && armTicksToNs(now - g_tp.rose) >= 250000000ull &&
                                      armTicksToNs(now - g_tp.fell) >= TP_CALM_NS))) {
        g_tp.rose = now;
        g_tp.rises++;
        set = want;
    }
    if (set != (uint32_t)have) {
        var[0] = (int32_t)set; /* the game thread's copy, then the render thread's */
        var[1] = (int32_t)set;
    }
    g_o2n_texpool_now[0] = set;
    g_o2n_texpool_now[1] = tex_mb;
    g_o2n_texpool_now[2] = room_mb;
    if (!g_tp.seen || set < g_tp.low) {
        g_tp.low = set;
    }
    if (!g_tp.seen || set > g_tp.high) {
        g_tp.high = set;
    }
    g_tp.seen++;
}

void o2n_texpool_report(void)
{
    if (!g_tp.on || !g_tp.seen || (g_tp.falls + g_tp.rises == 0 && g_tp.told == g_o2n_texpool_now[0])) {
        return;
    }
    O2N_INFO("status: texture pool %u MB (%u to %u since the last line, %u falls, %u rises); textures %u MB, the game could "
             "still take %u MB", g_o2n_texpool_now[0], g_tp.low, g_tp.high, g_tp.falls, g_tp.rises, g_o2n_texpool_now[1],
             g_o2n_texpool_now[2]);
    g_tp.told = g_o2n_texpool_now[0];
    g_tp.falls = g_tp.rises = g_tp.seen = 0;
}
