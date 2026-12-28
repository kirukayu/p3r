/*
 * CPU profile (see o2n/cpuprof.h). Runs on a sampler thread of its own.
 *
 * Each visit pauses one game thread at a time only while its registers are copied
 * (svcSetThreadActivity, svcGetThreadContext3, as stall.c's snap_thread does), then resumes it. A thread whose
 * kernel ThreadTickCount did not move since its last visit was not running and is not paused. Samples are kept in
 * an open-addressing table keyed by (thread slot, pc); the file is written after the last visit, so no game thread
 * waits on the SD card.
 *
 * P3R fork: each visit is also kept whole (RAW_CAP of them): its time, the thread's CPU time, the frames presented
 * so far and the thread's call chain (pc, lr, then the return addresses up its frame pointer chain, read while it
 * is paused). workshop/cpu_frames.py splits them by the main thread's CPU time a frame and compares the long frames'
 * callers with the others' (the school's hitches every 0.2 s).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <switch.h>

#include "o2n/boot.h"
#include "o2n/cpuprof.h"
#include "o2n/gate.h"
#include "o2n/gfx.h"
#include "o2n/log.h"
#include "o2n/reclaim.h"

#define PROF_STACK 0x4000
/* Above the game's threads (its main thread runs at 44), so visits keep their pace; below the runtime's own
   service threads. */
#define PROF_PRIO 0x24
#define PROF_CORES 0x7u
#define PROF_SLOTS 65536u /* a power of two; 1.5 MiB while the window lasts */
#define PROF_THREADS O2N_GATE_MAX_THREADS
#define PROF_TOP 6000u
#define RAW_DEPTH 24u  /* pc, lr, then return addresses up the frame pointer chain (8 cut 70 % of the main thread's) */
#define RAW_CAP 72000u /* visits kept whole: 216 bytes each, 14.8 MiB while the window lasts, or less if there is no room (sf246, sf247: 24000 were full after
                          13 s of a battle) */
/* Only threads of this priority or higher (a lower number) are kept whole: P3R's three busiest threads (main, render,
   RHI) run at 44 (exp138). With every running thread kept, RAW_CAP filled in 30 s of a 150 s window. */
#define RAW_PRIO_MAX 44
/* ... and in a window asked for by poke: its worker threads run at 45. */
#define RAW_PRIO_ASKED 45

volatile uint32_t g_o2n_prof_go;

/* P3R fork (sf258): how long the cores 0 to 2 have stood idle, each read on the core itself (the kernel tells it nowhere else). A poke of g_o2n_cores_go
   asks for one look: {system tick, idle ticks} a core, then how many looks there were (tools/hitch/busy.py). */
volatile uint32_t g_o2n_cores_go;
volatile uint64_t g_o2n_cores[7];
/* The processor's clock now, MHz (sf260): 100,000 additions that wait for each other, the quickest of four goes. A clock tool's profile for this game changes every number a run gives. */
volatile uint32_t g_o2n_mhz;
static void mhz_look(void)
{
    u64 best = ~0ull;
    for (uint32_t k = 0; k < 4u; k++) {
        u64 n = 6250, x = 0;
        const u64 t = armGetSystemTick();
        __asm__ volatile("1:\n.rept 16\nadd %0, %0, #1\n.endr\nsubs %1, %1, #1\nb.ne 1b\n" : "+r"(x), "+r"(n) : : "cc");
        const u64 d = armGetSystemTick() - t;
        best = d < best ? d : best;
    }
    g_o2n_mhz = (uint32_t)(1920000ull / (best ? best : 1ull));
}

