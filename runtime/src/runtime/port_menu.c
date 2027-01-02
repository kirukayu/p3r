/*
 * P3R fork (sf108): the port's own menu, + and - together (game.ini port_menu; the look is the approved mock's,
 * notes/port_menu_mock/menu2.html; its drawing: src/common/portmenu_draw.c).
 *
 * Buttons. The game reads its pads through five functions of the SDK (nn::hid::GetNpadState for each style); boot.c wraps them.
 * A wrap runs the function, then filter() decides what the game sees: + or - alone arrives a little late (CHORD_US, the time
 * the other one has to follow), both together open the menu and never arrive, and what is still held when the menu closes
 * stays hidden until it is let go.
 *
 * The stop. The thread that presents the game's pictures stays in o2n_pm_after_present while the menu is open. The render
 * thread then waits for it and the game thread for the render thread, all on their own events, as they wait in any long frame.
 * At the end the engine's two clocks (FApp::CurrentTime and UpdateTimeAndHandleMaxTickRate's LastRealTime) move on by the time
 * the menu was open, so the next frame's step is an ordinary one. UE's hang detector would end the game after 25 s of this:
 * the config pak turns it off ([Core.System] HangDuration=0, PresentHangDuration=0), and the game thread's own limit of two
 * minutes too (g.TimeoutForBlockOnRenderFence).
 *
 * Two threads. The game's threads have no libnx thread data, so nothing of newlib that needs it (the heap, files, printf) may
 * run on them: "game thread" below marks what they run, with memcpy, the log and bare system calls only. The menu itself, its
 * pictures and port.ini belong to a thread of the runtime (menu_main). The presenting thread hands it the buttons, read past
 * the filter with the SDK's own functions, every 8 ms until it is done.
 *
 * The picture. The service thread copies the last picture to memory once (NC_MENU, MENU_GRAB), the menu's thread makes the blurred
 * background from it and draws each picture of the menu (the left half) on the processor, and the service thread lays it over
 * the game's last picture and shows it (MENU_SHOW), every refresh while something moves.
 *
 * The settings. Values of the engine's console variables, written in the game's memory (cv_*), and switches of the runtime.
 * They are kept in port.ini next to game.ini and put back at the start, and again whenever the game's own code has set a
 * variable since (Atlus's mode switch runs console commands).
 */
#include <switch.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvn_priv.h"
#include "o2n/camstep.h"
#include "o2n/config.h"
#include "o2n/gate.h"
#include "o2n/gfx.h"
#include "o2n/log.h"
#include "o2n/cheats.h"
#include "o2n/mods.h"
#include "o2n/pacing.h"
#include "o2n/portmenu.h"
#include "o2n/romfs_io.h"
#include "o2n/rtpool.h"
#include "o2n/spin.h"
#include "o2n/resrule.h"
#include "o2n/texpool.h"
#include "o2n/util.h"

#define PIC_W 768u /* columns of the game's picture kept in memory: what o2n_pm_back and o2n_pm_draw read */

/* --- the game's memory --------------------------------------------------- */

#define MAIN_DELTA 0x47b000ull /* what the patched main adds to the original layout (workshop/a57fix/main.a57fix.ini) */
#define AT_LAST_REAL (MAIN_DELTA + 0x85f8368ull) /* double: UpdateTimeAndHandleMaxTickRate's LastRealTime */
#define AT_CURRENT (MAIN_DELTA + 0x7e03ff8ull)   /* double: FApp::CurrentTime */

static uint64_t main_at(uint64_t off, uint32_t bytes)
{
    for (uint32_t k = 0; k < g_o2n_gate.module_count; k++) {
        const O2nGateModule *m = &g_o2n_gate.modules[k];
        if (o2n_strcmp(m->name, "main") == 0) {
            const uint64_t a = m->start + off;
            return a + bytes <= m->end && o2n_gate_writable(a, bytes) ? a : 0;
        }
    }
    return 0;
}

/* A console variable: the pointer to its data is at `at` in main (workshop/cvar_at.py); two copies, the game thread's and the render
   thread's. lo and hi: what a sound value lies between. */
typedef struct {
    const char *name;
    uint64_t at;
    bool is_float;
    float lo, hi;
    volatile uint32_t *p;
    bool dead;
    float own; /* the game's value when first seen */
    bool ref;  /* (sf123) a FAutoConsoleVariableRef: the plain global at `at` itself, one copy (re cvar_census.py) */
} Cvar;

/* (sf123) r.Shadow.RadiusThreshold on the Shadows row: 0.06 on Low and Medium, the game's own (0.01) on High. RT 0.06 left
   nothing visible at three stands (exp242 corridor, exp243 lobby, exp246 outdoors) for -2.7 ms between presents in the
   corridor (note #1181). (sf124) With it the far lamps' maps: r.Shadow.MinResolution 450 and FadeResolution 900
   on Low and Medium (exp242c: -2.2 ms, -1.85 GPU), the game's own on High. agreed to both 12-18 18:35 (pairs
   p3r_review_1218 10_, 11_, 12_; note #1187). */
#define PM_SHADOW_RT 1
enum { CV_DYN_MIN, CV_SHADOW, CV_CSM, CV_LOD, CV_RT, CV_MINR, CV_FADER, CV_CASC, CV_URO, CV_DYN_MAX, CV_VIEW, CV_SMLOD, CV_SHDIST,
       CV_AO, CV_BLOOM, CV_BUDGET, CV_DYN_PERIOD, CV_POOL_MIN, CV_DYN_OVER, CV_BLUR_Q, CV_BLUR_A, CV_BLUR_M, CV_BLUR_T, CV_COUNT };
static Cvar g_cv[CV_COUNT] = {
    [CV_DYN_MIN] = {"r.DynamicRes.MinScreenPercentage", MAIN_DELTA + 0x85cab48ull, true, 10.0f, 100.0f, 0, 0, 0},
    [CV_SHADOW] = {"r.Shadow.MaxResolution", MAIN_DELTA + 0x7dfac50ull, false, 64.0f, 8192.0f, 0, 0, 0},
    [CV_CSM] = {"r.Shadow.MaxCSMResolution", MAIN_DELTA + 0x7dfac68ull, false, 64.0f, 8192.0f, 0, 0, 0},
    /* (sf122) the characters' LOD distances (exp227: 0.35 at r56 -1.0 ms GPU; accepted 12-18) */
    [CV_LOD] = {"r.SkeletalMeshLODRadiusScale", MAIN_DELTA + 0x7dfae90ull, true, 0.05f, 4.0f, 0, 0, 0},
    /* (sf123) a Ref over a plain float, the value itself at main.elf 0x78daab0 (cvar_census.py) */
    [CV_RT] = {"r.Shadow.RadiusThreshold", MAIN_DELTA + 0x78daab0ull, true, 0.0f, 1.0f, 0, 0, 0, true},
    /* (sf124) the lamps' maps: below MinResolution a light's map is not drawn, below FadeResolution it fades (TAuto ints) */
    [CV_MINR] = {"r.Shadow.MinResolution", MAIN_DELTA + 0x85726f0ull, false, 1.0f, 4096.0f, 0, 0, 0, false},
    [CV_FADER] = {"r.Shadow.FadeResolution", MAIN_DELTA + 0x85726d8ull, false, 1.0f, 4096.0f, 0, 0, 0, false},
    /* (sf124) the sun's cascades, for the sun gate only (TAuto int) */
    [CV_CASC] = {"r.Shadow.CSM.MaxCascades", MAIN_DELTA + 0x85623b8ull, false, 0.0f, 16.0f, 0, 0, 0, false},
    /* (sf128) UE's update rate optimization for skeletal meshes (TAuto int, exp240's switch) */
    [CV_URO] = {"a.URO.Enable", MAIN_DELTA + 0x85c6b10ull, false, 0.0f, 1.0f, 0, 0, 0, false},
    /* (sf130) the deep menu's (cvar_census.py, main.elf offsets; all TAutoConsoleVariable) */
    [CV_DYN_MAX] = {"r.DynamicRes.MaxScreenPercentage", MAIN_DELTA + 0x85cab60ull, true, 10.0f, 100.0f, 0, 0, 0, false},
    [CV_VIEW] = {"r.ViewDistanceScale", MAIN_DELTA + 0x7dfad10ull, true, 0.05f, 10.0f, 0, 0, 0, false},
    [CV_SMLOD] = {"r.StaticMeshLODDistanceScale", MAIN_DELTA + 0x8563228ull, true, 0.05f, 10.0f, 0, 0, 0, false},
    [CV_SHDIST] = {"r.Shadow.DistanceScale", MAIN_DELTA + 0x7dfae00ull, true, 0.05f, 10.0f, 0, 0, 0, false},
    [CV_AO] = {"r.AmbientOcclusionLevels", MAIN_DELTA + 0x84e0110ull, false, -1.0f, 4.0f, 0, 0, 0, false},
    [CV_BLOOM] = {"r.BloomQuality", MAIN_DELTA + 0x7dfa950ull, false, 0.0f, 5.0f, 0, 0, 0, false},
    /* (sf225) the GPU's time a frame the resolution is fitted to, ms */
    [CV_BUDGET] = {"r.DynamicRes.FrameTimeBudget", MAIN_DELTA + 0x85cab78ull, true, 10.0f, 100.0f, 0, 0, 0, false},
    /* (sf248) the least frames between two changes of the resolution */
    [CV_DYN_PERIOD] = {"r.DynamicRes.MinResolutionChangePeriod", MAIN_DELTA + 0x85cac08ull, false, 1.0f, 1000.0f, 0, 0, 0, false},
    /* (sf349) so many frames over the budget one after the other, and the resolution falls at once */
    [CV_DYN_OVER] = {"r.DynamicRes.MaxConsecutiveOverbudgetGPUFrameCount", MAIN_DELTA + 0x85cac50ull, false, 1.0f, 100.0f, 0, 0, 0, false},
    /* (sf271) MB the pool of render targets may hold before it gives up what is not used */
    [CV_POOL_MIN] = {"r.RenderTargetPoolMin", MAIN_DELTA + 0x7dfabd8ull, false, 0.0f, 2000.0f, 0, 0, 0, false},
    /* (7.32) the game's blur of whatever moves: the pak sets its quality to 0, and no view says how strong it is to be */
    [CV_BLUR_Q] = {"r.MotionBlurQuality", MAIN_DELTA + 0x7dfa9c8ull, false, 0.0f, 4.0f, 0, 0, 0, false},
    [CV_BLUR_A] = {"r.MotionBlur.Amount", MAIN_DELTA + 0x85f0c10ull, true, -1.0f, 1.0f, 0, 0, 0, false},
    [CV_BLUR_M] = {"r.MotionBlur.Max", MAIN_DELTA + 0x85f0c28ull, true, -1.0f, 100.0f, 0, 0, 0, false},
    [CV_BLUR_T] = {"r.MotionBlur.TargetFPS", MAIN_DELTA + 0x85f0c40ull, false, -1.0f, 120.0f, 0, 0, 0, false},
};

static float cv_word(const Cvar *c, uint32_t i)
{
    const uint32_t w = c->p[i];
    float f;
    if (!c->is_float) {
        return (float)(int32_t)w;
    }
    memcpy(&f, &w, sizeof(f));
    return f;
}

static bool cv_find(Cvar *c)
{
    if (c->p || c->dead) {
        return c->p != NULL;
    }
    uint64_t p;
    if (c->ref) { /* (sf123) the value itself sits at `at` */
        p = main_at(c->at, 4);
    } else {
        const uint64_t pp = main_at(c->at, 8);
        p = pp ? *(const volatile uint64_t *)(uintptr_t)pp : 0;
    }
    if (p && !(p & 3u) && o2n_gate_writable(p, c->ref ? 4 : 8)) {
        c->p = (volatile uint32_t *)(uintptr_t)p;
        const float a = cv_word(c, 0), b = c->ref ? a : cv_word(c, 1);
        if (a == b && a >= c->lo && a <= c->hi) {
            c->own = a;
            return true;
        }
        c->p = NULL;
    }
    c->dead = true;
    O2N_ERR("port menu: %s is not at main+0x%lx (pointer 0x%lx); its row is left out", c->name, (unsigned long)c->at,
            (unsigned long)p);
    return false;
}

