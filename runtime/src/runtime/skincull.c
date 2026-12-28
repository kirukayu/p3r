/* Skinned draws outside the picture: skincull.h says what, README.md why it is exact. */
#include "skincull.h"

#include <math.h>
#include <string.h>

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

#define SKC_SETS 256u
#define SKC_WAYS 4u
#define SKC_ENTRIES (SKC_SETS * SKC_WAYS)
#define SKC_BOXES 16384u    /* a ring: the oldest go when it comes round */
#define SKC_BONES 254u      /* of one draw at most */
#define SKC_SPOTS 8u        /* places of a mesh's memory looked at again */
#define SKC_LOOKS 32u       /* meshes looked at in all their places in a frame at most: 3 to 4 us each */
#define SKC_AGE 3u          /* presents a mesh was known for before it is read: its memory may still be on its way */
#define SKC_WAITS 256u
#define SKC_PRIMS 64u
#define SKC_CHUNK 4096u
#define SKC_VERTS 200u      /* a chunk of vertices: 2400 and 1600 bytes */
#define SKC_WINDOW 16u      /* bones read at once: 768 bytes */
#define SKC_NONE 0xFFu
#define SKC_CALM 16u        /* presents without one of a mesh's draws outside, after which it is asked about */
#ifndef SKC_REST            /* the sliding test wants every answer: 0 */
#define SKC_REST 3u         /* in every fourth only: in a scene with nothing outside the test costs a fourth */
#endif
/* Rounding: every sum here and in the shader is off by at most so much of the sum of its terms' sizes (README.md, "The margin"). */
#ifndef SKC_EPS
#define SKC_EPS 0x1p-18f
#endif
#ifndef SKC_GUARD           /* the test of the margin alone sets it to 0 */
#define SKC_GUARD 8.0f      /* a plane lies this over the viewport's size outside: four pixels, as lod_eye has it */
#endif
#define SKC_FAR 1e7f        /* a mesh's vertices lie nearer than this */
#define SKC_SUM_LEAST 192u  /* a vertex's four weights add up to 255 in all of the game's meshes seen; far from it: not a mesh's stream */
#define SKC_SUM_MOST 320u

enum { SK_EMPTY, SK_NEW, SK_WAIT, SK_READY, SK_NEVER };

typedef struct {
    float c[3];
    uint32_t bone;
    float h[3];
    uint32_t zero;
} SkcBox;

typedef struct {
    SkinCullGeom g;
    uint64_t at;      /* its boxes' place in the ring, counted from the start of time */
    uint32_t made, used;
    uint32_t v0, v1;  /* vertices of the streams, the first and the last */
    float dev;        /* how far a vertex's weights are from 1, over their sum */
    uint16_t n;
    uint8_t st, turn;
    uint8_t hint[4][4];
    uint32_t gone[4]; /* the present one of its draws was outside last, for each kind of pass */
    uint32_t mark[SKC_SPOTS];
} SkcMesh;

typedef struct {
    uint64_t prim;
    uint32_t serial, present;
    float q[4][4], a[4][4]; /* planes for places in the component: [x, y, z, 1][plane], and their terms' sizes times SKC_EPS */
} SkcPrim;

struct SkinCull {
    SkinCullCpu cpu;
    uint32_t present, serial, looks, wait_r, wait_w;
    uint64_t head; /* boxes ever put into the ring */
    SkinCullStats st;
    SkcMesh mesh[SKC_ENTRIES];
    SkcPrim prim[SKC_PRIMS];
    uint16_t wait[SKC_WAITS];
    /* the mesh being boxed */
    SkcMesh *now;
    uint32_t step, done, smin, smax, bad, mark[SKC_SPOTS];
    float lo[256][4], hi[256][4];
    _Alignas(64) uint8_t buf[SKC_CHUNK];
    _Alignas(64) SkcBox box[SKC_BOXES];
};

