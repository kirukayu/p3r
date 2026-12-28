/*
 * P3R fork (sf164, sf165): the sun's cached shadow casters (game.ini gpu_sun_cache; notes/sun_cache).
 *
 * Each frame the engine draws every caster of the sun's two cascades again, although most of them (walls, ceilings, desks)
 * never move, and the cascades themselves move in whole texels only. The engine lists a cascade's casters on its render thread
 * and hands the list to FProjectedShadowInfo::SetupMeshDrawCommandsForShadowDepth; boot.c wraps that function, so every such
 * list comes through sun_setup() first.
 *
 * loaded, on: the cache's engine side. The depths of the casters that never move stay in a store beside the map (nvn_sun.c),
 * which the cascade's window scrolls over. Of a cascade's list the draws the store holds are left out; those it needs, new
 * casters and what a step of the window uncovers, come first, so that they can be copied into it before the moving ones are
 * drawn; and a plan says what the replay has to do around them (o2n/suncache.h). Nothing else in the engine changes. What is
 * kept is a draw without a pixel shader whose vertex shader moves no vertices, of a caster whose place is watched every frame.
 * g_o2n_sunc_on switches it while the game runs, and has two modes that check the store against the casters drawn anew.
 *
 * gpu_sun_cull (sf167): moving casters the sun cannot see, because the never moving ones (a roof) lie nearer to the light all over
 * their place, are left out as well: the draws of the list, and, by a second wrap at the function that calls the first
 * (FProjectedShadowInfo::GatherDynamicMeshElements), the skinned ones before the engine makes meshes and draws of them. They would
 * fail the depth test in every texel, so the map is the same without them. What the store holds is known from the replay's cells
 * (nvn_sun.c), a few frames late; places changed since then count as open.
 *
 * probe: nothing is changed. From the moment a test sets g_o2n_sunp_go to 1 the lists, the cascades' matrices and what is known
 * of each caster are written into a buffer, until it is full or the test sets 2; the file is logs/sun-probe.bin
 * (notes/sun_cache/probe.py reads it). It settles the engine's layout and gives real walks to work the cache out on.
 *
 * Threads. sun_setup runs on the game's render thread, which has no libnx thread data: memcpy, the log and bare system calls
 * only. The buffer comes from and goes to the graphics service thread (o2n_suncache_tick, each present).
 */
#include <switch.h>

#include <string.h>

#include "nvn_priv.h"
#include "o2n/boot.h"
#include "o2n/diagfile.h"
#include "o2n/gfx.h"
#include "o2n/log.h"
#include "o2n/suncache.h"
#include "o2n/util.h"

/* --- the engine's layout (UE 4.27.2; notes/sun_cache/README.md has how each was found) ----------------------------- */

#define SH_VIEW 0x10u       /* FProjectedShadowInfo: ShadowDepthView */
#define SH_DEP 0x48u        /* DependentView, the main view */
#define SH_SPLIT 0x534u     /* int32 CascadeSettings.ShadowSplitIndex */
#define SH_FLAGS 0x570u     /* bAllocated 0, bDirectionalLight 4, bOnePassPointLightShadow 5, bWholeSceneShadow 6 */
#define SH_DSUBJ 0x5e8u     /* TArray<FPrimitiveSceneInfo *> DynamicSubjectPrimitives (sf167) */
#define SH_DYN 0x618u       /* TArray<FMeshBatchAndRelevance> DynamicSubjectMeshElements */
#define SH_REQ 0x638u       /* TArray<const FStaticMeshBatch *> SubjectMeshCommandBuildRequests */
#define SH_REQ_N 0x648u     /* the elements of the build requests, then those of the dynamic meshes (int32 each) */
#define SH_CMDS 0x650u      /* TArray<FVisibleMeshDrawCommand> ShadowDepthPassVisibleCommands */
#define RN_SCENE 0x8u       /* FSceneRenderer: Scene */
#define SC_PRIMS 0xf18u     /* FScene: TArray<FPrimitiveSceneInfo *> Primitives */
#define SC_XFORMS 0xf28u    /* TArray<FMatrix> PrimitiveTransforms */
#define SC_PROXIES 0xf38u   /* TArray<FPrimitiveSceneProxy *> PrimitiveSceneProxies */
#define SC_BOUNDS 0xf48u    /* TArray<FPrimitiveBounds> PrimitiveBounds */
#define SC_COMPS 0xf98u     /* TArray<FPrimitiveComponentId> PrimitiveComponentIds */
#define IN_PROXY 0x8u       /* FPrimitiveSceneInfo: Proxy (sf167) */
#define IN_INDEX 0xf8u      /* int32: its place in the scene's arrays */
#define VIS_BYTES 0x28u     /* FVisibleMeshDrawCommand */
#define CMD_BYTES 0xf8u     /* FMeshDrawCommand */
#define DYN_BYTES 0x18u     /* FMeshBatchAndRelevance */
#define BOUNDS_BYTES 0x28u  /* FPrimitiveBounds: origin, extent, radius, 3 floats */

typedef struct {
    uint64_t data;
    int32_t num, max;
} UArr;

typedef void (*SetupFn)(uint64_t shadow, uint64_t renderer, uint64_t pass_ub);
typedef void (*GatherFn)(uint64_t shadow, uint64_t renderer, uint64_t light, uint64_t views, uint64_t indices, uint64_t vertices,
                         uint64_t reads);

static struct {
    uint32_t mode; /* 0 off, 1 probe, 2 loaded, 3 on */
    SetupFn orig;
    GatherFn gather;  /* (sf167) gpu_sun_cull: the caller's wrap is in place */
    uint64_t skinned; /* the function table of FSkeletalMeshSceneProxy: whose bounds are to be trusted */
    volatile uint32_t present; /* the last one's number (service thread) */
} g_sun;

static inline uint64_t rd64(uint64_t a)
{
    return *(const uint64_t *)(uintptr_t)a;
}

static inline int32_t rd32s(uint64_t a)
{
    return *(const int32_t *)(uintptr_t)a;
}

static inline UArr arr(uint64_t a)
{
    UArr r;
    memcpy(&r, (const void *)(uintptr_t)a, sizeof(r));
    return r;
}

/* Any thread: whether [a, a + n) may be read (a system call or more: for things seen for the first time only). */
static bool readable(uint64_t a, uint64_t n)
{
    if (a < 0x1000000ull) {
        return false;
    }
    for (;;) {
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, a)) || !(mi.perm & Perm_R)) {
            return false;
        }
        const uint64_t end = mi.addr + mi.size;
        if (a + n <= end) {
            return true;
        }
        n -= end - a;
        a = end;
    }
}

static bool arr_ok(const UArr *v, uint32_t elem, int32_t most)
{
    return v->num >= 0 && v->num <= most && v->max >= v->num && (!v->num || (v->data && !(v->data & 7u) &&
                                                                              readable(v->data, (uint64_t)v->num * elem)));
}

/* --- the probe ------------------------------------------------------------------------------------------------------------ */

#define SP_BLOCK (24u << 20)
#define SP_PRIMS 8192u  /* casters known (keys: the proxy's address) */
#define SP_CMDS 16384u  /* list entries known (keys: the command's address and the caster) */
#define SP_REQS 2048u
#define SP_HASH 32768u  /* slots of each table, twice the most of any and a power of two */

enum { SPR_CALL = 1, SPR_CMD, SPR_PRIM, SPR_MOVE, SPR_REQ, SPR_GONE, SPR_RAW, SPR_DYN, SPR_TIME };

typedef struct {
    uint64_t proxy, info;
    uint32_t index;  /* in the scene's arrays */
    uint32_t comp;
    uint32_t alive;
    uint32_t pad;
    uint8_t xform[0x40];
    uint8_t bounds[BOUNDS_BYTES];
} SpPrim;

typedef struct {
    uint64_t cmd;
    uint64_t key;    /* the sort key */
    uint32_t prim;
    int32_t bucket;
} SpCmd;

typedef struct {
    uint16_t prim_h[SP_HASH], cmd_h[SP_HASH], req_h[SP_HASH / 8u]; /* index + 1, 0 free */
    SpPrim prim[SP_PRIMS];
    SpCmd cmd[SP_CMDS];
    uint64_t req[SP_REQS];
} SpTables;

/* The test's switch: 1 records, 2 stops and writes the file. */
volatile uint32_t g_o2n_sunp_go;

static struct {
    /* 0 nothing, 1 the block is there and the render thread records, 2 full or stopped, 3 being written; the service thread moves
       0 -> 1 and 2 -> 3 -> 0, the render thread 1 -> 2 */
    uint32_t state;
    uint8_t *block;
    SpTables *t;
    uint8_t *out;
    uint32_t cap, used;
    uint32_t nprim, ncmd, nreq;
    uint32_t frame, calls, lost, bad;
    uint64_t t0;
    int32_t scene_num;
    O2nDiagFile df;
    O2nDiagSeg seg[2];
    uint32_t hdr[16];
} g_sp;

static uint32_t hash64(uint64_t k)
{
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdull;
    k ^= k >> 33;
    return (uint32_t)(k ^ (k >> 29));
}

/* Room for a record of n payload bytes: its payload, or NULL (the buffer is full: the probe stops after this call). */
static uint8_t *sp_rec(uint32_t type, uint32_t n)
{
    const uint32_t all = (8u + n + 7u) & ~7u;
    if (g_sp.used + all > g_sp.cap) {
        g_sp.lost++;
        return NULL;
    }
    uint8_t *p = g_sp.out + g_sp.used;
    ((uint32_t *)(void *)p)[0] = type;
    ((uint32_t *)(void *)p)[1] = all;
    g_sp.used += all;
    return p + 8;
}

typedef struct {
    UArr prims, xforms, proxies, bounds, comps;
} SpScene;

/* What is written of a caster: at first sight whole, later its place alone. */
static void sp_prim_write(const SpPrim *p, uint32_t i)
{
    enum { INFO = 0x120, PROXY = 0x360 };
    uint8_t *r = sp_rec(SPR_PRIM, 32u + sizeof(p->xform) + sizeof(p->bounds) + INFO + PROXY);
    if (!r) {
        return;
    }
    const uint32_t h[8] = {i, g_sp.frame, (uint32_t)p->info, (uint32_t)(p->info >> 32), (uint32_t)p->proxy,
                           (uint32_t)(p->proxy >> 32), p->index, p->comp};
    memcpy(r, h, sizeof(h));
    r += sizeof(h);
    memcpy(r, p->xform, sizeof(p->xform));
    r += sizeof(p->xform);
    memcpy(r, p->bounds, sizeof(p->bounds));
    r += sizeof(p->bounds);
    memset(r, 0, INFO + PROXY);
    if (readable(p->info, INFO)) {
        memcpy(r, (const void *)(uintptr_t)p->info, INFO);
    }
    if (readable(p->proxy, PROXY)) {
        memcpy(r + INFO, (const void *)(uintptr_t)p->proxy, PROXY);
    }
}

static void sp_prim_fill(SpPrim *p, const SpScene *s, uint32_t index)
{
    p->index = index;
    p->info = rd64(s->prims.data + 8ull * index);
    p->comp = *(const uint32_t *)(uintptr_t)(s->comps.data + 4ull * index);
    memcpy(p->xform, (const void *)(uintptr_t)(s->xforms.data + 0x40ull * index), sizeof(p->xform));
    memcpy(p->bounds, (const void *)(uintptr_t)(s->bounds.data + (uint64_t)BOUNDS_BYTES * index), sizeof(p->bounds));
}

/* The caster whose proxy this is (index: its place in the scene, or -1 to be looked for); 0xffff when there is no room. */
static uint32_t sp_prim(const SpScene *s, uint64_t proxy, int32_t index)
{
    SpTables *t = g_sp.t;
    uint32_t h = hash64(proxy) & (SP_HASH - 1u);
    while (t->prim_h[h]) {
        const uint32_t i = t->prim_h[h] - 1u;
        if (t->prim[i].proxy == proxy) {
            SpPrim *p = &t->prim[i];
            if (!p->alive) { /* freed and its address in use again */
                if (index < 0) {
                    return 0xffffu;
                }
                p->alive = 1;
                sp_prim_fill(p, s, (uint32_t)index);
                sp_prim_write(p, i);
            }
            return i;
        }
        h = (h + 1u) & (SP_HASH - 1u);
    }
    if (index < 0) {
        for (int32_t k = 0; k < s->proxies.num; k++) {
            if (rd64(s->proxies.data + 8ull * (uint32_t)k) == proxy) {
                index = k;
                break;
            }
        }
    }
    if (index < 0 || g_sp.nprim == SP_PRIMS) {
        g_sp.bad++;
        return 0xffffu;
    }
    const uint32_t i = g_sp.nprim++;
    t->prim_h[h] = (uint16_t)(i + 1u);
    SpPrim *p = &t->prim[i];
    p->proxy = proxy;
    p->alive = 1;
    sp_prim_fill(p, s, (uint32_t)index);
    sp_prim_write(p, i);
    return i;
}