static void cv_set(Cvar *c, float v)
{
    if (!cv_find(c) || (cv_word(c, 0) == v && (c->ref || cv_word(c, 1) == v))) {
        return;
    }
    uint32_t w = (uint32_t)(int32_t)v;
    if (c->is_float) {
        memcpy(&w, &v, sizeof(w));
    }
    c->p[0] = w;
    if (!c->ref) { /* (sf123) a Ref has its one copy only */
        c->p[1] = w;
    }
}

/* --- the resolution of a camera that stands (sf248, o2n/portmenu.h) -------- */

#define RS_SETTLE 40u          /* frames the camera has stood before it is held: the engine's rule looks back over 16 and takes a step every 8 (24 held it half way) */
#define RS_ENDLESS 1000000.0f  /* frames */
#define RS_ROOM 0.82f          /* of the budget: the engine aims at 0.9; under this ... */
#define RS_ROOM_FRAMES 60u     /* ... for so long, and it may look again */
volatile uint32_t g_o2n_cam_still;
volatile uint32_t g_o2n_res_still_on = 1u;
volatile uint32_t g_o2n_res_still_n[3];

static uint32_t g_fps_row; /* the Frame rate row as it was applied last */
static float g_dr_idle;    /* (sf344) ms the card waits inside the engine's long list, smoothed */
volatile uint32_t g_o2n_dr_over = 3u; /* 0: the engine's own 2 */
volatile uint32_t g_o2n_dr_total = 27000u; /* us of the card's work a frame, the picture ahead with it, up to which its waits are given to the resolution; 0: not at all (as before) */
static void res_still(void)
{
    static uint32_t room, from;
    static bool held;
    const uint32_t still = __atomic_load_n(&g_o2n_cam_still, __ATOMIC_RELAXED), n = __atomic_load_n(&g_o2n_pace_log_n, __ATOMIC_RELAXED);
    if (!cv_find(&g_cv[CV_DYN_PERIOD]) || !cv_find(&g_cv[CV_BUDGET])) {
        return;
    }
    from = still < from ? 0u : from; /* it moved meanwhile */
    { /* (sf289) frame generation or the 20 frames switched: another budget, and the engine finds the size for it once more */
        static uint32_t was;
        const uint32_t now = 1u | (g_o2n_fg_on && g_o2n_fg_ahead ? 2u : 0u) | (g_o2n_fg_on && g_o2n_fg_ahead && g_o2n_fa_avg ? 4u : 0u) | (uint32_t)g_fps_row << 3;
        if (was && now != was) {
            from = still;
            room = 0;
        }
        was = now;
    }
    const bool want = g_o2n_res_still_on && still >= from + RS_SETTLE;
    if (want) {
        /* (sf344) ms of the scene: the pacing counts the picture made ahead as well, and the budget has it taken off already: with frame generation on there was never "room" */
        const float gpu = n ? (float)g_o2n_pace_log[(n - 1u) % O2N_PACE_RING].gpu / 1000.0f - (g_o2n_fg_on && g_o2n_fg_ahead ? (float)g_o2n_fa_avg / 1000.0f : 0.0f) : 0.0f;
        /* (sf269) not under a menu: its frames leave room, but the next ones are the world's again
           (sf349) The card's waits are in the budget since sf344, so they have to be in the time as well: without them there was "room" at the very size the engine had chosen; it looked again every three seconds, went one step too far and fell
           back, and the picture of a camera that stands went sharp, soft and sharp again (exp454, the station: 937, 969, 803, 834, 876 ...). */
        room = gpu > 0.0f && gpu + (g_o2n_dr_total ? g_dr_idle : 0.0f) < RS_ROOM * cv_word(&g_cv[CV_BUDGET], 0) && !g_o2n_us_n[6] ? room + 1u : 0u;
        g_o2n_res_still_n[0]++;
        g_o2n_res_still_n[1] += !held;
        if (room >= RS_ROOM_FRAMES) {
            room = 0;
            from = still;
            g_o2n_res_still_n[2]++;
        }
    } else {
        room = 0;
    }
    held = want;
    cv_set(&g_cv[CV_DYN_PERIOD], want ? RS_ENDLESS : g_cv[CV_DYN_PERIOD].own);
}

/* (sf271) The engine's pool of render targets under the pause menu: o2n/rtpool.h. Game thread. (sf269 had the engine's own console variables keep the scene's targets large while
   the menu was open: the pool was still emptied when the Persona's small world closed, and the targets went back in the middle of the menu.) */
#define RT_AFTER 15u /* presents after the last one under the menu: pages turn through frames without its background */
#define RT_STEP 8u   /* MB a frame given back once the menu is gone */
volatile uint32_t g_o2n_rt_on = 1u; /* a test's switch */
static void targets_keep(void)
{
    static uint32_t since = RT_AFTER + 1u, before, back;
    static bool in;
    const uint64_t at = o2n_rt_there() ? main_at(MAIN_DELTA + 0x84b99b8ull + 0x50ull, 4) : 0; /* FRenderTargetPool's AllocationLevelInKB */
    if (!at || !cv_find(&g_cv[CV_POOL_MIN])) {
        return;
    }
    const uint32_t level = *(const volatile uint32_t *)(uintptr_t)at >> 10; /* MB */
    g_o2n_rt_n[3] = level;
    since = g_o2n_us_n[6] ? 0u : since <= RT_AFTER ? since + 1u : since;
    g_o2n_rt_menu = since <= RT_AFTER; /* (sf584) */
    const bool menu = g_o2n_rt_on && since <= RT_AFTER;
    if (menu && !in) {
        const bool room = g_o2n_texpool_now[2] >= O2N_RT_ROOM;
        g_o2n_rt_n[2] += !room && since == 0u;
        if (room) {
            in = true;
            before = back ? before : level; /* opened again before all was given back */
            back = 0;
        }
    } else if (!menu && in) {
        in = false;
        back = 1;
    }
    __atomic_store_n(&g_o2n_rt_keep, in ? 1u : 0u, __ATOMIC_RELEASE);
    if (in) {
        cv_set(&g_cv[CV_POOL_MIN], 2000.0f);
    } else if (back) {
        back++;
        if (level <= before + 4u || back > 900u) {
            back = 0;
            cv_set(&g_cv[CV_POOL_MIN], g_cv[CV_POOL_MIN].own);
        } else if (back > 20u) {
            cv_set(&g_cv[CV_POOL_MIN], (float)(level > before + RT_STEP ? level - RT_STEP : before));
        }
    }
}

/* --- the sun gate (sf124) ------------------------------------------------ */

/* gpu_sun_gate (o2n/config.h; notes/sun_gate/README.md, thread 140 #1162-#1187). The replay counts the
   pixels the sun lights in each frame (nvn_dk.c sg_*). Wherever that stays 0 the sun's cascades only say "all in shadow",
   so they may cost less while it stays 0: SG_FIRST frames at 0 in a row take the first step of gpu_sun_gate_steps
   (r.Shadow.RadiusThreshold, and r.Shadow.CSM.MaxCascades where the step names a count), each SG_NEXT more at 0 the next,
   up to the last step allowed. A frame with a count (above gpu_sun_gate_px) puts the play values back at once; when it
   came within SG_BLAME frames of a step, that step and those above it are not taken again until the sun draw has been gone
   SG_FORGET frames in a row (a load, or a screen without the scene: another place). A step's effect reaches the count
   about 4 to 7 frames later (the render thread's frame, the GPU's, the replay's read: as soon as the pairs are in, sf126),
   inside SG_NEXT and SG_BLAME. count:
   the same steps worked out and logged, nothing written. While the gate is on it owns RadiusThreshold: the Shadows row
   says its play value (sgt_play_rt), and a new one starts the gate over. Game thread (the one that presents; the menu's
   thread while that one waits for the menu): the cvars and the log only. */
#define SG_STEPS O2N_SUN_GATE_STEPS
#define SG_FIRST 30u
#define SG_NEXT 15u
#define SG_BLAME 30u
#define SG_FORGET 60u
#define SG_LOG 900u /* frames between the gate's log lines */
static struct {
    uint32_t mode, n; /* 0 off, 1 count, 2 on; steps */
    uint32_t px;      /* a frame counts as lit above this many pixels (gpu_sun_gate_px) */
    float rt[SG_STEPS];
    int32_t casc[SG_STEPS]; /* -1: the play value */
    float play_rt;          /* RadiusThreshold while no step is in force: the Shadows row's (play_rt_set), else the game's own */
    bool play_rt_set;
    uint32_t seen; /* o2n_nvn_sun_take's place */
    int32_t step;  /* the step in force, -1 none */
    int32_t top;   /* the last step allowed, -1 none */
    uint32_t zeros, since, gone;
    /* the log's window: frames; without a count; lit; at each step (0 none); steps up, back down, of those within SG_BLAME of
       a step, bans forgotten; the lit pixels' sum */
    uint32_t w_n, w_none, w_lit, w_at[SG_STEPS + 1], w_up, w_down, w_blamed, w_forgot;
    uint64_t w_px;
} g_sgt = {.step = -1, .top = -1};
/* (sf124) a test's switch (phase_ab sym:g_o2n_sun_gate_off): 1 holds the gate at the play values (a step in force is undone
   at the next present), 0 lets it step again; the counts go on either way */
volatile uint32_t g_o2n_sun_gate_off;

void o2n_pm_sun_gate(uint32_t mode, uint32_t n, const float *rt, const int32_t *casc, uint32_t px)
{
    g_sgt.mode = mode <= 3u ? mode : 0u;
    g_sgt.px = px;
    g_sgt.n = n <= SG_STEPS ? n : SG_STEPS;
    for (uint32_t i = 0; i < g_sgt.n; i++) {
        g_sgt.rt[i] = rt[i];
        g_sgt.casc[i] = casc[i];
    }
    g_sgt.step = -1;
    g_sgt.top = (int32_t)g_sgt.n - 1;
    if (!g_sgt.n) {
        g_sgt.mode = 0;
    }
}

/* The values in force: step k's (-1: the play values). */
static void sgt_write(int32_t k)
{
    if (!cv_find(&g_cv[CV_RT])) {
        return;
    }
    cv_set(&g_cv[CV_RT], k < 0 ? (g_sgt.play_rt_set ? g_sgt.play_rt : g_cv[CV_RT].own) : g_sgt.rt[k]);
    if (cv_find(&g_cv[CV_CASC])) {
        const int32_t c = k < 0 ? -1 : g_sgt.casc[k];
        cv_set(&g_cv[CV_CASC], c < 0 ? g_cv[CV_CASC].own : (float)c);
    }
}

/* The Shadows row's RadiusThreshold: written now unless a step of the gate is in force (then it comes back with the play
   values, at once when the row moved). */
static void sgt_play_rt(float rt)
{
    const bool changed = !g_sgt.play_rt_set || g_sgt.play_rt != rt;
    g_sgt.play_rt = rt;
    g_sgt.play_rt_set = true;
    if (g_sgt.mode >= 2u && g_sgt.step >= 0) {
        if (changed) { /* the row moved (the menu): the gate starts over from the new play values */
            g_sgt.step = -1;
            g_sgt.zeros = 0;
            sgt_write(-1);
            o2n_nvn_sun_blocked(false); /* (sf125) */
        }
        return;
    }
    cv_set(&g_cv[CV_RT], rt);
}

/* Step k changes nothing against the play values (its threshold not above theirs, its cascades none or not fewer). */
static bool sgt_idle_step(int32_t k)
{
    const float play = g_sgt.play_rt_set ? g_sgt.play_rt : g_cv[CV_RT].own;
    const int32_t c = g_sgt.casc[k];
    return g_sgt.rt[k] <= play && (c < 0 || !cv_find(&g_cv[CV_CASC]) || (float)c >= g_cv[CV_CASC].own);
}