bool skincull_vs(uint64_t key, uint32_t moves)
{
    static const uint64_t z_only[] = {0x13bb8eaa7d639cd4ull, 0x44a60258fce4d0b2ull, 0x4c95e22332e11751ull, 0x81005ce6eb6c448eull, 0xe3f6675ab1cb0206ull};
    /* moves 0, but gl_Position is the place in the world with w = 1: a geometry shader (a cube map's) makes the clip place of it. */
    static const uint64_t world[] = {0x226c1145d762c764ull, 0x3d9f5addd4951a42ull, 0x5a91e7b1b84d0317ull, 0x6d23b7d717480f6dull,
                                     0xc5396e1de8b9d1cfull, 0xc741e839b95eba4bull, 0xf5653abe9e22b1d2ull};
    bool is = moves == 0;
    for (uint32_t i = 0; is && i < sizeof(world) / sizeof(world[0]); i++) {
        is = key != world[i];
    }
    if (moves == 0) {
        return is;
    }
    for (uint32_t i = 0; !is && i < sizeof(z_only) / sizeof(z_only[0]); i++) {
        is = key == z_only[i];
    }
    return is;
}

size_t skincull_size(void)
{
    return sizeof(SkinCull);
}

SkinCull *skincull_init(void *mem, SkinCullCpu cpu)
{
    SkinCull *s = mem;
    memset(s, 0, sizeof(*s));
    s->cpu = cpu;
    return s;
}

void skincull_reset(SkinCull *s)
{
    const SkinCullCpu cpu = s->cpu;
    const uint32_t serial = s->serial, present = s->present;
    skincull_init(s, cpu);
    s->serial = serial; /* passes made before stay different from later ones */
    s->present = present;
}

/* The game's memory is not cached for the processor: each load is a bus transaction, so it is read in the widest ones (rc_copy_wide). */
static void copy_wide(void *to, const uint8_t *from, size_t n)
{
#ifdef __ARM_NEON
    uint8_t *d = to;
    size_t i = 0;
    for (; i + 256u <= n; i += 256u) {
        const uint8x16x4_t a = vld1q_u8_x4(from + i), b = vld1q_u8_x4(from + i + 64u);
        const uint8x16x4_t c = vld1q_u8_x4(from + i + 128u), e = vld1q_u8_x4(from + i + 192u);
        vst1q_u8_x4(d + i, a);
        vst1q_u8_x4(d + i + 64u, b);
        vst1q_u8_x4(d + i + 128u, c);
        vst1q_u8_x4(d + i + 192u, e);
    }
    for (; i + 64u <= n; i += 64u) {
        vst1q_u8_x4(d + i, vld1q_u8_x4(from + i));
    }
    if (n - i == 48u) { /* a bone */
        vst1q_u8_x3(d + i, vld1q_u8_x3(from + i));
        return;
    }
    for (; i + 16u <= n; i += 16u) {
        vst1q_u8(d + i, vld1q_u8(from + i));
    }
    if (i < n) {
        memcpy(d + i, from + i, n - i);
    }
#else
    memcpy(to, from, n);
#endif
}

static uint32_t mix(uint32_t h, uint32_t w)
{
    h = (h ^ w) * 0x9E3779B1u;
    return h ^ h >> 15;
}

/* ---- a mesh's memory: is it still the one the boxes are of ---- */
static bool spot(const SkinCull *s, const SkcMesh *e, uint32_t k, uint32_t *mark)
{
    const SkinCullGeom *g = &e->g;
    const uint32_t isz = g->wide ? 4u : 2u;
    const uint64_t i = (uint64_t)k * (g->count - 1u) / (SKC_SPOTS - 1u), v = e->v0 + (uint64_t)k * (e->v1 - e->v0) / (SKC_SPOTS - 1u);
    const uint8_t *ix = s->cpu(g->ib + i * isz, isz), *pos = ix ? s->cpu(g->vb + v * 12u, 12) : NULL, *sk = pos ? s->cpu(g->sk + v * 8u, 8) : NULL;
    if (!sk) {
        return false;
    }
    uint32_t w[6] = {0};
    memcpy(&w[0], ix, isz);
    memcpy(&w[1], pos, 12);
    memcpy(&w[4], sk, 8);
    uint32_t h = 0x811C9DC5u;
    for (uint32_t j = 0; j < 6; j++) {
        h = mix(h, w[j]);
    }
    *mark = h;
    return true;
}

