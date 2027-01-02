/* P3R fork (7.32): what a mod's materials are fed with, on the threads that draw. See o2n/tint.h. Needs rd32, ptr and GAME of the file that takes it in. */
#pragma once
#include "o2n/tint.h"

/* A name is a number to the engine. What the mods' list has under it is worked out once for each: the number, the one behind the name, and 1 + the place in the list or NOT_FED. */
#define NOT_FED 0xFFFFu
static uint64_t g_feed_seen[512], g_feed_whose[128];
volatile uint32_t g_o2n_fed;

static uint64_t name_of(uint32_t id, uint32_t no)
{
    const uint8_t *const block = ptr(GAME(const uint8_t *, 0x7e44180) + 0x28 + 8u * (id >> 16));
    uint64_t h = O2N_NAME_SEED;
    if (!block) {
        return 0;
    }
    const uint8_t *const e = block + 2u * (id & 0xffffu);
    const uint32_t head = (uint32_t)e[0] | (uint32_t)e[1] << 8, n = head >> 6;
    for (uint32_t i = 0; i < n; i++) {
        h = o2n_name_step(h, head & 1u ? (uint32_t)e[2u + 2u * i] | (uint32_t)e[3u + 2u * i] << 8 : e[2u + i]);
    }
    if (no) {
        char d[10];
        uint32_t k = 0;
        h = o2n_name_step(h, '_');
        for (uint32_t v = no - 1u; k < sizeof(d) && (v || !k); v /= 10u) {
            d[k++] = (char)('0' + v % 10u);
        }
        while (k) {
            h = o2n_name_step(h, (uint8_t)d[--k]);
        }
    }
    return h;
}

/* at: a list of `step` bytes a line, each beginning with a name, sorted by it. */
static uint32_t line_of(uint64_t *seen, uint32_t bits, uint32_t id, uint32_t no, const void *at, uint32_t step, uint32_t n)
{
    uint64_t *const slot = &seen[(id ^ no << 9) * 0x9E3779B1u >> (32u - bits)];
    const uint64_t want = (uint64_t)id << 32 | (uint64_t)(no & 0xffffu) << 16, k = __atomic_load_n(slot, __ATOMIC_RELAXED);
    if ((k & ~0xffffull) == want && (k & 0xffffu)) {
        return (uint32_t)k & 0xffffu;
    }
    const uint64_t h = no > 0xffffu ? 0 : name_of(id, no);
    uint32_t lo = 0, hi = n;
    while (h && lo < hi) {
        const uint32_t m = (lo + hi) / 2u;
        if (*(const uint64_t *)(const void *)((const uint8_t *)at + m * step) < h) {
            lo = m + 1u;
        } else {
            hi = m;
        }
    }
    const uint32_t to = h && lo < n && *(const uint64_t *)(const void *)((const uint8_t *)at + lo * step) == h ? lo + 1u : NOT_FED;
    if (no <= 0xffffu) {
        __atomic_store_n(slot, want | to, __ATOMIC_RELAXED);
    }
    return to;
}

/* thing: the material or the instance whose value it would be; info: the parameter. NULL: the game's stays. */
static const float *fed(const uint8_t *thing, const uint8_t *info, bool vector)
{
    const uint32_t i = line_of(g_feed_seen, 9, rd32(info), rd32(info + 8), g_o2n_feed, sizeof(*g_o2n_feed), g_o2n_feeds);
    if (i == NOT_FED || !thing) {
        return NULL;
    }
    const uint32_t of = line_of(g_feed_whose, 7, rd32(thing + 0x18), rd32(thing + 0x1c), g_o2n_feed_of, sizeof(*g_o2n_feed_of), g_o2n_feed_ofs);
    if (of == NOT_FED) {
        return NULL;
    }
    const O2nFeed *f = &g_o2n_feed[i - 1u], *const end = g_o2n_feed + g_o2n_feeds;
    for (const uint64_t name = f->name; f < end && f->name == name; f++) {
        if (f->of == of - 1u && f->vector == vector) {
            __atomic_fetch_add(&g_o2n_fed, 1u, __ATOMIC_RELAXED);
            return f->v;
        }
    }
    return NULL;
}

/* A material made while the game runs (UMaterialInstanceDynamic) has its colours from the game's code. Where it was made from one of the interface's, and its place says so, they are turned as the interface's plain colours are. */
static const uint8_t *g_made_class;
static uint64_t g_ui_seen[64]; /* a package's name as a number << 8 | 1 no, 2 yes */

static bool by_code(const uint8_t *thing)
{
    const uint8_t *const class = thing ? ptr(thing + 0x10) : NULL, *const k = __atomic_load_n(&g_made_class, __ATOMIC_RELAXED);
    if (LIKELY(k != NULL) || !class) {
        return class && class == k;
    }
    static const char made[] = "materialinstancedynamic";
    uint64_t h = O2N_NAME_SEED;
    for (uint32_t i = 0; i < sizeof(made) - 1u; i++) {
        h = o2n_name_step(h, (uint8_t)made[i]);
    }
    if (name_of(rd32(class + 0x18), rd32(class + 0x1c)) != h) {
        return false;
    }
    __atomic_store_n(&g_made_class, class, __ATOMIC_RELAXED);
    return true;
}

static bool of_interface(const uint8_t *from)
{
    for (const uint8_t *o; from && (o = ptr(from + 0x20)) != NULL;) {
        from = o;
    }
    if (!from) {
        return false;
    }
    const uint32_t id = rd32(from + 0x18);
    uint64_t *const slot = &g_ui_seen[id * 0x9E3779B1u >> 26];
    const uint64_t k = __atomic_load_n(slot, __ATOMIC_RELAXED);
    if (LIKELY(k >> 8 == id && (k & 255u))) {
        return (k & 255u) == 2u;
    }
    const uint8_t *const block = ptr(GAME(const uint8_t *, 0x7e44180) + 0x28 + 8u * (id >> 16));
    bool is = false;
    if (block) {
        const uint8_t *const e = block + 2u * (id & 0xffffu), *const s = e + 2;
        const uint32_t head = (uint32_t)e[0] | (uint32_t)e[1] << 8, n = head & 1u ? 0u : head >> 6;
        for (uint32_t i = 0; i + 4u <= n && !is; i++) {
            is = s[i] == '/' && (s[i + 1u] | 32u) == 'u' && (s[i + 2u] | 32u) == 'i' && s[i + 3u] == '/';
        }
    }
    __atomic_store_n(slot, (uint64_t)id << 8 | (is ? 2u : 1u), __ATOMIC_RELAXED);
    return is;
}
