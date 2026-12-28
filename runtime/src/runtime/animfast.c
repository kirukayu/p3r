/*
 * P3R fork (sf182): the game's hottest animation loops, four bones at a time (o2n/animfast.h).
 *
 * Every function here gives the same bits as the game's own code: the same operations in the same order on every number,
 * the same choices for numbers that are not numbers, the same bytes written and no others. What changes is how many bones
 * go through at once, what is read (a pose whose weight is 0 is not) and how early. notes/anim_fast/check.py runs
 * both in an emulator and compares.
 *
 * A bone's transform (FTransform): 0x30 bytes, 0x28 of them used: the rotation (x y z w), the translation at +0x10 and the
 * scale at +0x1c, three numbers each.
 */

#pragma GCC optimize("fp-contract=off") /* a product and a sum stay two roundings where the game has two */

#include <arm_neon.h>
#include <stdbool.h>
#include <stdint.h>

#include "o2n/animfast.h"
#include "o2n/animwork.h"
#include "o2n/hook.h"
#include "o2n/util.h"

#define BONE 0x30u
#define TINY 0x322bcc77u  /* 1e-8: a rotation shorter than this becomes the identity */
#define NONE 0x3727c5acu  /* 1e-5: a pose of this weight or less is not blended in */
#define WHOLE 0x3f7fff58u /* 1 - 1e-5: one of this weight or more replaces the other */

/* TArray, FCompactPose (0x18 bytes), one entry of a blend mask */
typedef struct {
    uint8_t *data;
    int32_t num, max;
} Arr;
typedef struct {
    Arr bones;
    const void *container;
} Pose;
typedef struct {
    int32_t source;
    float weight;
} BoneWeight;
_Static_assert(sizeof(Pose) == 0x18 && sizeof(BoneWeight) == 8, "the game's layouts");

volatile uint32_t g_o2n_anim_on;
/* Where the stubs go back to: per loop behind it (replaced) and to it (the switch is off). */
__attribute__((used)) uint64_t g_o2n_anim_back[3][2];

/* The game's own constants, read as it reads them: at the call. */
static struct {
    const uint8_t *const *ident_at; /* a pointer to the identity rotation (0x78aeae8) */
    const uint8_t *ident;           /* the identity rotation (0x7e03f70) */
    const uint8_t *zero;            /* three numbers (0x7e03e20) */
} g_an;

static inline float32x4_t bits(uint32_t u)
{
    return vreinterpretq_f32_u32(vdupq_n_u32(u));
}

/* 1 / length of four rotations: the game's estimate and its two steps. ok: which of them are long enough. */
static inline float32x4_t inv_len(float32x4_t x, float32x4_t y, float32x4_t z, float32x4_t w, uint32x4_t *ok)
{
    float32x4_t s = vmulq_f32(y, y);
    s = vfmaq_f32(s, x, x);
    s = vfmaq_f32(s, z, z);
    s = vfmaq_f32(s, w, w);
    *ok = vcgeq_f32(s, bits(TINY)); /* not a number: no */
    float32x4_t r = vrsqrteq_f32(s);
    float32x4_t t = vrsqrtsq_f32(vmulq_f32(r, r), s);
    r = vmulq_f32(r, t);
    t = vrsqrtsq_f32(vmulq_f32(r, r), s);
    return vmulq_f32(t, r);
}

/* Four rows into four columns, and back. */
static inline void turn(float32x4_t v[4])
{
    const float32x4_t a = vtrn1q_f32(v[0], v[1]), b = vtrn2q_f32(v[0], v[1]);
    const float32x4_t c = vtrn1q_f32(v[2], v[3]), d = vtrn2q_f32(v[2], v[3]);
    v[0] = vreinterpretq_f32_f64(vtrn1q_f64(vreinterpretq_f64_f32(a), vreinterpretq_f64_f32(c)));
    v[1] = vreinterpretq_f32_f64(vtrn1q_f64(vreinterpretq_f64_f32(b), vreinterpretq_f64_f32(d)));
    v[2] = vreinterpretq_f32_f64(vtrn2q_f64(vreinterpretq_f64_f32(a), vreinterpretq_f64_f32(c)));
    v[3] = vreinterpretq_f32_f64(vtrn2q_f64(vreinterpretq_f64_f32(b), vreinterpretq_f64_f32(d)));
}

