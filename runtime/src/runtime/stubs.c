/* P3R fork (7.32): the Switch 2's shader code stays out of memory. See o2n/stubs.h. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "o2n/log.h"
#include "o2n/stubs.h"
#include "o2n/untight.h"

volatile uint32_t g_o2n_st_on = 1u;
volatile uint32_t g_o2n_st_n[O2N_STN_N];

typedef struct {
    char magic[8]; /* "O2NSTUB1" */
    uint32_t n, per, blocks, bytes;
} Head; /* then, for each name: the name, u64, in their order; where its record comes, u32; where the blocks begin, u32, one more than there are; for each name the low half of the packed size the engine finds, u16; for each record, in their own order
          (those that are alike beside each other), its size, u16; the blocks (untight.h), per records in each */

static struct {
    uint32_t n, per, blocks;
    uint64_t *name;
    uint32_t *way, *at;
    uint16_t *was, *size;
    uint8_t *data;
} g;
static uint32_t g_first[4097]; /* where the names with these first twelve bits begin */

/* One record of the engine's list. */
typedef struct {
    uint8_t *code;
    int32_t n, most;
    int32_t plain;
    uint32_t kind;
} Entry;
_Static_assert(sizeof(Entry) == 24, "the engine's own size");

typedef void *(*Read)(void *list, void *archive, uint64_t cooked);
typedef void *(*Alloc)(uint64_t n, uint32_t align);
typedef void (*Release)(void *p);
static Read g_read;
static Alloc g_alloc;
static Release g_release;

static inline void add(uint32_t k, uint32_t n)
{
    __atomic_add_fetch(&g_o2n_st_n[k], n, __ATOMIC_RELAXED);
}

bool o2n_stubs_read(const char *dir)
{
    char path[512];
    Head h;
    if (snprintf(path, sizeof(path), "%s/%s", dir, O2N_STUB_FILE) >= (int)sizeof(path)) {
        return false;
    }
    FILE *const f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    bool ok = fread(&h, 1, sizeof(h), f) == sizeof(h) && memcmp(h.magic, "O2NSTUB1", 8) == 0 && h.n && h.n < 1u << 20 && h.per && h.per <= 64u && h.blocks == (h.n + h.per - 1u) / h.per && h.bytes < 64u << 20;
    if (ok) {
        g.name = malloc((size_t)h.n * 16u + (h.blocks + 1u) * 4u);
        g.data = malloc(h.bytes);
        ok = g.name && g.data;
    }
    if (ok) {
        g.way = (uint32_t *)(void *)(g.name + h.n);
        g.at = g.way + h.n;
        g.was = (uint16_t *)(void *)(g.at + h.blocks + 1u);
        g.size = g.was + h.n;
        ok = fread(g.name, 1, (size_t)h.n * 16u + (h.blocks + 1u) * 4u, f) == (size_t)h.n * 16u + (h.blocks + 1u) * 4u && fread(g.data, 1, h.bytes, f) == h.bytes;
    }
    for (uint32_t i = 1; ok && i < h.n; i++) {
        ok = g.name[i - 1u] < g.name[i];
    }
    for (uint32_t i = 0; ok && i < h.n; i++) {
        ok = g.way[i] < h.n;
    }
    for (uint32_t i = 0; ok && i < h.blocks; i++) {
        ok = g.at[i] < g.at[i + 1u] && g.at[i + 1u] <= h.bytes;
    }
    fclose(f);
    if (!ok) {
        O2N_ERR("stubs: %s is damaged: the Switch 2's shader code stays in memory", path);
        free(g.name);
        free(g.data);
        memset(&g, 0, sizeof(g));
        return false;
    }
    for (uint32_t i = 0, b = 0; b <= 4096u; b++) {
        while (i < h.n && (uint32_t)(g.name[i] >> 52) < b) {
            i++;
        }
        g_first[b] = i;
    }
    g.per = h.per;
    g.blocks = h.blocks;
    g.n = h.n;
    /* whether this runtime can read it at all: its first record and its last */
    static uint8_t one[65536];
    for (uint32_t i = 0; i < 2u; i++) {
        const uint32_t k = i ? h.n - 1u : 0u, in[2] = {O2N_STUB_MARK, k};
        if (!o2n_stub_give(one, g.size[k], in) || memcmp(one, "LSLG", 4) != 0) {
            O2N_ERR("stubs: %s is another builder's: the Switch 2's shader code stays in memory", path);
            free(g.name);
            free(g.data);
            memset(&g, 0, sizeof(g));
            return false;
        }
    }
    memset((void *)g_o2n_st_n, 0, sizeof(g_o2n_st_n));
    return true;
}

static int32_t find(const uint8_t *hash, int32_t was)
{
    uint64_t v;
    memcpy(&v, hash, 8);
    uint32_t lo = g_first[v >> 52], hi = g_first[(v >> 52) + 1u];
    while (lo < hi) {
        const uint32_t m = (lo + hi) / 2u;
        if (g.name[m] < v) {
            lo = m + 1u;
        } else {
            hi = m;
        }
    }
    return lo < g.n && g.name[lo] == v && g.was[lo] == (uint16_t)was ? (int32_t)g.way[lo] : -1;
}

