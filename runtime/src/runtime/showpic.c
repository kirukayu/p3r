/*
 * P3R fork (sf197), pictures: one a refresh (o2n/showpic.h).
 */

#include <switch.h>

#include <string.h>

#include "o2n/log.h"
#include "o2n/pacing.h"
#include "o2n/showpic.h"

#define US(t) ((int64_t)(t) * 5ll / 96ll)
#define TICKS(us) ((int64_t)(us) * 96ll / 5ll)

#define PICS 32u /* a power of two, more than a window has images */
typedef struct {
    NWindow *w;
    DkFence done;
    BqRect crop;
    uint32_t scaling, transform, sticky;
    int32_t img;
    uint32_t cover, frame;
    uint64_t x;
    bool more; /* (sf275) */
} Pic;

static struct {
    Mutex lock; /* the pictures that wait, and the call to the system */
    Pic p[PICS];
    uint32_t head, tail;
    /* The picture handed over last (the refreshes' thread alone): the refresh it came onto the screen at, how many it stays for. */
    uint64_t at, x;
    uint32_t cover;
    bool any, more;
    uint64_t stepped; /* the refresh this thread has looked ahead of */
} g;

/* The thread looks soon after the refresh before: a picture that is done goes then, so that waking a few ms late does no harm. */
volatile uint32_t g_o2n_show_us[2] = {13000, 1800}, g_o2n_show_iv = 1; /* the call takes 0.1 to 0.3 ms, now and then 1 */
volatile uint32_t g_o2n_show_n[SHOWN_COUNT];
volatile uint32_t g_o2n_show_t[3][8], g_o2n_show_core = 3, g_o2n_show_prio;
volatile uint32_t g_o2n_show_log[O2N_SHOW_RING][4], g_o2n_show_log_n;
static uint32_t g_call_us; /* the last call to the system */

/* (sf438) Images to draw into, taken from the system ahead of time by this thread. The service thread took one for each picture, 0.4 ms in the system each, in the middle of a frame's way to the screen. Under g.lock. */
#define TAKES 2u
static struct {
    NWindow *w;
    s32 slot;
    NvMultiFence fence; /* the display is done with it then */
} g_tk[TAKES];
static uint32_t g_tk_head, g_tk_tail, g_tk_gone; /* gone: windows that have been closed */
volatile uint32_t g_o2n_show_take = 1u;  /* a test's switch */
volatile uint32_t g_o2n_show_taken[4];   /* taken ahead; handed on; none there when one was wanted; none to be had */

uint32_t g_o2n_show_images; /* (sf466) how many images the window has; 0: not known yet */

/* Has every image been out once? Its first time is libnx's (nwindowDequeueBuffer asks for its buffer then). */
static bool all_known(NWindow *w)
{
    mutexLock(&w->mutex);
    const uint32_t n = (uint32_t)__builtin_popcountll(w->slots_requested);
    mutexUnlock(&w->mutex);
    return g_o2n_show_images && n >= g_o2n_show_images;
}

static void take_ahead(NWindow *w, uint32_t gone)
{
    s32 slot = -1;
    if (!all_known(w)) {
        return;
    }
    NvMultiFence f;
    memset(&f, 0, sizeof(f));
    if (R_FAILED(bqDequeueBuffer(&w->bq, true, w->width, w->height, (s32)w->format, w->usage, &slot, &f)) || slot < 0) {
        g_o2n_show_taken[3]++;
        return;
    }
    mutexLock(&w->mutex);
    const bool known = slot < 64 && (w->slots_requested >> slot & 1u) != 0;
    mutexUnlock(&w->mutex);
    mutexLock(&g.lock);
    const bool room = known && gone == g_tk_gone && g_tk_head - g_tk_tail < TAKES; /* (gone: the window was closed meanwhile) */
    if (room) {
        g_tk[g_tk_head % TAKES].w = w;
        g_tk[g_tk_head % TAKES].slot = slot;
        g_tk[g_tk_head % TAKES].fence = f;
        g_tk_head++;
        g_o2n_show_taken[0]++;
    }
    mutexUnlock(&g.lock);
    if (!room) { /* an image's first time is libnx's (nwindowDequeueBuffer asks for its buffer then) */
        bqCancelBuffer(&w->bq, slot, &f);
    }
}

bool o2n_show_taken(struct NWindow *w, int32_t *img, DkFence *f)
{
    bool got = false;
    mutexLock(&g.lock);
    if (g_tk_head != g_tk_tail && g_tk[g_tk_tail % TAKES].w == w) {
        const uint32_t type = 2u; /* deko3d's dk_fence.h: a fence of the system's own, which lies behind the kind */
        *img = g_tk[g_tk_tail % TAKES].slot;
        memset(f, 0, sizeof(*f));
        memcpy(f, &type, sizeof(type));
        memcpy((uint8_t *)f + 4, &g_tk[g_tk_tail % TAKES].fence, sizeof(NvMultiFence));
        g_tk_tail++;
        got = true;
    }
    g_o2n_show_taken[got ? 1 : 2]++;
    mutexUnlock(&g.lock);
    return got;
}
_Static_assert(sizeof(NvMultiFence) + 4u <= sizeof(DkFence), "the system's fence in deko3d's");