/* Once a frame: every known caster still at its place in the scene, and where it was. */
static void sp_check(const SpScene *s)
{
    SpTables *t = g_sp.t;
    for (uint32_t i = 0; i < g_sp.nprim; i++) {
        SpPrim *p = &t->prim[i];
        if (!p->alive) {
            continue;
        }
        if (p->index >= (uint32_t)s->proxies.num || rd64(s->proxies.data + 8ull * p->index) != p->proxy) {
            int32_t at = -1;
            for (int32_t k = 0; k < s->proxies.num && at < 0; k++) {
                at = rd64(s->proxies.data + 8ull * (uint32_t)k) == p->proxy ? k : -1;
            }
            if (at < 0) {
                p->alive = 0;
                uint32_t *r = (uint32_t *)(void *)sp_rec(SPR_GONE, 8);
                if (r) {
                    r[0] = i;
                    r[1] = g_sp.frame;
                }
                continue;
            }
            p->index = (uint32_t)at;
        }
        const uint8_t *x = (const uint8_t *)(uintptr_t)(s->xforms.data + 0x40ull * p->index);
        const uint8_t *b = (const uint8_t *)(uintptr_t)(s->bounds.data + (uint64_t)BOUNDS_BYTES * p->index);
        const bool other = rd64(s->prims.data + 8ull * p->index) != p->info ||
                           *(const uint32_t *)(uintptr_t)(s->comps.data + 4ull * p->index) != p->comp;
        if (other) { /* another component's proxy at the old one's address */
            sp_prim_fill(p, s, p->index);
            sp_prim_write(p, i);
        } else if (memcmp(x, p->xform, sizeof(p->xform)) || memcmp(b, p->bounds, 28u)) {
            memcpy(p->xform, x, sizeof(p->xform));
            memcpy(p->bounds, b, sizeof(p->bounds));
            uint8_t *r = sp_rec(SPR_MOVE, 16u + sizeof(p->xform) + sizeof(p->bounds));
            if (r) {
                const uint32_t h[4] = {i, g_sp.frame, p->index, 0};
                memcpy(r, h, sizeof(h));
                memcpy(r + 16, p->xform, sizeof(p->xform));
                memcpy(r + 16 + sizeof(p->xform), p->bounds, sizeof(p->bounds));
            }
        }
    }
}

static uint32_t sp_cmd(uint64_t at, uint32_t prim)
{
    SpTables *t = g_sp.t;
    const uint64_t cmd = rd64(at), key = rd64(at + 8);
    const int32_t bucket = rd32s(at + 0x1c);
    uint32_t h = hash64(cmd ^ ((uint64_t)prim << 48) ^ key) & (SP_HASH - 1u);
    while (t->cmd_h[h]) {
        const uint32_t i = t->cmd_h[h] - 1u;
        const SpCmd *c = &t->cmd[i];
        if (c->cmd == cmd && c->prim == prim && c->key == key && c->bucket == bucket) {
            return i;
        }
        h = (h + 1u) & (SP_HASH - 1u);
    }
    if (g_sp.ncmd == SP_CMDS) {
        g_sp.bad++;
        return 0xffffu;
    }
    const uint32_t i = g_sp.ncmd++;
    t->cmd_h[h] = (uint16_t)(i + 1u);
    t->cmd[i] = (SpCmd){cmd, key, prim, bucket};
    uint8_t *r = sp_rec(SPR_CMD, 8u + VIS_BYTES + CMD_BYTES);
    if (r) {
        const uint32_t hd[2] = {i, prim};
        memcpy(r, hd, sizeof(hd));
        memcpy(r + 8, (const void *)(uintptr_t)at, VIS_BYTES);
        memset(r + 8 + VIS_BYTES, 0, CMD_BYTES);
        if (readable(cmd, CMD_BYTES)) {
            memcpy(r + 8 + VIS_BYTES, (const void *)(uintptr_t)cmd, CMD_BYTES);
        }
    }
    return i;
}

static uint32_t sp_req(uint64_t mesh)
{
    enum { MESH = 0x1c0 };
    SpTables *t = g_sp.t;
    uint32_t h = hash64(mesh) & (SP_HASH / 8u - 1u);
    while (t->req_h[h]) {
        const uint32_t i = t->req_h[h] - 1u;
        if (t->req[i] == mesh) {
            return i;
        }
        h = (h + 1u) & (SP_HASH / 8u - 1u);
    }
    if (g_sp.nreq == SP_REQS) {
        g_sp.bad++;
        return 0xffffu;
    }
    const uint32_t i = g_sp.nreq++;
    t->req_h[h] = (uint16_t)(i + 1u);
    t->req[i] = mesh;
    uint8_t *r = sp_rec(SPR_REQ, 16u + MESH);
    if (r) {
        const uint32_t hd[4] = {i, g_sp.frame, (uint32_t)mesh, (uint32_t)(mesh >> 32)};
        memcpy(r, hd, sizeof(hd));
        memset(r + 16, 0, MESH);
        if (readable(mesh, MESH)) {
            memcpy(r + 16, (const void *)(uintptr_t)mesh, MESH);
        }
    }
    return i;
}

static void sp_raw(uint32_t what, uint64_t at, uint32_t n)
{
    uint8_t *r = readable(at, n) ? sp_rec(SPR_RAW, 16u + n) : NULL;
    if (r) {
        const uint32_t hd[4] = {what, g_sp.frame, (uint32_t)at, (uint32_t)(at >> 32)};
        memcpy(r, hd, sizeof(hd));
        memcpy(r + 16, (const void *)(uintptr_t)at, n);
    }
}

/* The render thread, before the engine's own setup of one of the sun's cascades. */
static void sp_call(uint64_t shadow, uint64_t renderer, int32_t split)
{
    const uint64_t t0 = armGetSystemTick();
    const uint64_t scene = rd64(renderer + RN_SCENE);
    if (split == 0 || !g_sp.calls) {
        g_sp.frame++;
    }
    const bool first = !g_sp.calls++;
    if (first && !readable(scene, 0x2000)) {
        g_sp.bad++;
        __atomic_store_n(&g_sp.state, 2u, __ATOMIC_RELEASE);
        return;
    }
    const SpScene s = {arr(scene + SC_PRIMS), arr(scene + SC_XFORMS), arr(scene + SC_PROXIES), arr(scene + SC_BOUNDS),
                       arr(scene + SC_COMPS)};
    const UArr cmds = arr(shadow + SH_CMDS), dyn = arr(shadow + SH_DYN), req = arr(shadow + SH_REQ);
    if (first) {
        sp_raw(1, shadow, 0x800);
        sp_raw(2, scene, 0x2000);
    }
    if (split == 0 && g_sp.frame % 512u <= 2u) { /* two frames running: what counts frames shows itself */
        sp_raw(3, renderer, 0x800);
        sp_raw(4, rd64(shadow + SH_DEP), 0x4000);
        sp_raw(5, rd64(shadow + SH_VIEW), 0x4000);
    }
    const int32_t n = s.prims.num;
    bool ok = n > 0 && s.xforms.num == n && s.proxies.num == n && s.bounds.num == n && s.comps.num == n;
    if (ok && (first || n != g_sp.scene_num)) {
        ok = arr_ok(&s.prims, 8, 1 << 17) && arr_ok(&s.xforms, 0x40, 1 << 17) && arr_ok(&s.proxies, 8, 1 << 17) &&
             arr_ok(&s.bounds, BOUNDS_BYTES, 1 << 17) && arr_ok(&s.comps, 4, 1 << 17);
        g_sp.scene_num = n;
    }
    ok = ok && arr_ok(&cmds, VIS_BYTES, 1 << 14) && arr_ok(&dyn, DYN_BYTES, 1 << 14) && arr_ok(&req, 8, 1 << 14);
    if (!ok) {
        g_sp.bad++;
        if (first) { /* the layout is another one: the raw bytes are all there is to say */
            __atomic_store_n(&g_sp.state, 2u, __ATOMIC_RELEASE);
        }
        return;
    }
    if (split == 0) {
        sp_check(&s);
    }
    if (g_sp.frame % 256u == 1u) { /* now and then the dynamic elements' meshes themselves */
        for (int32_t i = 0; i < dyn.num; i++) {
            const uint64_t e = dyn.data + (uint64_t)DYN_BYTES * (uint32_t)i;
            const uint64_t mesh = rd64(e);
            uint8_t *r = readable(mesh, 0x180) ? sp_rec(SPR_DYN, 16u + DYN_BYTES + 0x180u) : NULL;
            if (r) {
                const uint32_t hd[4] = {(uint32_t)i, g_sp.frame, (uint32_t)split, (uint32_t)dyn.num};
                memcpy(r, hd, sizeof(hd));
                memcpy(r + 16, (const void *)(uintptr_t)e, DYN_BYTES);
                memcpy(r + 16 + DYN_BYTES, (const void *)(uintptr_t)mesh, 0x180);
            }
        }
    }
    /* the casters first (their own records), then the call's */
    static uint16_t idx[3u << 12]; /* the render thread's */
    uint32_t k = 0;
    const uint32_t most = sizeof(idx) / sizeof(idx[0]);
    if ((uint32_t)cmds.num + (uint32_t)dyn.num + (uint32_t)req.num > most) {
        g_sp.bad++;
        return;
    }
    for (int32_t i = 0; i < cmds.num; i++) {
        const uint64_t e = cmds.data + (uint64_t)VIS_BYTES * (uint32_t)i;
        const int32_t id = rd32s(e + 0x14);
        const uint32_t p = id >= 0 && id < n ? sp_prim(&s, rd64(s.proxies.data + 8ull * (uint32_t)id), id) : 0xffffu;
        idx[k++] = (uint16_t)sp_cmd(e, p);
    }
    for (int32_t i = 0; i < req.num; i++) {
        idx[k++] = (uint16_t)sp_req(rd64(req.data + 8ull * (uint32_t)i));
    }
    for (int32_t i = 0; i < dyn.num; i++) {
        idx[k++] = (uint16_t)sp_prim(&s, rd64(dyn.data + (uint64_t)DYN_BYTES * (uint32_t)i + 8), -1);
    }
    enum { A = 0x130, B = 0x70, C = 0x140 };
    uint8_t *r = sp_rec(SPR_CALL, 64u + A + B + C + 2u * k);
    if (r) {
        const uint32_t hd[16] = {g_sp.frame, (uint32_t)split, (uint32_t)t0, (uint32_t)(t0 >> 32), (uint32_t)shadow,
                                 (uint32_t)(shadow >> 32), (uint32_t)cmds.num, (uint32_t)req.num, (uint32_t)dyn.num,
                                 (uint32_t)rd32s(shadow + SH_REQ_N), (uint32_t)rd32s(shadow + SH_REQ_N + 4), (uint32_t)n,
                                 g_sun.present, 0, 0, 0};
        memcpy(r, hd, sizeof(hd));
        r += sizeof(hd);
        memcpy(r, (const void *)(uintptr_t)(shadow + 0x40), A);
        memcpy(r + A, (const void *)(uintptr_t)(shadow + 0x3b0), B);
        memcpy(r + A + B, (const void *)(uintptr_t)(shadow + 0x530), C);
        memcpy(r + A + B + C, idx, 2u * k);
    }
    if (g_sp.lost || g_o2n_sunp_go == 2u) {
        __atomic_store_n(&g_sp.state, 2u, __ATOMIC_RELEASE);
    }
}

static void sp_done(O2nDiagFile *d, bool ok)
{
    O2N_INFO("NVN: sun probe: %u frames, %u calls, %u casters, %u commands, %u build requests, %lu bytes %s sun-probe.bin; "
             "%u records without room, %u not taken",
             g_sp.frame, g_sp.calls, g_sp.nprim, g_sp.ncmd, g_sp.nreq, (unsigned long)d->size,
             ok ? "are in" : "could not be written to", g_sp.lost, g_sp.bad);
}

