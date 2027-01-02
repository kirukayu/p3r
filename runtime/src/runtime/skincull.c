/* Skinned draws outside the picture: skincull.h says what, README.md why it is exact. */
#include "skincull.h"

#include <math.h>
#include <stddef.h>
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

/* ---- (7.32) large draws in parts ---- */
#define SKP_MESHES 160u
#define SKP_HINTS 512u
#define SKP_SAID 256u     /* answers of this frame kept: the depth pass, the G-buffer and velocity ask the same */
#define SKP_KEPT 12u      /* runs of an answer that is kept */
#define SKP_PARTS 1408u   /* of one mesh at most */
#define SKP_PART 3072u    /* indices a part of a large mesh, more where it has more than SKP_PARTS of them, fewer (part_size) of smaller ones */
#define SKP_PART_MOST 12288u
#define SKP_SPAN 16384u   /* from a part's first vertex to its last; one that is spread wider is always sent */
#define SKP_BOXES 20480u  /* a ring, as above */
#define SKP_WIDE 0xFFu    /* in n: a part that is always sent */

typedef struct {
    SkinCullGeom g;
    uint64_t at;            /* its boxes' place in the ring, counted from the start of time */
    uint32_t made, used;
    uint32_t part, parts;   /* indices a part, how many parts */
    uint32_t boxes;
    float dev;
    uint32_t v0, v1;        /* the first and the last vertex of its streams: where to look again */
    uint32_t mark[SKC_SPOTS];
    uint8_t st, turn, again; /* again: it has been begun anew at the ring's start once */
    uint8_t n[SKP_PARTS];   /* boxes of each part */
    uint8_t one[SKP_PARTS / 8u]; /* its boxes are all in one bone's space and every triangle is in one of them (part_split) */
} SkpMesh;

typedef struct {
    const SkpMesh *mesh;
    uint64_t prim, bones;
    uint32_t present, serial, most, sent, nbones;
    int32_t n;
    bool own;               /* the matrix came along */
    float rows[16];
    SkinCullRun run[SKP_KEPT];
} SkpSaid;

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
    /* large draws in parts */
    SkinCullPartStats pst;
    uint64_t phead, pread, pidx, psent; /* boxes ever put into the ring; bytes read, indices since the last counts */
    SkpMesh *pnow;
    uint32_t pdone, psmin, psmax;
    SkpMesh pmesh[SKP_MESHES];
    uint8_t phint[SKP_HINTS]; /* where a mesh was found last, by its list's address */
    SkpSaid psaid[SKP_SAID];
    uint64_t pin[SKP_SPAN / 64u];
    float plo[256][4], phi[256][4];
    float ppos[SKP_SPAN][3];                /* the places of the part being boxed */
    float ptri[SKP_PART_MOST / 3u][6];      /* its triangles' boxes */
    uint16_t porder[SKP_PART_MOST / 3u];
    _Alignas(64) float pbone[256][12];
    _Alignas(64) uint32_t pix[SKP_PART_MOST];
    _Alignas(64) SkcBox pbox[SKP_BOXES];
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

static void rows_planes(const SkinCullPass *p, const float m[16], SkcPrim *r);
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
    rows_planes(p, m, r);
    r->prim = prim;
    r->serial = p->serial;
    r->present = s->present;
    return r;
}

