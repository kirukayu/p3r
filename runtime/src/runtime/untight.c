/* P3R fork (7.32): the game's newer archives, packed anew by the builder. See o2n/untight.h; the other side is evoker's engine/src/tight.rs. */

#include <string.h>

#ifdef O2N_UT_PC /* the test on a PC (tools: next/tightrt/test.c) */
#include "pc.h"
#else
#include <switch.h>

#include "o2n/log.h"
#include "o2n/puts.h"
#include "o2n/romfs_io.h"
#include "o2n/untight.h"
#endif

/* Zstandard's way out alone, in this file, as its own build/single_file_libs puts it together; never a heap. */
#define DEBUGLEVEL 0
#define MEM_MODULE
#define XXH_NAMESPACE ZSTD_
#define XXH_PRIVATE_API
#define XXH_INLINE_ALL
#define ZSTD_LEGACY_SUPPORT 0
#define ZSTD_STRIP_ERROR_STRINGS
#define ZSTD_TRACE 0
#define ZSTD_DISABLE_ASM 1
#define ZSTD_DEPS_NEED_MALLOC
#define ZSTD_DEPS_MALLOC
#define ZSTD_malloc(n) ((void)(n), (void *)0)
#define ZSTD_calloc(n, s) ((void)(n), (void)(s), (void *)0)
#define ZSTD_free(p) ((void)(p))
#define ZSTD_STATIC_LINKING_ONLY
#include "../../third_party/zstd/common/zstd_deps.h"

#include "../../third_party/zstd/common/debug.c"
#include "../../third_party/zstd/common/entropy_common.c"
#include "../../third_party/zstd/common/error_private.c"
#include "../../third_party/zstd/common/fse_decompress.c"
#include "../../third_party/zstd/common/zstd_common.c"

#include "../../third_party/zstd/decompress/huf_decompress.c"
#include "../../third_party/zstd/decompress/zstd_ddict.c"
#include "../../third_party/zstd/decompress/zstd_decompress.c"
#include "../../third_party/zstd/decompress/zstd_decompress_block.c"

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

#define ROOMS 6u                /* calls at once: the engine has four threads that unpack for its files and one or two others */
#define TILE (128u << 10)       /* the bytes are sorted within so much (tight.rs, TILE) */
#define PIECE (1u << 20)        /* the largest piece */
#define BASES 3u                /* earlier pieces kept unpacked */
#define BASE_ROOM (PIECE + (136u << 10)) /* one is read into the end of its room and unpacked from there to the beginning: ZSTD_DECOMPRESS_MARGIN is 131,122 bytes */
#define AFTER 0x10u
#define HEAD 6u /* the mark, the way, which piece it is */

volatile uint32_t g_o2n_ut_n[O2N_UTN_N];

typedef struct {
    uint8_t dctx[104u << 10] __attribute__((aligned(64)));
    uint8_t tile[TILE] __attribute__((aligned(64)));
    ZSTD_DCtx *d;
} Room;
static Room g_room[ROOMS];
static uint32_t g_taken; /* a bit a room */

typedef struct {
    uint8_t raw[BASE_ROOM] __attribute__((aligned(64)));
    uint64_t key; /* the archive's number and where in it, + 1; 0: nothing */
    uint32_t size, users, last;
    uint32_t state; /* 0: being read, 1: there, 2: not to be had */
} Base;
static Base g_base[BASES];
static uint32_t g_base_lock, g_base_clock;
static int32_t g_file[8] = {-1, -1, -1, -1, -1, -1, -1, -1}; /* the archives' numbers among the game's files, + 0; -1: not looked up, -2: not there */

static inline void add(uint32_t k, uint32_t n)
{
    __atomic_add_fetch(&g_o2n_ut_n[k], n, __ATOMIC_RELAXED);
}

/* --- the bytes of a record, sorted by groups: back to their places --- */

static const uint8_t k_sort[11][17] = {{0}, {4, 4}, {2, 2, 4}, {2, 6, 2, 6}, {2, 6, 4, 4}, {1, 1, 1, 1}, {1, 1, 1, 1, 1, 1, 1, 1}, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {2, 2}, {1, 1}};

#ifdef __ARM_NEON
/* Sixteen of each of four planes: sixteen times four bytes that belong together. */
static inline void four(const uint8_t *p, uint32_t k, uint32x4_t o[4])
{
    const uint8x16x2_t a = vzipq_u8(vld1q_u8(p), vld1q_u8(p + 2u * k)), b = vzipq_u8(vld1q_u8(p + k), vld1q_u8(p + 3u * k));
    const uint8x16x2_t c = vzipq_u8(a.val[0], b.val[0]), d = vzipq_u8(a.val[1], b.val[1]);
    o[0] = vreinterpretq_u32_u8(c.val[0]);
    o[1] = vreinterpretq_u32_u8(c.val[1]);
    o[2] = vreinterpretq_u32_u8(d.val[0]);
    o[3] = vreinterpretq_u32_u8(d.val[1]);
}
#endif