static inline float32x4_t ldq(const uint8_t *p)
{
    return vld1q_f32((const float *)(const void *)p);
}

static inline void stq(uint8_t *p, float32x4_t v)
{
    vst1q_f32((float *)(void *)p, v);
}

static inline float32x4_t unit(float32x4_t q, float32x4_t ident)
{
    uint32x4_t ok;
    const float32x4_t r = inv_len(vdupq_laneq_f32(q, 0), vdupq_laneq_f32(q, 1), vdupq_laneq_f32(q, 2), vdupq_laneq_f32(q, 3), &ok);
    return vgetq_lane_u32(ok, 0) ? vmulq_f32(q, r) : ident;
}

/* The game's 0x342fbe0 (152 bytes): every rotation of the array to unit length. */
static void normalize(Arr *a)
{
    int32_t n = a->num;
    if (!n) {
        return;
    }
    uint8_t *p = a->data;
    const float32x4_t ident = ldq(*g_an.ident_at);
    const bool rest = (g_o2n_work_on & O2N_WORK_REST) != 0;
    for (; n >= 4; n -= 4, p += 4u * BONE) {
        __builtin_prefetch(p + 8u * BONE, 1);
        __builtin_prefetch(p + 8u * BONE + 64u, 1);
        __builtin_prefetch(p + 8u * BONE + 128u, 1);
        const float32x4_t q0 = ldq(p), q1 = ldq(p + BONE), q2 = ldq(p + 2u * BONE), q3 = ldq(p + 3u * BONE);
        float32x4_t v[4] = {q0, q1, q2, q3};
        uint32x4_t ok;
        turn(v);
        if (rest) { /* four squared lengths whose reciprocal root comes out as exactly 1: nothing would change */
            float32x4_t s = vmulq_f32(v[1], v[1]);
            s = vfmaq_f32(s, v[0], v[0]);
            s = vfmaq_f32(s, v[2], v[2]);
            s = vfmaq_f32(s, v[3], v[3]);
            if (vmaxvq_u32(vsubq_u32(vreinterpretq_u32_f32(s), vdupq_n_u32(O2N_REST_FROM))) <= 3u) {
                continue;
            }
        }
        const float32x4_t r = inv_len(v[0], v[1], v[2], v[3], &ok);
        float32x4_t a0 = vmulq_laneq_f32(q0, r, 0), a1 = vmulq_laneq_f32(q1, r, 1);
        float32x4_t a2 = vmulq_laneq_f32(q2, r, 2), a3 = vmulq_laneq_f32(q3, r, 3);
        if (__builtin_expect(!vminvq_u32(ok), 0)) {
            a0 = vgetq_lane_u32(ok, 0) ? a0 : ident;
            a1 = vgetq_lane_u32(ok, 1) ? a1 : ident;
            a2 = vgetq_lane_u32(ok, 2) ? a2 : ident;
            a3 = vgetq_lane_u32(ok, 3) ? a3 : ident;
        }
        stq(p, a0);
        stq(p + BONE, a1);
        stq(p + 2u * BONE, a2);
        stq(p + 3u * BONE, a3);
    }
    for (; n > 0; n--, p += BONE) {
        stq(p, unit(ldq(p), ident));
    }
}

void o2n_anim_normalize4(void *pose)
{
    normalize(pose);
}

/* The game's 0x342f280 (92 bytes): every bone to the identity (translation and scale both from the one constant: additive poses). */
static void reset(Arr *a)
{
    const int32_t n = a->num;
    if (!n) {
        return;
    }
    const float32x4_t rot = ldq(g_an.ident);
    uint32_t c[3];
    __builtin_memcpy(c, g_an.zero, sizeof(c));
    const uint32x4_t ts = {c[0], c[1], c[2], c[0]};
    const uint32x2_t s = {c[1], c[2]};
    uint8_t *p = a->data, *const end = p + (int64_t)n * BONE;
    do {
        stq(p, rot);
        vst1q_u32((uint32_t *)(void *)(p + 0x10), ts);
        vst1_u32((uint32_t *)(void *)(p + 0x20), s);
        p += BONE;
    } while (p != end);
}

