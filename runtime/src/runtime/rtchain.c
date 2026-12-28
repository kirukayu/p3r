/* P3R fork, rt_chain. See o2n/rtchain.h. The engine's threads: no libc, no file, no log, no thread storage here. */

#include <switch.h>

#include "o2n/hook.h"
#include "o2n/menuhold.h"
#include "o2n/rtchain.h"
#include "o2n/util.h"

volatile uint32_t g_o2n_rtc_on;
volatile uint32_t g_o2n_rtc_n[O2N_RTC_N];

/* main.elf's offsets of the engine's data */
#define D_LIST 0x85D9860u         /* TSet<FMaterialRenderProxy*> DeferredUniformExpressionCacheRequests: +8 entries, +0x34 free ones */
#define D_LEVEL_AT 0x78AF320u     /* where the address of GMaxRHIFeatureLevel stands */
#define D_LEVELS 0x85D8570u       /* further active feature levels, a mask */
#define D_LIST_IMM 0x8499F18u     /* the immediate command list: +0x14 commands in it */
#define D_EXEC_AT 0x78AE988u      /* where the address of the command list executor stands */
#define D_RHI_THREAD 0x849BC28u   /* a byte: the RHI has its own thread */
#define D_EV_DISPATCH 0x84A8DD0u  /* RenderThreadSublistDispatchTask */
#define D_EV_RHI 0x84A8DC0u       /* RHIThreadTask */
#define D_TASKS 0x84A9770u        /* outstanding tasks */
#define D_FLUSH_ON 0x78DA6B4u     /* r.DoPrepareDistanceFieldSceneAfterRHIFlush */

typedef struct Proxy {
    void *const *vt;
    uint8_t pad[0x7C];
    uint8_t flags; /* 0x84 */
} Proxy;

typedef struct { /* FMaterialRenderContext */
    const Proxy *proxy;
    const void *material;
    uint8_t selection;
} Context;

static struct {
    uint64_t base;
    void (*request)(Proxy *p, uint32_t again);                                 /* 0x38000b4 */
    void (*work_off)(void *task, void *list, uint64_t thread);                 /* 0x2ae4ec0 */
    void (*scene)(uint8_t *renderer, uint8_t *cmds);                           /* 0x26b0380 */
    uint32_t (*take_off)(void *list, Proxy *p);                                /* 0x3800580 */
    void (*evaluate)(Proxy *p, void *cache, const Context *c, void *cmds);     /* 0x37ff860 */
    void (*execute)(void *executor, void *cmds);                               /* 0x1f82fcc */
    void (*wait_dispatch)(void *cmds);                                         /* 0x1f85800 */
    void (*wait_rhi)(void *cmds);                                              /* 0x1f85d40 */
    void (*wait_tasks)(void *cmds, uint32_t complete);                         /* 0x1f85540 */
    void (*flush_pipelines)(void);                                             /* 0x1f75de0 */
    void (*delete_pending)(uint32_t all);                                      /* 0x1f79220 */
} g;

/* All of this is the render thread's (or the game thread's while there is no render thread; never both). */
#define SLOTS 512u
typedef struct {
    const Proxy *p;
    uint32_t frame;
    uint8_t now, before, before2, early;
} Seen;
static Seen g_seen[SLOTS];
static uint32_t g_frame = 2;
static bool g_flushed, g_in_scene, g_any; /* g_any: a parameter came since the list was worked off last */

uint64_t g_o2n_rtc_back[3]; /* 0x1f85800; behind its call; behind the flush */

static inline void count(uint32_t k, uint32_t by)
{
    g_o2n_rtc_n[k] += by;
}

static inline uint8_t *at_(uint32_t off)
{
    return (uint8_t *)(uintptr_t)(g.base + off);
}

/* Whether the task graph event whose reference stands at off is still open. */
static inline bool open_event(uint32_t off)
{
    const uint8_t *e = *(uint8_t *const *)at_(off);
    return e && !(__atomic_load_n((const uint64_t *)(e + 0x10), __ATOMIC_ACQUIRE) >> 26 & 1u);
}

/* What the engine does behind InitViews (0x26b06f4 to 0x26b0730), with the same functions. */
static void rtc_flush(void *cmds)
{
    if (*(uint32_t *)((uint8_t *)cmds + 0x14)) {
        g.execute(*(void **)at_(D_EXEC_AT), cmds);
    }
    g.wait_dispatch(cmds);
    g.wait_rhi(cmds);
    g.wait_tasks(cmds, 1);
    g.flush_pipelines();
    g.delete_pending(0);
}

static Seen *rtc_seen(const Proxy *p)
{
    const uint64_t k = (uint64_t)(uintptr_t)p >> 4;
    uint32_t h = (uint32_t)(k ^ k >> 9 ^ k >> 18) & (SLOTS - 1u);
    Seen *old = 0;
    for (uint32_t i = 0; i < 8u; i++, h = (h + 1u) & (SLOTS - 1u)) {
        Seen *s = &g_seen[h];
        if (s->p == p) {
            return s;
        }
        if (!old && s->frame + 1u < g_frame) { /* not in this frame, not in the last one */
            old = s;
        }
    }
    if (old) {
        *old = (Seen){.p = p};
    }
    return old;
}

