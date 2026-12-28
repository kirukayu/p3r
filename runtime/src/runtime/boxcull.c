/* Draws that cannot pass a sample, by the boxes of their mesh sections: boxcull.h says what, README.md why it is exact. */
#include "boxcull.h"

#include <math.h>
#include <string.h>

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

#define BXC_SETS 512u       /* sections */
#define BXC_WAYS 4u
#define BXC_ENTRIES (BXC_SETS * BXC_WAYS)
#define BXC_DSETS 256u      /* draws of the G-buffer: a section with its objects */
#define BXC_DWAYS 8u
#define BXC_DRAWS (BXC_DSETS * BXC_DWAYS)
#define BXC_LIVE 512u       /* draws that passed nothing lately */
#define BXC_SPOTS 8u        /* places of a section's memory looked at again */
#define BXC_LOOKS 32u       /* sections looked at in all places in a frame at most: 3 to 4 us each */
#define BXC_AGE 3u          /* presents a section was known for before it is read: its memory may still be on its way */
#define BXC_PROVE 2u        /* presents after a section was boxed in which all of its places are looked at: a mesh written anew in every frame does not get past them */
#define BXC_WAITS 512u
#define BXC_CHUNK 4096u
#define BXC_VERTS 12288u    /* vertices kept while a section is boxed; one with more gets a single box */
#define BXC_COUNT 196608u   /* indices of a section at most */
#define BXC_CELLS 64u
#define BXC_GAIN 0.04f      /* a box more must take so much of the section's own surface away */
#define BXC_ROWS 4096u      /* objects whose rows are kept */
#define BXC_SETTLED 5u      /* presents without an upload after which no frame in flight writes an object's rows any more */
#define BXC_REST 5u         /* a draw whose boxes always pass is asked about again after 2, 4 ... 2^5 to 2^6 frames */
#ifndef BXC_EPS
#define BXC_EPS 0x1p-18f    /* as SKC_EPS: every sum here and in the shader is off by at most so much of the sum of its terms' sizes */
#endif
#ifndef BXC_GUARD
#define BXC_GUARD 8.0f      /* a plane lies this over the viewport's size outside: four pixels */
#endif
#define BXC_FAR 1e7f
#define BXC_CALM 16u        /* TEST: presents without one of a section's draws outside, after which it is asked about */
#ifndef BXC_FOURTH          /* the sliding test wants every answer: 0 */
#define BXC_FOURTH 3u       /* in every fourth present only */
#endif

enum { BX_EMPTY, BX_NEW, BX_WAIT, BX_READY, BX_NEVER };

typedef struct {
    BoxCullGeom g;
    uint32_t made, used, serial;
    uint32_t gone;   /* TEST: the present one of its draws was outside last */
    uint32_t v0, v1; /* vertices of the stream, the first and the last */
    uint8_t st, n, turn, zero;
    float c[BOXCULL_BOXES][3], h[BOXCULL_BOXES][3];
    uint32_t mark[BXC_SPOTS];
} BxSection;

typedef struct {
    uint64_t key;
    uint32_t section, serial; /* its section's place, and which one that was */
    uint32_t seen;            /* the present it was offered last */
    uint32_t ask, ask_at;     /* its place in the batch of the present ask_at */
    uint32_t rest;            /* not asked about before this present */
    uint16_t gen;
    uint8_t n, empty, live, streak;
    uint32_t id[BOXCULL_IDS];
} BxDraw;

typedef struct {
    float m[16];
} BxRows;

struct BoxCull {
    BoxCullCpu cpu;
    uint32_t present, serial, looks, wait_r, wait_w, nlive, drawn;
    BoxCullStats st;
    BxSection sec[BXC_ENTRIES];
    BxDraw draw[BXC_DRAWS];
    uint16_t wait[BXC_WAITS], live[BXC_LIVE];
    /* the scene buffer's rows */
    uint64_t scene;
    uint32_t scene_size, scene_at;
    uint32_t sent[BXC_ROWS]; /* the present after the last upload of it seen, 0: none since the buffer is known */
    uint8_t have[BXC_ROWS];
    /* the section being boxed */
    BxSection *now;
    uint32_t step, done, bad, mark[BXC_SPOTS], cut[3];
    float lo[3], hi[3], at[3], per[3];
    float clo[BXC_CELLS][3], chi[BXC_CELLS][3];
    _Alignas(64) uint8_t buf[BXC_CHUNK];
    _Alignas(64) float pos[BXC_VERTS * 3u + 1u];
    _Alignas(64) BxRows rows[BXC_ROWS];
};