/* ---- poses blended by weight (0x33b1c60 and, through a table of weight numbers, 0x33b1e80) ---- */

/* One pose times its weight. */
static void scaled(uint8_t *d, const uint8_t *s, uint32_t n, float w)
{
    const float32x4_t k = vdupq_n_f32(w);
    for (uint32_t i = 0; i < n; i++, d += BONE, s += BONE) {
        const float32x4_t q = ldq(s), t = ldq(s + 0x10);
        const float32x2_t e = vld1_f32((const float *)(const void *)(s + 0x20));
        vst1_f32((float *)(void *)(d + 0x20), vmul_f32(vget_low_f32(k), e));
        stq(d, vmulq_f32(k, q));
        stq(d + 0x10, vmulq_f32(k, t));
    }
}

/* One pose times its weight on top of the sum: the rotation the shorter way round. */
static inline void added(uint8_t *d, const uint8_t *s, float32x4_t k)
{
    const float32x4_t q = vmulq_f32(k, ldq(s)), a = ldq(d);
    float32x4_t dot = vdupq_laneq_f32(vmulq_f32(q, a), 1);
    dot = vfmaq_f32(dot, vdupq_laneq_f32(a, 0), vdupq_laneq_f32(q, 0));
    dot = vfmaq_f32(dot, vdupq_laneq_f32(a, 2), vdupq_laneq_f32(q, 2));
    dot = vfmaq_f32(dot, vdupq_laneq_f32(a, 3), vdupq_laneq_f32(q, 3));
    const uint32x4_t less = vcgtq_f32(vdupq_n_f32(0.0f), dot);
    const float32x4_t t = vaddq_f32(vmulq_f32(k, ldq(s + 0x10)), ldq(d + 0x10));
    const float32x2_t e = vadd_f32(vmul_f32(vget_low_f32(k), vld1_f32((const float *)(const void *)(s + 0x20))),
                                   vld1_f32((const float *)(const void *)(d + 0x20)));
    stq(d, vbslq_f32(less, vsubq_f32(a, q), vaddq_f32(q, a)));
    stq(d + 0x10, t);
    vst1_f32((float *)(void *)(d + 0x20), e);
}

static inline float weight_of(const float *w, const int32_t *idx, uint32_t k)
{
    return idx ? w[idx[k]] : w[k];
}

#define BLEND_MOST 8u /* poses of one blend in the short way */