/* On the engine's loading thread: the list is as it was written; then each of its records goes. */
static void *read_list(uint8_t *list, void *archive, uint64_t cooked)
{
    void *const r = g_read(list, archive, cooked);
    const uint64_t t0 = armGetSystemTick();
    const uint8_t *hash;
    Entry *e;
    int32_t hashes, n;
    memcpy(&hash, list + 0x20, 8);
    memcpy(&hashes, list + 0x28, 4);
    memcpy(&e, list + 0x30, 8);
    memcpy(&n, list + 0x38, 4);
    add(O2N_STN_LISTS, 1u);
    if (!(g_o2n_st_on & 1u) || hashes != n || n <= 0 || n > 1 << 20 || !hash || !e) {
        return r;
    }
    uint64_t bytes = 0;
    uint32_t taken = 0, left = 0;
    for (int32_t i = 0; i < n; i++) {
        const int32_t k = e[i].code && e[i].n > 64 ? find(hash + 20 * i, e[i].n) : -1;
        uint32_t *const m = k >= 0 ? g_alloc(16u, 0) : NULL;
        if (!m) {
            left += !(e[i].n == 16);
            continue;
        }
        m[0] = O2N_STUB_MARK;
        m[1] = (uint32_t)k;
        m[2] = (uint32_t)e[i].n;
        m[3] = 0;
        bytes += (uint32_t)e[i].n;
        g_release(e[i].code);
        e[i].code = (uint8_t *)m;
        e[i].n = e[i].most = 16;
        e[i].plain = g.size[k];
        taken++;
    }
    add(O2N_STN_TAKEN, taken);
    add(O2N_STN_KIB, (uint32_t)(bytes >> 10));
    add(O2N_STN_LEFT, left);
    add(O2N_STN_US, (uint32_t)((armGetSystemTick() - t0) * 10u / 192u));
    return r;
}

/* The blocks unpacked last: shaders of one material are made one behind the other, and lie anywhere in the table. */
#define KEPT 4u
#define BLOCK_MOST (48u << 10)
static struct {
    uint8_t d[BLOCK_MOST];
    uint32_t block, last; /* + 1; 0: nothing */
} g_kept[KEPT];
static uint32_t g_lock, g_clock;

uint32_t o2n_stub_give(void *out, uint32_t out_bytes, const void *in)
{
    const uint64_t t0 = armGetSystemTick();
    uint32_t k, at = 0, all = 0, w = 0;
    memcpy(&k, (const uint8_t *)in + 4, 4);
    if (k >= g.n || g.size[k] != out_bytes) {
        add(O2N_STN_BAD, 1u);
        O2N_ERR("stubs: record %u of %u bytes is not in the table (%u there): the port and the game were not built by the same builder", k, out_bytes, g.n);
        return 0;
    }
    const uint32_t b = k / g.per, to = (b + 1u) * g.per < g.n ? (b + 1u) * g.per : g.n;
    for (uint32_t i = b * g.per; i < to; i++) {
        at += i < k ? g.size[i] : 0u;
        all += g.size[i];
    }
    while (__atomic_exchange_n(&g_lock, 1u, __ATOMIC_ACQUIRE)) {
        svcSleepThread(20000);
    }
    for (uint32_t i = 0; i < KEPT; i++) {
        if (g_kept[i].block == b + 1u) {
            w = i;
            break;
        }
        w = g_kept[i].last < g_kept[w].last ? i : w;
    }
    bool ok = g_kept[w].block == b + 1u;
    if (!ok && all <= BLOCK_MOST) {
        g_kept[w].block = 0;
        ok = o2n_untight(g_kept[w].d, all, g.data + g.at[b], g.at[b + 1u] - g.at[b]);
        g_kept[w].block = ok ? b + 1u : 0u;
    }
    if (ok) {
        g_kept[w].last = ++g_clock;
        memcpy(out, g_kept[w].d + at, out_bytes);
    }
    __atomic_store_n(&g_lock, 0u, __ATOMIC_RELEASE);
    add(ok ? O2N_STN_GIVEN : O2N_STN_BAD, 1u);
    add(O2N_STN_US, (uint32_t)((armGetSystemTick() - t0) * 10u / 192u));
    return ok;
}

uint64_t o2n_stubs_target(void)
{
    return g.n ? (uint64_t)(uintptr_t)read_list : 0u;
}

bool o2n_stubs_on(void)
{
    return g_read != NULL;
}

void o2n_stubs_ready(uint64_t engine_fn, uint64_t alloc, uint64_t release)
{
    g_read = (Read)(uintptr_t)engine_fn;
    g_alloc = (Alloc)(uintptr_t)alloc;
    g_release = (Release)(uintptr_t)release;
}
