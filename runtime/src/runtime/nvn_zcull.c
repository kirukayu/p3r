/*
 * P3R fork (sf180): gpu_zcull_keep, the GPU's coarse depth kept across changes of the depth target. See o2n/zcull.h.
 *
 * The method words are those of NVIDIA's own driver for this GPU (the Switch 1 SDK's nvnCommandBufferSaveZCullData and
 * RestoreZCullData, read from its code) and of Mesa's (nvk_cmd_draw.c):
 *     store:  SET_ZCULL_STORAGE_A..D = first address, address past the end; STORE_ZCULL 0; PIPE_NOP
 *     load:   SET_ZCULL_STORAGE_A..D; SET_Z_CLEAR_VALUE (the later driver does it: tiles that were only cleared are kept as
 *             "cleared", not with the value); LOAD_ZCULL 0
 * The region's size and place are set by deko3d's bind (dkCmdBufBindRenderTargets), which also empties the region when the depth
 * address differs from the last one's; so the store goes before the bind and the load after it.
 *
 * Only the scene's formats (depth with stencil) are stored: shadow maps are drawn once and left. Service thread.
 */

#include <switch.h>

#include <deko3d.h>
#include <string.h>

#include "nvn_priv.h"
#include "o2n/log.h"
#include "o2n/zcull.h"

void o2nCmdBufSetMethod3D(DkCmdBuf obj, uint32_t method, uint32_t value);
/* deko3d's size of a depth target's coarse depth (nvn_dk.c dk_zcull_check): the last word is the storage's bytes. */
extern void _ZN2dk6detail6Device20calcZcullStorageInfoERNS0_16ZcullStorageInfoEjjj13DkImageFormat8DkMsMode(
    DkDevice dev, uint32_t out[7], uint32_t width, uint32_t height, uint32_t depth, DkImageFormat format, DkMsMode ms);

/* The 3D class's methods (their address / 4). */
#define M_PIPE_NOP 0x68Bu
#define M_STORAGE 0x1FAu /* four words */
#define M_STORE 0x519u
#define M_LOAD 0x540u
#define M_CLEAR_REGION 0x4B2u
#define M_DIR_FORMAT 0x36Fu
#define M_Z_CLEAR 0x364u
/* Everything unknown: what deko3d writes for another target. */
#define REGION_UNKNOWN 0x19u

#define ZC_TEX 32u
#define ZC_STORES 4u
#define ZC_NONE 0xFFFFFFFFu
#define FMT_Z24S8 0x35u
#define FMT_ZF32_X24S8 0x36u

typedef struct {
    uint32_t gen;    /* 0: free */
    uint32_t used;   /* the frame it was last bound in */
    uint32_t dir;    /* the direction and format of its last clear, ZC_NONE before one */
    uint32_t clear;  /* that clear's value, a float's bits */
    uint32_t stored; /* the frame its coarse depth was stored in and still holds, 0 none */
    uint32_t by;     /* the queue that stored it: another queue's context does not wait for it */
    int32_t at;      /* its storage, -1 none */
    bool keeps;      /* a format that is stored */
} ZcTex;

typedef struct {
    DkMemBlock mem;
    uint64_t gpu;
    uint32_t bytes;
    uint32_t gen; /* whose it is */
} ZcStore;

typedef struct {
    uint64_t addr; /* the depth target the region belongs to, 0 none yet */
    uint32_t gen;
    uint32_t dir;  /* the direction word the GPU has, ZC_NONE unknown */
    bool sound;    /* nothing wrote that texture behind the region's back since the bind */
    bool empty;    /* the next bind keeps the address but not the texture: the region has to be emptied by hand */
    ZcTex *load;   /* what the bind under way brings back */
} ZcQueue;

volatile uint32_t g_o2n_zc_on;
volatile uint32_t g_o2n_zc_n[5];

static bool g_zc_ready;
static uint32_t g_zc_frame = 1;
static ZcTex g_zc_tex[ZC_TEX];
static ZcStore g_zc_store[ZC_STORES];
static uint32_t g_zc_stores;
static bool g_zc_failed;
static ZcQueue g_zc_q[NVN_MAX_QUEUES];
static uint32_t g_zc_last[5]; /* the counts at the last log line */

void o2n_zc_set(uint32_t mode)
{
    g_zc_ready = mode != 0;
    g_o2n_zc_on = mode == 2u ? 3u : 0u;
    for (uint32_t i = 0; i < NVN_MAX_QUEUES; i++) {
        g_zc_q[i].dir = ZC_NONE;
    }
}

