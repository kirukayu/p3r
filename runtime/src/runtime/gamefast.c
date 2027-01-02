/*
 * The game thread's own work with fewer instructions (gamefast.h). check.py runs every part beside the game's own bytes.
 *
 * Runs on the game's threads: no libc, no log, no allocation of ours, nothing that waits. Offsets are main.elf's.
 */

#pragma GCC optimize("fp-contract=off") /* a product and a sum stay two roundings where the game has two */

#include <arm_neon.h>
#include <stdbool.h>
#include <stdint.h>

#include "o2n/gamefast.h"
#include "gamefast_masks.h"
#include "o2n/hook.h"
#include "o2n/util.h"

#define GF_DELTA 0x47b000u /* where main.elf's text begins in the main that runs */
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define NOINLINE __attribute__((noinline))
#define INLINE static inline __attribute__((always_inline))

volatile uint32_t g_o2n_gf_on;
static uint8_t *g_b; /* main.elf's address 0 */

INLINE uint64_t rd64(const void *p) { uint64_t v; __builtin_memcpy(&v, p, 8); return v; }
INLINE uint32_t rd32(const void *p) { uint32_t v; __builtin_memcpy(&v, p, 4); return v; }
INLINE void wr64(void *p, uint64_t v) { __builtin_memcpy(p, &v, 8); }
INLINE void wr32(void *p, uint32_t v) { __builtin_memcpy(p, &v, 4); }
INLINE uint8_t *ptr(const void *p) { return (uint8_t *)(uintptr_t)rd64(p); }
INLINE float rdf(const void *p) { float v; __builtin_memcpy(&v, p, 4); return v; }
#define GAME(T, at) ((T)(uintptr_t)(g_b + (at)))

/* --- 1: the rings ------------------------------------------------------------------------------------------------------- */

typedef float (*Trig)(float);
#define RING_N 129u
/* sin and cos of i * pi / 64, i = 0 to 128 and 129 to 257, by the game's own sinf and cosf */
static float g_trig[2][2][RING_N + 3u] __attribute__((aligned(16)));
static uint32_t g_trig_ready;

static NOINLINE void trig_make(void)
{
    const Trig sine = (Trig)(uintptr_t)rd64(g_b + 0x78c3128), cosine = (Trig)(uintptr_t)rd64(g_b + 0x78c3120);
    for (uint32_t i = 0; i < 2u * RING_N; i++) { /* two threads at once write the same numbers */
        const float a = (float)(int32_t)i * 0x1.921fb6p-5f;
        g_trig[i / RING_N][0][i % RING_N] = sine(a);
        g_trig[i / RING_N][1][i % RING_N] = cosine(a);
    }
    __atomic_store_n(&g_trig_ready, 1u, __ATOMIC_RELEASE);
}

INLINE void put_vertex(uint8_t *v, float32x2_t xy, float32x2_t uv, float32x4_t colour)
{
    vst1q_f32((float *)(void *)v, vcombine_f32(xy, uv));
    vst1q_f32((float *)(void *)(v + 0x10), colour);
    wr64(v + 0x20, 0);
}

/* 0x1011928 to 0x1012064. p: the ring; sp: the game's frame (the vertices' and the indices' shared pointers, the two radii, a constant). */
__attribute__((used)) static void ring_fill(const uint8_t *p, const uint8_t *sp, float cx, float cy, float rot)
{
    if (UNLIKELY(!__atomic_load_n(&g_trig_ready, __ATOMIC_ACQUIRE))) {
        trig_make();
    }
    const float cr = ((Trig)(uintptr_t)rd64(g_b + 0x78c3120))(rot), sr = ((Trig)(uintptr_t)rd64(g_b + 0x78c3128))(rot);
    uint8_t *v = ptr(ptr(sp + 0x40) + 8);
    const float r_cos = rdf(sp + 0x20), r_sin = rdf(sp + 0x24), wide = rdf(p + 0x18);
    const float32x2_t uv = vreinterpret_f32_u64(vcreate_u64(rd64(sp + 0x28)));
    float32x4_t colour = vld1q_f32((const float *)(const void *)(v + 0x10));
    v += 0x30;
    for (uint32_t part = 0; part < 2u; part++) {
        for (uint32_t i = 0; i < RING_N; i += 4u) {
            const float32x4_t s = vmulq_n_f32(vld1q_f32(&g_trig[part][0][i]), r_sin), c = vmulq_n_f32(vld1q_f32(&g_trig[part][1][i]), r_cos);
            const float32x4_t dx = vfmaq_n_f32(vmulq_n_f32(c, sr), s, cr), dy = vfmsq_n_f32(vmulq_n_f32(c, cr), s, sr);
            float32x4_t x = vaddq_f32(vdupq_n_f32(cx), dx), y = vaddq_f32(vdupq_n_f32(cy), dy);
            if (part) { /* the rim, by its width further out */
                float32x4_t ox = vsubq_f32(x, vdupq_n_f32(cx)), oy = vsubq_f32(y, vdupq_n_f32(cy));
                const float32x4_t d = vfmaq_f32(vmulq_f32(oy, oy), ox, ox);
                const uint32x4_t far = vcgtq_f32(d, vreinterpretq_f32_u32(vdupq_n_u32(0x322bcc77u)));
                float32x4_t e = vrsqrteq_f32(d);
                e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(e, e), d));
                e = vmulq_f32(vrsqrtsq_f32(vmulq_f32(e, e), d), e);
                ox = vbslq_f32(far, vmulq_f32(ox, e), ox);
                oy = vbslq_f32(far, vmulq_f32(oy, e), oy);
                x = vaddq_f32(x, vmulq_n_f32(ox, wide));
                y = vaddq_f32(y, vmulq_n_f32(oy, wide));
            }
            const float32x4_t a = vzip1q_f32(x, y), b = vzip2q_f32(x, y);
            put_vertex(v, vget_low_f32(a), uv, colour);
            if (i + 4u > RING_N) { /* the 129th */
                v += 0x30;
                break;
            }
            put_vertex(v + 0x30, vget_high_f32(a), uv, colour);
            put_vertex(v + 0x60, vget_low_f32(b), uv, colour);
            put_vertex(v + 0x90, vget_high_f32(b), uv, colour);
            v += 0xc0;
        }
        colour = vsetq_lane_f32(0.0f, colour, 3);
    }
    uint16_t *ix = (uint16_t *)(void *)ptr(ptr(sp + 0x30) + 8);
    static const uint16_t k_up[8] = {0, 1, 2, 3, 4, 5, 6, 7}, k_pair[8] = {0, 0, 1, 1, 2, 2, 3, 3}, k_a[8] = {1, 0x82, 1, 0x82, 1, 0x82, 1, 0x82},
                          k_b[8] = {0x82, 0x83, 0x82, 0x83, 0x82, 0x83, 0x82, 0x83};
    const uint16x8_t up = vld1q_u16(k_up), pair = vld1q_u16(k_pair), ka = vld1q_u16(k_a), kb = vld1q_u16(k_b);
    for (uint16_t i = 0; i < 0x80u; i += 8u, ix += 24) {
        const uint16x8_t n = vaddq_u16(up, vdupq_n_u16(i));
        const uint16x8x3_t t = {{vdupq_n_u16(0), vaddq_u16(n, vdupq_n_u16(1)), vaddq_u16(n, vdupq_n_u16(2))}};
        vst3q_u16(ix, t);
    }
    for (uint16_t i = 0; i < 0x80u; i += 4u, ix += 24) {
        const uint16x8_t n = vaddq_u16(pair, vdupq_n_u16(i));
        const uint16x8x3_t t = {{vaddq_u16(n, ka), vaddq_u16(n, kb), vaddq_u16(n, vdupq_n_u16(2))}};
        vst3q_u16(ix, t);
    }
}