/* Everything the game's two functions do to the bones, up to where they turn to the curves. */
static void blend(const Pose *p, int32_t poses, const float *w, const int32_t *idx, Arr *out)
{
    const uint32_t n = (uint32_t)p[0].bones.num;
    g_o2n_work_count[O2N_WORK_N_ALONE] += poses == 1;
    if (poses == 1 && n && out->num == (int32_t)n && weight_of(w, idx, 0) == 1.0f && (g_o2n_work_on & O2N_WORK_PASS)) {
        g_o2n_work_count[O2N_WORK_N_PASSED]++;
        /* one pose with the whole weight: its memory becomes the result's and the other way round. Both are of the thread's
           stack allocator and live until the evaluation's mark is popped; nobody reads the source behind this call. */
        Arr *const s = (Arr *)(uintptr_t)&p[0].bones;
        const Arr mine = *out;
        *out = *s;
        *s = mine;
        return;
    }
    uint8_t *const d = out->data;
    bool plain = poses >= 2 && (uint32_t)poses <= BLEND_MOST && n < 0x10000u && out->num == (int32_t)n;
    for (int32_t k = 0; plain && k < poses; k++) {
        const uint8_t *s = p[k].bones.data;
        /* the first pose may be the result's own memory; any other overlap goes the game's way, pose after pose */
        plain = (uint32_t)p[k].bones.num == n && (s + (uint64_t)n * BONE <= d || s >= d + (uint64_t)n * BONE || (k == 0 && s == d));
    }
    if (!plain) {
        if (n) {
            scaled(d, p[0].bones.data, n, weight_of(w, idx, 0));
        }
        for (int32_t k = 1; k < poses; k++) {
            const uint32_t m = (uint32_t)p[k].bones.num;
            const float32x4_t v = vdupq_n_f32(m ? weight_of(w, idx, (uint32_t)k) : 0.0f);
            const uint8_t *s = p[k].bones.data;
            for (uint32_t i = 0; i < m; i++) {
                added(d + (uint64_t)i * BONE, s + (uint64_t)i * BONE, v);
            }
        }
        if (poses > 1) {
            normalize(out);
        }
        return;
    }
    if (!n) {
        return;
    }
    const float32x4_t ident = ldq(*g_an.ident_at), zero = vdupq_n_f32(0.0f);
    const uint8_t *src[BLEND_MOST];
    float32x4_t kw[BLEND_MOST];
    for (int32_t k = 0; k < poses; k++) {
        src[k] = p[k].bones.data;
        kw[k] = vdupq_n_f32(weight_of(w, idx, (uint32_t)k));
    }
    uint32_t i = 0;
    for (; i + 4u <= n; i += 4u) {
        const uint64_t at = (uint64_t)i * BONE;
        const uint8_t *s = src[0] + at;
        __builtin_prefetch(s + 8u * BONE);
        __builtin_prefetch(s + 8u * BONE + 64u);
        __builtin_prefetch(s + 8u * BONE + 128u);
        float32x4_t q[4] = {ldq(s), ldq(s + BONE), ldq(s + 2u * BONE), ldq(s + 3u * BONE)};
        float32x4_t t[4], a[4];
        float32x2_t e[4];
        turn(q);
        for (uint32_t b = 0; b < 4u; b++) {
            a[b] = vmulq_f32(kw[0], q[b]);
            t[b] = vmulq_f32(kw[0], ldq(s + b * BONE + 0x10));
            e[b] = vmul_f32(vget_low_f32(kw[0]), vld1_f32((const float *)(const void *)(s + b * BONE + 0x20)));
        }
        for (int32_t k = 1; k < poses; k++) {
            s = src[k] + at;
            __builtin_prefetch(s + 8u * BONE);
            __builtin_prefetch(s + 8u * BONE + 64u);
            __builtin_prefetch(s + 8u * BONE + 128u);
            float32x4_t c[4] = {ldq(s), ldq(s + BONE), ldq(s + 2u * BONE), ldq(s + 3u * BONE)};
            turn(c);
            for (uint32_t b = 0; b < 4u; b++) {
                c[b] = vmulq_f32(kw[k], c[b]);
            }
            float32x4_t dot = vmulq_f32(c[1], a[1]);
            dot = vfmaq_f32(dot, a[0], c[0]);
            dot = vfmaq_f32(dot, a[2], c[2]);
            dot = vfmaq_f32(dot, a[3], c[3]);
            const uint32x4_t less = vcgtq_f32(zero, dot);
            for (uint32_t b = 0; b < 4u; b++) {
                a[b] = vbslq_f32(less, vsubq_f32(a[b], c[b]), vaddq_f32(c[b], a[b]));
                t[b] = vaddq_f32(vmulq_f32(kw[k], ldq(s + b * BONE + 0x10)), t[b]);
                e[b] = vadd_f32(vmul_f32(vget_low_f32(kw[k]), vld1_f32((const float *)(const void *)(s + b * BONE + 0x20))), e[b]);
            }
        }
        uint32x4_t ok;
        const float32x4_t r = inv_len(a[0], a[1], a[2], a[3], &ok);
        for (uint32_t b = 0; b < 4u; b++) {
            a[b] = vmulq_f32(a[b], r);
        }
        turn(a);
        if (__builtin_expect(!vminvq_u32(ok), 0)) {
            a[0] = vgetq_lane_u32(ok, 0) ? a[0] : ident;
            a[1] = vgetq_lane_u32(ok, 1) ? a[1] : ident;
            a[2] = vgetq_lane_u32(ok, 2) ? a[2] : ident;
            a[3] = vgetq_lane_u32(ok, 3) ? a[3] : ident;
        }
        uint8_t *o = d + at;
        for (uint32_t b = 0; b < 4u; b++, o += BONE) {
            stq(o, a[b]);
            stq(o + 0x10, t[b]);
            vst1_f32((float *)(void *)(o + 0x20), e[b]);
        }
    }
    for (; i < n; i++) {
        const uint64_t at = (uint64_t)i * BONE;
        scaled(d + at, src[0] + at, 1, vgetq_lane_f32(kw[0], 0));
        for (int32_t k = 1; k < poses; k++) {
            added(d + at, src[k] + at, kw[k]);
        }
        stq(d + at, unit(ldq(d + at), ident));
    }
}