static bool spots(const SkinCull *s, const SkcMesh *e, uint32_t mark[SKC_SPOTS])
{
    for (uint32_t k = 0; k < SKC_SPOTS; k++) {
        if (!spot(s, e, k, &mark[k])) {
            return false;
        }
    }
    return true;
}

/* ---- making boxes ---- */
static void build_drop(SkinCull *s, uint8_t st)
{
    s->now->st = st;
    s->now->made = s->present;
    s->now = NULL;
}

static bool build_start(SkinCull *s)
{
    while (s->wait_r != s->wait_w) {
        SkcMesh *e = &s->mesh[s->wait[s->wait_r++ % SKC_WAITS]];
        if (e->st != SK_WAIT) {
            continue; /* its place went to another mesh */
        }
        if (e->used + 2u < s->present) {
            e->st = SK_NEW; /* no longer drawn */
            continue;
        }
        s->now = e;
        s->step = s->done = 0;
        s->smin = ~0u;
        s->smax = s->bad = 0;
        e->v0 = ~0u;
        e->v1 = 0;
        return true;
    }
    return false;
}

/* A piece of the index list: which vertices the draw is of (all between the first and the last; a section's lie together). */
static uint32_t build_indices(SkinCull *s, SkcMesh *e)
{
    const uint32_t isz = e->g.wide ? 4u : 2u, most = SKC_CHUNK / isz, left = e->g.count - s->done, n = left < most ? left : most;
    const uint8_t *p = s->cpu(e->g.ib + (uint64_t)s->done * isz, (uint64_t)n * isz);
    if (!p) {
        build_drop(s, SK_NEW); /* no address now, or the GPU has yet to write it: asked again */
        return 0;
    }
    copy_wide(s->buf, p, (size_t)n * isz);
    uint32_t lo = ~0u, hi = 0;
    if (e->g.wide) {
        const uint32_t *ix = (const uint32_t *)(const void *)s->buf;
        for (uint32_t i = 0; i < n; i++) {
            lo = ix[i] < lo ? ix[i] : lo;
            hi = ix[i] > hi ? ix[i] : hi;
        }
    } else {
        const uint16_t *ix = (const uint16_t *)(const void *)s->buf;
        uint16_t a = 0xFFFFu, b = 0;
        for (uint32_t i = 0; i < n; i++) {
            a = ix[i] < a ? ix[i] : a;
            b = ix[i] > b ? ix[i] : b;
        }
        lo = a;
        hi = b;
    }
    e->v0 = lo < e->v0 ? lo : e->v0;
    e->v1 = hi > e->v1 ? hi : e->v1;
    s->done += n;
    if (s->done == e->g.count) {
        const int64_t a = (int64_t)e->v0 + e->g.base_vertex, b = (int64_t)e->v1 + e->g.base_vertex;
        if (a < 0 || (b + 1) * 12 > (int64_t)e->g.vb_size || (b + 1) * 8 > (int64_t)e->g.sk_size) {
            build_drop(s, SK_NEVER);
            return n * isz;
        }
        e->v0 = (uint32_t)a;
        e->v1 = (uint32_t)b;
        s->step = 1;
        s->done = 0;
        for (uint32_t i = 0; i < 256; i++) {
            for (uint32_t k = 0; k < 4; k++) {
                s->lo[i][k] = INFINITY;
                s->hi[i][k] = -INFINITY;
            }
        }
        if (!spots(s, e, s->mark)) {
            build_drop(s, SK_NEW); /* no address now, or the GPU has yet to write it: asked again */
        }
    }
    return n * isz;
}

