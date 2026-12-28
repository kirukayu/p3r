/*
 * P3R fork: more of the workers' animation time (o2n/animwork.h), the second part of animfast.c.
 *
 * What the Cortex-A57 is slow at is not the arithmetic: its two vector pipes are 64 bits wide, so four bones at a time win little
 * over the game's code. Won is what need not be done at all (animfast.c has the first three, asked by the same switch):
 *   1  a pose blended alone with the weight 1 is handed on, not multiplied by 1
 *   2  FAnimNode_LayeredBoneBlend reads a layer's cached pose where it lies instead of from a copy of its own
 *   4  an additive pose whose bones are the identity leaves rotations of unit length alone, and the two normalisations
 *      the engine does behind it are looked at once
 *   8  the layered blend writes into its base pose: bones no layer touches are not copied
 *  16  a rotation that a normalisation would multiply by exactly 1 is not written again
 *  32  the per-track decompression without a call, 20 saved registers and calls into libm for every track
 * The numbers are the game's own to the bit (one named exception: which not-a-number comes out of two); check.py.
 *
 * Threads: these run on the workers and now and then on the game thread, several at once. Nothing is kept between calls: all is on
 * the stack or in the memory the caller handed over, which belongs to the thread's evaluation.
 */

#pragma GCC optimize("fp-contract=off", "no-tree-loop-distribute-patterns") /* two roundings where the game has two; no memset */

#include <arm_neon.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "o2n/animwork.h"
#include "o2n/hook.h"
#include "o2n/util.h"

#define BONE 0x30u
#define TINY 0x322bcc77u  /* 1e-8 */
#define NONE 0x3727c5acu  /* 1e-5 */
#define WHOLE 0x3f7fff58u /* 1 - 1e-5 */

typedef struct {
    uint8_t *data;
    int32_t num, max;
} Arr;
typedef struct {
    Arr bones;
    const uint8_t *container;
} Pose;

volatile uint32_t g_o2n_work_on;
/* a cache line of its own: every worker adds here, and the switch and g_aw next to it are read all the time */
volatile uint32_t g_o2n_work_count[O2N_WORK_LINE] __attribute__((aligned(64)));
__attribute__((used)) uint64_t g_o2n_work_back[3][2]; /* behind the replaced code, and to it (off) */

/* The game's own constants: pointers it keeps in its data, read at the call as it does. */
static struct {
    const uint8_t *const *ident_at; /* 0x78aeae8 -> the identity rotation */
    const uint8_t *const *zero_at;  /* 0x78aea28 -> three zeros */
    const uint8_t *const *one_at;   /* 0x78aeaf0 -> three ones */
    const uint8_t *ident;           /* 0x7e03f70 */
    const uint8_t *zero;            /* 0x7e03e20 */
    const uint8_t *signs;           /* 0x85c15d0: the quaternion product's three sign vectors */
    uint64_t use_eval, save_eval;   /* FAnimNode_UseCachedPose / SaveCachedPose::Evaluate_AnyThread */
} g_aw;

static void (*g_own_copy)(Pose *, const Pose *);
static void (*g_own_link)(const void *, void *);
static void (*g_own_rot)(void *, Arr *, const Arr *, const void *), (*g_own_trans)(void *, Arr *, const Arr *, const void *);
static void (*g_own_scale)(void *, Arr *, const Arr *, const void *);
static void (*g_own_accum)(void *, void *, uint32_t, float); /* 0x33b3da8: both poses, their curves and attributes */
static void (*g_own_curves)(void *, const void *, float);    /* 0x33b4380 */
static void (*g_own_attrs)(const void *, void *, float);     /* 0x3430dc0 */
static void (*g_own_unit)(Arr *);                       /* 0x342fbe0, as it is hooked or not */
static void (*g_own_one_rot)(uint8_t *, const void *, int32_t), (*g_own_one_trans)(uint8_t *, const void *, int32_t);
static void (*g_own_one_scale)(uint8_t *, const void *, int32_t);

static inline float32x4_t bits(uint32_t u)
{
    return vreinterpretq_f32_u32(vdupq_n_u32(u));
}

static inline float32x4_t ldq(const void *p)
{
    return vld1q_f32((const float *)p);
}

static inline void stq(void *p, float32x4_t v)
{
    vst1q_f32((float *)p, v);
}

static inline float32x2_t ldd(const void *p)
{
    return vld1_f32((const float *)p);
}

static inline void std2(void *p, float32x2_t v)
{
    vst1_f32((float *)p, v);
}

static inline uint32_t rd32(const uint8_t *p)
{
    uint32_t v;
    __builtin_memcpy(&v, p, 4);
    return v;
}

static inline uint32_t rd16(const uint8_t *p)
{
    uint16_t v;
    __builtin_memcpy(&v, p, 2);
    return v;
}

static inline float rdf(const uint8_t *p)
{
    float v;
    __builtin_memcpy(&v, p, 4);
    return v;
}

static inline const uint8_t *rdp(const uint8_t *p)
{
    const uint8_t *v;
    __builtin_memcpy(&v, p, 8);
    return v;
}

static inline float fbits(uint32_t u)
{
    return vget_lane_f32(vreinterpret_f32_u32(vdup_n_u32(u)), 0);
}

static inline float root(float x)
{
    __asm__("fsqrt %s0, %s0" : "+w"(x));
    return x;
}

/* 1 / length of four rotations, the game's estimate and its two steps; ok: long enough (not a number: no). */
static inline float32x4_t inv_len(float32x4_t x, float32x4_t y, float32x4_t z, float32x4_t w, uint32x4_t *ok)
{
    float32x4_t s = vmulq_f32(y, y);
    s = vfmaq_f32(s, x, x);
    s = vfmaq_f32(s, z, z);
    s = vfmaq_f32(s, w, w);
    *ok = vcgeq_f32(s, bits(TINY));
    float32x4_t r = vrsqrteq_f32(s);
    r = vmulq_f32(r, vrsqrtsq_f32(vmulq_f32(r, r), s));
    return vmulq_f32(vrsqrtsq_f32(vmulq_f32(r, r), s), r);
}