__attribute__((used)) uint64_t g_o2n_gf_ring[2]; /* the game's draw behind the loops; its own loops */
extern const char o2n_gf_ring_stub[];
__asm__(".text\n.balign 16\n.global o2n_gf_ring_stub\n.hidden o2n_gf_ring_stub\n.type o2n_gf_ring_stub, %function\no2n_gf_ring_stub:\n"
        "    adrp x16, g_o2n_gf_on\n    ldr w16, [x16, #:lo12:g_o2n_gf_on]\n    tbz w16, #0, 1f\n"
        "    mov x0, x20\n    mov x1, sp\n    fmov s0, s14\n    fmov s1, s15\n    fmov s2, s8\n    bl ring_fill\n"
        "    adrp x16, g_o2n_gf_ring\n    ldr x16, [x16, #:lo12:g_o2n_gf_ring]\n    br x16\n"
        "1:  adrp x16, g_o2n_gf_ring\n    add x16, x16, #:lo12:g_o2n_gf_ring\n    ldr x16, [x16, #8]\n    br x16\n");

/* --- 2: the settings of a view ------------------------------------------------------------------------------------------ */

static void (*g_own_settings)(uint8_t *, const uint8_t *);

__attribute__((used)) static void settings_copy(uint8_t *d, const uint8_t *s)
{
    if (UNLIKELY(!(g_o2n_gf_on & O2N_GF_SETTINGS))) {
        g_own_settings(d, s);
        return;
    }
    const uint32_t moved = rd32(s + 0x1c), bit = (uint32_t)(s[0] >> 1) & 1u;
#define TWO(at) vst1q_u8_x2(d + (at), vld1q_u8_x2(s + (at)));
#define ONE(at) vst1q_u8(d + (at), vld1q_u8(s + (at)));
#define PART(h, at) vst1q_u8(d + (at), vbslq_u8(vld1q_u8(k_pps_mask[h]), vld1q_u8(s + (at)), vld1q_u8(d + (at))));
    _Static_assert(PPS_HOLES == 14, "the blocks below are the ones of the table");
    PART(0, 0x0) PART(1, 0x10) PART(2, 0x20)
    TWO(0x30) TWO(0x50) TWO(0x70) TWO(0x90) TWO(0xb0) TWO(0xd0) TWO(0xf0) TWO(0x110) TWO(0x130) TWO(0x150) TWO(0x170) TWO(0x190) TWO(0x1b0) TWO(0x1d0)
    TWO(0x1f0) TWO(0x210) TWO(0x230) TWO(0x250) TWO(0x270) ONE(0x290)
    PART(3, 0x2a0) TWO(0x2b0) TWO(0x2d0) TWO(0x2f0) PART(4, 0x310)
    TWO(0x320) TWO(0x340) TWO(0x360) TWO(0x380) TWO(0x3a0) TWO(0x3c0) TWO(0x3e0) ONE(0x400)
    PART(5, 0x410) ONE(0x420) PART(6, 0x430) TWO(0x440) PART(7, 0x460)
    TWO(0x470) TWO(0x490) TWO(0x4b0) ONE(0x4d0)
    PART(8, 0x4e0) PART(9, 0x4f0) PART(10, 0x500) PART(11, 0x510) PART(12, 0x520) PART(13, 0x530)
    d[0xf] = (uint8_t)((d[0xf] & ~8u) | bit << 3);
    wr32(d + 0x4e0, moved);
    wr32(d + 0x540, rd32(s + 0x540));
    /* TArray<FWeightedBlendable>, 16 bytes each */
    const uint8_t *from = ptr(s + 0x548);
    const int32_t n = (int32_t)rd32(s + 0x550);
    wr64(d + 0x548, 0);
    wr32(d + 0x550, (uint32_t)n);
    if (!n) {
        wr32(d + 0x554, 0);
        return;
    }
    GAME(void (*)(uint8_t *, int32_t, int32_t), 0x35aab8)(d + 0x548, n, 0);
    uint8_t *to = ptr(d + 0x548);
    for (int32_t i = 0; i < n; i++) {
        vst1q_u8(to + 16 * (int64_t)i, vld1q_u8(from + 16 * (int64_t)i));
    }
}

/* --- 4: a scalar parameter on all of a mesh's materials ------------------------------------------------------------------ */

static void (*g_own_scalars)(uint8_t *, uint64_t, float);

/* UE's IsA: the class's place in the object's chain of classes */
INLINE bool is_a(const uint8_t *o, const uint8_t *cls)
{
    const uint8_t *c = ptr(o + 0x10);
    const int32_t depth = (int32_t)rd32(cls + 0x38);
    return depth <= (int32_t)rd32(c + 0x38) && ptr(ptr(c + 0x30) + 8 * (int64_t)depth) == cls + 0x30;
}

#define SCALARS_MOST 24
/* True when the game's function would change nothing: every material is a dynamic one that has this very number already. Only looks. */
static bool scalars_same(uint8_t *mesh, uint64_t name, float v)
{
    const uint8_t *const vt = ptr(mesh);
    uint8_t *mat[SCALARS_MOST];
    const int32_t n = ((int32_t (*)(uint8_t *))(uintptr_t)rd64(vt + 0x6e8))(mesh);
    if (n > SCALARS_MOST) {
        return false;
    }
    uint8_t *(*const get)(uint8_t *, int32_t) = (uint8_t * (*)(uint8_t *, int32_t))(uintptr_t)rd64(vt + 0x590);
    int32_t m = 0;
    for (int32_t i = 0; i < n; i++) {
        uint8_t *const p = get(mesh, i);
        if (p) {
            __builtin_prefetch(p + 0x10);
            __builtin_prefetch(p + 0xe0);
            mat[m++] = p;
        }
    }
    if (!m) {
        return true;
    }
    const uint8_t *const dynamic = GAME(uint8_t * (*)(void), 0x3de5f34)();
    for (int32_t i = 0; i < m; i++) {
        if (!is_a(mat[i], dynamic)) {
            return false;
        }
        __builtin_prefetch(ptr(mat[i] + 0xe0));
    }
    for (int32_t i = 0; i < m; i++) {
        const uint8_t *e = ptr(mat[i] + 0xe0);
        int32_t k = (int32_t)rd32(mat[i] + 0xe8);
        for (; k > 0; k--, e += 0x24) {
            if (rd64(e) == name && rd32(e + 0xc) == 0xffffffffu && e[8] == 2u) {
                break;
            }
        }
        if (k <= 0 || !(rdf(e + 0x10) == v)) {
            return false;
        }
    }
    return true;
}

__attribute__((used)) static void scalars(uint8_t *mesh, uint64_t name, float v)
{
    if ((g_o2n_gf_on & O2N_GF_SCALARS) && !(mesh[0x468] & 1u) && scalars_same(mesh, name, v)) {
        return;
    }
    g_own_scalars(mesh, name, v);
}

/* --- 8: the script interpreter ------------------------------------------------------------------------------------------- */

typedef struct Frame { /* FFrame */
    void *vt;
    uint16_t log;
    uint8_t pad[6];
    uint8_t *node, *obj, *code, *locals, *prop, *addr; /* 0x10 to 0x38 */
    uint32_t flow[8];                                  /* 0x40: jumps to come back to, or in flow_far */
    uint32_t *flow_far;                                /* 0x60 */
    int32_t flow_n, flow_max;
    struct Frame *prev; /* 0x70 */
    struct Out *outs;   /* 0x78 */
    uint8_t *chain, *native;
    uint8_t abort; /* 0x90 */
} Frame;
typedef struct Out {
    uint8_t *prop, *addr;
    struct Out *next;
    uint64_t pad[3];
} Out;
_Static_assert(offsetof(Frame, addr) == 0x38 && offsetof(Frame, flow_far) == 0x60 && offsetof(Frame, outs) == 0x78 && offsetof(Frame, native) == 0x88 &&
                   offsetof(Frame, abort) == 0x90 && sizeof(Out) == 0x30,
               "the game's layouts");
