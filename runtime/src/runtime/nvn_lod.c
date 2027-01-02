/*
 * P3R fork (sf173), gpu_lod: the meshes, lists and memory behind o2n/lod.h (notes/pixel_geometry has the pack's making).
 *
 * The pack (shaders.lod, notes/pixel_geometry/make_pack.py): a head, a key table that stays in memory, and one record a mesh:
 * its tables (what the game can draw of it, its parts, their levels), read when the mesh is first drawn, and behind them the index
 * lists, each read when a draw first wants it. (sf179) The lists are coded by meshoptimizer's index codec, about a third of their size.
 *
 * A mesh is known by its vertex count (the game binds the positions with exactly 12 bytes a vertex) and 16 positions spread over it;
 * an index list by its count, its width and 16 of its indices (ident.py does the same sums). Both are looked at when a pair of
 * buffers is first drawn and a value or two again later, at once when the pair was not drawn for some frames.
 *
 * The pool is one block of GPU memory cut into slots in the order of their addresses; room is found by walking on from the last
 * place over free slots and lists no draw used for a while. The reader thread only copies into slots it was given.
 */
#ifndef O2N_LOD_HARNESS
#include <switch.h>

#include <deko3d.h>
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef O2N_LOD_HARNESS
#include "nvn_priv.h"
#include "o2n/gfx.h"
#include "o2n/log.h"
#include "o2n/util.h"
#else
#include "harness.h"
#endif
#include "o2n/lod.h"

/* ---- the pack ---- */
#define LOD_MAGIC "O2NLOD04"
#define LOD_NONE 0xFFFFFFFFu
typedef struct {
    char magic[8];
    uint32_t meshes;
    uint32_t most_tables, most_list; /* the largest mesh's tables and the largest list, bytes as the file has them */
    uint32_t zero;
    uint64_t size;
    uint32_t nvs; /* vertex shaders, behind the keys */
    uint8_t pad[28];
} LodHead;
typedef struct {
    uint64_t head, key;  /* sums over the first three positions, over 16 spread over all v (sorted by head, then the largest v first) */
    uint32_t v;
    uint32_t at, tables; /* the record's place in the file / 16; its tables' bytes */
    uint32_t zero;
} LodKey;
typedef struct {
    uint32_t v, nlevels, data, bytes; /* vertices; levels of all parts; where the lists start behind the record's start; their bytes */
    uint16_t nranges, nparts;
    uint8_t wide, posed, pad[2]; /* 32-bit indices; bit 0: the crowd (o2n_lod_posed), bit 1: bones, and all of it goes with one (o2n_lod_stiff) */
    float c[3], r;               /* a sphere around it */
    uint32_t more[6];
} LodMeshFile;
typedef struct {
    uint64_t key;
    uint32_t count, first;
    uint16_t part0, nparts;
    uint8_t kind, pad[3]; /* bit 0: every triangle turned over (mirrored objects); bit 1: the depth passes' list of the whole mesh */
} LodRange;
typedef struct {
    float c[3], h[3];      /* its box: middle and half sizes */
    uint32_t first, count; /* its place in the mesh's main list, when it is one section */
    uint32_t own;          /* else its own full list in the data */
    uint16_t level0, nlevels;
    uint32_t bone; /* a mesh with bones: the one its middle goes with, as its section counts them */
    uint32_t coded; /* `own`'s bytes in the data */
} LodPart;
typedef struct {
    float lim[2]; /* the largest scale it is good for: the picture, a shadow map */
    uint32_t count, src; /* its list in the data */
    uint32_t flags;      /* 1: longer edges than the full list has: not where a material moves the vertices; from bit 8 on: its bytes in the data */
} LodLevel;
_Static_assert(sizeof(LodHead) == 64 && sizeof(LodKey) == 32 && sizeof(LodMeshFile) == 64 && sizeof(LodRange) == 24 &&
                   sizeof(LodPart) == 48 && sizeof(LodLevel) == 20,
               "the pack's records (make_pack.py)");

/* ---- in memory ---- */
#define LOD_SETS 512u
#define LOD_WAYS 4u
#define LOD_SLOTS 6144u
#define LOD_RING 512u
#define LOD_ASKS 40u        /* lists asked for in a frame at most */
#define LOD_IDLE 10u        /* presents after which no frame in flight reads a list any more */
#define LOD_LONG 240u       /* lists unused for less are kept if there is other room */
#define LOD_BAD 0xFFFFu     /* a list that could not be read: never asked for again */
#define LOD_ALIGN 64u
#define LOD_MESH_BYTES (3u << 20) /* tables kept in memory */
#define LOD_PARTS 1024u           /* parts of a mesh at most */
#define LOD_COUNT 3000000u        /* indices of a list at most */

enum { SL_FREE, SL_ASKED, SL_READ, SL_IN, SL_FAILED };
typedef struct {
    uint16_t *ref; /* the place that names this slot */
    uint32_t off, bytes, used;
    uint16_t prev, next;
    uint8_t st;
} LodSlot;

typedef struct LodMesh {
    uint32_t id, bytes, used;
    uint64_t data; /* its lists in the file */
    const LodMeshFile *f;
    const LodRange *r;
    const LodPart *p;
    const LodLevel *l;
    uint16_t *slot;    /* 2 a level: its list, the same turned over */
    uint16_t *own;     /* 2 a part: its own full list, the same turned over */
    uint64_t whole[2]; /* the game's own main list and its turned over one (address of index 0), 0 not seen */
    uint32_t seen[2];  /* the frame a draw last had it from there */
    uint8_t need, now, ok; /* kinds drawn in views: up to the last frame, in this one; whole[] is sound this frame (bits) */
    uint8_t odd;
    uint32_t frame;
} LodMesh;

enum { US_EMPTY, US_OTHER, US_WAIT, US_KNOWN, US_ODD };
struct O2nLodUse {
    uint64_t ib, vb, list_key;
    uint32_t count, vb_size, wide;
    uint32_t v;                     /* vertices looked at: the mesh's, or as many as the stream could have */
    uint32_t used, before, checked; /* presents: the last draw, one before it, the last look at its memory */
    uint32_t mesh;
    uint16_t range;
    uint8_t st, turn;
    uint32_t ix[4], px[4]; /* values to look at again: indices 0, a third, two thirds, the last; the x of the same vertices' share */
};

volatile uint32_t g_o2n_lod_least = 24;

typedef struct {
    uint64_t at;  /* in the file */
    uint32_t bytes, count, slot, mesh; /* of the file; indices */
    uint8_t wide, over; /* 32-bit; every triangle to be turned over */
} LodAsk;

static struct {
    char path[512];
    LodKey *key;
    O2nLodVs *vs;
    uint32_t n, nvs, most_tables, most_list;
    LodMesh **mesh;
    uint8_t *mesh_st; /* 0 not asked for, 1 on its way, 2 in, 3 unsound */
    O2nLodUse *use;
    LodSlot *slot;
    uint16_t *spare; /* slot numbers not in the pool's chain */
    uint32_t nspare;
    uint16_t head, rover;
    uint8_t *cpu;
    uint64_t gpu;
    uint32_t pool, frame, asks, least;
    uint32_t mesh_bytes, meshes, lists, list_bytes;
    uint16_t *wait; /* slots asked for and not in yet */
    uint32_t nwait;
    bool wants_pool, open;
    uint32_t why;
    O2nLodStats st;
    /* the reader */
    LodAsk ring[LOD_RING];
    uint32_t rhead, rtail;
    struct {
        uint32_t id;
        LodMesh *m;
    } in[64];
    uint32_t nin; /* meshes read and not taken over yet */
    Mutex lock;
    CondVar work, room;
#ifndef O2N_LOD_HARNESS
    Thread thread;
#endif
    FILE *file;
    uint8_t *buf;
    uint32_t gen; /* moved on when the pool goes away */
    bool busy;    /* the reader is copying into the pool */
} g;