static void cores_look(void)
{
    s32 own = 0;
    u64 mask = 0;
    if (R_FAILED(svcGetThreadCoreMask(&own, &mask, CUR_THREAD_HANDLE))) {
        return;
    }
    for (uint32_t c = 0; c < 3u; c++) {
        u64 idle = 0;
        if (R_SUCCEEDED(svcSetThreadCoreMask(CUR_THREAD_HANDLE, (s32)c, 1u << c)) &&
            R_SUCCEEDED(svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, c))) {
            g_o2n_cores[2u * c] = armGetSystemTick();
            g_o2n_cores[2u * c + 1u] = idle;
        }
    }
    mhz_look();
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, own, (u32)mask);
    __atomic_store_n(&g_o2n_cores[6], g_o2n_cores[6] + 1u, __ATOMIC_RELEASE);
}

typedef struct {
    uint64_t key; /* pc | (slot + 1) << 48; 0 = empty */
    uint32_t count;
    uint32_t pad;
    uint64_t weight; /* CPU ticks the thread ran before these visits */
} Entry;

typedef struct {
    uint32_t handle;
    uint64_t tid;
    int32_t prio;
    int32_t ideal;
    uint64_t mask;
    uint64_t prev_cpu;
    bool have_prev;
    uint64_t cpu;      /* ticks run inside the window */
    uint32_t samples;  /* visits that paused it */
    uint32_t idle;     /* visits that found it had not run */
    uint32_t failed;   /* pause or context refused */
    uint64_t stk_lo, stk_hi; /* the memory region of its stack pointer, which bounds the chain walk */
} Slot;

/* One visit kept whole (cpu_samples.bin). */
typedef struct {
    uint64_t t;      /* system tick of the visit */
    uint64_t cpu;    /* the thread's kernel ThreadTickCount then */
    uint32_t frames; /* frames presented so far (g_o2n_gfx.frames) */
    uint16_t slot;
    uint16_t depth; /* addr entries used */
    uint64_t addr[RAW_DEPTH];
} RawSample;
_Static_assert(sizeof(RawSample) == 24 + 8 * RAW_DEPTH, "cpu_samples.bin record layout (workshop/cpu_frames.py)");

static Thread g_thread;
static uint32_t g_start_s, g_length_s, g_hz;
static uint32_t g_window; /* windows so far: the files of the second and later ones carry the number */
static int32_t g_raw_prio = RAW_PRIO_MAX;
static Entry *g_tab;
static uint32_t g_used, g_dropped;
static Slot g_slots[PROF_THREADS];
static uint32_t g_nslots;
static uint64_t g_rounds;
static RawSample *g_raw;
static uint32_t g_raw_cap;
static uint32_t g_raw_n, g_raw_lost;

static Slot *slot_for(uint32_t handle)
{
    for (uint32_t i = 0; i < g_nslots; i++) {
        if (g_slots[i].handle == handle) {
            return &g_slots[i];
        }
    }
    if (g_nslots >= PROF_THREADS) {
        return NULL;
    }
    Slot *s = &g_slots[g_nslots++];
    memset(s, 0, sizeof(*s));
    s->handle = handle;
    svcGetThreadId(&s->tid, handle);
    s->prio = -1;
    svcGetThreadPriority(&s->prio, handle);
    s->ideal = -9;
    svcGetThreadCoreMask(&s->ideal, &s->mask, handle);
    return s;
}

static void count(uint32_t slot, uint64_t pc, uint64_t weight)
{
    uint64_t key = (pc & 0xFFFFFFFFFFFFull) | ((uint64_t)(slot + 1) << 48);
    uint64_t h = key * 0x9E3779B97F4A7C15ull;
    uint32_t i = (uint32_t)(h >> 40) & (PROF_SLOTS - 1);
    for (uint32_t probe = 0; probe < 64; probe++, i = (i + 1) & (PROF_SLOTS - 1)) {
        Entry *e = &g_tab[i];
        if (e->key == key) {
            e->count++;
            e->weight += weight;
            return;
        }
        if (e->key == 0) {
            if (g_used >= PROF_SLOTS / 4 * 3) {
                break;
            }
            e->key = key;
            e->count = 1;
            e->weight = weight;
            g_used++;
            return;
        }
    }
    g_dropped++;
}