/* ---- FAnimationRuntime::BlendPosesPerBoneFilter, its loop in local space (0x33b4dd8 to 0x33b6398) ---- */

/* The same into the base pose's own memory, which becomes the result's (nobody reads the base behind this loop, and it is the
   blend's own: a cached base was copied for it). Bones that keep the base cost a look at their weight; bones next to each other
   with the same layer and weight, one decision. */
static void per_bone_in_place(uint8_t *b, uint32_t n, const Pose *ps, const BoneWeight *bw, float *most)
{
    const float none = vgetq_lane_f32(bits(NONE), 0), whole = vgetq_lane_f32(bits(WHOLE), 0);
    const float32x4_t ident = ldq(g_an.ident);
    uint32_t i = 0;
    while (i < n) {
        uint64_t e, x;
        __builtin_memcpy(&e, &bw[i], 8);
        const int32_t src = bw[i].source;
        const float asked = bw[i].weight;
        const float low = vget_lane_f32(vminnm_f32(vdup_n_f32(asked), vdup_n_f32(1.0f)), 0);
        const float w = asked < 0.0f ? 0.0f : low; /* a weight that is no number: 1 */
        const float was = most[src];
        most[src] = was >= w ? was : w;
        uint32_t end = i + 1u;
        const uint64x2_t two = vdupq_n_u64(e);
        while (end + 4u <= n) { /* four at a time as long as they are alike */
            const uint64x2_t p = vceqq_u64(vld1q_u64((const uint64_t *)(const void *)&bw[end]), two);
            const uint64x2_t q = vceqq_u64(vld1q_u64((const uint64_t *)(const void *)&bw[end + 2u]), two);
            if (!vminvq_u32(vreinterpretq_u32_u64(vandq_u64(p, q)))) {
                break;
            }
            end += 4u;
        }
        while (end < n && (__builtin_memcpy(&x, &bw[end], 8), x == e)) {
            end++;
        }
        if (!(w > none)) {
            i = end;
            continue;
        }
        const uint8_t *s = ps[src].bones.data + (uint64_t)i * BONE;
        uint8_t *o = b + (uint64_t)i * BONE;
        if (w >= whole) {
            for (; i < end; i++, o += BONE, s += BONE) {
                __builtin_prefetch(s + 5u * BONE);
                const float32x4_t q = ldq(s), t = ldq(s + 0x10);
                const float32x2_t h = vld1_f32((const float *)(const void *)(s + 0x20));
                stq(o, q);
                stq(o + 0x10, t);
                vst1_f32((float *)(void *)(o + 0x20), h);
            }
            continue;
        }
        const float32x4_t k = vdupq_n_f32(w), rest = vdupq_n_f32(1.0f - w);
        for (; i < end; i++, o += BONE, s += BONE) {
            const float32x4_t sq = ldq(s), bq = ldq(o), bt = ldq(o + 0x10);
            const float32x2_t be = vld1_f32((const float *)(const void *)(o + 0x20));
            const float32x4_t t = vaddq_f32(bt, vmulq_f32(vsubq_f32(ldq(s + 0x10), bt), k));
            const float32x2_t h = vadd_f32(be, vmul_f32(vsub_f32(vld1_f32((const float *)(const void *)(s + 0x20)), be), vget_low_f32(k)));
            float32x4_t dot = vdupq_laneq_f32(vmulq_f32(bq, sq), 1);
            dot = vfmaq_f32(dot, vdupq_laneq_f32(sq, 0), vdupq_laneq_f32(bq, 0));
            dot = vfmaq_f32(dot, vdupq_laneq_f32(sq, 2), vdupq_laneq_f32(bq, 2));
            dot = vfmaq_f32(dot, vdupq_laneq_f32(sq, 3), vdupq_laneq_f32(bq, 3));
            const float32x4_t side = vbslq_f32(vcgeq_f32(dot, vdupq_n_f32(0.0f)), rest, vnegq_f32(rest));
            stq(o, unit(vaddq_f32(vmulq_f32(sq, k), vmulq_f32(bq, side)), ident));
            stq(o + 0x10, t);
            vst1_f32((float *)(void *)(o + 0x20), h);
        }
    }
}