typedef void (*Op)(uint8_t *, Frame *, void *);
#define TABLE GAME(Op *, 0x7e815f0)
#define P_OFFSET(p) ((int64_t)(int32_t)rd32((p) + 0x4c))

/* CopyCompleteValueToScriptVM of a property: numbers and object pointers here, everything else by the property's own */
INLINE void to_vm(uint8_t *p, void *dst, const uint8_t *src)
{
    const uint8_t *const vt = ptr(p);
    const uint64_t fn = rd64(vt + 0xd8);
    if (LIKELY(fn == (uint64_t)(uintptr_t)(g_b + 0x1b568c0) && (p[0x43] & 0x40u))) {
        const int64_t n = (int64_t)(int32_t)rd32(p + 0x34) * (int32_t)rd32(p + 0x38);
        if (LIKELY(n == 4)) {
            wr32(dst, rd32(src));
            return;
        }
        if (n == 8) {
            wr64(dst, rd64(src));
            return;
        }
        if (n == 1) {
            *(uint8_t *)dst = *src;
            return;
        }
    }
    ((void (*)(uint8_t *, void *, const uint8_t *))(uintptr_t)fn)(p, dst, src);
}

/* The property's class is one the object is of (a property the object has): else the game's own, which says so. */
INLINE bool has_property(const uint8_t *o, const uint8_t *p)
{
    const uint8_t *const owner = ptr(p + 0x10), *const c = ptr(o + 0x10);
    const int32_t depth = (int32_t)rd32(owner + 0x38);
    return depth <= (int32_t)rd32(c + 0x38) && ptr(ptr(c + 0x30) + 8 * (int64_t)depth) == owner + 0x30;
}

/* c: behind the opcode. Nothing of the frame is written before it is sure that the game's own is not needed. */
INLINE void op_local(uint8_t *o, Frame *f, const uint8_t *c, void *r)
{
    uint8_t *const p = ptr(c);
    if (UNLIKELY(!p)) {
        f->code = (uint8_t *)c;
        GAME(Op, 0x1ba3858)(o, f, r);
        return;
    }
    uint8_t *const a = f->locals + P_OFFSET(p);
    f->code = (uint8_t *)c + 8;
    f->prop = p;
    f->addr = a;
    if (r) {
        to_vm(p, r, a);
    }
}

INLINE void op_member(uint8_t *o, Frame *f, const uint8_t *c, void *r)
{
    uint8_t *const p = ptr(c);
    if (UNLIKELY(!p || !has_property(o, p))) {
        f->code = (uint8_t *)c;
        GAME(Op, 0x1ba3aa0)(o, f, r);
        return;
    }
    uint8_t *const a = o + P_OFFSET(p);
    f->code = (uint8_t *)c + 8;
    f->prop = p;
    f->addr = a;
    if (r) {
        to_vm(p, r, a);
    }
}

/* FFrame::Step: the instruction at c */
INLINE void step(uint8_t *o, Frame *f, const uint8_t *c, void *r)
{
    const uint32_t op = *c;
    if (op == 0u) {
        op_local(o, f, c + 1, r);
    } else if (op == 1u) {
        op_member(o, f, c + 1, r);
    } else if (op == 0x1eu || op == 0x1du) { /* a float, an int */
        const uint32_t v = rd32(c + 1);
        f->code = (uint8_t *)c + 5;
        wr32(r, v);
    } else {
        f->code = (uint8_t *)c + 1;
        TABLE[op](o, f, r);
    }
}

static void h_local(uint8_t *o, Frame *f, void *r) { op_local(o, f, f->code, r); }
static void h_member(uint8_t *o, Frame *f, void *r) { op_member(o, f, f->code, r); }

static void h_word(uint8_t *o, Frame *f, void *r)
{
    const uint8_t *const c = f->code;
    const uint32_t v = rd32(c);
    f->code = (uint8_t *)c + 4;
    wr32(r, v);
}

static void h_object(uint8_t *o, Frame *f, void *r)
{
    const uint8_t *const c = f->code;
    const uint64_t v = rd64(c);
    f->code = (uint8_t *)c + 8;
    wr64(r, v);
}

/* Where something is None the game's own code goes on from the point where it finds out: its frame is built as its first instructions build it. */
__attribute__((used)) uint64_t g_o2n_gf_vm[4]; /* the table; into EX_Let, EX_Context, EX_StructMemberContext */
void o2n_gf_let_none(uint8_t *o, Frame *f, void *r, uint8_t *p);
void o2n_gf_context_none(uint8_t *o, Frame *f, void *r, uint8_t *code, uint32_t quiet, uint8_t *obj);
void o2n_gf_struct_none(uint8_t *o, Frame *f, void *r, uint8_t *p);
__asm__(".text\n.balign 16\n"
        ".macro GF_TO slot\n    adrp x16, g_o2n_gf_vm\n    add x16, x16, #:lo12:g_o2n_gf_vm\n    ldr x16, [x16, #(\\slot * 8)]\n    br x16\n.endm\n"
        ".macro GF_FN name\n    .global \\name\n    .hidden \\name\n    .type \\name, %function\n\\name:\n.endm\n"
        "GF_FN o2n_gf_let_none\n" /* to 0x1ba6c2c */
        "    stp x29, x30, [sp, #-0x50]!\n    str x25, [sp, #0x10]\n    mov x29, sp\n    stp x24, x23, [sp, #0x20]\n    stp x22, x21, [sp, #0x30]\n"
        "    stp x20, x19, [sp, #0x40]\n    sub sp, sp, #0x40\n    mov x20, x1\n    mov x21, x0\n    mov x19, x3\n"
        "    adrp x23, g_o2n_gf_vm\n    ldr x23, [x23, #:lo12:g_o2n_gf_vm]\n    GF_TO 1\n"
        "GF_FN o2n_gf_context_none\n" /* to 0x1ba7770 */
        "    sub sp, sp, #0x170\n    stp x29, x30, [sp, #0x110]\n    stp x28, x27, [sp, #0x120]\n    stp x26, x25, [sp, #0x130]\n"
        "    stp x24, x23, [sp, #0x140]\n    stp x22, x21, [sp, #0x150]\n    stp x20, x19, [sp, #0x160]\n    add x29, sp, #0x110\n"
        "    stur x5, [x29, #-0x38]\n    mov x19, x2\n    mov x20, x1\n    mov x21, x0\n    mov w22, w4\n    mov x23, x3\n"
        "    adrp x24, g_o2n_gf_vm\n    ldr x24, [x24, #:lo12:g_o2n_gf_vm]\n    GF_TO 2\n"
        "GF_FN o2n_gf_struct_none\n" /* to 0x1ba8260 */
        "    sub sp, sp, #0x100\n    stp x29, x30, [sp, #0xb0]\n    stp x26, x25, [sp, #0xc0]\n    stp x24, x23, [sp, #0xd0]\n    stp x22, x21, [sp, #0xe0]\n"
        "    stp x20, x19, [sp, #0xf0]\n    add x29, sp, #0xb0\n    stur x3, [x29, #-0x40]\n    mov x19, x1\n    mov x22, x2\n    mov x20, x0\n    mov x21, x3\n"
        "    GF_TO 3\n");

static void h_let(uint8_t *o, Frame *f, void *r)
{
    const uint8_t *const c = f->code;
    uint8_t *const p = ptr(c);
    f->prop = f->addr = NULL;
    step(f->obj, f, c + 8, NULL);
    if (UNLIKELY(!f->addr)) {
        o2n_gf_let_none(o, f, r, p);
        return;
    }
    step(f->obj, f, f->code, f->addr);
}

