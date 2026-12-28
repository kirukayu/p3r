/* P3R fork (sf245 to sf247): the engine's garbage collection when nobody sees it. See o2n/gccalm.h. */

#include <stdbool.h>
#include <string.h>

#include "o2n/gccalm.h"
#include "o2n/gfx.h"
#include "o2n/texpool.h"

/* UEngine, UE 4.27.2 as P3R's main has it (ConditionalCollectGarbage, main.elf 0x3b9e2b0) */
#define ENGINE_SINCE 0xa48u /* TimeSinceLastPendingKillPurge, s */
#define ENGINE_FULL 0xa4cu  /* bFullPurgeTriggered */
/* The way to the camera's last view (the reflection tables' offsets): UEngine::GameViewport, UGameViewportClient::GameInstance, UGameInstance::LocalPlayers (an
   array), UPlayer::PlayerController, APlayerController::PlayerCameraManager, APlayerCameraManager::CameraCachePrivate and its POV: the place, the angles, the
   field of view, floats. */
static const uint32_t k_way[6] = {0x780u, 0x78u, 0x38u, 0x0u, 0x30u, 0x2b8u};
#define CAM_POV (0x1ae0u + 0x10u)
#define JUMP_FAR 100.0f  /* units (cm) in a frame, and three times the frame's before: a camera that flies does not jump */
#define JUMP_TURN 15.0f  /* degrees in a frame, likewise */
#define WAIT_MENU 45u    /* frames the pause menu has covered the world before it counts as a good moment */
#define WAIT_QUIET 3u    /* levels: frames without another wish */
#define WAIT_LEVELS 8u   /* ... and at the most */
#define GC_NEVER 3600.0f /* the engine's own clock meanwhile */

volatile uint32_t g_o2n_gc_calm;
volatile uint32_t g_o2n_gc_room = 192u;
volatile uint32_t g_o2n_gc_late = 600u, g_o2n_gc_jump = 300u; /* (sf343) were 60 and 45 */
extern volatile uint32_t g_o2n_us_n[]; /* nvn_dk.c, gpu_unseen: [6] the world is covered by the pause menu now */
volatile uint32_t g_o2n_gc_callers[O2N_GC_CALLERS];
volatile uint32_t g_o2n_gc_n[O2N_GCN_COUNT];
volatile uint32_t g_o2n_gc_log[O2N_GC_RING][4], g_o2n_gc_log_n;
volatile uint32_t g_o2n_gc_cuts[64][3], g_o2n_gc_cuts_n;

typedef void (*Collect)(uint8_t *engine);
typedef void (*Force)(uint8_t *engine, uint32_t full);
static Collect g_collect;
static Force g_force;
static uint64_t g_base;
static volatile float *g_between;
static float g_own; /* the engine's own time between two */
static uint32_t g_wait;   /* frames the oldest wish has waited, and one; 0: none waits */
static uint32_t g_levels; /* the same of the oldest wish for a level gone; quiet: frames since the last of them */
static uint32_t g_quiet;
static float g_cam[7], g_far2, g_turn2; /* the camera, and how far it went in the frame before, squared */
static bool g_cam_known;

static uint32_t frame_now(void)
{
    return (uint32_t)__atomic_load_n(&g_o2n_gfx.frames, __ATOMIC_RELAXED);
}

static void note(uint32_t who, float since, uint32_t full)
{
    volatile uint32_t *const l = g_o2n_gc_log[g_o2n_gc_log_n % O2N_GC_RING];
    l[0] = who;
    l[1] = frame_now();
    l[2] = since > 0.0f && since < 4e6f ? (uint32_t)(since * 1000.0f) : 0u;
    l[3] = full;
    __atomic_store_n(&g_o2n_gc_log_n, g_o2n_gc_log_n + 1u, __ATOMIC_RELEASE);
}

/* An angle's change by the shorter way round, degrees. No libm here: it may want errno, which is thread storage. */
static float turned(float d)
{
    if (d > 1e6f || d < -1e6f) {
        return 0.0f;
    }
    d -= 360.0f * (float)(int32_t)(d / 360.0f);
    return d > 180.0f ? d - 360.0f : d < -180.0f ? d + 360.0f : d;
}