/* ---- identity ---- */
static uint64_t mix(uint64_t h, uint32_t w)
{
    h = (h ^ w) * 0x100000001b3ull;
    return h ^ h >> 32;
}

static uint64_t mesh_key(const uint8_t *pos, uint32_t v)
{
    uint64_t h = mix(0xcbf29ce484222325ull, v);
    for (uint32_t k = 0; k < 16; k++) {
        uint32_t w[3];
        memcpy(w, pos + (uint64_t)((uint64_t)k * (v - 1u) / 15u) * 12u, 12);
        h = mix(mix(mix(h, w[0]), w[1]), w[2]);
    }
    return h;
}

/* The pack's mesh whose positions begin a stream of vb_size bytes. The game's allocator rounds a stream's size up, by up to 255 bytes and
   now and then by more: the vertex count is not known, only its largest value, so each mesh that begins like this one is tried with its own. */
static uint32_t mesh_find(const uint8_t *pos, uint32_t vb_size)
{
    uint32_t w[9], lo = 0, hi = g.n, v = 0;
    uint64_t h = 0xcbf29ce484222325ull, key = 0;
    memcpy(w, pos, sizeof(w));
    for (uint32_t k = 0; k < 9; k++) {
        h = mix(h, w[k]);
    }
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (g.key[mid].head < h) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    for (; lo < g.n && g.key[lo].head == h; lo++) {
        if (g.key[lo].v > vb_size / 12u) {
            continue;
        }
        if (g.key[lo].v != v) {
            v = g.key[lo].v;
            key = mesh_key(pos, v);
        }
        if (g.key[lo].key == key) {
            return lo;
        }
    }
    return LOD_NONE;
}

static uint32_t index_at(const void *ix, uint32_t wide, uint32_t k)
{
    return wide ? ((const uint32_t *)ix)[k] : ((const uint16_t *)ix)[k];
}

static uint64_t list_key(const void *ix, uint32_t count, uint32_t wide)
{
    uint64_t h = mix(mix(0xcbf29ce484222325ull, count), wide ? 4u : 2u);
    for (uint32_t k = 0; k < 16; k++) {
        h = mix(h, index_at(ix, wide, (uint32_t)((uint64_t)k * (count - 1u) / 15u)));
    }
    return h;
}

/* ---- the reader ---- */
/* A mesh's tables: read, checked against each other, with room for its slots. NULL: unsound. */
static LodMesh *mesh_read(uint32_t id)
{
    const LodKey *k = &g.key[id];
    const uint32_t tables = k->tables;
    LodMesh *m = NULL;
    if (tables < sizeof(LodMeshFile) || tables > g.most_tables) {
        return NULL;
    }
    if (fseek(g.file, (long)((uint64_t)k->at * 16u), SEEK_SET) != 0 || fread(g.buf, 1, tables, g.file) != tables) {
        return NULL;
    }
    LodMeshFile f;
    memcpy(&f, g.buf, sizeof(f));
    if (f.v != k->v || (uint64_t)sizeof(f) + f.nranges * sizeof(LodRange) + f.nparts * sizeof(LodPart) + (uint64_t)f.nlevels * sizeof(LodLevel) != tables ||
        !f.nranges || !f.nparts || f.nparts > LOD_PARTS || f.data < tables || f.wide > 1u) {
        return NULL;
    }
    const uint32_t bytes = (uint32_t)(sizeof(LodMesh) + tables + 4u * (f.nlevels + f.nparts) + 16u);
    m = calloc(1, bytes);
    if (!m) {
        return NULL;
    }
    uint8_t *t = (uint8_t *)(m + 1);
    memcpy(t, g.buf, tables);
    m->id = id;
    m->bytes = bytes;
    m->data = (uint64_t)k->at * 16u + f.data;
    m->f = (const LodMeshFile *)(const void *)t;
    m->r = (const LodRange *)(const void *)(t + sizeof(f));
    m->p = (const LodPart *)(const void *)(m->r + f.nranges);
    m->l = (const LodLevel *)(const void *)(m->p + f.nparts);
    m->slot = (uint16_t *)(void *)(t + tables);
    m->own = m->slot + 2u * f.nlevels;
    bool ok = true;
    for (uint32_t i = 0; ok && i < f.nranges; i++) {
        const LodRange *r = &m->r[i];
        ok = r->kind < 4u && r->nparts && (uint32_t)r->part0 + r->nparts <= f.nparts && r->count % 3u == 0;
    }
    for (uint32_t i = 0; ok && i < f.nparts; i++) {
        const LodPart *p = &m->p[i];
        ok = (uint32_t)p->level0 + p->nlevels <= f.nlevels && p->count % 3u == 0 && p->count <= LOD_COUNT &&
             (p->own == LOD_NONE || ((uint64_t)p->own + p->coded <= f.bytes && p->coded <= g.most_list));
    }
    for (uint32_t i = 0; ok && i < f.nlevels; i++) {
        const LodLevel *l = &m->l[i];
        const uint32_t coded = l->flags >> 8;
        ok = l->count && l->count % 3u == 0 && l->count <= LOD_COUNT && coded <= g.most_list && (uint64_t)l->src + coded <= f.bytes;
    }
    if (!ok) {
        free(m);
        return NULL;
    }
    return m;
}

/* A difference to the last such index: seven bits a byte, the sign in the lowest one. */
static uint32_t code_index(const uint8_t **data, uint32_t *last)
{
    uint32_t v = 0;
    for (uint32_t k = 0; k < 5; k++) {
        const uint8_t b = *(*data)++;
        v |= (uint32_t)(b & 127u) << 7u * k;
        if (b < 128u) {
            break;
        }
    }
    return *last += (v >> 1) ^ (0u - (v & 1u));
}

/* meshoptimizer's index buffer codec, version 1 (its indexcodec.cpp, MIT licence: third_party/licenses/meshoptimizer.txt), written straight into the slot:
   a byte a triangle, which names one of the last sixteen edges and one of the last vertices; what neither has follows behind all those bytes, and at the end
   lies a table of the commonest pairs of vertices. The triangles come in their order, each may begin at another corner. Turned over if that is asked; false
   if the bytes do not add up, or name a vertex the mesh does not have. */