__attribute__((used)) static void per_bone(const Arr *base, const Pose *const *poses, const Arr *weights, const Arr *out, float *most)
{
    const uint32_t n = (uint32_t)base->num;
    if ((g_o2n_work_on & O2N_WORK_INPLACE) && out->num == (int32_t)n && base->data != out->data) {
        Arr *const b = (Arr *)(uintptr_t)base, *const o = (Arr *)(uintptr_t)out;
        g_o2n_work_count[O2N_WORK_N_INPLACE]++;
        const Arr mine = *o;
        *o = *b;
        *b = mine;
        per_bone_in_place(o->data, n, *poses, (const BoneWeight *)(const void *)weights->data, most);
        return;
    }
    const float32x2_t one = vdup_n_f32(1.0f);
    const float none = vgetq_lane_f32(bits(NONE), 0), whole = vgetq_lane_f32(bits(WHOLE), 0);
    const float32x4_t ident = ldq(g_an.ident);
    const BoneWeight *bw = (const BoneWeight *)(const void *)weights->data;
    const uint8_t *const b0 = base->data;
    const Pose *const ps = *poses;
    uint8_t *const o0 = out->data;
    for (uint32_t i = 0; i < n; i++) {
        const uint64_t at = (uint64_t)i * BONE;
        const int32_t src = bw[i].source;
        const float asked = bw[i].weight;
        /* the lesser of the weight and 1 (a weight that is no number: 1), and 0 for one below 0 */
        const float low = vget_lane_f32(vminnm_f32(vdup_n_f32(asked), one), 0);
        const float w = asked < 0.0f ? 0.0f : low;
        const float was = most[src];
        most[src] = was >= w ? was : w;
        uint8_t *const o = o0 + at;
        const uint8_t *const b = b0 + at;
        if (i + 4u < n) {
            __builtin_prefetch(o + 4u * BONE, 1);
            const float next = bw[i + 4u].weight;
            if (next > none) {
                __builtin_prefetch(ps[bw[i + 4u].source].bones.data + at + 4u * BONE);
            }
            if (!(next >= whole)) {
                __builtin_prefetch(b + 4u * BONE);
            }
        }
        if (!(w > none) || w >= whole) { /* one of the two alone (a weight that is no number: the base) */
            const uint8_t *const s = w > none ? ps[src].bones.data + at : b;
            const float32x4_t q = ldq(s), t = ldq(s + 0x10);
            const float32x2_t e = vld1_f32((const float *)(const void *)(s + 0x20));
            stq(o, q);
            stq(o + 0x10, t);
            vst1_f32((float *)(void *)(o + 0x20), e);
            continue;
        }
        const uint8_t *const s = ps[src].bones.data + at;
        const float32x4_t k = vdupq_n_f32(w);
        const float32x4_t sq = ldq(s), bq = ldq(b), bt = ldq(b + 0x10);
        const float32x2_t be = vld1_f32((const float *)(const void *)(b + 0x20));
        const float32x4_t t = vaddq_f32(bt, vmulq_f32(vsubq_f32(ldq(s + 0x10), bt), k));
        const float32x2_t e = vadd_f32(be, vmul_f32(vsub_f32(vld1_f32((const float *)(const void *)(s + 0x20)), be), vget_low_f32(k)));
        float32x4_t dot = vdupq_laneq_f32(vmulq_f32(bq, sq), 1);
        dot = vfmaq_f32(dot, vdupq_laneq_f32(sq, 0), vdupq_laneq_f32(bq, 0));
        dot = vfmaq_f32(dot, vdupq_laneq_f32(sq, 2), vdupq_laneq_f32(bq, 2));
        dot = vfmaq_f32(dot, vdupq_laneq_f32(sq, 3), vdupq_laneq_f32(bq, 3));
        const float32x4_t rest = vsubq_f32(vdupq_n_f32(1.0f), k);
        /* the shorter way round; a product that is no number counts as below 0 */
        const float32x4_t side = vbslq_f32(vcgeq_f32(dot, vdupq_n_f32(0.0f)), rest, vnegq_f32(rest));
        const float32x4_t q = vaddq_f32(vmulq_f32(sq, k), vmulq_f32(bq, side));
        stq(o, unit(q, ident));
        stq(o + 0x10, t);
        vst1_f32((float *)(void *)(o + 0x20), e);
    }
}