static void sgt_log(void)
{
    _Static_assert(SG_STEPS == 6, "the log line names six steps");
    O2N_INFO("sun gate (%s): %u frames, %u without a count, %u lit (%lu px a lit frame); frames at the play values %u, at "
             "steps 1-6 %u %u %u %u %u %u; %u steps up, %u back (%u within %u frames of a step); steps allowed up to %d, "
             "bans forgotten %u, now at step %d",
             g_sgt.mode == 3u ? "sparse" : g_sgt.mode >= 2u ? "on" : "count", g_sgt.w_n, g_sgt.w_none, g_sgt.w_lit,
             (unsigned long)(g_sgt.w_lit ? g_sgt.w_px / g_sgt.w_lit : 0), g_sgt.w_at[0], g_sgt.w_at[1], g_sgt.w_at[2],
             g_sgt.w_at[3], g_sgt.w_at[4], g_sgt.w_at[5], g_sgt.w_at[6], g_sgt.w_up, g_sgt.w_down, g_sgt.w_blamed, SG_BLAME,
             (int)(g_sgt.top + 1), g_sgt.w_forgot, (int)(g_sgt.step + 1));
    g_sgt.w_n = g_sgt.w_none = g_sgt.w_lit = g_sgt.w_up = g_sgt.w_down = g_sgt.w_blamed = g_sgt.w_forgot = 0;
    g_sgt.w_px = 0;
    memset(g_sgt.w_at, 0, sizeof(g_sgt.w_at));
}

/* One frame's count (~0u: none). */
static void sgt_frame(uint32_t v)
{
    g_sgt.w_n++;
    if (v == ~0u) {
        g_sgt.w_none++;
        g_sgt.zeros = 0;
        if (++g_sgt.gone == SG_FORGET && g_sgt.top < (int32_t)g_sgt.n - 1) {
            g_sgt.top = (int32_t)g_sgt.n - 1;
            g_sgt.w_forgot++;
        }
        g_sgt.w_at[g_sgt.step + 1]++;
        return;
    }
    g_sgt.gone = 0;
    if (g_sgt.since < 0xFFFFu) {
        g_sgt.since++;
    }
    if (v > g_sgt.px) {
        g_sgt.w_lit++;
        g_sgt.w_px += v;
        g_sgt.zeros = 0;
        if (g_sgt.step >= 0) {
            if (g_sgt.since <= SG_BLAME) {
                g_sgt.top = g_sgt.step - 1;
                g_sgt.w_blamed++;
            }
            g_sgt.step = -1;
            g_sgt.w_down++;
            if (g_sgt.mode >= 2u) {
                sgt_write(-1);
            }
        }
    } else if (++g_sgt.zeros >= (g_sgt.step < 0 ? SG_FIRST : SG_NEXT) && g_sgt.step < g_sgt.top &&
               !__atomic_load_n(&g_o2n_sun_gate_off, __ATOMIC_RELAXED)) {
        int32_t k = g_sgt.step + 1;
        while (k < g_sgt.top && sgt_idle_step(k)) {
            k++; /* a step that changes nothing is passed over */
        }
        g_sgt.zeros = 0;
        g_sgt.since = 0;
        g_sgt.step = k;
        g_sgt.w_up++;
        if (g_sgt.mode >= 2u) {
            sgt_write(k);
        }
    }
    g_sgt.w_at[g_sgt.step + 1]++;
}

/* Each present: the counts the replay has read since the last one. */
static void sgt_tick(void)
{
    static uint32_t presents;
    uint32_t v[8], n;
    if (presents < 120u) { /* as apply_all: the engine's start is over by the 120th present; its counts are dropped */
        presents++;
        while (o2n_nvn_sun_take(&g_sgt.seen, v, 8) == 8u) {
        }
        return;
    }
    if (!cv_find(&g_cv[CV_RT]) && g_sgt.mode >= 2u) {
        g_sgt.mode = 1; /* its variable is not where it should be (cv_find said so): count only */
    }
    if (__atomic_load_n(&g_o2n_sun_gate_off, __ATOMIC_RELAXED) && g_sgt.step >= 0) {
        g_sgt.step = -1; /* a test holds the gate open */
        g_sgt.zeros = 0;
        if (g_sgt.mode >= 2u) {
            sgt_write(-1);
        }
    }
    do {
        n = o2n_nvn_sun_take(&g_sgt.seen, v, 8);
        for (uint32_t i = 0; i < n; i++) {
            sgt_frame(v[i]);
        }
    } while (n == 8u);
    o2n_nvn_sun_blocked(g_sgt.mode >= 2u && g_sgt.step >= 0); /* (sf125) the replay goes sparse while a step holds */
    if (g_sgt.w_n >= SG_LOG) {
        sgt_log();
    }
}

/* --- the settings -------------------------------------------------------- */

/* (sf130) The deep menu (a player, 12-19: almost everything settable, smooth wherever a value can be, presets for a console
   that is overclocked, no more words than needed). Three pages, L and R; a number's row is a slider whose steps grow while
   a direction is held; the Preset row sets the rows it names and shows Custom once any of them differs. */
/* (7.32) The line of pages (Mods only with a folder of mods, o2n/mods.h), and behind it the pages that the rows of "Advanced" open. */
enum { PG_MAIN, PG_CHEATS, PG_MODS, PG_MORE, PG_TABS, PG_SPEED = PG_TABS, PG_LIGHT, PG_WORLD, PG_PEOPLE, PG_OTHER, PG_ALL };
static const char *const k_pages[PG_ALL] = {"Main", "Cheats", "Mods", "Advanced", "Performance", "Light", "World", "People", "Other"};

typedef struct {
    const char *key;   /* in port.ini */
    const char *label;
    uint8_t page;      /* (sf130) */
    bool gap;
    uint8_t n;         /* values */
    uint8_t def;       /* the game's own value: never written by apply_all (n or more: none, always written) */
    uint8_t init;      /* the value a first boot starts at (port.ini overrides): the Stock preset's */
    const char *val[6]; /* none: a number, lo + v * step with unit after it; its slider in the pill */
    float lo, step;    /* (sf130) */
    const char *unit;
    bool (*usable)(void);
    void (*apply)(uint32_t v); /* NULL: the Preset row, which apply_all leaves alone */
} Setting;

static bool yes(void)
{
    return true;
}

static bool dyn_ok(void)
{
    return cv_find(&g_cv[CV_DYN_MIN]);
}

/* (sf130) the resolution's least and most, 50 to 100 % in steps of 1 (sf122's five steps were 55, 60, 70, 80, 100; 55 the
   user's yes 12-18, exp232: -2.4 ms; 60 the pak's own) */
static void res_min_set(uint32_t v)
{
    cv_set(&g_cv[CV_DYN_MIN], 50.0f + (float)v);
}

static bool dynmax_ok(void)
{
    return cv_find(&g_cv[CV_DYN_MAX]);
}

static void res_max_set(uint32_t v)
{
    /* (sf349s, sf365) 99 for 100. At the output's own size the game draws no FUpscalePS, and the upscaler, which stands in its place, and with it the made pictures were gone: every place light enough for the full size (events in
       a room, exp471) fell from 60 pictures a second to 30 and back as the size came and went. 1268x713 is drawn as the rest is, with the port's own anti-aliasing. */
    cv_set(&g_cv[CV_DYN_MAX], v >= 50u ? 99.0f : 50.0f + (float)v);
}

/* A share of the game's own value (as first seen), in percent: v steps of `step` from `lo`, the row's def being 100. */
static float share(const Cvar *c, float lo, float step, uint32_t v)
{
    return c->own * (lo + step * (float)v) / 100.0f;
}

/* (sf122, sf130) the characters' LOD distances (r.SkeletalMeshLODRadiusScale): 25 to 150 % of the game's own in steps of 5;
   35 % is sf122's Simple (accepted 12-18), 100 % the game's own, which only people far from the camera notice */
static bool lod_ok(void)
{
    return cv_find(&g_cv[CV_LOD]);
}

static void chars_set(uint32_t v)
{
    cv_set(&g_cv[CV_LOD], v == 15u ? g_cv[CV_LOD].own : share(&g_cv[CV_LOD], 25.0f, 5.0f, v));
}

/* (sf130) the objects' LOD distances (r.StaticMeshLODDistanceScale, a larger scale is a coarser mesh sooner): the row says
   detail, 50 to 150 % in steps of 5, the scale the game's own over it */
static bool smlod_ok(void)
{
    return cv_find(&g_cv[CV_SMLOD]);
}

static void objects_set(uint32_t v)
{
    const float pct = 50.0f + 5.0f * (float)v;
    cv_set(&g_cv[CV_SMLOD], v == 10u ? g_cv[CV_SMLOD].own : g_cv[CV_SMLOD].own * 100.0f / pct);
}

/* (sf130) how far things are drawn (r.ViewDistanceScale) and how far the sun's shadows reach (r.Shadow.DistanceScale), 50 to
   150 % of the game's own in steps of 5 */
static bool view_ok(void)
{
    return cv_find(&g_cv[CV_VIEW]);
}

static void view_set(uint32_t v)
{
    cv_set(&g_cv[CV_VIEW], v == 10u ? g_cv[CV_VIEW].own : share(&g_cv[CV_VIEW], 50.0f, 5.0f, v));
}

static bool sdist_ok(void)
{
    return cv_find(&g_cv[CV_SHDIST]);
}

static void sdist_set(uint32_t v)
{
    cv_set(&g_cv[CV_SHDIST], v == 10u ? g_cv[CV_SHDIST].own : share(&g_cv[CV_SHDIST], 50.0f, 5.0f, v));
}

/* (sf130) ambient occlusion: Off (0, what the game's 30 fps mode sets), Low (1 level), High (3) */
static bool ao_ok(void)
{
    return cv_find(&g_cv[CV_AO]);
}

static void ao_set(uint32_t v)
{
    static const float k[3] = {0.0f, 1.0f, 3.0f};
    cv_set(&g_cv[CV_AO], k[v < 3u ? v : 0u]);
}

/* (7.32) the blur, in steps of 5 %: at 100 as long as six tenths of a frame of 30 a second (a film camera's is half of one), never longer than a twentieth of the
   picture's width. Its pass costs about 4 ms of the card while the camera turns, nothing while it stands. */
static bool blur_ok(void)
{
    return cv_find(&g_cv[CV_BLUR_Q]) && cv_find(&g_cv[CV_BLUR_A]) && cv_find(&g_cv[CV_BLUR_M]) && cv_find(&g_cv[CV_BLUR_T]);
}

volatile float g_o2n_blur; /* of a frame's way; the strips at a made picture's sides are smeared as the game's own pictures are (notes/framegen/people/people_next.glsl) */
static void blur_set(uint32_t v)
{
    g_o2n_blur = 0.03f * (float)v;
    cv_set(&g_cv[CV_BLUR_A], v ? 0.03f * (float)v : g_cv[CV_BLUR_A].own);
    cv_set(&g_cv[CV_BLUR_M], v ? 5.0f : g_cv[CV_BLUR_M].own);
    cv_set(&g_cv[CV_BLUR_T], v ? 30.0f : g_cv[CV_BLUR_T].own);
    cv_set(&g_cv[CV_BLUR_Q], v ? 3.0f : 0.0f);
}

/* (sf130) bloom: Off (0), Low (2), High (the game's own) */
static bool bloom_ok(void)
{
    return cv_find(&g_cv[CV_BLOOM]);
}

static void bloom_set(uint32_t v)
{
    cv_set(&g_cv[CV_BLOOM], v == 0u ? 0.0f : v == 1u ? 2.0f : g_cv[CV_BLOOM].own);
}

/* (sf128) the row Animation: Light keeps the game's update rate optimization on (a.URO.Enable 1; game.ini's three URO
   patches lift its limits, so people at a distance update their animation less often: exp231 -1.7 ms a frame, exp240's
   motion read clean; accepted 12-18), Full turns it off (every person every frame) */
static bool uro_ok(void)
{
    return cv_find(&g_cv[CV_URO]);
}