/* A piece of the vertices: each into the box of every bone that has a weight on it. */
static uint32_t build_vertices(SkinCull *s, SkcMesh *e)
{
    const uint32_t first = e->v0 + s->done, left = e->v1 - first + 1u, n = left < SKC_VERTS ? left : SKC_VERTS;
    const uint8_t *p = s->cpu(e->g.vb + (uint64_t)first * 12u, (uint64_t)n * 12u), *q = p ? s->cpu(e->g.sk + (uint64_t)first * 8u, (uint64_t)n * 8u) : NULL;
    if (!q) {
        build_drop(s, SK_NEW); /* no address now, or the GPU has yet to write it: asked again */
        return 0;
    }
    float *pos = (float *)(void *)s->buf;
    uint8_t *sk = s->buf + SKC_VERTS * 12u + 16u; /* 16: the last place is read as four floats */
    copy_wide(pos, p, (size_t)n * 12u);
    copy_wide(sk, q, (size_t)n * 8u);
    uint32_t bad = 0;
    for (uint32_t i = 0; i < n; i++, sk += 8) {
        const float *v = pos + 3u * i;
        const uint32_t sum = (uint32_t)sk[4] + sk[5] + sk[6] + sk[7];
        s->smin = sum < s->smin ? sum : s->smin;
        s->smax = sum > s->smax ? sum : s->smax;
        bad |= !(fabsf(v[0]) < SKC_FAR && fabsf(v[1]) < SKC_FAR && fabsf(v[2]) < SKC_FAR); /* true for no number too */
#ifdef __ARM_NEON
        const float32x4_t x = vld1q_f32(v);
        for (uint32_t k = 0; k < 4; k++) {
            if (sk[4u + k]) {
                float *lo = s->lo[sk[k]], *hi = s->hi[sk[k]];
                vst1q_f32(lo, vminq_f32(vld1q_f32(lo), x)); /* the fourth lane is nobody's */
                vst1q_f32(hi, vmaxq_f32(vld1q_f32(hi), x));
            }
        }
#else
        for (uint32_t k = 0; k < 4; k++) {
            if (sk[4u + k]) {
                float *lo = s->lo[sk[k]], *hi = s->hi[sk[k]];
                for (uint32_t j = 0; j < 3; j++) {
                    lo[j] = v[j] < lo[j] ? v[j] : lo[j];
                    hi[j] = v[j] > hi[j] ? v[j] : hi[j];
                }
            }
        }
#endif
    }
    s->bad |= bad;
    s->done += n;
    if (e->v0 + s->done > e->v1) {
        s->step = 2;
    }
    return n * 20u;
}

static void build_end(SkinCull *s, SkcMesh *e)
{
    uint32_t n = 0, mark[SKC_SPOTS];
    for (uint32_t i = 0; i < 256; i++) {
        n += s->lo[i][0] <= s->hi[i][0];
    }
    if (s->bad || s->smin < SKC_SUM_LEAST || s->smax > SKC_SUM_MOST || !n || n > SKC_BONES) {
        build_drop(s, SK_NEVER);
        return;
    }
    if (!spots(s, e, mark) || memcmp(mark, s->mark, sizeof(mark)) != 0) {
        build_drop(s, SK_NEW); /* something else came into its memory meanwhile */
        s->st.stale++;
        return;
    }
    if (s->head % SKC_BOXES + n > SKC_BOXES) {
        s->head += SKC_BOXES - s->head % SKC_BOXES;
    }
    SkcBox *b = &s->box[s->head % SKC_BOXES];
    for (uint32_t i = 0; i < 256; i++) {
        const float *lo = s->lo[i], *hi = s->hi[i];
        if (!(lo[0] <= hi[0])) {
            continue;
        }
        b->bone = i;
        b->zero = 0;
        for (uint32_t k = 0; k < 3; k++) {
            const float c = lo[k] * 0.5f + hi[k] * 0.5f, a = hi[k] - c, d = c - lo[k];
            b->c[k] = c;
            b->h[k] = (a > d ? a : d) * (1.0f + 0x1p-22f); /* both ends inside, whatever the middle was rounded to */
        }
        b++;
    }
    const uint32_t under = 255u - (s->smin < 255u ? s->smin : 255u), over = s->smax > 255u ? s->smax - 255u : 0u;
    const float a = (float)under / (float)s->smin, d = (float)over / 255.0f;
    e->dev = (a > d ? a : d) * (1.0f + 0x1p-20f);
    e->n = (uint16_t)n;
    e->at = s->head;
    s->head += n;
    memcpy(e->mark, mark, sizeof(mark));
    memset(e->hint, SKC_NONE, sizeof(e->hint));
    for (uint32_t k = 0; k < 4; k++) {
        e->gone[k] = s->present;
    }
    e->st = SK_READY;
    s->now = NULL;
    s->st.built++;
}