/* ---- the way in ---- */

static void (*g_own_normalize)(Arr *), (*g_own_reset)(Arr *); /* the game's own (their trampolines) */

static void normalize_in(Arr *a)
{
    if (g_o2n_anim_on & O2N_ANIM_NORMALIZE) {
        normalize(a);
    } else {
        g_own_normalize(a);
    }
}

static void reset_in(Arr *a)
{
    if (g_o2n_anim_on & O2N_ANIM_RESET) {
        reset(a);
    } else {
        g_own_reset(a);
    }
}

__attribute__((used)) static void blend_plain(const Pose *p, int32_t poses, const float *w, Arr *out)
{
    blend(p, poses, w, 0, out);
}

__attribute__((used)) static void blend_indexed(const Pose *p, int32_t poses, const float *w, Arr *out, const int32_t *idx)
{
    blend(p, poses, w, idx, out);
}

/* Jumped to in front of a loop, inside of a function of the game (x16 and x17 are free there). What the function still needs
   behind the loop sits in registers that a call keeps (x19 to x29, d8 to d15) or on its stack, x30 too: the way past the loop
   ends in a call itself. The instruction whose place the jump took is run here. */
extern const char o2n_anim_stub_plain[], o2n_anim_stub_indexed[], o2n_anim_stub_mask[];
__asm__(".text\n.balign 16\n"
        ".macro ANIM_OFF bit\n"
        "    adrp x16, g_o2n_anim_on\n"
        "    ldr w16, [x16, #:lo12:g_o2n_anim_on]\n"
        "    tbz w16, #\\bit, 1f\n"
        ".endm\n"
        ".macro ANIM_BACK slot\n"
        "    adrp x16, g_o2n_anim_back\n"
        "    add x16, x16, #:lo12:g_o2n_anim_back\n"
        "    ldr x16, [x16, #(\\slot * 8)]\n"
        "    br x16\n"
        ".endm\n"
        /* 0x33b1ca4: ldp x8, x24, [x9]; x0 poses, w1 how many, x19 weights, x8 the result */
        ".global o2n_anim_stub_plain\n.hidden o2n_anim_stub_plain\n.type o2n_anim_stub_plain, %function\no2n_anim_stub_plain:\n"
        "    ldp x8, x24, [x9]\n"
        "    ANIM_OFF 2\n"
        "    mov x2, x19\n"
        "    mov x3, x8\n"
        "    bl blend_plain\n"
        "    ANIM_BACK 0\n"
        "1:  ANIM_BACK 1\n"
        /* 0x33b1ecc: ldr x24, [x9, #0x10]; the same, x23 the table of weight numbers */
        ".global o2n_anim_stub_indexed\n.hidden o2n_anim_stub_indexed\n.type o2n_anim_stub_indexed, %function\no2n_anim_stub_indexed:\n"
        "    ldr x24, [x9, #0x10]\n"
        "    ANIM_OFF 2\n"
        "    mov x2, x19\n"
        "    mov x3, x8\n"
        "    mov x4, x23\n"
        "    bl blend_indexed\n"
        "    ANIM_BACK 2\n"
        "1:  ANIM_BACK 3\n"
        /* 0x33b4dd8: ldr x19, [x25, #0x10]; x25 the base pose, x20 the poses, x29 - 0x48 the mask, x29 - 0x68 the result, x28 the
           largest weights */
        ".global o2n_anim_stub_mask\n.hidden o2n_anim_stub_mask\n.type o2n_anim_stub_mask, %function\no2n_anim_stub_mask:\n"
        "    ldr x19, [x25, #0x10]\n"
        "    ANIM_OFF 3\n"
        "    mov x0, x25\n"
        "    mov x1, x20\n"
        "    ldur x2, [x29, #-0x48]\n"
        "    ldur x3, [x29, #-0x68]\n"
        "    ldr x4, [x28]\n"
        "    bl per_bone\n"
        "    ANIM_BACK 4\n"
        "1:  ANIM_BACK 5\n");