static void uro_set(uint32_t v)
{
    cv_set(&g_cv[CV_URO], v ? 0.0f : g_cv[CV_URO].own);
}

/* (sf122) the characters' outline copies (accepted 12-18 to cutting them: -3.3 to -4.2 ms) */
static void outlines_set(uint32_t v)
{
    o2n_nvn_set_outlines_cut(v != 0u);
}

static bool shadow_ok(void)
{
    const bool a = cv_find(&g_cv[CV_SHADOW]), b = cv_find(&g_cv[CV_CSM]);
    return a && b;
}

static void shadow_set(uint32_t v)
{
    static const float k[3] = {512.0f, 768.0f, 1024.0f}, c[3] = {1024.0f, 1536.0f, 2048.0f};
    cv_set(&g_cv[CV_SHADOW], k[v]);
    cv_set(&g_cv[CV_CSM], c[v]);
#if PM_SHADOW_RT
    if (cv_find(&g_cv[CV_RT])) { /* (sf123) 0.06 on Low and Medium, the game's own (as first seen) on High */
        sgt_play_rt(v == 2u ? g_cv[CV_RT].own : 0.06f); /* (sf124) through the sun gate, which owns the variable while on */
    }
    if (cv_find(&g_cv[CV_MINR]) && cv_find(&g_cv[CV_FADER])) { /* (sf124) the far lamps: 450 + 900, the game's own on High */
        cv_set(&g_cv[CV_MINR], v == 2u ? g_cv[CV_MINR].own : 450.0f);
        cv_set(&g_cv[CV_FADER], v == 2u ? g_cv[CV_FADER].own : 900.0f);
    }
#endif
}

/* The crowd: whole overlay packs next to game.ini, movies.pack and movies1.pack .. movies8.pack, one a pair of the NPCs
   row (the amount: 100, 85, 70 %) and (sf127) the Crowd row (where people turn into the game's own far silhouettes: at its
   own distance, 1.5 times nearer, twice nearer; accepted 12-18, its start Near): set = detail x 3 + amount.
   Without the six detail packs the row is left out and the amount picks among sets 0-2 as before. What is loaded already
   stays; the next area comes from the chosen pack. */
static uint32_t g_npc_v, g_crowd_v;

static void crowd_pick(void)
{
    o2n_romfs_io_use_overlay(g_crowd_v * 3u + g_npc_v);
}

static bool npc_ok(void)
{
    return o2n_romfs_io_have_overlay(1) && o2n_romfs_io_have_overlay(2);
}

static void npc_set(uint32_t v)
{
    g_npc_v = v < 3u ? v : 0u;
    crowd_pick();
}

static bool crowd_ok(void)
{
    for (uint32_t k = 3; k < 9u; k++) {
        if (!o2n_romfs_io_have_overlay(k)) {
            return false;
        }
    }
    return npc_ok();
}

static void crowd_set(uint32_t v)
{
    g_crowd_v = v < 3u ? v : 0u;
    crowd_pick();
}

/* 60 is the strength the upscaler's second pass was made with (0.3); 100 is 0.5, which still cannot overshoot. */
static void sharp_set(uint32_t v)
{
    __atomic_store_n(&g_o2n_gfx.sharp_set, v * 25u + 1u, __ATOMIC_RELAXED);
}

static bool sharp_ok(void)
{
    return o2n_nvn_taau3_slim();
}

/* (sf130) the Frame rate row (nvn.c o2n_nvn_set_fps_mode) and the Pacing row (engine_sync's step, sf129) */
static bool fps_ok(void)
{
    return g_o2n_gfx.fps_limit != 0;
}

/* The dynamic resolution's budget; every present, written when it changes. */
static void budget_set(void)
{
    o2n_rr_scale(g_fps_row == 2u ? 1617u : 1000u); /* (sf361) at 20 frames a second a third refresh more: 27 ms and 16.7 */
    /* (sf225) At 20 frames a second the GPU has half as much time again, and the resolution takes it; with frame generation the screen still gets 60
       pictures. */
    if (cv_find(&g_cv[CV_BUDGET])) {
        /* (sf280) A picture made ahead of time is drawn beside the frame, where the engine does not see it: what it takes is no longer there for the frame. (The engine aims at nine tenths, 30 ms of 33.3: with 2.5 more every other frame came to the edge of its time, and the
           pacing held it back for 25 ms to be safe.) By halves of a millisecond, so that it is not written again and again. */
        const float beside = g_o2n_fg_on && g_o2n_fg_ahead ? (float)((g_o2n_fa_avg + 499u) / 500u) * 0.5f : 0.0f;
        float budget = g_cv[CV_BUDGET].own * (g_fps_row == 2u ? 1.5f : 1.0f) - (beside < 6.0f ? beside : 6.0f);
        /* (sf344) The engine takes the time from the first to the last command of its long list for the card's work, and since that work has become less than the way there, the card waits inside of it, 3 to 5 ms
           in the school's corridor: to the engine there is no room where there is. What the card waits is given on top, so far that work and picture ahead together come to g_o2n_dr_total. Never less than
           before. */
        const uint32_t n = __atomic_load_n(&g_o2n_pace_log_n, __ATOMIC_RELAXED);
        if (n && g_fps_row != 2u && g_o2n_dr_total) {
            const volatile O2nPaceLog *const l = &g_o2n_pace_log[(n - 1u) % O2N_PACE_RING];
            const float now = (float)(l->span - l->gpu) / 1000.0f;
            g_dr_idle += ((now > 0.0f ? now < 8.0f ? now : 8.0f : 0.0f) - g_dr_idle) * 0.03f;
            const float want = ((float)g_o2n_dr_total / 1000.0f - beside + 0.8f * g_dr_idle) / 0.9f, most = budget + 5.0f;
            const float up = (float)(int32_t)((want < most ? want : most) * 2.0f) * 0.5f; /* by halves: written only when it changes */
            budget = up > budget ? up : budget;
        }
        cv_set(&g_cv[CV_BUDGET], budget);
    }
    /* (sf349) Two frames over the budget one after the other, and the engine lets the resolution fall at once to what those two would have needed: any hitch is two. Three are a load. */
    if (g_o2n_dr_over && cv_find(&g_cv[CV_DYN_OVER])) {
        cv_set(&g_cv[CV_DYN_OVER], (float)g_o2n_dr_over);
    }
}

static void fps_set(uint32_t v)
{
    o2n_nvn_set_fps_mode(v);
    g_fps_row = v;
    budget_set();
}

static bool pacing_ok(void)
{
    return o2n_nvn_engine_sync_set();
}

static void pacing_set(uint32_t v)
{
    __atomic_store_n(&g_o2n_es_sync_off, v ? 1u : 0u, __ATOMIC_RELAXED);
}

/* (sf165) gpu_framegen (game.ini: on or loaded): a made picture between two of the game's, 30 frames a second shown as 60. The
   player's choice: it takes GPU time (2.3 ms a frame at stock clocks) and shows the game's own pictures one refresh later. */
static bool framegen_ok(void)
{
    return o2n_nvn_framegen_there();
}

static void framegen_set(uint32_t v)
{
    __atomic_store_n(&g_o2n_fg_on, v ? 1u : 0u, __ATOMIC_RELAXED);
}

/* (sf224) gpu_lod (game.ini: loaded): meshes by the triangles their size on the screen can show. The player's choice: it changes pixels in
   principle, and gives 1 to 5.6 ms of the GPU's frame outdoors. */
static bool geometry_ok(void)
{
    return o2n_nvn_lod_there();
}

static void geometry_set(uint32_t v)
{
    o2n_nvn_lod_pick(v != 0);
}

/* (sf261, sf262) camera_step (o2n/camstep.h): the game's own waits between the sticks and what they move, taken out. The player's choice: Direct answers in the
   frame the stick moves in and stops in the frame it is let go; Smooth keeps the camera's ramps of a tenth of a second without its waits; Original is the game's. */
static bool camera_ok(void)
{
    return o2n_cam_there();
}

static void camera_set(uint32_t v)
{
    g_o2n_cam_direct = v == 0u ? 1u : v == 1u ? 2u : 0u;
}

static void counter_set(uint32_t v)
{
    __atomic_store_n(&g_o2n_gfx.fps_counter, v ? 1u : 0u, __ATOMIC_RELEASE);
    static uint32_t told; /* (sf114) the menu's thread or the presenting one's apply_all: the first few only */
    if (told < 4u) {
        told++;
        O2N_INFO("port menu: the frame counter %s", v ? "on" : "off");
    }
}

/* (7.32) Holding Capture for a clip: the console wants 96 MB for it, which are set aside before the game's memory is (boot.c, o2n_pm_saved): from the next start. */
static void video_set(uint32_t v)
{
    (void)v;
}

volatile uint32_t g_o2n_video_row; /* 1: the row is there */
static bool video_ok(void)
{
    return g_o2n_video_row != 0u;
}

/* (7.32) The title at once, without the notices, the logos and the opening (boot.c quick_put): from the next start. */
volatile uint32_t g_o2n_quick; /* 0: the row is not there; 1: this start was one; 2: it was not */
static void quick_set(uint32_t v)
{
    (void)v;
}
static bool quick_ok(void)
{
    return g_o2n_quick != 0u;
}

/* (sf122) agreed of 12-18 to the four picture changes in p3r_review_1218: a 55 % floor, LOD 0.35, the outline copies
   cut and 30 % fewer people. Each is a row's start (init), so the menu can take it back; def stays the game's own. (sf130)
   The resolution rows have new keys (res_min, res_max): load() reads sf122's "floor" and "detail" lines into them. */
#define K_PRESET 0u

/* (7.32) o2n/cheats.h */
static void exp_set(uint32_t v)
{
    g_o2n_cheat_exp = v + 1u;
}
static void dealt_set(uint32_t v)
{
    g_o2n_cheat_dealt = v + 1u;
}
static void taken_set(uint32_t v)
{
    g_o2n_cheat_taken = v * 10u;
}
static void shuffle_set(uint32_t v)
{
    g_o2n_cheat_shuffle = v;
}
static void hp_set(uint32_t v)
{
    g_o2n_cheat_full = (g_o2n_cheat_full & ~1u) | (v ? 1u : 0u);
}
static void sp_set(uint32_t v)
{
    g_o2n_cheat_full = (g_o2n_cheat_full & ~2u) | (v ? 2u : 0u);
}
static void theurgy_set(uint32_t v)
{
    g_o2n_cheat_full = (g_o2n_cheat_full & ~4u) | (v ? 4u : 0u);
}
static bool harm_ok(void)
{
    return o2n_cheats_there() && o2n_cheats_has(O2N_CH_HARM);
}
static bool shuffle_ok(void)
{
    return o2n_cheats_there() && o2n_cheats_has(O2N_CH_SHUFFLE);
}
static void money_set(uint32_t v)
{
    g_o2n_cheat_money = v;
}