/* StaticClass of a kind of property: a constant once its guard is set */
INLINE const uint8_t *kind(uint32_t guard, uint32_t at, uint32_t fn)
{
    return LIKELY(__atomic_load_n(g_b + guard, __ATOMIC_ACQUIRE) & 1u) ? g_b + at : GAME(uint8_t * (*)(void), fn)();
}

static void h_let_bool(uint8_t *o, Frame *f, void *r)
{
    f->prop = f->addr = NULL;
    step(f->obj, f, f->code, NULL);
    uint8_t *p = f->prop, *const a = f->addr;
    if (LIKELY(p)) {
        const uint8_t *const boolean = kind(0x7e7fc80, 0x7e80950, 0x1b5dcf8), *const k = ptr(p + 8);
        if (UNLIKELY(k != boolean)) { /* an array of them */
            p = k == kind(0x7e7fc70, 0x7e808d0, 0x1b59010) ? ptr(p + 0x78) : NULL;
            p = p && ptr(p + 8) == boolean ? p : NULL;
        }
    }
    uint64_t v[2];
    *(uint8_t *)v = 0;
    step(f->obj, f, f->code, v);
    if (a) {
        uint8_t *const at = a + p[0x79];
        *at = (uint8_t)((*(uint8_t *)v ? p[0x7a] : 0u) | (*at & ~(uint32_t)p[0x7b]));
    }
}

/* IsValid as the interpreter asks it: not None, not about to be collected */
INLINE bool valid(const uint8_t *o)
{
    if (!o) {
        return false;
    }
    const int32_t i = (int32_t)rd32(o + 0xc), j = i < 0 ? i + 0xffff : i;
    const uint8_t *const chunk = ptr(ptr(g_b + 0x7e83440) + 8 * (int64_t)(j >> 16));
    return !(chunk[(int64_t)(int32_t)((uint32_t)i - ((uint32_t)j & 0xffff0000u)) * 0x18 + 0xb] & 0x20u);
}

INLINE void context(uint8_t *o, Frame *f, void *r, uint32_t quiet)
{
    uint64_t at = 0;
    const uint8_t *const c = f->code;
    f->prop = NULL;
    step(o, f, c, &at);
    uint8_t *const next = f->code, *const obj = (uint8_t *)(uintptr_t)at;
    if (LIKELY(valid(obj))) {
        const uint32_t op = next[0xc]; /* not op_member's short way: its object is never None here, and an abort must be seen */
        if (op == 1u) {
            op_member(obj, f, next + 0xd, r);
        } else {
            f->code = next + 0xd;
            TABLE[op](obj, f, r);
        }
        if (LIKELY(!f->abort)) {
            return;
        }
    }
    o2n_gf_context_none(o, f, r, next, quiet, obj);
}

static void h_context(uint8_t *o, Frame *f, void *r) { context(o, f, r, 0); }
static void h_context_quiet(uint8_t *o, Frame *f, void *r) { context(o, f, r, 1); }

static void h_struct(uint8_t *o, Frame *f, void *r)
{
    const uint8_t *const c = f->code;
    uint8_t *const p = ptr(c);
    f->prop = f->addr = NULL;
    step(f->obj, f, c + 8, NULL);
    if (UNLIKELY(!f->prop)) {
        o2n_gf_struct_none(o, f, r, p);
        return;
    }
    uint8_t *const a = f->addr + P_OFFSET(p);
    f->prop = p;
    f->addr = a;
    if (r) {
        to_vm(p, r, a);
    }
}

static void h_out(uint8_t *o, Frame *f, void *r)
{
    const uint8_t *const c = f->code;
    uint8_t *const p = ptr(c);
    f->prop = p;
    f->code = (uint8_t *)c + 8;
    const Out *n = f->outs;
    while (n->prop != p) {
        n = n->next;
    }
    f->addr = n->addr;
    if (r && r != n->addr) {
        to_vm(p, r, n->addr);
    }
}

static void h_math(uint8_t *o, Frame *f, void *r)
{
    const uint8_t *const c = f->code;
    uint8_t *const fn = ptr(c);
    f->code = (uint8_t *)c + 8;
    ((Op)(uintptr_t)rd64(fn + 0xd8))(ptr(ptr(fn + 0x20) + 0x118), f, r);
}

static void h_jump(uint8_t *o, Frame *f, void *r)
{
    f->code = ptr(f->node + 0x60) + (int64_t)(int32_t)rd32(f->code);
}

static void h_jump_if_not(uint8_t *o, Frame *f, void *r)
{
    const uint8_t *const c = f->code;
    const int64_t to = (int32_t)rd32(c);
    uint64_t v[2];
    *(uint8_t *)v = 0;
    step(f->obj, f, c + 4, v);
    if (!*(uint8_t *)v) {
        f->code = ptr(f->node + 0x60) + to;
    }
}

static void h_push(uint8_t *o, Frame *f, void *r)
{
    const uint32_t to = rd32(f->code);
    const int32_t n = f->flow_n;
    f->code += 4;
    f->flow_n = n + 1;
    if (UNLIKELY(n >= f->flow_max)) {
        GAME(void (*)(uint32_t *, int32_t), 0x1bc99a4)(f->flow, n);
    }
    (f->flow_far ? f->flow_far : f->flow)[n] = to;
}

/* ProcessLocalScriptFunction, 0x1bde6c0: a script function called by another */
static void vm_run(uint8_t *o, uint8_t *fn, Frame *f, void *r)
{
    Frame n;
    n.vt = g_b + 0x7287a40;
    n.log = 0x100;
    n.node = fn;
    n.obj = o;
    n.code = ptr(fn + 0x60);
    n.locals = n.prop = n.addr = NULL;
    n.flow_far = NULL;
    n.flow_n = 0;
    n.flow_max = 8;
    n.prev = f;
    n.outs = NULL;
    n.chain = ptr(fn + 0x50);
    n.native = NULL;
    n.abort = 0;
    uint8_t *const outer = ptr(fn + 0x20);
    uint8_t *const kept = ((uint8_t * (*)(uint8_t *, uint8_t *, uint8_t *))(uintptr_t)rd64(ptr(outer) + 0x340))(outer, o, fn);
    uint8_t *locals = kept;
    void (*const set)(void *, int, uint64_t) = GAME(void (*)(void *, int, uint64_t), 0x5634330);
    if (!kept) {
        const int64_t size = (int32_t)rd32(fn + 0x58);
        locals = size ? __builtin_alloca(((uint64_t)size + 15u) & ~15ull) : NULL;
        if (size) {
            set(locals, 0, (uint64_t)size);
        }
    }
    Out **last = &n.outs;
    if ((int16_t)(rd32(fn + 0xb8) & 0xffffu) != -1) {
        uint8_t *const p = GAME(uint8_t * (*)(uint8_t *), 0x1aa01e0)(fn);
        if (p) {
            Out *const x = __builtin_alloca(sizeof(Out));
            x->prop = p;
            x->addr = r;
            n.outs = x;
        }
    }
    n.locals = locals;
    /* what is passed */
    const uint8_t *link = fn + 0x50;
    while (*f->code != 0x16u) {
        uint8_t *const p = ptr(link);
        const uint64_t flags = rd64(p + 0x40);
        link = p + 0x20;
        f->addr = NULL;
        if (flags & 0x400u) { /* what is given back */
            continue;
        }
        if (flags & 0x100u) { /* by reference */
            step(f->obj, f, f->code, NULL);
            Out *const x = __builtin_alloca(sizeof(Out));
            x->prop = p;
            x->addr = f->addr ? f->addr : locals + P_OFFSET(p);
            if (*last) {
                (*last)->next = x;
                last = &(*last)->next;
            } else {
                *last = x;
            }
            continue;
        }
        uint8_t *const a = locals + P_OFFSET(p);
        if (flags & 0x200u) {
            const int64_t size = (int64_t)(int32_t)rd32(p + 0x34) * (int32_t)rd32(p + 0x38);
            if (LIKELY(size == 4)) {
                wr32(a, 0);
            } else if (size == 8) {
                wr64(a, 0);
            } else {
                set(a, 0, (uint64_t)size);
            }
        } else {
            ((void (*)(uint8_t *, uint8_t *))(uintptr_t)rd64(ptr(p) + 0x100))(p, a);
        }
        step(f->obj, f, f->code, a);
    }
    f->code++;
    if (*last) {
        (*last)->next = NULL;
    }
    if (!kept) {
        for (uint8_t *p = ptr(fn + 0xc0); p; p = ptr(p + 0x20)) {
            uint8_t *const a = locals + P_OFFSET(p);
            if (p[0x41] & 2u) {
                set(a, 0, (uint64_t)((int64_t)(int32_t)rd32(p + 0x34) * (int32_t)rd32(p + 0x38)));
            } else {
                ((void (*)(uint8_t *, uint8_t *))(uintptr_t)rd64(ptr(p) + 0x100))(p, a);
            }
        }
    }
    if ((int32_t)rd32(fn + 0x68) >= 1) {
        uint8_t out[64] __attribute__((aligned(16)));
        while (*n.code != 4u) {
            step(n.obj, &n, n.code, out);
        }
        const uint32_t op = n.code[1];
        n.code += 2;
        if (op != 0xbu) {
            TABLE[op](n.obj, &n, r);
        }
    }
    if (!kept) {
        for (uint8_t *p = ptr(fn + 0x80); p; p = ptr(p + 0x68)) {
            if (!(rd64(p + 0x40) & 0x1000000100ull)) {
                ((void (*)(uint8_t *, uint8_t *))(uintptr_t)rd64(ptr(p) + 0xf8))(p, locals + P_OFFSET(p));
            }
        }
    }
    if (n.flow_far) {
        GAME(void (*)(void *), 0x1891c28)(n.flow_far);
    }
}