static inline void turn(float32x4_t v[4])
{
    const float32x4_t a = vtrn1q_f32(v[0], v[1]), b = vtrn2q_f32(v[0], v[1]);
    const float32x4_t c = vtrn1q_f32(v[2], v[3]), d = vtrn2q_f32(v[2], v[3]);
    v[0] = vreinterpretq_f32_f64(vtrn1q_f64(vreinterpretq_f64_f32(a), vreinterpretq_f64_f32(c)));
    v[1] = vreinterpretq_f32_f64(vtrn1q_f64(vreinterpretq_f64_f32(b), vreinterpretq_f64_f32(d)));
    v[2] = vreinterpretq_f32_f64(vtrn2q_f64(vreinterpretq_f64_f32(a), vreinterpretq_f64_f32(c)));
    v[3] = vreinterpretq_f32_f64(vtrn2q_f64(vreinterpretq_f64_f32(b), vreinterpretq_f64_f32(d)));
}

static inline float32x4_t length2(const float32x4_t q[4])
{
    float32x4_t s = vmulq_f32(q[1], q[1]);
    s = vfmaq_f32(s, q[0], q[0]);
    s = vfmaq_f32(s, q[2], q[2]);
    return vfmaq_f32(s, q[3], q[3]);
}

/* Are these squared lengths among the four numbers (1 - 2 to 1 + 1 of the last place) for which the estimate and its two steps
   give exactly 1? Then the normalisation changes no bit. */
static inline bool at_rest(float32x4_t s)
{
    return vmaxvq_u32(vsubq_u32(vreinterpretq_u32_f32(s), vdupq_n_u32(O2N_REST_FROM))) <= 3u;
}

/* Four rotations (columns) to unit length; those too short become id (columns). */
static inline void unit4(float32x4_t q[4], const float32x4_t id[4])
{
    uint32x4_t ok;
    const float32x4_t r = inv_len(q[0], q[1], q[2], q[3], &ok);
    q[0] = vmulq_f32(q[0], r);
    q[1] = vmulq_f32(q[1], r);
    q[2] = vmulq_f32(q[2], r);
    q[3] = vmulq_f32(q[3], r);
    if (__builtin_expect(!vminvq_u32(ok), 0)) {
        for (uint32_t k = 0; k < 4u; k++) {
            q[k] = vbslq_f32(ok, q[k], id[k]);
        }
    }
}

static inline void columns(const uint8_t *q, float32x4_t c[4])
{
    const float32x4_t v = ldq(q);
    c[0] = vdupq_laneq_f32(v, 0);
    c[1] = vdupq_laneq_f32(v, 1);
    c[2] = vdupq_laneq_f32(v, 2);
    c[3] = vdupq_laneq_f32(v, 3);
}

/* a times b (VectorQuaternionMultiply2), four at a time: the same products and the same order of the sums. */
static inline void times4(float32x4_t r[4], const float32x4_t a[4], const float32x4_t b[4])
{
    float32x4_t x = vmulq_f32(b[0], a[3]), y = vmulq_f32(b[1], a[3]), z = vmulq_f32(b[2], a[3]), w = vmulq_f32(b[3], a[3]);
    x = vaddq_f32(x, vmulq_f32(b[3], a[0]));
    y = vsubq_f32(y, vmulq_f32(b[2], a[0]));
    z = vaddq_f32(z, vmulq_f32(b[1], a[0]));
    w = vsubq_f32(w, vmulq_f32(b[0], a[0]));
    x = vaddq_f32(x, vmulq_f32(b[2], a[1]));
    y = vaddq_f32(y, vmulq_f32(b[3], a[1]));
    z = vsubq_f32(z, vmulq_f32(b[0], a[1]));
    w = vsubq_f32(w, vmulq_f32(b[1], a[1]));
    r[0] = vsubq_f32(x, vmulq_f32(b[1], a[2]));
    r[1] = vaddq_f32(y, vmulq_f32(b[0], a[2]));
    r[2] = vaddq_f32(z, vmulq_f32(b[3], a[2]));
    r[3] = vsubq_f32(w, vmulq_f32(b[2], a[2]));
}

/* The sign vectors are written by a static constructor of the game: the four-wide product has them built in. */
static bool signs_are(const uint8_t *at)
{
    static const uint32_t want[12] = {0x3f800000, 0xbf800000, 0x3f800000, 0xbf800000, 0x3f800000, 0x3f800000,
                                      0xbf800000, 0xbf800000, 0xbf800000, 0x3f800000, 0x3f800000, 0xbf800000};
    uint32x4_t d = veorq_u32(vld1q_u32((const uint32_t *)(const void *)at), vld1q_u32(want));
    d = vorrq_u32(d, veorq_u32(vld1q_u32((const uint32_t *)(const void *)(at + 16)), vld1q_u32(want + 4)));
    d = vorrq_u32(d, veorq_u32(vld1q_u32((const uint32_t *)(const void *)(at + 32)), vld1q_u32(want + 8)));
    return !vmaxvq_u32(d);
}

/* ---- 2: a cached pose read where it lies ---- */

#define LENT INT32_MIN /* max of a pose that wants the address, not a copy */

/* 0x33b35a0, FCompactPose::CopyBonesFrom: called from one place, the end of FAnimNode_SaveCachedPose::Evaluate_AnyThread. */
static void copy_in(Pose *d, const Pose *s)
{
    if (d->bones.max == LENT) {
        *d = *s;
        return;
    }
    g_own_copy(d, s);
}

/* FPoseLink::Evaluate for a layer of a FAnimNode_LayeredBoneBlend (blend: the node) that blends in local space: it only reads the
   layers. link: {.., node}; ctx: FPoseContext, its pose at +8. Cached poses lie in the thread's stack allocator until the whole
   evaluation is over. */
