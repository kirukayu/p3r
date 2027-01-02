/* P3R fork (sf544): the game's files unlocked and unpacked. See o2n/unpack.h. The engine's threads: no heap, no file, no thread storage. */

#include <arm_neon.h>
#include <string.h>
#include <switch.h>

#include "o2n/unpack.h"
#include "o2n/hcz.h"
#include "o2n/hcz.h"
#include "o2n/soundpack.h"
#include "o2n/stubs.h"
#include "o2n/untight.h"

/* libdeflate 1.27 (MIT, third_party/libdeflate), its way out alone, in this file: the working room of one call is ours. */
#include "../../third_party/libdeflate/lib/utils.c"
#include "../../third_party/libdeflate/lib/arm/cpu_features.c"
#include "../../third_party/libdeflate/lib/adler32.c"
#undef DISPATCH
#include "../../third_party/libdeflate/lib/deflate_decompress.c"
#include "../../third_party/libdeflate/lib/zlib_decompress.c"

volatile uint32_t g_o2n_up_on = 3u;
volatile uint32_t g_o2n_up_n[O2N_UP_KINDS][O2N_UPN_N];

static void count(uint32_t kind, uint32_t first, uint64_t bytes, uint64_t ticks)
{
    __atomic_add_fetch(&g_o2n_up_n[kind][first], 1u, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_o2n_up_n[kind][first + 1u], (uint32_t)(bytes >> 10), __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_o2n_up_n[kind][first + 2u], (uint32_t)(ticks * 10u / 192u), __ATOMIC_RELAXED);
}

/* --- AES-256, block by block (ECB), with the processor's instructions ------------------------------------------------- */

#define ROUNDS 14u

/* The table of bytes on each of a word's four. (The instruction also turns the rows; with four columns alike nothing comes of it.) */
static inline uint32_t sub_word(uint32_t x)
{
    return vgetq_lane_u32(vreinterpretq_u32_u8(vaeseq_u8(vreinterpretq_u8_u32(vdupq_n_u32(x)), vdupq_n_u8(0))), 0);
}

/* The rounds' keys, the last first, as the way back wants them. */
static void keys_back(uint8x16_t k[ROUNDS + 1u], const uint8_t *key)
{
    uint32_t w[4u * (ROUNDS + 1u)];
    memcpy(w, key, 32);
    for (uint32_t i = 8, r = 1; i < 4u * (ROUNDS + 1u); i++) {
        uint32_t t = w[i - 1u];
        if (!(i & 7u)) {
            t = sub_word(t);
            t = (t >> 8 | t << 24) ^ r;
            r <<= 1;
        } else if ((i & 7u) == 4u) {
            t = sub_word(t);
        }
        w[i] = w[i - 8u] ^ t;
    }
    for (uint32_t i = 0; i <= ROUNDS; i++) {
        const uint8x16_t v = vreinterpretq_u8_u32(vld1q_u32(w + 4u * (ROUNDS - i)));
        k[i] = i && i < ROUNDS ? vaesimcq_u8(v) : v;
    }
}

static inline uint8x16_t back(uint8x16_t b, const uint8x16_t *k)
{
    for (uint32_t r = 0; r < ROUNDS - 1u; r++) {
        b = vaesimcq_u8(vaesdq_u8(b, k[r]));
    }
    return veorq_u8(vaesdq_u8(b, k[ROUNDS - 1u]), k[ROUNDS]);
}

static void unlock_all(uint8_t *p, uint64_t n, const uint8_t *key)
{
    uint8x16_t k[ROUNDS + 1u];
    keys_back(k, key);
    for (; n >= 128u; n -= 128u, p += 128) { /* eight at a time: the instructions take three clocks and one begins every clock */
        uint8x16_t a = vld1q_u8(p), b = vld1q_u8(p + 16), c = vld1q_u8(p + 32), d = vld1q_u8(p + 48);
        uint8x16_t e = vld1q_u8(p + 64), f = vld1q_u8(p + 80), g = vld1q_u8(p + 96), h = vld1q_u8(p + 112);
        for (uint32_t r = 0; r < ROUNDS - 1u; r++) {
            const uint8x16_t q = k[r];
            a = vaesimcq_u8(vaesdq_u8(a, q));
            b = vaesimcq_u8(vaesdq_u8(b, q));
            c = vaesimcq_u8(vaesdq_u8(c, q));
            d = vaesimcq_u8(vaesdq_u8(d, q));
            e = vaesimcq_u8(vaesdq_u8(e, q));
            f = vaesimcq_u8(vaesdq_u8(f, q));
            g = vaesimcq_u8(vaesdq_u8(g, q));
            h = vaesimcq_u8(vaesdq_u8(h, q));
        }
        const uint8x16_t y = k[ROUNDS - 1u], z = k[ROUNDS];
        vst1q_u8(p, veorq_u8(vaesdq_u8(a, y), z));
        vst1q_u8(p + 16, veorq_u8(vaesdq_u8(b, y), z));
        vst1q_u8(p + 32, veorq_u8(vaesdq_u8(c, y), z));
        vst1q_u8(p + 48, veorq_u8(vaesdq_u8(d, y), z));
        vst1q_u8(p + 64, veorq_u8(vaesdq_u8(e, y), z));
        vst1q_u8(p + 80, veorq_u8(vaesdq_u8(f, y), z));
        vst1q_u8(p + 96, veorq_u8(vaesdq_u8(g, y), z));
        vst1q_u8(p + 112, veorq_u8(vaesdq_u8(h, y), z));
    }
    for (; n >= 16u; n -= 16u, p += 16) {
        vst1q_u8(p, back(vld1q_u8(p), k));
    }
}