/* Where the four render commands that set one parameter of a material instance go on behind that (they end it with a jump to the request, so this is what the
   request returns to): scalar, vector, texture, font. Whoever else asks (materials being made, changed or loaded) is served as ever. */
static inline bool from_command(uint64_t back)
{
    const uint64_t k = back - g.base;
    return k == 0x3811578u || k == 0x3810F58u || k == 0x3811B98u || k == 0x38121B8u;
}

static void request_in(Proxy *p, uint32_t again)
{
    const uint64_t back = (uint64_t)(uintptr_t)__builtin_return_address(0);
    g.request(p, again);
    const uint32_t on = g_o2n_rtc_on;
    if (!(on & 3u) || g_in_scene || !from_command(back)) {
        return;
    }
    if ((on & 2u) && !g_flushed && *at_(D_RHI_THREAD) && !*(uint32_t *)at_(D_LIST_IMM + 0x14u) && !*(uint32_t *)at_(D_TASKS) &&
        !open_event(D_EV_DISPATCH) && !open_event(D_EV_RHI) && *(uint32_t *)at_(D_FLUSH_ON)) {
        rtc_flush(at_(D_LIST_IMM));
        g_flushed = true;
        count(O2N_RTC_FL_EARLY, 1);
    }
    count(O2N_RTC_REQUESTS, 1);
    g_any = true;
    if (!(on & 1u)) {
        return;
    }
    Seen *s = rtc_seen(p);
    if (!s) {
        return;
    }
    if (s->frame != g_frame) {
        const bool last = s->frame + 1u == g_frame;
        s->before2 = last ? s->before : 0;
        s->before = last ? s->now : 0;
        s->now = 0;
        s->early = 0;
        s->frame = g_frame;
    }
    if (s->now < 255u) {
        s->now++;
    }
    if (s->early) {
        count(O2N_RTC_AGAIN, 1);
        s->early = 0;
    }
    if (s->now != s->before || s->now != s->before2 || s->now == 255u) {
        return;
    }
    const uint32_t level = **(uint32_t *const *)at_(D_LEVEL_AT);
    if (level > 3u || (1u << level | *(uint32_t *)at_(D_LEVELS)) != 1u << level) {
        return; /* more than one feature level: the engine's own loop */
    }
    const void *mat = ((const void *(*)(Proxy *, uint32_t))p->vt[0x48 / 8])(p, level);
    if (!mat || !*(void *const *)((const uint8_t *)mat + 0x20)) {
        return; /* no shaders yet: stays on the list */
    }
    if (g.take_off(at_(D_LIST), p) & 1u) {
        const Context c = {.proxy = p, .material = mat, .selection = 0};
        g.evaluate(p, (uint8_t *)p + 0x10, &c, 0);
        s->early = 1;
        count(O2N_RTC_EARLY, 1);
    }
}

static void work_off_in(void *task, void *list, uint64_t thread)
{
    const uint8_t *l = at_(D_LIST);
    count(O2N_RTC_LATE, *(const uint32_t *)(l + 8) - *(const uint32_t *)(l + 0x34));
    count(O2N_RTC_FRAMES, 1);
    if (g_any) { /* a second family of views in the same frame (a capture, a portrait) is not another frame: no parameter came for it */
        g_any = false;
        g_frame++;
    }
    g.work_off(task, list, thread);
}

static void scene_in(uint8_t *renderer, uint8_t *cmds)
{
    static bool flushed; /* (sf528) since the last main view: another renderer has flushed the RHI thread behind its InitViews, as the engine does */
    const uint64_t back = (uint64_t)(uintptr_t)__builtin_return_address(0) - g.base;
    const bool held = o2n_mh_scene(renderer, back);
    if ((g_o2n_rtc_on & 2u) && !renderer[0x75] && *(uint32_t *)at_(D_FLUSH_ON)) {
        if (!g_flushed) {
            const uint64_t t0 = armGetSystemTick();
            rtc_flush(cmds);
            count(O2N_RTC_FL_SCENE, 1);
            count(O2N_RTC_FL_TICKS, (uint32_t)(armGetSystemTick() - t0));
        }
        g_flushed = false;
    }
    if (held && !flushed && !(g_o2n_rtc_on & 2u)) { /* what UGameViewportClient::Draw asks for when it renders no world: the resources nobody holds any more have to go once a frame */
        rtc_flush(cmds);
        g_o2n_mh_n[O2N_MHN_FLUSHES]++;
    }
    flushed = back != 0x2AE5988u && (flushed || (!renderer[0x75] && *(uint32_t *)at_(D_FLUSH_ON))); /* behind RenderViewFamily_RenderThread's call: the main view ends the frame */
    const bool outer = g_in_scene;
    g_in_scene = true;
    g.scene(renderer, cmds);
    g_in_scene = outer;
}