/* --- P3R fork: Blueprint script functions by samples (note #955) ---------------------------------------
 *
 * UE's script interpreter runs a script function in one of three functions, each of which builds its stack frame
 * object (FFrame) at a fixed offset below its own x29: ProcessEvent (events from native code, ticks; module offset
 * 0x1ba3180 of the original layout, FFrame at x29 - 0xA0), the calls between scripts (0x1ba2020, x29 - 0x98) and
 * local script calls (0x1bde6c0, x29 - 0xD8). In a kept visit's frame pointer chain, a record whose saved LR lies in
 * one of them was made by a function it called, and that record's saved FP is its x29 (a pc inside it: the live
 * x29). The FFrame's first word is its vtable (0x7287a40, original layout) and its function object (UFunction) is at
 * +0x10. Only the paused thread's stack is read here, inside its stack region; the names come at the end of the
 * window, each read checked first. P3R's main only: its a57fix shift is BP_DELTA (workshop/a57fix/main.a57fix.ini); with
 * another main the vtable never matches and nothing is counted. */
#define BP_FUNCS 3u
#define BP_DELTA 0x47b000ull
#define BP_VTABLE 0x7287a40ull
#define BP_POOL 0x7e44180ull
static const uint64_t k_bp_off[BP_FUNCS] = {0x1ba3180ull, 0x1ba2020ull, 0x1bde6c0ull};
static const uint32_t k_bp_size[BP_FUNCS] = {1712u, 808u, 940u};
static const uint32_t k_bp_frame[BP_FUNCS] = {0xA0u, 0x98u, 0xD8u};
static uint64_t g_bp_lo[BP_FUNCS], g_bp_hi[BP_FUNCS], g_bp_vt, g_bp_pool;
#define BP_SLOTS 2048u /* a power of two */
typedef struct {
    uint64_t fn;
    uint32_t n;
    uint32_t pad;
} BpEnt;
static BpEnt *g_bp_in, *g_bp_out; /* innermost script function; outermost ProcessEvent */
static uint32_t g_bp_visits, g_bp_script, g_bp_noroot, g_bp_full;

static void bp_init(void)
{
    for (uint32_t k = 0; k < g_o2n_gate.module_count; k++) {
        const O2nGateModule *m = &g_o2n_gate.modules[k];
        if (strcmp(m->name, "main") == 0) {
            for (uint32_t i = 0; i < BP_FUNCS; i++) {
                g_bp_lo[i] = m->start + BP_DELTA + k_bp_off[i];
                g_bp_hi[i] = g_bp_lo[i] + k_bp_size[i];
            }
            g_bp_vt = m->start + BP_DELTA + BP_VTABLE;
            g_bp_pool = m->start + BP_DELTA + BP_POOL;
        }
    }
    if (g_bp_vt) {
        g_bp_in = calloc(BP_SLOTS, sizeof(BpEnt));
        g_bp_out = calloc(BP_SLOTS, sizeof(BpEnt));
    }
}

static int bp_func(uint64_t a)
{
    for (uint32_t i = 0; i < BP_FUNCS; i++) {
        if (a >= g_bp_lo[i] && a < g_bp_hi[i]) {
            return (int)i;
        }
    }
    return -1;
}

static void bp_add(BpEnt *t, uint64_t fn)
{
    uint32_t h = (uint32_t)((fn >> 3) * 0x9E3779B1u) & (BP_SLOTS - 1u);
    for (uint32_t k = 0; k < BP_SLOTS; k++, h = (h + 1u) & (BP_SLOTS - 1u)) {
        if (t[h].fn == fn) {
            t[h].n++;
            return;
        }
        if (!t[h].fn) {
            t[h].fn = fn;
            t[h].n = 1;
            return;
        }
    }
    g_bp_full++;
}