/* UClass::FindFunctionByName for a function the class itself has: its own map is read as the game reads it, without a lock. */
INLINE uint8_t *find(uint8_t *o, uint64_t name)
{
    const uint8_t *const c = ptr(o + 0x10);
    if (LIKELY(rd32(c + 0x138) != rd32(c + 0x164))) {
        const uint32_t id = (uint32_t)name, hi = id >> 16, lo = id & 0xffffu;
        const uint32_t hash = (hi | hi << 19) + lo + (id << 16) + (lo >> 4) + (uint32_t)(name >> 32);
        const uint8_t *const far = ptr(c + 0x170), *const at = far ? far : c + 0x168;
        int32_t i = (int32_t)rd32(at + 4 * (int64_t)(int32_t)((rd32(c + 0x178) - 1u) & hash));
        const uint8_t *const map = ptr(c + 0x130);
        while (i != -1) {
            const uint8_t *const e = map + 0x18 * (int64_t)i;
            if (rd64(e) == name) {
                uint8_t *const fn = ptr(e + 8);
                if (fn) {
                    return fn;
                }
                break;
            }
            i = (int32_t)rd32(e + 0x10);
        }
    }
    return GAME(uint8_t * (*)(uint8_t *, uint64_t), 0x1ba309c)(o, name);
}

INLINE void call(uint8_t *o, uint8_t *fn, Frame *f, void *r)
{
    if (LIKELY(!(fn[0xb1] & 4u))) {
        vm_run(o, fn, f, r);
    } else {
        GAME(void (*)(uint8_t *, uint8_t *, Frame *, void *), 0x1a9fd68)(fn, o, f, r);
    }
}

static void h_local_virtual(uint8_t *o, Frame *f, void *r)
{
    const uint8_t *const c = f->code;
    const uint64_t name = rd32(c) | (uint64_t)rd32(c + 8) << 32;
    f->code = (uint8_t *)c + 0xc;
    call(o, find(o, name), f, r);
}

static void h_local_final(uint8_t *o, Frame *f, void *r)
{
    const uint8_t *const c = f->code;
    uint8_t *const fn = ptr(c);
    f->code = (uint8_t *)c + 8;
    call(o, fn, f, r);
}

static void h_virtual(uint8_t *o, Frame *f, void *r)
{
    const uint8_t *const c = f->code;
    const uint64_t name = rd32(c) | (uint64_t)rd32(c + 8) << 32;
    f->code = (uint8_t *)c + 0xc;
    GAME(void (*)(uint8_t *, Frame *, void *, uint8_t *), 0x1ba1dc0)(o, f, r, find(o, name));
}

static const struct {
    uint8_t op;
    uint32_t own;
    Op ours;
} k_ops[] = {
    {0x00, 0x1ba3858, h_local},    {0x01, 0x1ba3aa0, h_member},        {0x06, 0x1ba5290, h_jump},          {0x07, 0x1ba533c, h_jump_if_not},
    {0x0f, 0x1ba6bb0, h_let},      {0x14, 0x1ba7294, h_let_bool},      {0x19, 0x1ba767c, h_context},       {0x1a, 0x1ba81ac, h_context_quiet},
    {0x1b, 0x1ba8684, h_virtual},  {0x1d, 0x1ba8c94, h_word},          {0x1e, 0x1ba8dd4, h_word},          {0x20, 0x1ba985c, h_object},
    {0x42, 0x1ba81c0, h_struct},   {0x45, 0x1ba8768, h_local_virtual}, {0x46, 0x1ba881c, h_local_final},   {0x48, 0x1ba4a60, h_out},
    {0x4c, 0x1ba54c0, h_push},     {0x68, 0x1ba1d50, h_math},
};
#define OPS (sizeof(k_ops) / sizeof(k_ops[0]))
static uint32_t g_vm_is; /* 1: the table holds ours */

/* The table of instructions, once the game's static constructors have filled it: an entry that is not the game's own is left alone. Two threads at once
   write the same; an instruction of either kind may follow one of the other kind at any place. */
__attribute__((used)) NOINLINE void o2n_gf_vm_set(bool on)
{
    for (uint32_t i = 0; i < OPS; i++) {
        uint64_t *const at = GAME(uint64_t *, 0x7e815f0) + k_ops[i].op;
        const uint64_t own = (uint64_t)(uintptr_t)(g_b + k_ops[i].own), ours = (uint64_t)(uintptr_t)k_ops[i].ours;
        const uint64_t is = __atomic_load_n(at, __ATOMIC_RELAXED);
        if (is == (on ? own : ours)) {
            __atomic_store_n(at, on ? ours : own, __ATOMIC_RELAXED);
        }
    }
    __atomic_store_n(&g_vm_is, on, __ATOMIC_RELAXED);
}

static void (*g_own_run)(uint8_t *, uint8_t *, Frame *, void *);
static void (*g_own_step)(Frame *, uint8_t *, void *);

__attribute__((used)) static void run_hook(uint8_t *o, uint8_t *fn, Frame *f, void *r)
{
    const bool on = g_o2n_gf_on & O2N_GF_SCRIPT;
    if (UNLIKELY(on != (bool)__atomic_load_n(&g_vm_is, __ATOMIC_RELAXED))) {
        o2n_gf_vm_set(on);
    }
    if (LIKELY(on)) {
        vm_run(o, fn, f, r);
    } else {
        g_own_run(o, fn, f, r);
    }
}

/* FFrame::Step, 0x1ba16cc: how native functions read what they are passed */
__attribute__((used)) static void step_hook(Frame *f, uint8_t *o, void *r)
{
    if (LIKELY(g_o2n_gf_on & O2N_GF_SCRIPT)) {
        step(o, f, f->code, r);
    } else {
        g_own_step(f, o, r);
    }
}