__attribute__((used)) static void link_in(const uint8_t *link, uint8_t *ctx, const uint8_t *blend)
{
    const uint8_t *n = rdp(link + 8);
    g_o2n_work_count[O2N_WORK_N_LAYERS]++;
    if ((g_o2n_work_on & O2N_WORK_LEND) && n && !blend[0x50] && !blend[0x51] && rdp(rdp(n) + 0x18) == (const uint8_t *)(uintptr_t)g_aw.use_eval) {
        const uint8_t *s = rdp(n + 0x18); /* the node of UseCachedPose's own link (+0x10) */
        if (s && rdp(rdp(s) + 0x18) == (const uint8_t *)(uintptr_t)g_aw.save_eval) {
            g_o2n_work_count[O2N_WORK_N_LENT]++;
            ((Pose *)(void *)(ctx + 8))->bones.max = LENT; /* taken back by copy_in at the end of that very call */
        }
    }
    g_own_link(link, ctx);
}

/* ---- 4: an additive pose on top, in local space ---- */

typedef struct {
    float32x4_t w, rest, id[4], zero_t, one;
    float32x2_t wd, zero_d, one_d;
    bool part;
} Add;

/* What 0x33b4020 does to four bones, and NormalizeRotations twice. */
static void add4(uint8_t *b, const uint8_t *a, const Add *k)
{
    float32x4_t rot[4] = {ldq(b), ldq(b + BONE), ldq(b + 2u * BONE), ldq(b + 3u * BONE)};
    float32x4_t q[4] = {ldq(a), ldq(a + BONE), ldq(a + 2u * BONE), ldq(a + 3u * BONE)};
    turn(rot);
    turn(q);
    bool write = false;
    if (k->part) {
        float32x4_t dot = vmulq_f32(q[1], k->id[1]);
        dot = vfmaq_f32(dot, q[0], k->id[0]);
        dot = vfmaq_f32(dot, q[2], k->id[2]);
        dot = vfmaq_f32(dot, q[3], k->id[3]);
        const float32x4_t side = vbslq_f32(vcgeq_f32(dot, vdupq_n_f32(0.0f)), k->rest, vnegq_f32(k->rest));
        for (uint32_t c = 0; c < 4u; c++) {
            q[c] = vaddq_f32(vmulq_f32(q[c], k->w), vmulq_f32(k->id[c], side));
        }
        if (!at_rest(length2(q))) {
            unit4(q, k->id);
        }
    } else {
        for (uint32_t c = 0; c < 4u; c++) {
            q[c] = vmulq_f32(q[c], k->w);
        }
    }
    const uint32x4_t turns = vcltq_f32(vmulq_f32(q[3], q[3]), vdupq_n_f32(1.0f)); /* not a number: no */
    if (vmaxvq_u32(turns)) {
        float32x4_t r[4];
        times4(r, q, rot);
        for (uint32_t c = 0; c < 4u; c++) {
            rot[c] = vbslq_f32(turns, r[c], rot[c]);
        }
        write = true;
    }
    for (uint32_t i = 0; i < 2u && !at_rest(length2(rot)); i++) {
        unit4(rot, k->id);
        write = true;
    }
    if (write) {
        turn(rot);
        stq(b, rot[0]);
        stq(b + BONE, rot[1]);
        stq(b + 2u * BONE, rot[2]);
        stq(b + 3u * BONE, rot[3]);
    }
    for (uint32_t i = 0; i < 4u; i++, a += BONE, b += BONE) {
        float32x4_t t = ldq(a + 0x10);
        float32x2_t s = ldd(a + 0x20);
        const float32x4_t bt = ldq(b + 0x10);
        const float32x2_t bs = ldd(b + 0x20);
        if (k->part) {
            t = vaddq_f32(k->zero_t, vmulq_f32(vsubq_f32(t, k->zero_t), k->w));
            s = vadd_f32(k->zero_d, vmul_f32(vsub_f32(s, k->zero_d), k->wd));
        } else {
            t = vmulq_f32(t, k->w);
            s = vmul_f32(s, k->wd);
        }
        t = vaddq_f32(t, vcopyq_laneq_f32(bt, 3, k->one, 0));            /* the scale's first number: 1 + it, ... */
        t = vmulq_f32(t, vcopyq_laneq_f32(vdupq_n_f32(1.0f), 3, bt, 3)); /* ... times the base's; the translation times 1 */
        s = vmul_f32(vadd_f32(k->one_d, s), bs);
        stq(b + 0x10, t);
        std2(b + 0x20, s);
    }
}

/* Nothing on top of these four: additive bones that are the identity to the bit (weight 1), base rotations that a normalisation
   leaves as they are, and no -0 in a translation (-0 + 0 is 0). */
static inline bool nothing4(const uint8_t *b, const uint8_t *a)
{
    uint64_t any = 0;
    for (uint32_t i = 0; i < 4u; i++) {
        uint64_t v[3];
        __builtin_memcpy(v, a + i * BONE + 0xc, 16);     /* the rotation's w and the translation */
        __builtin_memcpy(v + 2, a + i * BONE + 0x1c, 8); /* the scale's first two */
        any |= (v[0] ^ 0x3f800000u) | v[1] | v[2] | rd32(a + i * BONE + 0x24);
    }
    if (any) {
        return false;
    }
    float32x4_t r[4] = {ldq(b), ldq(b + BONE), ldq(b + 2u * BONE), ldq(b + 3u * BONE)};
    turn(r);
    const uint32x4_t minus = vdupq_n_u32(0x80000000u);
    uint32x4_t off = vcgtq_u32(vsubq_u32(vreinterpretq_u32_f32(length2(r)), vdupq_n_u32(O2N_REST_FROM)), vdupq_n_u32(3u));
    for (uint32_t i = 0; i < 4u; i++) { /* the fourth number is the scale's first: a -0 there only costs the shortcut */
        off = vorrq_u32(off, vceqq_u32(vreinterpretq_u32_f32(ldq(b + i * BONE + 0x10)), minus));
    }
    return !vmaxvq_u32(off);
}