static const Setting k_set[] = {
    {"preset", "Preset", PG_MAIN, false, 3, 3, 0, {"Stock", "Overclock", "Max", NULL, NULL, NULL}, 0, 0, NULL, yes, NULL},
    {"res_min", "Min resolution", PG_SPEED, false, 51, 10, 5, {NULL}, 50.0f, 1.0f, "%", dyn_ok, res_min_set},
    /* (sf349w) always written: the pak's own 100 stood wherever nobody had touched the row, and that is where the player is (res_max_set) */
    {"res_max", "Max resolution", PG_SPEED, false, 51, 51, 50, {NULL}, 50.0f, 1.0f, "%", dynmax_ok, res_max_set},
    {"sharpness", "Sharpness", PG_MAIN, false, 21, 12, 12, {NULL}, 0.0f, 5.0f, "", sharp_ok, sharp_set},
    {"blur", "Motion blur", PG_MAIN, false, 21, 0, 0, {NULL}, 0.0f, 5.0f, "%", blur_ok, blur_set}, /* (7.32) */
    /* (sf123) with PM_SHADOW_RT no level is the game's own any more (Low carries RT 0.06), so def is none (3): the row is
       applied at every boot */
    {"shadows", "Shadows", PG_LIGHT, false, 3, PM_SHADOW_RT ? 3 : 0, 0, {"Low", "Medium", "High", NULL, NULL, NULL}, 0, 0,
     NULL, shadow_ok, shadow_set},
    {"shadow_dist", "Shadow distance", PG_LIGHT, false, 21, 10, 10, {NULL}, 50.0f, 5.0f, "%", sdist_ok, sdist_set},
    {"ao", "Ambient occlusion", PG_LIGHT, false, 3, 3, 0, {"Off", "Low", "High", NULL, NULL, NULL}, 0, 0, NULL, ao_ok, ao_set},
    {"bloom", "Bloom", PG_LIGHT, false, 3, 2, 2, {"Off", "Low", "High", NULL, NULL, NULL}, 0, 0, NULL, bloom_ok, bloom_set},
    {"view_dist", "Draw distance", PG_WORLD, false, 21, 10, 10, {NULL}, 50.0f, 5.0f, "%", view_ok, view_set},
    {"chars", "Characters", PG_PEOPLE, false, 26, 15, 2, {NULL}, 25.0f, 5.0f, "%", lod_ok, chars_set},
    {"objects", "Objects", PG_WORLD, false, 21, 10, 10, {NULL}, 50.0f, 5.0f, "%", smlod_ok, objects_set},
    /* (sf128) the game's own value is Light (a.URO.Enable 1): never written there, only Full writes 0 */
    {"animation", "Animation", PG_PEOPLE, false, 2, 0, 0, {"Light", "Full", NULL, NULL, NULL, NULL}, 0, 0, NULL, uro_ok, uro_set},
    {"npcs", "NPCs", PG_PEOPLE, false, 3, 0, 2, {"100%", "85%", "70%", NULL, NULL, NULL}, 0, 0, NULL, npc_ok, npc_set},
    /* (sf127) where people turn into silhouettes; the start is Near (accepted 12-18) */
    {"crowd", "Crowd", PG_PEOPLE, false, 3, 0, 2, {"Far", "Medium", "Near", NULL, NULL, NULL}, 0, 0, NULL, crowd_ok, crowd_set},
    {"outlines", "Outlines", PG_WORLD, false, 2, 0, 1, {"On", "Off", NULL, NULL, NULL, NULL}, 0, 0, NULL, yes, outlines_set},
    {"geometry", "Geometry", PG_WORLD, false, 2, 0, 0, {"Full", "Light", NULL, NULL, NULL, NULL}, 0, 0, NULL, geometry_ok, geometry_set}, /* (sf224) */
    {"fps_mode", "Frame rate", PG_SPEED, false, 3, 0, 1, {"30 / 20", "30", "20", NULL, NULL, NULL}, 0, 0, NULL, fps_ok, fps_set},
    {"pacing", "Pacing", PG_SPEED, false, 2, 0, 1, {"Auto", "Low latency", NULL, NULL, NULL, NULL}, 0, 0, NULL, pacing_ok,
     pacing_set},
    /* (sf165) for gpu_framegen = loaded, which starts off (apply_all writes On only, so a test's own switching is left alone) */
    {"framegen", "Frame generation", PG_MAIN, true, 2, 0, 0, {"Off", "On", NULL, NULL, NULL, NULL}, 0, 0, NULL, framegen_ok,
     framegen_set},
    {"controls", "Controls", PG_OTHER, false, 3, 2, 0, {"Direct", "Smooth", "Original", NULL, NULL, NULL}, 0, 0, NULL, camera_ok, camera_set}, /* (sf261) */
    {"fps_counter", "FPS counter", PG_MAIN, false, 2, 0, 0, {"Off", "On", NULL, NULL, NULL, NULL}, 0, 0, NULL, yes, counter_set},
    {"quick", "Quick start", PG_MAIN, false, 2, 0, 0, {"Off", "On", NULL, NULL, NULL, NULL}, 0, 0, NULL, quick_ok, quick_set}, /* (7.32) */
    {"video", "Video recording", PG_OTHER, false, 2, 0, 0, {"Off", "On", NULL, NULL, NULL, NULL}, 0, 0, NULL, video_ok, video_set}, /* (7.32) */
    /* (7.32) */
    {"cheat_xp", "Experience", PG_CHEATS, false, 10, 0, 0, {NULL}, 1.0f, 1.0f, "x", o2n_cheats_there, exp_set},
    {"cheat_dealt", "Damage dealt", PG_CHEATS, false, 10, 0, 0, {NULL}, 1.0f, 1.0f, "x", harm_ok, dealt_set},
    {"cheat_taken", "Damage taken", PG_CHEATS, false, 11, 10, 10, {NULL}, 0.0f, 10.0f, "%", harm_ok, taken_set},
    {"cheat_hp", "HP", PG_CHEATS, false, 2, 0, 0, {"Normal", "Always full", NULL, NULL, NULL, NULL}, 0, 0, NULL, o2n_cheats_there, hp_set},
    {"cheat_sp", "SP", PG_CHEATS, false, 2, 0, 0, {"Normal", "Always full", NULL, NULL, NULL, NULL}, 0, 0, NULL, o2n_cheats_there, sp_set},
    {"cheat_theurgy", "Theurgy", PG_CHEATS, false, 2, 0, 0, {"Normal", "Always full", NULL, NULL, NULL, NULL}, 0, 0, NULL, o2n_cheats_there, theurgy_set},
    {"cheat_shuffle", "Shuffle Time", PG_CHEATS, false, 2, 0, 0, {"Normal", "Always", NULL, NULL, NULL, NULL}, 0, 0, NULL, shuffle_ok, shuffle_set},
    {"cheat_money", "Money", PG_CHEATS, false, 2, 0, 0, {"Normal", "Always max", NULL, NULL, NULL, NULL}, 0, 0, NULL, o2n_cheats_there, money_set},
};
#define SETS (sizeof(k_set) / sizeof(k_set[0]))
static uint8_t g_cur[SETS];
static char g_ini[O2N_PATH_MAX], g_ini_new[O2N_PATH_MAX];
static volatile bool g_new_player; /* (sf349z) there was no port.ini: the menu has never been opened */

/* (sf130) The presets, by key: Stock (what rel7.10 plays at stock clocks), Overclock (a GPU near 768 MHz), Max (921 MHz and
   a raised CPU). Starting points: everybody plays at the clocks they chose; the rows stay theirs to move. */
#define PRESETS 3u
static const struct {
    const char *key;
    uint8_t v[PRESETS];
} k_preset[] = {
    {"res_min", {5, 25, 40}},     {"res_max", {50, 50, 50}}, {"sharpness", {12, 10, 8}},  {"shadows", {0, 2, 2}},
    {"shadow_dist", {10, 10, 14}}, {"ao", {0, 0, 1}},         {"bloom", {2, 2, 2}},        {"view_dist", {10, 10, 14}},
    {"chars", {2, 15, 19}},        {"objects", {10, 10, 14}}, {"animation", {0, 1, 1}},    {"npcs", {2, 0, 0}},
    {"crowd", {2, 1, 0}},          {"outlines", {1, 0, 0}},
};
#define PRESET_ROWS (sizeof(k_preset) / sizeof(k_preset[0]))

static int32_t set_index(const char *key)
{
    for (uint32_t i = 0; i < SETS; i++) {
        if (strcmp(k_set[i].key, key) == 0) {
            return (int32_t)i;
        }
    }
    return -1;
}

/* The preset every usable row it names matches, or PRESETS (Custom). */
static uint32_t preset_match(void)
{
    for (uint32_t p = 0; p < PRESETS; p++) {
        bool all = true;
        for (uint32_t k = 0; k < PRESET_ROWS && all; k++) {
            const int32_t i = set_index(k_preset[k].key);
            all = i < 0 || !k_set[i].usable() || g_cur[i] == k_preset[k].v[p];
        }
        if (all) {
            return p;
        }
    }
    return PRESETS;
}

/* The menu's thread: the rows a preset names, set and applied. */
static void preset_apply(uint32_t p)
{
    for (uint32_t k = 0; k < PRESET_ROWS; k++) {
        const int32_t i = set_index(k_preset[k].key);
        if (i < 0 || !k_set[i].usable()) {
            continue;
        }
        g_cur[i] = k_preset[k].v[p];
        k_set[i].apply(g_cur[i]);
    }
    g_cur[K_PRESET] = (uint8_t)p;
}

/* (7.32) Boot, before the menu is set up: a row's number as the file has it, or none. */
uint32_t o2n_pm_saved(const char *dir, const char *key, uint32_t none)
{
    char path[O2N_PATH_MAX], line[128], k[32];
    snprintf(path, sizeof(path), "%s/port.ini", dir);
    FILE *f = fopen(path, "r");
    if (!f) {
        snprintf(path, sizeof(path), "%s/port.ini.new", dir);
        f = fopen(path, "r");
    }
    unsigned v;
    while (f && fgets(line, sizeof(line), f)) {
        if (sscanf(line, "%31[a-z_] = %u", k, &v) == 2 && strcmp(k, key) == 0) {
            none = v;
        }
    }
    if (f) {
        fclose(f);
    }
    return none;
}

/* Boot. */
static void load(const char *dir)
{
    for (uint32_t i = 0; i < SETS; i++) {
        g_cur[i] = k_set[i].init; /* (sf122) */
    }
    char line[128];
    snprintf(g_ini, sizeof(g_ini), "%s/port.ini", dir);
    snprintf(g_ini_new, sizeof(g_ini_new), "%s/port.ini.new", dir);
    FILE *f = fopen(g_ini, "r");
    f = f ? f : fopen(g_ini_new, "r"); /* the console went off between save's last two steps: it is whole */
    if (!f) {
        g_new_player = true;
        return;
    }
    bool have_min = false, have_chars = false;
    int32_t old_floor = -1, old_detail = -1;
    while (fgets(line, sizeof(line), f)) {
        char key[32];
        unsigned v;
        if (sscanf(line, "%31[a-z_] = %u", key, &v) != 2) {
            continue;
        }
        if (strcmp(key, "floor") == 0) { /* (sf130) sf122's resolution row: 55, 60, 70, 80, 100 */
            old_floor = (int32_t)v;
        } else if (strcmp(key, "detail") == 0) { /* sf122's Distant characters: Full, Simple */
            old_detail = (int32_t)v;
        }
        for (uint32_t i = 0; i < SETS; i++) {
            if (strcmp(key, k_set[i].key) == 0 && v < k_set[i].n) {
                g_cur[i] = (uint8_t)v;
                have_min = have_min || strcmp(key, "res_min") == 0;
                have_chars = have_chars || strcmp(key, "chars") == 0;
            }
        }
    }
    fclose(f);
    static const uint8_t floor_to_min[5] = {5, 10, 20, 30, 50};
    const int32_t m = set_index("res_min"), c = set_index("chars");
    if (!have_min && old_floor >= 0 && old_floor < 5 && m >= 0) {
        g_cur[m] = floor_to_min[old_floor];
    }
    if (!have_chars && old_detail >= 0 && old_detail < 2 && c >= 0) {
        g_cur[c] = old_detail ? 2u : 15u;
    }
}

/* The menu's thread. The old file goes only once the new one is whole: closed from the home menu half way, or with a full card, the game would otherwise
   have some of the settings or none at its next start. */
static void save(void)
{
    FILE *f = fopen(g_ini_new, "w");
    if (!f) {
        O2N_ERR("port menu: cannot write %s", g_ini_new);
        return;
    }
    fprintf(f, "# The port menu's settings (+ and - together): the number of the value in its row, from 0.\n");
    for (uint32_t i = 0; i < SETS; i++) {
        fprintf(f, "%s = %u\n", k_set[i].key, g_cur[i]);
    }
    const bool ok = !ferror(f);
    if (fclose(f) != 0 || !ok) {
        O2N_ERR("port menu: %s could not be written: the settings of before stay on the card", g_ini_new);
        remove(g_ini_new);
        return;
    }
    remove(g_ini); /* a rename does not take the place of a file here */
    if (rename(g_ini_new, g_ini) != 0) {
        O2N_ERR("port menu: %s could not be renamed; it is read as it is", g_ini_new);
    }
}