/* --- 16: people who walk to a fixed place --------------------------------------------------------------------------------- */

/* The crowd's walking state (0x4557dc) asks for a new path to the same place every frame: the old one is given up, the navigation is asked again, the
   answer is the way the person walks already. Here an unchanged request is made again only every g_o2n_gf_walk_every frames, and at once when the
   place is another one, the person does not move or somebody else asked for something. Not the same to the bit: the path in between is the one of up to
   so many frames ago. Off unless asked for. The game thread only. */
volatile uint32_t g_o2n_gf_walk_every = 6, g_o2n_gf_walk_n[2]; /* left out, made */
static void (*g_own_walk)(uint8_t *, const uint8_t *);
static struct {
    uint8_t *who;
    uint32_t to[3], id, left;
} g_walk[16];

__attribute__((used)) static NOINLINE void gf_walk(uint8_t *who, const uint8_t *to)
{
    if (!(g_o2n_gf_on & O2N_GF_WALK) || !who || (uint64_t)(uintptr_t)__builtin_return_address(0) != (uint64_t)(uintptr_t)(g_b + 0x455848)) {
        g_own_walk(who, to);
        return;
    }
    const uint8_t *path = ptr(who + 0x2d8); /* AAIController::PathFollowingComponent */
    uint32_t at = 16;
    for (uint32_t i = 0; i < 16u; i++) {
        if (g_walk[i].who == who) {
            at = i;
            break;
        }
        at = at == 16u && !g_walk[i].who ? i : at;
    }
    at = at < 16u ? at : (uint32_t)((uintptr_t)who >> 8) & 15u;
    if (g_walk[at].who == who && g_walk[at].left && path && path[0x1b8] == 3u && rd32(path + 0x230) == g_walk[at].id && rd32(to) == g_walk[at].to[0] &&
        rd32(to + 4) == g_walk[at].to[1] && rd32(to + 8) == g_walk[at].to[2]) {
        g_walk[at].left--;
        g_o2n_gf_walk_n[0]++;
        return;
    }
    const uint32_t x = rd32(to), y = rd32(to + 4), z = rd32(to + 8);
    g_own_walk(who, to);
    g_o2n_gf_walk_n[1]++;
    path = ptr(who + 0x2d8);
    const uint32_t every = g_o2n_gf_walk_every;
    g_walk[at].who = path && path[0x1b8] == 3u ? who : NULL;
    if (g_walk[at].who) {
        g_walk[at].to[0] = x;
        g_walk[at].to[1] = y;
        g_walk[at].to[2] = z;
        g_walk[at].id = rd32(path + 0x230);
        g_walk[at].left = every > 1u ? every - 1u : 0u;
    }
}

/* --- 32: the streaming's walk over its textures ------------------------------------------------------------------------- */

/* 0x3b31f9c, the head of the loop in FRenderAssetStreamingManager::UpdateStreamingRenderAssets: each frame a fifth of all textures and meshes is looked
   at, and three quarters of that time is waiting for memory, one after another: the list's entry, the asset, its resource. They are asked for ahead: the
   entry twelve places on, the asset eight, its resource four. Nothing is written, nothing is read that the loop does not read itself a little later.
   x23 the list, x27 the entry's place in it, w24 its number, w22 the last one; x0 to x17 are free here. */
__attribute__((used)) uint64_t g_o2n_gf_stream;
extern const char o2n_gf_stream_stub[];
__asm__(".text\n.balign 16\n.global o2n_gf_stream_stub\n.hidden o2n_gf_stream_stub\n.type o2n_gf_stream_stub, %function\no2n_gf_stream_stub:\n"
        "    adrp x16, g_o2n_gf_on\n    ldr w16, [x16, #:lo12:g_o2n_gf_on]\n    sub w10, w22, w24\n    ldr x22, [x23]\n    tbz w16, #5, 9f\n"
        "    add x9, x22, x27\n    cmp w10, #4\n    b.le 9f\n"
        "    ldr x11, [x9, #(4 * 0xc8)]\n    cbz x11, 1f\n    ldr x12, [x11, #0x98]\n    prfm pldl1keep, [x12, #0x28]\n"
        "1:  cmp w10, #8\n    b.le 9f\n"
        "    ldr x11, [x9, #(8 * 0xc8)]\n    cbz x11, 2f\n    prfm pldl1keep, [x11]\n    prfm pldl1keep, [x11, #0x40]\n    prfm pldl1keep, [x11, #0x80]\n"
        "    prfm pldl1keep, [x11, #0xc0]\n    prfm pldl1keep, [x11, #0x140]\n"
        "2:  cmp w10, #12\n    b.le 9f\n"
        "    add x11, x9, #(12 * 0xc8)\n    prfm pldl1keep, [x11]\n    prfm pldl1keep, [x11, #0x40]\n    prfm pldl1keep, [x11, #0x80]\n"
        "9:  adrp x16, g_o2n_gf_stream\n    ldr x16, [x16, #:lo12:g_o2n_gf_stream]\n    br x16\n");

/* --- 64: a material's formulas ------------------------------------------------------------------------------------------- */

/* UE's EvaluatePreshader (0x381afc0). A material one of whose parameters has changed works out all of its formulas anew: an interpreter on a grown array, whose size is looked at at every step, and for each parameter two virtual calls and a walk over the
   material's list by its name. With people around who run or are run past that is 1.9 ms of the render thread (exp458). Here: the stack in the frame, a parameter looked for first where it was the last time. Whatever is rare (sines, logarithms, sizes of textures)
   the game's own does, from the start: nothing has been written until the result is there. */

typedef struct {
    const uint8_t *at, *end;
} Formula;
static void (*g_own_formula)(const uint8_t *set, uint8_t *const *ctx, void *stack, Formula *f, float *out);

/* An entry of an instance's lists: the name's two words (0, 8), its layer (0xc) and whose (0x10), the value (0x14). */
INLINE bool same_name(const uint8_t *e, const uint8_t *info)
{
    return rd32(e) == rd32(info) && rd32(e + 8) == rd32(info + 8) && rd32(e + 0xc) == rd32(info + 0xc) && e[0x10] == info[0x10];
}

static uint8_t g_found[512]; /* where in a list of parameters a name was the last time: a hint, looked at before it is believed */

INLINE const uint8_t *entry(const uint8_t *list, int32_t n, uint32_t step, const uint8_t *info)
{
    uint8_t *const hint = &g_found[(((uintptr_t)list >> 4) ^ ((uintptr_t)info >> 3) * 0x9du) & 511u];
    const uint32_t h = __atomic_load_n(hint, __ATOMIC_RELAXED);
    if (LIKELY((int32_t)h < n) && LIKELY(same_name(list + h * step, info))) {
        return list + h * step;
    }
    const uint8_t *e = list;
    const uint32_t name = rd32(info);
    for (int32_t i = 0; i < n;) {
        if (i + 4 <= n) { /* four at a time: most lists do not have the name, a parent's has */
            if (LIKELY(rd32(e) != name && rd32(e + step) != name && rd32(e + 2u * step) != name && rd32(e + 3u * step) != name)) {
                i += 4;
                e += 4u * step;
                continue;
            }
        }
        for (const int32_t end = i + 4 < n ? i + 4 : n; i < end; i++, e += step) {
            if (same_name(e, info)) {
                __atomic_store_n(hint, i < 256 ? (uint8_t)i : 0u, __ATOMIC_RELAXED);
                return e;
            }
        }
    }
    return NULL;
}

#include "matfeed.h"

typedef uint32_t (*GetValue)(uint8_t *p, const uint8_t *info, float *v, uint8_t *const *ctx);
#define VT(p, off) ((uintptr_t)rd64(ptr(p) + (off)))

