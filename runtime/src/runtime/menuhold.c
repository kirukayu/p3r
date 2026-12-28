/* P3R fork, menu_hold. See o2n/menuhold.h. The engine's threads: no libc, no file, no log, no thread storage here. */

#include <switch.h>

#include "menupace.h"
#include "o2n/hook.h"
#include "o2n/loadfast.h"
#include "o2n/menuhold.h"
#include "o2n/util.h"

/* main.elf */
#define F_TICK 0xF581E0u    /* ACmpMainActor's step: x0 the actor, s0 the seconds */
#define F_TICK_WORD 0xD503237Fu
#define A_STATE 0x288u      /* its state */
#define S_OPEN 8u           /* the menu is open */
#define S_TURN 9u           /* ... and moves for 0.13 s, then 8 again */
#define R_MAIN 0x2AE5988u   /* behind RenderViewFamily_RenderThread's call of Render: the window's view. A capture's comes from 0x2adf740 */
#define R_SCENE 0x8u        /* FSceneRenderer::Scene */
#define R_RENDERING 0x3Eu   /* ViewFamily.EngineShowFlags: the byte whose bit 0 is Rendering (0x26b04b4 tests it) */
#define R_AT_ONCE 0x75u     /* ViewFamily.bIsRenderedImmediatelyAfterAnotherViewFamily */
#define W_PRIMS 0xF18u      /* FScene::Primitives, FPrimitiveSceneInfo * */
#define W_ADDED 0x2248u     /* AddedPrimitiveSceneInfos, a TSet: +8 entries, +0x34 free ones */
#define W_REMOVED 0x2298u   /* RemovedPrimitiveSceneInfos */
#define PRIMS_MOST 16384u

volatile uint32_t g_o2n_mh_on;
volatile uint32_t g_o2n_mh_n[O2N_MHN_COUNT];
volatile uint32_t g_o2n_mh_mark;
volatile uint32_t g_o2n_mh_settle_us = 4000000u;
volatile uint32_t g_o2n_mh_sixty;
volatile uint32_t g_o2n_mh_since;
extern volatile uint32_t g_o2n_us_n[]; /* nvn_dk.c, gpu_unseen: [6] frames in a row with an empty main view under the menu's background */

static bool g_there; /* the hook is in */
static void (*g_tick)(uint8_t *actor, float dt);
static volatile uint32_t g_ticks, g_state; /* the game's thread writes */

static void tick_in(uint8_t *actor, float dt)
{
    g_tick(actor, dt);
    const uint32_t s = *(const volatile uint32_t *)(actor + A_STATE);
    __atomic_store_n(&g_state, s, __ATOMIC_RELEASE);
    __atomic_store_n(&g_ticks, g_ticks + 1u, __ATOMIC_RELEASE);
    g_o2n_mh_n[O2N_MHN_STATE] = s;
}

/* The menu is open: its actor's last step left it so, and it still steps. *seen, *stood: the caller's own. */
static bool menu_open(uint32_t *seen, uint32_t *stood)
{
    const uint32_t t = __atomic_load_n(&g_ticks, __ATOMIC_ACQUIRE), s = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
    *stood = t != *seen ? 0u : *stood + 1u;
    *seen = t;
    return (s == S_OPEN || s == S_TURN) && *stood < 3u;
}

/* --- the render thread ---------------------------------------------------------------------------------------------------------- */

static inline uint32_t set_size(const uint8_t *s)
{
    return *(const uint32_t *)(s + 8u) - *(const uint32_t *)(s + 0x34u);
}