size_t boxcull_size(void)
{
    return sizeof(BoxCull);
}

BoxCull *boxcull_init(void *mem, BoxCullCpu cpu)
{
    BoxCull *s = mem;
    memset(s, 0, sizeof(*s));
    s->cpu = cpu;
    return s;
}

void boxcull_reset(BoxCull *s)
{
    const BoxCullCpu cpu = s->cpu;
    const uint32_t present = s->present, serial = s->serial;
    boxcull_init(s, cpu);
    s->present = present;
    s->serial = serial;
}

/* The game's memory is not cached for the processor: each load is a bus transaction, so it is read in the widest ones. */
static void copy_wide(void *to, const uint8_t *from, size_t n)
{
#ifdef __ARM_NEON
    uint8_t *d = to;
    size_t i = 0;
    for (; i + 64u <= n; i += 64u) {
        vst1q_u8_x4(d + i, vld1q_u8_x4(from + i));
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

/* ---- a section's memory: is it still the one the boxes are of ---- */
static bool spot(const BoxCull *s, const BxSection *e, uint32_t k, uint32_t *mark)
{
    const uint32_t isz = e->g.wide ? 4u : 2u;
    const uint64_t i = (uint64_t)k * (e->g.count - 1u) / (BXC_SPOTS - 1u), v = e->v0 + (uint64_t)k * (e->v1 - e->v0) / (BXC_SPOTS - 1u);
    const uint8_t *ix = s->cpu(e->g.ib + i * isz, isz), *pos = ix ? s->cpu(e->g.vb + v * 12u, 12) : NULL;
    if (!pos) {
        return false;
    }
    uint32_t w[4] = {0}, h = 0x811C9DC5u;
    memcpy(&w[0], ix, isz);
    memcpy(&w[1], pos, 12);
    for (uint32_t j = 0; j < 4; j++) {
        h = mix(h, w[j]);
    }
    *mark = h;
    return true;
}

static bool spots(const BoxCull *s, const BxSection *e, uint32_t mark[BXC_SPOTS])
{
    for (uint32_t k = 0; k < BXC_SPOTS; k++) {
        if (!spot(s, e, k, &mark[k])) {
            return false;
        }
    }
    return true;
}

/* ---- making boxes ---- */
static void build_drop(BoxCull *s, uint8_t st)
{
    s->now->st = st;
    s->now->made = s->present;
    s->now = NULL;
}

static bool build_start(BoxCull *s)
{
    while (s->wait_r != s->wait_w) {
        BxSection *e = &s->sec[s->wait[s->wait_r++ % BXC_WAITS]];
        if (e->st != BX_WAIT) {
            continue; /* its place went to another */
        }
        if (e->used + 2u < s->present) {
            e->st = BX_NEW; /* no longer drawn */
            continue;
        }
        s->now = e;
        s->step = s->done = s->bad = 0;
        e->v0 = ~0u;
        e->v1 = 0;
        for (uint32_t k = 0; k < 3; k++) {
            s->lo[k] = INFINITY;
            s->hi[k] = -INFINITY;
        }
        return true;
    }
    return false;
}

/* The next piece of the index list into buf; 0: no address now. */
static uint32_t indices(BoxCull *s, const BxSection *e, uint32_t most)
{
    const uint32_t isz = e->g.wide ? 4u : 2u, left = e->g.count - s->done, n = left < most ? left : most;
    const uint8_t *p = s->cpu(e->g.ib + (uint64_t)s->done * isz, (uint64_t)n * isz);
    if (!p) {
        build_drop(s, BX_NEW); /* asked again */
        return 0;
    }
    copy_wide(s->buf, p, (size_t)n * isz);
    return n;
}

static inline uint32_t index_at(const BoxCull *s, uint32_t wide, uint32_t i)
{
    return wide ? ((const uint32_t *)(const void *)s->buf)[i] : ((const uint16_t *)(const void *)s->buf)[i];
}

static uint32_t build_range(BoxCull *s, BxSection *e)
{
    const uint32_t isz = e->g.wide ? 4u : 2u, n = indices(s, e, BXC_CHUNK / isz);
    if (!n) {
        return 0;
    }
    uint32_t lo = ~0u, hi = 0;
    if (e->g.wide) {
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t x = index_at(s, 1, i);
            lo = x < lo ? x : lo;
            hi = x > hi ? x : hi;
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
        if (a < 0 || (b + 1) * 12 > (int64_t)e->g.vb_size) {
            build_drop(s, BX_NEVER);
            return n * isz;
        }
        e->v0 = (uint32_t)a;
        e->v1 = (uint32_t)b;
        s->step = 1;
        s->done = 0;
        if (!spots(s, e, s->mark)) {
            build_drop(s, BX_NEW);
        }
    }
    return n * isz;
}

/* All vertices between the first and the last: kept, and one box round them. */
static uint32_t build_vertices(BoxCull *s, BxSection *e)
{
    const uint32_t first = e->v0 + s->done, left = e->v1 - first + 1u, most = BXC_CHUNK / 12u, n = left < most ? left : most;
    const bool keep = e->v1 - e->v0 < BXC_VERTS;
    float *to = keep ? s->pos + 3u * s->done : (float *)(void *)s->buf;
    const uint8_t *p = s->cpu(e->g.vb + (uint64_t)first * 12u, (uint64_t)n * 12u);
    if (!p) {
        build_drop(s, BX_NEW);
        return 0;
    }
    copy_wide(to, p, (size_t)n * 12u);
    uint32_t bad = 0;
    for (uint32_t i = 0; i < n; i++) {
        for (uint32_t k = 0; k < 3; k++) {
            const float v = to[3u * i + k];
            bad |= !(fabsf(v) < BXC_FAR); /* true for no number too */
            s->lo[k] = v < s->lo[k] ? v : s->lo[k];
            s->hi[k] = v > s->hi[k] ? v : s->hi[k];
        }
    }
    s->bad |= bad;
    s->done += n;
    if (first + n > e->v1) {
        s->done = 0;
        s->step = keep && !s->bad ? 2 : 3;
        /* 64 cells: the longest side is halved six times */
        s->cut[0] = s->cut[1] = s->cut[2] = 1;
        for (uint32_t j = 0; j < 6; j++) {
            uint32_t a = 0;
            for (uint32_t k = 1; k < 3; k++) {
                a = (s->hi[k] - s->lo[k]) / (float)s->cut[k] > (s->hi[a] - s->lo[a]) / (float)s->cut[a] ? k : a;
            }
            s->cut[a] *= 2u;
        }
        for (uint32_t k = 0; k < 3; k++) {
            const float ext = s->hi[k] - s->lo[k];
            s->per[k] = ext > 0.0f ? (float)s->cut[k] / (3.0f * ext) : 0.0f; /* the sum of three corners is asked, not their mean */
        }
        for (uint32_t i = 0; i < BXC_CELLS; i++) {
            for (uint32_t k = 0; k < 3; k++) {
                s->clo[i][k] = INFINITY;
                s->chi[i][k] = -INFINITY;
            }
        }
    }
    return n * 12u;
}

/* Each triangle into the cell its middle lies in: a cell's box holds all of the triangles that went there. */
static uint32_t build_cells(BoxCull *s, BxSection *e)
{
    const uint32_t isz = e->g.wide ? 4u : 2u, n = indices(s, e, BXC_CHUNK / isz / 3u * 3u), low = e->v0 - (uint32_t)e->g.base_vertex;
    if (!n) {
        return 0;
    }
    const uint32_t have = e->v1 - e->v0;
    for (uint32_t i = 0; i + 2 < n; i += 3) {
        const uint32_t a = index_at(s, e->g.wide, i) - low, b = index_at(s, e->g.wide, i + 1) - low, c = index_at(s, e->g.wide, i + 2) - low;
        if (a > have || b > have || c > have) { /* the list changed meanwhile */
            build_drop(s, BX_NEW);
            return n * isz;
        }
        const float *p = s->pos + 3u * a, *q = s->pos + 3u * b, *r = s->pos + 3u * c;
        uint32_t cell = 0;
        for (uint32_t k = 0; k < 3; k++) {
            const float f = (p[k] + q[k] + r[k] - 3.0f * s->lo[k]) * s->per[k];
            int32_t g = (int32_t)f;
            g = g < 0 ? 0 : g >= (int32_t)s->cut[k] ? (int32_t)s->cut[k] - 1 : g;
            cell = cell * s->cut[k] + (uint32_t)g;
        }
        float *lo = s->clo[cell], *hi = s->chi[cell];
        for (uint32_t k = 0; k < 3; k++) {
            float m = p[k] < q[k] ? p[k] : q[k], x = p[k] > q[k] ? p[k] : q[k];
            m = r[k] < m ? r[k] : m;
            x = r[k] > x ? r[k] : x;
            lo[k] = m < lo[k] ? m : lo[k];
            hi[k] = x > hi[k] ? x : hi[k];
        }
    }
    s->done += n;
    if (s->done >= e->g.count) {
        s->step = 3;
    }
    return n * isz;
}

typedef struct {
    uint8_t a[3], b[3]; /* cells from a up to and without b */
    float lo[3], hi[3];
} BxGroup;

static float surface(const float lo[3], const float hi[3])
{
    const float x = hi[0] - lo[0], y = hi[1] - lo[1], z = hi[2] - lo[2];
    return x >= 0.0f ? x * y + y * z + z * x : 0.0f;
}

static void gather(const BoxCull *s, BxGroup *g)
{
    for (uint32_t k = 0; k < 3; k++) {
        g->lo[k] = INFINITY;
        g->hi[k] = -INFINITY;
    }
    for (uint32_t x = g->a[0]; x < g->b[0]; x++) {
        for (uint32_t y = g->a[1]; y < g->b[1]; y++) {
            for (uint32_t z = g->a[2]; z < g->b[2]; z++) {
                const uint32_t c = (x * s->cut[1] + y) * s->cut[2] + z;
                for (uint32_t k = 0; k < 3; k++) {
                    g->lo[k] = s->clo[c][k] < g->lo[k] ? s->clo[c][k] : g->lo[k];
                    g->hi[k] = s->chi[c][k] > g->hi[k] ? s->chi[c][k] : g->hi[k];
                }
            }
        }
    }
}

/* The cut of a group that leaves the least surface: how much less, and the two halves. */
static float cut_best(const BoxCull *s, const BxGroup *g, BxGroup half[2])
{
    float best = 0.0f;
    const float all = surface(g->lo, g->hi);
    for (uint32_t k = 0; k < 3; k++) {
        for (uint32_t c = g->a[k] + 1u; c < g->b[k]; c++) {
            BxGroup l = *g, r = *g;
            l.b[k] = r.a[k] = (uint8_t)c;
            gather(s, &l);
            gather(s, &r);
            const float gain = all - surface(l.lo, l.hi) - surface(r.lo, r.hi);
            if (gain > best) {
                best = gain;
                half[0] = l;
                half[1] = r;
            }
        }
    }
    return best;
}

static void build_end(BoxCull *s, BxSection *e)
{
    uint32_t mark[BXC_SPOTS];
    if (s->bad) {
        build_drop(s, BX_NEVER);
        return;
    }
    if (!spots(s, e, mark) || memcmp(mark, s->mark, sizeof(mark)) != 0) {
        build_drop(s, BX_NEW); /* something else came into its memory meanwhile */
        s->st.stale++;
        return;
    }
    BxGroup g[BOXCULL_BOXES], half[BOXCULL_BOXES][2];
    float gain[BOXCULL_BOXES];
    uint32_t n = 1;
    memset(g, 0, sizeof(g));
    if (e->v1 - e->v0 < BXC_VERTS) {
        for (uint32_t k = 0; k < 3; k++) {
            g[0].b[k] = (uint8_t)s->cut[k];
        }
        gather(s, &g[0]);
        const float least = surface(g[0].lo, g[0].hi) * BXC_GAIN;
        gain[0] = cut_best(s, &g[0], half[0]);
        while (n < BOXCULL_BOXES) {
            uint32_t j = 0;
            for (uint32_t i = 1; i < n; i++) {
                j = gain[i] > gain[j] ? i : j;
            }
            if (!(gain[j] > least)) {
                break;
            }
            g[n] = half[j][1];
            g[j] = half[j][0];
            gain[j] = cut_best(s, &g[j], half[j]);
            gain[n] = cut_best(s, &g[n], half[n]);
            n++;
        }
    } else {
        memcpy(g[0].lo, s->lo, sizeof(s->lo));
        memcpy(g[0].hi, s->hi, sizeof(s->hi));
    }
    for (uint32_t i = 0; i < n; i++) {
        for (uint32_t k = 0; k < 3; k++) {
            const float c = g[i].lo[k] * 0.5f + g[i].hi[k] * 0.5f, a = g[i].hi[k] - c, d = c - g[i].lo[k];
            e->c[i][k] = c;
            e->h[i][k] = (a > d ? a : d) * (1.0f + 0x1p-22f); /* both ends inside, whatever the middle was rounded to */
            s->bad |= !(e->h[i][k] >= 0.0f);
        }
    }
    if (s->bad) {
        build_drop(s, BX_NEVER);
        return;
    }
    e->n = (uint8_t)n;
    e->gone = s->present;
    memcpy(e->mark, mark, sizeof(mark));
    e->st = BX_READY;
    e->made = s->present;
    s->now = NULL;
    s->st.built++;
}

void boxcull_frame(BoxCull *s, uint32_t present, uint32_t budget)
{
    s->present = present;
    s->looks = BXC_LOOKS;
    uint32_t read = 0;
    while (read < budget && (s->now || build_start(s))) {
        BxSection *e = s->now;
        read += s->step == 0 ? build_range(s, e) : s->step == 1 ? build_vertices(s, e) : build_cells(s, e);
        if (s->now && s->step == 3) {
            build_end(s, e);
        }
    }
    s->st.build_bytes += read;
}

/* ---- a section ---- */
static uint64_t geom_hash(const BoxCullGeom *g)
{
    return ((g->ib >> 1) ^ (uint64_t)g->count << 40) * 0x9E3779B97F4A7C15ull ^ (g->vb >> 4) * 0xC2B2AE3D27D4EB4Full;
}

static bool geom_same(const BoxCullGeom *a, const BoxCullGeom *b)
{
    return a->ib == b->ib && a->count == b->count && a->vb == b->vb && a->wide == b->wide && a->base_vertex == b->base_vertex && a->vb_size == b->vb_size;
}

/* Whether a known section's boxes may be used in this frame; it is drawn. */
static bool fresh(BoxCull *s, BxSection *e)
{
    const uint32_t gap = s->present - e->used, number = (uint32_t)(e - s->sec);
    if (e->st != BX_READY) {
        e->used = s->present;
        if (e->st == BX_NEW && s->present - e->made >= BXC_AGE && s->wait_w - s->wait_r < BXC_WAITS) {
            s->wait[s->wait_w++ % BXC_WAITS] = (uint16_t)number;
            e->st = BX_WAIT;
        }
        s->st.never += e->st == BX_NEVER;
        return false;
    }
    if (!gap) {
        return true;
    }
    /* Not drawn in the last frame: its memory may be another mesh's by now, so all places are looked at; else one now and then. */
    bool same = true;
    if (gap > 1u || s->present - e->made <= BXC_PROVE) {
        if (!s->looks) {
            return false; /* used stays: it is looked at the next time */
        }
        s->looks--;
        uint32_t mark[BXC_SPOTS];
        same = spots(s, e, mark) && memcmp(mark, e->mark, sizeof(mark)) == 0;
    } else if (((s->present + number) & 7u) == 0) {
        const uint32_t k = e->turn++ % BXC_SPOTS;
        uint32_t mark = 0;
        same = spot(s, e, k, &mark) && mark == e->mark[k];
    }
    e->used = s->present;
    if (!same) {
        e->st = gap > 1u ? BX_NEW : BX_NEVER; /* changed while it was drawn: it will again */
        e->made = s->present;
        e->serial = ++s->serial; /* what was asked of the old one holds no longer */
        s->st.stale++;
    }
    return same;
}

/* The section with its boxes, NULL: none yet, or never. *at: its place, whatever comes back (BXC_ENTRIES: none). */
static const BxSection *section(BoxCull *s, const BoxCullGeom *g, uint64_t h, uint32_t *at)
{
    BxSection *way = &s->sec[(uint32_t)(h >> 40) % BXC_SETS * BXC_WAYS], *old = way, *e = NULL;
    for (uint32_t i = 0; i < BXC_WAYS; i++) {
        if (way[i].st != BX_EMPTY && geom_same(&way[i].g, g)) {
            e = &way[i];
            break;
        }
        if (old->st != BX_EMPTY && (way[i].st == BX_EMPTY || way[i].used < old->used)) {
            old = &way[i];
        }
    }
    *at = BXC_ENTRIES;
    if (!e) {
        if (g->count < 3u || g->count % 3u || g->count > BXC_COUNT || s->now == old || (old->st != BX_EMPTY && old->used + 2u > s->present)) {
            s->st.full++;
            return NULL;
        }
        memset(old, 0, sizeof(*old));
        old->g = *g;
        old->st = BX_NEW;
        old->made = old->used = s->present;
        old->serial = ++s->serial;
        *at = (uint32_t)(old - s->sec);
        return NULL;
    }
    *at = (uint32_t)(e - s->sec);
    return fresh(s, e) ? e : NULL;
}

uint32_t boxcull_boxes(BoxCull *s, const BoxCullGeom *g, float out[BOXCULL_BOXES][6])
{
    uint32_t at;
    const BxSection *e = section(s, g, geom_hash(g), &at);
    for (uint32_t i = 0; e && i < e->n; i++) {
        memcpy(out[i], e->c[i], 12);
        memcpy(out[i] + 3, e->h[i], 12);
    }
    return e ? e->n : 0;
}

/* ---- ASK ---- */
uint32_t boxcull_batch(BoxCull *s, BoxCullInst *inst, BoxCullAsk *ask)
{
    uint32_t n = 0, at = 0, kept = 0;
    for (uint32_t i = 0; i < s->nlive; i++) {
        BxDraw *d = &s->draw[s->live[i]];
        if (!d->n || !d->empty || d->seen + 4u < s->present) {
            d->live = 0; /* something of it shows, or it is gone: until it passes nothing again */
            continue;
        }
        s->live[kept++] = s->live[i];
        const BxSection *e = &s->sec[d->section];
        if (d->seen + 1u != s->present || (int32_t)(d->rest - s->present) > 0 || e->serial != d->serial || e->st != BX_READY || n == BOXCULL_ASKS ||
            at + (uint32_t)e->n * d->n > BOXCULL_INSTS) {
            continue;
        }
        ask[n].first = at;
        for (uint32_t k = 0; k < d->n; k++) {
            for (uint32_t b = 0; b < e->n; b++) {
                BoxCullInst t = {.id = d->id[k]};
                memcpy(t.c, e->c[b], 12);
                memcpy(t.h, e->h[b], 12);
                memcpy(&inst[at++], &t, sizeof(t));
            }
        }
        ask[n].count = at - ask[n].first;
        d->ask = n++;
        d->ask_at = s->present;
    }
    s->nlive = kept;
    s->st.asks += n;
    s->st.insts += at;
    return n;
}

static BxDraw *draws_of(BoxCull *s, uint64_t key)
{
    return &s->draw[(uint32_t)(key >> 20) % BXC_DSETS * BXC_DWAYS];
}

static uint32_t draw_seen(BoxCull *s, BxDraw *d, uint32_t *ask)
{
    d->seen = s->present;
    if (d->ask_at == s->present) {
        *ask = d->ask;
        s->st.used++;
    }
    return (uint32_t)(d - s->draw) | (uint32_t)d->gen << 16;
}

uint32_t boxcull_draw(BoxCull *s, uint64_t key, const BoxCullGeom *g, uint32_t *ask)
{
    *ask = BOXCULL_NONE;
    s->st.draws++;
    BxDraw *way = draws_of(s, key);
    for (uint32_t i = 0; i < BXC_DWAYS; i++) {
        BxDraw *d = &way[i];
        if (d->key != key || !d->n) {
            continue;
        }
        BxSection *e = &s->sec[d->section];
        if (e->serial != d->serial || !geom_same(&e->g, g) || !fresh(s, e)) {
            if (e->serial != d->serial) {
                d->n = 0; /* its section is another one's now */
            }
            return BOXCULL_NONE;
        }
        s->st.known++;
        return draw_seen(s, d, ask);
    }
    return BOXCULL_NEW;
}

uint32_t boxcull_add(BoxCull *s, uint64_t key, const BoxCullGeom *g, const uint32_t *ids, uint32_t n)
{
    if (!n || n > BOXCULL_IDS) {
        return BOXCULL_NONE;
    }
    uint32_t at;
    const BxSection *e = section(s, g, geom_hash(g), &at);
    if (!e) {
        return BOXCULL_NONE; /* made known, or being boxed */
    }
    BxDraw *way = draws_of(s, key), *d = way;
    for (uint32_t i = 1; i < BXC_DWAYS; i++) {
        d = d->n && (!way[i].n || way[i].seen < d->seen) ? &way[i] : d;
    }
    if (d->live || (d->n && d->seen + 1u >= s->present)) {
        s->st.full++;
        return BOXCULL_NONE;
    }
    const uint16_t gen = (uint16_t)(d->gen + 1u);
    memset(d, 0, sizeof(*d));
    d->gen = gen;
    d->key = key;
    d->section = at;
    d->serial = e->serial;
    d->n = (uint8_t)n;
    d->ask_at = s->present - 1u;
    d->rest = s->present;
    memcpy(d->id, ids, n * 4u);
    uint32_t none;
    return draw_seen(s, d, &none);
}

void boxcull_answer(BoxCull *s, uint32_t draw, bool empty, int boxes)
{
    const uint32_t i = draw & 0xFFFFu;
    if (draw == BOXCULL_NONE || i >= BXC_DRAWS) {
        return;
    }
    BxDraw *d = &s->draw[i];
    if (!d->n || d->gen != draw >> 16) {
        return; /* its place went to another draw */
    }
    s->st.hid += boxes == 0;
    s->st.passed += boxes > 0;
    if (!empty) {
        d->empty = 0;
        d->streak = 0;
        return;
    }
    if (boxes > 0) { /* nothing of it shows, but its boxes do: asked about less and less often */
        s->st.wasted++;
        d->streak = (uint8_t)(d->streak < BXC_REST ? d->streak + 1u : BXC_REST);
        const uint32_t wait = 1u << d->streak;
        d->rest = s->present + wait + (i & (wait - 1u)); /* not all in the same frame */
    } else if (boxes == 0) {
        d->streak = 0;
    }
    d->empty = 1;
    if (!d->live && s->nlive < BXC_LIVE) {
        d->live = 1;
        s->live[s->nlive++] = (uint16_t)i;
    }
}

/* ---- TEST: the scene buffer's rows ---- */
void boxcull_scene(BoxCull *s, uint64_t scene, uint32_t size)
{
    if (s->scene == scene && s->scene_size == size) {
        return;
    }
    s->scene = scene;
    s->scene_size = size;
    s->scene_at = s->present;
    memset(s->sent, 0, sizeof(s->sent));
    memset(s->have, 0, sizeof(s->have));
}

void boxcull_scatter(BoxCull *s, uint32_t rows, uint32_t n, uint64_t ids, uint64_t data)
{
    if (rows != 37u || !n || n > 65536u) {
        if (n) { /* not an upload of whole objects: whatever it writes, nothing kept is certain any more */
            const uint64_t scene = s->scene;
            s->scene = ~scene;
            boxcull_scene(s, scene, s->scene_size);
        }
        return;
    }
    for (uint32_t i = 0; i < n; i += 256u) {
        uint32_t id[256];
        const uint32_t k = n - i < 256u ? n - i : 256u;
        const uint8_t *p = s->cpu(ids + (uint64_t)i * 4u, (uint64_t)k * 4u);
        if (!p) {
            const uint64_t scene = s->scene;
            s->scene = ~scene;
            boxcull_scene(s, scene, s->scene_size);
            return;
        }
        copy_wide(id, p, (size_t)k * 4u);
        for (uint32_t j = 0; j < k; j++) {
            if (id[j] >= BXC_ROWS) {
                continue;
            }
            const uint8_t *q = s->cpu(data + (uint64_t)(i + j) * 592u, 64);
            s->sent[id[j]] = s->present + 1u;
            s->have[id[j]] = q != NULL;
            if (q) {
                copy_wide(s->rows[id[j]].m, q, 64);
            }
        }
    }
}

const float *boxcull_rows(BoxCull *s, uint32_t id)
{
    if (id >= BXC_ROWS || !s->scene) {
        s->st.norow++;
        return NULL;
    }
    if (!s->have[id]) {
        /* Not sent since the buffer is known (or not read then): out of the buffer itself, once no frame in flight writes it any more. */
        const uint32_t last = s->sent[id] ? s->sent[id] - 1u : s->scene_at;
        const uint64_t off = (uint64_t)id * 592u;
        const uint8_t *p = s->present - last > BXC_SETTLED && off + 64u <= s->scene_size ? s->cpu(s->scene + off, 64) : NULL;
        if (!p) {
            s->st.norow++;
            return NULL;
        }
        copy_wide(s->rows[id].m, p, 64);
        s->have[id] = 1;
    }
    return s->rows[id].m;
}

/* ---- TEST: the side planes ---- */
bool boxcull_pass(BoxCullPass *p, const float x[4], const float y[4], const float w[4], const float move[3], float vw, float vh, float clamp)
{
    p->ok = false;
    if (!(vw >= 8.0f) || !(vh >= 8.0f) || (!(clamp <= 0.0f) && !(w[0] == 0.0f && w[1] == 0.0f && w[2] == 0.0f && w[3] == 1.0f))) {
        return false;
    }
    const float gx = 1.0f + BXC_GUARD / vw, gy = 1.0f + BXC_GUARD / vh;
    for (uint32_t k = 0; k < 4; k++) {
        p->m[k][0] = w[k] * gx + x[k];
        p->m[k][1] = w[k] * gx - x[k];
        p->m[k][2] = w[k] * gy + y[k];
        p->m[k][3] = w[k] * gy - y[k];
        p->a[k][0] = p->a[k][1] = fabsf(w[k]) * gx + fabsf(x[k]);
        p->a[k][2] = p->a[k][3] = fabsf(w[k]) * gy + fabsf(y[k]);
    }
    memcpy(p->move, move, sizeof(p->move));
    p->ok = true;
    return true;
}

bool boxcull_out(BoxCull *s, const BoxCullPass *p, const BoxCullGeom *g, const float m[16])
{
    if (!p->ok) {
        return false;
    }
    uint32_t at;
    const BxSection *e = section(s, g, geom_hash(g), &at);
    if (!e) {
        return false;
    }
    if (s->present - e->gone > BXC_CALM && ((s->present + at) & BXC_FOURTH)) {
        return false;
    }
    s->st.tested++;
#ifdef __ARM_NEON
    float32x4_t pm[4], pa[4], q[4], a[4];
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
        q[i] = vfmaq_n_f32(vfmaq_n_f32(vmulq_n_f32(pm[0], t[0]), pm[1], t[1]), pm[2], t[2]);
        a[i] = vfmaq_n_f32(vfmaq_n_f32(vmulq_n_f32(pa[0], u[0]), pa[1], u[1]), pa[2], u[2]);
    }
    q[3] = vaddq_f32(q[3], pm[3]);
    a[3] = vaddq_f32(a[3], pa[3]);
    for (uint32_t b = 0; b < e->n; b++) {
        const float *c = e->c[b], *h = e->h[b];
        float32x4_t f = q[3], r = a[3];
        for (uint32_t k = 0; k < 3; k++) {
            f = vfmaq_n_f32(vfmaq_n_f32(f, q[k], c[k]), vabsq_f32(q[k]), h[k]);
            r = vfmaq_n_f32(r, a[k], fabsf(c[k]) + h[k]);
        }
        f = vfmaq_n_f32(f, r, BXC_EPS);
        if (!vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(vcltzq_f32(f))), 0)) { /* false for no number */
            return false;
        }
    }