/* k records of a tile, s: sorted, o: where they go; how many of them are done quickly, from the first one on. */
static uint32_t quick(uint8_t *o, const uint8_t *s, uint32_t k, uint32_t how)
{
    uint32_t r = 0;
#ifdef __ARM_NEON
    switch (how) {
    case 1: /* 4 4 */
        for (; r + 4u <= k; r += 4u) {
            const uint32x4x2_t v = {{vld1q_u32((const uint32_t *)(const void *)(s + 4u * r)), vld1q_u32((const uint32_t *)(const void *)(s + 4u * (k + r)))}};
            vst2q_u32((uint32_t *)(void *)(o + 8u * r), v);
        }
        break;
    case 5: /* four planes */
        for (; r + 16u <= k; r += 16u) {
            const uint8x16x4_t v = {{vld1q_u8(s + r), vld1q_u8(s + k + r), vld1q_u8(s + 2u * k + r), vld1q_u8(s + 3u * k + r)}};
            vst4q_u8(o + 4u * r, v);
        }
        break;
    case 6: /* eight */
        for (; r + 16u <= k; r += 16u) {
            uint32x4_t a[4], b[4];
            four(s + r, k, a);
            four(s + 4u * k + r, k, b);
            for (uint32_t i = 0; i < 4u; i++) {
                const uint32x4x2_t v = {{a[i], b[i]}};
                vst2q_u32((uint32_t *)(void *)(o + 8u * r + 32u * i), v);
            }
        }
        break;
    case 7: /* twelve */
        for (; r + 16u <= k; r += 16u) {
            uint32x4_t a[4], b[4], c[4];
            four(s + r, k, a);
            four(s + 4u * k + r, k, b);
            four(s + 8u * k + r, k, c);
            for (uint32_t i = 0; i < 4u; i++) {
                const uint32x4x3_t v = {{a[i], b[i], c[i]}};
                vst3q_u32((uint32_t *)(void *)(o + 12u * r + 48u * i), v);
            }
        }
        break;
    case 8: /* sixteen */
        for (; r + 16u <= k; r += 16u) {
            uint32x4_t a[4], b[4], c[4], d[4];
            four(s + r, k, a);
            four(s + 4u * k + r, k, b);
            four(s + 8u * k + r, k, c);
            four(s + 12u * k + r, k, d);
            for (uint32_t i = 0; i < 4u; i++) {
                const uint32x4x4_t v = {{a[i], b[i], c[i], d[i]}};
                vst4q_u32((uint32_t *)(void *)(o + 16u * r + 64u * i), v);
            }
        }
        break;
    case 9: /* 2 2 */
        for (; r + 8u <= k; r += 8u) {
            const uint16x8x2_t v = {{vreinterpretq_u16_u8(vld1q_u8(s + 2u * r)), vreinterpretq_u16_u8(vld1q_u8(s + 2u * (k + r)))}};
            vst2q_u16((uint16_t *)(void *)(o + 4u * r), v);
        }
        break;
    case 10: /* two planes */
        for (; r + 16u <= k; r += 16u) {
            const uint8x16x2_t v = {{vld1q_u8(s + r), vld1q_u8(s + k + r)}};
            vst2q_u8(o + 2u * r, v);
        }
        break;
    default:
        break;
    }
#else
    (void)o;
    (void)s;
    (void)k;
    (void)how;
#endif
    return r;
}

static void back_tile(uint8_t *o, const uint8_t *s, uint32_t n, uint32_t how, uint32_t (*fast)(uint8_t *, const uint8_t *, uint32_t, uint32_t))
{
    const uint8_t *const g = k_sort[how];
    uint32_t rec = 0;
    for (uint32_t i = 0; g[i]; i++) {
        rec += g[i];
    }
    const uint32_t k = n / rec, done = fast ? fast(o, s, k, how) : 0u;
    uint32_t at = 0, from = 0;
    for (uint32_t i = 0; g[i]; i++) {
        const uint8_t *p = s + from + done * g[i];
        uint8_t *q = o + done * rec + at;
        switch (g[i]) {
        case 1:
            for (uint32_t r = done; r < k; r++, q += rec) {
                *q = *p++;
            }
            break;
        case 2:
            for (uint32_t r = done; r < k; r++, q += rec, p += 2) {
                memcpy(q, p, 2);
            }
            break;
        case 4:
            for (uint32_t r = done; r < k; r++, q += rec, p += 4) {
                memcpy(q, p, 4);
            }
            break;
        default:
            for (uint32_t r = done; r < k; r++, q += rec, p += 6) {
                memcpy(q, p, 6);
            }
            break;
        }
        at += g[i];
        from += g[i] * k;
    }
    memcpy(o + k * rec, s + k * rec, n - k * rec);
}