/* In place of the call at 0x2e0624c (FAnimNode_ApplyAdditive: AccumulateAdditivePose, local space) and the NormalizeRotations
   behind it. base, add: FAnimationPoseData {pose, curve, attributes}. */
__attribute__((used)) static void accumulate_in(Pose **base, Pose **add, float w)
{
    const uint32_t n = (uint32_t)base[0]->bones.num;
    if (!(w > fbits(NONE)) || !signs_are(g_aw.signs)) {
        g_own_accum(base, add, 1, w);
        g_own_unit(&base[0]->bones);
        return;
    }
    uint8_t *const b0 = base[0]->bones.data;
    const uint8_t *const a0 = add[0]->bones.data;
    Add k;
    columns(*g_aw.ident_at, k.id);
    k.part = !(w >= fbits(WHOLE));
    k.w = vdupq_n_f32(w);
    k.wd = vdup_n_f32(w);
    k.rest = vdupq_n_f32(1.0f - w);
    const uint8_t *const z = *g_aw.zero_at, *const o = *g_aw.one_at;
    const uint32x4_t zv = {rd32(z), rd32(z + 4), rd32(z + 8), rd32(z)};
    k.zero_t = vreinterpretq_f32_u32(zv);
    k.zero_d = ldd(z + 4);
    k.one = vdupq_n_f32(rdf(o));
    k.one_d = ldd(o + 4);
    const bool whole = w == 1.0f && vaddvq_f32(k.one) == 4.0f && vaddv_f32(k.one_d) == 2.0f;
    uint32_t i = 0, still = 0;
    for (; i + 4u <= n; i += 4u) {
        const uint64_t at = (uint64_t)i * BONE;
        __builtin_prefetch(a0 + at + 8u * BONE);
        __builtin_prefetch(a0 + at + 8u * BONE + 64u);
        __builtin_prefetch(a0 + at + 8u * BONE + 128u);
        if (whole && nothing4(b0 + at, a0 + at)) {
            still++;
        } else {
            add4(b0 + at, a0 + at, &k);
        }
    }
    g_o2n_work_count[O2N_WORK_N_ADDED] += n / 4u;
    g_o2n_work_count[O2N_WORK_N_STILL] += still;
    if (i < n) { /* the last one to three through the four-wide code from a copy, filled up */
        uint8_t fb[4u * BONE] __attribute__((aligned(16))), fa[4u * BONE] __attribute__((aligned(16)));
        for (uint32_t c = 0; c < 4u; c++) {
            const uint64_t at = (uint64_t)(i + c < n ? i + c : n - 1u) * BONE;
            for (uint32_t h = 0; h < BONE; h += 8u) {
                std2(fb + c * BONE + h, h < 0x28u ? ldd(b0 + at + h) : vdup_n_f32(0));
                std2(fa + c * BONE + h, h < 0x28u ? ldd(a0 + at + h) : vdup_n_f32(0));
            }
        }
        add4(fb, fa, &k);
        for (uint32_t c = 0; i + c < n; c++) {
            for (uint32_t h = 0; h < 0x28u; h += 8u) {
                std2(b0 + (uint64_t)(i + c) * BONE + h, ldd(fb + c * BONE + h));
            }
        }
    }
    g_own_curves(base[1], add[1], w);
    g_own_attrs(add[2], base[2], w);
}

/* ---- 32: AEFPerTrackCompressionCodec ---- */

/* FAnimSequenceDecompressionContext: +4 step interpolation (1), +0x10 the data, +0x1c where in it (0 to 1).
   The data: +8 how many frames, +0x10 the tracks' offsets, +0x20 the scales', +0x30 how many offsets a scale track, +0x38 the bytes. */
static const uint8_t k_size[8] = {4, 4, 2, 4, 4, 4, 0, 4};
static const uint8_t k_parts[8][8] = {{4, 4, 4, 4, 4, 4, 4, 4}, {3, 1, 1, 2, 1, 2, 2, 3}, {3, 1, 1, 2, 1, 2, 2, 3}, {6, 2, 2, 4, 2, 4, 4, 6},
                                      {1, 1, 1, 1, 1, 1, 1, 1}, {1, 1, 1, 1, 1, 1, 1, 1}, {0, 0, 0, 0, 0, 0, 0, 0}, {4, 0, 0, 0, 4, 0, 0, 0}};

typedef struct {
    const uint8_t *head, *one, *two; /* the ranges behind the header, the two keys */
    uint32_t fmt, has;
    float alpha;
    bool same;
} Keys;

typedef struct {
    int32_t a;
    float alpha;
} Found;

/* A track with keys at frames of its own: their numbers stand in a table behind the keys, a byte or two each. */
static __attribute__((noinline)) Found by_table(const uint8_t *tab, float pos, bool step, int32_t frames, int32_t last)
{
    const float f = pos * (float)(frames - 1);
    const int32_t w0 = (int32_t)f, g = (int32_t)(pos * (float)last);
    int32_t want = w0 < frames - 2 ? w0 : frames - 2;
    want = w0 < 0 ? 0 : want;
    int32_t a = g < last ? g : last;
    a = g < 0 ? 0 : a;
    const bool wide = frames >= 256;
#define FRAME(i) (wide ? (int32_t)((const uint16_t *)(const void *)tab)[i] : (int32_t)tab[i])
    if (want < FRAME(a)) {
        for (;;) {
            if (a < 2) {
                a = 0;
                break;
            }
            a--;
            if (!(want < FRAME(a))) {
                break;
            }
        }
    } else {
        while (a < last && FRAME(a + 1) <= want) {
            a++;
        }
        a = a > last ? last : a;
    }
    Found r = {a, 0.0f};
    if (!step) {
        const int32_t fa = FRAME(a), d = FRAME(a < last ? a + 1 : last) - fa;
        r.alpha = (f - (float)fa) / (float)(d > 1 ? d : 1);
    }
#undef FRAME
    return r;
}