void skincull_frame(SkinCull *s, uint32_t present, uint32_t budget)
{
    s->present = present;
    s->looks = SKC_LOOKS;
    uint32_t read = 0;
    while (read < budget && (s->now || build_start(s))) {
        SkcMesh *e = s->now;
        read += s->step == 0 ? build_indices(s, e) : build_vertices(s, e);
        if (s->now && s->step == 2) {
            build_end(s, e);
        }
    }
    s->st.build_bytes += read;
}

/* ---- a pass, a primitive ---- */
bool skincull_pass(SkinCull *s, SkinCullPass *p, const float x[4], const float y[4], const float w[4], const float move[3], float vw, float vh,
                   float clamp, uint32_t kind)
{
    p->serial = 0;
    p->kind = kind & 3u;
    /* A shadow map's shader that clamps to the near plane (row 28) sets w to 1 for the vertices it clamps: the same only where w is 1 anyway. */
    if (!(vw >= 8.0f) || !(vh >= 8.0f) || (!(clamp <= 0.0f) && !(w[0] == 0.0f && w[1] == 0.0f && w[2] == 0.0f && w[3] == 1.0f))) {
        return false;
    }
    const float gx = 1.0f + SKC_GUARD / vw, gy = 1.0f + SKC_GUARD / vh;
    for (uint32_t k = 0; k < 4; k++) {
        p->m[k][0] = w[k] * gx + x[k];
        p->m[k][1] = w[k] * gx - x[k];
        p->m[k][2] = w[k] * gy + y[k];
        p->m[k][3] = w[k] * gy - y[k];
        p->a[k][0] = p->a[k][1] = fabsf(w[k]) * gx + fabsf(x[k]);
        p->a[k][2] = p->a[k][3] = fabsf(w[k]) * gy + fabsf(y[k]);
    }
    memcpy(p->move, move, sizeof(p->move));
    s->serial += s->serial == ~0u ? 2u : 1u;
    p->serial = s->serial;
    return true;
}

static const SkcPrim *prim_planes(SkinCull *s, const SkinCullPass *p, uint64_t prim)
{
    SkcPrim *r = &s->prim[(uint32_t)(prim >> 8 ^ prim >> 14 ^ (uint64_t)p->serial * 7u) % SKC_PRIMS];
    if (r->prim == prim && r->serial == p->serial && r->present == s->present) {
        return r;
    }
    const uint8_t *at = s->cpu(prim, 64);
    if (!at) {
        return NULL;
    }
    float m[16];
    copy_wide(m, at, 64);
    s->st.bytes += 64;
#ifdef __ARM_NEON
    float32x4_t pm[4], pa[4];
    for (uint32_t i = 0; i < 4; i++) {
        pm[i] = vld1q_f32(p->m[i]);
        pa[i] = vld1q_f32(p->a[i]);
    }
    for (uint32_t i = 0; i < 4; i++) {
        float t[3], u[3];
        for (uint32_t k = 0; k < 3; k++) {
            t[k] = i < 3 ? m[4u * i + k] : m[12u + k] + p->move[k];
            u[k] = i < 3 ? fabsf(t[k]) : fabsf(m[12u + k]) + fabsf(p->move[k]);
        }
        float32x4_t q = vfmaq_n_f32(vfmaq_n_f32(vmulq_n_f32(pm[0], t[0]), pm[1], t[1]), pm[2], t[2]);
        float32x4_t a = vfmaq_n_f32(vfmaq_n_f32(vmulq_n_f32(pa[0], u[0]), pa[1], u[1]), pa[2], u[2]);
        if (i == 3) {
            q = vaddq_f32(q, pm[3]);
            a = vaddq_f32(a, pa[3]);
        }
        vst1q_f32(r->q[i], q);
        vst1q_f32(r->a[i], vmulq_n_f32(a, SKC_EPS));
    }
#else
    for (uint32_t i = 0; i < 4; i++) {
        for (uint32_t k = 0; k < 4; k++) {
            float q, a;
            if (i < 3) {
                q = m[4u * i] * p->m[0][k] + m[4u * i + 1u] * p->m[1][k] + m[4u * i + 2u] * p->m[2][k];
                a = fabsf(m[4u * i]) * p->a[0][k] + fabsf(m[4u * i + 1u]) * p->a[1][k] + fabsf(m[4u * i + 2u]) * p->a[2][k];
            } else {
                q = (m[12] + p->move[0]) * p->m[0][k] + (m[13] + p->move[1]) * p->m[1][k] + (m[14] + p->move[2]) * p->m[2][k] + p->m[3][k];
                a = (fabsf(m[12]) + fabsf(p->move[0])) * p->a[0][k] + (fabsf(m[13]) + fabsf(p->move[1])) * p->a[1][k] +
                    (fabsf(m[14]) + fabsf(p->move[2])) * p->a[2][k] + p->a[3][k];
            }
            r->q[i][k] = q;
            r->a[i][k] = a * SKC_EPS;
        }
    }
#endif
    r->prim = prim;
    r->serial = p->serial;
    r->present = s->present;
    return r;
}