static bool list_decode(const uint8_t *src, uint32_t bytes, uint32_t count, uint32_t vmax, bool wide, bool over, uint8_t *dst)
{
    if (bytes < 1u + count / 3u + 16u || src[0] != 0xE1u) {
        return false;
    }
    static union {
        uint16_t s[3u * 256u];
        uint32_t l[3u * 256u];
    } out; /* the slot is not cached: whole pieces go there */
    const uint8_t *code = src + 1, *data = code + count / 3u, *const end = src + bytes - 16u;
    uint32_t edge[16][2], vert[16], ne = 0, nv = 0, next = 0, last = 0, top = 0, n = 0;
    memset(edge, 0xFF, sizeof(edge));
    memset(vert, 0xFF, sizeof(vert));
#define VERT(v) (vert[nv] = (v), nv = (nv + 1u) & 15u)
#define EDGE(p, q) (edge[ne][0] = (p), edge[ne][1] = (q), ne = (ne + 1u) & 15u)
    for (uint32_t i = 0; i < count; i += 3) {
        if (data > end) { /* a triangle takes 16 bytes of it at most, as many as lie behind `end` */
            return false;
        }
        const uint32_t t = *code++;
        uint32_t a, b, c;
        if (t < 0xF0u) {
            const uint32_t *e = edge[(ne - 1u - (t >> 4)) & 15u], f = t & 15u;
            a = e[0];
            b = e[1];
            if (f == 0) {
                c = next++;
                VERT(c);
            } else if (f < 13u) {
                c = vert[(nv - 1u - f) & 15u];
            } else {
                c = f == 13u ? --last : f == 14u ? ++last : code_index(&data, &last);
                VERT(c);
            }
        } else {
            const uint32_t two = t < 0xFEu ? end[t & 15u] : *data++, fb = two >> 4, fc = two & 15u;
            if (t >= 0xFEu && two == 0) {
                next = 0;
            }
            a = t != 0xFFu ? next++ : 0;
            b = fb == 0 ? next++ : vert[(nv - fb) & 15u];
            c = fc == 0 ? next++ : vert[(nv - fc) & 15u];
            if (t >= 0xFEu) {
                a = t == 0xFFu ? code_index(&data, &last) : a;
                b = fb == 15u ? code_index(&data, &last) : b;
                c = fc == 15u ? code_index(&data, &last) : c;
            }
            VERT(a);
            if (fb == 0 || fb == 15u) {
                VERT(b);
            }
            if (fc == 0 || fc == 15u) {
                VERT(c);
            }
            EDGE(b, a);
        }
        EDGE(c, b);
        EDGE(a, c);
        top = a > top ? a : top;
        top = b > top ? b : top;
        top = c > top ? c : top;
        const uint32_t p = over ? c : b, q = over ? b : c;
        if (wide) {
            out.l[n] = a, out.l[n + 1u] = p, out.l[n + 2u] = q;
        } else {
            out.s[n] = (uint16_t)a, out.s[n + 1u] = (uint16_t)p, out.s[n + 2u] = (uint16_t)q;
        }
        n += 3u;
        if (n == 3u * 256u || i + 3u >= count) {
            const uint32_t size = n * (wide ? 4u : 2u);
            memcpy(dst, &out, size);
            dst += size;
            n = 0;
        }
    }
#undef VERT
#undef EDGE
    return data == end && top < vmax;
}

/* A list into its slot; nothing is drawn from there before this has said yes. */
static bool list_read(const LodAsk *a, uint8_t *dst, uint32_t vmax)
{
    return fseek(g.file, (long)a->at, SEEK_SET) == 0 && fread(g.buf, 1, a->bytes, g.file) == a->bytes &&
           list_decode(g.buf, a->bytes, a->count, vmax, a->wide, a->over, dst);
}

/* One request; the lock is held on entry and on return, not while the card is read. */
static void reader_one(void)
{
    const LodAsk a = g.ring[g.rtail++ & (LOD_RING - 1u)];
    const uint32_t gen = g.gen;
    uint8_t *cpu = g.cpu;
    if (a.slot == LOD_NONE) {
        mutexUnlock(&g.lock);
        LodMesh *m = g.file && g.buf ? mesh_read(a.mesh) : NULL;
        mutexLock(&g.lock);
        while (g.nin == sizeof(g.in) / sizeof(g.in[0])) {
#ifdef O2N_LOD_HARNESS
            abort();
#else
            condvarWait(&g.room, &g.lock);
#endif
        }
        g.in[g.nin].id = a.mesh;
        g.in[g.nin++].m = m;
        return;
    }
    if (!cpu) {
        return; /* the pool went away: its slots with it */
    }
    const uint32_t off = g.slot[a.slot].off;
    g.busy = true;
    mutexUnlock(&g.lock);
    const uint64_t t0 = armGetSystemTick();
    const bool ok = g.file && g.buf && list_read(&a, cpu + off, a.mesh /* the vertices, for a list */);
    const uint64_t dt = armGetSystemTick() - t0;
    mutexLock(&g.lock);
    g.busy = false;
    condvarWakeAll(&g.room);
    if (g.gen == gen) {
        g.slot[a.slot].st = ok ? SL_READ : SL_FAILED;
        g.st.read++;
        g.st.read_kib += a.bytes >> 10;
        g.st.read_ms += (uint32_t)(armTicksToNs(dt) / 1000000ull);
    }
}

#ifndef O2N_LOD_HARNESS
#define LOD_STACK 0x4000
#define LOD_PRIO 0x25 /* behind the shader prefetch and the shadow lists' reader */
static void reader_main(void *arg)
{
    (void)arg;
    mutexLock(&g.lock);
    for (;;) {
        if (g.rtail == g.rhead) {
            condvarWait(&g.work, &g.lock);
            continue;
        }
        reader_one();
    }
}
#else
void o2n_lod_reader_step(void)
{
    while (g.rtail != g.rhead && g.nin < sizeof(g.in) / sizeof(g.in[0])) {
        reader_one();
    }
}
#endif

static bool ring_put(const LodAsk *a)
{
    bool ok = false;
    mutexLock(&g.lock);
    if (g.rhead - g.rtail < LOD_RING) {
        g.ring[g.rhead++ & (LOD_RING - 1u)] = *a;
        ok = true;
        condvarWakeOne(&g.work);
    }
    mutexUnlock(&g.lock);
    return ok;
}

/* ---- the pool ---- */
static void chain_reset(void)
{
    if (!g.slot) {
        return;
    }
    for (uint32_t i = g.head; i;) {
        LodSlot *s = &g.slot[i];
        if (s->ref) {
            *s->ref = 0;
        }
        i = s->next;
    }
    memset(g.slot, 0, LOD_SLOTS * sizeof(*g.slot));
    g.nspare = 0;
    for (uint32_t i = LOD_SLOTS - 1u; i >= 1u; i--) {
        g.spare[g.nspare++] = (uint16_t)i;
    }
    g.head = g.rover = 0;
    g.nwait = g.lists = g.list_bytes = 0;
    if (g.pool) {
        const uint16_t f = g.spare[--g.nspare];
        g.slot[f].bytes = g.pool;
        g.head = g.rover = f;
    }
}

static void slot_free(uint16_t i)
{
    LodSlot *s = &g.slot[i];
    if (s->ref) {
        *s->ref = 0;
        s->ref = NULL;
    }
    if (s->st == SL_IN) {
        g.lists--;
        g.list_bytes -= s->bytes;
    }
    s->st = SL_FREE;
}