/* The function object of the script frame whose x29 is fp, of interpreter function i, or 0. */
static uint64_t bp_frame_fn(const Slot *s, uint64_t fp, int i)
{
    const uint64_t fo = fp - k_bp_frame[i];
    if ((fo & 7) || fo < s->stk_lo || fo + 0x18 > s->stk_hi) {
        return 0;
    }
    const uint64_t *f = (const uint64_t *)(uintptr_t)fo;
    if (f[0] != g_bp_vt) {
        return 0;
    }
    const uint64_t fn = f[2];
    return fn && !(fn & 7) ? fn : 0;
}

/* The paused thread's call chain into out (RAW_DEPTH entries at most): its pc, its lr (the caller of a leaf that
   has not stored it yet), then the return addresses up its frame pointer chain while each frame lies above its
   stack pointer and inside that pointer's memory region. */
static uint32_t walk(Slot *s, const ThreadContext *ctx, uint64_t *out)
{
    uint32_t n = 0;
    out[n++] = ctx->pc.x;
    out[n++] = ctx->lr;
    if (ctx->sp < s->stk_lo || ctx->sp >= s->stk_hi) {
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, ctx->sp)) || !(mi.perm & Perm_R)) {
            s->stk_lo = s->stk_hi = 0;
            return n;
        }
        s->stk_lo = mi.addr;
        s->stk_hi = mi.addr + mi.size;
    }
    uint64_t fp = ctx->fp;
    /* P3R fork: the innermost script function and the outermost ProcessEvent's (bp_*). */
    uint64_t in_fn = 0, out_fn = 0;
    if (g_bp_in) {
        const int i = bp_func(ctx->pc.x);
        if (i >= 0) {
            in_fn = bp_frame_fn(s, ctx->fp, i);
            out_fn = i == 0 ? in_fn : 0;
        }
    }
    while (n < RAW_DEPTH && fp && !(fp & 0xF) && fp >= ctx->sp && fp >= s->stk_lo && fp + 16 <= s->stk_hi) {
        const uint64_t *fr = (const uint64_t *)(uintptr_t)fp;
        out[n++] = fr[1];
        if (g_bp_in) {
            const int i = bp_func(fr[1]);
            if (i >= 0) {
                const uint64_t fn = bp_frame_fn(s, fr[0], i);
                if (fn && !in_fn) {
                    in_fn = fn;
                }
                if (fn && i == 0) {
                    out_fn = fn;
                }
            }
        }
        if (fr[0] <= fp) {
            break;
        }
        fp = fr[0];
    }
    if (g_bp_in) {
        g_bp_visits++;
        if (in_fn) {
            g_bp_script++;
            bp_add(g_bp_in, in_fn);
            if (out_fn) {
                bp_add(g_bp_out, out_fn);
            } else {
                g_bp_noroot++;
            }
        }
    }
    return n;
}

static void visit(Slot *s)
{
    uint64_t cpu;
    if (R_FAILED(svcGetInfo(&cpu, InfoType_ThreadTickCount, s->handle, UINT64_MAX))) {
        s->failed++;
        return;
    }
    if (!s->have_prev) {
        s->prev_cpu = cpu;
        s->have_prev = true;
        return;
    }
    uint64_t ran = cpu - s->prev_cpu;
    s->prev_cpu = cpu;
    if (ran == 0) {
        s->idle++;
        return;
    }
    s->cpu += ran;
    if (R_FAILED(svcSetThreadActivity(s->handle, ThreadActivity_Paused))) {
        s->failed++;
        return;
    }
    ThreadContext ctx;
    Result rc = svcGetThreadContext3(&ctx, s->handle);
    uint64_t chain[RAW_DEPTH];
    uint32_t depth = 0;
    const bool keep = g_raw && s->prio >= 0 && s->prio <= g_raw_prio;
    if (R_SUCCEEDED(rc) && keep && (g_raw_n < g_raw_cap || g_bp_in)) {
        depth = walk(s, &ctx, chain); /* before it runs on: its stack still holds this chain (P3R fork: also after
                                         RAW_CAP filled, for the script functions' counts) */
    }
    svcSetThreadActivity(s->handle, ThreadActivity_Runnable);
    if (R_FAILED(rc)) {
        s->failed++;
        return;
    }
    s->samples++;
    count((uint32_t)(s - g_slots), ctx.pc.x, ran);
    if (keep) {
        if (g_raw_n < g_raw_cap) {
            RawSample *r = &g_raw[g_raw_n++];
            r->t = armGetSystemTick();
            r->cpu = cpu;
            r->frames = __atomic_load_n(&g_o2n_gfx.frames, __ATOMIC_RELAXED);
            r->slot = (uint16_t)(s - g_slots);
            r->depth = (uint16_t)depth;
            memcpy(r->addr, chain, depth * sizeof(uint64_t));
        } else {
            g_raw_lost++;
        }
    }
}