/* The pass's planes for places in the component whose rows in the world are m. */
static void rows_planes(const SkinCullPass *p, const float m[16], SkcPrim *r)
{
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

/* ---- (7.32) large draws in parts ---- */
static bool part_spots(const SkinCull *s, const SkpMesh *e, uint32_t mark[SKC_SPOTS], uint32_t from, uint32_t to)
{
    const SkinCullGeom *g = &e->g;
    const uint32_t isz = g->wide ? 4u : 2u;
    for (uint32_t k = from; k < to; k++) {
        const uint64_t i = (uint64_t)k * (g->count - 1u) / (SKC_SPOTS - 1u), v = e->v0 + (uint64_t)k * (e->v1 - e->v0) / (SKC_SPOTS - 1u);
        const uint8_t *ix = s->cpu(g->ib + i * isz, isz), *pos = ix ? s->cpu(g->vb + v * 12u, 12) : NULL, *sk = pos && g->sk ? s->cpu(g->sk + v * 8u, 8) : NULL;
        if (!pos || (g->sk && !sk)) {
            return false;
        }
        uint32_t w[6] = {0}, h = 0x811C9DC5u;
        memcpy(&w[0], ix, isz);
        memcpy(&w[1], pos, 12);
        if (sk) {
            memcpy(&w[4], sk, 8);
        }
        for (uint32_t j = 0; j < 6; j++) {
            h = mix(h, w[j]);
        }
        mark[k] = h;
    }
    return true;
}

static void part_drop(SkinCull *s, uint8_t st)
{
    s->pnow->st = st;
    s->pnow->made = s->present;
    s->pnow = NULL;
}

/* 24 parts at the least, whatever a mesh has: multiples of three all. */
static uint32_t part_size(uint32_t count)
{
    return count >= 24u * SKP_PART ? SKP_PART : count >= 12u * SKP_PART ? SKP_PART / 2u : count >= 6u * SKP_PART / 2u ? SKP_PART / 4u : SKP_PART / 8u;
}

/* (7.32) A part's triangles in up to SKP_SPLIT boxes instead of one: rails, pipes and beams that run side by side have mostly nothing between them, and one box round all of them is seen through a window
   when none of them is. Cut where the boxes' faces together become smallest, sixteen places along each axis, the box that gains most first. */
#define SKP_SPLIT 4u
#define SKP_BINS 16u
typedef struct {
    float l[3], u[3];
    uint32_t from, to; /* of the triangles' order */
} SkpClump;

static inline float clump_faces(const float *l, const float *u)
{
    const float x = u[0] - l[0], y = u[1] - l[1], z = u[2] - l[2];
    return x * y + y * z + z * x;
}

static inline void clump_take(float *l, float *u, const float *tl, const float *tu)
{
    for (uint32_t j = 0; j < 3; j++) {
        l[j] = tl[j] < l[j] ? tl[j] : l[j];
        u[j] = tu[j] > u[j] ? tu[j] : u[j];
    }
}

/* tri: every triangle's box, {least, most}; order: their numbers, sorted into the boxes that come out. The boxes' count. */
static uint32_t part_split(const float (*tri)[6], uint16_t *order, uint32_t n, SkpClump out[SKP_SPLIT])
{
    struct {
        float gain, at;
        uint32_t axis;
    } best[SKP_SPLIT];
    bool known[SKP_SPLIT] = {false};
    uint32_t k = 1;
    SkpClump *c = &out[0];
    c->from = 0;
    c->to = n;
    for (uint32_t j = 0; j < 3; j++) {
        c->l[j] = INFINITY;
        c->u[j] = -INFINITY;
    }
    for (uint32_t i = 0; i < n; i++) {
        order[i] = (uint16_t)i;
        clump_take(c->l, c->u, tri[i], tri[i] + 3);
    }
    while (k < SKP_SPLIT) {
        for (uint32_t i = 0; i < k; i++) {
            if (known[i]) {
                continue;
            }
            known[i] = true;
            best[i].gain = 0.0f;
            c = &out[i];
            if (c->to - c->from < 8u) {
                continue;
            }
            const float whole = clump_faces(c->l, c->u);
            for (uint32_t a = 0; a < 3; a++) {
                const float wide = c->u[a] - c->l[a];
                if (!(wide > 1.0f)) {
                    continue;
                }
                float bl[SKP_BINS][3], bu[SKP_BINS][3];
                uint32_t count[SKP_BINS] = {0};
                for (uint32_t b = 0; b < SKP_BINS; b++) {
                    for (uint32_t j = 0; j < 3; j++) {
                        bl[b][j] = INFINITY;
                        bu[b][j] = -INFINITY;
                    }
                }
                const float per = (float)SKP_BINS * 0.9999f / wide;
                for (uint32_t i_ = c->from; i_ < c->to; i_++) {
                    const float *t = tri[order[i_]];
                    const uint32_t b = (uint32_t)(((t[a] + t[a + 3u]) * 0.5f - c->l[a]) * per);
                    const uint32_t at = b < SKP_BINS ? b : SKP_BINS - 1u;
                    clump_take(bl[at], bu[at], t, t + 3);
                    count[at]++;
                }
                float rf[SKP_BINS], l[3] = {INFINITY, INFINITY, INFINITY}, u[3] = {-INFINITY, -INFINITY, -INFINITY};
                uint32_t rc[SKP_BINS], sum = 0;
                for (uint32_t b = SKP_BINS; b-- > 1;) {
                    if (count[b]) {
                        clump_take(l, u, bl[b], bu[b]);
                    }
                    sum += count[b];
                    rc[b] = sum;
                    rf[b] = sum ? clump_faces(l, u) : 0.0f;
                }
                for (uint32_t j = 0; j < 3; j++) {
                    l[j] = INFINITY;
                    u[j] = -INFINITY;
                }
                sum = 0;
                for (uint32_t b = 1; b < SKP_BINS; b++) {
                    if (count[b - 1u]) {
                        clump_take(l, u, bl[b - 1u], bu[b - 1u]);
                    }
                    sum += count[b - 1u];
                    if (!sum || !rc[b]) {
                        continue;
                    }
                    const float gain = whole - clump_faces(l, u) - rf[b];
                    if (gain > best[i].gain) {
                        best[i].gain = gain;
                        best[i].axis = a;
                        best[i].at = (float)b;
                    }
                }
            }
            if (best[i].gain < 0.1f * whole) {
                best[i].gain = 0.0f; /* hardly any emptier */
            }
        }
        uint32_t m = 0;
        for (uint32_t i = 1; i < k; i++) {
            m = best[i].gain > best[m].gain ? i : m;
        }
        if (!(best[m].gain > 0.0f)) {
            break;
        }
        /* the chosen one in two: the same places again */
        c = &out[m];
        SkpClump *d = &out[k];
        const uint32_t a = best[m].axis, cut = (uint32_t)best[m].at;
        const float from = c->l[a], per = (float)SKP_BINS * 0.9999f / (c->u[a] - c->l[a]);
        uint32_t i = c->from, z = c->to;
        for (uint32_t j = 0; j < 3; j++) {
            c->l[j] = d->l[j] = INFINITY;
            c->u[j] = d->u[j] = -INFINITY;
        }
        while (i < z) {
            const float *t = tri[order[i]];
            const uint32_t b_ = (uint32_t)(((t[a] + t[a + 3u]) * 0.5f - from) * per), b = b_ < SKP_BINS ? b_ : SKP_BINS - 1u;
            if (b < cut) {
                clump_take(c->l, c->u, t, t + 3);
                i++;
            } else {
                clump_take(d->l, d->u, t, t + 3);
                const uint16_t o = order[i];
                order[i] = order[--z];
                order[z] = o;
            }
        }
        d->from = z;
        d->to = c->to;
        c->to = z;
        known[m] = false;
        known[k++] = false;
    }
    return k;
}

static inline bool part_one(const SkpMesh *e, uint32_t k)
{
    return e->one[k >> 3] >> (k & 7u) & 1u;
}

/* The largest that waits goes first: it costs the most as long as it is sent whole. */
static bool part_start(SkinCull *s)
{
    SkpMesh *e = NULL;
    for (uint32_t i = 0; i < SKP_MESHES; i++) {
        SkpMesh *m = &s->pmesh[i];
        if (m->st == SK_WAIT && m->used + 2u < s->present) {
            m->st = SK_NEW; /* no longer drawn */
        } else if (m->st == SK_WAIT && (!e || m->g.count > e->g.count)) {
            e = m;
        }
    }
    if (!e) {
        return false;
    }
    s->pnow = e;
    s->pdone = 0;
    s->psmin = ~0u;
    s->psmax = 0;
    e->part = part_size(e->g.count);
    while ((e->g.count + e->part - 1u) / e->part > SKP_PARTS) {
        e->part += 768u; /* a multiple of three still */
    }
    if (e->part > SKP_PART_MOST) {
        part_drop(s, SK_NEVER);
        return true;
    }
    e->parts = (e->g.count + e->part - 1u) / e->part;
    e->boxes = 0;
    memset(e->one, 0, sizeof(e->one));
    const uint32_t a = e->g.vb_size / 12u, b = e->g.sk ? e->g.sk_size / 8u : a, all = a < b ? a : b;
    e->v0 = 0;
    e->v1 = all ? all - 1u : 0u;
    e->at = s->phead;
    if (!all) {
        part_drop(s, SK_NEVER);
    } else if (!part_spots(s, e, e->mark, 0, SKC_SPOTS)) {
        part_drop(s, SK_NEW); /* no address now, or the GPU has yet to write it: asked again */
    }
    return true;
}

/* One part: its indices, the vertices they name, each into the box of every bone that has a weight on it. The bytes read. */
static uint32_t part_build(SkinCull *s, SkpMesh *e)
{
    const SkinCullGeom *g = &e->g;
    const uint32_t isz = g->wide ? 4u : 2u, first = s->pdone * e->part, left = g->count - first, n = left < e->part ? left : e->part;
    const uint8_t *p = s->cpu(g->ib + (uint64_t)first * isz, (uint64_t)n * isz);
    if (!p) {
        part_drop(s, SK_NEW); /* no address now, or the GPU has yet to write it: asked again */
        return 0;
    }
    uint32_t lo = ~0u, hi = 0, read = n * isz;
    copy_wide(s->pix, p, (size_t)n * isz);
    if (!g->wide) { /* from behind, into the wider words */
        const uint16_t *h = (const uint16_t *)(const void *)s->pix;
        for (uint32_t i = n; i-- > 0;) {
            uint16_t v;
            memcpy(&v, (const uint8_t *)h + 2u * i, 2);
            s->pix[i] = v;
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        lo = s->pix[i] < lo ? s->pix[i] : lo;
        hi = s->pix[i] > hi ? s->pix[i] : hi;
    }
    if (((uint64_t)hi + 1u) * 12u > g->vb_size || (g->sk && ((uint64_t)hi + 1u) * 8u > g->sk_size)) {
        part_drop(s, SK_NEVER);
        return read;
    }
    uint32_t boxes = 0;
    if (hi - lo >= SKP_SPAN) {
        e->n[s->pdone++] = SKP_WIDE;
        return read;
    }
    const uint32_t span = hi - lo + 1u;
    memset(s->pin, 0, ((size_t)span + 63u) / 64u * 8u);
    for (uint32_t i = 0; i < n; i++) {
        s->pin[(s->pix[i] - lo) >> 6] |= 1ull << ((s->pix[i] - lo) & 63u);
    }
    uint64_t there[4] = {0}; /* bones with a box in this part */
    bool bad = false;
    for (uint32_t from = 0; from < span; from += SKC_VERTS) {
        const uint32_t m = span - from < SKC_VERTS ? span - from : SKC_VERTS;
        const uint8_t *vp = s->cpu(g->vb + ((uint64_t)lo + from) * 12u, (uint64_t)m * 12u), *vk = vp && g->sk ? s->cpu(g->sk + ((uint64_t)lo + from) * 8u, (uint64_t)m * 8u) : NULL;
        if (!vp || (g->sk && !vk)) {
            part_drop(s, SK_NEW);
            return read;
        }
        float *pos = (float *)(void *)s->buf;
        uint8_t *sk = s->buf + SKC_VERTS * 12u + 16u;
        copy_wide(pos, vp, (size_t)m * 12u);
        read += m * 12u;
        if (vk) {
            copy_wide(sk, vk, (size_t)m * 8u);
            read += m * 8u;
        }
        for (uint32_t i = 0; i < m; i++) {
            const uint32_t v = from + i;
            if (!(s->pin[v >> 6] >> (v & 63u) & 1u)) {
                continue; /* a vertex of another part */
            }
            const float *x = pos + 3u * i;
            static const uint8_t alone[8] = {0, 0, 0, 0, 255, 0, 0, 0};
            const uint8_t *k8 = vk ? sk + 8u * i : alone;
            const uint32_t sum = (uint32_t)k8[4] + k8[5] + k8[6] + k8[7];
            s->psmin = sum < s->psmin ? sum : s->psmin;
            s->psmax = sum > s->psmax ? sum : s->psmax;
            bad |= !(fabsf(x[0]) < SKC_FAR && fabsf(x[1]) < SKC_FAR && fabsf(x[2]) < SKC_FAR);
            memcpy(s->ppos[v], x, 12);
            for (uint32_t k = 0; k < 4; k++) {
                if (!k8[4u + k]) {
                    continue;
                }
                const uint32_t b = k8[k];
                float *l = s->plo[b], *h = s->phi[b];
                if (!(there[b >> 6] >> (b & 63u) & 1u)) {
                    there[b >> 6] |= 1ull << (b & 63u);
                    boxes++;
                    for (uint32_t j = 0; j < 3; j++) {
                        l[j] = h[j] = x[j];
                    }
                    continue;
                }
                for (uint32_t j = 0; j < 3; j++) {
                    l[j] = x[j] < l[j] ? x[j] : l[j];
                    h[j] = x[j] > h[j] ? x[j] : h[j];
                }
            }
        }
    }
    if (bad || !boxes || s->psmin < SKC_SUM_LEAST || s->psmax > SKC_SUM_MOST) {
        part_drop(s, SK_NEVER);
        return read;
    }
    if (boxes >= SKP_WIDE) {
        e->n[s->pdone++] = SKP_WIDE;
        return read;
    }
    SkpClump clump[SKP_SPLIT];
    uint32_t clumps = 0;
    if (boxes == 1u && n % 3u == 0) { /* all of it goes with one bone: as few empty corners as four boxes leave */
        for (uint32_t t = 0; t < n / 3u; t++) {
            const float *a = s->ppos[s->pix[3u * t] - lo], *b = s->ppos[s->pix[3u * t + 1u] - lo], *c = s->ppos[s->pix[3u * t + 2u] - lo];
            for (uint32_t j = 0; j < 3; j++) {
                const float l = a[j] < b[j] ? a[j] : b[j], h = a[j] > b[j] ? a[j] : b[j];
                s->ptri[t][j] = c[j] < l ? c[j] : l;
                s->ptri[t][3u + j] = c[j] > h ? c[j] : h;
            }
        }
        clumps = part_split((const float (*)[6])s->ptri, s->porder, n / 3u, clump);
        boxes = clumps;
        read += n * 8u; /* its time, as if it had been read */
    }
    if (e->at % SKP_BOXES + e->boxes + boxes > SKP_BOXES) {
        /* the ring's end: from its start again, all of the mesh, for its boxes lie in one piece */
        if (e->again || e->at % SKP_BOXES == 0) {
            part_drop(s, SK_NEVER);
            return read;
        }
        e->again = 1;
        s->phead += SKP_BOXES - s->phead % SKP_BOXES;
        e->st = SK_WAIT;
        s->pnow = NULL;
        return read;
    }
    SkcBox *b = &s->pbox[e->at % SKP_BOXES + e->boxes];
    uint32_t only = 0;
    while (clumps && !(there[only >> 6] >> (only & 63u) & 1u)) {
        only++;
    }
    if (clumps) {
        e->one[s->pdone >> 3] |= (uint8_t)(1u << (s->pdone & 7u));
    }
    for (uint32_t i = 0; i < (clumps ? clumps : 256u); i++) {
        if (!clumps && !(there[i >> 6] >> (i & 63u) & 1u)) {
            continue;
        }
        const float *l = clumps ? clump[i].l : s->plo[i], *h = clumps ? clump[i].u : s->phi[i];
        b->bone = clumps ? only : i;
        b->zero = 0;
        for (uint32_t k = 0; k < 3; k++) {
            const float c = l[k] * 0.5f + h[k] * 0.5f, a = h[k] - c, d = c - l[k];
            b->c[k] = c;
            b->h[k] = (a > d ? a : d) * (1.0f + 0x1p-22f);
        }
        b++;
    }
    e->n[s->pdone++] = (uint8_t)boxes;
    e->boxes += boxes;
    s->phead = e->at + e->boxes;
    return read;
}

static void part_end(SkinCull *s, SkpMesh *e)
{
    uint32_t mark[SKC_SPOTS];
    if (!part_spots(s, e, mark, 0, SKC_SPOTS) || memcmp(mark, e->mark, sizeof(mark)) != 0) {
        part_drop(s, SK_NEW); /* something else came into its memory meanwhile */
        s->pst.stale++;
        return;
    }
    if (s->psmin > s->psmax) { /* every part is spread wide */
        part_drop(s, SK_NEVER);
        return;
    }
    const uint32_t under = 255u - (s->psmin < 255u ? s->psmin : 255u), over = s->psmax > 255u ? s->psmax - 255u : 0u;
    const float a = (float)under / (float)s->psmin, d = (float)over / 255.0f;
    e->dev = (a > d ? a : d) * (1.0f + 0x1p-20f);
    e->st = SK_READY;
    s->pnow = NULL;
    s->pst.built++;
}

void skincull_parts_frame(SkinCull *s, uint32_t budget)
{
    uint32_t read = 0;
    while (read < budget && (s->pnow || part_start(s))) {
        SkpMesh *e = s->pnow;
        if (!e) {
            continue;
        }
        read += part_build(s, e);
        if (s->pnow && s->pdone == e->parts) {
            part_end(s, e);
        }
    }
    s->pread += read;
}

static bool part_is(const SkpMesh *e, const SkinCullGeom *g)
{
    return e->st != SK_EMPTY && e->g.ib == g->ib && e->g.count == g->count && e->g.vb == g->vb && e->g.sk == g->sk && e->g.wide == g->wide && e->g.vb_size == g->vb_size &&
           e->g.sk_size == g->sk_size;
}

static SkpMesh *part_find(SkinCull *s, const SkinCullGeom *g)
{
    uint8_t *hint = &s->phint[(uint32_t)(g->ib >> 4 ^ g->ib >> 13 ^ g->ib >> 22 ^ g->count) % SKP_HINTS];
    if (part_is(&s->pmesh[*hint], g)) {
        return &s->pmesh[*hint];
    }
    SkpMesh *old = NULL;
    for (uint32_t i = 0; i < SKP_MESHES; i++) {
        SkpMesh *e = &s->pmesh[i];
        if (part_is(e, g)) {
            *hint = (uint8_t)i;
            return e;
        }
        if (e != s->pnow && (e->st == SK_EMPTY || e->used + 2u <= s->present) && (!old || (old->st != SK_EMPTY && (e->st == SK_EMPTY || e->used < old->used)))) {
            old = e;
        }
    }
    if (!old) {
        return NULL;
    }
    memset(old, 0, offsetof(SkpMesh, n));
    old->g = *g;
    old->st = SK_NEW;
    old->made = old->used = s->present;
    *hint = (uint8_t)(old - s->pmesh);
    return old;
}

int skincull_parts(SkinCull *s, const SkinCullPass *p, const SkinCullGeom *g, const float *rows, uint64_t prim, uint64_t bones, uint32_t nbones, SkinCullRun *run, uint32_t most)
{
    s->pst.asked++;
    if (!p->serial || g->base_vertex || g->count < SKINCULL_LEAST || g->count % 3u) {
        s->pst.odd++;
        return -1;
    }
    SkpMesh *e = part_find(s, g);
    if (!e) {
        s->pst.wait++;
        return -1;
    }
    const uint32_t gap = s->present - e->used;
    if (e->st == SK_READY && s->phead - e->at > SKP_BOXES) {
        e->st = SK_NEW; /* the ring came round */
        e->again = 0;
    }
    if (e->st != SK_READY) {
        e->used = s->present;
        if (e->st == SK_NEW && s->present - e->made >= SKC_AGE) {
            e->st = SK_WAIT;
        }
        s->pst.wait += e->st != SK_NEVER;
        s->pst.never += e->st == SK_NEVER;
        return -1;
    }
    if (gap) {
        /* Not drawn in the last frame: its memory may be another mesh's by now, so all places are looked at; else two in every frame. */
        uint32_t mark[SKC_SPOTS];
        const uint32_t from = gap > 1u ? 0u : (e->turn++ * 2u) % SKC_SPOTS, to = gap > 1u ? SKC_SPOTS : from + 2u;
        e->used = s->present;
        if (!part_spots(s, e, mark, from, to) || memcmp(mark + from, e->mark + from, (to - from) * 4u) != 0) {
            e->st = SK_NEW;
            e->made = s->present;
            e->again = 0;
            s->pst.stale++;
            s->pst.wait++;
            return -1;
        }
    }
    uint32_t w = 0;
    if (rows) {
        uint32_t f[4];
        memcpy(f, rows + 12, 12);
        w = f[0] * 0x9E3779B1u ^ f[1] * 0x85EBCA77u ^ f[2] * 0xC2B2AE3Du;
        w ^= w >> 15;
    }
    SkpSaid *a = &s->psaid[((uint32_t)(prim >> 8 ^ prim >> 15 ^ bones >> 8 ^ bones >> 16) ^ w ^ (uint32_t)(e - s->pmesh) * 37u ^ p->serial * 11u ^ most) % SKP_SAID];
    if (p->kind != 3u && a->present == s->present && a->mesh == e && a->serial == p->serial && a->most == most && a->own == (rows != NULL) && a->prim == prim && a->bones == bones && a->nbones == nbones &&
        (!rows || memcmp(a->rows, rows, sizeof(a->rows)) == 0)) {
        s->pst.again++;
        s->pidx += g->count;
        s->psent += a->sent;
        *(a->n < 0 ? &s->pst.whole : a->n ? &s->pst.cut : &s->pst.out) += 1u;
        if (a->n > 0) {
            memcpy(run, a->run, (size_t)a->n * sizeof(*run));
        }
        return a->n;
    }
    SkcPrim own;
    const SkcPrim *r = &own;
    if (rows) {
        rows_planes(p, rows, &own);
    } else {
        r = prim_planes(s, p, prim);
    }
    static const float still[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    const SkcBox *b = &s->pbox[e->at % SKP_BOXES];
    if (r && g->sk) {
        uint32_t last = 0;
        for (uint32_t i = 0; i < e->boxes; i++) {
            last = b[i].bone > last ? b[i].bone : last;
        }
        const uint8_t *at = last < nbones ? s->cpu(bones, ((uint64_t)last + 1u) * 48u) : NULL;
        if (at) {
            copy_wide(s->pbone, at, ((size_t)last + 1u) * 48u);
        } else {
            r = NULL;
        }
    }
    if (!r) {
        s->pst.odd++;
        return -1;
    }
    SkcEye v;
    eye(&v, r, e->dev);
    uint32_t n = 0, sent = 0;
    for (uint32_t k = 0; k < e->parts; k++) {
        const uint32_t boxes = e->n[k];
        bool out = false;
        if (boxes != SKP_WIDE) {
            uint64_t all = SKC_ALL;
            if (part_one(e, k)) { /* each box by itself: a triangle is in one of them, whole */
                for (uint32_t i = 0; i < boxes && all; i++) {
                    all = beyond(&v, &b[i], g->sk ? s->pbone[b[i].bone] : still);
                }
            } else {
                for (uint32_t i = 0; i < boxes && all; i++) {
                    all &= beyond(&v, &b[i], g->sk ? s->pbone[b[i].bone] : still);
                }
            }
            out = all != 0;
            b += boxes;
        }
        if (out) {
            continue;
        }
        const uint32_t first = k * e->part, left = g->count - first, count = left < e->part ? left : e->part;
        sent += count;
        if (n && run[n - 1u].first + run[n - 1u].count == first) {
            run[n - 1u].count += count;
        } else if (n < SKINCULL_RUNS) {
            run[n++] = (SkinCullRun){first, count};
        } else {
            sent += first - run[n - 1u].first - run[n - 1u].count; /* no room: what lies between goes out as well */
            run[n - 1u].count = first + count - run[n - 1u].first;
        }
    }
    for (uint32_t gap = e->part; n > most; gap *= 2u) {
        uint32_t m = 0;
        for (uint32_t i = 1; i < n; i++) {
            const uint32_t end = run[m].first + run[m].count, away = run[i].first - end;
            if (away <= gap) {
                sent += away;
                run[m].count += away + run[i].count;
            } else {
                run[++m] = run[i];
            }
        }
        n = m + 1u;
    }
    s->pidx += g->count;
    s->psent += sent;
    if (p->kind != 3u && (n <= SKP_KEPT || sent == g->count)) {
        *a = (SkpSaid){.mesh = e, .prim = prim, .bones = bones, .present = s->present, .serial = p->serial, .most = most, .sent = sent, .nbones = nbones, .n = sent == g->count ? -1 : (int32_t)n, .own = rows != NULL};
        if (rows) {
            memcpy(a->rows, rows, sizeof(a->rows));
        }
        if (a->n > 0) {
            memcpy(a->run, run, (size_t)n * sizeof(*run));
        }
    }
    if (sent == g->count) {
        s->pst.whole++;
        return -1;
    }
    *(n ? &s->pst.cut : &s->pst.out) += 1u;
    return (int)n;
}

void skincull_part_stats(SkinCull *s, SkinCullPartStats *out)
{
    *out = s->pst;
    out->indices = (uint32_t)(s->pidx / 1000u);
    out->sent = (uint32_t)(s->psent / 1000u);
    out->build_kib = (uint32_t)(s->pread >> 10);
    out->meshes = out->parts = out->boxes = 0;
    for (uint32_t i = 0; i < SKP_MESHES; i++) {
        const SkpMesh *e = &s->pmesh[i];
        if (e->st == SK_READY && s->phead - e->at <= SKP_BOXES) {
            out->meshes++;
            out->parts += e->parts;
            out->boxes += e->boxes;
        }
    }
    memset(&s->pst, 0, sizeof(s->pst));
    s->pidx = s->psent = s->pread = 0;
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

/* ---- (7.32) pieces with boxes round them ---- */
typedef struct {
    float l[3], u[3];
    bool any;
} SkcSpan;

/* A bone's box, as it lies in the object: the rows take its middle, their sizes its halves. */
static void span_body(SkcSpan *o, const SkcBox *b, const float *m)
{
    for (uint32_t j = 0; j < 3; j++) {
        const float *r = m + 4u * j;
        const float c = r[0] * b->c[0] + r[1] * b->c[1] + r[2] * b->c[2] + r[3], h = fabsf(r[0]) * b->h[0] + fabsf(r[1]) * b->h[1] + fabsf(r[2]) * b->h[2];
        const float l = c - h, u = c + h;
        o->l[j] = !o->any || l < o->l[j] ? l : o->l[j];
        o->u[j] = !o->any || u > o->u[j] ? u : o->u[j];
    }
    o->any = true;
}

/* dev: how far the weights' sum is from 1: a vertex lies that share of the way from the object's origin farther out or in. false: not a box. */
static bool span_hull(SkinCullHull *p, const SkcSpan *o, float dev)
{
    for (uint32_t j = 0; j < 3; j++) {
        const float c = o->l[j] * 0.5f + o->u[j] * 0.5f, a = o->u[j] - c, d = c - o->l[j], h = a > d ? a : d;
        p->c[j] = c;
        p->h[j] = (h + dev * (fabsf(c) + h)) * (1.0f + 0x1p-20f) + 1e-3f;
    }
    p->bone = SKINCULL_BODY;
    return o->any && fabsf(p->c[0]) + p->h[0] + fabsf(p->c[1]) + p->h[1] + fabsf(p->c[2]) + p->h[2] < 4.0f * SKC_FAR; /* false for no number too */
}

/* Of how many parts like this one a piece may be: as long as `far` of the way to it. */
static uint32_t piece_most(const SkcBox *b, const float *m, const float own[16], const float eye[3], float far)
{
    static const float still[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    const float *r = m ? m : still;
    float o[3], d2 = 0.0f;
    for (uint32_t j = 0; j < 3; j++) {
        o[j] = r[4u * j] * b->c[0] + r[4u * j + 1u] * b->c[1] + r[4u * j + 2u] * b->c[2] + r[4u * j + 3u];
    }
    for (uint32_t j = 0; j < 3; j++) {
        const float w = own[j] * o[0] + own[4u + j] * o[1] + own[8u + j] * o[2] + own[12u + j] - eye[j];
        d2 += w * w;
    }
    const float big = b->h[0] > b->h[1] ? b->h[0] : b->h[1], half = (big > b->h[2] ? big : b->h[2]) * sqrtf(own[0] * own[0] + own[1] * own[1] + own[2] * own[2]), n = (sqrtf(d2) - half) * far / (2.0f * half + 1.0f);
    return n > 1.0f ? n < 1000.0f ? (uint32_t)n : 1000u : 1u; /* no number: 1 */
}

int skincull_pieces(SkinCull *s, const SkinCullGeom *g, const float own[16], const float eye[3], float far, uint64_t bones, uint32_t nbones, const SkinCullRun *run, uint32_t runs, SkinCullPiece *out, uint32_t most,
                    SkinCullHull *hull, uint32_t room, uint32_t *hulls, const float (**rows)[12])
{
    SkpMesh *e = part_find(s, g);
    *rows = NULL;
    *hulls = 0;
    if (!e || e->st != SK_READY || e->used != s->present || s->phead - e->at > SKP_BOXES || !runs || most < runs) {
        return 0;
    }
    const SkcBox *const first = &s->pbox[e->at % SKP_BOXES], *b = first;
    if (g->sk) {
        uint32_t last = 0;
        for (uint32_t i = 0; i < e->boxes; i++) {
            last = first[i].bone > last ? first[i].bone : last;
        }
        const uint8_t *at = last < nbones ? s->cpu(bones, ((uint64_t)last + 1u) * 48u) : NULL;
        if (!at) {
            return 0;
        }
        copy_wide(s->pbone, at, ((size_t)last + 1u) * 48u);
        *rows = (const float (*)[12])s->pbone;
    }
    uint32_t n = 0, k = 0, used = 0;
    for (uint32_t i = 0; i < runs; i++) {
        const uint32_t from = run[i].first / e->part, to = from + (run[i].count + e->part - 1u) / e->part, end = run[i].first + run[i].count;
        for (; k < from; k++) {
            b += e->n[k] == SKP_WIDE ? 0u : e->n[k];
        }
        while (k < to) {
            SkinCullPiece *p = &out[n];
            const bool rest = n + (runs - i) >= most; /* no room for more of them: all of the run that is left */
            *p = (SkinCullPiece){.first = k * e->part, .hull = used};
            uint32_t parts = 0;
            bool bare = false;
            do {
                const uint32_t boxes = e->n[k];
                if (boxes == SKP_WIDE || used + boxes > room) {
                    if (parts && !rest) {
                        break; /* it gets one to itself, without boxes */
                    }
                    bare = true;
                    b += boxes == SKP_WIDE ? 0u : boxes;
                } else if (!bare) {
                    const bool one = part_one(e, k);
                    if (!rest && parts && piece_most(b, g->sk ? s->pbone[b->bone] : NULL, own, eye, far) <= parts) {
                        break;
                    }
                    if (one && e->dev == 0.0f) {
                        for (uint32_t x = 0; x < boxes; x++) {
                            hull[used++] = (SkinCullHull){{b[x].c[0], b[x].c[1], b[x].c[2]}, {b[x].h[0] + 1e-3f, b[x].h[1] + 1e-3f, b[x].h[2] + 1e-3f}, g->sk ? b[x].bone : SKINCULL_BODY};
                        }
                    } else {
                        SkcSpan o = {.any = false};
                        for (uint32_t x = 0; x < boxes; x++) {
                            span_body(&o, &b[x], s->pbone[b[x].bone]);
                        }
                        bare = !span_hull(&hull[used], &o, e->dev);
                        used += !bare;
                    }
                    b += boxes;
                } else {
                    b += boxes;
                }
                k++;
                parts++;
            } while (k < to && (rest || (!bare && parts < 1000u)));
            p->count = (k * e->part < end ? k * e->part : end) - p->first;
            p->hulls = bare ? 0u : used - p->hull;
            n++;
        }
    }
    *hulls = used;
    return (int)n;
}

bool skincull_hull(SkinCull *s, const SkinCullGeom *g, uint64_t bones, uint32_t nbones, SkinCullHull *out)
{
    SkcMesh *e = mesh_find(s, g);
    if (!e || e->st != SK_READY || e->used != s->present || s->head - e->at > SKC_BOXES || !e->n) {
        return false; /* skincull_test has just been asked about it: what it did not know, or held for later, is not known here either */
    }
    const SkcBox *box = &s->box[e->at % SKC_BOXES];
    const uint32_t n = e->n, last = box[n - 1u].bone;
    const uint8_t *at = last < nbones && last < 256u ? s->cpu(bones, ((uint64_t)last + 1u) * 48u) : NULL;
    if (!at) {
        return false;
    }
    copy_wide(s->pbone, at, ((size_t)last + 1u) * 48u);
    SkcSpan o = {.any = false};
    for (uint32_t i = 0; i < n; i++) {
        span_body(&o, &box[i], s->pbone[box[i].bone]);
    }
    return span_hull(out, &o, e->dev);
}

/* (7.32) The buffer a draw has its bones from is as large as the next power of two, and what lies behind the last of them was another draw's. So only those its vertices have a weight of are compared: the boxes' (one a bone, in their order). */
int skincull_stays(SkinCull *s, const SkinCullGeom *g, uint64_t b0, uint64_t b1, uint32_t nbones)
{
    const SkcMesh *const e = mesh_find(s, g);
    if (!e || e->st != SK_READY || e->used != s->present || !e->n || s->head - e->at > SKC_BOXES) {
        return -1;
    }
    const SkcBox *const box = &s->box[e->at % SKC_BOXES];
    const uint32_t n = e->n, last = box[n - 1u].bone;
    const uint8_t *const x = last < nbones ? s->cpu(b0, ((uint64_t)last + 1u) * 48u) : NULL, *const y = x ? s->cpu(b1, ((uint64_t)last + 1u) * 48u) : NULL;
    if (!y) {
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) { /* whoever breathes differs in the first ones */
        uint64_t a[6], b[6];
        memcpy(a, x + (size_t)box[i].bone * 48u, 48);
        memcpy(b, y + (size_t)box[i].bone * 48u, 48);
        if (memcmp(a, b, 48) != 0) {
            return 0;
        }
    }
    return 1;
}