typedef void (*Unlock)(uint8_t *data, uint32_t bytes, const uint8_t *key);
static Unlock g_unlock;

static void unlock(uint8_t *data, uint32_t bytes, const uint8_t *key)
{
    static uint32_t known; /* 0: not looked, 1: the same bytes as the game's, 2: not */
    uint32_t is = __atomic_load_n(&known, __ATOMIC_ACQUIRE);
    if (!is && bytes >= 160u) { /* eight at a time, and one by itself */
        uint8_t a[160] __attribute__((aligned(16))), b[160] __attribute__((aligned(16)));
        memcpy(a, data, sizeof(a));
        memcpy(b, data, sizeof(b));
        g_unlock(a, sizeof(a), key);
        unlock_all(b, sizeof(b), key);
        is = memcmp(a, b, sizeof(a)) ? 2u : 1u;
        g_o2n_up_n[O2N_UP_UNLOCK][O2N_UPN_BAD] += is == 2u;
        __atomic_store_n(&known, is, __ATOMIC_RELEASE);
    }
    const uint64_t t0 = armGetSystemTick();
    const bool ours = is == 1u && (g_o2n_up_on & 1u) && !(bytes & 15u);
    if (ours) {
        unlock_all(data, bytes, key);
    } else {
        g_unlock(data, bytes, key);
    }
    count(O2N_UP_UNLOCK, ours ? O2N_UPN_CALLS : O2N_UPN_OWN, bytes, armGetSystemTick() - t0);
}

/* --- zlib ------------------------------------------------------------------------------------------------------------- */

#define ROOMS 8u /* calls at once; the engine has four that unpack for its files and one or two others */
static struct libdeflate_decompressor g_room[ROOMS];
static uint32_t g_taken; /* a bit a room */

typedef uint64_t (*Unpack)(uint64_t format, void *out, int32_t out_bytes, const void *in, int32_t in_bytes, uint32_t flags, int32_t window);
static Unpack g_unpack;

static uint64_t unpack(uint64_t format, void *out, int32_t out_bytes, const void *in, int32_t in_bytes, uint32_t flags, int32_t window)
{
    const uint64_t t0 = armGetSystemTick();
    const uint8_t *const p = in;
    if (in_bytes == 16 && out_bytes > 0 && p[0] == (O2N_STUB_MARK & 255u) && p[1] == (O2N_STUB_MARK >> 8 & 255u) && p[2] == (O2N_STUB_MARK >> 16 & 255u) && p[3] == O2N_STUB_MARK >> 24) { /* (7.32) a shader without the Switch 2's code */
        return o2n_stub_give(out, (uint32_t)out_bytes, p);
    }
    if (out_bytes > 0 && in_bytes > 2 && p[0] == O2N_UT_MARK) { /* (7.32) the builder's own way of packing */
        return o2n_untight(out, (uint32_t)out_bytes, p, (uint32_t)in_bytes) ? 1u : 0u;
    }
    if (out_bytes > 0 && in_bytes > 16 && p[0] == HCZ_MARK) { /* (7.32) and of packing sounds */
        return o2n_soundpack_give(out, (uint32_t)out_bytes, p, (uint32_t)in_bytes) ? 1u : 0u;
    }
    if ((g_o2n_up_on & 2u) && out_bytes > 0 && in_bytes > 6 && (!window || window == 15) && (p[0] & 15u) == 8u && !(((uint32_t)p[0] << 8 | p[1]) % 31u)) { /* zlib's two bytes; whatever else begins so fails at the sum */
        uint32_t t = __atomic_load_n(&g_taken, __ATOMIC_RELAXED), i;
        do {
            i = (uint32_t)__builtin_ctz(~t | 1u << 31);
        } while (i < ROOMS && !__atomic_compare_exchange_n(&g_taken, &t, t | 1u << i, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED));
        if (i < ROOMS) {
            size_t got = 0;
            const enum libdeflate_result r = libdeflate_zlib_decompress(&g_room[i], in, (size_t)in_bytes, out, (size_t)out_bytes, &got);
            __atomic_and_fetch(&g_taken, ~(1u << i), __ATOMIC_RELEASE);
            if (r == LIBDEFLATE_SUCCESS && got == (size_t)out_bytes) {
                count(O2N_UP_UNPACK, O2N_UPN_CALLS, (uint64_t)out_bytes, armGetSystemTick() - t0);
                return 1u;
            }
            __atomic_add_fetch(&g_o2n_up_n[O2N_UP_UNPACK][O2N_UPN_BAD], 1u, __ATOMIC_RELAXED);
        }
    }
    const uint64_t r = g_unpack(format, out, out_bytes, in, in_bytes, flags, window);
    count(O2N_UP_UNPACK, O2N_UPN_OWN, out_bytes > 0 ? (uint64_t)out_bytes : 0u, armGetSystemTick() - t0);
    return r;
}

uint64_t o2n_up_target(uint32_t kind)
{
    return kind == O2N_UP_UNLOCK ? (uint64_t)(uintptr_t)unlock : (uint64_t)(uintptr_t)unpack;
}

void o2n_up_ready(uint32_t kind, uint64_t engine_fn)
{
    if (kind == O2N_UP_UNLOCK) {
        g_unlock = (Unlock)(uintptr_t)engine_fn;
    } else {
        g_unpack = (Unpack)(uintptr_t)engine_fn;
    }
}