static int by_weight(const void *a, const void *b)
{
    const Entry *x = *(const Entry *const *)a, *y = *(const Entry *const *)b;
    return x->weight < y->weight ? 1 : x->weight > y->weight ? -1 : 0;
}

static void name_file(char *path, size_t cap, const char *name, const char *ext)
{
    if (g_window > 1) {
        snprintf(path, cap, "%s/%s-%u.%s", o2n_log_dir(), name, g_window, ext);
    } else {
        snprintf(path, cap, "%s/%s.%s", o2n_log_dir(), name, ext);
    }
}

static void write_file(uint32_t frames, uint64_t window_ticks)
{
    char path[O2N_PATH_MAX];
    mkdir(o2n_log_dir(), 0777);
    name_file(path, sizeof(path), "cpu_profile", "tsv");
    FILE *f = fopen(path, "w");
    if (!f) {
        O2N_ERR("cpu profile: cannot write %s", path);
        return;
    }
    uint64_t window_us = armTicksToNs(window_ticks) / 1000ull;
    fprintf(f, "# cpu_profile: from %u s after the first frame, %lu ms, %u Hz asked, %lu rounds, %u frames "
               "presented, %u pcs, %u samples dropped (table full)\n",
            g_start_s, (unsigned long)(window_us / 1000ull), g_hz, (unsigned long)g_rounds, frames, g_used,
            g_dropped);
    fprintf(f, "thread\tslot\ttid\tprio\tideal\tmask\tcpu_us\tsamples\tidle\tfailed\n");
    for (uint32_t i = 0; i < g_nslots; i++) {
        const Slot *s = &g_slots[i];
        fprintf(f, "T\t%u\t%lu\t%d\t%d\t0x%lx\t%lu\t%u\t%u\t%u\n", i, (unsigned long)s->tid, s->prio, s->ideal,
                (unsigned long)s->mask, (unsigned long)(armTicksToNs(s->cpu) / 1000ull), s->samples, s->idle,
                s->failed);
    }
    Entry **list = malloc(sizeof(Entry *) * (g_used ? g_used : 1));
    uint32_t n = 0;
    if (list) {
        for (uint32_t i = 0; i < PROF_SLOTS && n < g_used; i++) {
            if (g_tab[i].key) {
                list[n++] = &g_tab[i];
            }
        }
        qsort(list, n, sizeof(list[0]), by_weight);
        fprintf(f, "pc\tslot\twhere\tcount\tcpu_us\n");
        char where[64];
        for (uint32_t i = 0; i < n && i < PROF_TOP; i++) {
            uint64_t pc = list[i]->key & 0xFFFFFFFFFFFFull;
            o2n_gate_describe(pc, where, sizeof(where));
            fprintf(f, "P\t%u\t%s\t%u\t%lu\n", (uint32_t)(list[i]->key >> 48) - 1, where, list[i]->count,
                    (unsigned long)(armTicksToNs(list[i]->weight) / 1000ull));
        }
        free(list);
    }
    fclose(f);
    O2N_INFO("cpu profile: %u threads, %u pcs, %lu rounds in %lu ms, %u frames -> %s", g_nslots, g_used,
             (unsigned long)g_rounds, (unsigned long)(window_us / 1000ull), frames, path);
}