/* The chain's node i and the ones after it up to `last` become one of `need` bytes and, if anything is left over, a free one. */
static uint16_t slot_take(uint16_t i, uint16_t last, uint32_t sum, uint32_t need)
{
    LodSlot *s = &g.slot[i];
    for (uint16_t k = i;; ) {
        LodSlot *t = &g.slot[k];
        const uint16_t nx = t->next;
        if (t->st == SL_IN) {
            g.st.evicted++;
        }
        slot_free(k);
        const bool end = k == last;
        if (k != i) {
            g.spare[g.nspare++] = k;
        }
        if (end) {
            s->next = nx;
            break;
        }
        k = nx;
    }
    if (s->next) {
        g.slot[s->next].prev = i;
    }
    s->bytes = sum;
    if (sum - need >= 256u && g.nspare) {
        const uint16_t f = g.spare[--g.nspare];
        LodSlot *t = &g.slot[f];
        memset(t, 0, sizeof(*t));
        t->off = s->off + need;
        t->bytes = sum - need;
        t->prev = i;
        t->next = s->next;
        if (t->next) {
            g.slot[t->next].prev = f;
        }
        s->next = f;
        s->bytes = need;
    }
    g.rover = s->next ? s->next : g.head;
    return i;
}

static uint16_t slot_alloc(uint32_t need, uint32_t idle)
{
    const uint16_t start = g.rover ? g.rover : g.head;
    uint16_t at = start, first = 0;
    uint32_t sum = 0;
    bool lap = false; /* once around already: only on over a run the start lies in the middle of */
    while (at) {
        const LodSlot *s = &g.slot[at];
        if (s->st == SL_FREE || (s->st == SL_IN && s->used + idle < g.frame)) {
            if (!sum) {
                first = at;
            }
            sum += s->bytes;
            if (sum >= need) {
                return slot_take(first, at, sum, need);
            }
        } else {
            sum = 0;
            if (lap) {
                return 0;
            }
        }
        at = s->next;
        if (!at) {
            at = g.head; /* the pool's end */
            sum = 0;
            if (lap) {
                return 0;
            }
        }
        if (at == start) {
            if (lap || !sum) {
                return 0;
            }
            lap = true;
        }
    }
    return 0;
}

/* Asks for a list of `count` indices at `src` of the mesh's data; *ref gets the slot. */
static void list_ask(LodMesh *m, uint16_t *ref, uint32_t src, uint32_t coded, uint32_t count, bool over)
{
    if (*ref || !g.pool || g.asks >= LOD_ASKS) {
        return;
    }
    const uint32_t bytes = count * (m->f->wide ? 4u : 2u), need = (bytes + LOD_ALIGN - 1u) & ~(LOD_ALIGN - 1u);
    uint16_t i = need <= g.pool ? slot_alloc(need, LOD_LONG) : 0;
    if (!i && need <= g.pool) {
        i = slot_alloc(need, LOD_IDLE);
    }
    g.asks++;
    if (!i) {
        g.st.noroom++;
        g.asks += 7u; /* a search over the whole pool: not many of them in a frame */
        return;
    }
    LodSlot *s = &g.slot[i];
    const LodAsk a = {.at = m->data + src, .bytes = coded, .count = count, .slot = i, .mesh = m->f->v, .wide = m->f->wide, .over = over};
    s->used = g.frame;
    s->st = SL_ASKED;
    s->ref = ref;
    if (!ring_put(&a)) {
        s->ref = NULL;
        s->st = SL_FREE;
        return;
    }
    *ref = i;
    g.wait[g.nwait++] = i;
    g.st.asked++;
}

static inline bool slot_in(uint16_t i)
{
    return i && i != LOD_BAD && g.slot[i].st == SL_IN;
}

/* ---- a frame's start ---- */
void o2n_lod_frame(uint32_t present)
{
    if (!g.open || present == g.frame) {
        return;
    }
    g.frame = present;
    g.asks = 0;
    g.least = g_o2n_lod_least; /* one answer for all passes of a frame */
    if (g.nwait || __atomic_load_n(&g.nin, __ATOMIC_RELAXED)) {
        mutexLock(&g.lock);
        for (uint32_t k = 0; k < g.nwait;) {
            LodSlot *s = &g.slot[g.wait[k]];
            if (s->st == SL_READ) {
                s->st = SL_IN;
                g.lists++;
                g.list_bytes += s->bytes;
            } else if (s->st == SL_FAILED) {
                uint16_t *ref = s->ref;
                s->ref = NULL;
                s->st = SL_FREE;
                *ref = LOD_BAD;
                g.st.bad++;
            } else {
                k++;
                continue;
            }
            g.wait[k] = g.wait[--g.nwait];
        }
        for (uint32_t k = 0; k < g.nin; k++) {
            LodMesh *m = g.in[k].m;
            const uint32_t id = g.in[k].id;
            g.mesh_st[id] = m ? 2u : 3u;
            g.mesh[id] = m;
            if (m) {
                m->used = present;
                g.mesh_bytes += m->bytes;
                g.meshes++;
            } else {
                g.st.bad++;
            }
        }
        g.nin = 0;
        condvarWakeAll(&g.room);
        mutexUnlock(&g.lock);
    }
    if (g.mesh_bytes > LOD_MESH_BYTES && present % 64u == 0) {
        /* tables no draw asked for in the last twenty seconds, with their lists; the uses that name them wait again */
        for (uint32_t i = 0; i < g.n && g.mesh_bytes > LOD_MESH_BYTES; i++) {
            LodMesh *m = g.mesh[i];
            if (!m || m->used + 600u > present) {
                continue;
            }
            bool busy = false;
            const uint32_t n = 2u * (m->f->nlevels + m->f->nparts);
            for (uint32_t k = 0; k < n; k++) {
                busy |= m->slot[k] && m->slot[k] != LOD_BAD && g.slot[m->slot[k]].st != SL_IN;
            }
            if (busy) {
                continue;
            }
            for (uint32_t k = 0; k < n; k++) {
                if (m->slot[k] && m->slot[k] != LOD_BAD) {
                    slot_free(m->slot[k]);
                }
            }
            for (uint32_t k = 0; k < LOD_SETS * LOD_WAYS; k++) {
                if (g.use[k].st >= US_WAIT && g.use[k].mesh == i) {
                    g.use[k].st = US_EMPTY;
                }
            }
            g.mesh_bytes -= m->bytes;
            g.meshes--;
            g.mesh[i] = NULL;
            g.mesh_st[i] = 0;
            free(m);
        }
    }
}

/* ---- draws ---- */
static uint32_t range_find(const LodMesh *m, uint32_t count, uint64_t key)
{
    for (uint32_t i = 0; i < m->f->nranges; i++) {
        if (m->r[i].count == count && m->r[i].key == key) {
            return i;
        }
    }
    return LOD_NONE;
}

static void use_values(O2nLodUse *u, const void *ix, const uint8_t *pos, uint32_t v)
{
    for (uint32_t k = 0; k < 4; k++) {
        u->ix[k] = index_at(ix, u->wide, (uint32_t)((uint64_t)k * (u->count - 1u) / 3u));
        memcpy(&u->px[k], pos + (uint64_t)((uint64_t)k * (v - 1u) / 3u) * 12u, 4);
    }
}