/* Whether the camera is somewhere else than in the frame before. */
static bool camera_jumped(const uint8_t *engine)
{
    const uint8_t *p = engine;
    for (uint32_t i = 0; i < 6u; i++) {
        p = *(const uint8_t *const *)(p + k_way[i]);
        if (!p || ((uintptr_t)p & 7u)) {
            g_cam_known = false;
            return false;
        }
    }
    float now[7];
    memcpy(now, p + CAM_POV, sizeof(now));
    const bool had = g_cam_known;
    float was[7];
    memcpy(was, g_cam, sizeof(was));
    memcpy(g_cam, now, sizeof(g_cam));
    g_cam_known = true;
    if (!had) {
        return false;
    }
    const float dx = now[0] - was[0], dy = now[1] - was[1], dz = now[2] - was[2], far2 = dx * dx + dy * dy + dz * dz;
    const float up = turned(now[3] - was[3]), side = turned(now[4] - was[4]), turn2 = up * up + side * side;
    const bool jump = (far2 > JUMP_FAR * JUMP_FAR && far2 > 9.0f * g_far2) || (turn2 > JUMP_TURN * JUMP_TURN && turn2 > 9.0f * g_turn2);
    g_far2 = far2;
    g_turn2 = turn2;
    if (jump) {
        volatile uint32_t *const l = g_o2n_gc_cuts[g_o2n_gc_cuts_n % 64u];
        l[0] = frame_now();
        l[1] = (uint32_t)__builtin_sqrtf(far2 < 1e12f ? far2 : 1e12f);
        l[2] = (uint32_t)(__builtin_sqrtf(turn2) * 10.0f);
        __atomic_store_n(&g_o2n_gc_cuts_n, g_o2n_gc_cuts_n + 1u, __ATOMIC_RELEASE);
    }
    return jump;
}

static void force(uint8_t *engine, uint32_t full)
{
    const uint32_t who = (uint32_t)((uint64_t)(uintptr_t)__builtin_return_address(0) - g_base);
    note(who, *(volatile float *)(engine + ENGINE_SINCE), full & 1u);
    uint32_t how = 0;
    for (uint32_t i = 0; i < O2N_GC_CALLERS; i++) {
        const uint32_t v = g_o2n_gc_callers[i];
        how = v && (v & ~3u) == who ? v & 3u : how;
    }
    if (!g_o2n_gc_calm || how == 1u) {
        g_o2n_gc_n[O2N_GCN_PASSED]++;
        g_force(engine, full);
        return;
    }
    g_o2n_gc_n[O2N_GCN_WAITED]++;
    if (how == 2u) {
        g_levels = g_levels ? g_levels : 1u;
        g_quiet = 0;
    } else {
        g_wait = g_wait ? g_wait : 1u;
    }
}

static void collect(uint8_t *engine)
{
    volatile float *const since = (volatile float *)(engine + ENGINE_SINCE);
    volatile uint8_t *const full = engine + ENGINE_FULL;
    const bool jumped = camera_jumped(engine), calm = g_o2n_gc_calm != 0;
    if (g_between) {
        *g_between = calm ? GC_NEVER : g_own;
    }
    const bool own = calm && g_between && *since >= g_own;
    static uint32_t menu;
    menu = g_o2n_us_n[6] ? menu + 1u : 0u;
    if ((g_wait || g_levels || own) && !*full) {
        const uint32_t why = !calm || g_o2n_texpool_now[2] < g_o2n_gc_room              ? O2N_GCN_ROOM
                             : jumped                                                   ? O2N_GCN_JUMP
                             : g_levels && (g_quiet >= WAIT_QUIET || g_levels > WAIT_LEVELS) ? O2N_GCN_LEVELS
                             : menu >= WAIT_MENU                                       ? O2N_GCN_MENU
                             : g_wait > g_o2n_gc_jump || (own && *since >= g_own + (float)g_o2n_gc_late) ? O2N_GCN_LATE
                                                                                        : O2N_GCN_COUNT;
        if (why < O2N_GCN_COUNT) {
            *full = 1;
            g_o2n_gc_n[why]++;
        }
        g_wait += g_wait ? 1u : 0u;
        g_levels += g_levels ? 1u : 0u;
        g_quiet++;
    }
    const float before = *since;
    const bool asked = *full != 0;
    static uint32_t last;
    g_collect(engine);
    /* One was done, and it does for all: the engine clears its mark in no other case. (sf351) Not by its clock alone: that stands while no world plays (a load), so a
       level's wish right behind a collection found it at 0 before and after, the wish stayed, and there was a full collection every frame until the game was closed. */
    if ((asked && !*full) || (*since == 0.0f && before != 0.0f)) {
        const uint32_t f = frame_now();
        g_o2n_gc_n[O2N_GCN_ROW] += f - last <= 2u;
        last = f;
        g_wait = g_levels = 0;
        note(0, before, 1);
    }
}

uint64_t o2n_gc_target(void)
{
    return (uint64_t)(uintptr_t)collect;
}

uint64_t o2n_gc_force_target(void)
{
    return (uint64_t)(uintptr_t)force;
}

void o2n_gc_ready(uint64_t engine_fn, uint64_t force_fn, uint64_t base, uint64_t between)
{
    g_collect = (Collect)(uintptr_t)engine_fn;
    g_force = (Force)(uintptr_t)force_fn;
    g_base = base;
    const float own = between ? *(const volatile float *)(uintptr_t)between : 0.0f;
    if (own >= 1.0f && own <= 3600.0f) { /* else it is not the variable: only what is asked for is looked at */
        g_own = own;
        g_between = (volatile float *)(uintptr_t)between;
    }
}