/* Where a track's two keys are and how far between them. False: a format the game reports. */
static inline __attribute__((always_inline)) bool keys_of(const uint8_t *t, float pos, bool step, int32_t frames, Keys *k)
{
    const uint32_t h = rd32(t);
    const uint32_t fmt = h >> 28, has = (h >> 24) & 7u, num = h & 0xffffffu;
    if (fmt - 1u > 5u) {
        return false;
    }
    const int32_t parts = fmt == 3u ? 1 : k_parts[fmt][has];
    const uint32_t fixed = fmt == 3u ? (uint32_t)k_parts[3][has] << 2 : 0;
    const int64_t stride = (int64_t)parts * k_size[fmt];
    const uint8_t *const keys = t + 4 + fixed;
    int32_t a = 0, b = 0;
    float al = 0.0f;
    if (num > 1u && !(pos <= 0.0f)) {
        const int32_t last = (int32_t)num - 1;
        if (pos >= 1.0f) {
            a = b = last;
        } else if (!(h >> 27 & 1u)) {
            const float f = pos * (float)last, fl = __builtin_floorf(f);
            const int32_t i = (int32_t)fl;
            a = i < last ? i : last;
            al = step ? 0.0f : f - fl;
            b = a + 1 < last ? a + 1 : last;
        } else {
            const uint8_t *const tab = (const uint8_t *)(((uintptr_t)keys + (uint64_t)((int64_t)num * stride) + 3u) & ~(uintptr_t)3u);
            const Found f = by_table(tab, pos, step, frames, last);
            a = f.a;
            al = f.alpha;
            b = a < last ? a + 1 : last;
        }
    }
    k->head = t + 4;
    k->one = keys + stride * a;
    k->two = keys + stride * b;
    k->fmt = fmt;
    k->has = has;
    k->alpha = al;
    k->same = a == b;
    return true;
}

static inline float fused(float a, float b, float c) /* a * b + c, one rounding */
{
    return __builtin_fmaf(a, b, c);
}

static inline uint32_t small(uint32_t v, uint32_t sign, uint32_t man) /* a float of 1 sign, 3 exponent and man bits */
{
    return ((v >> sign) << 31 | (v >> man & 7u) << 23 | (v & ((1u << man) - 1u)) << (23u - man)) + 0x3d800000u;
}

/* w of a unit rotation from the other three, fused as the game's compiler made it. */
static inline float32x4_t with_w(float x, float y, float z)
{
    const float d = fused(-z, z, fused(-y, y, fused(-x, x, 1.0f)));
    const float w = d > 0.0f ? root(d) : 0.0f;
    const float32x4_t q = {x, y, z, w};
    return q;
}

static inline void ranges(const uint8_t *r, uint32_t has, float lo[3], float len[3])
{
    for (uint32_t c = 0; c < 3u; c++) {
        lo[c] = len[c] = 0.0f;
        if (has >> c & 1u) {
            lo[c] = rdf(r);
            len[c] = rdf(r + 4);
            r += 8;
        }
    }
}

/* x, y and z of a rotation in 16 bits each, those that are there (a missing one is 0); the fourth lane is nothing. A number less
   32767 has no rounding as an integer and none as a float. */
static inline __attribute__((always_inline)) float32x4_t sixteen(const uint8_t *p, uint32_t has)
{
    int32_t x = 0, y = 0, z = 0;
    if (has & 1u) {
        x = (int32_t)rd16(p) - 32767;
        p += 2;
    }
    if (has & 2u) {
        y = (int32_t)rd16(p) - 32767;
        p += 2;
    }
    if (has & 4u) {
        z = (int32_t)rd16(p) - 32767;
    }
    const int32x2_t xy = vset_lane_s32(y, vdup_n_s32(x), 1);
    return vmulq_f32(vcvtq_f32_s32(vcombine_s32(xy, vdup_n_s32(z))), bits(0x38000100u));
}

static inline __attribute__((always_inline)) float32x4_t rotation(const uint8_t *p, uint32_t fmt, uint32_t has, const uint8_t *head, float32x4_t ident)
{
    if (__builtin_expect(fmt == 2u, 1)) { /* 16 bits a part that is there; 32767 for one that is not: it becomes 0 */
        const float32x4_t v = sixteen(p, has);
        const float32x4_t s = vmulq_f32(v, v);
        const float d = ((1.0f - vgetq_lane_f32(s, 0)) - vgetq_lane_f32(s, 1)) - vgetq_lane_f32(s, 2);
        return vsetq_lane_f32(d >= 0.0f ? root(d) : 0.0f, v, 3);
    }
    if (fmt == 1u) {
        return with_w(rdf(p), rdf(p + 4), rdf(p + 8));
    }
    if (fmt == 6u) {
        return ident;
    }
    const uint32_t v = rd32(p);
    if (fmt == 5u) {
        const uint32_t y = v >> 10 & 0x7ffu, z = v & 0x3ffu;
        const float fx = v > 0x1fffffu ? fbits(small(v >> 21, 10, 7)) : 0.0f;
        const float fy = y ? fbits(small(y, 10, 7)) : 0.0f;
        const float fz = z ? fbits(small(z, 9, 6)) : 0.0f;
        return with_w(fx, fy, fz);
    }
    const float x = (float)((int32_t)(v >> 21) - 1023) / 1023.0f, y = (float)((int32_t)(v >> 10 & 0x7ffu) - 1023) / 1023.0f;
    const float z = (float)((int32_t)(v & 0x3ffu) - 511) / 511.0f;
    if (fmt == 4u) {
        return with_w(x, y, z);
    }
    float lo[3], len[3];
    ranges(head, has, lo, len);
    return with_w(fused(x, len[0], lo[0]), fused(y, len[1], lo[1]), fused(z, len[2], lo[2]));
}