bool o2n_show_image(NWindow *w, int32_t *img, DkFence *f)
{
    if (!all_known(w)) {
        return false;
    }
    for (;;) {
        if (o2n_show_taken(w, img, f)) {
            return true;
        }
        s32 slot = -1;
        NvMultiFence m;
        memset(&m, 0, sizeof(m));
        const Result rc = bqDequeueBuffer(&w->bq, true, w->width, w->height, (s32)w->format, w->usage, &slot, &m);
        if (R_SUCCEEDED(rc) && slot >= 0) {
            const uint32_t type = 2u;
            *img = slot;
            memset(f, 0, sizeof(*f));
            memcpy(f, &type, sizeof(type));
            memcpy((uint8_t *)f + 4, &m, sizeof(m));
            return true;
        }
        if (rc != MAKERESULT(Module_LibnxBinder, LibnxBinderError_WouldBlock)) {
            return false; /* libnx's own way tells what is wrong */
        }
        if (eventActive(&w->event)) { /* one comes free; or this file's thread has it already */
            eventWait(&w->event, 2000000ull);
        } else {
            svcSleepThread(500000ll);
        }
    }
}

static void note(uint64_t at, int64_t late, int64_t waited, uint32_t call, uint32_t outcome)
{
    const uint32_t k = g_o2n_show_log_n;
    volatile uint32_t *const l = g_o2n_show_log[k % O2N_SHOW_RING];
    l[0] = (uint32_t)(uint64_t)US(at);
    l[1] = (uint32_t)US(late);
    l[2] = (uint32_t)US(waited);
    l[3] = (call & 0xFFFFFFu) | outcome << 24;
    __atomic_store_n(&g_o2n_show_log_n, k + 1u, __ATOMIC_RELEASE);
}

static void took(uint32_t what, int64_t ticks)
{
    static const uint32_t k_us[7] = {100, 300, 1000, 2000, 4000, 8000, 16000};
    uint32_t i = 0;
    while (i < 7u && ticks > TICKS(k_us[i])) {
        i++;
    }
    g_o2n_show_t[what][i]++;
}

void o2n_show_place(void)
{
    static uint32_t core = 3, prio;
    const uint32_t c = g_o2n_show_core, p = g_o2n_show_prio;
    if (c != core && c < 3u) {
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, (s32)c, 1u << c);
    }
    if (p != prio && p >= 16u && p < 60u) {
        svcSetThreadPriority(CUR_THREAD_HANDLE, p);
    }
    core = c;
    prio = p;
}

bool o2n_show_on(void)
{
    return o2n_pace_mode() != 0 && o2n_pace_clocked();
}

void o2n_show_put(struct NWindow *w, int32_t img, uint32_t cover, uint32_t frame, uint64_t x, const DkFence *done)
{
    mutexLock(&g.lock);
    if (g.head - g.tail < PICS) {
        Pic *p = &g.p[g.head % PICS];
        *p = (Pic){.w = w, .done = *done, .crop = w->crop, .scaling = w->scaling_mode, .transform = w->transform, .sticky = w->sticky_transform,
                   .img = img, .cover = (cover & 0xFFu) ? cover & 0xFFu : 1u, .frame = frame, .x = x, .more = (cover & O2N_SHOW_MORE) != 0u};
        g.head++;
        const uint32_t n = g.head - g.tail;
        g_o2n_show_n[SHOWN_DEEP] = n > g_o2n_show_n[SHOWN_DEEP] ? n : g_o2n_show_n[SHOWN_DEEP];
    }
    mutexUnlock(&g.lock);
}

void o2n_show_seen(uint32_t *pictures, uint64_t *refresh)
{
    mutexLock(&g.lock);
    *pictures = g_o2n_show_n[SHOWN_N];
    *refresh = g.any ? g.at : 0u;
    mutexUnlock(&g.lock);
}

void o2n_show_drain(void)
{
    mutexLock(&g.lock);
    g.tail = g.head;
    g_tk_gone++;
    g_o2n_show_images = 0; /* (sf466) the next window tells */
    for (; g_tk_tail != g_tk_head; g_tk_tail++) { /* (sf438) back to the system */
        bqCancelBuffer(&g_tk[g_tk_tail % TAKES].w->bq, g_tk[g_tk_tail % TAKES].slot, &g_tk[g_tk_tail % TAKES].fence);
    }
    mutexUnlock(&g.lock);
}

uint64_t o2n_show_wait(void)
{
    uint64_t v;
    int64_t at;
    if (!o2n_pace_next(g.stepped, &v, &at)) {
        return 100000000ull;
    }
    const int64_t left = at - TICKS(g_o2n_show_us[0]) - (int64_t)armGetSystemTick();
    return left > 0 ? armTicksToNs((uint64_t)left) : 0u;
}