static bool use_same(O2nLodUse *u, const void *ix, const uint8_t *pos, uint32_t looks)
{
    const uint32_t v = u->v;
    for (uint32_t i = 0; i < looks; i++) {
        const uint32_t k = u->turn++ & 3u;
        uint32_t w;
        memcpy(&w, pos + (uint64_t)((uint64_t)k * (v - 1u) / 3u) * 12u, 4);
        if (index_at(ix, u->wide, (uint32_t)((uint64_t)k * (u->count - 1u) / 3u)) != u->ix[k] || w != u->px[k]) {
            return false;
        }
    }
    return true;
}

static void use_resolve(O2nLodUse *u)
{
    LodMesh *m = g.mesh[u->mesh];
    if (g.mesh_st[u->mesh] == 0) {
        const LodAsk a = {.slot = LOD_NONE, .mesh = u->mesh};
        g.mesh_st[u->mesh] = ring_put(&a) ? 1u : 0u; /* a full ring: again at the next draw */
        return;
    }
    if (g.mesh_st[u->mesh] == 3u) {
        u->st = US_OTHER;
        return;
    }
    if (!m) {
        return;
    }
    const uint32_t r = range_find(m, u->count, u->list_key);
    if (r == LOD_NONE) {
        u->st = US_ODD;
        g.st.odd++;
        return;
    }
    u->range = (uint16_t)r;
    u->st = US_KNOWN;
}

static O2nLodUse *use_answer(O2nLodUse *u, bool view)
{
    if (u->st == US_WAIT) {
        use_resolve(u);
    }
    if (u->st == US_ODD && view && g.mesh[u->mesh]) {
        g.mesh[u->mesh]->odd = 1; /* this pass draws the game's list: so must the others that test its depth */
    }
    return u->st == US_KNOWN ? u : NULL;
}

O2nLodUse *o2n_lod_find(uint64_t ib, uint32_t count, uint32_t wide, uint64_t vb, uint32_t vb_size, O2nLodCpu cpu, bool view)
{
    if (!g.open || count < 3u || vb_size < 36u) {
        return NULL;
    }
    const uint64_t h = ((ib >> 1) ^ (uint64_t)count << 40) * 0x9E3779B97F4A7C15ull ^ (vb >> 4) * 0xC2B2AE3D27D4EB4Full;
    O2nLodUse *way = &g.use[(uint32_t)(h >> 40) % LOD_SETS * LOD_WAYS], *u = NULL;
    for (uint32_t w = 0; w < LOD_WAYS; w++) {
        O2nLodUse *t = &way[w];
        if (t->st != US_EMPTY && t->ib == ib && t->count == count && t->vb == vb && t->vb_size == vb_size && t->wide == wide) {
            u = t;
            break;
        }
    }
    if (u) {
        const uint32_t since = g.frame - u->used, turn = g.frame + (uint32_t)(u - g.use);
        if (since > 2u || (u->checked != g.frame && (turn & (u->st == US_OTHER ? 255u : 15u)) == 0)) {
            /* not drawn for some frames: its memory may be another mesh's by now; and a look now and then, each at its own time */
            u->checked = g.frame;
            const uint8_t *ix = NULL, *pos = NULL;
            const bool look = !(u->st == US_OTHER && since <= 2u) && (ix = cpu(ib, (uint64_t)count * (wide ? 4u : 2u))) != NULL &&
                              (pos = cpu(vb, vb_size)) != NULL;
            if (!look || !use_same(u, ix, pos, since > 2u ? 4u : 1u)) {
                g.st.stale += u->st != US_OTHER;
                u->st = US_EMPTY; /* found out anew below */
            }
        }
        if (u->st != US_EMPTY) {
            if (since) {
                u->before = u->used;
                u->used = g.frame;
            }
            return use_answer(u, view);
        }
    } else {
        u = way;
        for (uint32_t w = 1; w < LOD_WAYS && u->st != US_EMPTY; w++) {
            if (way[w].st == US_EMPTY || way[w].used < u->used) {
                u = &way[w];
            }
        }
    }
    const uint8_t *ix = cpu(ib, (uint64_t)count * (wide ? 4u : 2u)), *pos = ix ? cpu(vb, vb_size) : NULL;
    if (!pos) {
        return NULL;
    }
    memset(u, 0, sizeof(*u));
    u->ib = ib;
    u->count = count;
    u->wide = wide;
    u->vb = vb;
    u->vb_size = vb_size;
    u->used = u->checked = g.frame;
    u->st = US_OTHER;
    g.st.uses_new++;
    const uint32_t mesh = mesh_find(pos, vb_size);
    u->v = mesh == LOD_NONE ? vb_size / 12u : g.key[mesh].v;
    use_values(u, ix, pos, u->v);
    if (mesh == LOD_NONE) {
        g.st.unknown++;
        return NULL;
    }
    u->mesh = mesh;
    u->list_key = list_key(ix, count, wide);
    u->st = US_WAIT;
    return use_answer(u, view);
}

uint32_t o2n_lod_mesh(const O2nLodUse *u)
{
    return u->mesh;
}

void o2n_lod_ball(const O2nLodUse *u, float centre[3], float *radius)
{
    const LodMeshFile *f = g.mesh[u->mesh]->f;
    memcpy(centre, f->c, 12);
    *radius = f->r;
}

uint32_t o2n_lod_parts(const O2nLodUse *u)
{
    return g.mesh[u->mesh]->r[u->range].nparts;
}

uint32_t o2n_lod_bone(const O2nLodUse *u)
{
    const LodMesh *m = g.mesh[u->mesh];
    return m->p[m->r[u->range].part0].bone;
}

bool o2n_lod_stiff(const O2nLodUse *u)
{
    return g.mesh[u->mesh]->f->posed & 2u;
}

void o2n_lod_box(const O2nLodUse *u, float c[3], float h[3])
{
    const LodMesh *m = g.mesh[u->mesh];
    const LodRange *r = &m->r[u->range];
    for (uint32_t k = 0; k < 3; k++) {
        float l = INFINITY, t = -INFINITY;
        for (uint32_t i = r->part0; i < (uint32_t)r->part0 + r->nparts; i++) {
            const float a = m->p[i].c[k] - m->p[i].h[k], b = m->p[i].c[k] + m->p[i].h[k];
            l = a < l ? a : l;
            t = b > t ? b : t;
        }
        c[k] = l * 0.5f + t * 0.5f;
        h[k] = (t - l) * 0.5f * (1.0f + 0x1p-20f) + 1e-3f;
    }
}

bool o2n_lod_posed(const O2nLodUse *u)
{
    return g.mesh[u->mesh]->f->posed & 1u;
}

bool o2n_lod_ban(O2nLodUse *u)
{
    const bool is = g.mesh[u->mesh]->odd;
    g.mesh[u->mesh]->odd = 1;
    return !is;
}

uint32_t o2n_lod_why(void)
{
    return g.why;
}

/* The mesh's first draw of a frame: what it was drawn with until the last one is what this one counts on. */
static void mesh_frame(LodMesh *m)
{
    m->frame = m->used = g.frame;
    m->need |= m->now;
    m->now = 0;
    m->ok = 0;
    for (uint32_t k = 0; k < 2; k++) {
        m->ok |= m->whole[k] && g.frame - m->seen[k] <= 2u ? (uint8_t)(1u << k) : 0u; /* the game drew it a frame ago: it is there */
    }
}