/* ---- a bone against the four planes ---- */
#define SKC_ALL 0xFFFFFFFFFFFFFFFFull /* 16 bits a plane: every bone so far was outside it */
#ifdef __ARM_NEON
typedef struct {
    float32x4_t q[4], a[4];
} SkcEye;

static inline void eye(SkcEye *e, const SkcPrim *r, float dev)
{
    for (uint32_t i = 0; i < 4; i++) {
        e->q[i] = vld1q_f32(r->q[i]);
        e->a[i] = vld1q_f32(r->a[i]);
    }
    e->a[3] = vfmaq_n_f32(e->a[3], vabsq_f32(e->q[3]), dev);
}

/* m: the bone's three rows, 48 bytes. */
static inline uint64_t beyond(const SkcEye *e, const SkcBox *b, const float *m)
{
    const float32x4_t r0 = vld1q_f32(m), r1 = vld1q_f32(m + 4), r2 = vld1q_f32(m + 8);
    const float32x4_t c = vld1q_f32(b->c), h = vld1q_f32(b->h);
    const float32x4_t gx = vfmaq_laneq_f32(vfmaq_laneq_f32(vmulq_laneq_f32(e->q[0], r0, 0), e->q[1], r1, 0), e->q[2], r2, 0);
    const float32x4_t gy = vfmaq_laneq_f32(vfmaq_laneq_f32(vmulq_laneq_f32(e->q[0], r0, 1), e->q[1], r1, 1), e->q[2], r2, 1);
    const float32x4_t gz = vfmaq_laneq_f32(vfmaq_laneq_f32(vmulq_laneq_f32(e->q[0], r0, 2), e->q[1], r1, 2), e->q[2], r2, 2);
    float32x4_t d = vfmaq_laneq_f32(vfmaq_laneq_f32(vfmaq_laneq_f32(e->q[3], e->q[0], r0, 3), e->q[1], r1, 3), e->q[2], r2, 3);
    d = vfmaq_laneq_f32(vfmaq_laneq_f32(vfmaq_laneq_f32(d, gx, c, 0), gy, c, 1), gz, c, 2);
    d = vfmaq_laneq_f32(vfmaq_laneq_f32(vfmaq_laneq_f32(d, vabsq_f32(gx), h, 0), vabsq_f32(gy), h, 1), vabsq_f32(gz), h, 2);
    /* how large a place's coordinates can be, term by term, for the rounding: |rows| . (|c| + h, 1) */
    const float32x4_t f = vsetq_lane_f32(1.0f, vaddq_f32(vabsq_f32(c), h), 3);
    const float32x4_t s0 = vmulq_f32(vabsq_f32(r0), f), s1 = vmulq_f32(vabsq_f32(r1), f), s2 = vmulq_f32(vabsq_f32(r2), f);
    const float32x4_t s = vpaddq_f32(vpaddq_f32(s0, s1), vpaddq_f32(s2, s2));
    d = vfmaq_laneq_f32(vfmaq_laneq_f32(vfmaq_laneq_f32(vaddq_f32(d, e->a[3]), e->a[0], s, 0), e->a[1], s, 1), e->a[2], s, 2);
    return vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(vcltzq_f32(d))), 0); /* false for no number */
}
#else
typedef struct {
    float q[4][4], a[4][4];
} SkcEye;