bool o2n_zc_live(void)
{
    return g_zc_ready;
}

static ZcTex *zc_find(uint32_t gen)
{
    for (uint32_t i = 0; i < ZC_TEX; i++) {
        if (g_zc_tex[i].gen == gen && gen) {
            return &g_zc_tex[i];
        }
    }
    return NULL;
}

static ZcTex *zc_tex(const O2nZcTarget *t)
{
    ZcTex *x = zc_find(t->gen);
    if (!x) {
        x = &g_zc_tex[0];
        for (uint32_t i = 1; i < ZC_TEX && x->gen; i++) {
            if (!g_zc_tex[i].gen || g_zc_tex[i].used < x->used) {
                x = &g_zc_tex[i];
            }
        }
        if (x->at >= 0 && x->gen) {
            g_zc_store[x->at].gen = 0;
        }
        memset(x, 0, sizeof(*x));
        x->gen = t->gen;
        x->dir = ZC_NONE;
        x->at = -1;
        x->keeps = t->one && (t->format == FMT_Z24S8 || t->format == FMT_ZF32_X24S8);
    }
    x->used = g_zc_frame;
    return x;
}

/* The texture's storage: one that nobody has and that is large enough, or a new one. The blocks stay until the device goes. */
static bool zc_storage(ZcTex *x, const O2nZcTarget *t)
{
    if (x->at >= 0) {
        return true;
    }
    if (!x->keeps || g_zc_failed) {
        return false;
    }
    uint32_t z[7] = {0};
    _ZN2dk6detail6Device20calcZcullStorageInfoERNS0_16ZcullStorageInfoEjjj13DkImageFormat8DkMsMode(
        g_nvn.dev, z, t->w, t->h, t->layers ? t->layers : 1u, t->dk, DkMsMode_1x);
    const uint32_t need = z[6];
    for (uint32_t i = 0; i < g_zc_stores; i++) {
        ZcStore *s = &g_zc_store[i];
        if (!s->gen && s->bytes >= need) {
            s->gen = x->gen;
            x->at = (int32_t)i;
            return true;
        }
    }
    if (!need || g_zc_stores >= ZC_STORES) {
        return false;
    }
    ZcStore *s = &g_zc_store[g_zc_stores];
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, (need + DK_MEMBLOCK_ALIGNMENT - 1u) & ~(DK_MEMBLOCK_ALIGNMENT - 1u));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    s->mem = o2n_nvn_memblock(&mm);
    if (!s->mem) {
        g_zc_failed = true;
        O2N_ERR("NVN: coarse depth: no memory for a storage of %u bytes; the ones there are stay", need);
        return false;
    }
    memset(dkMemBlockGetCpuAddr(s->mem), 0, dkMemBlockGetSize(s->mem)); /* the GPU stops at a load of anything else than its own */
    s->gpu = dkMemBlockGetGpuAddr(s->mem);
    s->bytes = need;
    s->gen = x->gen;
    x->at = (int32_t)g_zc_stores++;
    O2N_INFO("NVN: coarse depth: storage %u of %u bytes for a %ux%u depth target (format 0x%x; region %ux%u, %u aliquots) "
             "(gpu_zcull_keep)", g_zc_stores, need, t->w, t->h, t->format, z[0], z[1], z[4]);
    return true;
}

static void zc_at(DkCmdBuf cb, const ZcTex *x)
{
    const ZcStore *s = &g_zc_store[x->at];
    const uint64_t end = s->gpu + s->bytes;
    o2nCmdBufSetMethod3D(cb, M_STORAGE, (uint32_t)(s->gpu >> 32));
    o2nCmdBufSetMethod3D(cb, M_STORAGE + 1u, (uint32_t)s->gpu);
    o2nCmdBufSetMethod3D(cb, M_STORAGE + 2u, (uint32_t)(end >> 32));
    o2nCmdBufSetMethod3D(cb, M_STORAGE + 3u, (uint32_t)end);
}