static bool level_ok(const LodPart *p, const LodLevel *l, float s, uint32_t flags)
{
    return l->lim[flags & O2N_LOD_SHADOW ? 1 : 0] >= s && !((flags & O2N_LOD_MOVES) && (l->flags & 1u)) &&
           p->count - l->count >= 3u * g.least;
}

/* The level (its number among all of the mesh's) for a part at scale s, -1 its full list. A list serves the depth passes and the
   others alike, so what is in is in for all of a frame's passes. ask: the one that is missing is asked for. */
static int32_t part_level(LodMesh *m, const LodPart *p, float s, uint32_t flags, uint32_t over, bool ask)
{
    bool wanted = false;
    for (int32_t k = (int32_t)p->nlevels - 1; k >= 0; k--) {
        const uint32_t li = p->level0 + (uint32_t)k;
        if (!level_ok(p, &m->l[li], s, flags)) {
            continue;
        }
        uint16_t *i = &m->slot[2u * li + over];
        if (slot_in(*i)) {
            g.slot[*i].used = g.frame;
            g.why = wanted ? O2N_LOD_COMING : g.why;
            return (int32_t)li;
        }
        if (!wanted && ask) {
            list_ask(m, i, m->l[li].src, m->l[li].flags >> 8, m->l[li].count, over);
        }
        wanted = true;
    }
    g.why = wanted ? O2N_LOD_COMING : g.why;
    return -1;
}

static bool sub_put(O2nLodSub *sub, uint32_t *n, uint64_t ib, uint32_t count, uint32_t wide, uint32_t first, uint32_t insts)
{
    if (*n) {
        O2nLodSub *b = &sub[*n - 1u];
        const uint32_t isz = wide ? 4u : 2u;
        if (b->wide == wide && b->ib == ib && b->count == count && b->first + b->insts == first) {
            b->insts += insts; /* the next instances with the same list */
            return true;
        }
        if (b->wide == wide && b->first == first && b->insts == insts && b->ib + (uint64_t)b->count * isz == ib) {
            b->count += count; /* the next indices for the same instances */
            return true;
        }
    }
    if (*n >= O2N_LOD_SUBS) {
        return false;
    }
    sub[(*n)++] = (O2nLodSub){.ib = ib, .count = count, .first = first, .insts = insts, .wide = wide};
    return true;
}

/* How near the part's box comes in the pass, as the pixels a unit takes there; false: it lies outside a side plane. */
static bool part_scale(const LodPart *p, const O2nLodEye *e, bool cull, float *s)
{
    if (cull) {
        for (uint32_t k = 0; k < 4; k++) {
            const float *a = e->side[k];
            if (a[0] * p->c[0] + a[1] * p->c[1] + a[2] * p->c[2] + a[3] + fabsf(a[0]) * p->h[0] + fabsf(a[1]) * p->h[1] + fabsf(a[2]) * p->h[2] < 0.0f) {
                return false;
            }
        }
    }
    const float *w = e->w;
    float d = w[0] * p->c[0] + w[1] * p->c[1] + w[2] * p->c[2] + w[3] - fabsf(w[0]) * p->h[0] - fabsf(w[1]) * p->h[1] - fabsf(w[2]) * p->h[2];
    const float least = fabsf(w[0]) + fabsf(w[1]) + fabsf(w[2]) > 0.0f ? 5.0f : 1e-6f; /* behind the near plane; a parallel pass has w = 1 */
    d = d > least ? d : least;
    *s = e->px / d;
    if (!(*s >= 0.0f)) {
        *s = 1e30f; /* no number: the full list */
    }
    return true;
}

/* A draw of a known mesh begins: which list it is, and whether anything but the game's may go out for it. */
typedef struct {
    LodMesh *m;
    const LodRange *r;
    uint32_t over, isz;
    bool ask, full; /* full: the game's own list, in all passes of the frame alike */
} LodDraw;

static LodDraw draw_begin(O2nLodUse *u, uint32_t flags)
{
    LodMesh *m = g.mesh[u->mesh];
    const LodRange *r = &m->r[u->range];
    /* two frames of draws before anything is asked for: a shadow store's casters go out once */
    LodDraw d = {m, r, r->kind & 1u, u->wide ? 4u : 2u, u->before && u->used - u->before <= 4u, false};
    g.why = O2N_LOD_NEAR;
    if (m->frame != g.frame) {
        mesh_frame(m);
    }
    if (r->kind < 2u) {
        const uint64_t at = u->ib - (uint64_t)r->first * d.isz;
        if (at == m->whole[d.over]) {
            m->seen[d.over] = g.frame;
        } else if (g.frame - m->seen[d.over] > 1u) { /* counts from the next frame on (m->ok) */
            m->whole[d.over] = at;
            m->seen[d.over] = g.frame;
        }
    }
    const bool main_in = m->ok >> d.over & 1u;
    if (!(flags & O2N_LOD_SHADOW)) {
        const uint32_t pair = 5u << d.over; /* the main and the depth list of this turn */
        m->now |= (uint8_t)(1u << r->kind);
        if (((uint32_t)m->now & ~(uint32_t)m->need & pair) || !(m->need >> d.over & 1u) ||
            (m->f->nparts > 1u && (m->need & pair & 12u) && !main_in)) {
            d.full = true;
            g.why = O2N_LOD_NEW;
        } else if (m->odd) {
            d.full = true;
            g.why = O2N_LOD_ODD;
        }
    } else if (r->kind >= 2u && r->nparts > 1u && !main_in) {
        d.full = true; /* the whole mesh's list is cut into parts only with the main list at hand for those that stay full */
        g.why = O2N_LOD_NEW;
    }
    return d;
}

/* The end of the parts that are one section with part i (a section of one part: i + 1). */
static uint32_t section_end(const LodDraw *d, uint32_t i)
{
    const LodPart *p = d->m->p;
    const uint32_t end = (uint32_t)d->r->part0 + d->r->nparts;
    uint32_t to = i + 1u;
    while (p[i].own != LOD_NONE && to < end && p[to].own != LOD_NONE && p[to].first == p[i].first) {
        to++;
    }
    return to;
}

/* Where the game's own list of the section that begins with part `from` lies, for this draw. */
static uint64_t section_ib(const LodDraw *d, const O2nLodUse *u, uint32_t from)
{
    return d->r->kind < 2u || d->r->nparts == 1u ? u->ib : d->m->whole[d->over] + (uint64_t)d->m->p[from].first * d->isz;
}

/* A split section's part with its full list: in the pool, or on its way (0). */
static uint64_t own_gpu(const LodDraw *d, uint32_t i)
{
    uint16_t *own = &d->m->own[2u * i + d->over];
    if (slot_in(*own)) {
        g.slot[*own].used = g.frame;
        return g.gpu + g.slot[*own].off;
    }
    if (d->ask) {
        list_ask(d->m, own, d->m->p[i].own, d->m->p[i].coded, d->m->p[i].count, d->over);
    }
    return 0;
}

static uint64_t level_gpu(const LodDraw *d, uint32_t li)
{
    return g.gpu + g.slot[d->m->slot[2u * li + d->over]].off;
}