/* FMaterialInstanceResource's GetScalarValue (0x37e56e0; vt + 0x68) and GetVectorValue (0x37e5880; vt + 0x60), up the chain of parents; any other kind of proxy answers itself. */
INLINE bool value_of(uint8_t *p, const uint8_t *info, float *v, uint8_t *const *ctx, bool vector)
{
    for (;;) {
        const uintptr_t get = VT(p, vector ? 0x60 : 0x68);
        if (UNLIKELY(get != (uintptr_t)GAME(uint8_t *, vector ? 0x37e5880 : 0x37e56e0))) {
            return ((GetValue)get)(p, info, v, ctx) & 1u;
        }
        if (!vector) { /* the one name that is worked out; its static is made at the first call */
            const uint8_t *const own = GAME(const uint8_t *, 0x85da918);
            if (UNLIKELY(!(__atomic_load_n(own + 8, __ATOMIC_ACQUIRE) & 1u)) || (rd32(info + 8) == rd32(own + 4) && rd32(info) == rd32(own))) {
                return ((GetValue)get)(p, info, v, ctx) & 1u;
            }
        }
        const uint8_t *const e = entry(ptr(p + (vector ? 0xa8 : 0xb8)), (int32_t)rd32(p + (vector ? 0xb0 : 0xc0)), vector ? 0x24u : 0x18u, info);
        if (e) {
            const float *const own = UNLIKELY(g_o2n_feeds) ? fed(ptr(p + 0x98), info, vector) : NULL; /* (7.32) the instance */
            __builtin_memcpy(v, own ? (const uint8_t *)own : e + 0x14, vector ? 16 : 4);
            if (vector && UNLIKELY(g_o2n_tints) && !own && by_code(ptr(p + 0x98)) && of_interface(ptr(p + 0x90))) {
                o2n_tint(v); /* (7.32) what the game's code has given to a material of the interface */
            }
            return true;
        }
        uint8_t *const up = ptr(p + 0x90);
        if (!up) {
            return false;
        }
        p = ((uint8_t * (*)(uint8_t *))VT(up, 0x2c8))(up); /* the parent's proxy */
    }
}

/* A parameter's value: the proxy's; else, for a material that is being edited, the asset's; else the one it was made with. */
INLINE void parameter(const uint8_t *info, float *v, uint8_t *const *ctx, bool vector)
{
    if (ctx[0] && value_of(ctx[0], info, v, ctx, vector)) {
        return;
    }
    uint8_t *const m = ctx[1];
    if (((uint32_t (*)(uint8_t *))VT(m, 0x388))(m) & 1u) {
        uint8_t *const a = ((uint8_t * (*)(uint8_t *))VT(m, 0x3b0))(m);
        if (a && (((uint32_t (*)(uint8_t *, const uint8_t *, float *, uint32_t, uint32_t))VT(a, vector ? 0x370 : 0x368))(a, info, v, info[0x10] == 2u, 0) & 1u)) {
            return;
        }
    }
    const float *own = NULL;
    if (UNLIKELY(g_o2n_feeds) && VT(m, 0x3b0) == (uintptr_t)GAME(uint8_t *, 0x37fdc58) && !ptr(m + 0x40)) { /* (7.32) the material's own, no instance's */
        own = fed(ptr(m + 0x38), info, vector);
    }
    __builtin_memcpy(v, own ? (const uint8_t *)own : info + 0x14, vector ? 16 : 4);
}

/* A list in memory that was written as an image: its address, or how far it is from here, twice that and one more. */
INLINE const uint8_t *image_list(const uint8_t *l)
{
    const int64_t at = (int64_t)rd64(l);
    return at & 1 ? l + (at >> 1) : (const uint8_t *)(uintptr_t)at;
}

#define FORMULA_DEEP 60

static bool formula_run(const uint8_t *set, uint8_t *const *ctx, const Formula *f, float *out)
{
    float32x4_t st[FORMULA_DEEP + 1];
    const uint8_t *c = f->at, *const end = f->end;
    uint32_t n = 0;
    while (c < end) {
        const uint32_t op = *c++;
        if (UNLIKELY(n >= FORMULA_DEEP)) {
            return false;
        }
        switch (op) {
        case 1:
            st[n++] = vdupq_n_f32(0);
            break;
        case 2:
            st[n++] = vreinterpretq_f32_u8(vld1q_u8(c));
            c += 16;
            break;
        case 3: {
            float v[4] = {0, 0, 0, 0};
            uint16_t i;
            __builtin_memcpy(&i, c, 2);
            c += 2;
            parameter(image_list(set + 0x20) + (uint64_t)i * 0x18u, &v[3], ctx, false);
            st[n++] = vdupq_n_f32(v[3]);
            break;
        }
        case 4: {
            float v[4] = {0, 0, 0, 0};
            uint16_t i;
            __builtin_memcpy(&i, c, 2);
            c += 2;
            parameter(image_list(set + 0x30) + (uint64_t)i * 0x24u, v, ctx, true);
            st[n++] = vld1q_f32(v);
            break;
        }
#define BOTH                                                                                                                                                   \
    if (UNLIKELY(n < 2u)) {                                                                                                                                    \
        return false;                                                                                                                                          \
    }                                                                                                                                                          \
    n--;                                                                                                                                                       \
    const float32x4_t a = st[n], b = st[n - 1u] /* a: the last one put on */
#define TOP                                                                                                                                                    \
    if (UNLIKELY(!n)) {                                                                                                                                        \
        return false;                                                                                                                                          \
    }                                                                                                                                                          \
    const float32x4_t a = st[n - 1u]
        case 5: {
            BOTH;
            st[n - 1u] = vaddq_f32(a, b);
            break;
        }
        case 6: {
            BOTH;
            st[n - 1u] = vsubq_f32(b, a);
            break;
        }
        case 7: {
            BOTH;
            st[n - 1u] = vmulq_f32(a, b);
            break;
        }
        case 8: { /* 0x383ac90: what lies nearer to 0 than 1e-5 counts as that */
            BOTH;
            const float32x4_t least = vbslq_f32(vcltzq_f32(a), vdupq_n_f32(-1e-5f), vdupq_n_f32(1e-5f));
            st[n - 1u] = vdivq_f32(b, vbslq_f32(vcltq_f32(vabsq_f32(a), vdupq_n_f32(1e-5f)), least, a));
            break;
        }
        case 10: {
            BOTH;
            st[n - 1u] = vbslq_f32(vcgeq_f32(a, b), b, a);
            break;
        }
        case 11: {
            BOTH;
            st[n - 1u] = vbslq_f32(vcgeq_f32(b, a), b, a);
            break;
        }
        case 12: {
            if (UNLIKELY(n < 3u)) {
                return false;
            }
            n -= 2u;
            const float32x4_t hi = st[n + 1u], lo = st[n], x = st[n - 1u];
            st[n - 1u] = vbslq_f32(vcgtq_f32(lo, x), lo, vbslq_f32(vcgtq_f32(hi, x), x, hi));
            break;
        }
        case 20: {
            const uint32_t kind = *c++;
            BOTH;
            const float32x4_t p = vmulq_f32(a, b);
            float s = vgetq_lane_f32(p, 0) + (kind > 1u ? vgetq_lane_f32(p, 1) : 0.0f);
            s += kind > 3u ? vgetq_lane_f32(p, 2) : 0.0f;
            s += kind > 7u ? vgetq_lane_f32(p, 3) : 0.0f;
            st[n - 1u] = vdupq_n_f32(s);
            break;
        }
        case 24: {
            TOP;
            st[n - 1u] = vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(vminnmq_f32(a, vdupq_n_f32(1.0f))), vcltzq_f32(a)));
            break;
        }
        case 25: {
            TOP;
            st[n - 1u] = vabsq_f32(a);
            break;
        }
        case 26: {
            TOP;
            st[n - 1u] = vrndmq_f32(a);
            break;
        }
        case 27: {
            TOP;
            st[n - 1u] = vrndpq_f32(a);
            break;
        }
        case 28: {
            TOP;
            st[n - 1u] = vrndmq_f32(vaddq_f32(a, vdupq_n_f32(0.5f)));
            break;
        }
        case 29: {
            TOP;
            st[n - 1u] = vrndq_f32(a);
            break;
        }
        case 30: {
            TOP;
            st[n - 1u] = vbslq_f32(vcgtzq_f32(a), vdupq_n_f32(1.0f), vreinterpretq_f32_u32(vandq_u32(vcltzq_f32(a), vreinterpretq_u32_f32(vdupq_n_f32(-1.0f)))));
            break;
        }
        case 31: {
            TOP;
            st[n - 1u] = vsubq_f32(a, vrndmq_f32(a));
            break;
        }
        case 32: {
            TOP;
            st[n - 1u] = vsubq_f32(a, vrndq_f32(a));
            break;
        }
        case 35: {
            TOP;
            const uint32_t k = c[0];
            if (UNLIKELY(k - 1u > 3u)) {
                return false;
            }
            float v[4];
            vst1q_f32(v, a);
            for (uint32_t i = 1; i <= k; i++) {
                if (UNLIKELY(c[i] > 3u)) {
                    return false;
                }
            }
            st[n - 1u] = k == 1u ? vdupq_n_f32(v[c[1]]) : (float32x4_t){v[c[1]], v[c[2]], k > 2u ? v[c[3]] : 0.0f, k > 3u ? v[c[4]] : 0.0f};
            c += 5;
            break;
        }
        case 36: {
            const uint32_t k = *c++;
            BOTH; /* b with its first k, then a from its first on */
            if (UNLIKELY(k > 3u)) {
                st[n - 1u] = b;
                break;
            }
            float v[8];
            vst1q_f32(v, b);
            vst1q_f32(v + k, a);
            st[n - 1u] = vld1q_f32(v);
            break;
        }
        default:
            return false;
        }
    }
    if (n) {
        vst1q_f32(out, st[n - 1u]);
    }
    return true;
}
#undef TOP
#undef BOTH

