/* P3R fork (sf181): the game's page cache gives pages back before the process runs out. See o2n/pagecache.h. */

#include <switch.h>

#include "o2n/log.h"
#include "o2n/pagecache.h"

/* The page cache's object (P3R's main 0x1839f60 sets it up). Its lock is held by whoever asks for room. */
#define PC_LEFT 0x20u /* bytes the budget still allows to be mapped */
#define PC_HELD 0x28u /* bytes mapped and not in use */
#define PC_ARENA 0x38u /* the pages of the allocator's arena; the second cache (0xd8) is one page and never counts */
/* A little more than is missing goes back, so that the next few askings find it. */
#define PC_MORE (4ull << 20)
/* The budget grows only while this much is left of the process's memory after it. */
#define PC_LAST (8ull << 20)

typedef uint64_t (*Evict)(void *arena, uint64_t bytes, const uint32_t *which);
typedef void (*Room)(void *cache, uint64_t bytes);

volatile uint32_t g_o2n_pc_keep;
volatile uint64_t g_o2n_pc_n[PCN_N];

static struct {
    Room room;
    Evict evict;
    uint64_t budget; /* the budget as the first call found it */
    const uint8_t *cache;
    uint64_t told; /* PCN_GOES + bytes lent at the last report */
} g_pc;

static uint64_t process_free(void)
{
    u64 used = 0, total = 0;
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    return total > used ? total - used : 0;
}

static uint64_t rd(const uint8_t *c, uint32_t at)
{
    return *(const volatile uint64_t *)(c + at);
}

/* Unused pages given back, bytes or more if there are that many; what went. The game's function looks from where its last
   search stopped to the end of the arena, so a second look from the start finds the rest. */
static uint64_t give_back(uint8_t *c, uint64_t bytes)
{
    static const uint32_t arena = 0; /* which of the two caches; the game hands it on with the pages */
    uint64_t got = 0;
    bytes = (bytes + 0xFFFull) & ~0xFFFull;
    for (uint32_t look = 0; look < 2u && got < bytes; look++) {
        const uint64_t x = g_pc.evict(c + PC_ARENA, bytes - got, &arena);
        *(volatile uint64_t *)(c + PC_LEFT) += x;
        *(volatile uint64_t *)(c + PC_HELD) -= x;
        got += x;
    }
    return got;
}

/* A thread of the game, the page cache's lock held: want bytes are about to be mapped (some of them may be mapped already:
   the game asks for the whole range). No file, no log, no thread storage here. */
static void room(void *cache, uint64_t want)
{
    uint8_t *c = cache;
    if (!g_pc.cache) {
        g_pc.budget = rd(c, PC_LEFT) + rd(c, PC_HELD);
        g_pc.cache = c;
        g_o2n_pc_n[PCN_LEAST] = g_pc.budget;
    }
    g_o2n_pc_n[PCN_CALLS]++;
    const uint64_t keep = (uint64_t)g_o2n_pc_keep << 20;
    uint64_t have = process_free();
    if (keep && have < want + keep && rd(c, PC_HELD)) {
        const u64 t0 = armGetSystemTick();
        const uint64_t got = give_back(c, want + keep - have + PC_MORE);
        const uint64_t us = armTicksToNs(armGetSystemTick() - t0) / 1000u;
        g_o2n_pc_n[PCN_GOES]++;
        g_o2n_pc_n[PCN_BYTES] += got;
        if (us > g_o2n_pc_n[PCN_US]) {
            g_o2n_pc_n[PCN_US] = us;
        }
        have += got;
    }
    uint64_t left = rd(c, PC_LEFT);
    if (left < want && rd(c, PC_HELD)) {
        have += give_back(c, want - left);
        left = rd(c, PC_LEFT);
    }
    if (left < want && have >= want + PC_LAST) {
        *(volatile uint64_t *)(c + PC_LEFT) = want;
        g_o2n_pc_n[PCN_LENT] += want - left;
        left = want;
    }
    const uint64_t after = have > want + keep ? have - want - keep : 0, spare = rd(c, PC_HELD) + after;
    if (spare < g_o2n_pc_n[PCN_LEAST]) {
        g_o2n_pc_n[PCN_LEAST] = spare;
    }
    if (left < want) {
        g_o2n_pc_n[PCN_VAIN] = want;
        g_pc.room(cache, want); /* its own way: three more rounds, then "out of memory" */
    }
}

uint64_t o2n_pagecache_target(void)
{
    return (uint64_t)(uintptr_t)room;
}

void o2n_pagecache_set(uint64_t own, uint64_t evict, uint32_t keep_mb)
{
    g_pc.room = (Room)(uintptr_t)own;
    g_pc.evict = (Evict)(uintptr_t)evict;
    g_o2n_pc_keep = keep_mb;
}

uint64_t o2n_pagecache_keep(void)
{
    return g_pc.room ? (uint64_t)g_o2n_pc_keep << 20 : 0;
}

void o2n_pagecache_report(bool last)
{
    const uint8_t *c = g_pc.cache;
    if (!c) {
        return;
    }
    const uint64_t mark = g_o2n_pc_n[PCN_GOES] + g_o2n_pc_n[PCN_LENT];
    if (mark == g_pc.told && !last) {
        return;
    }
    g_pc.told = mark;
    const uint64_t left = rd(c, PC_LEFT), held = rd(c, PC_HELD), all = g_pc.budget + g_o2n_pc_n[PCN_LENT];
    O2N_INFO_LONG("status: the game's pages: %lu MiB in use, %lu MiB mapped and unused, %lu MiB of its budget left (%lu MiB lent); "
                  "%lu MiB of unused ones given back in %lu goes to keep %u MiB free (the longest %lu us); the least room so far "
                  "%lu MiB; asked %lu times%s",
                  (unsigned long)((all - left - held) >> 20), (unsigned long)(held >> 20), (unsigned long)(left >> 20),
                  (unsigned long)(g_o2n_pc_n[PCN_LENT] >> 20), (unsigned long)(g_o2n_pc_n[PCN_BYTES] >> 20),
                  (unsigned long)g_o2n_pc_n[PCN_GOES], g_o2n_pc_keep, (unsigned long)g_o2n_pc_n[PCN_US],
                  (unsigned long)(g_o2n_pc_n[PCN_LEAST] >> 20), (unsigned long)g_o2n_pc_n[PCN_CALLS],
                  g_o2n_pc_n[PCN_VAIN] ? "; THE LAST TIME IN VAIN" : "");
}