/* main.elf's offsets: the place, the word there, and for a loop where to go on behind it. */
static const struct {
    uint32_t at, word, behind;
} k_place[5] = {
    {0x342fbe0, 0xb9800809, 0}, /* ldrsw x9, [x0, #8] */
    {0x342f280, 0xb980080a, 0}, /* ldrsw x10, [x0, #8] */
    {0x33b1ca4, 0xa9406128, 0x33b1dd8},
    {0x33b1ecc, 0xf9400938, 0x33b200c},
    {0x33b4dd8, 0xf9400b33, 0x33b6398},
};

uint64_t o2n_anim_reserve_words(void)
{
    return 5u * (o2n_hook_reserve_words(1) + O2N_WRAP_WORDS);
}

bool o2n_anim_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz)
{
    for (uint32_t k = 0; k < 5u; k++) {
        const uint64_t off = k_place[k].at + O2N_ANIM_DELTA;
        const uint32_t have = off + 4u <= text_size ? o2n_rd32(img + off) : 0;
        if (have != k_place[k].word) {
            o2n_snprintf(err, errsz, "0x%08x at +0x%lx, not 0x%08x", have, (unsigned long)off, k_place[k].word);
            return false;
        }
    }
    if (t->patch_used + o2n_anim_reserve_words() > t->patch_cap) {
        o2n_snprintf(err, errsz, "patch area full");
        return false;
    }
    const uint64_t main_at = at + O2N_ANIM_DELTA;
    g_an.ident_at = (const uint8_t *const *)(uintptr_t)(main_at + O2N_ANIM_IDENT_AT);
    g_an.ident = (const uint8_t *)(uintptr_t)(main_at + O2N_ANIM_IDENT);
    g_an.zero = (const uint8_t *)(uintptr_t)(main_at + O2N_ANIM_ZERO);
    g_o2n_anim_on = on;
    static const char *const stub[3] = {o2n_anim_stub_plain, o2n_anim_stub_indexed, o2n_anim_stub_mask};
    for (uint32_t k = 0; k < 5u; k++) {
        const uint64_t off = k_place[k].at + O2N_ANIM_DELTA;
        uint64_t own = 0;
        bool ok;
        if (k < 2u) {
            const uint64_t to = (uint64_t)(uintptr_t)(k ? reset_in : normalize_in);
            ok = o2n_hook_install_wrap_at(img, text_size, at, t, off, to, &own, err, errsz);
            if (k) {
                g_own_reset = (void (*)(Arr *))(uintptr_t)own;
            } else {
                g_own_normalize = (void (*)(Arr *))(uintptr_t)own;
            }
        } else {
            g_o2n_anim_back[k - 2u][0] = main_at + k_place[k].behind;
            g_o2n_anim_back[k - 2u][1] = main_at + k_place[k].at + 4u;
            ok = o2n_hook_install_at(img, text_size, at, t, off, 0, (uint64_t)(uintptr_t)stub[k - 2u], err, errsz);
        }
        if (!ok) { /* the words were there and there is room: a branch out of range, before anything was written */
            return false;
        }
    }
    return true;
}
