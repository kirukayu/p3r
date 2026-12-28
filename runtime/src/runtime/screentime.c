/*
 * P3R fork (sf192), screen_times: when pictures really come onto the screen (o2n/screentime.h, notes/pacing).
 */

#include <switch.h>

#include <deko3d.h>
#include <string.h>

#include "nvn_priv.h"
#include "o2n/log.h"
#include "o2n/pacing.h"
#include "o2n/screentime.h"
#include "o2n/showpic.h"

ViDisplay *o2n_default_display(void); /* defaultwin.c */

/* The window's transaction for its history (the system's IGraphicBufferProducer; 9 is QUERY, bqQuery). */
#define BQ_HISTORY 17u
#define HIST_N 8

volatile uint32_t g_o2n_st_vsync[O2N_ST_RING], g_o2n_st_vsync_n;
volatile O2nStShow g_o2n_st_show[O2N_ST_RING];
volatile uint32_t g_o2n_st_show_n;
volatile O2nStFrame g_o2n_st_frame[O2N_ST_RING];
volatile uint32_t g_o2n_st_book[4]; /* (sf249) the system asked for its book: how often, the longest wait (us), waits over 8 ms, when the last of those began */
volatile uint32_t g_o2n_st_frame_n;
/* The first answers as they came, for the PC: result, words read, the words. */
volatile uint32_t g_o2n_st_raw[4][72], g_o2n_st_raw_n, g_o2n_st_err[4];

static uint32_t g_mode;
static NWindow *g_win; /* the window the pictures go to, set with the first frame */
static Thread g_vs_thread, g_done_thread;
static bool g_up;

#define DONE_N 16u
static struct {
    Mutex lock;
    CondVar work;
    DkFence f[DONE_N];
    uint32_t at[DONE_N]; /* its entry in g_o2n_st_frame */
    uint32_t no[DONE_N]; /* and its number for pacing.c */
    uint32_t head, tail;
} g_done;

void o2n_st_set(uint32_t mode)
{
    g_mode = mode;
}

uint32_t o2n_st_mode(void)
{
    return g_mode;
}

static uint32_t us32(uint64_t tick)
{
    return (uint32_t)(armTicksToNs(tick) / 1000u);
}

/* The system's book of the last pictures; the ones not seen yet go into the ring, the oldest first. */
static void history(NWindow *w)
{
    Parcel in, out;
    parcelCreate(&in);
    parcelCreate(&out);
    parcelWriteInterfaceToken(&in, "android.gui.IGraphicBufferProducer");
    parcelWriteInt32(&in, HIST_N);
    const uint64_t t0 = armGetSystemTick();
    const Result rc = parcelTransact(&w->bq, BQ_HISTORY, &in, &out);
    const uint32_t took = us32(armGetSystemTick() - t0);
    g_o2n_st_book[0]++;
    g_o2n_st_book[1] = took > g_o2n_st_book[1] ? took : g_o2n_st_book[1];
    g_o2n_st_book[2] += took > 8000u;
    g_o2n_st_book[3] = took > 8000u ? us32(t0) : g_o2n_st_book[3];
    if (R_FAILED(rc)) {
        g_o2n_st_err[0]++;
        g_o2n_st_err[1] = rc;
        return;
    }
    uint32_t v[72];
    uint32_t n = 0;
    while (n < 72u && out.pos + 4u <= out.payload_size) {
        v[n++] = parcelReadUInt32(&out);
    }
    const uint32_t raw = g_o2n_st_raw_n;
    if (raw < 4u && n > 8u) {
        g_o2n_st_raw[raw][0] = rc;
        g_o2n_st_raw[raw][1] = n;
        for (uint32_t i = 0; i < n && i < 70u; i++) {
            g_o2n_st_raw[raw][2u + i] = v[i];
        }
        g_o2n_st_raw_n = raw + 1u;
    }
    /* status, count, then count times seven words: frame number, handed over, shown (ns), state */
    const uint32_t k = n >= 2u ? v[1] : 0u;
    if (n < 2u || v[0] || !k || k > HIST_N || n < 2u + k * 7u) {
        g_o2n_st_err[2]++;
        return;
    }
    static uint64_t last;       /* the newest number seen as shown */
    uint64_t newest = last;
    for (uint32_t i = k; i-- > 0;) { /* the newest comes first */
        const uint32_t *e = v + 2u + i * 7u;
        const uint64_t no = (uint64_t)e[1] << 32 | e[0], q = (uint64_t)e[3] << 32 | e[2], s = (uint64_t)e[5] << 32 | e[4];
        if (no <= last || !s) {
            continue; /* known, or not on the screen yet */
        }
        const uint32_t at = g_o2n_st_show_n;
        const O2nStShow r = {(uint32_t)no, (uint32_t)(q / 1000u), (uint32_t)(s / 1000u), e[6]};
        memcpy((void *)(uintptr_t)&g_o2n_st_show[at % O2N_ST_RING], &r, sizeof(r));
        __atomic_store_n(&g_o2n_st_show_n, at + 1u, __ATOMIC_RELEASE);
        newest = no > newest ? no : newest;
    }
    last = newest;
}