/* Game thread. Every setting that is not the port's own, into the game: once its start is over, and again whenever the game's
   code has changed it since. */
static void apply_all(void)
{
    for (uint32_t i = 0; i < SETS; i++) {
        if (k_set[i].apply && g_cur[i] != k_set[i].def && k_set[i].usable()) {
            k_set[i].apply(g_cur[i]);
        }
    }
}

/* --- the pads ------------------------------------------------------------ */

#define PM_IDS 10u /* (sf113) npad ids: No1..No8, Handheld, the rest */

/* nn::hid::NpadHandheldState and its siblings: one layout. */
typedef struct {
    int64_t sample;
    uint64_t buttons;
    int32_t lx, ly, rx, ry;
    uint32_t attr; /* bit 0: connected */
    uint32_t pad;
} Npad;
typedef void (*PadRead)(Npad *, const uint32_t *);

#define B_A (1ull << 0)
#define B_B (1ull << 1)
#define B_LEFT (1ull << 12)
#define B_UP (1ull << 13)
#define B_RIGHT (1ull << 14)
#define B_DOWN (1ull << 15)

static struct {
    bool on;
    PadRead read[O2N_PM_PADS];
    O2nSpin lock;
    /* (sf113) per pad read (k) and npad id: the game reads several pads in turn (the handheld one, empty, between the
       controller's reads), and one state for all of them made a held + look like a tap that reached the game (exp228:
       the save screen after the menu closed). */
    O2nPmChord chord[O2N_PM_PADS][PM_IDS];
    uint32_t want, open;
    uint64_t held[O2N_PM_PADS][PM_IDS]; /* down when the menu closed: hidden until let go */
    uint32_t opened;
    /* Between the presenting thread and the menu's: go 0 nothing, 1 open (q, w, idx hold the present), 2 closed. */
    uint32_t go, q, w, idx;
    uint64_t in_buttons;
    int32_t in_x, in_y;
} g_pm;
static Thread g_pm_thread;

static uint64_t now_us(void)
{
    return armTicksToNs(armGetSystemTick()) / 1000u;
}

/* (sf113) An npad id's place: No1..No8 0-7, Handheld 8, Other and the rest 9. */
static uint32_t id_slot(const uint32_t *id)
{
    const uint32_t v = id ? *id : 0x10u;
    return v < 8u ? v : v == 0x20u ? 8u : 9u;
}

extern volatile uint32_t g_o2n_box, g_o2n_ring_stop; /* nvn_dk.c */
volatile uint64_t g_o2n_pad_tick; /* (sf261) o2n/camstep.h */
static struct { /* (sf263) the pads as the game got them, the sticks left and right; (sf265) each for itself: between the controller's reads the game reads the console's own, which is
                   connected and at rest, and the last one alone was always that */
    int32_t at[2][2];
    uint32_t id;
    uint64_t tick;
} g_pad_seen[O2N_PM_PADS][PM_IDS];
#define PAD_FRESH 192000u /* 10 ms: reads of the same frame */
#define PRESS_KEYS 0x0F000FFFull /* what turns a page: all but the directions */
volatile uint64_t g_o2n_press_tick; /* (sf265) when one of those was last down */

/* Game thread. */
static void filter(uint32_t k, const uint32_t *id, Npad *s)
{
    if (s->attr & 1u) {
        const uint32_t e = id_slot(id);
        const uint64_t t = armGetSystemTick();
        g_o2n_pad_tick = t;
        g_pad_seen[k][e].id = *id;
        g_pad_seen[k][e].at[0][0] = s->lx;
        g_pad_seen[k][e].at[0][1] = s->ly;
        g_pad_seen[k][e].at[1][0] = s->rx;
        g_pad_seen[k][e].at[1][1] = s->ry;
        g_pad_seen[k][e].tick = t;
        if (s->buttons & PRESS_KEYS) {
            __atomic_store_n(&g_o2n_press_tick, t, __ATOMIC_RELAXED);
        }
    }
    if (!g_pm.on || !(s->attr & 1u)) {
        return;
    }
    const uint32_t i = id_slot(id);
    o2n_spin_lock(&g_pm.lock);
    bool both = false;
    if (__builtin_expect(g_o2n_box != 0, 0)) { /* (7.32) the black box (nvn_dk.c) */
        static uint64_t since, last;
        static bool done;
        const uint64_t t = now_us(), sticks = 1ull << 4 | 1ull << 5; /* the left one, the right one */
        if ((s->buttons & sticks) == sticks) {
            if (t - last > 300000u) {
                since = t;
                done = false;
            }
            last = t;
            if (!done && t - since > 500000u) {
                done = true;
                __atomic_store_n(&g_o2n_ring_stop, 1u, __ATOMIC_RELEASE);
            }
        }
    }
    uint64_t b = o2n_pm_chord(&g_pm.chord[k][i], s->buttons, now_us(), &both);
    if (both && !g_pm.open) {
        __atomic_store_n(&g_pm.want, 1u, __ATOMIC_RELEASE);
    }
    if (__atomic_load_n(&g_pm.want, __ATOMIC_ACQUIRE) || g_pm.open) {
        b = 0;
        s->lx = s->ly = s->rx = s->ry = 0;
    } else if (g_pm.held[k][i]) {
        g_pm.held[k][i] &= s->buttons;
        b &= ~g_pm.held[k][i];
    }
    s->buttons = b;
    o2n_spin_unlock(&g_pm.lock);
}

bool o2n_pm_turns(void)
{
    const uint64_t last = g_o2n_pad_tick;
    for (uint32_t i = 0; i < O2N_PM_PADS; i++) {
        for (uint32_t j = 0; j < PM_IDS; j++) {
            if (g_pad_seen[i][j].tick && last - g_pad_seen[i][j].tick < PAD_FRESH && abs(g_pad_seen[i][j].at[1][0]) + abs(g_pad_seen[i][j].at[1][1]) > 2000) {
                return true;
            }
        }
    }
    return false;
}

/* Game thread (sf263): o2n/camstep.h. */
bool o2n_pm_stick(uint32_t which, int32_t was[2], int32_t now[2])
{
    if (__atomic_load_n(&g_pm.want, __ATOMIC_ACQUIRE) || g_pm.open) {
        return false;
    }
    /* The pad whose stick was pushed furthest when the game read them; the caller checks that the game went by that one. */
    const uint32_t w = which ? 1u : 0u;
    const uint64_t last = g_o2n_pad_tick;
    uint32_t k = O2N_PM_PADS, e = 0;
    int32_t far_ = 0;
    for (uint32_t i = 0; i < O2N_PM_PADS; i++) {
        for (uint32_t j = 0; j < PM_IDS; j++) {
            const int32_t way = abs(g_pad_seen[i][j].at[w][0]) + abs(g_pad_seen[i][j].at[w][1]);
            if (g_pad_seen[i][j].tick && last - g_pad_seen[i][j].tick < PAD_FRESH && way > far_) {
                far_ = way;
                k = i;
                e = j;
            }
        }
    }
    if (k == O2N_PM_PADS || !g_pm.read[k]) {
        return false;
    }
    const uint32_t id = g_pad_seen[k][e].id;
    Npad s = {.attr = 0};
    g_pm.read[k](&s, &id);
    if (!(s.attr & 1u)) {
        return false;
    }
    was[0] = g_pad_seen[k][e].at[w][0];
    was[1] = g_pad_seen[k][e].at[w][1];
    now[0] = which ? s.rx : s.lx;
    now[1] = which ? s.ry : s.ly;
    return true;
}

/* (7.32) */
bool o2n_pm_walks(void)
{
    const uint64_t walks = g_o2n_walk_tick;
    return walks && armGetSystemTick() - walks <= 1920000ull; /* a tenth of a second */
}

/* (sf500) Any thread, resrule.c's: the pads' memory as it is now, a few ms before the game reads it or behind that. Beyond camstep.c's dead zone (OWN_DEAD, 0.08 of the way) the camera or the hero moves. */
bool o2n_pm_pushed(void)
{
    if (!g_pm.on || __atomic_load_n(&g_pm.want, __ATOMIC_ACQUIRE) || g_pm.open) {
        return false;
    }
    const uint64_t last = g_o2n_pad_tick, walks = g_o2n_walk_tick;
    if (!walks || armGetSystemTick() - walks > 1920000ull) { /* a tenth of a second ago: nobody can walk now */
        return false;
    }
    for (uint32_t i = 0; i < O2N_PM_PADS; i++) {
        for (uint32_t j = 0; j < PM_IDS; j++) {
            const uint64_t t = g_pad_seen[i][j].tick;
            if (!t || (last > t && last - t > PAD_FRESH) || !g_pm.read[i]) {
                continue;
            }
            const uint32_t id = g_pad_seen[i][j].id;
            Npad s = {.attr = 0};
            g_pm.read[i](&s, &id);
            const int64_t l = (int64_t)s.lx * s.lx + (int64_t)s.ly * s.ly, r = (int64_t)s.rx * s.rx + (int64_t)s.ry * s.ry;
            if ((s.attr & 1u) && (l > r ? l : r) > 2621ll * 2621ll) {
                return true;
            }
        }
    }
    return false;
}

#define PAD(k)                                                                                                                     \
    static void pad_##k(Npad *s, const uint32_t *id)                                                                               \
    {                                                                                                                              \
        g_pm.read[k](s, id);                                                                                                       \
        filter(k, id, s);                                                                                                          \
    }
PAD(0)
PAD(1)
PAD(2)
PAD(3)
PAD(4)

const char *o2n_pm_pad(uint32_t i, uint64_t *target)
{
    static const char *const name[O2N_PM_PADS] = {
        "_ZN2nn3hid12GetNpadStateEPNS0_17NpadHandheldStateERKj", "_ZN2nn3hid12GetNpadStateEPNS0_16NpadFullKeyStateERKj",
        "_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyDualStateERKj", "_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyLeftStateERKj",
        "_ZN2nn3hid12GetNpadStateEPNS0_17NpadJoyRightStateERKj"};
    static void (*const fn[O2N_PM_PADS])(Npad *, const uint32_t *) = {pad_0, pad_1, pad_2, pad_3, pad_4};
    *target = (uint64_t)(uintptr_t)fn[i];
    return name[i];
}

void o2n_pm_set_pad(uint32_t i, uint64_t orig)
{
    g_pm.read[i] = (PadRead)(uintptr_t)orig;
}

/* Game thread: every connected pad's buttons and the stick pushed furthest, read past the filter. */
static uint64_t pads(int32_t *x, int32_t *y)
{
    uint64_t b = 0;
    *x = *y = 0;
    for (uint32_t k = 0; k < O2N_PM_PADS; k++) {
        const uint32_t first = k ? 0u : 0x20u, last = k ? 7u : 0x20u; /* the console itself, or players 1 to 8 */
        for (uint32_t id = first; id <= last && g_pm.read[k]; id++) {
            Npad s = {.attr = 0};
            g_pm.read[k](&s, &id);
            if (!(s.attr & 1u)) {
                continue;
            }
            b |= s.buttons;
            if (abs(s.lx) + abs(s.ly) > abs(*x) + abs(*y)) {
                *x = s.lx;
                *y = s.ly;
            }
        }
    }
    return b;
}

/* --- the open menu ------------------------------------------------------- */

#define OPEN_US 180000.0f
#define CLOSE_US 130000.0f
#define MOVE_US 130000.0f
#define REPEAT_US 380000u
#define REPEAT_NEXT_US 95000u

/* The mock's cubic-bezier(.2, .7, .2, 1), close enough: fast away, long settling. */
static float ease(float t)
{
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    const float u = 1.0f - t;
    return 1.0f - u * u * u * (1.0f + 0.35f * t);
}

typedef struct {
    uint32_t i[O2N_PM_ROWS_MAX]; /* which settings have a row on the page */
    uint32_t n;
} Rows;