static inline void eye(SkcEye *e, const SkcPrim *r, float dev)
{
    memcpy(e->q, r->q, sizeof(e->q));
    memcpy(e->a, r->a, sizeof(e->a));
    for (uint32_t k = 0; k < 4; k++) {
        e->a[3][k] += fabsf(e->q[3][k]) * dev;
    }
}

static inline uint64_t beyond(const SkcEye *e, const SkcBox *b, const float *m)
{
    float s[3];
    uint64_t out = 0;
    for (uint32_t j = 0; j < 3; j++) {
        const float *r = m + 4u * j;
        s[j] = fabsf(r[0]) * (fabsf(b->c[0]) + b->h[0]) + fabsf(r[1]) * (fabsf(b->c[1]) + b->h[1]) + fabsf(r[2]) * (fabsf(b->c[2]) + b->h[2]) + fabsf(r[3]);
    }
    for (uint32_t k = 0; k < 4; k++) {
        float d = e->q[3][k] + e->q[0][k] * m[3] + e->q[1][k] * m[7] + e->q[2][k] * m[11];
        for (uint32_t i = 0; i < 3; i++) {
            const float g = e->q[0][k] * m[i] + e->q[1][k] * m[4u + i] + e->q[2][k] * m[8u + i];
            d += g * b->c[i] + fabsf(g) * b->h[i];
        }
        d += e->a[3][k] + e->a[0][k] * s[0] + e->a[1][k] * s[1] + e->a[2][k] * s[2];
        out |= d < 0.0f ? 0xFFFFull << 16u * k : 0; /* false for no number */
    }
    return out;
}
#endif

/* ---- the test ---- */
static SkcMesh *mesh_find(SkinCull *s, const SkinCullGeom *g)
{
    const uint64_t h = ((g->ib >> 1) ^ (uint64_t)g->count << 40) * 0x9E3779B97F4A7C15ull ^ (g->vb >> 4 ^ g->sk << 20) * 0xC2B2AE3D27D4EB4Full;
    SkcMesh *way = &s->mesh[(uint32_t)(h >> 40) % SKC_SETS * SKC_WAYS], *old = way;
    for (uint32_t i = 0; i < SKC_WAYS; i++) {
        SkcMesh *e = &way[i];
        if (e->st != SK_EMPTY && e->g.ib == g->ib && e->g.count == g->count && e->g.vb == g->vb && e->g.sk == g->sk && e->g.wide == g->wide &&
            e->g.base_vertex == g->base_vertex && e->g.vb_size == g->vb_size && e->g.sk_size == g->sk_size) {
            return e;
        }
        if (old->st != SK_EMPTY && (e->st == SK_EMPTY || e->used < old->used)) {
            old = e;
        }
    }
    if (g->count < 3u || s->now == old || (old->st != SK_EMPTY && old->used + 2u > s->present)) {
        return NULL; /* four others of this set are being drawn */
    }
    memset(old, 0, sizeof(*old));
    old->g = *g;
    old->st = SK_NEW;
    old->made = old->used = s->present;
    return old;
}