/* Graphics service thread, each present. */
void o2n_suncache_tick(uint32_t present)
{
    g_sun.present = present;
    if (g_sun.mode != 1u || !g_sun.orig) {
        return;
    }
    const uint32_t st = __atomic_load_n(&g_sp.state, __ATOMIC_ACQUIRE);
    if (st == 0u && g_o2n_sunp_go == 1u) {
        uint8_t *b = o2n_nvn_diag_block(SP_BLOCK);
        if (!b) {
            O2N_ERR("NVN: sun probe: no memory for %u MiB", SP_BLOCK >> 20);
            g_o2n_sunp_go = 0;
            return;
        }
        memset(b, 0, sizeof(SpTables));
        g_sp.block = b;
        g_sp.t = (SpTables *)(void *)b;
        const uint32_t at = ((uint32_t)sizeof(SpTables) + 4095u) & ~4095u;
        g_sp.out = b + at;
        g_sp.cap = SP_BLOCK - at;
        g_sp.used = g_sp.nprim = g_sp.ncmd = g_sp.nreq = g_sp.frame = g_sp.calls = g_sp.lost = g_sp.bad = 0;
        g_sp.scene_num = -1;
        __atomic_store_n(&g_sp.state, 1u, __ATOMIC_RELEASE);
        O2N_INFO("NVN: sun probe: recording into %u KiB", g_sp.cap >> 10);
    } else if (st == 2u) {
        O2nDiagFile *d = &g_sp.df;
        const uint32_t hd[16] = {0x504e5553u, 1u, g_sp.used, g_sp.frame, g_sp.calls, g_sp.nprim, g_sp.ncmd, g_sp.nreq,
                                 g_sp.lost, g_sp.bad, 0, 0, 0, 0, 0, 0};
        memcpy(g_sp.hdr, hd, sizeof(hd));
        o2n_snprintf(d->path, sizeof(d->path), "%s/sun-probe.bin", o2n_log_dir());
        g_sp.seg[0] = (O2nDiagSeg){g_sp.hdr, sizeof(g_sp.hdr)};
        g_sp.seg[1] = (O2nDiagSeg){g_sp.out, g_sp.used};
        d->size = sizeof(g_sp.hdr) + (uint64_t)g_sp.used;
        d->fill = NULL;
        d->segs = g_sp.seg;
        d->nsegs = 2;
        d->done = sp_done;
        d->ctx = NULL;
        if (o2n_diagfile_post(d)) {
            __atomic_store_n(&g_sp.state, 3u, __ATOMIC_RELEASE);
        }
    } else if (st == 3u && !o2n_diagfile_busy(&g_sp.df)) {
        o2n_nvn_diag_block_free();
        g_sp.block = NULL;
        g_o2n_sunp_go = 0;
        __atomic_store_n(&g_sp.state, 0u, __ATOMIC_RELEASE);
    }
}

/* --- the cache ------------------------------------------------------------------------------------------------------------ */

#define SH_PRE 0x54u         /* PreShadowTranslation */
#define SH_MARK 0x6cu        /* ShadowViewMatrix's fourth column, first row: 0 in every matrix the engine makes; the plan's number
                                goes there, and the engine copies it into the pass's constant buffer (SUN_PASS_MARK) */
#define SH_MATRIX 0xa0u      /* SubjectAndReceiverMatrix */
#define SH_INVD 0x160u       /* InvMaxSubjectDepth: every caster's vertex shader multiplies its depth by it */
#define SH_BOUNDS 0x3b4u     /* ShadowBounds: centre, radius */
#define SH_PLANES 0x3f0u     /* CascadeSettings.ShadowBoundsAccurate.Planes: six in place, +0x60 where more lie, +0x70 how many */
#define SH_PLACE 0x540u      /* X, Y, ResolutionX, ResolutionY, BorderSize */
#define CM_IB 0xb8u          /* FMeshDrawCommand: index buffer, pipeline, first index, then: */
#define CM_PRIMS 0xc8u       /* triangles (0: an indirect draw) */
#define CM_INSTANCES 0xccu   /* instances, then the base vertex and the vertices */
#define PX_MOBILITY 0x20u    /* FPrimitiveSceneProxy: 0 static */
#define PX_FLAGS 0x27u       /* bGoodCandidateForCachedShadowmap 0, bUsingWPOMaterial 1 */
#define NO_PIXEL_SHADER 0xbd49d10du /* the sort key's upper half without one: the engine's PointerHash(NULL) */

#define KP_MAX 4096u  /* casters known */
#define KP_HASH 4096u
#define KP_NONE 0xffffu
#define KP_INDEX 16384u /* places in the scene whose caster is remembered */
#define LIST_MAX 8192u  /* commands of one cascade; a longer list goes as it is */
#define GH_MAX 16u      /* places of the gone and the moved, waiting for their cascade's next plan */
#define PL_MAX 16u      /* plans on their way to the replay (two a frame) */
#define FAILS_MOST 60u  /* (sf185) plans that could not be carried out, none of them longer ago than FAILS_FORGET calls: a pause */
#define FAILS_FORGET 600u /* calls: two a frame, ten seconds */
#define PAUSE_CALLS 1800u /* half a minute the first time, twice as long each time after, up to eight minutes */
#define PAUSES_MOST 9u  /* the last one is for good */
#define STILL 30u       /* frames a caster that moved must have stood still */
#define NEAR_CM 50.0f   /* what the engine flattens onto a cascade's near plane, or cuts at its far one, is true for the window it
                           was drawn in: drawn again when the window has gone this far along the light */
#define BIAS_MOST 0.01f /* of the depth range: more than the engine's depth bias */
#define PEND_MAX 48u    /* gpu_sun_cull: emptied places whose cells the CPU does not have yet */
#define DYN_MAX 2048u   /* skinned casters of one cascade; a longer list goes as it is */
#define GROW_CM 25.0f   /* a moving caster's box is taken this much larger on each side, and a tenth of its radius */
#define GROW_WPO_CM 50.0f /* one whose material moves vertices */
#define HIDE_MOST 512   /* texels a side: one larger than this is never looked at */

enum { ACT_GAME, ACT_SKIP, ACT_DRAW };

/* One caster in one store. */
typedef struct {
    uint64_t sig;         /* what was drawn of it */
    SunRect at;           /* and where: absolute texels */
    float lo, hi;         /* its depths, as the store counts them */
    float dz_lo, dz_hi;   /* SunPlan.dz of the windows it was drawn in, the least and the most */
} KeptIn;

typedef struct {
    uint64_t proxy;       /* who it is: the engine's proxy (its key here) and its component */
    uint32_t comp;
    uint32_t index;       /* its place in the scene's arrays */
    uint16_t next;        /* in its hash chain, or in the free ones' */
    uint8_t used;
    uint8_t good;         /* none of its materials moves vertices */
    uint8_t moves;        /* its place can change without its bounds: looked at every frame */
    uint8_t act;          /* this call's, for its draws that can be kept */
    uint8_t some;         /* it has some */
    uint8_t seen;         /* gpu_sun_cull, this call's: 0 not looked at, 1 the sun may see it, 2 it cannot */
    uint8_t in[SUN_SPLITS]; /* its state in each store: 0 not there, 1 whole, 2 a part of it may be missing */
    uint32_t call;        /* the last call whose list had it */
    uint32_t free_at;     /* it moved: not before this frame */
    uint64_t now;         /* what these draw */
    uint64_t place;       /* its transform's hash */
    float bounds[7];      /* centre, half size, radius */
    KeptIn s[SUN_SPLITS];
} Kept;

/* A cascade's window on this frame's list. Depths are the map's: 0 to 1 over the range the engine gives the cascade. */
typedef struct {
    float tx, ty;         /* the pixel of the world's origin, from the viewport's corner */
    float z0;             /* its depth */
    float ax[3], ay[3], az[3]; /* texels and depth a centimetre */
    float zl;             /* az's length */
    float quiet;
    float centre[3], radius;
    int32_t size, vx, vy;
} SunWin;

typedef struct {
    bool valid;
    int32_t size, vx, vy;
    int32_t ox, oy;
    float fx, fy;         /* the grid's part of a texel, as at the last fresh start */
    float ax[3], ay[3], az[3]; /* the axes then */
    float z_ref;          /* the world's origin's depth then: the store's depths count from it */
    uint32_t prev;        /* the last plan */
    SunRect ghost[GH_MAX];
    uint32_t nghost;
    struct {
        uint32_t seq;     /* the plan that emptied it */
        SunRect at;
    } pend[PEND_MAX];     /* gpu_sun_cull */
    uint32_t npend;
    SunRect owed[SUN_CLEARS]; /* (sf424) places of the window the store has nothing for and nobody reads now */
    uint32_t nowed;
    bool room;            /* (sf446) its depths are true ones, drawn into the runtime's own map */
    uint32_t last_new;    /* the call of the last fresh start */
    uint32_t rest;        /* fresh starts came one after another: the lists go as they are until this call */
} SunSplit;

typedef struct {
    uint64_t key;
    uint32_t more;
    int32_t bucket;
    uint32_t i;
} SunSort;

#define VS_MAX 16u

static struct {
    uint16_t free, top;   /* the free ones' chain; how far the table is used */
    uint32_t in_use;
    uint64_t scene;
    uint32_t elsewhere;   /* calls for another scene since the last one for ours */
    uint32_t frame, call;
    int32_t last_split;
    uint32_t mode;        /* this call's */
    bool strict;          /* SUN_STRICT */
    uint32_t layout;      /* 0 not looked at, 1 sound, 2 another one: off for this boot */
    uint32_t fail_seen, fails;
    uint32_t fail_call;   /* the call that saw the last one */
    uint32_t pause;       /* (sf185) so many calls yet without the cache; pauses: how often that was needed */
    uint32_t pauses;
    uint32_t seq;
    /* vertex shaders (the sort key's lower half) that casters without a vertex moving material use, and the call that had one
       last: such a shader moves no vertices for others either, whose materials move some in another pass or part */
    uint32_t vs[VS_MAX], vs_call[VS_MAX], vs_at;
    SunSplit split[SUN_SPLITS];
    /* the log's window */
    uint32_t w_calls, w_fresh, w_rest, w_list, w_kept, w_drawn, w_game, w_clears, w_ghosts, w_moved, w_gone, w_full, w_away;
    uint32_t w_new, w_cut, w_flat, w_owed, w_paid; /* (sf424) plans that left places owed; that drew what was owed */
    uint64_t w_tris, w_tris_kept, w_tris_game, w_ticks, w_ticks_frame;
    /* gpu_sun_cull */
    uint32_t cull;        /* the switch, as the last call saw it */
    uint32_t mark;        /* this call's plan, 0: none; it goes into the shadow's matrix last (sun_setup) */
    uint64_t planned;     /* the shadow whose plan sun_gather made */
    uint32_t w_dyn, w_dyn_hid, w_dyn_other, w_lst, w_lst_hid, w_open;
    uint64_t w_tris_hid, w_ticks_hide;
} g_kp;

static Kept g_kept[KP_MAX];
static uint16_t g_kp_head[KP_HASH];   /* chains */
static uint16_t g_kp_of[KP_INDEX];    /* the caster last seen at a place in the scene */
static uint16_t g_kp_slot[LIST_MAX];  /* the list's casters */
static uint8_t g_kp_keep[LIST_MAX];   /* and whether the draw can be kept */
static uint16_t g_kp_met[KP_MAX];     /* the casters in this call's list */
static uint16_t g_kp_out[KP_MAX];     /* those in the store and not in the list */
static SunSort g_kp_sort[LIST_MAX];

/* Plans: the render thread writes at tail, the replay reads from head on. */
static struct {
    SunPlan plan[PL_MAX];
    uint32_t head, tail;
    uint32_t used;        /* the replay's: a bit a plan taken before one of its elders */
    uint32_t fail;        /* the replay's count of plans it could not carry out */
    uint32_t ready;
} g_pl;

/* The setting's switch while the game runs: 0 off, else SunPlan's modes. */
volatile uint32_t g_o2n_sunc_on;
/* gpu_sun_cull's: 0 off, SUN_CULL_ON, SUN_CULL_CHECK. */
volatile uint32_t g_o2n_sunc_cull;
/* (sf424) uncovered places wait until the camera's piece of the cascade comes near them (g_o2n_sunc_put, the copy of that piece alone, has to be on). A test's switch; how often: places owed, drawn. */
volatile uint32_t g_o2n_sunc_lazy = 1u, g_o2n_sunc_lazy_n[2];
extern volatile uint32_t g_o2n_sunc_put;
/* (sf446) What goes into a store is drawn into a map of the runtime's own with three times the cascade's depth range. */
volatile uint32_t g_o2n_sunc_long = 1u, g_o2n_sunc_long_n[3]; /* a test's switch; plans, draws, draws whose constants could not be changed */
static uint32_t g_room_ready;
void o2n_sun_room_ready(bool yes)
{
    __atomic_store_n(&g_room_ready, yes, __ATOMIC_RELEASE);
}

/* gpu_sun_cull: the largest depth of each cell of the stores (the replay writes, the GPU at that), and up to which plan. */
static struct {
    const float *cells;
    uint32_t done[SUN_SPLITS];
} g_cells;

static inline float rdf(uint64_t a)
{
    return *(const float *)(uintptr_t)a;
}

static inline uint32_t rd32(uint64_t a)
{
    return *(const uint32_t *)(uintptr_t)a;
}

static inline int32_t imin(int32_t a, int32_t b)
{
    return a < b ? a : b;
}