/* Jumped to from 0x26b0710 in 0x26b0380 (bl 0x1f85800, x0 the command list), behind the engine's hand-over of what InitViews recorded. Every register that a
   call may change is free there; with bit 1 on, on behind the flush (0x26b0734), else the call is made here and the engine goes on behind it. */
extern const char o2n_rtc_stub_flush[];
__asm__(".text\n.balign 16\n"
        ".global o2n_rtc_stub_flush\n.hidden o2n_rtc_stub_flush\n.type o2n_rtc_stub_flush, %function\no2n_rtc_stub_flush:\n"
        "    adrp x16, g_o2n_rtc_on\n"
        "    ldr w16, [x16, #:lo12:g_o2n_rtc_on]\n"
        "    adrp x17, g_o2n_rtc_back\n"
        "    add x17, x17, #:lo12:g_o2n_rtc_back\n"
        "    tbnz w16, #1, 1f\n"
        "    ldr x16, [x17]\n"
        "    blr x16\n"
        "    adrp x17, g_o2n_rtc_back\n"
        "    add x17, x17, #:lo12:g_o2n_rtc_back\n"
        "    ldr x16, [x17, #8]\n"
        "    br x16\n"
        "1:  ldr x16, [x17, #16]\n"
        "    br x16\n");

static const struct {
    uint32_t at, word;
} k_place[4] = {
    {0x38000B4, 0xD503237F}, /* FMaterialRenderProxy::CacheUniformExpressions */
    {0x2AE4EC0, 0xD503237F}, /* the task of BeginRenderingViewFamily that works the list off */
    {0x26B0380, 0xD503237F}, /* FDeferredShadingSceneRenderer::Render */
    {0x26B0710, 0x97E3543C}, /* bl 0x1f85800 */
};

uint64_t o2n_rtc_reserve_words(void)
{
    return 4u * (o2n_hook_reserve_words(1) + O2N_WRAP_FAR_WORDS);
}

bool o2n_rtc_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz)
{
    for (uint32_t k = 0; k < 4u; k++) {
        const uint64_t off = k_place[k].at + O2N_RTC_DELTA;
        const uint32_t have = off + 4u <= text_size ? o2n_rd32(img + off) : 0;
        if (have != k_place[k].word) {
            o2n_snprintf(err, errsz, "0x%08x at +0x%lx, not 0x%08x", have, (unsigned long)off, k_place[k].word);
            return false;
        }
    }
    if (t->patch_used + o2n_rtc_reserve_words() > t->patch_cap) {
        o2n_snprintf(err, errsz, "patch area full");
        return false;
    }
    const uint64_t b = g.base = at + O2N_RTC_DELTA;
    g.take_off = (uint32_t (*)(void *, Proxy *))(uintptr_t)(b + 0x3800580u);
    g.evaluate = (void (*)(Proxy *, void *, const Context *, void *))(uintptr_t)(b + 0x37FF860u);
    g.execute = (void (*)(void *, void *))(uintptr_t)(b + 0x1F82FCCu);
    g.wait_dispatch = (void (*)(void *))(uintptr_t)(b + 0x1F85800u);
    g.wait_rhi = (void (*)(void *))(uintptr_t)(b + 0x1F85D40u);
    g.wait_tasks = (void (*)(void *, uint32_t))(uintptr_t)(b + 0x1F85540u);
    g.flush_pipelines = (void (*)(void))(uintptr_t)(b + 0x1F75DE0u);
    g.delete_pending = (void (*)(uint32_t))(uintptr_t)(b + 0x1F79220u);
    g_o2n_rtc_back[0] = b + 0x1F85800u;
    g_o2n_rtc_back[1] = b + 0x26B0714u;
    g_o2n_rtc_back[2] = b + 0x26B0734u;
    g_o2n_rtc_on = on;
    const uint64_t to[3] = {(uint64_t)(uintptr_t)request_in, (uint64_t)(uintptr_t)work_off_in, (uint64_t)(uintptr_t)scene_in};
    for (uint32_t k = 0; k < 4u; k++) {
        const uint64_t off = k_place[k].at + O2N_RTC_DELTA;
        uint64_t own = 0;
        if (k == 3u ? !o2n_hook_install_at(img, text_size, at, t, off, 0, (uint64_t)(uintptr_t)o2n_rtc_stub_flush, err, errsz)
                    : !o2n_hook_install_wrap_at(img, text_size, at, t, off, to[k], &own, err, errsz)) {
            g_o2n_rtc_on = 0; /* a branch out of range. What is hooked already has its original and only forwards: the game may start */
            return false;
        }
        if (k == 0) {
            g.request = (void (*)(Proxy *, uint32_t))(uintptr_t)own;
        } else if (k == 1u) {
            g.work_off = (void (*)(void *, void *, uint64_t))(uintptr_t)own;
        } else if (k == 2u) {
            g.scene = (void (*)(uint8_t *, uint8_t *))(uintptr_t)own;
        }
    }
    return true;
}