static void back(uint8_t *o, uint32_t n, uint32_t how, uint8_t *tile)
{
    for (uint32_t i = 0; how && i < n; i += TILE) {
        const uint32_t m = n - i < TILE ? n - i : TILE;
        memcpy(tile, o + i, m);
        back_tile(o + i, tile, m, how, quick);
    }
}

/* --- pieces --- */

static bool frame(Room *r, uint8_t *out, uint32_t n, const uint8_t *in, uint32_t m, const uint8_t *before, uint32_t whole)
{
    const size_t got = ZSTD_decompress_usingDict(r->d, out, n, in, m, before, whole);
    return !ZSTD_isError(got) && got == n;
}

static void locked(bool on)
{
    if (!on) {
        __atomic_store_n(&g_base_lock, 0u, __ATOMIC_RELEASE);
        return;
    }
    uint32_t no = 0;
    while (!__atomic_compare_exchange_n(&g_base_lock, &no, 1u, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        no = 0;
        svcSleepThread(20000);
    }
}

static int32_t file_of(uint32_t t)
{
    static const char *const k_name[8] = {"pakchunk0-Sage", "pakchunk0-SageB", "pakchunk1-Sage", "pakchunk1-SageB", "pakchunk2-Sage", "pakchunk3-Sage", "pakchunk4-Sage", "pakchunk5-Sage"}; /* tight.rs, TARGETS */
    int32_t f = t < 8u ? __atomic_load_n(&g_file[t], __ATOMIC_RELAXED) : -2;
    if (f == -1) {
        char p[64] = "xrd777/Content/Paks/";
        memcpy(p + 20, k_name[t], strlen(k_name[t]));
        memcpy(p + 20 + strlen(k_name[t]), ".ucas", 6);
        f = o2n_romfs_io_find(p);
        f = f < 0 ? -2 : f;
        __atomic_store_n(&g_file[t], f, __ATOMIC_RELAXED);
    }
    return f;
}

/* An earlier piece, plain: out of those that are kept, or off the card. w: its twelve bytes: the archive's number, where it lies (5), its size there and plain (3 each). NULL: it is not to be had. */
static Base *base_take(Room *r, const uint8_t *w)
{
    const uint64_t at = (uint64_t)w[1] | (uint64_t)w[2] << 8 | (uint64_t)w[3] << 16 | (uint64_t)w[4] << 24 | (uint64_t)w[5] << 32, key = (at | (uint64_t)w[0] << 40) + 1u;
    const uint32_t m = w[6] | (uint32_t)w[7] << 8 | (uint32_t)w[8] << 16, n = w[9] | (uint32_t)w[10] << 8 | (uint32_t)w[11] << 16;
    const int32_t file = file_of(w[0]);
    if (file < 0 || !n || n > PIECE || !m || m > n) {
        return NULL;
    }
    Base *b = NULL;
    bool ours = false;
    for (bool waited = false; !b;) {
        locked(true);
        for (uint32_t i = 0; i < BASES && !b; i++) {
            b = g_base[i].key == key ? &g_base[i] : NULL;
        }
        for (uint32_t i = 0; i < BASES; i++) { /* it is not kept: into the room nobody has used for the longest time */
            if ((!b || ours) && !g_base[i].users && (!b || (int32_t)(g_base[i].last - b->last) < 0)) {
                b = &g_base[i];
                ours = true;
            }
        }
        if (b) {
            b->users++;
            b->last = ++g_base_clock;
            if (ours) {
                b->key = key;
                b->size = n;
                __atomic_store_n(&b->state, 0u, __ATOMIC_RELAXED);
            }
        }
        locked(false);
        if (!b) {
            add(O2N_UTN_WAITS, !waited);
            waited = true;
            svcSleepThread(200000);
        }
    }
    if (!ours) {
        add(O2N_UTN_HAD, 1u);
        while (!__atomic_load_n(&b->state, __ATOMIC_ACQUIRE)) {
            svcSleepThread(100000);
        }
        return b;
    }
    uint8_t *const in = m == n ? b->raw : b->raw + BASE_ROOM - m; /* (one that did not get smaller lies there as it is) */
    bool ok = o2n_romfs_io_read_file((uint32_t)file, at, (uint64_t)(uintptr_t)in, m) == 0;
    if (ok && m != n) {
        const uint32_t how = in[1]; /* asked before: the plain bytes come to lie over it */
        ok = m > HEAD && in[0] == O2N_UT_MARK && how < 11u && frame(r, b->raw, n, in + HEAD, m - HEAD, NULL, 0);
        if (ok) {
            back(b->raw, n, how, r->tile);
        }
    }
    add(O2N_UTN_READ, 1u);
    __atomic_store_n(&b->state, ok ? 1u : 2u, __ATOMIC_RELEASE);
    return b;
}

static void base_give(Base *b)
{
    locked(true);
    b->users--;
    if (!b->users && __atomic_load_n(&b->state, __ATOMIC_RELAXED) != 1u) {
        b->key = 0; /* it is tried again */
    }
    locked(false);
}

static Room *room_take(void)
{
    for (bool waited = false;;) {
        uint32_t t = __atomic_load_n(&g_taken, __ATOMIC_RELAXED);
        for (uint32_t i = 0; i < ROOMS; i++) {
            if (!(t >> i & 1u)) {
                if (__atomic_compare_exchange_n(&g_taken, &t, t | 1u << i, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                    return &g_room[i];
                }
                i = UINT32_MAX; /* another thread was quicker: once more with what there is now */
            }
        }
        add(O2N_UTN_WAITS, !waited);
        waited = true;
        svcSleepThread(200000);
    }
}

/* The quick ways of putting bytes back against the plain one, once: where one differs it is not used. */
static bool sorts_sound(Room *r)
{
    static uint8_t a[3000], b[3000];
    for (uint32_t how = 1; how < 11u; how++) {
        for (uint32_t i = 0; i < sizeof(a); i++) {
            r->tile[i] = (uint8_t)(i * 167u + (i >> 5) * 29u + how);
        }
        back_tile(a, r->tile, sizeof(a), how, NULL);
        back_tile(b, r->tile, sizeof(b), how, quick);
        if (memcmp(a, b, sizeof(a)) != 0) {
            return false;
        }
    }
    return true;
}

bool o2n_untight(void *out, uint32_t out_bytes, const uint8_t *in, uint32_t in_bytes)
{
    const uint64_t t0 = armGetSystemTick();
    Room *const r = room_take();
    if (!r->d) {
        r->d = ZSTD_initStaticDCtx(r->dctx, sizeof(r->dctx));
        if (r->d) {
            r->d->format = ZSTD_f_zstd1_magicless;
        }
        static uint32_t looked;
        if (!__atomic_exchange_n(&looked, 1u, __ATOMIC_ACQ_REL) && !sorts_sound(r)) {
            O2N_ERR("untight: the quick way of putting bytes back is wrong on this processor");
        }
    }
    const uint32_t how = in_bytes > HEAD ? in[1] : 0xFFu, from = how & AFTER ? HEAD + 12u : HEAD;
    bool ok = r->d && in_bytes > from && (how & 15u) < 11u && (how & 0xE0u) == 0 && out_bytes <= PIECE;
    if (ok && (how & AFTER)) {
        Base *const b = base_take(r, in + HEAD);
        ok = b && __atomic_load_n(&b->state, __ATOMIC_ACQUIRE) == 1u && frame(r, out, out_bytes, in + from, in_bytes - from, b->raw, b->size);
        if (b) {
            base_give(b);
        }
        add(O2N_UTN_AFTER, 1u);
    } else {
        ok = ok && frame(r, out, out_bytes, in + from, in_bytes - from, NULL, 0);
    }
    if (ok) {
        back(out, out_bytes, how & 15u, r->tile);
        uint32_t piece;
        memcpy(&piece, in + 2, 4);
        o2n_puts_over(piece, out, out_bytes);
    }
    __atomic_and_fetch(&g_taken, ~(1u << (uint32_t)(r - g_room)), __ATOMIC_RELEASE);
    add(O2N_UTN_PIECES, 1u);
    add(O2N_UTN_KIB, out_bytes >> 10);
    add(O2N_UTN_US, (uint32_t)((armGetSystemTick() - t0) * 10u / 192u));
    if (!ok) {
        add(O2N_UTN_BAD, 1u);
        O2N_ERR("untight: a piece of %u bytes (%u packed, way 0x%02x) cannot be unpacked: the game's archives are damaged", out_bytes, in_bytes, how);
    }
    return ok;
}