static inline int32_t imax(int32_t a, int32_t b)
{
    return a > b ? a : b;
}

static inline float fabs_(float v)
{
    return v < 0.0f ? -v : v;
}

/* The square root by itself: the compiler's sqrtf goes to the C library for a negative number, which sets errno, which needs thread data
   the game's threads do not have (tools/check/game_threads.py). */
static inline float root(float v)
{
#ifdef __aarch64__
    float r;
    __asm__("fsqrt %s0, %s1" : "=w"(r) : "w"(v));
    return r;
#else
    return __builtin_sqrtf(v);
#endif
}

static inline float dot3(const float *a, const float *b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static inline float dotabs3(const float *a, const float *b)
{
    return fabs_(a[0]) * b[0] + fabs_(a[1]) * b[1] + fabs_(a[2]) * b[2];
}

static inline int32_t floor_i(float v)
{
    const int32_t i = (int32_t)v;
    return (float)i > v ? i - 1 : i;
}

static inline bool rect_none(const SunRect *r)
{
    return r->x0 >= r->x1 || r->y0 >= r->y1;
}

static inline bool rect_meet(const SunRect *a, const SunRect *b)
{
    return a->x0 < b->x1 && b->x0 < a->x1 && a->y0 < b->y1 && b->y0 < a->y1;
}

static inline SunRect rect_cut(const SunRect *a, const SunRect *b)
{
    return (SunRect){imax(a->x0, b->x0), imax(a->y0, b->y0), imin(a->x1, b->x1), imin(a->y1, b->y1)};
}

static inline SunRect rect_both(const SunRect *a, const SunRect *b)
{
    return (SunRect){imin(a->x0, b->x0), imin(a->y0, b->y0), imax(a->x1, b->x1), imax(a->y1, b->y1)};
}

static inline int64_t rect_area(const SunRect *r)
{
    return (int64_t)(r->x1 - r->x0) * (r->y1 - r->y0);
}

/* r into v[from..], *n of `most` used: where there is no room, the one that grows least takes it in. */
static void rect_add(SunRect *v, uint32_t from, uint32_t *n, uint32_t most, SunRect r)
{
    if (rect_none(&r)) {
        return;
    }
    uint32_t best = UINT32_MAX;
    int64_t least = INT64_MAX;
    for (uint32_t i = 0; i < *n; i++) {
        const SunRect u = rect_both(&v[i], &r);
        const int64_t more = rect_area(&u) - rect_area(&v[i]);
        if (!more) {
            return; /* inside one already */
        }
        if (i >= from && more < least) {
            least = more;
            best = i;
        }
    }
    if (*n < most) {
        v[(*n)++] = r;
    } else if (best != UINT32_MAX) {
        v[best] = rect_both(&v[best], &r);
    }
}

/* What of k lies in store s is not to be trusted from here on (it is gone, moved, or drawn otherwise). */
static void kp_ghost(Kept *k, uint32_t s)
{
    if (k->in[s]) {
        SunSplit *p = &g_kp.split[s];
        if (p->valid) {
            rect_add(p->ghost, 0, &p->nghost, GH_MAX, k->s[s].at);
            g_kp.w_ghosts++;
        }
        k->in[s] = 0;
    }
}

static void kp_drop(uint32_t i)
{
    Kept *k = &g_kept[i];
    for (uint32_t s = 0; s < SUN_SPLITS; s++) {
        kp_ghost(k, s);
    }
    uint16_t *p = &g_kp_head[hash64(k->proxy) & (KP_HASH - 1u)];
    while (*p != KP_NONE && *p != i) {
        p = &g_kept[*p].next;
    }
    if (*p == i) {
        *p = k->next;
    }
    k->used = 0;
    k->next = g_kp.free;
    g_kp.free = (uint16_t)i;
    g_kp.in_use--;
}

/* Everything forgotten: another scene. The stores start anew. */
static void kp_reset(void)
{
    memset(g_kp_head, 0xff, sizeof(g_kp_head));
    memset(g_kp_of, 0xff, sizeof(g_kp_of));
    g_kp.free = KP_NONE;
    g_kp.top = 0;
    g_kp.in_use = 0;
    for (uint32_t s = 0; s < SUN_SPLITS; s++) {
        g_kp.split[s].valid = false;
        g_kp.split[s].nghost = 0;
    }
}

static uint32_t kp_find(uint64_t proxy)
{
    uint32_t i = g_kp_head[hash64(proxy) & (KP_HASH - 1u)];
    while (i != KP_NONE && g_kept[i].proxy != proxy) {
        i = g_kept[i].next;
    }
    return i;
}

static uint64_t mix64(uint64_t h, uint64_t v)
{
    h = (h ^ v) * 0x9ddfea08eb382d69ull;
    return h ^ (h >> 47);
}

static uint64_t kp_xform(const SpScene *s, uint32_t index)
{
    uint64_t v[8], h = 1;
    memcpy(v, (const void *)(uintptr_t)(s->xforms.data + 0x40ull * index), sizeof(v));
    for (uint32_t i = 0; i < 8; i++) {
        h = mix64(h, v[i]);
    }
    return h;
}

static inline const void *kp_box(const SpScene *s, uint32_t index)
{
    return (const void *)(uintptr_t)(s->bounds.data + (uint64_t)BOUNDS_BYTES * index);
}

static void kp_at_place(Kept *k, const SpScene *s, uint32_t index)
{
    k->index = index;
    if (index < KP_INDEX) {
        g_kp_of[index] = (uint16_t)(k - g_kept);
    }
}

/* The caster at `index` of the scene; KP_NONE when the table is full. */
static uint32_t kp_at(const SpScene *s, uint32_t index)
{
    const uint64_t proxy = rd64(s->proxies.data + 8ull * index);
    if (index < KP_INDEX) {
        const uint32_t i = g_kp_of[index];
        if (i != KP_NONE && g_kept[i].used && g_kept[i].proxy == proxy && g_kept[i].index == index) {
            return i;
        }
    }
    uint32_t i = kp_find(proxy);
    if (i != KP_NONE) { /* kp_frame looked at every known one: it is alive, and only this table had another at its place */
        kp_at_place(&g_kept[i], s, index);
        return i;
    }
    if (g_kp.free != KP_NONE) {
        i = g_kp.free;
        g_kp.free = g_kept[i].next;
    } else if (g_kp.top < KP_MAX) {
        i = g_kp.top++;
    } else {
        g_kp.w_full++;
        return KP_NONE;
    }
    Kept *k = &g_kept[i];
    memset(k, 0, sizeof(*k));
    k->proxy = proxy;
    k->comp = rd32(s->comps.data + 4ull * index);
    k->used = 1;
    const uint32_t mob = *(const uint8_t *)(uintptr_t)(proxy + PX_MOBILITY);
    const uint32_t fl = *(const uint8_t *)(uintptr_t)(proxy + PX_FLAGS);
    k->good = (fl & 3u) == 1u;
    k->moves = mob != 0;
    k->place = kp_xform(s, index);
    memcpy(k->bounds, kp_box(s, index), sizeof(k->bounds));
    kp_at_place(k, s, index);
    uint16_t *h = &g_kp_head[hash64(proxy) & (KP_HASH - 1u)];
    k->next = *h;
    *h = (uint16_t)i;
    g_kp.in_use++;
    return i;
}

/* Once a frame, before its first list: who is gone, who has moved. */
static void kp_frame(const SpScene *s)
{
    const uint32_t n = (uint32_t)s->proxies.num;
    uint32_t lost = 0;
    for (uint32_t i = 0; i < g_kp.top; i++) {
        const Kept *k = &g_kept[i];
        if (k->used && (k->index >= n || rd64(s->proxies.data + 8ull * k->index) != k->proxy)) {
            g_kp_met[lost++] = (uint16_t)i;
        }
    }
    if (lost) { /* the engine filled a gap in its arrays with another one, or it is gone: one pass over the scene tells */
        for (uint32_t j = 0; j < lost; j++) {
            g_kept[g_kp_met[j]].index = UINT32_MAX;
        }
        uint32_t left = lost;
        for (uint32_t x = 0; x < n && left; x++) {
            const uint32_t i = kp_find(rd64(s->proxies.data + 8ull * x));
            if (i != KP_NONE && g_kept[i].index == UINT32_MAX) {
                kp_at_place(&g_kept[i], s, x);
                left--;
            }
        }
        for (uint32_t j = 0; j < lost && left; j++) {
            if (g_kept[g_kp_met[j]].index == UINT32_MAX) {
                kp_drop(g_kp_met[j]);
                g_kp.w_gone++;
                left--;
            }
        }
    }
    for (uint32_t i = 0; i < g_kp.top; i++) {
        Kept *k = &g_kept[i];
        if (!k->used) {
            continue;
        }
        if (rd32(s->comps.data + 4ull * k->index) != k->comp) {
            kp_drop(i); /* another component's, at the same address */
            g_kp.w_gone++;
            continue;
        }
        const void *b = kp_box(s, k->index);
        if (memcmp(k->bounds, b, sizeof(k->bounds)) || (k->moves && kp_xform(s, k->index) != k->place)) {
            for (uint32_t p = 0; p < SUN_SPLITS; p++) {
                kp_ghost(k, p);
            }
            memcpy(k->bounds, b, sizeof(k->bounds));
            k->place = kp_xform(s, k->index);
            k->free_at = g_kp.frame + STILL;
            g_kp.w_moved++;
        }
    }
}

/* The cascade's grid and range; false when it is not one the store can follow. */
static bool win_read(uint64_t shadow, SunWin *w)
{
    float m[16], p[3];
    uint32_t pl[5];
    memcpy(m, (const void *)(uintptr_t)(shadow + SH_MATRIX), sizeof(m));
    memcpy(p, (const void *)(uintptr_t)(shadow + SH_PRE), sizeof(p));
    memcpy(pl, (const void *)(uintptr_t)(shadow + SH_PLACE), sizeof(pl));
    memcpy(w->centre, (const void *)(uintptr_t)(shadow + SH_BOUNDS), sizeof(w->centre));
    w->radius = rdf(shadow + SH_BOUNDS + 12u);
    const float inv = rdf(shadow + SH_INVD);
    if (pl[2] != pl[3] || pl[2] < 64u || pl[2] > (uint32_t)SUN_TILE || pl[0] > 16384u || pl[1] > 16384u || pl[4] > 64u ||
        fabs_(m[3]) + fabs_(m[7]) + fabs_(m[11]) != 0.0f || m[15] != 1.0f || /* a parallel projection */
        !(inv > 0.1f && inv < 1000.0f) || rd32(shadow + SH_MARK) != 0u) {
        return false;
    }
    w->size = (int32_t)pl[2];
    w->vx = (int32_t)(pl[0] + pl[4]);
    w->vy = (int32_t)(pl[1] + pl[4]);
    const float h = 0.5f * (float)w->size;
    float o[3];
    for (uint32_t c = 0; c < 3; c++) {
        o[c] = p[0] * m[c] + p[1] * m[4 + c] + p[2] * m[8 + c] + m[12 + c];
        w->ax[c] = m[4 * c] * h;
        w->ay[c] = -m[4 * c + 1] * h;
        w->az[c] = m[4 * c + 2] * inv;
    }
    w->tx = o[0] * h + h;
    w->ty = h - o[1] * h;
    w->z0 = o[2] * inv;
    w->zl = root(dot3(w->az, w->az));
    const float q = w->z0 + dot3(w->centre, w->az) - w->radius * w->zl;
    w->quiet = q > 0.0f ? q : 0.0f;
    /* and none of them NaN */
    return fabs_(w->tx) < 1e7f && fabs_(w->ty) < 1e7f && fabs_(w->z0) < 1e5f && w->zl > 1e-9f && w->quiet < 1.0f;
}

/* Whether the store of split p can be moved on to window w (else it starts anew); then *ox, *oy: the window's first texel. */
static bool win_follows(const SunSplit *p, const SunWin *w, int32_t *ox, int32_t *oy)
{
    if (!p->valid || p->size != w->size || p->vx != w->vx || p->vy != w->vy) {
        return false;
    }
    for (uint32_t c = 0; c < 3; c++) { /* over the 200 m around the origin no texel may shift by more than 1/20 */
        if (fabs_(p->ax[c] - w->ax[c]) > 2.5e-6f || fabs_(p->ay[c] - w->ay[c]) > 2.5e-6f ||
            fabs_(p->az[c] - w->az[c]) > 5e-10f) {
            return false;
        }
    }
    const float x = w->tx - p->fx, y = w->ty - p->fy;
    const int32_t ix = floor_i(x + 0.5f), iy = floor_i(y + 0.5f);
    if (fabs_(x - (float)ix) > 0.05f || fabs_(y - (float)iy) > 0.05f) {
        return false;
    }
    *ox = -ix;
    *oy = -iy;
    return imax(*ox - p->ox, p->ox - *ox) < p->size && imax(*oy - p->oy, p->oy - *oy) < p->size;
}

/* Where a caster's shadow lies and how deep: its box (or its sphere, where that is smaller) along the cascade's axes, a texel
   more around. b: centre, half size, radius. */
static void box_extent(const float *b, const SunSplit *p, KeptIn *e)
{
    const float *const a[3] = {p->ax, p->ay, p->az};
    float c[3] = {p->fx, p->fy, p->z_ref}, h[3];
    for (uint32_t d = 0; d < 3; d++) {
        const float r = b[6] * root(dot3(a[d], a[d]));
        c[d] += dot3(b, a[d]);
        h[d] = dotabs3(a[d], b + 3);
        h[d] = r < h[d] ? r : h[d];
        h[d] = h[d] < 1e6f ? h[d] : 1e6f; /* a NaN too */
        c[d] = c[d] < 1e7f ? c[d] > -1e7f ? c[d] : -1e7f : 1e7f;
    }
    e->at = (SunRect){floor_i(c[0] - h[0]) - 1, floor_i(c[1] - h[1]) - 1, floor_i(c[0] + h[0]) + 2, floor_i(c[1] + h[1]) + 2};
    e->lo = c[2] - h[2];
    e->hi = c[2] + h[2];
}

static void kp_extent(const Kept *k, const SunSplit *p, KeptIn *e)
{
    box_extent(k->bounds, p, e);
}

/* Whether plan a is b or a later one (numbers go round at SUN_SEQ_MOST). */
static inline bool seq_reached(uint32_t a, uint32_t b)
{
    return a && ((a - b) & (SUN_SEQ_MOST - 1u)) < SUN_SEQ_MOST / 2u;
}

/* gpu_sun_cull: the places whose cells the CPU does not have yet: those of plans still on their way, and this plan's. */
static void pend_next(SunSplit *p, uint32_t sp, const SunPlan *pl)
{
    const uint32_t done = __atomic_load_n(&g_cells.done[sp], __ATOMIC_ACQUIRE);
    uint32_t n = 0;
    for (uint32_t i = 0; i < p->npend && pl->prev; i++) { /* a fresh start empties the whole window: nothing older counts */
        if (!seq_reached(done, p->pend[i].seq)) {
            p->pend[n++] = p->pend[i];
        }
    }
    for (uint32_t i = 0; i < pl->nclear; i++) {
        if (n < PEND_MAX) {
            p->pend[n].seq = pl->seq;
            p->pend[n++].at = pl->clear[i];
        } else {
            p->pend[n - 1u].seq = pl->seq;
            p->pend[n - 1u].at = rect_both(&p->pend[n - 1u].at, &pl->clear[i]);
        }
    }
    p->npend = n;
}

/* The cascade's volume, its planes for the store's own texels and depths. */
static void sun_planes(SunPlan *pl, const SunSplit *p, const float *planes, uint32_t np)
{
    const float *const a[3] = {p->ax, p->ay, p->az};
    const float o[3] = {p->fx, p->fy, p->z_ref};
    for (uint32_t i = 0; i < np && np <= 32u && i < SUN_PLANES; i++) {
        const float *f = planes + 4u * i;
        float w1 = f[3];
        for (uint32_t d = 0; d < 3u; d++) {
            const float v = dot3(f, a[d]) / dot3(a[d], a[d]);
            pl->plane[i][d] = v;
            w1 += v * o[d] - fabs_(v) * (d < 2u ? 0.1f : 0.004f); /* a tenth of a texel, the engine's bias */
        }
        pl->plane[i][3] = w1;
        pl->nplanes++;
        const float along = dot3(f, p->az); /* the plane's normal is one long */
        if (np <= SUN_PLANES && along * along <= 1.0e-6f * dot3(p->az, p->az)) {
            pl->sides |= (uint16_t)(1u << i);
        }
    }
}

/* (sf424) Whether the copy into the cascade would take something of one of these places: the bands it goes by (o2n_sun_foot), or all of the window where its volume is not known. */
static bool sun_near(const SunPlan *pl, const SunRect *v, uint32_t n)
{
    int32_t band[SUN_BANDS][2];
    if (!o2n_sun_foot(pl, band)) {
        return true;
    }
    const int32_t rows = (pl->size + (int32_t)SUN_BANDS - 1) / (int32_t)SUN_BANDS;
    for (int32_t i = 0; i < (int32_t)SUN_BANDS; i++) {
        const SunRect b = {pl->ox + band[i][0], pl->oy + i * rows, pl->ox + band[i][1], pl->oy + (i + 1) * rows};
        for (uint32_t j = 0; j < n && b.x0 < b.x1; j++) {
            if (rect_meet(&b, &v[j])) {
                return true;
            }
        }
    }
    return false;
}

/* gpu_sun_cull: whether the sun cannot see a moving caster: the map holds something nearer to the light than all of it in every
   texel it can touch, so that each of its fragments fails the depth test. b: its bounds, grow: how far (cm) it may reach out of
   them. The cells are never nearer than the map: what a plan added since only came nearer, and what was emptied is in pend. */
static bool sun_hides(const SunSplit *p, uint32_t sp, const SunRect *win, const float *b, float grow)
{
    if (!(b[6] > 0.0f && b[6] < 1e5f && fabs_(b[0]) + fabs_(b[1]) + fabs_(b[2]) < 1e7f && b[3] >= 0.0f && b[4] >= 0.0f &&
          b[5] >= 0.0f)) {
        return false; /* no sound bounds */
    }
    float g[7];
    KeptIn e;
    memcpy(g, b, sizeof(g));
    grow += 0.1f * b[6];
    g[3] += grow;
    g[4] += grow;
    g[5] += grow;
    g[6] += 1.7320508f * grow;
    box_extent(g, p, &e);
    const SunRect r = rect_cut(&e.at, win);
    if (rect_none(&r)) {
        return true; /* beside the window: cut off there */
    }
    if (r.x1 - r.x0 > HIDE_MOST || r.y1 - r.y0 > HIDE_MOST) {
        return false;
    }
    for (uint32_t i = 0; i < p->npend; i++) {
        if (rect_meet(&p->pend[i].at, &r)) {
            g_kp.w_open++;
            return false;
        }
    }
    for (uint32_t i = 0; i < p->nowed; i++) { /* (sf424) its cells are not of this place */
        if (rect_meet(&p->owed[i], &r)) {
            g_kp.w_open++;
            return false;
        }
    }
    const float lo = e.lo - 2.5f / 65535.0f; /* the map rounds both to its steps */
    const float *c = g_cells.cells + (size_t)sp * SUN_CELLS * SUN_CELLS;
    for (int32_t y = r.y0 >> SUN_CELL_BITS; y <= (r.y1 - 1) >> SUN_CELL_BITS; y++) {
        const float *row = c + (size_t)(y & (SUN_CELLS - 1)) * SUN_CELLS;
        for (int32_t x = r.x0 >> SUN_CELL_BITS; x <= (r.x1 - 1) >> SUN_CELL_BITS; x++) {
            if (!(row[x & (SUN_CELLS - 1)] <= lo)) {
                return false;
            }
        }
    }
    return true;
}

/* Whether the engine's tests of a cascade's volume let this box in (ShadowSetup.cpp, the gathering of whole scene shadows). */
static bool vol_has(const SunWin *w, const float *planes, uint32_t n, const float *b)
{
    const float d[3] = {w->centre[0] - b[0], w->centre[1] - b[1], w->centre[2] - b[2]};
    const float along = dot3(d, w->az) / w->zl, dd = dot3(d, d), r = w->radius + b[6];
    if (dd - along * along >= r * r || (along < 0.0f && dd > r * r)) {
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        const float *f = planes + 4u * i;
        if (dot3(f, b) - f[3] > dotabs3(f, b + 3)) {
            return false;
        }
    }
    return true;
}

/* What one command draws: which one it is, and its mesh and pipeline. */
static uint64_t cmd_sig(uint64_t cmd, uint64_t key, int32_t bucket, uint64_t *v)
{
    memcpy(v, (const void *)(uintptr_t)(cmd + CM_IB), 4u * sizeof(*v)); /* index buffer; pipeline and first index; triangles and
                                                                           instances; base vertex and vertices */
    uint64_t h = mix64(cmd, key);
    h = mix64(h, (uint64_t)(uint32_t)bucket);
    for (uint32_t i = 0; i < 4; i++) {
        h = mix64(h, v[i]);
    }
    return h;
}

/* Whether vertex shader vs moves no vertices by itself: good, a caster none of whose materials does uses it now; else one did a
   moment ago (never longer: another shader may come to lie where an unloaded one was, and the key is made of the address). */
static bool vs_still(uint32_t vs, bool good)
{
    uint32_t old = 0;
    for (uint32_t i = 0; i < VS_MAX; i++) {
        const uint32_t x = (g_kp.vs_at + i) % VS_MAX;
        if (g_kp.vs[x] == vs && g_kp.vs_call[x]) {
            if (good) {
                g_kp.vs_call[x] = g_kp.call;
                g_kp.vs_at = x;
                return true;
            }
            return g_kp.call - g_kp.vs_call[x] <= 6u;
        }
        old = g_kp.vs_call[x] < g_kp.vs_call[old] ? x : old;
    }
    if (good) {
        g_kp.vs[old] = vs;
        g_kp.vs_call[old] = g_kp.call;
    }
    return good;
}

static bool sort_less(const SunSort *a, const SunSort *b)
{
    return a->more != b->more ? a->more < b->more : a->key != b->key ? a->key < b->key : a->bucket < b->bucket;
}

static void sort_up(SunSort *v, uint32_t n) /* shell sort: 10 or 50 of them, all at a fresh start */
{
    static const uint16_t gap[] = {1750, 701, 301, 132, 57, 23, 10, 4, 1};
    for (uint32_t g = 0; g < sizeof(gap) / sizeof(gap[0]); g++) {
        const uint32_t d = gap[g];
        for (uint32_t i = d; i < n; i++) {
            const SunSort t = v[i];
            uint32_t j = i;
            while (j >= d && sort_less(&t, &v[j - d])) {
                v[j] = v[j - d];
                j -= d;
            }
            v[j] = t;
        }
    }
}

/* One cascade's list: what the store holds is taken out of it, what goes into the store comes first in it, and the plan. */
/* (sf428) */
static float g_want[SUN_ASKED][6]; /* the replay's; a half size of 0 0 0: none */
static float g_reach[2];
void o2n_sun_want(uint32_t k, const float box[6])
{
    for (uint32_t d = 0; k < SUN_ASKED && d < 6u; d++) {
        const float v = box ? box[d] : 0.0f;
        __atomic_store(&g_want[k][d], &v, __ATOMIC_RELAXED);
    }
}

void o2n_sun_reach(float in, float out)
{
    __atomic_store(&g_reach[0], &in, __ATOMIC_RELAXED);
    __atomic_store(&g_reach[1], &out, __ATOMIC_RELAXED);
}

bool o2n_sun_at(const SunLook *l, const float box[6], float grow, SunRect *at, float *lo, float *hi)
{
    SunSplit p; /* only its axes are read */
    KeptIn e;
    float g[7];
    memcpy(p.ax, l->ax, sizeof(p.ax));
    memcpy(p.ay, l->ay, sizeof(p.ay));
    memcpy(p.az, l->az, sizeof(p.az));
    p.fx = l->fx;
    p.fy = l->fy;
    p.z_ref = l->z_ref;
    memcpy(g, box, 6u * sizeof(float));
    for (uint32_t d = 3; d < 6u; d++) {
        g[d] += grow;
    }
    g[6] = root(g[3] * g[3] + g[4] * g[4] + g[5] * g[5]);
    box_extent(g, &p, &e);
    const SunRect r = rect_cut(&e.at, &l->win);
    *lo = e.lo;
    *hi = e.hi;
    if (rect_none(&r)) {
        *at = (SunRect){0, 0, 0, 0};
        return false;
    }
    *at = (SunRect){r.x0 - l->win.x0, r.y0 - l->win.y0, r.x1 - l->win.x0, r.y1 - l->win.y0};
    return true;
}

static void sun_seen(SunPlan *pl, const SunSplit *p, uint32_t sp, const SunRect *win, bool cells)
{
    memcpy(pl->look.ax, p->ax, sizeof(pl->look.ax));
    memcpy(pl->look.ay, p->ay, sizeof(pl->look.ay));
    memcpy(pl->look.az, p->az, sizeof(pl->look.az));
    pl->look.fx = p->fx;
    pl->look.fy = p->fy;
    pl->look.z_ref = p->z_ref;
    pl->look.win = *win;
    __atomic_load(&g_reach[0], &pl->reach[0], __ATOMIC_RELAXED);
    __atomic_load(&g_reach[1], &pl->reach[1], __ATOMIC_RELAXED);
    if (!cells || !(pl->reach[0] > 0.0f && pl->reach[0] < 1e4f && pl->reach[1] >= pl->reach[0] && pl->reach[1] < 1e5f)) {
        return;
    }
    for (uint32_t i = 0; i < SUN_ASKED; i++) {
        float b[7];
        for (uint32_t d = 0; d < 6u; d++) {
            __atomic_load(&g_want[i][d], &b[d], __ATOMIC_RELAXED);
        }
        b[6] = root(b[3] * b[3] + b[4] * b[4] + b[5] * b[5]);
        if (!(b[6] > 0.0f && b[6] < 1e5f && fabs_(b[0]) + fabs_(b[1]) + fabs_(b[2]) < 1e7f && b[3] >= 0.0f && b[4] >= 0.0f && b[5] >= 0.0f)) {
            continue;
        }
        SunSeen *const o = &pl->seen[pl->nseen++];
        o->hid = 0;
        memcpy(o->box, b, sizeof(o->box));
        for (uint32_t k = 0; k < 2u; k++) {
            o->hid |= sun_hides(p, sp, win, b, pl->reach[k]) ? 1u << k : 0u;
        }
    }
}

static void sun_list(uint64_t shadow, const SpScene *s, uint32_t sp)
{
    SunSplit *p = &g_kp.split[sp];
    const UArr cmds = arr(shadow + SH_CMDS);
    const uint32_t tail = g_pl.tail, mode = g_kp.mode;
    SunWin w;
    if (tail - __atomic_load_n(&g_pl.head, __ATOMIC_ACQUIRE) >= PL_MAX || cmds.num <= 0 || cmds.num > (int32_t)LIST_MAX ||
        !win_read(shadow, &w)) { /* it goes as it is, and the store has missed a frame */
        p->valid = false;
        g_kp.w_away++;
        return;
    }
    int32_t ox = 0, oy = 0;
    const bool room = g_o2n_sunc_long && __atomic_load_n(&g_room_ready, __ATOMIC_ACQUIRE) && (mode == SUN_ON || mode == SUN_CHECK_MISS); /* (sf446) SUN_CHECK_ALL sets the store against the engine's own map */
    if (room != p->room) {
        p->room = room;
        p->valid = false; /* flattened depths and true ones never in one store */
        p->last_new = 0;
        p->rest = 0;
    }
    const bool on = win_follows(p, &w, &ox, &oy);
    if (!on) {
        if (p->rest && (int32_t)(p->rest - g_kp.call) > 0) {
            p->valid = false;
            g_kp.w_rest++;
            return;
        }
        if (p->last_new && g_kp.call - p->last_new < 6u) { /* two views by turns, or a light that turns: not worth it */
            p->rest = g_kp.call + 240u;
            p->valid = false;
            g_kp.w_rest++;
            return;
        }
        p->rest = 0;
        p->last_new = g_kp.call;
        p->fx = w.tx - (float)floor_i(w.tx + 0.5f);
        p->fy = w.ty - (float)floor_i(w.ty + 0.5f);
        ox = -floor_i(w.tx + 0.5f);
        oy = -floor_i(w.ty + 0.5f);
        memcpy(p->ax, w.ax, sizeof(p->ax));
        memcpy(p->ay, w.ay, sizeof(p->ay));
        memcpy(p->az, w.az, sizeof(p->az));
        p->z_ref = w.z0;
        p->nghost = 0;
        p->nowed = 0;
        p->prev = 0;
        for (uint32_t i = 0; i < g_kp.top; i++) {
            g_kept[i].in[sp] = 0;
        }
        g_kp.w_fresh++;
        p->valid = true; /* for kp_ghost: nothing is in the store, so it adds nothing */
    }
    const SunRect win = {ox, oy, ox + w.size, oy + w.size};
    const float dz = w.z0 - p->z_ref;
    /* who is in the list, and what the engine would draw of each */
    uint32_t nmet = 0;
    const uint32_t n = (uint32_t)cmds.num;
    for (uint32_t i = 0; i < n; i++) {
        const uint64_t e = cmds.data + (uint64_t)VIS_BYTES * i;
        const int32_t id = rd32s(e + 0x14);
        const uint32_t c = id >= 0 && id < s->proxies.num ? kp_at(s, (uint32_t)id) : KP_NONE;
        g_kp_slot[i] = (uint16_t)c;
        g_kp_keep[i] = 0;
        if (c == KP_NONE) {
            continue;
        }
        Kept *k = &g_kept[c];
        if (k->call != g_kp.call) {
            k->call = g_kp.call;
            k->act = ACT_GAME;
            k->some = 0;
            k->seen = 0;
            k->now = 0;
            g_kp_met[nmet++] = (uint16_t)c;
        }
        uint64_t v[4];
        const uint64_t key = rd64(e + 8), sig = cmd_sig(rd64(e), key, rd32s(e + 0x1c), v);
        g_kp.w_tris += (uint64_t)(uint32_t)v[2] * (v[2] >> 32);
        /* without a pixel shader the depths are the vertices' alone; no triangles or instances: an indirect draw */
        if ((uint32_t)(key >> 32) == NO_PIXEL_SHADER && (uint32_t)v[2] && v[2] >> 32 && vs_still((uint32_t)key, k->good)) {
            g_kp_keep[i] = 1;
            k->some = 1;
            k->now += sig;
        }
    }
    /* what lies in the store and must go: not to be kept any more, or drawn otherwise now (another level of detail) */
    for (uint32_t j = 0; j < nmet; j++) {
        Kept *k = &g_kept[g_kp_met[j]];
        const bool keep = k->some && (int32_t)(k->free_at - g_kp.frame) <= 0;
        k->act = keep ? ACT_DRAW : ACT_GAME;
        if (k->in[sp] && (!keep || k->s[sp].sig != k->now)) {
            kp_ghost(k, sp);
        }
    }
    /* in the store and not in the list: outside the window it is forgotten; inside, the engine left it out because the cascade's
       volume does not reach it (then nothing that is seen can lie in its shadow), or for a reason of its own (small, far away,
       hidden): then it goes */
    uint32_t nout = 0;
    const uint32_t np = rd32(shadow + SH_PLANES + 0x70u);
    const uint64_t more = rd64(shadow + SH_PLANES + 0x60u);
    const float *planes = (const float *)(uintptr_t)(more ? more : shadow + SH_PLANES);
    for (uint32_t i = 0; i < g_kp.top; i++) {
        Kept *k = &g_kept[i];
        if (!k->used || !k->in[sp] || k->call == g_kp.call) {
            continue;
        }
        if (!rect_meet(&k->s[sp].at, &win)) {
            k->in[sp] = 0;
        } else if (g_kp.strict || vol_has(&w, planes, np <= 32u ? np : 0u, k->bounds)) {
            kp_ghost(k, sp);
        } else {
            g_kp_out[nout++] = (uint16_t)i;
        }
    }
    /* the places the store has nothing sound for */
    SunPlan *pl = &g_pl.plan[tail % PL_MAX];
    memset(pl, 0, sizeof(*pl));
    uint32_t nclear = 0;
    if (!on) {
        pl->clear[nclear++] = win;
    } else {
        const SunRect old = {p->ox, p->oy, p->ox + p->size, p->oy + p->size};
        SunRect rest = win;
        if (ox > p->ox) {
            rest.x1 = old.x1;
            rect_add(pl->clear, 0, &nclear, SUN_CLEARS, (SunRect){old.x1, win.y0, win.x1, win.y1});
        } else if (ox < p->ox) {
            rest.x0 = old.x0;
            rect_add(pl->clear, 0, &nclear, SUN_CLEARS, (SunRect){win.x0, win.y0, old.x0, win.y1});
        }
        if (oy > p->oy) {
            rect_add(pl->clear, 0, &nclear, SUN_CLEARS, (SunRect){rest.x0, old.y1, rest.x1, win.y1});
        } else if (oy < p->oy) {
            rect_add(pl->clear, 0, &nclear, SUN_CLEARS, (SunRect){rest.x0, win.y0, rest.x1, old.y0});
        }
        for (uint32_t i = 0; i < p->nghost; i++) {
            rect_add(pl->clear, 0, &nclear, SUN_CLEARS, rect_cut(&p->ghost[i], &win));
        }
        for (uint32_t i = 0; i < p->nowed; i++) { /* (sf424) */
            rect_add(pl->clear, 0, &nclear, SUN_CLEARS, rect_cut(&p->owed[i], &win));
        }
    }
    p->nghost = 0;
    pl->split = (uint8_t)sp;
    pl->mode = (uint8_t)mode;
    pl->room = room;
    pl->vx = w.vx;
    pl->vy = w.vy;
    pl->size = w.size;
    pl->ox = ox;
    pl->oy = oy;
    sun_planes(pl, p, planes, np);
    p->nowed = 0;
    if (on && nclear) {
        if (g_o2n_sunc_lazy && g_o2n_sunc_put && mode == SUN_ON && !g_kp.strict && !sun_near(pl, pl->clear, nclear)) {
            memcpy(p->owed, pl->clear, nclear * sizeof(SunRect));
            p->nowed = nclear;
            nclear = 0;
            g_kp.w_owed++;
            g_o2n_sunc_lazy_n[0]++;
        } else {
            g_kp.w_paid++;
            g_o2n_sunc_lazy_n[1]++;
        }
    }
    uint32_t ncopy = nclear;
    memcpy(pl->copy, pl->clear, nclear * sizeof(SunRect));
    g_kp.seq = g_kp.seq + 1u < SUN_SEQ_MOST ? g_kp.seq + 1u : 1u;
    pl->seq = g_kp.seq;
    pl->prev = p->prev;
    pl->nclear = (uint8_t)nclear;
    const uint32_t cull = g_kp.cull;
    if (cull) {
        pl->cells = 1;
        pl->count = cull == SUN_CULL_CHECK;
        pend_next(p, sp, pl);
    }
    /* who can stay out, who goes into the store this time */
    const float step = NEAR_CM * w.zl;
    /* (sf446) The depths the store's casters are drawn over. In the runtime's own map what is flattened lies a whole range before the near plane, and what is cut one behind the far one: that is seen only when the window has gone as far. */
    const float first = room ? -SUN_BEFORE : 0.0f, last = room ? SUN_SPAN - SUN_BEFORE : 1.0f;
    const float nearer = room ? 0.9f * SUN_BEFORE : step, further = room ? 0.9f * (last - 1.0f) : step;
    for (uint32_t j = 0; j < nmet; j++) {
        Kept *k = &g_kept[g_kp_met[j]];
        if (k->act == ACT_GAME) {
            continue; /* the game's own draw, after the copies */
        }
        KeptIn *e = &k->s[sp];
        bool redo = k->in[sp] != 1u;
        if (redo) {
            kp_extent(k, p, e);
            g_kp.w_new++;
        } else if (e->hi + e->dz_hi + BIAS_MOST > last && e->dz_hi - dz > further) {
            redo = true;
            g_kp.w_cut++;
        } else {
            const float flat = e->hi > first - e->dz_lo ? e->hi : first - e->dz_lo; /* the furthest depth it may have in the store */
            redo = e->lo + e->dz_lo < first && dz - e->dz_lo > nearer && flat + dz + BIAS_MOST > w.quiet;
            g_kp.w_flat += redo;
        }
        if (redo) {
            k->in[sp] = 1;
            e->sig = k->now;
            e->dz_lo = e->dz_hi = dz;
            rect_add(pl->copy, nclear, &ncopy, SUN_COPIES, rect_cut(&e->at, &win));
            continue;
        }
        bool meet = false;
        for (uint32_t i = 0; i < nclear && !meet; i++) {
            meet = rect_meet(&e->at, &pl->clear[i]);
        }
        if (meet) {
            e->dz_lo = dz < e->dz_lo ? dz : e->dz_lo;
            e->dz_hi = dz > e->dz_hi ? dz : e->dz_hi;
        } else {
            k->act = ACT_SKIP;
        }
    }
    /* what the engine left out has lost what is emptied of it */
    for (uint32_t j = 0; j < nout; j++) {
        Kept *k = &g_kept[g_kp_out[j]];
        for (uint32_t i = 0; i < nclear && k->in[sp] == 1u; i++) {
            if (rect_meet(&k->s[sp].at, &pl->clear[i])) {
                k->in[sp] = 2;
            }
        }
    }
    /* the list again: without the ones left out; the store's come first in it */
    uint32_t out = 0, ns = 0, skipped = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t c = g_kp_slot[i];
        uint32_t act = c == KP_NONE || !g_kp_keep[i] ? (uint32_t)ACT_GAME : g_kept[c].act;
        const uint64_t e = cmds.data + (uint64_t)VIS_BYTES * i;
        const uint64_t cmd = rd64(e);
        const uint32_t insts = rd32(cmd + CM_INSTANCES), tris = rd32(cmd + CM_PRIMS) * insts;
        if (act == ACT_SKIP) {
            skipped++;
            g_kp.w_tris_kept += tris;
            if (mode == SUN_ON) {
                if (i + 1u != n || out) {
                    continue;
                }
                act = ACT_DRAW; /* the replay begins at the pass's first draw, and the dynamic meshes may come to none */
            }
        }
        if (act == ACT_GAME && cull) {
            Kept *k = c == KP_NONE ? NULL : &g_kept[c];
            if (cull == SUN_CULL_ALL && k) {
                k->seen = 2u;
            } else if (k && !k->seen) {
                const uint64_t t0 = armGetSystemTick();
                k->seen = sun_hides(p, sp, &win, k->bounds, k->good ? GROW_CM : GROW_WPO_CM) ? 2u : 1u;
                g_kp.w_ticks_hide += armGetSystemTick() - t0;
            }
            const bool hid = cull == SUN_CULL_ALL || (k && k->seen == 2u);
            g_kp.w_lst++;
            g_kp.w_lst_hid += hid;
            g_kp.w_tris_hid += hid ? tris : 0u;
            if (hid == (cull != SUN_CULL_CHECK)) {
                if (i + 1u != n || out) {
                    continue;
                }
                pl->count = 0; /* a pass has to have a draw: this one, whether hidden or not */
            }
        }
        const uint64_t to = cmds.data + (uint64_t)VIS_BYTES * out;
        if (to != e) {
            memcpy((void *)(uintptr_t)to, (const void *)(uintptr_t)e, VIS_BYTES);
        }
        int32_t *bucket = (int32_t *)(uintptr_t)(to + 0x1c);
        if (act == ACT_GAME) {
            if (*bucket != -1) {
                *bucket ^= 0x40000000; /* the engine makes one draw of neighbours with the same one: never across kinds */
            }
            g_kp.w_tris_game += tris;
        } else {
            g_kp_sort[ns++] = (SunSort){rd64(to + 8), act == ACT_SKIP, *bucket, out};
            if (act == ACT_SKIP) {
                pl->more += insts;
                if (*bucket != -1) {
                    *bucket ^= 0x20000000;
                }
            } else {
                pl->insts += insts;
            }
        }
        out++;
    }
    sort_up(g_kp_sort, ns);
    for (uint32_t i = 0; i < ns; i++) { /* the engine sorts by these: its own are hashes */
        *(uint64_t *)(uintptr_t)(cmds.data + (uint64_t)VIS_BYTES * g_kp_sort[i].i + 8) = 1u + i;
    }
    *(int32_t *)(uintptr_t)(shadow + SH_CMDS + 8) = (int32_t)out;
    pl->ncopy = (uint8_t)ncopy;
    pl->dz = dz;
    pl->quiet = w.quiet;
    pl->slack = step + 2.0f / 65535.0f;
    sun_seen(pl, p, sp, &win, cull != 0u); /* (sf428) */
    g_kp.mark = pl->seq;
    p->prev = pl->seq;
    p->size = w.size;
    p->vx = w.vx;
    p->vy = w.vy;
    p->ox = ox;
    p->oy = oy;
    __atomic_store_n(&g_pl.tail, tail + 1u, __ATOMIC_RELEASE);
    g_kp.w_calls++;
    g_kp.w_list += n;
    g_kp.w_kept += skipped;
    g_kp.w_drawn += ns;
    g_kp.w_game += out - ns;
    g_kp.w_clears += nclear;
}