/* The picture at the front of the queue to the system. Lock held. */
static void hand_over(uint64_t r)
{
    const Pic *p = &g.p[g.tail % PICS];
    BqBufferInput in;
    BqBufferOutput out;
    memset(&in, 0, sizeof(in));
    in.crop = p->crop;
    in.scalingMode = (s32)p->scaling;
    in.transform = p->transform;
    in.stickyTransform = p->sticky;
    in.swapInterval = g_o2n_show_iv;
    /* deko3d's own fence (its dk_fence.h, a fence the GPU signals): the system's fence at 32 */
    uint32_t type;
    memcpy(&type, &p->done, sizeof(type));
    if (type == 1u) {
        in.fence.num_fences = 1;
        memcpy(&in.fence.fences[0], (const uint8_t *)&p->done + 32, sizeof(in.fence.fences[0]));
    }
    const int64_t t0 = (int64_t)armGetSystemTick();
    const Result rc = bqQueueBuffer(&p->w->bq, p->img, &in, &out);
    const int64_t call = (int64_t)armGetSystemTick() - t0;
    took(2, call);
    g_call_us = (uint32_t)US(call);
    if (R_FAILED(rc)) {
        g_o2n_show_n[SHOWN_REFUSED]++;
        g_o2n_show_n[SHOWN_RC] = rc;
    } else {
        g_o2n_show_n[SHOWN_N]++;
    }
    g.at = r;
    g.x = p->x;
    g.more = p->more;
    g.cover = p->cover;
    g.any = true;
    g.tail++;
    o2n_pace_handed(r, p->cover, p->x);
}

/* (sf275) The refresh picture p is due at: as far after the last one as their counts lie apart, or when that one has had its refreshes. Lock held. */
static uint64_t due_of(const Pic *p)
{
    return !g.any ? 0u : p && p->x && g.x && p->x > g.x && p->x - g.x <= 8u ? g.at + (p->x - g.x) : g.at + g.cover;
}

/* A little before refresh v: the picture that is due then goes to the system, if it is done in time. */
void o2n_show_step(void)
{
    uint64_t v;
    int64_t at;
    if (!o2n_pace_next(g.stepped, &v, &at)) {
        return;
    }
    if (g.stepped && v > g.stepped + 1u) {
        g_o2n_show_n[SHOWN_SLEPT] += (uint32_t)(v - g.stepped - 1u);
    }
    const bool slept = g.stepped && v > g.stepped + 1u;
    g.stepped = v;
    const int64_t woke = (int64_t)armGetSystemTick(), wake_late = woke - (at - TICKS(g_o2n_show_us[0]));
    took(0, wake_late);
    mutexLock(&g.lock);
    uint64_t due = due_of(g.head != g.tail ? &g.p[g.tail % PICS] : NULL);
    mutexUnlock(&g.lock);
    if (due > v) {
        return; /* the one on the screen stays */
    }
    const int64_t last = at - TICKS(g_o2n_show_us[1]);
    bool here = false, done = false;
    DkFence f;
    for (;;) { /* the picture, then the GPU's end of it, as long as there is time */
        mutexLock(&g.lock);
        here = g.head != g.tail;
        if (here) {
            f = g.p[g.tail % PICS].done;
            due = due_of(&g.p[g.tail % PICS]);
        }
        mutexUnlock(&g.lock);
        if (here && due > v) {
            return; /* it came meanwhile, for a later refresh */
        }
        const int64_t left = last - (int64_t)armGetSystemTick();
        if (here) {
            const int64_t t0 = (int64_t)armGetSystemTick();
            done = dkFenceWait(&f, left > 0 ? (int64_t)armTicksToNs((uint64_t)left) : 0) == DkResult_Success;
            took(1, (int64_t)armGetSystemTick() - t0);
            break;
        }
        if (left <= TICKS(300)) {
            break;
        }
        svcSleepThread(200000);
    }
    if (!done && !here && g.more && v < g.at + 4u) {
        return; /* (sf275) no picture was made for this refresh: the last one stays, and the next has its own */
    }
    if (!done) {
        g_o2n_show_n[here ? SHOWN_LATE : SHOWN_DRY] += g.any;
        note((uint64_t)woke, wake_late, (int64_t)armGetSystemTick() - woke, 0, here ? 2u : 3u);
        o2n_pace_slip(v + 1u);
        return;
    }
    NWindow *from = NULL; /* (sf438) the window that has just given one away */
    uint32_t gone = 0;
    mutexLock(&g.lock);
    if (g.head != g.tail) { /* the window may have gone meanwhile */
        const Pic *p = &g.p[g.tail % PICS];
        from = g_o2n_show_take && g_tk_head - g_tk_tail < TAKES ? p->w : NULL;
        gone = g_tk_gone;
        if (g.any && v > due) {
            o2n_pace_held((uint32_t)(v - due), p->x, p->frame);
        }
        const int64_t waited = (int64_t)armGetSystemTick() - woke;
        hand_over(v);
        note((uint64_t)woke, wake_late, waited, g_call_us, slept ? 4u : 1u);
    }
    mutexUnlock(&g.lock);
    if (from) {
        take_ahead(from, gone);
    }
}