int o2n_lod_add(O2nLodUse *u, const O2nLodEye *eye, uint32_t flags, float quality, uint32_t first, uint32_t insts, O2nLodSub *sub, uint32_t *n)
{
    if (*n + g.mesh[u->mesh]->f->nparts + 1u > O2N_LOD_SUBS) {
        return -1;
    }
    const LodDraw d = draw_begin(u, flags);
    LodMesh *m = d.m;
    const LodRange *r = d.r;
    const uint32_t n0 = *n;
    const bool cull = flags & O2N_LOD_CULL;
    const float per = 1.0f / quality;
    if (d.full) {
        float s;
        if (cull && r->nparts == 1u && !part_scale(&m->p[r->part0], eye, true, &s)) {
            return 1;
        }
        sub_put(sub, n, u->ib, u->count, u->wide, first, insts);
        return 0;
    }
    int other = 0;
    for (uint32_t i = r->part0; i < (uint32_t)r->part0 + r->nparts;) {
        /* the parts of one section: all as they should be, or the section as it is */
        static int32_t lv[LOD_PARTS]; /* a level, -1 the full list, -2 outside the view */
        const uint32_t from = i, to = section_end(&d, i), n1 = *n;
        const bool split = m->p[i].own != LOD_NONE;
        int diff = 0;
        for (uint32_t k = from; k < to; k++) {
            const LodPart *p = &m->p[k];
            float s;
            lv[k - from] = part_scale(p, eye, cull, &s) ? part_level(m, p, s * per, flags, d.over, d.ask) : -2;
            diff |= lv[k - from] != -1;
        }
        bool whole = !diff, late = false;
        for (; i < to && !whole; i++) {
            const int32_t li = lv[i - from];
            if (li == -2) {
                continue;
            }
            const uint64_t ib = li >= 0 ? level_gpu(&d, (uint32_t)li) : split ? own_gpu(&d, i) : section_ib(&d, u, from);
            whole = late = !ib || !sub_put(sub, n, ib, li >= 0 ? m->l[li].count : m->p[i].count, u->wide, first, insts);
        }
        for (; late && split && d.ask && i < to; i++) {
            if (lv[i - from] == -1) {
                own_gpu(&d, i); /* the rest of what is missing is asked for at once */
            }
        }
        i = to;
        if (whole) {
            /* a part's list is not in: the section's full one, in every pass alike */
            uint32_t count = 0;
            for (uint32_t k = from; k < to; k++) {
                count += m->p[k].count;
            }
            *n = n1;
            diff = 0;
            g.why = late ? O2N_LOD_COMING : g.why;
            sub_put(sub, n, section_ib(&d, u, from), count, u->wide, first, insts);
        }
        other |= diff;
    }
    if (!other && r->kind >= 2u && r->nparts > 1u) {
        /* nothing thinner anywhere: the game's own depth list has fewer vertices than the sections' */
        *n = n0;
        sub_put(sub, n, u->ib, u->count, u->wide, first, insts);
    }
    return other;
}

/* One part over the instances of a draw: neighbours with the same list are one piece; a short run takes the finer list next to it
   where the triangles that costs are fewer than a draw is worth. at[i]: a level, -1 the full list, -2 out of view (no harm in drawing
   it), -3 not this time (drawn otherwise). */
static bool runs_put(const LodDraw *d, const O2nLodUse *u, uint32_t part, const int16_t *at, uint32_t n, uint32_t worth, uint32_t first,
                     uint64_t full_ib, uint32_t full_count, O2nLodSub *sub, uint32_t *ns)
{
    const LodLevel *l = d->m->l + d->m->p[part].level0;
    uint32_t i = 0;
    while (i < n) {
        if (at[i] <= -2) {
            i++;
            continue;
        }
        int32_t lv = at[i];
        uint32_t count = lv < 0 ? full_count : l[lv].count, end = i + 1u; /* the run [i, end) with lv; end follows a drawn one */
        for (uint32_t k = end, gap = 0; k < n; k++) {
            if (at[k] == lv) {
                end = k + 1u;
                gap = 0;
                continue;
            }
            if (at[k] == -3) {
                break;
            }
            const uint32_t c = at[k] == -2 ? 0u : at[k] < 0 ? full_count : l[at[k]].count;
            if (c < count) { /* a thinner one or one out of view: along with this run while that costs less than a draw */
                gap += count - c;
                if (gap > 3u * worth) {
                    break;
                }
                if (at[k] != -2 && gap <= 3u * worth / 2u) {
                    end = k + 1u;
                }
                continue;
            }
            if ((uint64_t)(c - count) * (k - i) > 3u * (uint64_t)worth) {
                break;
            }
            lv = at[k]; /* a finer one: the run so far is short, it goes along */
            count = c;
            end = k + 1u;
            gap = 0;
        }
        if (!sub_put(sub, ns, lv < 0 ? full_ib : level_gpu(d, d->m->p[part].level0 + (uint32_t)lv), count, u->wide, first + i, end - i)) {
            return false;
        }
        i = end;
    }
    return true;
}

int o2n_lod_runs(O2nLodUse *u, const float *scale, uint32_t insts, uint32_t flags, float quality, uint32_t worth, uint32_t first, O2nLodSub *sub, uint32_t *n)
{
    static int16_t at[O2N_LOD_INSTS];
    static uint8_t whole[O2N_LOD_INSTS]; /* 1: this instance's section goes out as it is, 0: by its parts */
    if (insts > O2N_LOD_INSTS) {
        return -1;
    }
    const LodDraw d = draw_begin(u, flags);
    LodMesh *m = d.m;
    const LodRange *r = d.r;
    const float per = 1.0f / quality;
    const uint32_t n0 = *n;
    bool some = false, out = false;
    for (uint32_t i = 0; i < insts; i++) {
        out |= scale[i] < 0.0f;
    }
    if (d.full && !out) {
        sub_put(sub, n, u->ib, u->count, u->wide, first, insts);
        return 0;
    }
    if (d.full) {
        for (uint32_t i = 0; i < insts; i++) {
            at[i] = scale[i] < 0.0f ? -2 : -1;
        }
        if (!runs_put(&d, u, r->part0, at, insts, worth, first, u->ib, u->count, sub, n)) {
            *n = n0;
            return -1;
        }
        return 1;
    }
    for (uint32_t from = r->part0; from < (uint32_t)r->part0 + r->nparts;) {
        const uint32_t to = section_end(&d, from);
        const bool split = m->p[from].own != LOD_NONE;
        uint32_t count = 0;
        bool any = false;
        memset(whole, split, insts);
        /* first which instances have a thinner part at all, then whether the parts that stay full are at hand for those, then out */
        for (uint32_t pass = split ? 0u : 2u; pass < 3u; pass++) {
            for (uint32_t i = from; i < to; i++) {
                const LodPart *p = &m->p[i];
                const uint64_t own = !split ? section_ib(&d, u, from) : pass == 2u ? own_gpu(&d, i) : 0;
                bool full = false;
                for (uint32_t k = 0; k < insts; k++) {
                    if (scale[k] < 0.0f || (pass && whole[k])) {
                        at[k] = scale[k] < 0.0f ? -2 : -3;
                        continue;
                    }
                    const int32_t li = part_level(m, p, scale[k] * per, flags, d.over, d.ask && pass == (split ? 0u : 2u));
                    at[k] = (int16_t)(li < 0 ? -1 : li - (int32_t)p->level0);
                    if (li >= 0) {
                        whole[k] = 0;
                    } else {
                        full = true;
                    }
                    some |= li >= 0;
                }
                if (pass == 1u && full && !own_gpu(&d, i)) {
                    for (uint32_t k = 0; k < insts; k++) {
                        whole[k] |= at[k] == -1;
                    }
                    g.why = O2N_LOD_COMING;
                }
                if (pass == 2u && !runs_put(&d, u, i, at, insts, worth, first, own, p->count, sub, n)) {
                    *n = n0;
                    return -1;
                }
                count += pass == 0 ? p->count : 0u;
            }
        }
        for (uint32_t k = 0; split && k < insts; k++) {
            any |= whole[k] && scale[k] >= 0.0f;
        }
        if (any) {
            for (uint32_t k = 0; k < insts; k++) {
                at[k] = scale[k] < 0.0f ? -2 : whole[k] ? -1 : -3;
            }
            if (!runs_put(&d, u, from, at, insts, worth, first, section_ib(&d, u, from), count, sub, n)) {
                *n = n0;
                return -1;
            }
        }
        from = to;
    }
    return some || out;
}