int skincull_test(SkinCull *s, const SkinCullPass *p, const SkinCullGeom *g, uint64_t prim, uint64_t bones, uint32_t nbones)
{
    s->st.asked++;
    if (!p->serial) {
        return SKINCULL_DRAW;
    }
    SkcMesh *e = mesh_find(s, g);
    if (!e) {
        s->st.wait++;
        return SKINCULL_DRAW;
    }
    const uint32_t gap = s->present - e->used, number = (uint32_t)(e - s->mesh);
    if (e->st == SK_READY && s->head - e->at > SKC_BOXES) {
        e->st = SK_NEW; /* the ring came round */
    }
    if (e->st != SK_READY) {
        e->used = s->present;
        if (e->st == SK_NEW && s->present - e->made >= SKC_AGE && s->wait_w - s->wait_r < SKC_WAITS) {
            s->wait[s->wait_w++ % SKC_WAITS] = (uint16_t)number;
            e->st = SK_WAIT;
        }
        s->st.wait += e->st != SK_NEVER;
        s->st.never += e->st == SK_NEVER;
        return SKINCULL_DRAW;
    }
    if (gap) {
        /* Not drawn in the last frame: its memory may be another mesh's by now, so all places are looked at; else one now and then. */
        bool same = true;
        if (gap > 1u) {
            if (!s->looks) {
                s->st.held++;
                return SKINCULL_DRAW; /* used stays: it is asked again */
            }
            s->looks--;
            uint32_t mark[SKC_SPOTS];
            same = spots(s, e, mark) && memcmp(mark, e->mark, sizeof(mark)) == 0;
            s->st.bytes += SKC_SPOTS * 24u;
        } else if (((s->present + number) & 7u) == 0) {
            const uint32_t k = e->turn++ % SKC_SPOTS;
            uint32_t mark = 0;
            same = spot(s, e, k, &mark) && mark == e->mark[k];
            s->st.bytes += 24u;
        }
        e->used = s->present;
        if (!same) {
            e->st = SK_NEW;
            e->made = s->present;
            s->st.stale++;
            s->st.wait++;
            return SKINCULL_DRAW;
        }
    }
    if (s->present - e->gone[p->kind] > SKC_CALM && ((s->present + number) & SKC_REST)) {
        s->st.rest++;
        return SKINCULL_DRAW;
    }
    const SkcBox *box = &s->box[e->at % SKC_BOXES];
    const uint32_t n = e->n, last = box[n - 1u].bone;
    const uint8_t *at = last < nbones ? s->cpu(bones, ((uint64_t)last + 1u) * 48u) : NULL;
    const SkcPrim *r = at ? prim_planes(s, p, prim) : NULL;
    if (!r) {
        s->st.odd++;
        return SKINCULL_DRAW;
    }
    SkcEye v;
    eye(&v, r, e->dev);
    uint64_t all = SKC_ALL;
    float m[SKC_WINDOW][12];
    /* The bones that said "not outside" the last time: most draws are in the picture and end here. */
    uint8_t *hint = e->hint[p->kind];
    if (n > 1u) {
        for (uint32_t i = 0; i < 4u && hint[i] != SKC_NONE; i++) {
            const SkcBox *b = &box[hint[i]];
            copy_wide(m[0], at + (size_t)b->bone * 48u, 48);
            s->st.bytes += 48;
            s->st.bones++;
            all &= beyond(&v, b, m[0]);
            if (!all) {
                s->st.hinted++;
                return SKINCULL_DRAW;
            }
        }
        s->st.scanned++;
        all = SKC_ALL;
    }
    uint8_t why[4];
    uint32_t nwhy = 0, from = 0, have = 0;
    for (uint32_t i = 0; i < n; i++) {
        const SkcBox *b = &box[i];
        if (b->bone - from >= have) {
            from = b->bone;
            have = last - from + 1u < SKC_WINDOW ? last - from + 1u : SKC_WINDOW;
            copy_wide(m, at + (size_t)from * 48u, (size_t)have * 48u);
            s->st.bytes += have * 48u;
        }
        const uint64_t was = all;
        all &= beyond(&v, b, m[b->bone - from]);
        s->st.bones++;
        if (all != was) {
            why[nwhy++] = (uint8_t)i; /* four times at most: each takes a plane away */
            if (!all) {
                memset(hint, SKC_NONE, 4);
                for (uint32_t k = 0; k < nwhy; k++) {
                    hint[k] = why[nwhy - 1u - k]; /* the one that ended it first: it is often beyond none of the planes */
                }
                return SKINCULL_DRAW;
            }
        }
    }
    e->gone[p->kind] = s->present;
    s->st.out++;
    return SKINCULL_OUT;
}

void skincull_stats(SkinCull *s, SkinCullStats *out)
{
    *out = s->st;
    out->meshes = out->boxes = 0;
    for (uint32_t i = 0; i < SKC_ENTRIES; i++) {
        const SkcMesh *e = &s->mesh[i];
        if (e->st == SK_READY && s->head - e->at <= SKC_BOXES) {
            out->meshes++;
            out->boxes += e->n;
        }
    }
    memset(&s->st, 0, sizeof(s->st));
}