/* Another scene, or the first: whether its arrays are where they should be. */
static bool sun_layout(uint64_t scene, uint64_t shadow, const SpScene *s)
{
    if (!readable(scene, 0x1000) || s->prims.num <= 0 || !arr_ok(&s->prims, 8, 1 << 17) || !arr_ok(&s->xforms, 0x40, 1 << 17) ||
        !arr_ok(&s->proxies, 8, 1 << 17) || !arr_ok(&s->bounds, BOUNDS_BYTES, 1 << 17) || !arr_ok(&s->comps, 4, 1 << 17)) {
        return false;
    }
    const UArr cmds = arr(shadow + SH_CMDS);
    if (!arr_ok(&cmds, VIS_BYTES, 1 << 16)) {
        return false;
    }
    for (int32_t i = 0; i < cmds.num; i++) { /* every command one of a primitive of the scene */
        const uint64_t e = cmds.data + (uint64_t)VIS_BYTES * (uint32_t)i;
        const int32_t id = rd32s(e + 0x14);
        if (id < -1 || id >= s->prims.num || !readable(rd64(e), CMD_BYTES) ||
            (id >= 0 && (!readable(rd64(s->proxies.data + 8ull * (uint32_t)id), 0x40) ||
                         rd64(rd64(s->prims.data + 8ull * (uint32_t)id) + 8u) != rd64(s->proxies.data + 8ull * (uint32_t)id)))) {
            return false;
        }
    }
    return true;
}