/* ---- the pack ---- */
const O2nLodVs *o2n_lod_vs(uint64_t key)
{
    uint32_t lo = 0, hi = g.nvs;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (g.vs[mid].key < key) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo < g.nvs && g.vs[lo].key == key ? &g.vs[lo] : NULL;
}

bool o2n_lod_wants_pool(void)
{
    return g.open && !g.pool;
}

void o2n_lod_pool(void *cpu, uint64_t gpu, uint32_t bytes)
{
    if (!g.open) {
        return;
    }
    mutexLock(&g.lock);
#ifndef O2N_LOD_HARNESS
    while (g.busy) {
        condvarWait(&g.room, &g.lock);
    }
#endif
    g.gen++;
    uint32_t w = g.rtail; /* the lists asked for are forgotten, the meshes stay */
    for (uint32_t k = g.rtail; k != g.rhead; k++) {
        const LodAsk a = g.ring[k & (LOD_RING - 1u)];
        if (a.slot == LOD_NONE) {
            g.ring[w++ & (LOD_RING - 1u)] = a;
        }
    }
    g.rhead = w;
    g.cpu = cpu;
    g.gpu = gpu;
    g.pool = cpu ? bytes & ~(LOD_ALIGN - 1u) : 0;
    chain_reset();
    mutexUnlock(&g.lock);
}

void o2n_lod_stats(O2nLodStats *s)
{
    mutexLock(&g.lock);
    *s = g.st;
    memset(&g.st, 0, sizeof(g.st));
    mutexUnlock(&g.lock);
    s->meshes = g.meshes;
    s->mesh_bytes = g.mesh_bytes;
    s->lists = g.lists;
    s->list_bytes = g.list_bytes;
    s->pool = g.pool;
}

uint32_t o2n_lod_meshes(void)
{
    return g.open ? g.n : 0u;
}

bool o2n_lod_open(const char *path)
{
    if (g.open || snprintf(g.path, sizeof(g.path), "%s", path) >= (int)sizeof(g.path)) {
        return false;
    }
    FILE *f = fopen(path, "rb");
    if (f) {
        setvbuf(f, NULL, _IONBF, 0); /* an fread is one request then (nvn_dk.c open_unbuffered) */
    }
    if (!f) {
        O2N_INFO("NVN: gpu_lod is set but there is no %s next to the shader pack: no draw changes", O2N_LOD_FILE);
        return false;
    }
    LodHead h;
    bool ok = fread(&h, 1, sizeof(h), f) == sizeof(h) && memcmp(h.magic, LOD_MAGIC, 8) == 0 && h.meshes &&
              h.meshes <= 65536u && h.nvs && h.nvs <= 65536u && h.most_tables >= sizeof(LodMeshFile) && h.most_tables <= (1u << 20) && h.most_list && h.most_list <= (2u << 20);
    if (ok) {
        g.n = h.meshes;
        g.nvs = h.nvs;
        g.most_tables = h.most_tables;
        g.most_list = h.most_list;
        g.key = malloc((size_t)g.n * sizeof(LodKey));
        g.vs = malloc((size_t)g.nvs * sizeof(O2nLodVs));
        ok = g.key && g.vs && fread(g.key, sizeof(LodKey), g.n, f) == g.n && fread(g.vs, sizeof(O2nLodVs), g.nvs, f) == g.nvs;
    }
    for (uint32_t i = 0; ok && i < g.n; i++) {
        ok = (i == 0 || g.key[i - 1u].head < g.key[i].head || (g.key[i - 1u].head == g.key[i].head && g.key[i - 1u].v >= g.key[i].v)) &&
             g.key[i].v >= 3u && (uint64_t)g.key[i].at * 16u + g.key[i].tables <= h.size && g.key[i].tables <= g.most_tables;
    }
    for (uint32_t i = 1; ok && i < g.nvs; i++) {
        ok = g.vs[i - 1u].key < g.vs[i].key;
    }
    g.mesh = ok ? calloc(g.n, sizeof(*g.mesh)) : NULL;
    g.mesh_st = ok ? calloc(g.n, 1) : NULL;
    g.use = ok ? calloc(LOD_SETS * LOD_WAYS, sizeof(*g.use)) : NULL;
    g.slot = ok ? calloc(LOD_SLOTS, sizeof(*g.slot)) : NULL;
    g.spare = ok ? calloc(LOD_SLOTS, sizeof(*g.spare)) : NULL;
    g.wait = ok ? calloc(LOD_SLOTS, sizeof(*g.wait)) : NULL;
    const uint32_t buf = h.most_list > h.most_tables ? h.most_list : h.most_tables;
    g.buf = ok ? malloc(buf) : NULL;
    ok = ok && g.mesh && g.mesh_st && g.use && g.slot && g.spare && g.wait && g.buf;
    if (ok) {
        g.file = f;
        mutexInit(&g.lock);
        condvarInit(&g.work);
        condvarInit(&g.room);
#ifndef O2N_LOD_HARNESS
        int32_t ideal = -1;
        const uint64_t cores = o2n_runtime_cores(&ideal);
        Result rc = threadCreate(&g.thread, reader_main, NULL, NULL, LOD_STACK, LOD_PRIO, ideal >= 0 ? ideal : -2);
        if (R_SUCCEEDED(rc)) {
            svcSetThreadCoreMask(g.thread.handle, -3, ideal >= 0 ? cores : 0x7u);
            rc = threadStart(&g.thread);
            if (R_FAILED(rc)) {
                threadClose(&g.thread);
            }
        }
        ok = R_SUCCEEDED(rc);
#endif
    }
    if (!ok) {
        O2N_ERR("NVN: %s is not a sound pack of thinner lists, or its reader did not start; gpu_lod changes no draw", path);
        fclose(f);
        free(g.key);
        free(g.vs);
        free(g.mesh);
        free(g.mesh_st);
        free(g.use);
        free(g.slot);
        free(g.spare);
        free(g.wait);
        free(g.buf);
        memset(&g, 0, sizeof(g));
        return false;
    }
    g.open = true;
    O2N_INFO("NVN: %s: gpu_lod with %u meshes, %lu MiB on the card (tables and lists are read when a draw first needs them)", path, g.n,
             (unsigned long)(h.size >> 20));
    return true;
}