void o2n_zc_before(uint32_t q, DkCmdBuf cb, const O2nZcTarget *t)
{
    ZcQueue *z = &g_zc_q[q];
    static O2nZcTarget was[NVN_MAX_QUEUES]; /* the held target, for the size of its storage */
    if (t->addr == z->addr && t->gen == z->gen) {
        return;
    }
    const uint32_t on = __atomic_load_n(&g_o2n_zc_on, __ATOMIC_RELAXED);
    g_o2n_zc_n[0]++;
    ZcTex *old = z->addr ? zc_find(z->gen) : NULL;
    if (old) {
        old->stored = 0;
        if ((on & 2u) && z->sound && zc_storage(old, &was[q])) {
            zc_at(cb, old);
            o2nCmdBufSetMethod3D(cb, M_STORE, 0);
            o2nCmdBufSetMethod3D(cb, M_PIPE_NOP, 0);
            old->stored = g_zc_frame;
            old->by = q;
            g_o2n_zc_n[2]++;
        }
    }
    ZcTex *x = zc_tex(t);
    if ((on & 1u) && x->dir != ZC_NONE && x->dir != z->dir) {
        o2nCmdBufSetMethod3D(cb, M_DIR_FORMAT, x->dir);
        z->dir = x->dir;
        g_o2n_zc_n[1]++;
    }
    z->empty = t->addr >> 8 == z->addr >> 8;
    z->load = (on & 2u) && x->stored == g_zc_frame && x->by == q && x->at >= 0 ? x : NULL;
    z->addr = t->addr;
    z->gen = t->gen;
    z->sound = true;
    was[q] = *t;
}

void o2n_zc_after(uint32_t q, DkCmdBuf cb, const O2nZcTarget *t)
{
    (void)t;
    ZcQueue *z = &g_zc_q[q];
    if (z->empty) {
        o2nCmdBufSetMethod3D(cb, M_CLEAR_REGION, REGION_UNKNOWN); /* deko3d saw the same address and left the region alone */
        z->empty = false;
    }
    if (z->load) {
        zc_at(cb, z->load);
        o2nCmdBufSetMethod3D(cb, M_Z_CLEAR, z->load->clear);
        o2nCmdBufSetMethod3D(cb, M_LOAD, 0);
        g_o2n_zc_n[3]++;
        z->load = NULL;
    }
}

void o2n_zc_cleared(uint32_t q, float depth)
{
    ZcQueue *z = &g_zc_q[q];
    /* deko3d's own rule for the word it writes (dkCmdBufClearDepthStencil), NVIDIA's driver's too */
    z->dir = (depth < 0.5f ? 1u : 0u) | (depth == 0.0f || depth == 1.0f ? 1u << 16 : 0u);
    ZcTex *x = z->addr ? zc_find(z->gen) : NULL;
    if (x) {
        x->dir = z->dir;
        memcpy(&x->clear, &depth, 4);
    }
}

void o2n_zc_written(uint32_t gen)
{
    ZcTex *x = zc_find(gen);
    if (!x) {
        return;
    }
    if (x->stored == g_zc_frame) {
        g_o2n_zc_n[4]++;
    }
    x->stored = 0;
    for (uint32_t i = 0; i < NVN_MAX_QUEUES; i++) {
        if (g_zc_q[i].gen == gen) {
            g_zc_q[i].sound = false;
        }
    }
}

void o2n_zc_frame(void)
{
    if (++g_zc_frame == 0) {
        g_zc_frame = 1;
        memset(g_zc_tex, 0, sizeof(g_zc_tex)); /* (four years at 30 a second) */
    }
}

void o2n_zc_device_gone(void)
{
    for (uint32_t i = 0; i < g_zc_stores; i++) {
        dkMemBlockDestroy(g_zc_store[i].mem);
    }
    memset(g_zc_store, 0, sizeof(g_zc_store));
    memset(g_zc_tex, 0, sizeof(g_zc_tex));
    memset(g_zc_q, 0, sizeof(g_zc_q));
    for (uint32_t i = 0; i < NVN_MAX_QUEUES; i++) {
        g_zc_q[i].dir = ZC_NONE;
    }
    g_zc_stores = 0;
    g_zc_failed = false;
}

void o2n_zc_log(uint64_t n)
{
    if (!g_zc_ready || !n) {
        return;
    }
    unsigned long d[5];
    for (uint32_t i = 0; i < 5; i++) {
        d[i] = (unsigned long)((uint64_t)(g_o2n_zc_n[i] - g_zc_last[i]) * 10u / n);
        g_zc_last[i] = g_o2n_zc_n[i];
    }
    O2N_INFO("frame pacing: coarse depth: a frame %lu.%lu changes of the depth target, %lu.%lu directions set, %lu.%lu stored, "
             "%lu.%lu loaded, %lu.%lu dropped (written since) (gpu_zcull_keep, state %u)", d[0] / 10, d[0] % 10, d[1] / 10,
             d[1] % 10, d[2] / 10, d[2] % 10, d[3] / 10, d[3] % 10, d[4] / 10, d[4] % 10, g_o2n_zc_on);
}