bool o2n_mh_scene(uint8_t *renderer, uint64_t back)
{
    static uint32_t seen, stood, same;
    static uint64_t was;
    if (!g_there || back != R_MAIN) {
        return false;
    }
    if (!renderer[R_AT_ONCE] && o2n_lf_held()) { /* (sf555) a place is being loaded behind a filled screen */
        renderer[R_RENDERING] &= (uint8_t)~1u;
        __atomic_store_n(&g_o2n_mh_mark, g_o2n_mh_mark + 1u, __ATOMIC_RELEASE);
        return true;
    }
    if (!(g_o2n_mh_on & O2N_MH_HOLD)) {
        return false;
    }
    g_o2n_mh_n[O2N_MHN_VIEWS]++;
    /* Everything is looked at every time: the counts of frames go on. */
    const bool open = menu_open(&seen, &stood);
    const uint8_t *scene = *(const uint8_t *const *)(renderer + R_SCENE);
    if (!open || !scene || renderer[R_AT_ONCE]) {
        g_o2n_mh_n[!open ? O2N_MHN_NO_MENU : O2N_MHN_OTHER]++;
        same = 0;
        was = 0;
        return false;
    }
    const uint64_t *const p = *(const uint64_t *const *)(scene + W_PRIMS);
    const uint32_t n = *(const uint32_t *)(scene + W_PRIMS + 8u);
    uint64_t h = (uint64_t)(uintptr_t)scene ^ (uint64_t)n << 48;
    for (uint32_t i = 0; p && i < n && n <= PRIMS_MOST; i++) {
        h = (h ^ p[i]) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    g_o2n_mh_n[O2N_MHN_PRIMS] = n;
    const bool still = h == was && !set_size(scene + W_ADDED) && !set_size(scene + W_REMOVED);
    same = still ? same + 1u : 0u;
    was = h;
    if ((n && !p) || n > PRIMS_MOST) {
        g_o2n_mh_n[O2N_MHN_OTHER]++;
        return false;
    }
    if (same < O2N_MH_SAME) {
        g_o2n_mh_n[O2N_MHN_CHANGED]++;
        return false;
    }
    const uint32_t since = __atomic_load_n(&g_o2n_mh_since, __ATOMIC_ACQUIRE);
    const uint32_t now = (uint32_t)(armTicksToNs(armGetSystemTick()) / 1000000u);
    if (g_o2n_us_n[6] < O2N_MH_SAME || !since || now - since < g_o2n_mh_settle_us / 1000u) {
        g_o2n_mh_n[O2N_MHN_NO_PROOF]++;
        return false;
    }
    renderer[R_RENDERING] &= (uint8_t)~1u;
    g_o2n_mh_n[O2N_MHN_HELD]++;
    __atomic_store_n(&g_o2n_mh_mark, g_o2n_mh_mark + 1u, __ATOMIC_RELEASE); /* before anything of this frame is recorded: the replay knows it in time */
    return true;
}

/* --- the game's thread ---------------------------------------------------------------------------------------------------------- */

uint32_t o2n_mh_least(uint32_t least, bool sound, uint32_t need, uint32_t held, uint32_t more)
{
    static uint32_t seen, stood;
    static O2nMp m;
    const bool can = (g_o2n_mh_on & O2N_MH_SIXTY) != 0 && g_there && least == 2u;
    if (!can && !m.on) {
        g_o2n_mh_sixty = 0;
        return least;
    }
    const bool open = menu_open(&seen, &stood);
    const uint32_t what = mp_step(&m, can && open && g_o2n_us_n[6] >= 3u, sound, need, held, more);
    g_o2n_mh_n[O2N_MHN_IN] += what == MP_IN;
    g_o2n_mh_n[O2N_MHN_OUT_MENU] += what == MP_OUT_MENU;
    g_o2n_mh_n[O2N_MHN_OUT_MISS] += what == MP_OUT_MISS;
    g_o2n_mh_n[O2N_MHN_OUT_NEED] += what == MP_OUT_NEED;
    g_o2n_mh_n[O2N_MHN_SIXTY] += m.on;
    g_o2n_mh_n[O2N_MHN_NEED] = need;
    g_o2n_mh_n[O2N_MHN_REST] = m.rest;
    g_o2n_mh_sixty = m.on;
    return m.on ? 1u : least;
}

/* --- boot ----------------------------------------------------------------------------------------------------------------------- */

uint64_t o2n_mh_reserve_words(void)
{
    return o2n_hook_reserve_words(1) + O2N_WRAP_FAR_WORDS;
}

bool o2n_mh_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz)
{
    /* What else is relied on: the call in front of R_MAIN, the test of the flag, the field hidden by the state machine this knows (state 5 calls 0xd3d760 with 0). */
    static const struct {
        uint32_t off, word;
    } k_is[] = {
        {F_TICK, F_TICK_WORD},      {0xF58218u, 0xB9428A68u}, /* ldr w8, [x19, #0x288] */
        {0x2AE5984u, 0xD63F0100u},  /* blr x8 */
        {0x26B04B4u, 0x3940FA68u},  /* ldrb w8, [x19, #0x3e] */
        {0x26B04B8u, 0x37000168u},  /* tbnz w8, #0, ... */
        {0x2A87B24u, 0x52845308u},  /* mov w8, #0x2298 */
        {0x2A87B58u, 0x52844908u},  /* mov w8, #0x2248 */
    };
    for (uint32_t k = 0; k < sizeof(k_is) / sizeof(k_is[0]); k++) {
        const uint64_t off = k_is[k].off + O2N_MH_DELTA;
        const uint32_t have = off + 4u <= text_size ? o2n_rd32(img + off) : 0;
        if (have != k_is[k].word) {
            o2n_snprintf(err, errsz, "0x%08x at +0x%lx, not 0x%08x", have, (unsigned long)off, k_is[k].word);
            return false;
        }
    }
    if (t->patch_used + o2n_mh_reserve_words() > t->patch_cap) {
        o2n_snprintf(err, errsz, "patch area full");
        return false;
    }
    uint64_t own = 0;
    if (!o2n_hook_install_wrap_at(img, text_size, at, t, F_TICK + O2N_MH_DELTA, (uint64_t)(uintptr_t)tick_in, &own, err, errsz)) {
        return false;
    }
    g_tick = (void (*)(uint8_t *, float))(uintptr_t)own;
    g_there = true;
    g_o2n_mh_on = on;
    return true;
}