/* The render thread, before the engine's own setup of one of the sun's cascades. */
static void sun_cascade(uint64_t shadow, uint64_t renderer, int32_t split)
{
    const uint32_t sw = g_o2n_sunc_on, mode = sw & 3u;
    g_kp.call++;
    g_kp.mark = 0;
    const uint32_t fail = __atomic_load_n(&g_pl.fail, __ATOMIC_ACQUIRE);
    if (!mode || sw > (SUN_STRICT | 3u) || g_kp.layout == 2u || !__atomic_load_n(&g_pl.ready, __ATOMIC_ACQUIRE) ||
        fail != g_kp.fail_seen) {
        if (fail != g_kp.fail_seen) {
            g_kp.fails += g_kp.fails < FAILS_MOST;
            g_kp.fail_call = g_kp.call;
        }
        g_kp.fail_seen = fail;
        for (uint32_t i = 0; i < SUN_SPLITS; i++) {
            g_kp.split[i].valid = false;
        }
        if (g_kp.fails >= FAILS_MOST && g_o2n_sunc_on && !g_kp.pause) {
            /* Something keeps going wrong here: without the cache every picture is right. (sf185) For a while, not for the rest of
               the game: it lies in what a scene draws (exp326: seven seconds of the first one cost all the others the cache). */
            g_kp.pauses++;
            g_kp.pause = g_kp.pauses < PAUSES_MOST ? PAUSE_CALLS << imin((int32_t)g_kp.pauses - 1, 4) : 0u;
            O2N_ERR("NVN: gpu_sun_cache: %u plans could not be carried out: off for %u cascades (time %u)", g_kp.fails, g_kp.pause,
                    g_kp.pauses);
            g_kp.fails = 0;
            if (!g_kp.pause) {
                g_o2n_sunc_on = 0;
                O2N_ERR("NVN: gpu_sun_cache: off for good");
            }
        }
        return;
    }
    if (g_kp.pause) { /* the stores hold nothing since */
        g_kp.pause--;
        return;
    }
    if (g_kp.fails && g_kp.call - g_kp.fail_call > FAILS_FORGET) {
        g_kp.fails = 0; /* it went well for long enough */
    }
    const uint64_t t0 = armGetSystemTick();
    const uint64_t scene = rd64(renderer + RN_SCENE);
    const SpScene s = {arr(scene + SC_PRIMS), arr(scene + SC_XFORMS), arr(scene + SC_PROXIES), arr(scene + SC_BOUNDS),
                       arr(scene + SC_COMPS)};
    if (scene != g_kp.scene) {
        if (g_kp.scene && ++g_kp.elsewhere < 8u) {
            return; /* a picture of another scene in between */
        }
        if (!sun_layout(scene, shadow, &s)) {
            if (!g_kp.scene || g_kp.elsewhere > 600u) {
                g_kp.layout = 2;
                O2N_ERR("NVN: gpu_sun_cache: the engine's lists are not where they were found: off");
            }
            return;
        }
        g_kp.layout = 1;
        kp_reset();
        g_kp.scene = scene;
        g_kp.last_split = split;
    }
    g_kp.elsewhere = 0;
    g_kp.mode = mode;
    const uint32_t cull = g_sun.gather && __atomic_load_n(&g_cells.cells, __ATOMIC_ACQUIRE) ? g_o2n_sunc_cull : 0u;
    if (cull && !g_kp.cull) { /* the cells have missed what came in between */
        for (uint32_t i = 0; i < SUN_SPLITS; i++) {
            g_kp.split[i].valid = false;
        }
    }
    g_kp.cull = cull <= SUN_CULL_ALL ? cull : 0u;
    g_kp.strict = mode != SUN_ON && (sw & SUN_STRICT);
    const int32_t n = s.prims.num;
    if (n <= 0 || s.xforms.num != n || s.proxies.num != n || s.bounds.num != n || s.comps.num != n) {
        for (uint32_t i = 0; i < SUN_SPLITS; i++) {
            g_kp.split[i].valid = false;
        }
        return;
    }
    if (split <= g_kp.last_split) {
        g_kp.frame++;
        kp_frame(&s);
        g_kp.w_ticks_frame += armGetSystemTick() - t0;
    }
    g_kp.last_split = split;
    if ((uint32_t)split < SUN_SPLITS) {
        sun_list(shadow, &s, (uint32_t)split);
    }
    g_kp.w_ticks += armGetSystemTick() - t0;
}