#else
    float q[4][4], a[4][4];
    for (uint32_t i = 0; i < 4; i++) {
        float t[3], u[3];
        for (uint32_t k = 0; k < 3; k++) {
            t[k] = i < 3 ? m[4u * i + k] : m[12u + k] + p->move[k];
            u[k] = i < 3 ? fabsf(t[k]) : fabsf(m[12u + k]) + fabsf(p->move[k]);
        }
        for (uint32_t k = 0; k < 4; k++) {
            q[i][k] = t[0] * p->m[0][k] + t[1] * p->m[1][k] + t[2] * p->m[2][k] + (i == 3 ? p->m[3][k] : 0.0f);
            a[i][k] = u[0] * p->a[0][k] + u[1] * p->a[1][k] + u[2] * p->a[2][k] + (i == 3 ? p->a[3][k] : 0.0f);
        }
    }
    for (uint32_t b = 0; b < e->n; b++) {
        const float *c = e->c[b], *h = e->h[b];
        bool beyond = false;
        for (uint32_t k = 0; k < 4; k++) {
            float f = q[3][k], r = a[3][k];
            for (uint32_t i = 0; i < 3; i++) {
                f += q[i][k] * c[i] + fabsf(q[i][k]) * h[i];
                r += a[i][k] * (fabsf(c[i]) + h[i]);
            }
            beyond |= f + r * BXC_EPS < 0.0f; /* false for no number */
        }
        if (!beyond) {
            return false;
        }
    }
#endif
    s->sec[at].gone = s->present;
    s->st.out++;
    return true;
}

void boxcull_stats(BoxCull *s, BoxCullStats *out)
{
    *out = s->st;
    out->sections = 0;
    out->live = s->nlive;
    for (uint32_t i = 0; i < BXC_ENTRIES; i++) {
        out->sections += s->sec[i].st == BX_READY;
    }
    memset(&s->st, 0, sizeof(s->st));
}