static inline float32x4_t dot4(float32x4_t a, float32x4_t b) /* y, then x, z, w on top */
{
    const float32x4_t m = vmulq_f32(a, b);
    float32x4_t d = vdupq_laneq_f32(m, 1);
    d = vfmaq_laneq_f32(d, a, b, 0);
    d = vfmaq_f32(d, vdupq_laneq_f32(a, 2), vdupq_laneq_f32(b, 2));
    return vfmaq_f32(d, vdupq_laneq_f32(a, 3), vdupq_laneq_f32(b, 3));
}

static inline bool at_rest1(uint32_t s) /* at_rest for one */
{
    return s - O2N_REST_FROM <= 3u;
}

static inline float32x4_t unit1(float32x4_t q, float32x4_t ident)
{
    const float32x2_t s = vget_low_f32(dot4(q, q));
    if (at_rest1(vget_lane_u32(vreinterpret_u32_f32(s), 0))) {
        return q;
    }
    if (!(vget_lane_f32(s, 0) >= fbits(TINY))) {
        return ident;
    }
    float32x2_t r = vrsqrte_f32(s);
    r = vmul_f32(r, vrsqrts_f32(vmul_f32(r, r), s));
    r = vmul_f32(vrsqrts_f32(vmul_f32(r, r), s), r);
    return vmulq_lane_f32(q, r, 0);
}

typedef struct {
    int32_t atom, track;
} Pair;

#define AHEAD 4u

static void rotations(void *codec, Arr *atoms, const Arr *pairs, const void *ctx)
{
    if (!(g_o2n_work_on & O2N_WORK_TRACKS)) {
        g_own_rot(codec, atoms, pairs, ctx);
        return;
    }
    const int32_t n = pairs->num;
    if (n < 1) {
        return;
    }
    const uint8_t *const c = ctx, *const data = rdp(c + 0x10), *const bytes = rdp(data + 0x38);
    const int32_t *const at = (const int32_t *)(const void *)rdp(data + 0x10);
    const Pair *const pr = (const Pair *)(const void *)pairs->data;
    const float pos = rdf(c + 0x1c);
    const bool step = c[4] == 1u;
    const int32_t frames = (int32_t)rd32(data + 8);
    const float32x4_t ident = ldq(g_aw.ident);
    uint8_t *const out = atoms->data;
    for (int32_t i = 0; i < n; i++) {
        if (i + (int32_t)AHEAD < n) {
            const int32_t o = at[2 * pr[i + (int32_t)AHEAD].track + 1];
            __builtin_prefetch(bytes + o);
        }
        uint8_t *const d = out + (int64_t)pr[i].atom * BONE;
        const int32_t o = at[2 * pr[i].track + 1];
        if (o == -1) {
            stq(d, ident);
            continue;
        }
        Keys k;
        if (__builtin_expect(!keys_of(bytes + o, pos, step, frames, &k), 0)) {
            g_own_one_rot(d, ctx, pr[i].track);
            continue;
        }
        if (k.fmt == 2u && !k.same) { /* both keys' fourth numbers with one root */
            const float32x4_t p = sixteen(k.one, k.has), q = sixteen(k.two, k.has);
            const float32x4_t s = vmulq_f32(p, p), t = vmulq_f32(q, q);
            const float32x2_t xx = vzip1_f32(vget_low_f32(s), vget_low_f32(t)), yy = vzip2_f32(vget_low_f32(s), vget_low_f32(t));
            const float32x2_t zz = vzip1_f32(vget_high_f32(s), vget_high_f32(t));
            const float32x2_t d = vsub_f32(vsub_f32(vsub_f32(vdup_n_f32(1.0f), xx), yy), zz);
            const float32x2_t w = vreinterpret_f32_u32(vand_u32(vreinterpret_u32_f32(vsqrt_f32(d)), vcgez_f32(d)));
            const float32x4_t a = vcopyq_lane_f32(p, 3, w, 0), b = vcopyq_lane_f32(q, 3, w, 1);
            const float rest = 1.0f - k.alpha;
            const float side = vgetq_lane_f32(dot4(a, b), 0) >= 0.0f ? rest : -rest;
            stq(out + (int64_t)pr[i].atom * BONE, unit1(vaddq_f32(vmulq_n_f32(b, k.alpha), vmulq_n_f32(a, side)), ident));
            continue;
        }
        const float32x4_t a = rotation(k.one, k.fmt, k.has, k.head, ident);
        if (k.same) {
            stq(d, unit1(a, ident));
            continue;
        }
        const float32x4_t b = rotation(k.two, k.fmt, k.has, k.head, ident);
        const float rest = 1.0f - k.alpha;
        const float side = vgetq_lane_f32(dot4(a, b), 0) >= 0.0f ? rest : -rest;
        stq(d, unit1(vaddq_f32(vmulq_n_f32(b, k.alpha), vmulq_n_f32(a, side)), ident));
    }
}

/* Three numbers of a translation or a scale; the fourth lane is nothing. */
static inline __attribute__((always_inline)) float32x4_t vector(const uint8_t *p, uint32_t fmt, uint32_t has, const uint8_t *head, float32x4_t none)
{
    float c[3] = {0.0f, 0.0f, 0.0f};
    if (fmt == 1u) {
        if (has == 0u || has == 7u) {
            c[0] = rdf(p);
            c[1] = rdf(p + 4);
            c[2] = rdf(p + 8);
        } else {
            for (uint32_t k = 0; k < 3u; k++) {
                if (has >> k & 1u) {
                    c[k] = rdf(p);
                    p += 4;
                }
            }
        }
    } else if (fmt == 2u) {
        for (uint32_t k = 0; k < 3u; k++) {
            if (has >> k & 1u) {
                c[k] = (float)((int32_t)rd16(p) - 255);
                p += 2;
            }
        }
    } else if (fmt == 3u) {
        const uint32_t v = rd32(p);
        float lo[3], len[3];
        ranges(head, has, lo, len);
        c[0] = fused((float)((int32_t)(v & 0x3ffu) - 511) / 511.0f, len[0], lo[0]);
        c[1] = fused((float)((int32_t)(v >> 10 & 0x7ffu) - 1023) / 1023.0f, len[1], lo[1]);
        c[2] = fused((float)((int32_t)(v >> 21) - 1023) / 1023.0f, len[2], lo[2]);
    } else {
        return none;
    }
    const float32x4_t v = {c[0], c[1], c[2], 0.0f};
    return v;
}