/* (sf130) The rows of one page: its usable settings, O2N_PM_ROWS_MAX at most. */
static void rows_page(Rows *r, uint32_t page)
{
    r->n = 0;
    for (uint32_t i = 0; i < SETS && r->n < O2N_PM_ROWS_MAX; i++) {
        if (k_set[i].page == page && k_set[i].usable()) {
            r->i[r->n++] = i;
        }
    }
}

static void rows_fill(const Rows *r, O2nPmRow *out)
{
    static char num[O2N_PM_ROWS_MAX][12];
    uint32_t i = r->n ? r->i[0] : 0;
    for (uint32_t k = 0; k < r->n; k++) {
        bool gap = false; /* a new group starts here, or at a setting of the page that has no row */
        for (; i <= r->i[k]; i++) {
            gap = gap || (k_set[i].gap && k_set[i].page == k_set[r->i[k]].page);
        }
        const uint32_t si = r->i[k];
        const Setting *s = &k_set[si];
        const uint32_t v = g_cur[si];
        out[k] = (O2nPmRow){.label = s->label, .value = s->val[v < 6u ? v : 0u], .slider = -1.0f, .gap = k && gap, .less = v > 0,
                            .more = v + 1u < s->n,
                            .pending = (s->apply == npc_set && v != o2n_romfs_io_live_overlay() % 3u) ||
                                       (s->apply == crowd_set && v != o2n_romfs_io_live_overlay() / 3u) ||
                                       (s->apply == video_set && v != (g_o2n_gfx.record_buf ? 1u : 0u)) || (s->apply == quick_set && v != (g_o2n_quick == 1u ? 1u : 0u))}; /* (sf114, sf127) */
        if (si == K_PRESET) { /* (sf130) the preset all its rows match, else Custom */
            const uint32_t m = preset_match();
            out[k].value = m < PRESETS ? s->val[m] : "Custom";
            out[k].less = m < PRESETS ? m > 0 : true;
            out[k].more = m < PRESETS ? m + 1u < PRESETS : true;
        } else if (!s->val[0]) { /* (sf130) a number: lo + v * step, its unit after it */
            const bool times = s->unit && s->unit[0] == 'x';
            snprintf(num[k], sizeof(num[k]), "%s%d%s", times ? "x" : "", (int)(s->lo + s->step * (float)v + 0.5f), s->unit && !times ? s->unit : "");
            out[k].value = s->apply == blur_set && !v ? "Off" : num[k];
            out[k].slider = (float)v / (float)(s->n - 1u);
        }
    }
}

/* (7.32) The page of the mods: so many of them at once, and under them how their order is changed. */
#define MODS_SEEN (O2N_PM_ROWS_MAX - 1u)
#define MODS_LABEL 283.0f /* pixels a name and its value may take together: a row without the arrow and the space before it */
static uint32_t mods_seen(void)
{
    const uint32_t n = o2n_mods_count();
    return n < MODS_SEEN ? n : MODS_SEEN;
}

/* The mods from `top` on; returns the rows to draw. */
static uint32_t mods_fill(uint32_t top, O2nPmRow *out)
{
    static char label[MODS_SEEN][56];
    const uint32_t n = o2n_mods_count(), seen = mods_seen();
    bool later = false;
    for (uint32_t i = 0; i < n; i++) {
        O2nModRow m;
        o2n_mods_row(i, &m);
        later = later || m.pending;
        if (i < top || i - top >= seen) {
            continue;
        }
        char *const l = label[i - top];
        const char *const v = m.bad && m.on ? "Broken" : m.held ? "Held back" : m.on ? "On" : "Off";
        const float room = MODS_LABEL - o2n_pm_text_width(v);
        o2n_strlcpy(l, m.name, sizeof(label[0]) - 4u);
        if (o2n_pm_text_width(l) > room) {
            const float dots = o2n_pm_text_width("...");
            for (size_t k = strlen(l); k && (o2n_pm_text_width(l) > room - dots || l[k - 1u] == ' '); k--) {
                l[k - 1u] = 0;
            }
            strcat(l, "...");
        }
        out[i - top] = (O2nPmRow){.label = l, .value = v, .slider = -1.0f, .less = m.on, .more = !m.on, .pending = m.pending || m.held || (m.bad && m.on)};
    }
    if (n < 2u && !later) {
        return seen;
    }
    out[seen] = (O2nPmRow){.label = n > 1u ? "X up, Y down" : "", .value = later ? "At the next start" : "", .slider = -1.0f, .gap = true};
    return seen + 1u;
}

static uint64_t input(int32_t *x, int32_t *y)
{
    *x = __atomic_load_n(&g_pm.in_x, __ATOMIC_RELAXED);
    *y = __atomic_load_n(&g_pm.in_y, __ATOMIC_RELAXED);
    return __atomic_load_n(&g_pm.in_buttons, __ATOMIC_ACQUIRE);
}

#define B_X (1ull << 2)
#define B_Y (1ull << 3)
#define B_L (1ull << 6)
#define B_R (1ull << 7)
#define B_ZL (1ull << 8)
#define B_ZR (1ull << 9)
#define PAGE_US 160000.0f

/* (sf130) A row's value moved by `by` (negative: down), the ends held; choices step one at a time. True when it changed.
   The Preset row sets its rows; the two resolution rows keep least <= most. */
static bool row_step(uint32_t si, int32_t by, bool cycle)
{
    const Setting *s = &k_set[si];
    if (si == K_PRESET) {
        const uint32_t m = preset_match();
        int32_t p = m < PRESETS ? (int32_t)m : (int32_t)g_cur[K_PRESET];
        if (cycle) {
            p = m < PRESETS ? (p + 1) % (int32_t)PRESETS : p; /* A on Custom puts the last preset back */
        } else {
            p = m < PRESETS ? p + (by > 0 ? 1 : -1) : p;
        }
        p = p < 0 ? 0 : p >= (int32_t)PRESETS ? (int32_t)PRESETS - 1 : p;
        preset_apply((uint32_t)p);
        return true;
    }
    const int32_t v = g_cur[si], n = s->n;
    int32_t w;
    if (cycle) {
        w = s->val[0] ? (v + 1) % n : (v + 1 < n ? v + 1 : v);
    } else {
        w = v + (s->val[0] ? (by > 0 ? 1 : -1) : by);
        w = w < 0 ? 0 : w >= n ? n - 1 : w;
    }
    if (w == v) {
        return false;
    }
    g_cur[si] = (uint8_t)w;
    s->apply((uint32_t)w);
    const int32_t lo = set_index("res_min"), hi = set_index("res_max");
    if ((int32_t)si == lo && hi >= 0 && g_cur[lo] > g_cur[hi]) {
        g_cur[hi] = g_cur[lo];
        k_set[hi].apply(g_cur[hi]);
    } else if ((int32_t)si == hi && lo >= 0 && g_cur[hi] < g_cur[lo]) {
        g_cur[lo] = g_cur[hi];
        k_set[lo].apply(g_cur[lo]);
    }
    return true;
}

/* (7.32) A page's rows, r->n of them to choose from; returns how many there are to draw. */
static uint32_t page_fill(Rows *r, uint32_t page, uint32_t mods_top, O2nPmRow *rows)
{
    if (page == PG_MODS) {
        r->n = mods_seen();
        return mods_fill(mods_top, rows);
    }
    if (page == PG_MORE) { /* its rows open pages: the ones that have rows here */
        r->n = 0;
        for (uint32_t p = PG_TABS; p < PG_ALL; p++) {
            Rows t;
            rows_page(&t, p);
            if (t.n) {
                rows[r->n] = (O2nPmRow){.label = k_pages[p], .value = "\xE2\x80\xBA", .slider = 0.0f}; /* (no choice: its arrow stays where it is) */
                r->i[r->n++] = p;
            }
        }
        return r->n;
    }
    rows_page(r, page);
    rows_fill(r, rows);
    return r->n;
}

/* (7.32) The line above the rows: the pages it moves between, or behind Advanced the one page that is open. */
static void page_line(O2nPmTabs *t, const char *const *names, uint32_t n, const uint8_t *tab, uint32_t page)
{
    t->sub = page >= PG_TABS;
    t->name = t->sub ? &k_pages[page] : names;
    t->n = t->sub ? 1u : n;
    t->cur = 0;
    for (uint32_t i = 0; !t->sub && i < n; i++) {
        t->cur = tab[i] == page ? i : t->cur;
    }
}