/* <log dir>/cpu_samples.bin for workshop/cpu_frames.py: "O2NCPUS1", then u32 version (2), modules, slots, samples,
   u64 system ticks a second, u32 RAW_DEPTH and u32 0; per module (the runtime first, as "o2n") name[16], start, end;
   per slot tid, prio (i32) and 4 bytes of padding; then the samples as RawSample. */
static void write_raw(void)
{
    char path[O2N_PATH_MAX];
    name_file(path, sizeof(path), "cpu_samples", "bin");
    FILE *f = fopen(path, "wb");
    if (!f) {
        O2N_ERR("cpu profile: cannot write %s", path);
        return;
    }
    const uint32_t hdr[4] = {2u, g_o2n_gate.module_count + 1u, g_nslots, g_raw_n};
    const uint64_t freq = armGetSystemTickFreq();
    const uint32_t depth[2] = {RAW_DEPTH, 0u};
    fwrite("O2NCPUS1", 1, 8, f);
    fwrite(hdr, sizeof(hdr), 1, f);
    fwrite(&freq, sizeof(freq), 1, f);
    fwrite(depth, sizeof(depth), 1, f);
    struct {
        char name[16];
        uint64_t start, end;
    } m;
    memset(&m, 0, sizeof(m));
    memcpy(m.name, "o2n", 3);
    m.start = g_o2n_self_start;
    m.end = g_o2n_self_end;
    fwrite(&m, sizeof(m), 1, f);
    for (uint32_t k = 0; k < g_o2n_gate.module_count; k++) {
        memset(&m, 0, sizeof(m));
        memcpy(m.name, g_o2n_gate.modules[k].name, sizeof(g_o2n_gate.modules[k].name));
        m.start = g_o2n_gate.modules[k].start;
        m.end = g_o2n_gate.modules[k].end;
        fwrite(&m, sizeof(m), 1, f);
    }
    for (uint32_t i = 0; i < g_nslots; i++) {
        struct {
            uint64_t tid;
            int32_t prio;
            uint32_t pad;
        } sl = {g_slots[i].tid, g_slots[i].prio, 0};
        fwrite(&sl, sizeof(sl), 1, f);
    }
    fwrite(g_raw, sizeof(RawSample), g_raw_n, f);
    fclose(f);
    O2N_INFO("cpu profile: %u visits with frame and call chain (%u more not kept) -> %s", g_raw_n, g_raw_lost,
             path);
}

/* P3R fork: whether [a, a + n) can be read (one region). */
static bool bp_readable(uint64_t a, uint64_t n)
{
    MemoryInfo mi;
    u32 pi;
    return a && R_SUCCEEDED(svcQueryMemory(&mi, &pi, a)) && (mi.perm & Perm_R) && a + n <= mi.addr + mi.size;
}

/* An object's name from UE's name pool (UObject: name at +0x18, outer at +0x20, note #955), "?" when a
   read does not check out. */