const SunPlan *o2n_sun_plan_take(uint32_t seq)
{
    static SunPlan taken; /* the replay's */
    uint32_t h = g_pl.head;
    const uint32_t t = __atomic_load_n(&g_pl.tail, __ATOMIC_ACQUIRE);
    bool got = false;
    for (uint32_t i = h; i != t && !got; i++) {
        if (g_pl.plan[i % PL_MAX].seq == seq) {
            taken = g_pl.plan[i % PL_MAX];
            g_pl.used |= 1u << (i % PL_MAX);
            got = true;
        }
    }
    /* numbers start again at 1 after SUN_SEQ_MOST - 1: how much older a plan is counts round that circle */
    while (h != t && ((g_pl.used >> (h % PL_MAX) & 1u) ||
                      ((seq - g_pl.plan[h % PL_MAX].seq) & (SUN_SEQ_MOST - 1u)) - 7u < SUN_SEQ_MOST / 2u)) {
        g_pl.used &= ~(1u << (h % PL_MAX));
        h++;
    }
    __atomic_store_n(&g_pl.head, h, __ATOMIC_RELEASE);
    return got ? &taken : NULL;
}

bool o2n_sun_foot(const SunPlan *p, int32_t band[SUN_BANDS][2])
{
    float v[2][SUN_PLANES + 5u][2] = {{{0.0f, 0.0f}, {(float)p->size, 0.0f}, {(float)p->size, (float)p->size}, {0.0f, (float)p->size}}};
    uint32_t n = 4, at = 0, sides = 0;
    for (uint32_t i = 0; i < p->nplanes && n; i++) { /* the window's square, cut by one line after the other */
        if (!(p->sides >> i & 1u)) {
            continue;
        }
        sides++;
        const float x = p->plane[i][0], y = p->plane[i][1];
        const float w = p->plane[i][3] - x * (float)p->ox - y * (float)p->oy + SUN_GROW * root(x * x + y * y);
        uint32_t m = 0;
        for (uint32_t k = 0; k < n; k++) {
            const float *const a = v[at][k], *const b = v[at][(k + 1u) % n];
            const float da = x * a[0] + y * a[1] - w, db = x * b[0] + y * b[1] - w;
            if (da <= 0.0f && m < SUN_PLANES + 5u) {
                memcpy(v[at ^ 1u][m++], a, sizeof(v[0][0]));
            }
            if ((da <= 0.0f) != (db <= 0.0f) && m < SUN_PLANES + 5u) {
                const float t = da / (da - db);
                v[at ^ 1u][m][0] = a[0] + (b[0] - a[0]) * t;
                v[at ^ 1u][m++][1] = a[1] + (b[1] - a[1]) * t;
            }
        }
        n = m;
        at ^= 1u;
    }
    if (sides < 3u || p->size <= 0) {
        return false;
    }
    const int32_t rows = (p->size + (int32_t)SUN_BANDS - 1) / (int32_t)SUN_BANDS;
    for (uint32_t i = 0; i < SUN_BANDS; i++) {
        const float y0 = (float)((int32_t)i * rows), y1 = y0 + (float)rows;
        float x0 = (float)p->size, x1 = 0.0f;
        for (uint32_t k = 0; k < n; k++) {
            const float *a = v[at][k], *b = v[at][(k + 1u) % n];
            if (a[1] > b[1]) {
                const float *const c = a;
                a = b;
                b = c;
            }
            if (b[1] < y0 || a[1] > y1) {
                continue;
            }
            /* the edge's part in the band: its ends' x */
            const float d = b[1] - a[1], s = d > 1.0e-6f ? (b[0] - a[0]) / d : 0.0f;
            const float e[2] = {a[1] >= y0 || d <= 1.0e-6f ? a[0] : a[0] + (y0 - a[1]) * s,
                                b[1] <= y1 || d <= 1.0e-6f ? b[0] : a[0] + (y1 - a[1]) * s};
            for (uint32_t j = 0; j < 2u; j++) {
                x0 = e[j] < x0 ? e[j] : x0;
                x1 = e[j] > x1 ? e[j] : x1;
            }
        }
        int32_t l = floor_i(x0) & ~7, r = (floor_i(x1) + 8) & ~7;
        l = l < 0 ? 0 : l;
        r = r > p->size ? p->size : r;
        band[i][0] = l < r ? l : 0;
        band[i][1] = l < r ? r : 0;
    }
    return true;
}

