/* P3R fork (7.32): what the port changes in the game's own packages, where they are packed anew. See o2n/puts.h; the other side is evoker's engine/src/scripts.rs. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "o2n/log.h"
#include "o2n/puts.h"

typedef struct {
    uint32_t piece, at, n, from;
} Put;

typedef struct {
    char magic[8]; /* "O2NPUTS1" */
    uint32_t sets, puts, bytes, zero;
} Head; /* then: where each choice begins among the puts and how many it has; the puts, in the order of the pieces; the bytes */

static struct {
    Head h;
    const uint32_t (*set)[2];
    const Put *put;
    const uint8_t *data;
} g;
static uint32_t g_now, g_live, g_said;

bool o2n_puts_read(const char *dir)
{
    char path[512];
    Head h;
    if (g.h.sets || snprintf(path, sizeof(path), "%s/%s", dir, O2N_PUTS_FILE) >= (int)sizeof(path)) {
        return false;
    }
    FILE *const f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    bool ok = fread(&h, 1, sizeof(h), f) == sizeof(h) && memcmp(h.magic, "O2NPUTS1", 8) == 0 && h.sets && h.sets <= 64u && h.puts <= 1u << 16 && h.bytes <= 4u << 20;
    const size_t n = ok ? 8u * (size_t)h.sets + sizeof(Put) * h.puts + h.bytes : 0;
    uint8_t *const b = ok ? malloc(n) : NULL;
    ok = b && fread(b, 1, n, f) == n;
    fclose(f);
    const uint32_t (*const set)[2] = (const void *)b;
    const Put *const put = (const void *)(b + 8u * (ok ? h.sets : 0u));
    for (uint32_t i = 0; ok && i < h.sets; i++) {
        ok = set[i][0] <= h.puts && set[i][1] <= h.puts - set[i][0];
        for (uint32_t k = 0; ok && k < set[i][1]; k++) {
            const Put *const p = &put[set[i][0] + k];
            ok = p->from <= h.bytes && p->n <= h.bytes - p->from && (!k || p[-1].piece <= p->piece);
        }
    }
    if (!ok) {
        O2N_ERR("puts: %s is damaged", path);
        free(b);
        return false;
    }
    g.set = set;
    g.put = put;
    g.data = b + 8u * h.sets + sizeof(Put) * h.puts;
    g.h = h;
    return true;
}

uint32_t o2n_puts_sets(void)
{
    return g.h.sets;
}

void o2n_puts_use(uint32_t set)
{
    if (set < g.h.sets) {
        __atomic_store_n(&g_now, set, __ATOMIC_RELEASE);
    }
}

uint32_t o2n_puts_live(void)
{
    return __atomic_load_n(&g_live, __ATOMIC_ACQUIRE);
}

void o2n_puts_over(uint32_t piece, uint8_t *out, uint32_t n)
{
    if (!g.h.sets || piece == UINT32_MAX) {
        return;
    }
    const uint32_t s = __atomic_load_n(&g_now, __ATOMIC_ACQUIRE);
    uint32_t lo = g.set[s][0], hi = lo + g.set[s][1];
    const uint32_t end = hi;
    while (lo < hi) {
        const uint32_t m = (lo + hi) / 2u;
        if (g.put[m].piece < piece) {
            lo = m + 1u;
        } else {
            hi = m;
        }
    }
    uint32_t done = 0;
    for (; lo < end && g.put[lo].piece == piece; lo++) {
        const Put *const p = &g.put[lo];
        if (p->at <= n && p->n <= n - p->at) {
            memcpy(out + p->at, g.data + p->from, p->n);
            done++;
        }
    }
    if (done) {
        __atomic_store_n(&g_live, s, __ATOMIC_RELEASE);
        if (__atomic_fetch_add(&g_said, 1u, __ATOMIC_RELAXED) < 16u) {
            O2N_INFO("puts: piece 0x%08x of the game's packages: %u changes of the port's over it (choice %u)", piece, done, s);
        }
    }
}