static void bp_name(uint64_t obj, char *out, size_t cap)
{
    snprintf(out, cap, "?");
    if (!bp_readable(obj + 0x18, 8)) {
        return;
    }
    const uint32_t idx = *(const uint32_t *)(uintptr_t)(obj + 0x18);
    const uint32_t num = *(const uint32_t *)(uintptr_t)(obj + 0x1C);
    const uint64_t bp = g_bp_pool + 0x28 + (uint64_t)(idx >> 16) * 8u;
    if (!bp_readable(bp, 8)) {
        return;
    }
    const uint64_t entry = *(const uint64_t *)(uintptr_t)bp + (uint64_t)(idx & 0xFFFFu) * 2u;
    if (!bp_readable(entry, 2)) {
        return;
    }
    const uint16_t hdr = *(const uint16_t *)(uintptr_t)entry;
    const uint32_t len = hdr >> 6, wide = hdr & 1u;
    if (!len || len > 120 || !bp_readable(entry + 2, (uint64_t)len << wide)) {
        snprintf(out, cap, "?(header 0x%x)", hdr);
        return;
    }
    size_t k = 0;
    for (uint32_t c = 0; c < len && k + 1 < cap; c++) {
        const uint32_t ch = wide ? ((const uint16_t *)(uintptr_t)(entry + 2))[c] : ((const uint8_t *)(uintptr_t)(entry + 2))[c];
        out[k++] = ch >= 32 && ch < 127 ? (char)ch : '_';
    }
    out[k] = 0;
    if (num && k + 12 < cap) {
        snprintf(out + k, cap - k, "_%u", num - 1u);
    }
}

static int bp_by_n(const void *a, const void *b)
{
    const BpEnt *x = a, *y = b;
    return x->n < y->n ? 1 : x->n > y->n ? -1 : 0;
}

static void bp_log(BpEnt *t, const char *what)
{
    uint32_t used = 0;
    for (uint32_t k = 0; k < BP_SLOTS; k++) {
        if (t[k].fn) {
            t[used++] = t[k];
        }
    }
    qsort(t, used, sizeof(BpEnt), bp_by_n);
    for (uint32_t k = 0; k < used && k < 25; k++) {
        char name[96], owner[96];
        bp_name(t[k].fn, name, sizeof(name));
        const uint64_t op = t[k].fn + 0x20;
        const uint64_t outer = bp_readable(op, 8) ? *(const uint64_t *)(uintptr_t)op : 0;
        if (outer && !(outer & 7)) {
            bp_name(outer, owner, sizeof(owner));
        } else {
            snprintf(owner, sizeof(owner), "?");
        }
        O2N_INFO("cpu profile: %s %2u: %5u samples (%u.%u %% of the script ones) %s in %s (0x%lx)", what, k + 1, t[k].n,
                 g_bp_script ? t[k].n * 100u / g_bp_script : 0u, g_bp_script ? t[k].n * 1000u / g_bp_script % 10u : 0u,
                 name, owner, (unsigned long)t[k].fn);
    }
}

static void bp_report(void)
{
    if (!g_bp_in) {
        return;
    }
    O2N_INFO("cpu profile: script functions (note #955): %u kept visits, %u in a script function, %u of them with "
             "no ProcessEvent seen up the chain, %u not counted (table full)",
             g_bp_visits, g_bp_script, g_bp_noroot, g_bp_full);
    bp_log(g_bp_in, "innermost script function");
    bp_log(g_bp_out, "outermost ProcessEvent");
    free(g_bp_in);
    free(g_bp_out);
    g_bp_in = g_bp_out = NULL;
}