__attribute__((used)) static void formula(const uint8_t *set, uint8_t *const *ctx, void *stack, Formula *f, float *out)
{
    if (!(g_o2n_gf_on & O2N_GF_FORMULA) || !formula_run(set, ctx, f, out)) {
        g_own_formula(set, ctx, stack, f, out);
    }
}

/* --- in place ------------------------------------------------------------------------------------------------------------ */

void o2n_gf_base(uint64_t b)
{
    g_b = (uint8_t *)(uintptr_t)b;
    g_o2n_gf_ring[0] = b + 0x1012064;
    g_o2n_gf_ring[1] = b + 0x101193c;
    g_o2n_gf_stream = b + 0x3b31fa0;
    g_o2n_gf_vm[0] = b + 0x7e815f0;
    g_o2n_gf_vm[1] = b + 0x1ba6c2c;
    g_o2n_gf_vm[2] = b + 0x1ba7770;
    g_o2n_gf_vm[3] = b + 0x1ba8260;
}

static const struct {
    uint32_t at, word;
    const void *to;
    void *own; /* where the way to the game's own goes; none: a place inside a function */
} k_hook[] = {
    {0x1011928, 0x14000005, o2n_gf_ring_stub, 0}, /* b 0x101193c */
    {0x3a31020, 0xd503237f, settings_copy, &g_own_settings},
    {0x353fd00, 0xd503237f, scalars, &g_own_scalars},
    {0x1bde6c0, 0xd503237f, run_hook, &g_own_run},
    {0x1ba16cc, 0xf9401009, step_hook, &g_own_step}, /* ldr x9, [x0, #0x20] */
    {0x419f6c0, 0xd503237f, gf_walk, &g_own_walk},
    {0x3b31f9c, 0xf94002f6, o2n_gf_stream_stub, 0}, /* ldr x22, [x23] */
    {0x381afc0, 0xd503237f, formula, &g_own_formula},
};
#define HOOKS (sizeof(k_hook) / sizeof(k_hook[0]))

uint64_t o2n_gf_reserve_words(void)
{
    return HOOKS * (o2n_hook_reserve_words(1) + O2N_WRAP_FAR_WORDS + 2u);
}

/* A free place for one veneer in the stubs that a57fix put in front of the game's text: each stub begins a line of 64 bytes and ends in a branch, what is
   left of its line is zero and never runs. Three of the hooks lie further than a branch reaches from the patch area, and hook_spare's 44 words hold seven
   veneers, six of them taken by rel7.24's settings: with it alone nothing here went in, or a later feature (page_cache) stayed out. */
static uint32_t *spare_line(uint8_t *img, uint64_t *at)
{
    for (uint64_t line = *at; line + 0x40u <= GF_DELTA - 0x1000u; line += 0x40u) {
        uint32_t used = 16;
        while (used && !o2n_rd32(img + line + 4u * (used - 1u))) {
            used--;
        }
        const uint32_t from = O2N_ALIGN_UP(used, 2u);
        if (used && from + O2N_HOOK_VENEER_WORDS <= 16u && o2n_rd32(img + line + 4u * (used - 1u)) >> 26 == 5u && o2n_rd32(img + line + 0x40u)) {
            *at = line + 4u * from;
            return (uint32_t *)(void *)(img + *at);
        }
    }
    return NULL;
}

bool o2n_gf_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz)
{
    for (uint32_t i = 0; i < HOOKS; i++) {
        const uint64_t off = k_hook[i].at + GF_DELTA;
        const uint32_t have = off + 4u <= text_size ? o2n_rd32(img + off) : 0;
        if (have != k_hook[i].word) {
            o2n_snprintf(err, errsz, "0x%08x at +0x%lx, not 0x%08x", have, (unsigned long)off, k_hook[i].word);
            return false;
        }
    }
    o2n_gf_base(at + GF_DELTA);
    const O2nRewriteTarget was = *t;
    uint32_t *line[HOOKS] = {0};
    uint64_t next = 0x1000;
    for (uint32_t i = 0; i < HOOKS; i++) {
        const uint64_t off = k_hook[i].at + GF_DELTA, to = (uint64_t)(uintptr_t)k_hook[i].to;
        uint64_t own = 0, place = next;
        uint32_t *const w = spare_line(img, &place);
        t->spare = w;
        t->spare_cap = w ? O2N_HOOK_VENEER_WORDS : 0;
        t->spare_used = 0;
        t->spare_addr = at + place;
        const bool in = k_hook[i].own ? o2n_hook_install_wrap_at(img, text_size, at, t, off, to, &own, err, errsz)
                                      : o2n_hook_install_at(img, text_size, at, t, off, 0, to, err, errsz);
        if (in && t->spare_used) {
            line[i] = w;
            next = (place & ~0x3full) + 0x40u;
        }
        t->spare = was.spare; /* hook_spare stays for the others */
        t->spare_cap = was.spare_cap;
        t->spare_used = was.spare_used;
        t->spare_addr = was.spare_addr;
        if (!in) {
            for (uint32_t k = 0; k < i; k++) { /* all or none */
                o2n_wr32(img + k_hook[k].at + GF_DELTA, k_hook[k].word);
                for (uint32_t j = 0; line[k] && j < O2N_HOOK_VENEER_WORDS; j++) {
                    o2n_wr32(line[k] + j, 0);
                }
            }
            return false;
        }
        if (k_hook[i].own) {
            *(uint64_t *)k_hook[i].own = own;
        }
    }
    g_o2n_gf_on = on;
    return true;
}