static inline __attribute__((always_inline)) void vectors(Arr *atoms, const Arr *pairs, const void *ctx, const int32_t *at, int32_t each, uint32_t to,
                           void (*own)(uint8_t *, const void *, int32_t))
{
    const int32_t n = pairs->num;
    const uint8_t *const c = ctx, *const data = rdp(c + 0x10), *const bytes = rdp(data + 0x38);
    const Pair *const pr = (const Pair *)(const void *)pairs->data;
    const float pos = rdf(c + 0x1c);
    const bool step = c[4] == 1u;
    const int32_t frames = (int32_t)rd32(data + 8);
    const uint32x4_t zv = {rd32(g_aw.zero), rd32(g_aw.zero + 4), rd32(g_aw.zero + 8), 0};
    const float32x4_t none = vreinterpretq_f32_u32(zv);
    uint8_t *const out = atoms->data;
    for (int32_t i = 0; i < n; i++) {
        if (i + (int32_t)AHEAD < n) {
            const int32_t o = at[each * pr[i + (int32_t)AHEAD].track];
            __builtin_prefetch(bytes + o);
        }
        uint8_t *const d = out + (int64_t)pr[i].atom * BONE + to;
        const int32_t o = at[each * pr[i].track];
        float32x4_t v = none;
        if (o != -1) {
            Keys k;
            if (__builtin_expect(!keys_of(bytes + o, pos, step, frames, &k) || k.fmt == 4u || k.fmt == 5u, 0)) {
                own(d - to, ctx, pr[i].track);
                continue;
            }
            v = vector(k.one, k.fmt, k.has, k.head, none);
            if (!k.same) {
                const float32x4_t b = vector(k.two, k.fmt, k.has, k.head, none);
                v = vaddq_f32(v, vmulq_n_f32(vsubq_f32(b, v), k.alpha));
            }
        }
        std2(d, vget_low_f32(v));
        vst1q_lane_f32((float *)(void *)(d + 8), v, 2);
    }
}

static void translations(void *codec, Arr *atoms, const Arr *pairs, const void *ctx)
{
    if (!(g_o2n_work_on & O2N_WORK_TRACKS)) {
        g_own_trans(codec, atoms, pairs, ctx);
    } else if (pairs->num >= 1) {
        const uint8_t *const data = rdp((const uint8_t *)ctx + 0x10);
        vectors(atoms, pairs, ctx, (const int32_t *)(const void *)rdp(data + 0x10), 2, 0x10, g_own_one_trans);
    }
}

static void scales(void *codec, Arr *atoms, const Arr *pairs, const void *ctx)
{
    if (!(g_o2n_work_on & O2N_WORK_TRACKS)) {
        g_own_scale(codec, atoms, pairs, ctx);
    } else if (pairs->num >= 1) {
        const uint8_t *const data = rdp((const uint8_t *)ctx + 0x10);
        vectors(atoms, pairs, ctx, (const int32_t *)(const void *)rdp(data + 0x20), (int32_t)rd32(data + 0x30), 0x1c, g_own_one_scale);
    }
}

/* ---- the way in ---- */

extern const char o2n_work_stub_layer[], o2n_work_stub_add[], o2n_work_stub_space[];
__asm__(".text\n.balign 16\n"
        ".macro WORK_OFF bit\n"
        "    adrp x16, g_o2n_work_on\n"
        "    ldr w16, [x16, #:lo12:g_o2n_work_on]\n"
        "    tbz w16, #\\bit, 1f\n"
        ".endm\n"
        ".macro WORK_BACK slot\n"
        "    adrp x16, g_o2n_work_back\n"
        "    add x16, x16, #:lo12:g_o2n_work_back\n"
        "    ldr x16, [x16, #(\\slot * 8)]\n"
        "    br x16\n"
        ".endm\n"
        /* 0x2e0bec8: bl FPoseLink::Evaluate (x0 the link, x1 the context) for a layer of FAnimNode_LayeredBoneBlend, x19 the node */
        ".global o2n_work_stub_layer\n.hidden o2n_work_stub_layer\n.type o2n_work_stub_layer, %function\no2n_work_stub_layer:\n"
        "    mov x2, x19\n"
        "    bl link_in\n"
        "    WORK_BACK 0\n"
        /* 0x2e0624c: bl 0x33b3da8 (x0 base, x1 additive, w2 1, s0 weight), then x0 = x21, bl NormalizeRotations */
        ".global o2n_work_stub_add\n.hidden o2n_work_stub_add\n.type o2n_work_stub_add, %function\no2n_work_stub_add:\n"
        "    WORK_OFF 2\n"
        "    bl accumulate_in\n"
        "    WORK_BACK 2\n"
        "1:  adrp x16, g_own_accum\n"
        "    ldr x16, [x16, #:lo12:g_own_accum]\n"
        "    blr x16\n"
        "    WORK_BACK 3\n"
        /* 0x342fa8c: ldr x8, [x25]; x25 the blend space's pose, w9 how many bones (not 0), behind it 0x342fb10 */
        ".global o2n_work_stub_space\n.hidden o2n_work_stub_space\n.type o2n_work_stub_space, %function\no2n_work_stub_space:\n"
        "    ldr x8, [x25]\n"
        "    WORK_OFF 4\n"
        "    mov x0, x25\n"
        "    bl o2n_anim_normalize4\n"
        "    WORK_BACK 4\n"
        "1:  WORK_BACK 5\n");