static void window(uint32_t length_s)
{
    g_window++;
    g_used = g_dropped = g_nslots = g_raw_n = g_raw_lost = 0;
    g_rounds = 0;
    g_bp_visits = g_bp_script = g_bp_noroot = g_bp_full = 0;
    g_tab = calloc(PROF_SLOTS, sizeof(Entry));
    if (!g_tab) {
        O2N_ERR("cpu profile: no memory for %u entries", PROF_SLOTS);
        return;
    }
    for (g_raw_cap = RAW_CAP; g_raw_cap >= 12000u && !(g_raw = calloc(g_raw_cap, sizeof(RawSample))); g_raw_cap -= 6000u) {
    }
    if (!g_raw) {
        g_raw_cap = 0;
        O2N_ERR("cpu profile: no memory for visits with call chains; pcs only");
    }
    bp_init(); /* P3R fork: script functions by samples */
    O2N_INFO("cpu profile: sampling for %u s at %u Hz (window %u, call chains of threads up to priority %d)", length_s, g_hz,
             g_window, g_raw_prio);
    uint32_t frames0 = __atomic_load_n(&g_o2n_gfx.frames, __ATOMIC_RELAXED);
    uint64_t period = armNsToTicks(1000000000ull / g_hz);
    uint64_t t0 = armGetSystemTick(), end = t0 + armNsToTicks((uint64_t)length_s * 1000000000ull);
    uint64_t next = t0;
    uint32_t handles[PROF_THREADS];
    for (;;) {
        uint64_t now = armGetSystemTick();
        if (now >= end) {
            break;
        }
        if (now < next) {
            svcSleepThread(armTicksToNs(next - now));
        }
        next += period;
        if (next < armGetSystemTick()) {
            next = armGetSystemTick() + period; /* behind: skip the missed visits */
        }
        uint32_t n = o2n_gate_threads(handles, PROF_THREADS);
        /* P3R fork: the runtime's graphics service thread too (the replay of the game's submits), named in the
           log once so workshop/cpuprof_report.py can label it. */
        const uint32_t sh = o2n_gfx_service_handle();
        if (sh && n < PROF_THREADS) {
            handles[n++] = sh;
            static bool told;
            if (!told) {
                told = true;
                uint64_t tid = 0;
                svcGetThreadId(&tid, sh);
                O2N_INFO("cpu profile: the runtime's graphics service thread is tid %lu", (unsigned long)tid);
            }
        }
        o2n_pause_lock(); /* not while a memory reclaim has the game paused */
        for (uint32_t i = 0; i < n; i++) {
            Slot *s = slot_for(handles[i]);
            if (s) {
                visit(s);
            }
        }
        o2n_pause_unlock();
        g_rounds++;
    }
    uint32_t frames = __atomic_load_n(&g_o2n_gfx.frames, __ATOMIC_RELAXED) - frames0;
    write_file(frames, armGetSystemTick() - t0);
    bp_report(); /* P3R fork */
    if (g_raw) {
        write_raw();
        free(g_raw);
        g_raw = NULL;
    }
    free(g_tab);
    g_tab = NULL;
}

static void prof_main(void *arg)
{
    (void)arg;
    /* The first presented frame. */
    while (__atomic_load_n(&g_o2n_gfx.frames, __ATOMIC_RELAXED) == 0) {
        svcSleepThread(100000000ull);
    }
    const u64 t0 = armGetSystemTick();
    for (bool timed = true;;) {
        svcSleepThread(100000000ull);
        if (g_o2n_cores_go) { /* (sf258) */
            g_o2n_cores_go = 0;
            cores_look();
        }
        const uint32_t go = g_o2n_prof_go;
        if (go) { /* (sf181) */
            g_o2n_prof_go = 0;
            g_raw_prio = go >> 16 ? (int32_t)(go >> 16) : RAW_PRIO_ASKED;
            window(go & 0xffffu);
        } else if (timed && armTicksToNs(armGetSystemTick() - t0) >= (uint64_t)g_start_s * 1000000000ull) {
            timed = false;
            g_raw_prio = RAW_PRIO_MAX;
            window(g_length_s);
        }
    }
}

bool o2n_cpuprof_start(uint32_t start_s, uint32_t length_s, uint32_t hz)
{
    g_start_s = start_s;
    g_length_s = length_s;
    g_hz = hz;
    Result rc = threadCreate(&g_thread, prof_main, NULL, NULL, PROF_STACK, PROF_PRIO, -2);
    if (R_SUCCEEDED(rc)) {
        svcSetThreadCoreMask(g_thread.handle, -3, PROF_CORES);
        rc = threadStart(&g_thread);
        if (R_FAILED(rc)) {
            threadClose(&g_thread);
        }
    }
    if (R_FAILED(rc)) {
        O2N_ERR("cpu profile: sampler thread not started (0x%x)", rc);
        return false;
    }
    O2N_INFO("cpu profile: %u s at %u Hz from %u s after the first frame (cpu_profile)", length_s, hz, start_s);
    return true;
}