/* The menu's thread: from opening to closed. */
static void run(uint32_t qslot, uint32_t wslot, uint32_t idx)
{
    const uint64_t t_stop = armGetSystemTick();
    const uint32_t bw = O2N_PM_RW * O2N_PM_H * 4u;
    uint8_t *pic = malloc((size_t)PIC_W * O2N_PM_H * 4u), *back = malloc(bw), *out = malloc(bw);
    void *work = malloc(o2n_pm_work_size());
    O2nPmJob job = {.what = O2N_PM_GRAB, .q = qslot, .w = wslot, .idx = idx, .px = pic, .px_w = PIC_W};
    if (!pic || !back || !out || !work || o2n_nvn_menu(&job) != 0) {
        O2N_ERR("port menu: %s; it stays closed", pic && back && out && work ? "the picture could not be read back" : "out of memory");
        goto out;
    }
    const uint64_t t_grab = armGetSystemTick();
    o2n_pm_back(pic, PIC_W * 4u, back, work);
    free(work);
    work = NULL;
    const uint64_t t_back = armGetSystemTick();
    /* (sf130) the pages: which have rows, and the tallest (the pages' line stands where it does on that one) */
    static uint32_t page, sel_of[PG_ALL], mods_top;
    const bool with_mods = o2n_mods_count() != 0;
    const char *names[PG_TABS];
    uint8_t tab[PG_TABS];
    uint32_t pages = 0;
    for (uint32_t p = 0; p < PG_TABS; p++) {
        if (p != PG_MODS || with_mods) {
            names[pages] = k_pages[p];
            tab[pages++] = (uint8_t)p;
        }
    }
    O2nPmTabs tabs = {.name = names, .n = pages, .rows_max = PG_ALL - PG_TABS};
    for (uint32_t p = 0; p < PG_ALL; p++) {
        Rows t;
        rows_page(&t, p);
        uint32_t gaps = 0;
        for (uint32_t k = 1; k < t.n; k++) {
            gaps += k_set[t.i[k]].gap ? 1u : 0u;
        }
        tabs.rows_max = t.n > tabs.rows_max ? t.n : tabs.rows_max;
        tabs.gaps_max = gaps > tabs.gaps_max ? gaps : tabs.gaps_max;
    }
    if (with_mods) {
        tabs.rows_max = mods_seen() + 1u > tabs.rows_max ? mods_seen() + 1u : tabs.rows_max;
        tabs.gaps_max = tabs.gaps_max ? tabs.gaps_max : 1u;
        while ((float)(tabs.rows_max * 50u + tabs.gaps_max * 20u) > 658.0f && tabs.gaps_max > 1u) { /* what fits under the pages' line */
            tabs.gaps_max--;
        }
    }
    page = page < PG_ALL && (page != PG_MODS || with_mods) ? page : PG_MAIN;
    Rows r;
    O2nPmRow rows[O2N_PM_ROWS_MAX];
    uint32_t drawn = page_fill(&r, page, mods_top, rows);
    uint32_t sel = sel_of[page] < r.n ? sel_of[page] : 0;
    float from = (float)sel;
    int32_t sx, sy;
    uint64_t last = input(&sx, &sy), t_move = 0, t_repeat = 0, t0 = now_us(), shown = 0, pictures = 0;
    uint64_t t_close = 0, draw_ticks = 0, t_page = 0;
    bool dirty = true, stands = false, changed = false, mods_changed = false;
    uint32_t dir_last = 0, rep = 0;
    for (;;) {
        const uint64_t t = now_us();
        uint64_t b = input(&sx, &sy);
        /* directions: the pad's cross or the left stick past half way, with repeat */
        uint32_t dir = (b & B_UP) || sy > 16384 ? 1u : (b & B_DOWN) || sy < -16384 ? 2u : (b & B_LEFT) || sx < -16384 ? 3u
                                                                                  : (b & B_RIGHT) || sx > 16384   ? 4u
                                                                                                                  : 0u;
        bool step = false;
        if (dir != dir_last) {
            step = dir != 0;
            rep = 0;
            t_repeat = t + REPEAT_US;
        } else if (dir && t >= t_repeat) {
            step = true;
            rep++;
            t_repeat = t + REPEAT_NEXT_US;
        }
        dir_last = dir;
        const uint64_t down = b & ~last;
        last = b;
        if (!t_close) {
            if (down & (B_L | B_R | B_ZL | B_ZR)) { /* (sf130) the next page, or the one before */
                sel_of[page] = sel;
                const bool back_one = (down & (B_L | B_ZL)) != 0;
                uint32_t at = pages - 1u; /* (7.32) a page behind Advanced stands where Advanced does */
                for (uint32_t i = 0; i < pages; i++) {
                    at = tab[i] == page ? i : at;
                }
                page = tab[back_one ? (at ? at - 1u : pages - 1u) : (at + 1u < pages ? at + 1u : 0u)];
                drawn = page_fill(&r, page, mods_top, rows);
                sel = sel_of[page] < r.n ? sel_of[page] : 0;
                from = (float)sel;
                t_move = 0;
                t_page = t;
                dirty = true;
            } else if (page == PG_MODS && step && dir <= 2u && (dir == 1u ? !sel && mods_top : sel + 1u >= r.n && mods_top + r.n < o2n_mods_count())) { /* (7.32) more of them than rows */
                mods_top = dir == 1u ? mods_top - 1u : mods_top + 1u;
                drawn = page_fill(&r, page, mods_top, rows);
                dirty = true;
            } else if (page == PG_MODS && (down & (B_X | B_Y)) && r.n) { /* a place up or down, and the pill with it */
                const bool up = (down & B_X) != 0;
                if (o2n_mods_move(mods_top + sel, up)) {
                    if (up ? sel != 0 : sel + 1u < r.n) {
                        from = (float)sel;
                        sel = up ? sel - 1u : sel + 1u;
                        t_move = t;
                    } else {
                        mods_top = up ? mods_top - 1u : mods_top + 1u;
                    }
                    drawn = page_fill(&r, page, mods_top, rows);
                    mods_changed = dirty = true;
                }
            } else if (page == PG_MODS && ((step && dir >= 3u) || (down & B_A)) && r.n) {
                O2nModRow m;
                o2n_mods_row(mods_top + sel, &m);
                if (!(step && dir >= 3u) || m.on == (dir == 3u)) {
                    o2n_mods_switch(mods_top + sel);
                    drawn = page_fill(&r, page, mods_top, rows);
                    mods_changed = dirty = true;
                }
            } else if (step && dir <= 2u && r.n) {
                const float f = t_move ? ease((float)(t - t_move) / MOVE_US) : 1.0f;
                from = from + ((float)sel - from) * f; /* from where the pill is now */
                sel = dir == 1u ? (sel ? sel - 1u : r.n - 1u) : (sel + 1u < r.n ? sel + 1u : 0u);
                t_move = t;
                if (page == PG_MODS && (dir == 1u ? sel + 1u == r.n : !sel) && r.n < o2n_mods_count()) { /* round to the other end */
                    mods_top = dir == 1u ? o2n_mods_count() - r.n : 0u;
                    drawn = page_fill(&r, page, mods_top, rows);
                    dirty = true;
                }
            } else if ((page == PG_MORE && r.n && ((down & B_A) || (step && dir == 4u))) || (page >= PG_TABS && (down & B_B))) { /* (7.32) into a page behind Advanced, and back */
                sel_of[page] = sel;
                page = page == PG_MORE ? r.i[sel] : PG_MORE;
                drawn = page_fill(&r, page, mods_top, rows);
                sel = page != PG_MORE ? 0 : sel_of[page] < r.n ? sel_of[page] : 0;
                from = (float)sel;
                t_move = 0;
                t_page = t;
                dirty = true;
                continue;
            } else if (page != PG_MORE && ((step && dir >= 3u && r.n) || ((down & B_A) && r.n))) {
                /* (sf130) a number's steps grow while the direction is held: 1, then 2, then 5 */
                const int32_t by = (rep < 5u ? 1 : rep < 12u ? 2 : 5) * (dir == 3u ? -1 : 1);
                if (row_step(r.i[sel], step && dir >= 3u ? by : 1, !(step && dir >= 3u) && (down & B_A))) {
                    changed = dirty = true;
                    rows_fill(&r, rows);
                }
            }
            if (down & (B_B | O2N_PM_PLUS | O2N_PM_MINUS)) {
                t_close = t;
            }
        }
        page_line(&tabs, names, pages, tab, page);
        const float closing = t_close ? (float)(t - t_close) / CLOSE_US : 0.0f;
        const float open = t_close ? 1.0f - ease(closing) : ease((float)(t - t0) / OPEN_US);
        const float mv = t_move ? ease((float)(t - t_move) / MOVE_US) : 1.0f;
        const float rows_in = t_page ? ease((float)(t - t_page) / PAGE_US) : 1.0f;
        const bool moving = open < 1.0f || t_close || (t_move && t - t_move < (uint64_t)MOVE_US + 20000u) ||
                            (t_page && t - t_page < (uint64_t)PAGE_US + 20000u);
        if (dirty || moving || !stands || t - shown > 1000000u) {
            const uint64_t d0 = armGetSystemTick();
            const bool box = stands && open >= 1.0f;
            o2n_pm_draw(pic, PIC_W * 4u, back, &tabs, rows, drawn, from + ((float)sel - from) * mv, open, rows_in, box, out);
            draw_ticks += armGetSystemTick() - d0;
            job = (O2nPmJob){.what = O2N_PM_SHOW, .q = qslot, .w = wslot, .idx = idx, .px = out, .px_w = O2N_PM_RW, .box = box};
            if (o2n_nvn_menu(&job) != 0) {
                break;
            }
            stands = open >= 1.0f;
            dirty = false;
            shown = t;
            pictures++;
        } else {
            svcSleepThread(6000000);
        }
        if (t_close && closing >= 1.0f) {
            break;
        }
    }
    sel_of[page] = sel;
    job = (O2nPmJob){.what = O2N_PM_DONE};
    o2n_nvn_menu(&job);
    if (changed || g_new_player) { /* (sf349z) the file says, too, that the menu is known */
        save();
        g_new_player = false;
    }
    if (mods_changed) {
        o2n_mods_save(); /* (7.32) */
    }
    o2n_spin_lock(&g_pm.lock);
    for (uint32_t k = 0; k < O2N_PM_PADS; k++) {
        for (uint32_t i = 0; i < PM_IDS; i++) {
            g_pm.held[k][i] = last; /* (sf113) each pad's own reads let go of what it does not hold */
        }
    }
    o2n_spin_unlock(&g_pm.lock);
    g_pm.opened++;
    O2N_INFO("port menu: open for %lu ms (time %u); the picture read back in %lu ms, its background made in %lu ms, %lu pictures "
             "shown, %lu us each to draw; page %u, preset %u (3: custom)",
             (unsigned long)(armTicksToNs(armGetSystemTick() - t_stop) / 1000000u), g_pm.opened,
             (unsigned long)(armTicksToNs(t_grab - t_stop) / 1000000u), (unsigned long)(armTicksToNs(t_back - t_grab) / 1000000u),
             (unsigned long)pictures, (unsigned long)(pictures ? armTicksToNs(draw_ticks) / 1000u / pictures : 0), page,
             preset_match());
out:
    free(work);
    free(out);
    free(back);
    free(pic);
}

static void menu_main(void *arg)
{
    (void)arg;
    for (;;) {
        while (__atomic_load_n(&g_pm.go, __ATOMIC_ACQUIRE) != 1u) {
            const uint32_t now = __atomic_load_n(&g_pm.go, __ATOMIC_ACQUIRE);
            if (now != 1u) {
                svcWaitForAddress(&g_pm.go, ArbitrationType_WaitIfEqual, (s32)now, -1);
            }
        }
        run(g_pm.q, g_pm.w, g_pm.idx);
        __atomic_store_n(&g_pm.go, 2u, __ATOMIC_RELEASE);
    }
}

/* Boot, on the launcher's thread. */
bool o2n_pm_hint(void)
{
    return g_new_player && g_pm.on;
}

void o2n_pm_setup(bool on, const char *dir)
{
    if (!on) {
        return;
    }
    load(dir);
    Result rc = 0;
    if (g_pm.read[0]) {
        /* Just above the game's threads, which stand still while it works. */
        rc = threadCreate(&g_pm_thread, menu_main, NULL, NULL, 0x8000, 0x2B, -2);
        if (R_SUCCEEDED(rc)) {
            rc = threadStart(&g_pm_thread);
        }
    }
    g_pm.on = g_pm.read[0] != NULL && R_SUCCEEDED(rc);
    O2N_INFO("port menu: %s (0x%x)", g_pm.on ? "+ and - together open it" : "off: the handheld's pad read is not hooked, or no thread", rc);
}

/* Game thread: the engine's clocks, moved on by the stop: the next frame's step is measured from the moment before it. */
static void clocks_on(uint64_t ticks)
{
    const uint64_t a = main_at(AT_LAST_REAL, 8), c = main_at(AT_CURRENT, 8);
    if (!a || !c) {
        return;
    }
    volatile double *lr = (volatile double *)(uintptr_t)a, *cu = (volatile double *)(uintptr_t)c;
    const double stopped = (double)armTicksToNs(ticks) * 1e-9, d = *lr - *cu;
    if (*lr > 0.0 && d < 1.0 && d > -1.0) {
        *lr += stopped;
        *cu += stopped;
        return;
    }
    static bool told;
    if (!told) {
        told = true;
        O2N_ERR("port menu: the engine's clocks are not where they should be (%ld and %ld ms); the next step is long",
                (long)(*lr * 1000.0), (long)(*cu * 1000.0));
    }
}

/* Game thread (the one that presents). */
void o2n_pm_after_present(uint32_t qslot, uint32_t wslot, uint32_t idx)
{
    static uint32_t n;
    if (g_sgt.mode) {
        sgt_tick(); /* (sf124) the sun gate, with the menu or without it */
    }
    if (!g_pm.on) {
        return;
    }
    n++;
    if (n >= 120u && n % 64u == 56u) { /* from the 120th present on: the engine's start is over */
        apply_all();
    }
    if (n >= 240u) {
        res_still(); /* (sf248) */
        budget_set(); /* (sf280) */
        targets_keep(); /* (sf271) */
    }
    if (!__atomic_load_n(&g_pm.want, __ATOMIC_ACQUIRE)) {
        return;
    }
    if (n > 120u) {
        o2n_spin_lock(&g_pm.lock);
        g_pm.open = 1;
        o2n_spin_unlock(&g_pm.lock);
        const uint64_t t0 = armGetSystemTick();
        int32_t x, y;
        __atomic_store_n(&g_pm.in_buttons, pads(&x, &y), __ATOMIC_RELEASE);
        g_pm.q = qslot;
        g_pm.w = wslot;
        g_pm.idx = idx;
        __atomic_store_n(&g_pm.go, 1u, __ATOMIC_RELEASE);
        svcSignalToAddress(&g_pm.go, SignalType_Signal, 0, 1);
        while (__atomic_load_n(&g_pm.go, __ATOMIC_ACQUIRE) != 2u) {
            const uint64_t b = pads(&x, &y);
            __atomic_store_n(&g_pm.in_x, x, __ATOMIC_RELAXED);
            __atomic_store_n(&g_pm.in_y, y, __ATOMIC_RELAXED);
            __atomic_store_n(&g_pm.in_buttons, b, __ATOMIC_RELEASE);
            svcSleepThread(8000000);
        }
        clocks_on(armGetSystemTick() - t0);
    }
    o2n_spin_lock(&g_pm.lock);
    g_pm.open = 0;
    __atomic_store_n(&g_pm.want, 0u, __ATOMIC_RELEASE);
    o2n_spin_unlock(&g_pm.lock);
}