void o2n_suncache_who(uint32_t sp, int32_t x, int32_t y)
{
    const SunSplit *p = &g_kp.split[sp % SUN_SPLITS];
    uint32_t told = 0;
    for (uint32_t i = 0; i < g_kp.top && told < 8u; i++) { /* the render thread's table as it is: a torn entry is no matter */
        const Kept *k = &g_kept[i];
        KeptIn e;
        if (!k->used) {
            continue;
        }
        kp_extent(k, p, &e);
        if (x < e.at.x0 || x >= e.at.x1 || y < e.at.y0 || y >= e.at.y1) {
            continue;
        }
        told++;
        const KeptIn *s = &k->s[sp % SUN_SPLITS];
        O2N_INFO("NVN: sun cache check:   there: caster %u, component %u, %s%s, state %u, last listed %u calls ago; texels %d,%d to "
                 "%d,%d, depths %d to %d steps (stored as %d,%d to %d,%d, drawn at %d to %d)",
                 i, k->comp, k->good ? "good" : "moves vertices", k->moves ? ", movable" : "", k->in[sp % SUN_SPLITS],
                 g_kp.call - k->call, e.at.x0, e.at.y0, e.at.x1, e.at.y1, (int)(e.lo * 65535.0f), (int)(e.hi * 65535.0f), s->at.x0,
                 s->at.y0, s->at.x1, s->at.y1, (int)(s->dz_lo * 65535.0f), (int)(s->dz_hi * 65535.0f));
    }
}

void o2n_sun_cells_set(const float *cells)
{
    for (uint32_t i = 0; i < SUN_SPLITS; i++) {
        __atomic_store_n(&g_cells.done[i], 0u, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&g_cells.cells, cells, __ATOMIC_RELEASE);
}

void o2n_sun_cells_done(uint32_t split, uint32_t seq)
{
    __atomic_store_n(&g_cells.done[split % SUN_SPLITS], seq, __ATOMIC_RELEASE);
}

void o2n_sun_plan_fail(void)
{
    __atomic_store_n(&g_pl.fail, g_pl.fail + 1u, __ATOMIC_RELEASE);
}

void o2n_sun_plan_ready(bool yes)
{
    __atomic_store_n(&g_pl.ready, yes ? 1u : 0u, __ATOMIC_RELEASE);
}

/* The frame pacing window's line (service thread; the counts are the render thread's, and a frame more or less in them is no
   matter). */
void o2n_suncache_window_log(uint32_t frames)
{
    if (g_sun.mode < 2u || !frames || !(g_kp.w_calls + g_kp.w_away + g_kp.w_rest)) {
        return;
    }
#define PER10(v) (unsigned long)((v) * 10u / frames / 10u), (unsigned long)((v) * 10u / frames % 10u)
    O2N_INFO_LONG("frame pacing: sun cache: a frame: %lu.%lu cascades with a plan, %lu.%lu draws in their lists, %lu.%lu left out, "
                  "%lu.%lu into the stores (casters: %lu.%lu new, %lu.%lu for the near end, %lu.%lu for the far), %lu.%lu the game's; %lu thousand triangles, %lu left out, %lu the game's; %lu.%lu "
                  "places emptied; in all %u fresh starts, %u lists at rest, %u away, %u casters moved, %u gone, %u ghosts, %u "
                  "without a place; %u casters known; %lu us a frame on the render thread (%lu of them the casters' check)",
                  PER10((uint64_t)g_kp.w_calls), PER10((uint64_t)g_kp.w_list), PER10((uint64_t)g_kp.w_kept),
                  PER10((uint64_t)g_kp.w_drawn), PER10((uint64_t)g_kp.w_new), PER10((uint64_t)g_kp.w_flat),
                  PER10((uint64_t)g_kp.w_cut), PER10((uint64_t)g_kp.w_game), (unsigned long)(g_kp.w_tris / frames / 1000u),
                  (unsigned long)(g_kp.w_tris_kept / frames / 1000u), (unsigned long)(g_kp.w_tris_game / frames / 1000u),
                  PER10((uint64_t)g_kp.w_clears), g_kp.w_fresh, g_kp.w_rest, g_kp.w_away, g_kp.w_moved, g_kp.w_gone,
                  g_kp.w_ghosts, g_kp.w_full, g_kp.in_use, (unsigned long)(g_kp.w_ticks * 625u / 12000u / frames),
                  (unsigned long)(g_kp.w_ticks_frame * 625u / 12000u / frames));
    if (g_kp.cull) {
        O2N_INFO_LONG("frame pacing: sun cull%s: a frame: %lu.%lu skinned casters, %lu.%lu of them hidden from the sun, %lu.%lu of "
                      "another kind; %lu.%lu draws in the lists, %lu.%lu of them hidden (%lu thousand triangles); %lu.%lu casters in a "
                      "place not known yet; %lu us a frame to find out",
                      g_kp.cull == SUN_CULL_CHECK ? " (its check: only the hidden ones are drawn)"
                      : g_kp.cull == SUN_CULL_ALL ? " (every moving caster left out, to measure)" : "",
                      PER10((uint64_t)g_kp.w_dyn), PER10((uint64_t)g_kp.w_dyn_hid), PER10((uint64_t)g_kp.w_dyn_other),
                      PER10((uint64_t)g_kp.w_lst), PER10((uint64_t)g_kp.w_lst_hid),
                      (unsigned long)(g_kp.w_tris_hid / frames / 1000u), PER10((uint64_t)g_kp.w_open),
                      (unsigned long)(g_kp.w_ticks_hide * 625u / 12000u / frames));
    }
    g_kp.w_dyn = g_kp.w_dyn_hid = g_kp.w_dyn_other = g_kp.w_lst = g_kp.w_lst_hid = g_kp.w_open = 0;
    g_kp.w_tris_hid = g_kp.w_ticks_hide = 0;
#undef PER10
    g_kp.w_calls = g_kp.w_fresh = g_kp.w_rest = g_kp.w_list = g_kp.w_kept = g_kp.w_drawn = g_kp.w_game = g_kp.w_clears = 0;
    g_kp.w_ghosts = g_kp.w_moved = g_kp.w_gone = g_kp.w_full = g_kp.w_away = g_kp.w_new = g_kp.w_cut = g_kp.w_flat = 0;
    g_kp.w_tris = g_kp.w_tris_kept = g_kp.w_tris_game = g_kp.w_ticks = g_kp.w_ticks_frame = 0;
}

/* --- the wrap ------------------------------------------------------------------------------------------------------------- */

/* A whole-scene shadow of a directional light: a cascade of the sun's. */
static inline bool sun_is(uint64_t shadow)
{
    return (rd32(shadow + SH_FLAGS) & 0x50u) == 0x50u && rd32s(shadow + SH_SPLIT) >= 0;
}

/* gpu_sun_cull: the skinned casters the engine is about to build meshes for, those left out put behind the others; how many it
   should see. */
static int32_t sun_cull(const SpScene *s, uint32_t sp, const UArr *d)
{
    static uint64_t out[DYN_MAX]; /* the render thread's */
    const uint64_t t0 = armGetSystemTick();
    const SunSplit *p = &g_kp.split[sp];
    const SunRect win = {p->ox, p->oy, p->ox + p->size, p->oy + p->size};
    uint64_t *v = (uint64_t *)(uintptr_t)d->data;
    int32_t in = 0;
    uint32_t nout = 0;
    for (int32_t i = 0; i < d->num; i++) {
        const uint64_t info = v[i], proxy = rd64(info + IN_PROXY);
        const uint32_t at = rd32(info + IN_INDEX);
        bool hid = false;
        if (at < (uint32_t)s->proxies.num && rd64(s->proxies.data + 8ull * at) == proxy && rd64(proxy) == g_sun.skinned) {
            hid = g_kp.cull == SUN_CULL_ALL || sun_hides(p, sp, &win, kp_box(s, at), GROW_CM);
        } else {
            hid = g_kp.cull == SUN_CULL_ALL;
            g_kp.w_dyn_other++;
        }
        g_kp.w_dyn_hid += hid;
        if (hid == (g_kp.cull != SUN_CULL_CHECK)) {
            out[nout++] = info;
        } else {
            v[in++] = info;
        }
    }
    memcpy(v + in, out, nout * sizeof(*v));
    g_kp.w_dyn += (uint32_t)d->num;
    g_kp.w_ticks_hide += armGetSystemTick() - t0;
    return in;
}

/* The game's render thread, in place of FProjectedShadowInfo::GatherDynamicMeshElements, which ends with the function below. */
static void sun_gather(uint64_t shadow, uint64_t renderer, uint64_t light, uint64_t views, uint64_t indices, uint64_t vertices,
                       uint64_t reads)
{
    int32_t was = 0, now = 0;
    if (g_sun.mode >= 2u && sun_is(shadow)) {
        const int32_t split = rd32s(shadow + SH_SPLIT);
        sun_cascade(shadow, renderer, split);
        g_kp.planned = shadow;
        const UArr d = arr(shadow + SH_DSUBJ);
        if (g_kp.mark && g_kp.cull && d.num > 0 && d.num <= (int32_t)DYN_MAX) {
            const uint64_t scene = rd64(renderer + RN_SCENE);
            const SpScene s = {arr(scene + SC_PRIMS), arr(scene + SC_XFORMS), arr(scene + SC_PROXIES), arr(scene + SC_BOUNDS),
                               arr(scene + SC_COMPS)};
            was = d.num;
            now = sun_cull(&s, (uint32_t)split, &d);
            *(int32_t *)(uintptr_t)(shadow + SH_DSUBJ + 8) = now;
        }
    }
    g_sun.gather(shadow, renderer, light, views, indices, vertices, reads);
    if (was != now) { /* all of them again, for whoever asks later */
        *(int32_t *)(uintptr_t)(shadow + SH_DSUBJ + 8) = was;
    }
    g_kp.planned = 0;
}

/* The game's render thread, in place of FProjectedShadowInfo::SetupMeshDrawCommandsForShadowDepth. */
static void sun_setup(uint64_t shadow, uint64_t renderer, uint64_t pass_ub)
{
    if (sun_is(shadow)) {
        const int32_t split = rd32s(shadow + SH_SPLIT);
        if (g_sun.mode >= 2u) {
            if (g_kp.planned != shadow) {
                sun_cascade(shadow, renderer, split);
            }
            if (g_kp.mark) { /* not before: the function above takes the matrix into the depth pass's view */
                *(uint32_t *)(uintptr_t)(shadow + SH_MARK) = g_kp.mark;
                g_kp.mark = 0;
            }
        } else if (g_sun.mode == 1u && __atomic_load_n(&g_sp.state, __ATOMIC_ACQUIRE) == 1u) {
            sp_call(shadow, renderer, split);
        }
    }
    g_sun.orig(shadow, renderer, pass_ub);
}

/* Boot, before the game: the wrap's target; then (o2n_suncache_set) where the function itself is reached. */
uint64_t o2n_suncache_target(void)
{
    return (uint64_t)(uintptr_t)sun_setup;
}

void o2n_suncache_set(uint32_t mode, uint64_t orig)
{
    g_sun.mode = orig ? mode : 0u;
    g_sun.orig = (SetupFn)(uintptr_t)orig;
    g_o2n_sunc_on = g_sun.mode == 3u ? SUN_ON : 0u;
}

/* The same for gpu_sun_cull (mode: 0 off, 1 loaded, 2 on); skinned: where FSkeletalMeshSceneProxy's function table lies. */
uint64_t o2n_suncull_target(void)
{
    return (uint64_t)(uintptr_t)sun_gather;
}

void o2n_suncull_set(uint32_t mode, uint64_t orig, uint64_t skinned)
{
    g_sun.gather = mode ? (GatherFn)(uintptr_t)orig : NULL;
    g_sun.skinned = skinned;
    g_o2n_sunc_cull = mode == 2u && orig ? SUN_CULL_ON : 0u;
}

bool o2n_suncull_wanted(void)
{
    return g_sun.mode >= 2u && g_sun.gather;
}