static void vsync_main(void *arg)
{
    (void)arg;
    ViDisplay *d = o2n_default_display(); /* open already (defaultwin.c) */
    Event ev;
    const Result rc = d ? viGetDisplayVsyncEvent(d, &ev) : MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    if (R_FAILED(rc)) {
        g_o2n_st_err[3] = rc;
        O2N_ERR("NVN: screen_times: no vsync event (0x%x)", rc);
        return;
    }
    for (uint32_t k = 0;;) {
        /* (sf197) the next refresh, or the moment to look for the next picture, whichever comes first */
        const bool show = o2n_show_on();
        o2n_show_place();
        if (R_FAILED(eventWait(&ev, show ? o2n_show_wait() : 200000000ull))) {
            if (show) {
                o2n_show_step();
            }
            continue;
        }
        k++;
        const uint64_t t = armGetSystemTick();
        o2n_pace_refresh(t); /* (sf194) */
        const uint32_t at = g_o2n_st_vsync_n;
        g_o2n_st_vsync[at % O2N_ST_RING] = us32(t);
        __atomic_store_n(&g_o2n_st_vsync_n, at + 1u, __ATOMIC_RELEASE);
        NWindow *w = __atomic_load_n(&g_win, __ATOMIC_ACQUIRE);
        if (w && g_mode && k % 3u == 0u) {
            history(w);
        }
    }
}

static void done_main(void *arg)
{
    (void)arg;
    for (;;) {
        mutexLock(&g_done.lock);
        while (g_done.head == g_done.tail) {
            condvarWait(&g_done.work, &g_done.lock);
        }
        DkFence f = g_done.f[g_done.tail % DONE_N];
        const uint32_t at = g_done.at[g_done.tail % DONE_N], no = g_done.no[g_done.tail % DONE_N];
        mutexUnlock(&g_done.lock);
        const DkResult r = dkFenceWait(&f, 1000000000ll);
        const uint64_t t = armGetSystemTick();
        g_o2n_st_frame[at % O2N_ST_RING].done = r == DkResult_Success ? us32(t) : 0u;
        if (r == DkResult_Success) {
            o2n_pace_done(no, t); /* (sf194) */
        }
        mutexLock(&g_done.lock);
        g_done.tail++;
        mutexUnlock(&g_done.lock);
    }
}

static bool start(void)
{
    if (g_up) {
        return true;
    }
    mutexInit(&g_done.lock);
    condvarInit(&g_done.work);
    /* Above the game's threads (44) and the graphics service thread (26, for milliseconds on end, on any core): a few microseconds a refresh
       each. (sf201: at 30 they woke up to 16 ms late behind it, exp339.) */
    Result rc = threadCreate(&g_vs_thread, vsync_main, NULL, NULL, 0x4000, 20, -2);
    if (R_FAILED(rc)) {
        rc = threadCreate(&g_vs_thread, vsync_main, NULL, NULL, 0x4000, 25, -2);
    }
    Result rc2 = threadCreate(&g_done_thread, done_main, NULL, NULL, 0x2000, 21, -2);
    if (R_FAILED(rc2)) {
        rc2 = threadCreate(&g_done_thread, done_main, NULL, NULL, 0x2000, 25, -2);
    }
    if (R_FAILED(rc) || R_FAILED(threadStart(&g_vs_thread)) || R_FAILED(rc2) || R_FAILED(threadStart(&g_done_thread))) {
        O2N_ERR("NVN: screen_times: no threads; off");
        g_mode = 0;
        return false;
    }
    /* (sf204) not first on the core the game keeps its main thread on */
    svcSetThreadCoreMask(g_vs_thread.handle, 2, 0x7u);
    svcSetThreadCoreMask(g_done_thread.handle, 2, 0x7u);
    g_up = true;
    return true;
}

bool o2n_st_wants(void)
{
    return (g_mode || o2n_pace_mode()) && start();
}

/* A frame's pictures go to the window: done passes when the GPU is through with it. Service thread. */
static uint32_t handed;
void o2n_st_more(uint32_t n)
{
    if (g_up && g_o2n_st_frame_n) {
        volatile uint32_t *const p = &g_o2n_st_frame[(g_o2n_st_frame_n - 1u) % O2N_ST_RING].pictures;
        *p = (*p | 0x200u) + n;
        handed += n;
    }
}

void o2n_st_present(struct NWindow *w, uint32_t present, const float *view, uint32_t pictures, const DkFence *done, uint32_t pace_no)
{
    if (!g_up) {
        return;
    }
    __atomic_store_n(&g_win, w, __ATOMIC_RELEASE);
    const uint32_t at = g_o2n_st_frame_n;
    O2nStFrame f = {.present = present, .called = us32(armGetSystemTick()), .pictures = pictures, .first = handed, .pad = pace_no};
    if (view) { /* View.DeltaTime (143.x) and RealTime (142.w) */
        f.game_us = (uint32_t)(view[0] * 1e6f + 0.5f);
        f.real_us = (uint32_t)(uint64_t)((double)view[1] * 1e6);
    }
    handed += pictures & 0xFFu;
    memcpy((void *)(uintptr_t)&g_o2n_st_frame[at % O2N_ST_RING], &f, sizeof(f));
    __atomic_store_n(&g_o2n_st_frame_n, at + 1u, __ATOMIC_RELEASE);
    mutexLock(&g_done.lock);
    if (g_done.head - g_done.tail < DONE_N) {
        g_done.f[g_done.head % DONE_N] = *done;
        g_done.at[g_done.head % DONE_N] = at;
        g_done.no[g_done.head % DONE_N] = pace_no;
        g_done.head++;
        condvarWakeOne(&g_done.work);
    }
    mutexUnlock(&g_done.lock);
}