/* Wrapped functions: main.elf's offset, the word there, ours, where the way to the game's own goes. */
static const struct {
    uint32_t at, word;
    void (*to)(void);
    void *own;
} k_wrap[] = {
    {0x33b35a0, 0xeb01001f, (void (*)(void))copy_in, &g_own_copy},
    {0x33d34c0, 0xb9400848, (void (*)(void))rotations, &g_own_rot},
    {0x33d3560, 0xb9400848, (void (*)(void))translations, &g_own_trans},
    {0x33d3600, 0xb9400848, (void (*)(void))scales, &g_own_scale},
};
/* Places inside of functions: the stub, where to go on behind the replaced code, and to it (off). */
static const struct {
    uint32_t at, word, behind, off;
    const char *stub;
} k_in[] = {
    {0x2e0bec8, 0x9417c292, 0x2e0becc, 0x2e0becc, o2n_work_stub_layer},
    {0x2e0624c, 0x9416b6d7, 0x2e06258, 0x2e06250, o2n_work_stub_add},
    {0x342fa8c, 0xf9400328, 0x342fb10, 0x342fa90, o2n_work_stub_space},
};
#define WRAPS (sizeof(k_wrap) / sizeof(k_wrap[0]))
#define PLACES (sizeof(k_in) / sizeof(k_in[0]))

/* What at_rest says about its four numbers, asked of this processor (the architecture fixes both instructions' results). */
bool o2n_work_rest_holds(void)
{
    for (uint32_t u = O2N_REST_FROM; u <= O2N_REST_FROM + 3u; u++) {
        volatile uint32_t in = u; /* not at the compiler's desk */
        const float32x2_t s = vreinterpret_f32_u32(vdup_n_u32(in));
        float32x2_t r = vrsqrte_f32(s);
        r = vmul_f32(r, vrsqrts_f32(vmul_f32(r, r), s));
        r = vmul_f32(vrsqrts_f32(vmul_f32(r, r), s), r);
        if (vget_lane_u32(vreinterpret_u32_f32(r), 0) != 0x3f800000u) {
            return false;
        }
    }
    return true;
}

uint64_t o2n_work_reserve_words(void)
{
    return (WRAPS + PLACES) * (o2n_hook_reserve_words(1) + O2N_WRAP_FAR_WORDS);
}

bool o2n_work_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz)
{
    for (uint32_t k = 0; k < WRAPS + PLACES; k++) {
        const uint32_t a = k < WRAPS ? k_wrap[k].at : k_in[k - WRAPS].at, word = k < WRAPS ? k_wrap[k].word : k_in[k - WRAPS].word;
        const uint64_t off = (uint64_t)a + O2N_ANIM_DELTA;
        const uint32_t have = off + 4u <= text_size ? o2n_rd32(img + off) : 0;
        if (have != word) {
            o2n_snprintf(err, errsz, "0x%08x at +0x%lx, not 0x%08x", have, (unsigned long)off, word);
            return false;
        }
    }
    if (!o2n_work_rest_holds()) {
        o2n_snprintf(err, errsz, "this processor's reciprocal root of 1 is not 1");
        return false;
    }
    if (t->patch_used + o2n_work_reserve_words() > t->patch_cap) {
        o2n_snprintf(err, errsz, "patch area full");
        return false;
    }
    const uint64_t m = at + O2N_ANIM_DELTA;
    g_aw.ident_at = (const uint8_t *const *)(uintptr_t)(m + 0x78aeae8u);
    g_aw.zero_at = (const uint8_t *const *)(uintptr_t)(m + 0x78aea28u);
    g_aw.one_at = (const uint8_t *const *)(uintptr_t)(m + 0x78aeaf0u);
    g_aw.ident = (const uint8_t *)(uintptr_t)(m + 0x7e03f70u);
    g_aw.zero = (const uint8_t *)(uintptr_t)(m + 0x7e03e20u);
    g_aw.signs = (const uint8_t *)(uintptr_t)(m + 0x85c15d0u);
    g_aw.use_eval = m + 0x4931f4u;
    g_aw.save_eval = m + 0x3405aa0u;
    g_own_link = (void (*)(const void *, void *))(uintptr_t)(m + 0x33fc910u);
    g_own_accum = (void (*)(void *, void *, uint32_t, float))(uintptr_t)(m + 0x33b3da8u);
    g_own_curves = (void (*)(void *, const void *, float))(uintptr_t)(m + 0x33b4380u);
    g_own_attrs = (void (*)(const void *, void *, float))(uintptr_t)(m + 0x3430dc0u);
    g_own_unit = (void (*)(Arr *))(uintptr_t)(m + 0x342fbe0u);
    g_own_one_rot = (void (*)(uint8_t *, const void *, int32_t))(uintptr_t)(m + 0x33c7e90u);
    g_own_one_trans = (void (*)(uint8_t *, const void *, int32_t))(uintptr_t)(m + 0x33c7824u);
    g_own_one_scale = (void (*)(uint8_t *, const void *, int32_t))(uintptr_t)(m + 0x33c8918u);
    g_o2n_work_on = on;
    for (uint32_t k = 0; k < WRAPS; k++) {
        uint64_t own = 0;
        if (!o2n_hook_install_wrap_at(img, text_size, at, t, (uint64_t)k_wrap[k].at + O2N_ANIM_DELTA, (uint64_t)(uintptr_t)k_wrap[k].to, &own,
                                      err, errsz)) {
            return false;
        }
        *(uint64_t *)k_wrap[k].own = own;
    }
    for (uint32_t k = 0; k < PLACES; k++) {
        g_o2n_work_back[k][0] = m + k_in[k].behind;
        g_o2n_work_back[k][1] = m + k_in[k].off;
        if (!o2n_hook_install_at(img, text_size, at, t, (uint64_t)k_in[k].at + O2N_ANIM_DELTA, 0, (uint64_t)(uintptr_t)k_in[k].stub, err, errsz)) {
            return false;
        }
    }
    return true;
}
