/*
 * NVN entry points, as the game calls them (on its own threads).
 *
 * Rules for this file: no libnx and no newlib calls (the game's threads have
 * no libnx thread state); memcpy/memset only through o2n_mem*. It is built
 * with floating point (NVN takes floats), so it must not run inside the SVC
 * gate. Work that needs libnx goes to the service thread (nvn_dk.c) through
 * o2n_gfx_run. The only deko3d calls here are its image layout and
 * descriptor code, which call nothing (checked with nm; see the Makefile's
 * game-thread symbol check).
 *
 * Every entry point the game looked up and this file does not implement
 * keeps its stop stub (gfx.c): calling it names the function and stops.
 * Commands the replay cannot do yet are recorded as OP_UNSUPPORTED, counted,
 * and logged once when replayed.
 */

#include <deko3d.h>
#include <stdbool.h>
#include <switch/arm/counter.h>
#include <switch/kernel/svc.h>
#include <switch/result.h>
#include <stdint.h>

#include "nvn_priv.h"
#include "o2n/arena.h"
#include "o2n/bindfast.h"
#include "o2n/chainprio.h"
#include "o2n/blocklinear.h"
#include "o2n/codec.h"
#include "o2n/commit.h"
#include "o2n/config.h"
#include "o2n/gfx.h"
#include "o2n/fpsblock.h"
#include "o2n/log.h"
#include "o2n/nvn_fmt.h"
#include "o2n/nvn_pack.h"
#include "o2n/nvn_state.h"
#include "o2n/stubs.h"
#include "o2n/nvn_vmap.h"
#include "o2n/gate.h"
#include "o2n/hook.h"
#include "o2n/portmenu.h"
#include "o2n/livesize.h"
#include "o2n/pgate.h"
#include "o2n/loadfast.h"
#include "o2n/latedata.h" /* P3R fork (sf192) */
#include "o2n/pacing.h"   /* (sf194) */
#include "o2n/util.h"

NvnState g_nvn;
NvnCensus g_nvn_census[NVN_CENSUS_POOLS];
/* Mapped runs of virtual pools: the service thread counts them
   (nvn_vpool.c), nvnMemoryPoolFinalize reads it. */
uint32_t g_nvn_vp_runs;

/* Data cache clean and invalidate by address (libnx's armDCacheFlush does
   the same; game threads make no libnx calls). */
static void dcache_flush(void *addr, size_t size)
{
    uintptr_t a = (uintptr_t)addr & ~(uintptr_t)63, end = (uintptr_t)addr + size;
    __asm__ volatile("dsb ish" ::: "memory");
    for (; a < end; a += 64) {
        __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
    }
    __asm__ volatile("dsb ish" ::: "memory");
}

#define ONCE(...)                                                                                  \
    do {                                                                                           \
        static bool once_;                                                                         \
        if (!__atomic_load_n(&once_, __ATOMIC_RELAXED) && !__atomic_exchange_n(&once_, true, __ATOMIC_RELAXED)) {                                \
            O2N_ERR(__VA_ARGS__);                                                                  \
        }                                                                                          \
    } while (0)
/* Once, at info level: calls that are handled but worth one note. */
#define NOTE_ONCE(...)                                                                             \
    do {                                                                                           \
        static bool once_;                                                                         \
        if (!__atomic_load_n(&once_, __ATOMIC_RELAXED) && !__atomic_exchange_n(&once_, true, __ATOMIC_RELAXED)) {                                \
            O2N_INFO(__VA_ARGS__);                                                                 \
        }                                                                                          \
    } while (0)

/* --- formats, layouts and views (also used by nvn_dk.c) -------------------- */

/* Block height in pixels of an NVN format: 4 for BC1..BC7, the ASTC block
   heights for the ASTC formats (0x79.., 14 sizes, linear then sRGB). */
static uint32_t format_block_h(uint32_t f)
{
    static const uint8_t astc_h[14] = {4, 4, 5, 5, 6, 5, 6, 8, 5, 6, 8, 10, 10, 12};
    if (f >= 0x41 && f <= 0x50) {
        return 4;
    }
    if (f >= 0x79 && f <= 0x94) {
        return astc_h[(f - 0x79) % 14];
    }
    return 1;
}

/* Block width in pixels, as format_block_h (ASTC block sizes 4x4 .. 12x12). */
static uint32_t format_block_w(uint32_t f)
{
    static const uint8_t astc_w[14] = {4, 5, 5, 6, 6, 8, 8, 8, 10, 10, 10, 10, 12, 12};
    if (f >= 0x41 && f <= 0x50) {
        return 4;
    }
    if (f >= 0x79 && f <= 0x94) {
        return astc_w[(f - 0x79) % 14];
    }
    return 1;
}

void o2n_nvn_block_size(uint32_t format, uint32_t *bw, uint32_t *bh)
{
    *bw = format_block_w(format);
    *bh = format_block_h(format);
}

static uint32_t pick_tile(uint32_t gobs)
{
    return gobs >= 16 ? 4 : gobs >= 8 ? 3 : gobs >= 4 ? 2 : gobs >= 2 ? 1 : 0;
}

/* The block height NVN gives a 2D-per-layer block-linear texture, as
   log2 GOBs (DkTileSize). Data the game swizzled on the CPU (packaged
   assets, or its own swizzle into a pool) is laid out with it, so deko3d
   must use the same one. Facts from the reference HLE's measurements against
   the NVN driver: a packaged layout's byte 0 low nibble is the block height;
   else block rows x 1.5 / 8, truncated (deko3d rounds up, one step more at
   6-10, 17-21, 38-42 and 81-85 block rows); MINIMAL_LAYOUT keeps that only
   when the layer is no larger than with 1-GOB blocks (checked by the caller).
   NVN2 using the same rules as NVN on these: unverified. */
static uint32_t nvn_tile_h(const NvnTex *t)
{
    if (t->has_layout) {
        uint32_t th = t->layout[0] & 0xF;
        return th <= DkTileSize_ThirtyTwoGobs ? th : DkTileSize_SixteenGobs;
    }
    uint32_t sy = t->samples >= 4 ? 2 : 1;
    uint32_t h = (uint32_t)(t->height > 0 ? t->height : 1) * sy;
    uint32_t bh = format_block_h(t->format);
    uint32_t rows = (h + bh - 1) / bh;
    return pick_tile(rows * 3 / 16);
}

/* The layout of t, from level cut on (0: the whole chain): the same maker
   (tile size from t's own size), with the sizes and level count of level
   cut. deko3d lays each level out by its own size and the chain's tile size
   (dk_image.cpp calcLevelOffset: adjustTileSize per level), so these levels
   lie as they do in the whole chain, cut levels' bytes in (tex_cut checks
   the sizes add up). */
static bool layout_make(const NvnTex *t, uint32_t cut, DkImageLayout *out);

bool o2n_nvn_layout(const NvnTex *t, DkImageLayout *out)
{
    return layout_make(t, 0, out);
}

bool o2n_nvn_layout_cut(const NvnTex *t, DkImageLayout *out)
{
    return layout_make(t, t->cut, out);
}

/* gpu_compression (P3R fork, o2n/config.h). */
static bool g_nvn_compress;
static bool layout_make_x(const NvnTex *t, uint32_t cut, DkImageLayout *out, bool comp_ok);

void o2n_nvn_set_compression(uint32_t mode)
{
    g_nvn_compress = mode == O2N_COMPRESSION_ON;
}

/* A render target the GPU may compress: the game asks for it (COMPRESSIBLE), a 2D single-sample
   block-linear texture with no packaged layout and all its levels, of a format deko3d renders to
   (colour or depth). Display, video and sparse textures keep the plain layout. */
bool o2n_nvn_tex_compress(const NvnTex *t)
{
    if (!g_nvn_compress || !(t->flags & NVN_TEX_COMPRESSIBLE) ||
        (t->flags & (NVN_TEX_DISPLAY | NVN_TEX_VIDEO_DECODE | NVN_TEX_LINEAR | NVN_TEX_SPARSE |
                     NVN_TEX_LINEAR_RENDER_TARGET)) ||
        t->target != NVN_TARGET_2D || t->samples > 1 || t->cut || t->has_layout) {
        return false;
    }
    const O2nNvnFormat *f = o2n_nvn_format(t->format);
    if (!f || !f->image) {
        return false;
    }
    uint32_t df = f->image;
    bool bc = df >= DkImageFormat_RGB_BC1 && df <= DkImageFormat_RGBA_ASTC_12x12_sRGB;
    bool rgb32 = df >= DkImageFormat_RGB32_Float && df <= DkImageFormat_RGB32_Sint;
    bool no_render = rgb32 || (df >= DkImageFormat_RGBA4_Unorm && df <= DkImageFormat_RGB565_Unorm) ||
                     df == DkImageFormat_E5BGR9_Float || df == DkImageFormat_A5BGR5_Unorm;
    return !bc && !no_render;
}

bool o2n_nvn_layout_plain(const NvnTex *t, DkImageLayout *out)
{
    return layout_make_x(t, 0, out, false);
}

static bool layout_make(const NvnTex *t, uint32_t cut, DkImageLayout *out)
{
    return layout_make_x(t, cut, out, true);
}

static bool layout_make_x(const NvnTex *t, uint32_t cut, DkImageLayout *out, bool comp_ok)
{
    const O2nNvnFormat *f = o2n_nvn_format(t->format);
    if (!f || !f->image || t->target > NVN_TARGET_BUFFER ||
        !__atomic_load_n(&g_nvn.device_up, __ATOMIC_ACQUIRE)) {
        return false;
    }
    bool compressed = f->image >= DkImageFormat_RGB_BC1 &&
                      f->image <= DkImageFormat_RGBA_ASTC_12x12_sRGB;
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, g_nvn.dev);
    m.type = (DkImageType)(t->target + 1);
    m.format = (DkImageFormat)f->image;
    m.dimensions[0] = (uint32_t)(t->width > 0 ? t->width : 1);
    m.dimensions[1] = (uint32_t)(t->height > 0 ? t->height : 1);
    bool partial;
    m.dimensions[2] = o2n_nvn_dk_depth(t->target, t->depth, &partial);
    if (partial) {
        ONCE("NVN: a cube map array texture of depth %d (not whole cubes of 6 faces); deko3d "
             "gets %u cubes",
             t->depth, m.dimensions[2]);
    }
    m.mipLevels = (uint32_t)(t->levels > 0 ? t->levels : 1);
    m.msMode = t->samples >= 8 ? DkMsMode_8x : t->samples >= 4 ? DkMsMode_4x
             : t->samples >= 2 ? DkMsMode_2x : DkMsMode_1x;
    if (t->target == NVN_TARGET_BUFFER) {
        /* A texel buffer: width texels in a row at the storage offset, no
           tiling, levels or samples (deko3d dk_image.cpp: size = bytes per
           texel x width, alignment = bytes per texel; tic_generate.cpp: TIC
           1D buffer). Block-compressed formats cannot be texel buffers. */
        if (compressed) {
            return false;
        }
        m.type = DkImageType_Buffer;
        m.dimensions[1] = m.dimensions[2] = 1;
        m.mipLevels = 1;
        m.msMode = DkMsMode_1x;
        m.flags = (t->flags & NVN_TEX_IMAGE) ? DkImageFlags_UsageLoadStore : 0;
        dkImageLayoutInitialize(out, &m);
        return true;
    }
    uint32_t fl = 0;
    /* deko3d's format traits (maxwell/format_traits.inc): these cannot be
       render targets, and the RGB32 ones cannot use the 2D engine either. */
    uint32_t df = f->image;
    bool rgb32 = df >= DkImageFormat_RGB32_Float && df <= DkImageFormat_RGB32_Sint;
    bool no_render = rgb32 || (df >= DkImageFormat_RGBA4_Unorm && df <= DkImageFormat_RGB565_Unorm) ||
                     df == DkImageFormat_E5BGR9_Float || df == DkImageFormat_A5BGR5_Unorm;
    if (!compressed) {
        /* NVN has no usage flags: any texture may be rendered to or copied
           with the 2D engine (presenting copies window textures with it). */
        if (!no_render) {
            fl |= DkImageFlags_UsageRender;
        }
        if (t->target != NVN_TARGET_3D && !rgb32) {
            fl |= DkImageFlags_Usage2DEngine; /* deko3d: not with 3D images */
        }
    }
    /* This title sets IMAGE on nearly every texture, BC1/BC7 ones included
       (reference HLE notes); block-compressed formats cannot be load/store
       images. The flag only feeds deko3d's debug checks. */
    if ((t->flags & NVN_TEX_IMAGE) && !compressed) {
        fl |= DkImageFlags_UsageLoadStore;
    }
    if (t->flags & NVN_TEX_DISPLAY) {
        fl |= DkImageFlags_UsagePresent;
    }
    if (t->flags & (NVN_TEX_LINEAR | NVN_TEX_LINEAR_RENDER_TARGET)) {
        fl |= DkImageFlags_PitchLinear;
        m.pitchStride = (uint32_t)(t->stride > 0 ? t->stride : 0);
        if (!m.pitchStride) {
            return false;
        }
    }
    bool per_layer_2d = t->target == NVN_TARGET_2D || t->target == NVN_TARGET_2D_ARRAY ||
                        t->target == NVN_TARGET_2D_MULTISAMPLE ||
                        t->target == NVN_TARGET_2D_MULTISAMPLE_ARRAY ||
                        t->target == NVN_TARGET_RECTANGLE || t->target == NVN_TARGET_CUBEMAP ||
                        t->target == NVN_TARGET_CUBEMAP_ARRAY;
    if (!(fl & DkImageFlags_PitchLinear)) {
        if (per_layer_2d) {
            fl |= DkImageFlags_CustomTileSize;
            m.tileSize = (DkTileSize)nvn_tile_h(t);
        } else if (t->target == NVN_TARGET_3D && t->has_layout) {
            /* deko3d takes a custom size as the block depth for 3D images
               (their block height stays one GOB). */
            fl |= DkImageFlags_CustomTileSize;
            m.tileSize = (DkTileSize)((t->layout[0] >> 4) <= 5 ? t->layout[0] >> 4 : 4);
            if (t->layout[0] & 0xF) {
                ONCE("NVN: a packaged 3D texture asks for a block height of %u GOBs; deko3d keeps "
                     "one GOB for 3D images",
                     1u << (t->layout[0] & 0xF));
            }
        }
        if (t->has_layout && (t->layout[1] & 0xF)) {
            ONCE("NVN: a packaged texture has a width alignment (%u GOBs, sparse tiles); "
                 "deko3d does not pad it",
                 1u << (t->layout[1] & 0xF));
        }
    }
    /* gpu_compression (P3R fork): deko3d picks a compressible page kind and lays the image out on
       64 KiB pages; the storage size and alignment the game is told follow it. */
    if (comp_ok && !cut && o2n_nvn_tex_compress(t)) {
        fl |= DkImageFlags_HwCompression;
    }
    m.flags = fl;
    if (cut) {
        if (cut >= m.mipLevels || t->target != NVN_TARGET_2D || !(fl & DkImageFlags_CustomTileSize)) {
            return false;
        }
        m.dimensions[0] = m.dimensions[0] >> cut ? m.dimensions[0] >> cut : 1;
        m.dimensions[1] = m.dimensions[1] >> cut ? m.dimensions[1] >> cut : 1;
        m.mipLevels -= cut;
        /* The tile height the whole chain has at level cut (deko3d
           adjustTileSize: halved while half of it still covers the level's
           block rows). deko3d hands an image's first level its tile height
           as set, so the image gets the one its level has in the chain; the
           levels after it shrink from there as in the chain. */
        uint32_t bh = format_block_h(t->format), rows = (m.dimensions[1] + bh - 1) / bh;
        uint32_t th = (uint32_t)m.tileSize;
        while (th && (8u << (th - 1)) >= rows) {
            th--;
        }
        m.tileSize = (DkTileSize)th;
        dkImageLayoutInitialize(out, &m);
        return true;
    }
    dkImageLayoutInitialize(out, &m);
    if ((t->flags & NVN_TEX_MINIMAL_LAYOUT) && !t->has_layout && per_layer_2d &&
        (fl & DkImageFlags_CustomTileSize) && m.tileSize != DkTileSize_OneGob) {
        DkImageLayout one;
        m.tileSize = DkTileSize_OneGob;
        dkImageLayoutInitialize(&one, &m);
        if (dkImageLayoutGetSize(&one) != dkImageLayoutGetSize(out)) {
            *out = one;
        }
    }
    return true;
}

bool o2n_nvn_view(uint32_t tex, const NvnView *v, DkImageView *out)
{
    NvnTexHost *h = nvn_tex_host(tex);
    if (!h || !h->ok) {
        return false;
    }
    dkImageViewDefaults(out, &h->img);
    if (h->has_swizzle) {
        for (int i = 0; i < 4; i++) {
            out->swizzle[i] = (DkImageSwizzle)h->swizzle[i];
        }
    }
    if (h->dsmode) {
        out->dsSource = DkDsSource_Stencil;
    }
    if (!v) {
        return true;
    }
    if (v->set & NVN_VIEW_FORMAT) {
        const O2nNvnFormat *f = o2n_nvn_format(v->format);
        if (f && f->image) {
            out->format = (DkImageFormat)f->image;
        }
    }
    /* A buffer image keeps its type: a view cannot turn texels in a row into
       a tiled image, or the reverse. */
    if (v->set & NVN_VIEW_TARGET && v->target < NVN_TARGET_BUFFER && !h->buffer) {
        out->type = (DkImageType)(v->target + 1);
    }
    if (v->set & NVN_VIEW_LEVELS) {
        uint32_t base = v->base_level, n = v->nlevels;
        if (h->cut) {
            /* Levels count from the cut (texture_size); a view from a level
               left out starts at the first one kept. */
            uint32_t last = n ? base + n - 1 : 0;
            base = base > h->cut ? base - h->cut : 0;
            if (n) {
                last = last > h->cut ? last - h->cut : 0;
                n = last >= base ? last - base + 1 : 1;
            }
        }
        out->mipLevelOffset = (uint8_t)base;
        out->mipLevelCount = (uint8_t)n;
    }
    if (v->set & NVN_VIEW_LAYERS) {
        out->layerOffset = v->min_layer;
        out->layerCount = v->nlayers;
    }
    if (v->set & NVN_VIEW_SWIZZLE) {
        for (int i = 0; i < 4; i++) {
            out->swizzle[i] = (DkImageSwizzle)v->swizzle[i];
        }
    }
    if (v->set & NVN_VIEW_DSMODE) {
        out->dsSource = v->dsmode ? DkDsSource_Stencil : DkDsSource_Depth;
    }
    return true;
}

/* --- helpers ---------------------------------------------------------------- */

#define FIRST(name)                                                                                \
    do {                                                                                           \
        static bool once_;                                                                         \
        if (!__atomic_load_n(&once_, __ATOMIC_RELAXED) && !__atomic_exchange_n(&once_, true, __ATOMIC_RELAXED)) {                                \
            O2N_INFO("NVN: first call of " name);                                                  \
        }                                                                                          \
    } while (0)

uint64_t g_nvn_wait_ticks[2], g_nvn_wait_max;
uint64_t g_nvn_sync_polls, g_nvn_sync_polls_late;

static uint32_t rpc(NvnCall *c)
{
    uint64_t t0 = armGetSystemTick();
    uint32_t op = c->op;
    uint32_t rc = o2n_gfx_run(o2n_nvn_service, c, NVN_RPC_MS);
    uint64_t dt = armGetSystemTick() - t0;
    bool gpu = op == NC_SYNC_POLL || op == NC_QUEUE_FINISH || op == NC_PRESENT;
    __atomic_fetch_add(&g_nvn_wait_ticks[gpu ? 0 : 1], dt, __ATOMIC_RELAXED);
    uint64_t m = __atomic_load_n(&g_nvn_wait_max, __ATOMIC_RELAXED);
    while (dt > m && !__atomic_compare_exchange_n(&g_nvn_wait_max, &m, dt, true,
                                                  __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
    }
    if (rc) {
        O2N_ERR("NVN: service call %u failed: 0x%x", c->op, rc);
        c->result = rc;
    }
    /* After gfx's own line for the same call (its mailbox and answer wait). */
    static uint32_t slow_lines;
    if (armTicksToNs(dt) >= 100000000ull &&
        __atomic_fetch_add(&slow_lines, 1, __ATOMIC_RELAXED) < 32) {
        u64 tid = 0;
        svcGetThreadId(&tid, CUR_THREAD_HANDLE);
        O2N_INFO("NVN: that slow service call of thread %lu was op %u (NC_*, %lu ms)",
                 (unsigned long)tid, op, (unsigned long)(armTicksToNs(dt) / 1000000ull));
    }
    return c->result;
}

/* --- queued queue work (nvn_priv.h NvnPost) ------------------------------------------- */

NvnPost g_nvn_post;
/* (sf186) Entries of kind 4 (a texture's or a sync's end, a texel buffer made on the game's thread) that may wait before the service
   thread is woken for them; 0: each one wakes it, as before. Nothing waits for these alone: the next submit, fence, present or call
   wakes it anyway and runs after them, in the queue's order. Woken for each it cost the game's thread a signal and the service
   thread a switch, 220 times a frame in the school corridor (exp327). */
volatile uint32_t g_o2n_post_batch = 32;
volatile uint32_t g_o2n_post_most = NVN_POST_SLOTS; /* (sf321) entries that may wait; a test's switch: 64 as before */

bool o2n_nvn_post_busy(void)
{
    return __atomic_load_n(&g_nvn_post.tail, __ATOMIC_ACQUIRE) !=
           __atomic_load_n(&g_nvn_post.head, __ATOMIC_ACQUIRE);
}

static void post_lock(uint32_t *l)
{
    uint32_t v = 0;
    if (__atomic_compare_exchange_n(l, &v, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        return;
    }
    while (__atomic_exchange_n(l, 2, __ATOMIC_ACQUIRE) != 0) {
        svcWaitForAddress(l, ArbitrationType_WaitIfEqual, 2, -1);
    }
}

static void post_unlock(uint32_t *l)
{
    if (__atomic_exchange_n(l, 0, __ATOMIC_RELEASE) == 2) {
        svcSignalToAddress(l, SignalType_Signal, 0, 1);
    }
}

/* Queues c (with n handles for a submit) for the service thread and wakes
   it; false if queued work is off or the call does not fit (the caller then
   makes it synchronously, which runs everything queued before it first).
   kind: 0 submit, 1 fence, 2 queue wait, 3 present, 4 texture or sync finalize. */
static bool post(const NvnCall *c, const uint64_t *h, uint32_t n, uint32_t kind)
{
    NvnPost *p = &g_nvn_post;
    if (!__atomic_load_n(&p->on, __ATOMIC_ACQUIRE) || n > NVN_POST_HANDLES || o2n_gfx_stuck()) {
        if (__atomic_load_n(&p->on, __ATOMIC_RELAXED)) {
            __atomic_add_fetch(&p->sync_calls, 1, __ATOMIC_RELAXED);
        }
        return false;
    }
    post_lock(&p->lock);
    for (uint32_t most = g_o2n_post_most; p->head - __atomic_load_n(&p->tail, __ATOMIC_ACQUIRE) >= (most && most < NVN_POST_SLOTS ? most : NVN_POST_SLOTS);) {
        /* Full: the service thread is that far behind; wait for room. A
           stuck service thread never makes room: the call goes to rpc,
           which fails at once then. */
        post_unlock(&p->lock);
        if (o2n_gfx_stuck()) {
            return false;
        }
        __atomic_add_fetch(&p->full_waits, 1, __ATOMIC_RELAXED);
        o2n_gfx_kick();
        svcSleepThread(200000);
        post_lock(&p->lock);
    }
    NvnPostEntry *e = &p->e[p->head % NVN_POST_SLOTS];
    e->c = *c;
    for (uint32_t i = 0; i < n; i++) {
        e->handles[i] = h[i];
    }
    if (c->op == NC_QUEUE_FENCE) {
        uint32_t s = (uint32_t)c->a[1];
        __atomic_add_fetch(&g_nvn.syncs[s - 1].posted, 1, __ATOMIC_RELEASE);
    }
    if (c->op == NC_SUBMIT) {
        __atomic_store_n(&p->subs_posted, p->subs_posted + 1u, __ATOMIC_RELAXED);
    }
    if (c->op == NC_PRESENT) {
        uint32_t q = __atomic_add_fetch(&p->presents_posted, 1, __ATOMIC_RELEASE) -
                     __atomic_load_n(&p->presents_run, __ATOMIC_ACQUIRE);
        if (q > __atomic_load_n(&p->presents_most, __ATOMIC_RELAXED)) {
            __atomic_store_n(&p->presents_most, q, __ATOMIC_RELAXED);
        }
    }
    const uint32_t queued = p->head + 1u - __atomic_load_n(&p->tail, __ATOMIC_RELAXED);
    __atomic_store_n(&p->head, p->head + 1, __ATOMIC_RELEASE);
    p->posts[kind]++;
    post_unlock(&p->lock);
    if (kind == 4 && queued < g_o2n_post_batch) {
        return true; /* (sf186) */
    }
    if (o2n_gfx_kick()) { /* (sf184) counted: it slept */
        __atomic_add_fetch(&g_o2n_tpo_n[O2N_TPO_WAKES], 1, __ATOMIC_RELAXED);
        if (kind == 4) {
            __atomic_add_fetch(&g_o2n_tpo_n[O2N_TPO_WAKES_TEX], 1, __ATOMIC_RELAXED);
        }
    }
    return true;
}

/* Before a present is queued: waits while NVN_POST_PRESENTS_AHEAD presents
   are queued and not yet run (counted as a wait for the display). */
static void present_room(void)
{
    NvnPost *p = &g_nvn_post;
    if (!__atomic_load_n(&p->on, __ATOMIC_ACQUIRE)) {
        return;
    }
    uint64_t t0 = 0;
    for (;;) {
        uint32_t run = __atomic_load_n(&p->presents_run, __ATOMIC_ACQUIRE);
        if (__atomic_load_n(&p->presents_posted, __ATOMIC_ACQUIRE) - run <
                NVN_POST_PRESENTS_AHEAD ||
            o2n_gfx_stuck()) {
            break;
        }
        if (!t0) {
            t0 = armGetSystemTick();
            __atomic_add_fetch(&p->present_waits, 1, __ATOMIC_RELAXED);
        }
        o2n_gfx_kick();
        svcWaitForAddress(&p->presents_run, ArbitrationType_WaitIfEqual, (s32)run, 100000000ll);
    }
    if (t0) {
        __atomic_fetch_add(&g_nvn_wait_ticks[0], armGetSystemTick() - t0, __ATOMIC_RELAXED);
    }
}

static void ensure_device(void)
{
    if (__atomic_load_n(&g_nvn.device_up, __ATOMIC_ACQUIRE)) {
        return;
    }
    NvnCall c = {.op = NC_DEVICE, .a = {g_nvn.origin, g_nvn.depth}};
    rpc(&c);
}

static uint32_t take_slot(uint32_t *used, size_t stride, uint32_t n)
{
    o2n_spin_lock(&g_nvn.lock);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t *u = (uint32_t *)((uint8_t *)used + i * stride);
        if (!*u) {
            *u = 1;
            o2n_spin_unlock(&g_nvn.lock);
            return i + 1;
        }
    }
    o2n_spin_unlock(&g_nvn.lock);
    return 0;
}

static NvnPoolHost *pool_host(const NvnPool *p)
{
    if (!p || p->magic != NVN_POOL_MAGIC || p->slot == 0 || p->slot > NVN_MAX_POOLS) {
        return 0;
    }
    return &g_nvn.pools[p->slot - 1];
}

/* GPU address of a pool, making its memory block on first use. */
static uint64_t pool_gpu(const NvnPool *p)
{
    NvnPoolHost *h = pool_host(p);
    if (!h) {
        return 0;
    }
    if (__atomic_load_n(&h->state, __ATOMIC_ACQUIRE) == 0) {
        NvnCall c = {.op = NC_POOL_BLOCK, .a = {p->slot}};
        rpc(&c);
    }
    return __atomic_load_n(&h->state, __ATOMIC_ACQUIRE) == 1 ? h->gpu : 0;
}

/* The GPU address of [off, off + size) of the pool in slot (1-based), 0 if
   it has none: the whole-pool block (or a shader code pool's address) if
   there is one, else a partial block, found in the pool's window index
   without a call to the service thread when one covers the range. A buffer
   (standin) whose range cannot get memory gets the service's stand-in block
   instead, so the GPU never reads at 0. */
static uint64_t slot_range_addr(uint32_t slot, int64_t off, uint64_t size, bool standin)
{
    NvnPoolHost *h = slot && slot <= NVN_MAX_POOLS ? &g_nvn.pools[slot - 1] : NULL;
    if (!h || off < 0) {
        return 0;
    }
    if (!size) {
        size = 1;
    }
    /* An address into a virtual pool goes out: MapVirtual maps every later
       run at once (nvn_vpool.c). A virtual pool with runs still to map asks
       the service thread, which maps the ones under the range first. */
    if ((h->flags & NVN_POOL_VIRTUAL) && !__atomic_load_n(&h->vraw, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&h->vraw, 1, __ATOMIC_RELEASE);
    }
    if (__atomic_load_n(&h->state, __ATOMIC_ACQUIRE) == 1 &&
        !__atomic_load_n(&h->vpend, __ATOMIC_ACQUIRE)) {
        return h->gpu + (uint64_t)off;
    }
    /* A shader code pool's partial blocks (its data's, made by textures
       before the pool had its address) never go out here: the game names
       shaders by the addresses it is told, and those must stay made up
       (nvn_priv.h NVN_SHADER_POOL_GPU). Fast Fusion, seen on hardware: a
       buffer address from a partial block named a shader's code, which then
       could not be keyed. The service thread gives the pool its address. */
    NvnRange **win = (h->flags & NVN_POOL_SHADER_CODE) ? NULL
                                                       : __atomic_load_n(&h->win, __ATOMIC_ACQUIRE);
    uint64_t w0 = (uint64_t)off >> NVN_RANGE_SHIFT;
    if (win && w0 < h->nwin) {
        NvnRange *e = __atomic_load_n(&win[w0], __ATOMIC_ACQUIRE);
        if (e && e->lo <= (uint64_t)off && (uint64_t)off + size <= e->hi) {
            return e->gpu + ((uint64_t)off - e->lo);
        }
    }
    NvnCall c = {.op = NC_RANGE, .a = {slot, (uint64_t)off, size, 0, standin}};
    rpc(&c);
    return c.a[3];
}

/* The same for the game's pool object p. */
static uint64_t range_addr(const NvnPool *p, int64_t off, uint64_t size, bool standin)
{
    return pool_host(p) ? slot_range_addr(p->slot, off, size, standin) : 0;
}

/* For an address that goes to the GPU: as slot_range_addr, but in a shader
   code pool its partial blocks instead of the made-up address that names its
   shaders (nvn_priv.h NVN_SHADER_POOL_GPU). */
static uint64_t slot_data_addr(uint32_t slot, int64_t off, uint64_t size, bool standin)
{
    NvnPoolHost *h = slot && slot <= NVN_MAX_POOLS ? &g_nvn.pools[slot - 1] : NULL;
    if (!h || off < 0 || !(h->flags & NVN_POOL_SHADER_CODE)) {
        return slot_range_addr(slot, off, size, standin);
    }
    if (!size) {
        size = 1;
    }
    NvnRange **win = __atomic_load_n(&h->win, __ATOMIC_ACQUIRE);
    uint64_t w0 = (uint64_t)off >> NVN_RANGE_SHIFT;
    if (win && w0 < h->nwin) {
        NvnRange *e = __atomic_load_n(&win[w0], __ATOMIC_ACQUIRE);
        if (e && e->lo <= (uint64_t)off && (uint64_t)off + size <= e->hi) {
            return e->gpu + ((uint64_t)off - e->lo);
        }
    }
    NvnCall c = {.op = NC_RANGE,
                 .a = {slot, (uint64_t)off, size, 0,
                       NVN_RANGE_DATA | (standin ? NVN_RANGE_STANDIN : 0u)}};
    rpc(&c);
    return c.a[3];
}

static uint64_t data_addr(const NvnPool *p, int64_t off, uint64_t size, bool standin)
{
    return pool_host(p) ? slot_data_addr(p->slot, off, size, standin) : 0;
}

/* A made-up shader code pool address in a buffer address the game gives a
   command (a buffer of that pool, nvnBufferGetAddress): the GPU memory of
   those bytes. Returns a unchanged if it names no such pool's memory. */
static uint64_t shader_pool_data(uint64_t a, uint64_t n, const char *what)
{
    uint64_t slot = (a - (1ull << 40)) >> 32, off = a & 0xFFFFFFFFull;
    const NvnPoolHost *h = slot && slot <= NVN_MAX_POOLS ? &g_nvn.pools[slot - 1] : NULL;
    if (!h || !__atomic_load_n(&h->used, __ATOMIC_ACQUIRE) ||
        !(h->flags & NVN_POOL_SHADER_CODE) || __atomic_load_n(&h->state, __ATOMIC_ACQUIRE) != 1 ||
        h->gpu != NVN_SHADER_POOL_GPU(slot) || off + (n ? n : 1) > h->size) {
        ONCE("NVN: %s: address 0x%lx lies where shader code pools are named but in none of "
             "them; the address is left as it is",
             what, (unsigned long)a);
        return a;
    }
    uint64_t g = slot_data_addr((uint32_t)slot, (int64_t)off, n, true);
    static bool noted;
    /* P3R fork: a plain load first: the exchange, a store on every call, was ~40 % of buf_addr's time on the RHI
       thread (exp195's profile, nvn.c shader_pool_data). */
    if (!__atomic_load_n(&noted, __ATOMIC_RELAXED) && !__atomic_exchange_n(&noted, true, __ATOMIC_RELAXED)) {
        O2N_INFO("NVN: %s: address 0x%lx is data in shader code pool %u (+ 0x%lx); used as its "
                 "GPU address 0x%lx (0x%lx bytes)",
                 what, (unsigned long)a, (unsigned)slot, (unsigned long)off, (unsigned long)g,
                 (unsigned long)n);
    }
    return g ? g : a;
}

/* --- buffer addresses that are CPU pointers -----------------------------------
 *
 * A Switch 2 maps a pool whose memory the game provides at that memory's own
 * address on the GPU too (o2n/nvn_vmap.h), so a game may give a command a
 * buffer's mapped pointer instead of its GPU address (one title's movie
 * player copies its pictures so). Here pools have GPU addresses of their
 * own; such an address is moved to the pool's GPU address over the bytes the
 * command touches: in copies, ClearBuffer, uniform, storage and vertex
 * buffer binds, index buffers, indirect and multi-draw arguments, indirect
 * dispatch, counter and value reports and UpdateUniformBuffer. g_cpu_map has a bit per
 * 2 MiB of the 39-bit address space that pool memory has touched so far
 * (bits are only set; g_cpu_far: some pool lies above it), g_pool_top is the
 * highest pool slot used so far: an address leaves at one bit test unless
 * pool memory shares its 2 MiB. Heap placement varies per boot and can put
 * pool memory inside deko3d's GPU address range, so a bound on the
 * addresses alone would not sort them. When it does, most of the game's
 * GPU addresses pass the bit test: they are then found in g_nvn_gpu_spans
 * (a binary search over the GPU blocks the runtime gave) before any walk
 * over the pools. Walking every pool and its windows for each of them made
 * the game's command threads ten times slower in two runs with such a
 * placement (about 38000 binds a frame). */
#define CPU_GRAIN_SHIFT 21
#define CPU_GRAINS (1ull << (39 - CPU_GRAIN_SHIFT))
static uint64_t g_cpu_map[CPU_GRAINS / 64];
static bool g_cpu_far;
static uint32_t g_pool_top;

static void cpu_span_note(uint32_t slot, const void *mem, uint64_t size)
{
    uint64_t lo = (uint64_t)(uintptr_t)mem;
    if (mem && size) {
        uint64_t last = (lo + size - 1) >> CPU_GRAIN_SHIFT;
        for (uint64_t g = lo >> CPU_GRAIN_SHIFT; g <= last; g++) {
            if (g >= CPU_GRAINS) {
                __atomic_store_n(&g_cpu_far, true, __ATOMIC_RELEASE);
                break;
            }
            __atomic_fetch_or(&g_cpu_map[g / 64], 1ull << (g % 64), __ATOMIC_RELEASE);
        }
    }
    uint32_t t = __atomic_load_n(&g_pool_top, __ATOMIC_RELAXED);
    while (slot > t && !__atomic_compare_exchange_n(&g_pool_top, &t, slot, true,
                                                    __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
    }
}

O2nSpanSet g_nvn_gpu_spans;
uint64_t g_nvn_addr_slow, g_nvn_addr_walks, g_nvn_addr_ticks;
uint64_t g_nvn_texinit_calls, g_nvn_texinit_ticks; /* P3R fork: nvnTextureInitialize's waits for the service thread */

/* Whether a lies in a GPU mapping the runtime gave the game: a pool's
   whole-pool block (a virtual pool's range, a shader code pool's address)
   or one of its partial blocks. The index answers with a binary search;
   the walk over every pool and its windows (thousands for a large pool)
   is left for when it cannot. The index also holds partial blocks a larger
   one replaced in the window index: they stay mapped until the pool goes,
   so an address in one is still one the runtime gave. */
static bool gpu_given(uint64_t a)
{
    uint32_t slot = 0;
    int r = o2n_spanset_find(&g_nvn_gpu_spans, a, &slot);
    if (r >= 0) {
        return r == 1 && slot && slot <= NVN_MAX_POOLS &&
               __atomic_load_n(&g_nvn.pools[slot - 1].used, __ATOMIC_ACQUIRE);
    }
    __atomic_add_fetch(&g_nvn_addr_walks, 1, __ATOMIC_RELAXED);
    uint32_t top = __atomic_load_n(&g_pool_top, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0; i < top; i++) {
        NvnPoolHost *h = &g_nvn.pools[i];
        if (!__atomic_load_n(&h->used, __ATOMIC_ACQUIRE)) {
            continue;
        }
        if (__atomic_load_n(&h->state, __ATOMIC_ACQUIRE) == 1 && h->gpu && a >= h->gpu &&
            a - h->gpu < h->size) {
            return true;
        }
        NvnRange **win = __atomic_load_n(&h->win, __ATOMIC_ACQUIRE);
        for (uint32_t w = 0; win && w < h->nwin; w++) {
            NvnRange *e = __atomic_load_n(&win[w], __ATOMIC_ACQUIRE);
            if (e && a >= e->gpu && a - e->gpu < e->hi - e->lo) {
                return true;
            }
        }
    }
    return false;
}

/* Whether pool memory shares a's 2 MiB (or, above the map, lies there). */
static bool cpu_grain_hit(uint64_t a)
{
    uint64_t g = a >> CPU_GRAIN_SHIFT;
    return g >= CPU_GRAINS
               ? __atomic_load_n(&g_cpu_far, __ATOMIC_ACQUIRE)
               : (__atomic_load_n(&g_cpu_map[g / 64], __ATOMIC_ACQUIRE) >> (g % 64)) & 1;
}

/* The pool (1-based slot) whose memory holds the bytes [a, a + n) (*off
   their offset), 0 if none does. *cross: one holds where they begin but not
   where they end. */
static uint32_t cpu_pool(uint64_t a, uint64_t n, uint64_t *off, bool *cross)
{
    *cross = false;
    if (!cpu_grain_hit(a)) {
        return 0;
    }
    uint32_t top = __atomic_load_n(&g_pool_top, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0; i < top; i++) {
        const NvnPoolHost *h = &g_nvn.pools[i];
        if (!__atomic_load_n(&h->used, __ATOMIC_ACQUIRE) || (h->flags & NVN_POOL_VIRTUAL)) {
            continue;
        }
        uint32_t r = o2n_cpuaddr_in_pool(a, n, (uint64_t)(uintptr_t)h->cpu, h->size, off);
        if (r == O2N_CPUADDR_IN) {
            return i + 1;
        }
        *cross |= r == O2N_CPUADDR_CROSS;
    }
    return 0;
}

/* A buffer address the game gives the command named what, over n bytes, as a
   GPU address (see above). *noted keeps the entry's one info line. shrink:
   bytes that begin in a pool's memory and end past it are moved over their
   first byte instead of not at all (index buffers: what the GPU reads past
   the pool's end is wrong either way, the rest is right). */
static uint64_t game_buf_addr_slow(uint64_t a, uint64_t n, const char *what, bool *noted,
                                   bool shrink);

/* P3R fork (sf184), bind_fast (o2n/bindfast.h). */
NvnFlat g_nvn_flat[NVN_FLAT];
volatile uint32_t g_o2n_bind_on;
uint64_t g_o2n_bind_n[O2N_BINDC_N];

static uint64_t buf_addr(uint64_t a, uint64_t n, const char *what, bool *noted, bool shrink)
{
    if (a - NVN_SHADER_POOL_LO < NVN_SHADER_POOL_HI - NVN_SHADER_POOL_LO) {
        /* (sf184) Every buffer P3R's RHI binds lies in such a pool, nearly all of them in pools of one block: the answer
           shader_pool_data comes to by way of the pool's state and its windows, from one cache line. */
        const uint64_t slot = (a - (1ull << 40)) >> 32, off = a & 0xFFFFFFFFull;
        if (slot < NVN_FLAT && (g_o2n_bind_on & O2N_BIND_FLAT)) {
            const uint64_t size = __atomic_load_n(&g_nvn_flat[slot].size, __ATOMIC_ACQUIRE);
            if (off < size && n <= size - off) {
                return g_nvn_flat[slot].gpu + off;
            }
        }
        return shader_pool_data(a, n, what); /* above the GPU's 40 bits: never a GPU address */
    }
    if (!cpu_grain_hit(a)) {
        return a; /* no pool memory in its 2 MiB: one bit test */
    }
    uint64_t t0 = armGetSystemTick();
    uint64_t r = game_buf_addr_slow(a, n, what, noted, shrink);
    __atomic_add_fetch(&g_nvn_addr_slow, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_nvn_addr_ticks, armGetSystemTick() - t0, __ATOMIC_RELAXED);
    return r;
}

static uint64_t game_buf_addr(uint64_t a, uint64_t n, const char *what, bool *noted)
{
    return buf_addr(a, n, what, noted, false);
}

static uint64_t game_idx_addr(uint64_t a, uint64_t n, const char *what, bool *noted)
{
    return buf_addr(a, n, what, noted, true);
}

/* A GPU address the runtime gave stays as it is, whether or not pool memory
   lies at the same number (heap placement varies per boot); only the rest
   is looked up in the pools' memory. */
static uint64_t game_buf_addr_slow(uint64_t a, uint64_t n, const char *what, bool *noted,
                                   bool shrink)
{
    uint64_t off = 0;
    bool cross;
    if (gpu_given(a)) {
        static uint32_t looks; /* the note below: only the first few look */
        if (__atomic_add_fetch(&looks, 1, __ATOMIC_RELAXED) <= 16 && cpu_pool(a, n, &off, &cross)) {
            NOTE_ONCE("NVN: %s: address 0x%lx is both a pool's memory and a GPU address the "
                      "runtime gave the game; used as the GPU address",
                      what, (unsigned long)a);
        }
        return a;
    }
    uint32_t slot = cpu_pool(a, n, &off, &cross);
    if (!slot && !cross) {
        return a;
    }
    if (!slot && shrink) {
        ONCE("NVN: %s: 0x%lx bytes at 0x%lx begin in a pool's memory and end past it; the "
             "address is moved over its first byte",
             what, (unsigned long)n, (unsigned long)a);
        n = 1;
        slot = cpu_pool(a, n, &off, &cross);
    }
    if (!slot) {
        ONCE("NVN: %s: 0x%lx bytes at 0x%lx begin in a pool's memory and end past it; the "
             "address is left as it is",
             what, (unsigned long)n, (unsigned long)a);
        return a;
    }
    uint64_t g = slot_data_addr(slot, (int64_t)off, n, true);
    if (!__atomic_exchange_n(noted, true, __ATOMIC_RELAXED)) {
        /* What the CPU sees in the middle of the bytes now: the movie player
           of one title fills its source just before the copy, so a GPU result
           that differs from it means the GPU reads other memory. A pool the
           CPU may not touch is not read (its pages may be given back). */
        if (!(g_nvn.pools[slot - 1].flags & NVN_POOL_CPU_NO_ACCESS)) {
            uint64_t m = (a + n / 2) & ~3ull;
            O2N_INFO("NVN: %s: address 0x%lx is pool %u's memory + 0x%lx (a Switch 2 maps the "
                     "pool there on the GPU too); used as its GPU address 0x%lx (0x%lx bytes; "
                     "the word at +0x%lx reads %08x now)",
                     what, (unsigned long)a, slot, (unsigned long)off, (unsigned long)g,
                     (unsigned long)n, (unsigned long)(m - a),
                     *(const volatile uint32_t *)(uintptr_t)m);
        } else {
            O2N_INFO("NVN: %s: address 0x%lx is pool %u's memory + 0x%lx (a Switch 2 maps the "
                     "pool there on the GPU too); used as its GPU address 0x%lx (0x%lx bytes)",
                     what, (unsigned long)a, slot, (unsigned long)off, (unsigned long)g,
                     (unsigned long)n);
        }
    }
    return g ? g : a;
}

/* The CPU address of a GPU address inside a pool that has a memory block. */
const uint8_t *o2n_nvn_gpu_to_cpu(uint64_t gpu, uint64_t size)
{
    for (uint32_t i = 0, ptop = nvn_pools_top(); i < ptop; i++) {
        NvnPoolHost *h = &g_nvn.pools[i];
        if (h->used && h->cpu && __atomic_load_n(&h->state, __ATOMIC_ACQUIRE) == 1 &&
            gpu >= h->gpu && gpu - h->gpu + size <= h->size) {
            return h->cpu + (gpu - h->gpu);
        }
    }
    return 0;
}

static void cache_flush(const NvnPool *p, int64_t off, size_t n)
{
    NvnPoolHost *h = pool_host(p);
    if (!h || !h->cpu || !(h->flags & NVN_POOL_CPU_CACHED) || off < 0 ||
        (uint64_t)off >= h->size || !n) {
        return; /* no CPU memory (a virtual pool) or nothing cached */
    }
    if ((uint64_t)off + n > h->size) {
        n = (size_t)(h->size - (uint64_t)off);
    }
    dcache_flush(h->cpu + off, n);
}

/* --- watched textures: how their data arrives (diagnostic) --------------------
 *
 * Watched are packaged textures and block-compressed ones (asset data). Data
 * the game puts into a texture's storage itself (a CPU write or a raw buffer
 * copy) is tiled for the Switch 2, whose GOBs swap offset bits 5 and 6
 * against the X1 (the 32-byte chunks at +32 and +64 of every 128 bytes trade
 * places); data written through the GPU or WriteTexels is tiled by whoever
 * writes it. Converting needs the moment the data is in the storage, and the
 * game writes it after nvnTextureInitialize (its loader allocates the
 * storage just before). This tracker finds out how:
 * a signature of the first 4 KiB of the storage is taken at init and compared
 * at the first registration, at each supervisor status tick and at the stop
 * (a CPU write, flushed or not), and GPU writes into the storage are noted (a
 * buffer copy over its address range, or a texture-targeted copy or
 * WriteTexels, which the GPU or the runtime tiles itself). The first
 * PKG_TRACK watched textures are tracked; nothing is changed. */

#define PKG_TRACK 256
#define PKG_SAMPLE 4096u
#define PKG_ZERO_INIT 0x1u   /* first bytes zero at nvnTextureInitialize */
#define PKG_REGISTERED 0x2u  /* registered in a texture pool */
#define PKG_DATA_AT_REG 0x4u /* changed since init by the first registration */
#define PKG_FLUSHED 0x8u     /* a FlushMappedRange covered its storage */
#define PKG_COPIED 0x10u     /* a CopyBufferToBuffer wrote into its storage */
#define PKG_CHANGED 0x20u    /* the first bytes differ from init (any check) */
#define PKG_TEX_WRITE 0x40u  /* a texture-targeted copy or WriteTexels wrote it */
#define PKG_LOG_FIRST 8u     /* per-texture lines for the first eight only */

typedef struct {
    const NvnPool *pool; /* the game's object: read only on the game thread at init */
    uint32_t tex_slot;
    uint32_t pool_slot;
    uint32_t pool_serial; /* the runtime's pool record's serial at init */
    const uint8_t *cpu;   /* NULL: not CPU-visible */
    uint64_t off, size, gpu;
    uint64_t sig; /* signature of the first bytes at init (0: all zero) */
    uint32_t state;
    uint32_t ready; /* set (release) once the fields above are filled */
} PkgTrack;

static PkgTrack g_pkg[PKG_TRACK];

static bool pkg_watched(const NvnTex *t)
{
    return t->has_layout || format_block_w(t->format) > 1;
}
static uint32_t g_pkg_n; /* entries claimed */
static uint32_t g_pkg_total;
static uint32_t g_pkg_events; /* bumped on every state change, for the status line */
static uint32_t g_pkg_ticks;  /* supervisor status checks so far */

/* The filled entry i, or NULL. */
static PkgTrack *pkg_entry(uint32_t i)
{
    return __atomic_load_n(&g_pkg[i].ready, __ATOMIC_ACQUIRE) ? &g_pkg[i] : NULL;
}

static uint32_t pkg_count(void)
{
    uint32_t n = __atomic_load_n(&g_pkg_n, __ATOMIC_RELAXED);
    return n < PKG_TRACK ? n : PKG_TRACK;
}

/* Sets bits in an entry's state; returns the bits that were already set. */
static uint32_t pkg_mark(PkgTrack *e, uint32_t bits)
{
    uint32_t old = __atomic_fetch_or(&e->state, bits, __ATOMIC_RELAXED);
    if ((old & bits) != bits) {
        __atomic_add_fetch(&g_pkg_events, 1, __ATOMIC_RELAXED);
    }
    return old;
}

/* Signature of the first 4 KiB (or less) of a storage range; 0 only when all
   of it is zero (or practically never otherwise). */
static uint64_t pkg_sig(const uint8_t *p, uint64_t n)
{
    if (!p) {
        return 0;
    }
    uint64_t lim = n < PKG_SAMPLE ? n : PKG_SAMPLE, h = 0, any = 0;
    for (uint64_t i = 0; i + 8 <= lim; i += 8) {
        uint64_t w = *(const volatile uint64_t *)(p + i);
        any |= w;
        h = (h << 7 | h >> 57) ^ w;
        h *= 0x9E3779B97F4A7C15ull;
    }
    return any ? (h ? h : 1) : 0;
}

/* Whether the entry's pool is still the one it was made on. Asked from the
   runtime's own pool record: the supervisor thread must not read the game's
   NvnPool object, whose memory the game may have freed and unmapped (a run
   crashed there, in a status check). */
static bool pkg_pool_alive(const PkgTrack *e)
{
    uint32_t s = e->pool_slot;
    if (!s || s > NVN_MAX_POOLS) {
        return false;
    }
    const NvnPoolHost *h = &g_nvn.pools[s - 1];
    return __atomic_load_n(&h->used, __ATOMIC_ACQUIRE) &&
           __atomic_load_n(&h->serial, __ATOMIC_RELAXED) == e->pool_serial;
}

/* Whether the bytes pkg_check reads (the signature sample, and the 72 bytes
   of its log line) are mapped readable now. The supervisor thread has no
   fault handler for lazy or given-back memory of a live pool. */
static bool pkg_mapped(const PkgTrack *e)
{
    uint64_t want = e->size < PKG_SAMPLE ? e->size : PKG_SAMPLE;
    uint64_t a = (uint64_t)(uintptr_t)e->cpu, end = a + (want < 72 ? 72 : want);
    while (a < end) {
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, a)) || !(mi.perm & Perm_R) || mi.type == 0 ||
            mi.addr + mi.size <= a) {
            return false;
        }
        a = mi.addr + mi.size;
    }
    return true;
}

static void pkg_summary(const char *why)
{
    uint32_t n = pkg_count();
    uint32_t zi = 0, reg = 0, dr = 0, ch = 0, fl = 0, cp = 0, tw = 0, unconv = 0;
    for (uint32_t i = 0; i < n; i++) {
        PkgTrack *e = pkg_entry(i);
        if (!e) {
            continue;
        }
        uint32_t s = __atomic_load_n(&e->state, __ATOMIC_RELAXED);
        zi += !!(s & PKG_ZERO_INIT);
        reg += !!(s & PKG_REGISTERED);
        dr += !!(s & PKG_DATA_AT_REG);
        ch += !!(s & PKG_CHANGED);
        fl += !!(s & PKG_FLUSHED);
        cp += !!(s & PKG_COPIED);
        tw += !!(s & PKG_TEX_WRITE);
        /* In a CPU-visible pool, data present at nvnTextureInitialize is
           converted from the Switch 2's tiling there (raw_init), and what a
           flush covers at the flush (raw_flush); a change without either is
           drawn unconverted. */
        unconv += e->cpu && (s & PKG_CHANGED) &&
                  !(s & (PKG_FLUSHED | PKG_COPIED | PKG_TEX_WRITE));
    }
    static bool unconv_said;
    if (unconv && !__atomic_exchange_n(&unconv_said, true, __ATOMIC_RELAXED)) {
        O2N_ERR("NVN: %u packaged texture(s) in a CPU-visible pool changed after "
                "nvnTextureInitialize without a flush: the new data is drawn in the Switch 2's "
                "tiling, not converted",
                unconv);
    }
    O2N_INFO("NVN: watched textures (%s): %u made, %u tracked; empty at init %u; registered "
             "%u, changed by then %u; changed at any check %u; flushed by the game %u; GPU "
             "buffer copy into the storage %u; texture copy or WriteTexels %u",
             why, __atomic_load_n(&g_pkg_total, __ATOMIC_RELAXED), n, zi, reg, dr, ch, fl, cp,
             tw);
}

/* skip: bytes of levels left out at the storage's start (tex_cut): the
   entry watches the storage from the cut on, since those bytes are given
   back and a read would map them again. */
static void pkg_init(const NvnTex *t, uint64_t skip)
{
    uint32_t total = __atomic_add_fetch(&g_pkg_total, 1, __ATOMIC_RELAXED);
    if (total == 64 || total == 512 || total % 4096 == 0) {
        pkg_summary("so far");
    }
    const NvnPool *p = t->pool;
    if (!p || p->magic != NVN_POOL_MAGIC) {
        return;
    }
    uint32_t i = __atomic_fetch_add(&g_pkg_n, 1, __ATOMIC_RELAXED);
    if (i >= PKG_TRACK) {
        return;
    }
    PkgTrack *e = &g_pkg[i];
    e->pool = p;
    e->tex_slot = t->slot;
    e->pool_slot = p->slot;
    e->pool_serial = p->slot && p->slot <= NVN_MAX_POOLS
                         ? __atomic_load_n(&g_nvn.pools[p->slot - 1].serial, __ATOMIC_RELAXED)
                         : 0;
    skip = skip < t->storage_size ? skip : 0;
    e->off = (uint64_t)t->off + skip;
    e->size = t->storage_size - skip;
    e->cpu = (p->flags & NVN_POOL_CPU_NO_ACCESS) || !p->mem ? NULL : p->mem + t->off + skip;
    e->gpu = t->gpu;
    e->sig = pkg_sig(e->cpu, e->size);
    e->state = e->cpu && !e->sig ? PKG_ZERO_INIT : 0;
    __atomic_store_n(&e->ready, 1, __ATOMIC_RELEASE);
    if (i < PKG_LOG_FIRST) {
        O2N_INFO("NVN: watched texture %u (format 0x%x, %dx%d, %d levels, %s): pool %u flags "
                 "0x%x, offset 0x%lx, 0x%lx bytes, layout bytes %02x %02x; storage %s at init",
                 t->slot, t->format, t->width, t->height, t->levels,
                 t->has_layout ? "packaged" : "compressed", p->slot, p->flags,
                 (unsigned long)t->off, (unsigned long)t->storage_size, t->layout[0],
                 t->layout[1],
                 !e->cpu ? "not CPU-visible" : (e->state & PKG_ZERO_INIT) ? "empty" : "filled");
    }
}

/* Compares the entry's first bytes with init; logs the first change. when
   and tick (the supervisor's status count, 0 before the first) say where. */
static void pkg_check(PkgTrack *e, uint32_t i, const char *when, uint32_t tick)
{
    if (!e->cpu || (__atomic_load_n(&e->state, __ATOMIC_RELAXED) & PKG_CHANGED)) {
        return;
    }
    if (pkg_sig(e->cpu, e->size) == e->sig ||
        (pkg_mark(e, PKG_CHANGED) & PKG_CHANGED) || i >= PKG_LOG_FIRST) {
        return;
    }
    const uint8_t *b = e->cpu;
    O2N_INFO("NVN: watched texture %u changed since init (%s, status tick %u): %08x %08x %08x "
             "%08x | +32: %08x %08x | +64: %08x %08x",
             e->tex_slot, when, tick, o2n_rd32(b), o2n_rd32(b + 4),
             o2n_rd32(b + 8), o2n_rd32(b + 12), o2n_rd32(b + 32), o2n_rd32(b + 36),
             o2n_rd32(b + 64), o2n_rd32(b + 68));
}

static void pkg_register(uint32_t tex_slot)
{
    uint32_t n = pkg_count();
    for (uint32_t i = 0; i < n; i++) {
        PkgTrack *e = pkg_entry(i);
        if (!e || e->tex_slot != tex_slot || (pkg_mark(e, PKG_REGISTERED) & PKG_REGISTERED)) {
            continue;
        }
        bool before = __atomic_load_n(&e->state, __ATOMIC_RELAXED) & PKG_CHANGED;
        pkg_check(e, i, "at its first registration",
                  __atomic_load_n(&g_pkg_ticks, __ATOMIC_RELAXED));
        if (!before && (__atomic_load_n(&e->state, __ATOMIC_RELAXED) & PKG_CHANGED)) {
            pkg_mark(e, PKG_DATA_AT_REG);
        } else if (i < PKG_LOG_FIRST) {
            O2N_INFO("NVN: watched texture %u registered; storage %s", tex_slot,
                     !e->cpu ? "not CPU-visible"
                     : before ? "changed before" : "as at init");
        }
        if (i == 15) {
            pkg_summary("16 tracked registered");
        }
    }
}

static void pkg_flush(const NvnPool *p, int64_t off, size_t n)
{
    uint32_t cnt = pkg_count();
    for (uint32_t i = 0; i < cnt && p; i++) {
        PkgTrack *e = pkg_entry(i);
        if (e && e->pool_slot == p->slot && (uint64_t)off < e->off + e->size &&
            (uint64_t)off + n > e->off && !(pkg_mark(e, PKG_FLUSHED) & PKG_FLUSHED) &&
            i < PKG_LOG_FIRST) {
            O2N_INFO("NVN: watched texture %u: the game flushed its storage (CPU write)",
                     e->tex_slot);
        }
    }
}

static void pkg_copy(uint64_t dst, size_t n)
{
    uint32_t cnt = pkg_count();
    for (uint32_t i = 0; i < cnt; i++) {
        PkgTrack *e = pkg_entry(i);
        if (e && e->gpu && dst < e->gpu + e->size && dst + n > e->gpu &&
            !(pkg_mark(e, PKG_COPIED) & PKG_COPIED) && i < PKG_LOG_FIRST) {
            O2N_INFO("NVN: watched texture %u: a GPU buffer copy writes into its storage "
                     "(0x%lx bytes)",
                     e->tex_slot, (unsigned long)n);
        }
    }
}

/* --- Switch 2 tiled data the CPU writes ---------------------------------------
 *
 * The game loads its block-linear textures by writing their file data, which
 * its tools tiled for the Switch 2, straight into the storage and flushing it
 * (run 30: all 256 watched compressed textures; none came through a GPU
 * copy). The Switch 2's GOBs swap offset bits 5 and 6 against the X1's (an
 * emulator's decoder, NativeGobOffset; not measured on hardware here): of
 * every 128 bytes, the 32-byte chunks at +32 and +64 trade places. At the
 * game's flush the runtime exchanges them in place. Block heights and mip
 * offsets are taken to be equal (the runtime gives textures NVN's block
 * heights; that NVN2 picks the same ones is unverified).
 *
 * A texture is a candidate from nvnTextureInitialize until its whole storage
 * has been converted: block-linear, not a render target (COMPRESSIBLE,
 * DISPLAY), in a CPU-visible pool. It stops being one when the GPU writes it
 * (a texture copy, WriteTexels, a render target or image binding) or it is
 * finalized. A flush converts the part of a candidate's storage it covers;
 * the converted range is kept so no byte is exchanged twice, and a part the
 * exchange leaves unchanged (both chunks equal, zeros) does not count as
 * converted.
 *
 * Another title writes the data before nvnTextureInitialize and never
 * flushes after (Fast Fusion, seen on hardware: 168 watched textures filled
 * at init, none flushed). So an asset texture (packaged or block-compressed)
 * whose storage is not empty at init is converted there (raw_init), its
 * whole storage at once. Its mark after the exchange (RawMark: raw_sig's
 * samples and two probes) is kept twice: in the candidate, so a later flush
 * of the same data converts nothing and a flush of data the game wrote again
 * is converted as any; and in a table by CPU address, so a texture made again
 * over data already converted (after the first was finalized, or in a pool
 * made again over the same memory) is not exchanged a second time.
 *
 * Storage a flush converted whole goes into that table too (raw_flush).
 * Pokopia loads its 1024x1024 cloud shadow mask (mostly flat white) into the
 * same storage more than once, each time making the texture, writing the
 * file's bytes and flushing. The first load was converted at its flush. The
 * next init found that converted copy and no entry (flushes noted none), and
 * exchanged it back to the Switch 2's order; the game then wrote the same
 * bytes, and its flush found what the init had left: nothing converted. The
 * shadows' edges came out as scattered blocks (two
 * of them: in each the mask's init was "found converted" and a flush that
 * found its data unchanged followed each of its inits). Now the init finds
 * the flush's entry and leaves the old copy, and the flush sees the new copy
 * by the probes below.
 *
 * The samples alone cannot tell converted data from the same data written
 * again in the Switch 2's order wherever the exchange changes nothing (both
 * chunks equal: flat colour, such as that mask's white). So the mark also
 * keeps two probes: words of 128-byte units whose chunks differ, as they
 * read after the exchange. Data counts as converted only where its samples
 * and both probes match (raw_holds): the same data in the Switch 2's order
 * reads the probes' words exchanged. Data with no unequal chunks has no
 * probe and never counts as converted (converting it again changes
 * nothing; other data written over it since is converted).
 *
 * A texture with levels left out (texture_size, tex_cut) is a candidate for
 * the part from the cut on only: that part is what is converted, signed and
 * compared, and the bytes of the levels left out are never read, since they
 * are given back after the texture's image is made (a read would map them
 * again as zero). Its entries keep where its storage starts (base, and the
 * table's cpu), so a texture made over the same storage still meets them. */

#define RAW_MAX 4096u
#define RAW_LOG_FIRST 8u
#define RAW_LOG_MORE 32u /* lines for rarer events (raw_init, raw_flush) */

/* What converted storage reads as (raw_mark, raw_holds). */
#define RAW_PROBES 2u
#define RAW_NO_PROBE 0xFFFFFFFFu
typedef struct {
    uint64_t sig; /* raw_sig after the exchange */
    /* Probes: the word index (from the storage's start) of a word at +32 of
       a 128-byte unit, a its value there and b the word 32 bytes on, with
       a != b; RAW_NO_PROBE: none. */
    uint32_t at[RAW_PROBES], a[RAW_PROBES], b[RAW_PROBES];
} RawMark;

typedef struct {
    uint32_t slot, pool_slot;
    uint64_t off, end; /* the storage from its cut on (all of it if none), pool offsets */
    uint64_t lo, hi;   /* its converted part (lo == hi: none yet) */
    uint64_t gpu;
    RawMark mark; /* converted at init (raw_init): the storage after the exchange */
    bool at_init;
    bool again; /* raw_init found it converted before and left it */
    uint64_t base; /* where the storage starts (off without the levels left out) */
} RawTex;

/* Storage converted whole, at init (raw_init) or by the game's flushes
   (raw_flush), by CPU address: a table of RAW_INIT_MAX slots, each address in
   a window of RAW_INIT_WAYS slots from its hash; a full window replaces its
   entry noted first. 56 bytes a slot. Under g_raw_lock. */
#define RAW_INIT_MAX 16384u
#define RAW_INIT_WAYS 8u
typedef struct {
    uint64_t cpu;        /* the storage's start; 0: a free slot */
    uint32_t size, skip; /* bytes; skip: levels left out at its start (tex_cut) */
    uint32_t stamp;      /* when it was noted */
    bool flush;          /* converted by flushes (raw_flush), not at init */
    RawMark mark;        /* of the storage from skip on */
} RawInit;
static RawInit g_raw_init[RAW_INIT_MAX];
static uint32_t g_raw_init_stamp;
static uint64_t g_raw_init_done, g_raw_init_bytes, g_raw_init_again, g_raw_init_flushed,
    g_raw_init_rewritten, g_raw_init_overlaps, g_raw_init_grown, g_raw_taken,
    g_raw_init_noted_flush, g_raw_init_big_logged, g_raw_init_again_rewritten;

static RawTex g_raw[RAW_MAX];
static uint32_t g_raw_n;
static O2nSpin g_raw_lock = O2N_SPIN_INIT;
/* Under g_raw_lock: */
static uint64_t g_raw_made, g_raw_done, g_raw_partial, g_raw_bytes, g_raw_gone, g_raw_full,
    g_raw_split, g_raw_alias, g_raw_copies;
static uint64_t g_raw_logged; /* g_raw_done when the last summary was written */
static uint64_t g_raw_init_logged; /* inits counted then (raw_init) */

/* Exchanges the 32-byte chunks at +32 and +64 of every 128 bytes; whether
   any pair differed. */
static bool raw_swap(uint8_t *p, uint64_t n)
{
    /* P3R fork (sf190): in vector registers. The game's pools are uncached for the CPU here, and a read of 32 bytes costs what one of
       eight does. */
    uint64_t diff = 0;
    for (uint64_t i = 0; i + 128 <= n; i += 128) {
        uint64_t d;
        __asm__ volatile("ldp q0, q1, [%1, #32]\n\t"
                         "ldp q2, q3, [%1, #64]\n\t"
                         "stp q2, q3, [%1, #32]\n\t"
                         "stp q0, q1, [%1, #64]\n\t"
                         "eor v0.16b, v0.16b, v2.16b\n\t"
                         "eor v1.16b, v1.16b, v3.16b\n\t"
                         "orr v0.16b, v0.16b, v1.16b\n\t"
                         "umaxv s0, v0.4s\n\t"
                         "fmov %w0, s0"
                         : "=r"(d)
                         : "r"(p + i)
                         : "v0", "v1", "v2", "v3", "memory");
        diff |= d;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    return diff != 0;
}

void o2n_raw_read(void *to, const void *from, uint32_t n)
{
    uint8_t *d = to;
    const uint8_t *f = from;
    for (uint32_t i = 0; i + 32u <= n; i += 32u) {
        __asm__ volatile("ldp q0, q1, [%1]\n\tstp q0, q1, [%0]" ::"r"(d + i), "r"(f + i) : "v0", "v1", "memory");
    }
}

/* A signature of n bytes of storage: 16 samples of 512 bytes spread evenly
   from its start to its end (pkg_sig), so data written over any sizeable
   part of it changes the signature; 0 if every sample is zero. */
#define RAW_SIG_SAMPLES 16u
#define RAW_SIG_BYTES 512u
/* P3R fork (sf190): the samples are read in vector registers (the memory is uncached for the CPU: 32 bytes cost what 8 did). A piece
   of storage at byte `at` goes into w, words of 8 bytes; m (may be NULL) gets the first unequal pair of chunks met, and the first
   one from the middle of the n bytes on (raw_probe's). n a multiple of 128. */
static void raw_piece(const uint8_t *p, uint64_t at, uint32_t bytes, uint64_t n, uint64_t *w, RawMark *m)
{
    o2n_raw_read(w, p + at, bytes);
    for (uint32_t u = 0; m && u + 16u <= bytes / 8u; u += 16u) {
        const uint64_t *a = w + u + 4u, *b = w + u + 8u;
        for (uint32_t k = 0; k < 4u; k++) {
            const uint64_t x = a[k], y = b[k];
            if (x == y) {
                continue;
            }
            const uint32_t half = (uint32_t)x == (uint32_t)y; /* the pair's first unequal word */
            const uint64_t word = (at + 8ull * (u + 4u + k)) / 4u + half;
            for (uint32_t i = 0; i < RAW_PROBES && word < RAW_NO_PROBE; i++) {
                if (m->at[i] == RAW_NO_PROBE && word * 4u >= (i ? n / 2u & ~127ull : 0)) {
                    m->at[i] = (uint32_t)word;
                    m->a[i] = (uint32_t)(x >> (32u * half));
                    m->b[i] = (uint32_t)(y >> (32u * half));
                    break;
                }
            }
        }
    }
}

/* pkg_sig's sum over the words of a piece. */
static void raw_sum(const uint64_t *w, uint32_t words, uint64_t *h, uint64_t *any)
{
    for (uint32_t i = 0; i < words; i++) {
        *any |= w[i];
        *h = (*h << 7 | *h >> 57) ^ w[i];
        *h *= 0x9E3779B97F4A7C15ull;
    }
}

static uint64_t raw_sig_of(const uint8_t *p, uint64_t n, RawMark *m)
{
    uint64_t w[RAW_SIG_BYTES / 8u] __attribute__((aligned(16)));
    uint64_t h = 0, any = 0;
    if (n <= RAW_SIG_SAMPLES * RAW_SIG_BYTES) {
        const uint64_t lim = n < PKG_SAMPLE ? n : PKG_SAMPLE;
        for (uint64_t at = 0; at + 128u <= lim; at += RAW_SIG_BYTES) {
            const uint32_t len = (uint32_t)(lim - at < RAW_SIG_BYTES ? lim - at : RAW_SIG_BYTES);
            raw_piece(p, at, len, n, w, m);
            raw_sum(w, len / 8u, &h, &any);
        }
        return any ? (h ? h : 1) : 0;
    }
    const uint64_t span = n - RAW_SIG_BYTES;
    for (uint64_t i = 0; i < RAW_SIG_SAMPLES; i++) {
        const uint64_t at = (span * i / (RAW_SIG_SAMPLES - 1)) & ~127ull;
        uint64_t s = 0, z = 0;
        raw_piece(p, at, RAW_SIG_BYTES, n, w, m);
        raw_sum(w, RAW_SIG_BYTES / 8u, &s, &z);
        const uint64_t v = z ? (s ? s : 1) : 0; /* pkg_sig of the sample */
        any |= v;
        h = (h << 23 | h >> 41) ^ (v + 0x632BE59BD9B4E019ull * (i + 1));
        h *= 0x9E3779B97F4A7C15ull;
    }
    return any ? (h ? h : 1) : 0;
}

static uint64_t raw_sig(const uint8_t *p, uint64_t n)
{
    return raw_sig_of(p, n, NULL);
}

static bool page_mapped(const void *p);

/* raw_sig, but only where every byte it reads is mapped: false (and nothing
   read) if a sample lies in memory never mapped or given back, which a read
   would map again as zero. */
static bool raw_sig_mapped(const uint8_t *p, uint64_t n, uint64_t *out)
{
    if (n <= RAW_SIG_SAMPLES * RAW_SIG_BYTES) {
        uint64_t lim = n < PKG_SAMPLE ? n : PKG_SAMPLE;
        if (!lim || !page_mapped(p) || !page_mapped(p + lim - 1)) {
            return false;
        }
    } else {
        uint64_t span = n - RAW_SIG_BYTES;
        for (uint64_t i = 0; i < RAW_SIG_SAMPLES; i++) {
            uint64_t at = (span * i / (RAW_SIG_SAMPLES - 1)) & ~127ull;
            if (!page_mapped(p + at) || !page_mapped(p + at + RAW_SIG_BYTES - 1)) {
                return false;
            }
        }
    }
    *out = raw_sig(p, n);
    return true;
}

/* A probe for raw_mark: the first word pair from byte `from` (a multiple of
   128) on that differs between the chunks at +32 and +64 of a 128-byte unit,
   in pages that are mapped (a read elsewhere would map them again as zero). */
static bool raw_probe(const uint8_t *p, uint64_t n, uint64_t from, uint32_t *at, uint32_t *a,
                      uint32_t *b)
{
    bool mapped = false;
    for (uint64_t i = from; i + 128 <= n; i += 128) {
        if (i == from || !(((uintptr_t)(p + i)) & 0xFFF)) {
            mapped = page_mapped(p + i);
        }
        if (!mapped) {
            continue;
        }
        uint32_t w[16] __attribute__((aligned(16))); /* (sf190) both chunks at once */
        o2n_raw_read(w, p + i + 32, 64);
        for (uint32_t k = 0; k < 8; k++) {
            uint32_t u = w[k], v = w[k + 8];
            if (u != v && (i + 32) / 4 + k < RAW_NO_PROBE) {
                *at = (uint32_t)((i + 32) / 4 + k);
                *a = u;
                *b = v;
                return true;
            }
        }
    }
    return false;
}

/* The mark of n bytes of converted storage: raw_sig, and probes from its
   start and from its middle on. P3R fork (sf190): the probes are taken from the samples; only when none of them has an unequal pair
   is the storage searched for one (no probe has to mean that there is none anywhere). */
static void raw_mark(const uint8_t *p, uint64_t n, RawMark *m)
{
    for (uint32_t i = 0; i < RAW_PROBES; i++) {
        m->at[i] = RAW_NO_PROBE;
        m->a[i] = m->b[i] = 0;
    }
    m->sig = raw_sig_of(p, n, m);
    if (m->at[0] == RAW_NO_PROBE) {
        (void)raw_probe(p, n, 0, &m->at[0], &m->a[0], &m->b[0]); /* none: the exchange changes nothing */
    }
}

/* P3R fork (sf190): whether n bytes are all zero; the first that is not ends it (pkg_sig read 4 KiB of every texture). */
static bool raw_empty(const uint8_t *p, uint64_t n)
{
    for (uint64_t i = 0; i + 32u <= n; i += 32u) {
        uint64_t w[4] __attribute__((aligned(16)));
        o2n_raw_read(w, p + i, 32);
        if (w[0] | w[1] | w[2] | w[3]) {
            return false;
        }
    }
    return true;
}

/* Whether n bytes of storage still hold what their mark was taken from:
   the same samples, and every probe's words as they were (not exchanged).
   A mark with no probe never holds: its data read the same in both orders,
   so converting it again changes nothing, and data written over it since
   (in places no sample reads) is converted. mapped: only where every byte
   read is mapped (raw_sig_mapped). */
static bool raw_holds(const uint8_t *p, uint64_t n, const RawMark *m, bool mapped)
{
    uint64_t s = 0;
    if (mapped) {
        if (!raw_sig_mapped(p, n, &s)) {
            return false;
        }
    } else {
        s = raw_sig(p, n);
    }
    if (s != m->sig || m->at[0] == RAW_NO_PROBE) {
        return false;
    }
    for (uint32_t i = 0; i < RAW_PROBES; i++) {
        if (m->at[i] == RAW_NO_PROBE) {
            continue;
        }
        const uint8_t *w = p + (uint64_t)m->at[i] * 4;
        if ((uint64_t)m->at[i] * 4 + 36 > n || !page_mapped(w)) {
            return false;
        }
        if (*(const volatile uint32_t *)w != m->a[i] ||
            *(const volatile uint32_t *)(w + 32) != m->b[i]) {
            return false;
        }
    }
    return true;
}

/* The first slot of an address's window in g_raw_init. */
static uint32_t raw_init_hash(uint64_t cpu)
{
    return (uint32_t)(((cpu >> 7) * 0x9E3779B97F4A7C15ull) >> 40) & (RAW_INIT_MAX - 1);
}

/* Notes storage converted whole (from skip on, its mark taken after the
   exchange): a slot of the same storage is taken again, else a free one, else
   the one noted first in the window. Lock held. */
static void raw_init_note(uint64_t cpu, uint64_t size, uint64_t skip, const RawMark *m,
                          bool flush)
{
    if (!cpu || size > UINT32_MAX || skip >= size) {
        return;
    }
    uint32_t h0 = raw_init_hash(cpu), pick = RAW_INIT_MAX, oldest = RAW_INIT_MAX;
    for (uint32_t k = 0; k < RAW_INIT_WAYS && pick == RAW_INIT_MAX; k++) {
        uint32_t i = (h0 + k) & (RAW_INIT_MAX - 1);
        const RawInit *r = &g_raw_init[i];
        if (r->cpu == cpu && r->size == size && r->skip == skip) {
            pick = i;
        } else if (!r->cpu) {
            oldest = oldest == RAW_INIT_MAX || g_raw_init[oldest].cpu ? i : oldest;
        } else if (oldest == RAW_INIT_MAX ||
                   (g_raw_init[oldest].cpu &&
                    g_raw_init_stamp - r->stamp > g_raw_init_stamp - g_raw_init[oldest].stamp)) {
            oldest = i;
        }
    }
    if (pick == RAW_INIT_MAX) {
        pick = oldest;
    }
    g_raw_init[pick] = (RawInit){.cpu = cpu,
                                 .size = (uint32_t)size,
                                 .skip = (uint32_t)skip,
                                 .stamp = g_raw_init_stamp++,
                                 .flush = flush,
                                 .mark = *m};
}

/* Removes candidate i. Lock held. */
static void raw_remove(uint32_t i)
{
    NvnTexHost *h = nvn_tex_host(g_raw[i].slot);
    if (h) {
        __atomic_store_n(&h->raw, 0, __ATOMIC_RELAXED);
    }
    g_raw[i] = g_raw[--g_raw_n];
}

/* Whether candidate o, converted at its init, still holds what it was left
   with (its mark). Lock held. */
static bool raw_intact(const NvnPool *p, const RawTex *o)
{
    return raw_holds(p->mem + o->off, o->end - o->off, &o->mark, false);
}

/* Whether the texture became a candidate (not one over a candidate's
   storage). at_init: raw_init runs for it next (pkg_watched). skip: bytes of
   levels left out at the storage's start (tex_cut), never read. */
static bool raw_add(const NvnTex *t, bool at_init, uint64_t skip)
{
    const NvnPool *p = t->pool;
    if (t->target == NVN_TARGET_BUFFER || !p || p->magic != NVN_POOL_MAGIC || !p->mem ||
        (p->flags & NVN_POOL_CPU_NO_ACCESS) || t->off < 0 || (t->off & 127) ||
        t->storage_size < 128 || (t->storage_size & 127) || (skip & 127) ||
        skip >= t->storage_size ||
        (t->flags & (NVN_TEX_LINEAR | NVN_TEX_LINEAR_RENDER_TARGET | NVN_TEX_COMPRESSIBLE |
                     NVN_TEX_DISPLAY))) {
        return false;
    }
    NvnTexHost *h = nvn_tex_host(t->slot);
    if (!h) {
        return false;
    }
    uint64_t off = (uint64_t)t->off;
    o2n_spin_lock(&g_raw_lock);
    for (uint32_t i = 0; i < g_raw_n; i++) {
        /* A second texture over the same storage: the first one converts it.
           Unless the first was converted at its init and the game has written
           other data there since, or the second reaches further: then the
           second takes its place, and raw_init converts what the first did
           not cover (only if raw_init runs for it: else a later flush would
           convert the first one's part again). */
        if (g_raw[i].pool_slot == p->slot && g_raw[i].base == off) {
            if (at_init && g_raw[i].at_init &&
                (off + t->storage_size > g_raw[i].end || !raw_intact(p, &g_raw[i]))) {
                g_raw_taken++;
                raw_remove(i);
                break;
            }
            g_raw_alias++;
            o2n_spin_unlock(&g_raw_lock);
            return false;
        }
    }
    if (g_raw_n == RAW_MAX) {
        g_raw_full++;
        raw_remove(0);
    }
    g_raw[g_raw_n++] = (RawTex){.slot = t->slot,
                                .pool_slot = p->slot,
                                .off = off + skip,
                                .end = off + t->storage_size,
                                .gpu = t->gpu,
                                .base = off};
    g_raw_made++;
    __atomic_store_n(&h->raw, 1, __ATOMIC_RELAXED);
    o2n_spin_unlock(&g_raw_lock);
    return true;
}

/* An asset texture just made a candidate (raw_add) whose storage holds data
   at nvnTextureInitialize: converted there, except for what an earlier init
   at the same address converted and still holds (the list's signature over
   that init's size: a texture over the same data with fewer levels, or more,
   is not converted twice). Storage that starts elsewhere but overlaps a
   candidate converted at its init is counted and logged, not handled: no
   title has shown it. skip: bytes of levels left out at the storage's start
   (tex_cut): not read, not converted. An earlier init's part counts as
   converted up to its end, the levels it left out included (they were given
   back, and an exchange would map them again). Game thread.
   P3R fork (sf192): late: called for a texture that waited (late_*), which may be no candidate any more. */
static void raw_init_run(const NvnTex *t, uint64_t skip, bool late)
{
    const NvnPool *p = t->pool;
    uint8_t *s = p->mem + t->off;
    uint64_t n = t->storage_size;
    if (skip >= n) {
        return;
    }
    uint64_t kn = n - skip;
    if (raw_empty(s + skip, kn < PKG_SAMPLE ? kn : PKG_SAMPLE)) {
        return; /* empty: the game fills it later, a flush converts it */
    }
    uint64_t cpu = (uint64_t)(uintptr_t)s, room = p->size - (uint64_t)t->off;
    bool swapped = false;
    uint64_t covered = 0;
    RawMark mark;
    o2n_spin_lock(&g_raw_lock);
    RawTex *e = NULL;
    for (uint32_t i = 0; i < g_raw_n && !e; i++) {
        e = g_raw[i].slot == t->slot ? &g_raw[i] : NULL;
    }
    RawTex own; /* (sf192) */
    if (!e && late) {
        own = (RawTex){.slot = t->slot, .pool_slot = p->slot, .off = (uint64_t)t->off + skip, .end = (uint64_t)t->off + n,
                       .base = (uint64_t)t->off};
        e = &own;
    }
    if (!e) {
        o2n_spin_unlock(&g_raw_lock);
        return;
    }
    bool by_flush = false; /* the entry that covered it: converted by flushes */
    for (uint32_t k = 0, h0 = raw_init_hash(cpu); k < RAW_INIT_WAYS; k++) {
        const RawInit *r = &g_raw_init[(h0 + k) & (RAW_INIT_MAX - 1)];
        if (r->cpu == cpu && r->size > covered && r->size <= room && r->skip < r->size &&
            raw_holds(s + r->skip, r->size - r->skip, &r->mark, true)) {
            covered = r->size;
            by_flush = r->flush;
        }
    }
    uint64_t from = covered > skip ? covered : skip;
    bool again = from >= n;
    if (again) {
        g_raw_init_again++;
    } else {
        const uint64_t t0 = armGetSystemTick();
        swapped = raw_swap(s + from, n - from);
        dcache_flush(s + from, n - from);
        __atomic_add_fetch(&g_o2n_late_n[late ? LATEN_DONE_BYTES : LATEN_INIT_BYTES], n - from, __ATOMIC_RELAXED);
        __atomic_add_fetch(&g_o2n_late_n[late ? LATEN_DONE_TICKS : LATEN_INIT_TICKS], armGetSystemTick() - t0, __ATOMIC_RELAXED);
        g_raw_init_done++;
        g_raw_init_bytes += n - from;
        g_raw_init_grown += covered != 0;
    }
    raw_mark(s + skip, kn, &mark);
    if (!again) {
        raw_init_note(cpu, n, skip, &mark, false);
    }
    e->lo = e->off;
    e->hi = e->end;
    e->at_init = true;
    e->again = again;
    e->mark = mark;
    /* Overlap with a candidate converted at its init that starts elsewhere. */
    uint32_t o_slot = 0;
    uint64_t o_off = 0, o_end = 0;
    for (uint32_t i = 0; i < g_raw_n && !o_slot; i++) {
        const RawTex *o = &g_raw[i];
        if (o != e && o->pool_slot == e->pool_slot && o->at_init && o->off != e->off &&
            o->off < e->end && o->end > e->off) {
            o_slot = o->slot;
            o_off = o->off;
            o_end = o->end;
        }
    }
    uint64_t ko = o_slot ? ++g_raw_init_overlaps : 0;
    /* Lines: the first RAW_LOG_FIRST conversions (the self-test's among
       them), then up to RAW_LOG_MORE more of 512 KiB or larger; up to
       RAW_LOG_MORE textures found converted before (a few a run). */
    bool log = again ? g_raw_init_again <= RAW_LOG_MORE
                     : g_raw_init_done <= RAW_LOG_FIRST ||
                           (n >= 0x80000 && ++g_raw_init_big_logged <= RAW_LOG_MORE);
    o2n_spin_unlock(&g_raw_lock);
    if (log) {
        O2N_INFO("NVN: texture %u (format 0x%x, %dx%d, %d levels): Switch 2 tiled data in its "
                 "storage at init (pool %u + 0x%lx, 0x%lx bytes): %s",
                 t->slot, t->format, t->width, t->height, t->levels, p->slot,
                 (unsigned long)t->off, (unsigned long)n,
                 again && by_flush ? "converted before by a flush, left as it is"
                 : again           ? "converted before at an init, left as it is"
                 : covered         ? "converted past the part converted before"
                 : swapped         ? "converted there"
                                   : "converted there (the exchange changed nothing)");
    }
    if (ko && ko <= RAW_LOG_FIRST) {
        O2N_INFO("NVN: texture %u (pool %u + 0x%lx..0x%lx) overlaps texture %u (+ 0x%lx..0x%lx), "
                 "both converted at their init: the shared part was converted again if "
                 "it still held the other's data",
                 t->slot, p->slot, (unsigned long)t->off, (unsigned long)(t->off + (int64_t)n),
                 o_slot, (unsigned long)o_off, (unsigned long)o_end);
    }
}

/* --- P3R fork (sf192): textures over data that may be nobody's (o2n/latedata.h) ----------------------------------------
 *
 * A dense table under g_raw_lock, and by texture slot where in it. An entry is taken out under the lock and exchanged outside it. */
#define LATE_MAX 1024u
#define LATE_SLOTS (NVN_TEX_BLOCK * NVN_TEX_BLOCKS)
typedef struct {
    uint64_t parts, all; /* a bit for each layer and level (layer * levels + level): not written by the GPU; all of them */
    uint32_t slot, layers;
    NvnPool pool; /* the game's objects as they were: they may be gone when it is read */
    NvnTex tex;
} LateTex;
static LateTex g_late[LATE_MAX];
static uint16_t g_late_of[LATE_SLOTS + 1u]; /* 1 + its place, 0: it does not wait */
uint32_t g_o2n_late_watch;
volatile uint32_t g_o2n_late_on;
volatile uint64_t g_o2n_late_n[LATEN_N];
#define LATE_COUNT(i, v) __atomic_add_fetch(&g_o2n_late_n[i], (uint64_t)(v), __ATOMIC_RELAXED)

void o2n_late_set(uint32_t mode)
{
    g_o2n_late_on = mode == 1u;
}

bool o2n_late_has(uint32_t slot)
{
    return slot && slot <= LATE_SLOTS && __atomic_load_n(&g_late_of[slot], __ATOMIC_ACQUIRE) != 0;
}

/* Out of the table; *out, when not NULL, gets it. g_raw_lock held. */
static bool late_out(uint32_t slot, LateTex *out)
{
    const uint32_t at = slot && slot <= LATE_SLOTS ? g_late_of[slot] : 0;
    if (!at) {
        return false;
    }
    LateTex *e = &g_late[at - 1u], *last = &g_late[g_o2n_late_watch - 1u];
    if (out) {
        o2n_memcpy(out, e, sizeof(*out));
    }
    __atomic_store_n(&g_late_of[slot], 0, __ATOMIC_RELEASE);
    if (e != last) {
        o2n_memcpy(e, last, sizeof(*e));
        __atomic_store_n(&g_late_of[e->slot], (uint16_t)at, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&g_o2n_late_watch, g_o2n_late_watch - 1u, __ATOMIC_RELEASE);
    return true;
}

/* Texture t, a candidate just made whose storage raw_init would look at now, waits instead. False: it is no kind that can. */
static bool late_in(const NvnTex *t, uint64_t skip)
{
    if (!g_o2n_late_on || skip || t->cut || !t->slot || t->slot > LATE_SLOTS || t->levels < 1 || !t->pool) {
        return false;
    }
    bool partial = false;
    const uint32_t d = o2n_nvn_dk_depth(t->target, t->depth, &partial);
    const uint32_t layers = t->target == NVN_TARGET_CUBEMAP         ? 6u
                            : t->target == NVN_TARGET_CUBEMAP_ARRAY ? d * 6u
                            : t->target == NVN_TARGET_2D_ARRAY      ? d
                            : t->target == NVN_TARGET_2D            ? 1u
                                                                    : 0u;
    if (!layers || layers * (uint32_t)t->levels > 64u) {
        return false;
    }
    o2n_spin_lock(&g_raw_lock);
    const uint32_t n = g_o2n_late_watch;
    if (n == LATE_MAX) {
        o2n_spin_unlock(&g_raw_lock);
        LATE_COUNT(LATEN_FULL, 1);
        return false;
    }
    (void)late_out(t->slot, NULL);
    LateTex *e = &g_late[g_o2n_late_watch];
    const uint32_t parts = layers * (uint32_t)t->levels;
    e->parts = e->all = parts == 64u ? ~0ull : (1ull << parts) - 1u;
    e->slot = t->slot;
    e->layers = layers;
    o2n_memcpy(&e->pool, t->pool, sizeof(e->pool));
    o2n_memcpy(&e->tex, t, sizeof(e->tex));
    __atomic_store_n(&g_late_of[t->slot], (uint16_t)(g_o2n_late_watch + 1u), __ATOMIC_RELEASE);
    __atomic_store_n(&g_o2n_late_watch, g_o2n_late_watch + 1u, __ATOMIC_RELEASE);
    if (g_o2n_late_watch > g_o2n_late_n[LATEN_MOST]) {
        g_o2n_late_n[LATEN_MOST] = g_o2n_late_watch;
    }
    o2n_spin_unlock(&g_raw_lock);
    LATE_COUNT(LATEN_NOTED, 1);
    LATE_COUNT(LATEN_BYTES, t->storage_size);
    return true;
}

/* An entry taken out: what the GPU has not written of it is exchanged, here and now. */
static void late_do(LateTex *e, uint32_t why)
{
    LATE_COUNT(why, 1);
    NvnTex *t = &e->tex;
    t->pool = &e->pool;
    if (e->parts == e->all) {
        raw_init_run(t, 0, true);
        return;
    }
    /* Level l of a layer starts where the levels before it end: as large as a texture of those alone. */
    const uint32_t levels = (uint32_t)t->levels;
    const uint64_t layer = t->storage_size / e->layers;
    const uint64_t t0 = armGetSystemTick();
    for (uint32_t l = 0; l < levels; l++) {
        uint64_t at[2] = {0, layer};
        for (uint32_t k = 0; k < 2u; k++) {
            NvnTex head = *t;
            DkImageLayout lay;
            head.target = NVN_TARGET_2D;
            head.depth = 1;
            head.levels = (int32_t)(l + k);
            if (l + k && l + k < levels && o2n_nvn_layout(&head, &lay)) {
                at[k] = dkImageLayoutGetSize(&lay);
            }
        }
        for (uint32_t a = 0; a < e->layers; a++) {
            if (!(e->parts >> (a * levels + l) & 1u) || at[1] <= at[0] || at[1] > layer) {
                continue;
            }
            uint8_t *p = e->pool.mem + t->off + a * layer + at[0];
            (void)raw_swap(p, at[1] - at[0]);
            dcache_flush(p, at[1] - at[0]);
            LATE_COUNT(LATEN_LEFT_LEVELS, 1);
            LATE_COUNT(LATEN_DONE_BYTES, at[1] - at[0]);
        }
    }
    LATE_COUNT(LATEN_DONE_TICKS, armGetSystemTick() - t0);
}

static void late_end(uint32_t slot, uint32_t why)
{
    if (!o2n_late_has(slot)) {
        return;
    }
    LateTex e;
    o2n_spin_lock(&g_raw_lock);
    const bool was = late_out(slot, &e);
    o2n_spin_unlock(&g_raw_lock);
    if (was) {
        late_do(&e, why);
    }
}

void o2n_late_read(uint32_t slot)
{
    late_end(slot, LATEN_READ);
}

/* The GPU writes region r of view v of texture t (a copy just recorded), or, r NULL, writes it in another way. */
static void late_wrote(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r)
{
    if (!t || t->magic != NVN_TEX_MAGIC || !o2n_late_has(t->slot)) {
        return;
    }
    const uint32_t l = v && (v->set & NVN_VIEW_LEVELS) ? v->base_level : 0u;
    const int32_t w = t->width >> l > 0 ? t->width >> l : 1, h = t->height >> l > 0 ? t->height >> l : 1;
    if (r && l < (uint32_t)t->levels && !r->x && !r->y && r->width >= w && r->height >= h && r->z >= 0) {
        const uint32_t from = (v && (v->set & NVN_VIEW_LAYERS) ? v->min_layer : 0u) + (uint32_t)r->z,
                       n = r->depth > 0 ? (uint32_t)r->depth : 1u;
        o2n_spin_lock(&g_raw_lock);
        const uint32_t at = g_late_of[t->slot];
        bool known = false;
        if (at) {
            LateTex *e = &g_late[at - 1u];
            known = from + n <= e->layers;
            for (uint32_t a = from; known && a < from + n; a++) {
                e->parts &= ~(1ull << (a * (uint32_t)t->levels + l));
            }
            if (known && !e->parts) {
                (void)late_out(t->slot, NULL);
                LATE_COUNT(LATEN_WRITTEN, 1);
            }
        }
        o2n_spin_unlock(&g_raw_lock);
        if (known || !at) {
            return;
        }
    }
    late_end(t->slot, LATEN_PART); /* before the GPU does: what is recorded runs later */
}

/* A copy just recorded reads view v of texture t. */
static void late_source(const NvnTex *t, const NvnView *v)
{
    if (!t || t->magic != NVN_TEX_MAGIC || !o2n_late_has(t->slot)) {
        return;
    }
    const uint32_t l = v && (v->set & NVN_VIEW_LEVELS) ? v->base_level : 0u;
    o2n_spin_lock(&g_raw_lock);
    const uint32_t at = g_late_of[t->slot];
    uint64_t want = 0;
    if (at && l < (uint32_t)t->levels) {
        for (uint32_t a = 0; a < g_late[at - 1u].layers; a++) {
            want |= g_late[at - 1u].parts >> (a * (uint32_t)t->levels + l) & 1u;
        }
    }
    o2n_spin_unlock(&g_raw_lock);
    if (want) {
        late_end(t->slot, LATEN_COPIED);
    }
}

/* The game flushes [off, off + n) of pool p: it has written there, so what waits there is data. */
static void late_flushed(const NvnPool *p, uint64_t off, uint64_t n)
{
    while (__atomic_load_n(&g_o2n_late_watch, __ATOMIC_ACQUIRE)) {
        LateTex e;
        bool was = false;
        o2n_spin_lock(&g_raw_lock);
        for (uint32_t i = 0; i < g_o2n_late_watch && !was; i++) {
            const LateTex *k = &g_late[i];
            if (k->pool.slot == p->slot && (uint64_t)k->tex.off < off + n && off < (uint64_t)k->tex.off + k->tex.storage_size) {
                was = late_out(k->slot, &e);
            }
        }
        o2n_spin_unlock(&g_raw_lock);
        if (!was) {
            return;
        }
        late_do(&e, LATEN_FLUSHED);
    }
}

/* Texture t is finalized. */
static void late_gone(const NvnTex *t)
{
    if (t && t->magic == NVN_TEX_MAGIC && o2n_late_has(t->slot)) {
        o2n_spin_lock(&g_raw_lock);
        const bool was = late_out(t->slot, NULL);
        o2n_spin_unlock(&g_raw_lock);
        LATE_COUNT(LATEN_GONE, was);
    }
}

/* Pool slot goes: no texture of it can be read any more. */
static void late_pool_gone(uint32_t slot)
{
    if (!__atomic_load_n(&g_o2n_late_watch, __ATOMIC_ACQUIRE)) {
        return;
    }
    o2n_spin_lock(&g_raw_lock);
    for (uint32_t i = 0; i < g_o2n_late_watch;) {
        if (g_late[i].pool.slot == slot) {
            (void)late_out(g_late[i].slot, NULL);
            LATE_COUNT(LATEN_GONE, 1);
        } else {
            i++;
        }
    }
    o2n_spin_unlock(&g_raw_lock);
}

/* raw_init for a texture just made, or later. True: later. */
static bool raw_init(const NvnTex *t, uint64_t skip)
{
    if (late_in(t, skip)) {
        return true;
    }
    LATE_COUNT(LATEN_INIT, 1);
    raw_init_run(t, skip, false);
    return false;
}

void o2n_late_report(void)
{
    static uint64_t was[LATEN_N];
    uint64_t n[LATEN_N];
    for (uint32_t i = 0; i < LATEN_N; i++) {
        n[i] = g_o2n_late_n[i];
    }
    if (n[LATEN_NOTED] == was[LATEN_NOTED] && n[LATEN_INIT] == was[LATEN_INIT]) {
        return;
    }
#define NEW(i) (unsigned long)(n[i] - was[i])
    O2N_INFO_LONG("frame pacing: texture data that wait (%s): %lu textures (%lu MiB) made over data, %lu of them since written whole by the "
                  "GPU, %lu finalized; exchanged because read by a shader %lu, by a copy %lu, before a write into part %lu, before a "
                  "flush %lu: %lu KiB in %lu us, %lu single levels; %lu wait now (most %lu); when made %lu, %lu KiB in %lu us",
                  g_o2n_late_on ? "on" : "off", NEW(LATEN_NOTED), NEW(LATEN_BYTES) >> 20, NEW(LATEN_WRITTEN), NEW(LATEN_GONE),
                  NEW(LATEN_READ), NEW(LATEN_COPIED), NEW(LATEN_PART), NEW(LATEN_FLUSHED), NEW(LATEN_DONE_BYTES) >> 10,
                  NEW(LATEN_DONE_TICKS) * 10ul / 192ul, NEW(LATEN_LEFT_LEVELS), (unsigned long)g_o2n_late_watch,
                  (unsigned long)n[LATEN_MOST], NEW(LATEN_INIT), NEW(LATEN_INIT_BYTES) >> 10, NEW(LATEN_INIT_TICKS) * 10ul / 192ul);
#undef NEW
    o2n_memcpy(was, n, sizeof(was));
}

/* The texture is no candidate any more (finalized, or the GPU writes it). */
static void raw_drop(const NvnTex *t, bool gpu_write)
{
    if (!t || t->magic != NVN_TEX_MAGIC) {
        return;
    }
    NvnTexHost *h = nvn_tex_host(t->slot);
    if (!h || !__atomic_load_n(&h->raw, __ATOMIC_RELAXED)) {
        return;
    }
    o2n_spin_lock(&g_raw_lock);
    for (uint32_t i = 0; i < g_raw_n; i++) {
        if (g_raw[i].slot == t->slot) {
            g_raw_gone += gpu_write;
            raw_remove(i);
            break;
        }
    }
    o2n_spin_unlock(&g_raw_lock);
}

/* nvnMemoryPoolFlushMappedRange: converts what the range covers of each
   candidate's storage, before the flush itself. */
static void raw_flush(const NvnPool *p, int64_t off, size_t n)
{
    if (!(__atomic_load_n(&g_raw_n, __ATOMIC_RELAXED) | __atomic_load_n(&g_o2n_late_watch, __ATOMIC_RELAXED)) || !p || p->magic != NVN_POOL_MAGIC ||
        !p->mem || off < 0 || !n) {
        return;
    }
    uint64_t f0 = (uint64_t)off, f1 = f0 + n;
    late_flushed(p, f0, n); /* (sf192) */
    o2n_spin_lock(&g_raw_lock);
    for (uint32_t i = 0; i < g_raw_n;) {
        RawTex *e = &g_raw[i];
        if (e->pool_slot != p->slot || f0 >= e->end || f1 <= e->off) {
            i++;
            continue;
        }
        if (e->at_init) {
            /* Converted at init (raw_init): the same data flushed converts
               nothing; data the game wrote again since is converted. */
            NvnTexHost *h = nvn_tex_host(e->slot);
            if (raw_holds(p->mem + e->off, e->end - e->off, &e->mark, false)) {
                if (++g_raw_init_flushed <= RAW_LOG_MORE) {
                    O2N_INFO("NVN: texture %u (format 0x%x, %ux%u; pool %u + 0x%lx, 0x%lx "
                             "bytes): flushed holding what it held after init%s: nothing "
                             "converted",
                             e->slot, h ? h->format : 0, h ? h->width : 0, h ? h->height : 0,
                             e->pool_slot, (unsigned long)e->base,
                             (unsigned long)(e->end - e->base),
                             e->again ? " (found converted there)" : "");
                }
                raw_remove(i);
                continue;
            }
            g_raw_init_rewritten++;
            if (e->again && ++g_raw_init_again_rewritten <= RAW_LOG_MORE) {
                O2N_INFO("NVN: texture %u (format 0x%x, %ux%u; pool %u + 0x%lx): found converted "
                         "at init, written again by its flush: converted there",
                         e->slot, h ? h->format : 0, h ? h->width : 0, h ? h->height : 0,
                         e->pool_slot, (unsigned long)e->base);
            }
            e->at_init = false;
            e->again = false;
            e->lo = e->hi = 0;
        }
        /* The covered part, widened to whole 128-byte units of the storage. */
        uint64_t a = f0 > e->off ? f0 : e->off, b = f1 < e->end ? f1 : e->end;
        a = e->off + ((a - e->off) & ~127ull);
        b = e->off + ((b - e->off + 127) & ~127ull);
        bool changed = false;
        if (e->lo == e->hi) {
            changed = raw_swap(p->mem + a, b - a);
            if (changed) {
                e->lo = a;
                e->hi = b;
            }
        } else {
            if (a < e->lo) {
                changed |= raw_swap(p->mem + a, (b < e->lo ? b : e->lo) - a);
            }
            if (b > e->hi) {
                uint64_t s = a > e->hi ? a : e->hi;
                changed |= raw_swap(p->mem + s, b - s);
            }
            if (changed && a <= e->hi && b >= e->lo) {
                e->lo = a < e->lo ? a : e->lo;
                e->hi = b > e->hi ? b : e->hi;
            } else if (changed) {
                /* Two converted parts with a gap: only one range is kept;
                   the gap would be converted by a later flush over it, and
                   the part not kept a second time. */
                g_raw_split++;
                if (b - a > e->hi - e->lo) {
                    e->lo = a;
                    e->hi = b;
                }
            }
        }
        if (changed) {
            g_raw_bytes += b - a;
        }
        if (e->lo == e->off && e->hi == e->end) {
            if (g_raw_done < RAW_LOG_FIRST) {
                NvnTexHost *h = nvn_tex_host(e->slot);
                O2N_INFO("NVN: texture %u (format 0x%x, %ux%u): Switch 2 tiled data converted at "
                         "the game's flush (pool %u offset 0x%lx, 0x%lx bytes; flush 0x%lx + "
                         "0x%lx)",
                         e->slot, h ? h->format : 0, h ? h->width : 0, h ? h->height : 0,
                         e->pool_slot, (unsigned long)e->off, (unsigned long)(e->end - e->off),
                         (unsigned long)f0, (unsigned long)n);
            }
            /* Noted by address, as at init: a texture made again over this
               data (Pokopia's cloud shadow mask) must not exchange it back. */
            RawMark mk;
            raw_mark(p->mem + e->off, e->end - e->off, &mk);
            raw_init_note((uint64_t)(uintptr_t)(p->mem + e->base), e->end - e->base,
                          e->off - e->base, &mk, true);
            g_raw_init_noted_flush++;
            g_raw_done++;
            raw_remove(i);
            continue;
        }
        if (changed && g_raw_partial++ < RAW_LOG_FIRST) {
            O2N_INFO("NVN: texture %u: a flush covers part of its storage (0x%lx..0x%lx of "
                     "0x%lx..0x%lx); that part converted",
                     e->slot, (unsigned long)a, (unsigned long)b, (unsigned long)e->off,
                     (unsigned long)e->end);
        }
        i++;
    }
    o2n_spin_unlock(&g_raw_lock);
}

/* A GPU buffer copy into a candidate's storage: tiled data on a path that is
   not converted (the game's loader has one; run 30 saw none). Logged. */
static void raw_copy(uint64_t dst, size_t n)
{
    if (!__atomic_load_n(&g_raw_n, __ATOMIC_RELAXED)) {
        return;
    }
    o2n_spin_lock(&g_raw_lock);
    for (uint32_t i = 0; i < g_raw_n; i++) {
        const RawTex *e = &g_raw[i];
        if (e->gpu && dst < e->gpu + (e->end - e->off) && dst + n > e->gpu) {
            if (g_raw_copies++ < RAW_LOG_FIRST) {
                O2N_INFO("NVN: texture %u: a GPU buffer copy (0x%lx bytes) writes into its "
                         "storage; Switch 2 tiled data on that path is not converted",
                         e->slot, (unsigned long)n);
            }
            break;
        }
    }
    o2n_spin_unlock(&g_raw_lock);
}

static void raw_summary(bool final)
{
    o2n_spin_lock(&g_raw_lock);
    bool show = final ? g_raw_made != 0 : g_raw_done != g_raw_logged;
    uint64_t made = g_raw_made, done = g_raw_done, bytes = g_raw_bytes, gone = g_raw_gone,
             full = g_raw_full, split = g_raw_split, alias = g_raw_alias, copies = g_raw_copies;
    uint64_t idone = g_raw_init_done, ibytes = g_raw_init_bytes, iagain = g_raw_init_again,
             iflushed = g_raw_init_flushed, irewritten = g_raw_init_rewritten,
             ioverlaps = g_raw_init_overlaps, igrown = g_raw_init_grown, taken = g_raw_taken,
             noted = g_raw_init_noted_flush;
    uint32_t left = g_raw_n;
    show = show || (!final && idone + iagain != g_raw_init_logged);
    g_raw_logged = done;
    g_raw_init_logged = idone + iagain;
    o2n_spin_unlock(&g_raw_lock);
    if (show) {
        O2N_INFO("NVN: Switch 2 tiled CPU data: %lu candidate textures, %lu converted whole at a "
                 "flush (%lu MiB exchanged), %u waiting, %lu written by the GPU, %lu dropped "
                 "(list full), %lu with split parts, %lu aliases, %lu GPU copies in",
                 (unsigned long)made, (unsigned long)done, (unsigned long)(bytes >> 20), left,
                 (unsigned long)gone, (unsigned long)full, (unsigned long)split,
                 (unsigned long)alias, (unsigned long)copies);
        /* Short: a log line holds O2N_LOG_LINE_MAX bytes. */
        O2N_INFO("NVN: tiled CPU data at init: %lu converted (%lu MiB, %lu past an earlier "
                 "part), %lu found converted, %lu took over, %lu overlaps; then %lu flushed "
                 "unchanged, %lu written again; %lu flush conversions noted",
                 (unsigned long)idone, (unsigned long)(ibytes >> 20), (unsigned long)igrown,
                 (unsigned long)iagain, (unsigned long)taken, (unsigned long)ioverlaps,
                 (unsigned long)iflushed, (unsigned long)irewritten, (unsigned long)noted);
    }
}

/* --- Switch 2 tiled data already in CPU-inaccessible storage -----------------
 *
 * The CPU may not touch a pool made without CPU access once
 * nvnMemoryPoolInitialize has run (NVN flushes it there), so whatever data
 * such a pool holds is in it from then on: the game reads a texture file,
 * makes a pool over it and the texture in it (one title's packaged
 * textures: pools of flags 0x21, each the size of its texture). No
 * flush follows, so raw_flush never sees that data; it is converted from the
 * Switch 2's GOB order at nvnTextureInitialize instead, before the texture's
 * memory block is made. Only packaged and block-compressed textures (asset
 * data): render targets and textures the GPU fills have no data at init.
 * Each range of a pool is converted once per pool lifetime (a second
 * texture over the same storage, as a view, finds it done), and pages of
 * lazy memory never mapped (never written: zeros) are left alone.
 *
 * Data that arrives later. A page the exchange left unchanged at init (lazy
 * memory never mapped, or every chunk pair equal, as in zeros) stays
 * pending: in one title 353 of the first 4096 such textures had a first
 * page of zeros at init (late data or a corner of zeros: not known; the
 * summary line tells). At each submit (service thread, before the commands that
 * may read them) one 128-byte unit of each pending texture is probed; once
 * one has unequal chunk pairs, every pending page of that texture is
 * exchanged, and a page the exchange changes is done and cleaned from the
 * CPU's cache (the Switch 2 is coherent, so the game cleans nothing).
 * Exchanging a page whose pairs are all equal changes nothing, so a
 * pending page can be tried again safely. Not covered: a page the game has
 * written only partly when it is exchanged (the rest stays in Switch 2
 * order), and new data whose pairs are all equal (it reads the same either
 * way, but stays uncleaned). Pages under a GPU copy, clear or resolve into
 * the storage (through any texture over it), of a finalized texture or pool,
 * and of a texture still unchanged after NOCPU_PEND_SWEEPS submits are not
 * tried any more. Textures shaders may store to or the video decoder writes
 * get no pending pages. */

#define NOCPU_MAX 4096u
#define NOCPU_PEND_MAX 512u
#define NOCPU_PEND_WORDS 8192u    /* 64-bit words of page bits: 512 Ki pages */
#define NOCPU_PEND_SWEEPS 4096u   /* submits a texture with no new data is probed */
#define NOCPU_SWEEP_BYTES (4u << 20) /* exchanged per submit at most */

typedef struct {
    uint32_t pool_slot, serial;
    uint64_t off, end;
} NoCpuRange;

/* A texture with pending pages: bit i of its words is page i of its storage
   (the first and last pages may be partial). */
typedef struct {
    uint8_t *base;
    uint64_t off, size; /* in the pool */
    uint32_t id, pool_slot, serial, tex;
    uint32_t word0, nwords, npages, left;
    uint32_t cursor, sweeps;
    bool ready; /* every page was tried at init (until then the sweep leaves it) */
    bool hot;   /* new data seen: its pending pages are being exchanged */
} NoCpuPend;

static NoCpuRange g_nocpu[NOCPU_MAX];
static uint32_t g_nocpu_n;
static O2nSpin g_nocpu_lock = O2N_SPIN_INIT;
static uint64_t g_nocpu_tex, g_nocpu_bytes, g_nocpu_again, g_nocpu_zero;
/* Under g_nocpu_lock: */
static NoCpuPend g_pend[NOCPU_PEND_MAX];
static uint32_t g_pend_n, g_pend_ids, g_pend_words;
static uint64_t g_pend_bits[NOCPU_PEND_WORDS];
/* Relaxed atomics (o2n_nvn_pkg_status logs them): textures with pending
   pages, converted later (and bytes), given up (and pages), stopped (GPU
   write, finalize) and not tracked (table full). */
static uint64_t g_pend_made, g_pend_late, g_pend_late_bytes, g_pend_gaveup, g_pend_gaveup_pages,
    g_pend_stopped, g_pend_full;
/* Set once the first texture has pending pages: before, nothing looks. */
static uint32_t g_pend_n_seen;

/* Forgets the ranges of pools gone (or made again). Lock held. */
static void nocpu_compact(void)
{
    uint32_t k = 0;
    for (uint32_t i = 0; i < g_nocpu_n; i++) {
        const NvnPoolHost *h = &g_nvn.pools[g_nocpu[i].pool_slot - 1];
        if (__atomic_load_n(&h->used, __ATOMIC_RELAXED) && h->serial == g_nocpu[i].serial) {
            g_nocpu[k++] = g_nocpu[i];
        }
    }
    g_nocpu_n = k;
}

/* Page i of a pending texture: its bytes and length. */
static uint8_t *pend_page(const NoCpuPend *e, uint32_t i, uint64_t *len)
{
    uintptr_t b = (uintptr_t)e->base, end = b + e->size;
    uintptr_t lo = i ? (b & ~(uintptr_t)0xFFF) + ((uintptr_t)i << 12) : b;
    uintptr_t hi = (lo | 0xFFF) + 1;
    *len = (hi < end ? hi : end) - lo;
    return (uint8_t *)lo;
}

static bool pend_bit(const NoCpuPend *e, uint32_t i)
{
    return (g_pend_bits[e->word0 + (i >> 6)] >> (i & 63)) & 1;
}

/* Whether the page holds what was written there: not lazy memory never
   mapped, nor a chunk given back (both read zero, and a touch would map
   them). */
static bool page_mapped(const void *p)
{
    uint64_t a = (uint64_t)(uintptr_t)p;
    return (!o2n_commit_inside(&g_o2n_commit, a) || o2n_commit_mapped(&g_o2n_commit, a)) &&
           !o2n_nvn_gb_out(a);
}

/* Removes pending texture i. Lock held. */
static void pend_remove(uint32_t i)
{
    NoCpuPend *e = &g_pend[i];
    if (e->word0 + e->nwords == g_pend_words) {
        g_pend_words = e->word0; /* the last bits made: free them */
    }
    g_pend[i] = g_pend[--g_pend_n];
    if (!g_pend_n) {
        g_pend_words = 0;
    }
}

/* Moves the page bits of the pending textures together, so the space of
   those removed is used again (in the order of their words: each moves
   down, never over one not moved yet). Lock held. */
static void pend_pack(void)
{
    uint32_t w = 0;
    for (uint32_t k = 0; k < g_pend_n; k++) {
        int best = -1;
        for (uint32_t i = 0; i < g_pend_n; i++) {
            if (g_pend[i].word0 >= w && (best < 0 || g_pend[i].word0 < g_pend[best].word0)) {
                best = (int)i;
            }
        }
        if (best < 0) {
            break;
        }
        NoCpuPend *e = &g_pend[best];
        for (uint32_t j = 0; j < e->nwords; j++) {
            g_pend_bits[w + j] = g_pend_bits[e->word0 + j];
            __asm__ volatile("" ::: "memory"); /* no memmove call (game threads) */
        }
        e->word0 = w;
        w += e->nwords;
    }
    g_pend_words = w;
}

/* A pending texture for the pool storage [off, off + size) at base, not
   ready yet; its id, or 0 when the table is full. Lock held. */
static uint32_t pend_add(uint8_t *base, uint64_t off, uint64_t size, uint32_t pool_slot,
                         uint32_t serial)
{
    uintptr_t b = (uintptr_t)base;
    uint32_t npages = (uint32_t)(((b + size - 1) >> 12) - (b >> 12) + 1);
    uint32_t nwords = (npages + 63) / 64;
    if (nwords > NOCPU_PEND_WORDS - g_pend_words) {
        pend_pack();
    }
    if (g_pend_n == NOCPU_PEND_MAX || nwords > NOCPU_PEND_WORDS - g_pend_words) {
        return 0;
    }
    uint32_t id = ++g_pend_ids ? g_pend_ids : ++g_pend_ids;
    g_pend[g_pend_n++] = (NoCpuPend){.base = base, .off = off, .size = size, .id = id,
                                     .pool_slot = pool_slot, .serial = serial,
                                     .word0 = g_pend_words, .nwords = nwords, .npages = npages};
    memset(&g_pend_bits[g_pend_words], 0, nwords * sizeof(uint64_t));
    g_pend_words += nwords;
    return id;
}

static int pend_find(uint32_t id)
{
    for (uint32_t i = 0; i < g_pend_n; i++) {
        if (g_pend[i].id == id) {
            return (int)i;
        }
    }
    return -1;
}

/* nvnTextureInitialize after its call: the texture slot of a pending
   texture (slot 0: the texture was not made, so it goes). */
static void nocpu_pend_bind(uint32_t id, uint32_t slot)
{
    if (!id) {
        return;
    }
    o2n_spin_lock(&g_nocpu_lock);
    int i = pend_find(id);
    if (i >= 0) {
        if (slot) {
            g_pend[i].tex = slot;
        } else {
            pend_remove((uint32_t)i);
        }
    }
    o2n_spin_unlock(&g_nocpu_lock);
}

/* The texture is finalized (by_storage false: its own pages), or the GPU
   writes it (true: the pages of every pending texture over its storage,
   which a view shares; the GPU tiles what it writes itself). Those pages
   are not tried any more. */
static void nocpu_pend_tex_gone(const NvnTex *t, bool by_storage)
{
    if (!t || !__atomic_load_n(&g_pend_n_seen, __ATOMIC_RELAXED)) {
        return;
    }
    const NvnPoolHost *h = by_storage ? pool_host(t->pool) : NULL;
    if (by_storage && (!h || t->off < 0)) {
        return;
    }
    uint64_t off = (uint64_t)t->off, end = off + t->storage_size;
    o2n_spin_lock(&g_nocpu_lock);
    for (uint32_t i = 0; i < g_pend_n;) {
        const NoCpuPend *e = &g_pend[i];
        bool hit = by_storage ? e->pool_slot == t->pool->slot && e->serial == h->serial &&
                                    off < e->off + e->size && e->off < end
                              : t->slot && e->tex == t->slot;
        if (hit) {
            __atomic_add_fetch(&g_pend_stopped, 1, __ATOMIC_RELAXED);
            pend_remove(i);
        } else {
            i++;
        }
    }
    o2n_spin_unlock(&g_nocpu_lock);
}

/* nvnMemoryPoolFinalize, before the game may free the memory: nothing reads
   it any more (a sweep in progress holds the lock). */
static void nocpu_pend_pool_gone(uint32_t pool_slot)
{
    if (!__atomic_load_n(&g_pend_n_seen, __ATOMIC_RELAXED)) {
        return;
    }
    o2n_spin_lock(&g_nocpu_lock);
    for (uint32_t i = 0; i < g_pend_n;) {
        if (g_pend[i].pool_slot == pool_slot) {
            __atomic_add_fetch(&g_pend_stopped, 1, __ATOMIC_RELAXED);
            pend_remove(i);
        } else {
            i++;
        }
    }
    o2n_spin_unlock(&g_nocpu_lock);
}

/* Whether the pool in slot (with its serial) has converted ranges. */
static bool nocpu_pool_has(uint32_t slot, uint32_t serial)
{
    if (!__atomic_load_n(&g_nocpu_tex, __ATOMIC_RELAXED)) {
        return false;
    }
    bool has = false;
    o2n_spin_lock(&g_nocpu_lock);
    for (uint32_t i = 0; i < g_nocpu_n && !has; i++) {
        has = g_nocpu[i].pool_slot == slot && g_nocpu[i].serial == serial;
    }
    o2n_spin_unlock(&g_nocpu_lock);
    return has;
}

/* Under g_nocpu_lock: bytes put back, pools. */
static uint64_t g_nocpu_back_bytes;
static uint32_t g_nocpu_back_pools;

/* The pool in slot is finalized: its converted ranges go back to the Switch
   2's order (o2n/nvn_priv.h). On the console a finalized pool's memory keeps
   its bytes, and a game may make a pool over them again with its textures
   over the same data without writing it (one title's effect textures); the
   new pool's textures are converted at nvnTextureInitialize, and the
   exchange is its own inverse, so data left in the Switch 1's order would
   go back to the Switch 2's (a lattice of swapped 32-byte chunks). Pages
   never exchanged stay as they are: lazy memory never mapped, chunks given
   back, and pages still pending (their data has not arrived, or the sweep
   has not exchanged it yet). A page the GPU wrote goes back as well: the
   Switch 2 order of what it wrote, which the new pool's conversion turns
   back. Service thread, after the pool's GPU blocks are gone and before
   its memory is noted or given back (fin_keep); the sweep runs on this
   thread too, so no exchange is under way. */
void o2n_nvn_nocpu_pool_gone(uint32_t slot)
{
    if (!slot || slot > NVN_MAX_POOLS || !__atomic_load_n(&g_nocpu_tex, __ATOMIC_RELAXED)) {
        return;
    }
    const NvnPoolHost *h = &g_nvn.pools[slot - 1];
    uint32_t serial = h->serial;
    uint8_t *mem = h->cpu;
    uint64_t back = 0;
    o2n_spin_lock(&g_nocpu_lock);
    uint32_t k = 0;
    for (uint32_t i = 0; i < g_nocpu_n; i++) {
        const NoCpuRange r = g_nocpu[i];
        if (r.pool_slot != slot || r.serial != serial) {
            g_nocpu[k++] = r;
            continue;
        }
        if (!mem) {
            continue;
        }
        const NoCpuPend *e = NULL; /* its pending pages, if any */
        for (uint32_t j = 0; j < g_pend_n && !e; j++) {
            if (g_pend[j].pool_slot == slot && g_pend[j].serial == serial &&
                g_pend[j].off == r.off) {
                e = &g_pend[j];
            }
        }
        uint32_t page = 0;
        for (uint64_t a = r.off; a < r.end; page++) {
            uint64_t addr = (uint64_t)(uintptr_t)(mem + a);
            uint64_t len = ((addr | 0xFFF) + 1) - addr;
            if (len > r.end - a) {
                len = r.end - a;
            }
            if (page_mapped(mem + a) && !(e && page < e->npages && pend_bit(e, page))) {
                dcache_flush(mem + a, len);
                raw_swap(mem + a, len);
                dcache_flush(mem + a, len);
                back += len;
            }
            a += len;
        }
    }
    g_nocpu_n = k;
    for (uint32_t i = 0; i < g_pend_n;) {
        if (g_pend[i].pool_slot == slot) {
            __atomic_add_fetch(&g_pend_stopped, 1, __ATOMIC_RELAXED);
            pend_remove(i);
        } else {
            i++;
        }
    }
    if (back) {
        g_nocpu_back_bytes += back;
        g_nocpu_back_pools++;
    }
    o2n_spin_unlock(&g_nocpu_lock);
}

/* Whether one 128-byte unit of a pending page (the cursor's) has unequal
   chunk pairs: new data. Lock held. */
static bool pend_probe(NoCpuPend *e)
{
    for (uint32_t k = 0; k < e->npages; k++) {
        uint32_t i = (e->cursor + k) % e->npages;
        if (!pend_bit(e, i)) {
            continue;
        }
        e->cursor = i + 1;
        uint64_t len;
        uint8_t *p = pend_page(e, i, &len);
        if (len < 128 || !page_mapped(p)) {
            return false;
        }
        uint64_t unit = (uint64_t)(e->sweeps * 7u) % (len / 128);
        const uint64_t *a = (const uint64_t *)(p + unit * 128 + 32);
        const uint64_t *b = (const uint64_t *)(p + unit * 128 + 64);
        return ((a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3])) != 0;
    }
    return false;
}

/* Exchanges the pending pages of a texture with new data, up to *budget
   bytes; whether it got through them all. Lock held. */
static bool pend_exchange(NoCpuPend *e, uint64_t *budget)
{
    for (uint32_t i = 0; i < e->npages; i++) {
        if (!pend_bit(e, i)) {
            continue;
        }
        uint64_t len;
        uint8_t *p = pend_page(e, i, &len);
        if (!page_mapped(p)) {
            continue;
        }
        if (len > *budget) {
            return false;
        }
        *budget -= len;
        dcache_flush(p, len);
        if (raw_swap(p, len)) {
            dcache_flush(p, len);
            g_pend_bits[e->word0 + (i >> 6)] &= ~(1ull << (i & 63));
            e->left--;
            e->sweeps = 0;
            __atomic_add_fetch(&g_pend_late_bytes, len, __ATOMIC_RELAXED);
        }
    }
    return true;
}

/* Service thread, at each submit: converts pending pages whose data has
   arrived since. */
void o2n_nvn_nocpu_sweep(void)
{
    if (!__atomic_load_n(&g_pend_n_seen, __ATOMIC_RELAXED)) {
        return;
    }
    uint64_t budget = NOCPU_SWEEP_BYTES;
    o2n_spin_lock(&g_nocpu_lock);
    for (uint32_t i = 0; i < g_pend_n;) {
        NoCpuPend *e = &g_pend[i];
        if (!e->ready) {
            i++;
            continue;
        }
        const NvnPoolHost *h = &g_nvn.pools[e->pool_slot - 1];
        if (!__atomic_load_n(&h->used, __ATOMIC_ACQUIRE) || h->serial != e->serial) {
            __atomic_add_fetch(&g_pend_stopped, 1, __ATOMIC_RELAXED);
            pend_remove(i);
            continue;
        }
        if (!e->hot) {
            if (++e->sweeps > NOCPU_PEND_SWEEPS) {
                __atomic_add_fetch(&g_pend_gaveup, 1, __ATOMIC_RELAXED);
                __atomic_add_fetch(&g_pend_gaveup_pages, e->left, __ATOMIC_RELAXED);
                pend_remove(i);
                continue;
            }
            e->hot = pend_probe(e);
        }
        if (e->hot && budget) {
            if (pend_exchange(e, &budget)) {
                e->hot = false; /* through them all: what is left waits for more data */
            }
            if (!e->left) {
                __atomic_add_fetch(&g_pend_late, 1, __ATOMIC_RELAXED);
                pend_remove(i);
                continue;
            }
        }
        i++;
    }
    o2n_spin_unlock(&g_nocpu_lock);
}

/* Converts the texture's storage; the id of its pending pages (0: none). */
/* skip: bytes at the start of the storage that are never read (levels a
   texture leaves out, tex_cut): not converted, never pending. */
static uint32_t nocpu_convert(const NvnTex *t, uint64_t skip, uint64_t size)
{
    const NvnPool *p = t->pool;
    NvnPoolHost *h = pool_host(p);
    uint32_t bw = 1, bh = 1;
    o2n_nvn_block_size(t->format, &bw, &bh);
    size &= ~127ull;
    if (!h || !p->mem || !(p->flags & NVN_POOL_CPU_NO_ACCESS) || (p->flags & NVN_POOL_VIRTUAL) ||
        t->target == NVN_TARGET_BUFFER || (!t->has_layout && bw == 1 && bh == 1) ||
        (t->flags & (NVN_TEX_LINEAR | NVN_TEX_LINEAR_RENDER_TARGET | NVN_TEX_COMPRESSIBLE |
                     NVN_TEX_DISPLAY)) ||
        t->off < 0 || (t->off & 127) || size < 128 || (uint64_t)t->off > p->size ||
        size > p->size - (uint64_t)t->off || skip >= size) {
        return 0;
    }
    uint64_t off = (uint64_t)t->off + skip, end = (uint64_t)t->off + size;
    size = end - off;
    o2n_spin_lock(&g_nocpu_lock);
    for (uint32_t i = 0; i < g_nocpu_n; i++) {
        const NoCpuRange *r = &g_nocpu[i];
        if (r->pool_slot == p->slot && r->serial == h->serial && off < r->end && r->off < end) {
            g_nocpu_again++;
            o2n_spin_unlock(&g_nocpu_lock);
            return 0;
        }
    }
    if (g_nocpu_n == NOCPU_MAX) {
        nocpu_compact();
    }
    if (g_nocpu_n == NOCPU_MAX) {
        o2n_spin_unlock(&g_nocpu_lock);
        ONCE("NVN: more than %u textures with Switch 2 tiled data in live CPU-inaccessible "
             "pools; the next ones are not converted",
             NOCPU_MAX);
        return 0;
    }
    g_nocpu[g_nocpu_n++] = (NoCpuRange){p->slot, h->serial, off, end};
    /* Pages the exchange leaves unchanged stay pending (not in pools that
       give memory back, whose pages are the GPU's, nor in textures shaders
       may store to or the video decoder writes: the GPU tiles those). */
    uint32_t id = 0;
    if (!(p->flags & (NVN_POOL_COMPRESSIBLE | NVN_POOL_PHYSICAL)) &&
        !(t->flags & (NVN_TEX_IMAGE | NVN_TEX_VIDEO_DECODE))) {
        id = pend_add(p->mem + off, off, size, p->slot, h->serial);
        if (!id) {
            __atomic_add_fetch(&g_pend_full, 1, __ATOMIC_RELAXED);
        }
    }
    o2n_spin_unlock(&g_nocpu_lock);
    /* Page by page: a page in a chunk of lazy memory never mapped holds
       zeros (a page reclaim gave back faults in as zeros again). Any line
       still in the CPU's cache goes to memory first and the result after,
       since the pool's memory block may make the pages uncached. */
    uint64_t done = 0, acc = 0; /* acc: pending page bits of word page / 64 */
    uint32_t page = 0, left = 0;
    bool zero = true; /* the first page reads 0: the data may not be there yet */
    for (uint64_t a = off; a < end; page++) {
        uint64_t addr = (uint64_t)(uintptr_t)(p->mem + a);
        uint64_t len = ((addr | 0xFFF) + 1) - addr;
        if (len > end - a) {
            len = end - a;
        }
        bool changed = false;
        if (page_mapped(p->mem + a)) {
            dcache_flush(p->mem + a, len);
            if (a == off) {
                const uint64_t *w = (const uint64_t *)(p->mem + a);
                for (uint64_t i = 0; i < len / 8 && zero; i++) {
                    zero = w[i] == 0;
                }
            }
            changed = raw_swap(p->mem + a, len);
            dcache_flush(p->mem + a, len);
            done += len;
        }
        if (!changed && id) {
            acc |= 1ull << (page & 63);
            left++;
        }
        a += len;
        if (acc && ((page & 63) == 63 || a >= end)) {
            /* Under the lock: the entry's words may move (pend_pack) or the
               entry may go (a GPU write, a finalize). */
            o2n_spin_lock(&g_nocpu_lock);
            int i = pend_find(id);
            if (i >= 0) {
                g_pend_bits[g_pend[i].word0 + (page >> 6)] |= acc;
            }
            o2n_spin_unlock(&g_nocpu_lock);
            acc = 0;
        }
    }
    if (id) {
        o2n_spin_lock(&g_nocpu_lock);
        int i = pend_find(id);
        if (i >= 0 && left) {
            g_pend[i].left = left;
            g_pend[i].ready = true;
            __atomic_store_n(&g_pend_n_seen, 1, __ATOMIC_RELAXED);
            __atomic_add_fetch(&g_pend_made, 1, __ATOMIC_RELAXED);
        } else if (i >= 0) {
            pend_remove((uint32_t)i);
            id = 0;
        }
        o2n_spin_unlock(&g_nocpu_lock);
    }
    /* Data a reclaim gave back under it reads zero now (the game may still
       write it later). */
    uint64_t lost = o2n_nvn_lost_zero(p->mem + off, size);
    if (lost) {
        static uint32_t told;
        if (__atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 64) {
            O2N_ERR("NVN: a texture (format 0x%x, %dx%d, pool %u + 0x%lx, 0x%lx bytes) reads zero "
                    "over %lu KiB that a reclaim gave back from data a finalized pool left",
                    t->format, t->width, t->height, p->slot, (unsigned long)off,
                    (unsigned long)size, (unsigned long)(lost >> 10));
        }
    }
    uint64_t k = __atomic_add_fetch(&g_nocpu_tex, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_nocpu_bytes, done, __ATOMIC_RELAXED);
    uint64_t z = zero ? __atomic_add_fetch(&g_nocpu_zero, 1, __ATOMIC_RELAXED)
                      : __atomic_load_n(&g_nocpu_zero, __ATOMIC_RELAXED);
    if (k <= RAW_LOG_FIRST || !(k & (k - 1))) {
        O2N_INFO("NVN: texture %lu with Switch 2 tiled data in a CPU-inaccessible pool (format "
                 "0x%x, %dx%d, pool %u + 0x%lx, 0x%lx bytes%s) converted at "
                 "nvnTextureInitialize (%lu MiB so far; %lu over storage done before, %lu whose "
                 "first page read 0)",
                 (unsigned long)k, t->format, t->width, t->height, p->slot, (unsigned long)off,
                 (unsigned long)size, zero ? ", first page 0: data not there yet?" : "",
                 (unsigned long)(__atomic_load_n(&g_nocpu_bytes, __ATOMIC_RELAXED) >> 20),
                 (unsigned long)__atomic_load_n(&g_nocpu_again, __ATOMIC_RELAXED),
                 (unsigned long)z);
    }
    return id;
}

/* A texture-targeted write (CopyBufferToTexture, CopyTextureToTexture,
   WriteTexels): the GPU or the runtime tiles that data itself. */
static void pkg_tex_write(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r, const char *how)
{
    late_wrote(t, v, r); /* (sf192) */
    raw_drop(t, true);
    nocpu_pend_tex_gone(t, true);
    if (!t || !pkg_watched(t)) {
        return;
    }
    uint32_t cnt = pkg_count();
    for (uint32_t i = 0; i < cnt; i++) {
        PkgTrack *e = pkg_entry(i);
        if (e && e->tex_slot == t->slot && !(pkg_mark(e, PKG_TEX_WRITE) & PKG_TEX_WRITE) &&
            i < PKG_LOG_FIRST) {
            O2N_INFO("NVN: watched texture %u: written by %s", t->slot, how);
        }
    }
}

/* Supervisor thread: the pending pages' line, when anything changed (always
   at the stop once there were any). */
static void pend_summary(bool final)
{
    static uint64_t last = ~0ull;
    uint64_t made = __atomic_load_n(&g_pend_made, __ATOMIC_RELAXED),
             late = __atomic_load_n(&g_pend_late, __ATOMIC_RELAXED),
             bytes = __atomic_load_n(&g_pend_late_bytes, __ATOMIC_RELAXED),
             gaveup = __atomic_load_n(&g_pend_gaveup, __ATOMIC_RELAXED),
             pages = __atomic_load_n(&g_pend_gaveup_pages, __ATOMIC_RELAXED),
             stopped = __atomic_load_n(&g_pend_stopped, __ATOMIC_RELAXED),
             full = __atomic_load_n(&g_pend_full, __ATOMIC_RELAXED);
    uint64_t sum = made + late * 3 + bytes + gaveup * 5 + stopped * 7 + full * 11;
    if ((!made && !full) || (!final && sum == last)) {
        return;
    }
    last = sum;
    o2n_spin_lock(&g_nocpu_lock);
    uint32_t open = g_pend_n;
    o2n_spin_unlock(&g_nocpu_lock);
    O2N_INFO("NVN: Switch 2 tiled textures with pages the exchange left unchanged at "
             "nvnTextureInitialize (no data yet?): %lu; their data arrived and was converted "
             "later in %lu (%lu KiB), still unchanged after %u submits in %lu (%lu pages), "
             "stopped by a GPU write or finalize in %lu, still waiting %u%s",
             (unsigned long)made, (unsigned long)late, (unsigned long)(bytes >> 10),
             NOCPU_PEND_SWEEPS, (unsigned long)gaveup, (unsigned long)pages,
             (unsigned long)stopped, open, full ? "; the table was full for some" : "");
}

/* Supervisor thread: the line of converted textures put back in the Switch
   2's order at finalize (o2n_nvn_nocpu_pool_gone), when it changed. */
static void back_summary(bool final)
{
    static uint64_t last;
    o2n_spin_lock(&g_nocpu_lock);
    uint64_t bytes = g_nocpu_back_bytes;
    uint32_t pools = g_nocpu_back_pools;
    o2n_spin_unlock(&g_nocpu_lock);
    if (!bytes || (!final && bytes == last)) {
        return;
    }
    last = bytes;
    O2N_INFO("NVN: Switch 2 tiled textures in CPU-inaccessible pools put back in the Switch 2 "
             "order when their pool was finalized: %lu KiB in %u pools",
             (unsigned long)(bytes >> 10), pools);
}

/* Supervisor thread: re-checks the tracked storage and logs a summary when
   anything changed since the last one (always when final). */
void o2n_nvn_pkg_status(bool final)
{
    static uint32_t last_events = ~0u;
    uint32_t ticks = __atomic_add_fetch(&g_pkg_ticks, 1, __ATOMIC_RELAXED);
    uint32_t n = pkg_count();
    for (uint32_t i = 0; i < n; i++) {
        PkgTrack *e = pkg_entry(i);
        if (e && e->cpu && pkg_pool_alive(e) && pkg_mapped(e)) {
            pkg_check(e, i, final ? "at the stop" : "status check", ticks);
        }
    }
    uint32_t ev = __atomic_load_n(&g_pkg_events, __ATOMIC_RELAXED);
    if (n && (final || ev != last_events)) {
        last_events = ev;
        pkg_summary(final ? "at the stop" : "status");
    }
    raw_summary(final);
    pend_summary(final);
    back_summary(final);
}

/* --- device ------------------------------------------------------------------ */

static void nvnDeviceBuilderSetDefaults(NvnDevBuilder *b)
{
    FIRST("nvnDeviceBuilderSetDefaults");
    b->flags = 0;
}

static void nvnDeviceBuilderSetFlags(NvnDevBuilder *b, int f)
{
    b->flags = (uint32_t)f;
}

/* The clock of the recorder's callback times (o2n/nvn_cmd.h). */
static uint64_t cb_clock(void)
{
    return armGetSystemTick();
}

static bool nvnDeviceInitialize(NvnDev *d, const NvnDevBuilder *b)
{
    FIRST("nvnDeviceInitialize");
    g_o2n_nvn_cb_clock = cb_clock;
    o2n_memset(d, 0, sizeof(*d));
    d->magic = NVN_DEV_MAGIC;
    d->flags = b->flags;
    d->origin = NVN_ORIGIN_LOWER_LEFT;
    d->depth = NVN_DEPTH_NEAR_IS_MINUS_W;
    g_nvn.origin = d->origin;
    g_nvn.depth = d->depth;
    O2N_INFO("NVN: device initialized (flags 0x%x); the deko3d device is made at first use",
             b->flags);
    return true;
}

static void nvnDeviceFinalize(NvnDev *d)
{
    FIRST("nvnDeviceFinalize");
    d->magic = 0;
}

static void nvnDeviceGetInteger(const NvnDev *d, int what, int *out)
{
    (void)d;
    int32_t v = 0;
    if (!o2n_nvn_device_info((uint32_t)what, &v)) {
        O2N_ERR("NVN: nvnDeviceGetInteger item 0x%x has no answer here; returning 0", what);
        v = 0;
    } else {
        O2N_DEBUG("NVN: nvnDeviceGetInteger 0x%x -> %d", what, v);
    }
    if (out) {
        *out = v;
    }
}

static void nvnDeviceSetWindowOriginMode(NvnDev *d, int m)
{
    FIRST("nvnDeviceSetWindowOriginMode");
    d->origin = (uint32_t)m;
    if (__atomic_load_n(&g_nvn.device_up, __ATOMIC_ACQUIRE) && g_nvn.origin != (uint32_t)m) {
        ONCE("NVN: window origin mode changed to %d after the deko3d device was made; ignored",
             m);
        return;
    }
    g_nvn.origin = (uint32_t)m;
}

static void nvnDeviceSetDepthMode(NvnDev *d, int m)
{
    FIRST("nvnDeviceSetDepthMode");
    d->depth = (uint32_t)m;
    if (__atomic_load_n(&g_nvn.device_up, __ATOMIC_ACQUIRE) && g_nvn.depth != (uint32_t)m) {
        ONCE("NVN: depth mode changed to %d after the deko3d device was made; ignored", m);
        return;
    }
    g_nvn.depth = (uint32_t)m;
}

static uint64_t nvnDeviceGetTextureHandle(const NvnDev *d, int tex, int samp)
{
    (void)d;
    return (uint64_t)(uint32_t)tex | (uint64_t)(uint32_t)samp << 20;
}

static uint64_t nvnDeviceGetImageHandle(const NvnDev *d, int id)
{
    (void)d;
    return (uint64_t)(uint32_t)id;
}

static void nvnDeviceFinalizeCommandHandle(NvnDev *d, uint64_t h)
{
    (void)d;
    (void)h;
    /* Submits replay synchronously, so a handle holds nothing afterwards:
       nothing failed, so this is a note, not an error. */
    NOTE_ONCE("NVN: FinalizeCommandHandle: nothing to release (replay is synchronous)");
}

/* --- queues ------------------------------------------------------------------- */

static void nvnQueueBuilderSetDefaults(NvnQueueBuilder *b)
{
    FIRST("nvnQueueBuilderSetDefaults");
    void *dev = b->dev; /* games set the device before the defaults */
    o2n_memset(b, 0, sizeof(*b));
    b->dev = dev;
}

static void nvnQueueBuilderSetDevice(NvnQueueBuilder *b, void *d)
{
    b->dev = d;
}

static void nvnQueueBuilderSetFlags(NvnQueueBuilder *b, int f)
{
    b->flags = (uint32_t)f;
}

static void nvnQueueBuilderSetCommandMemorySize(NvnQueueBuilder *b, size_t n)
{
    b->cmd_size = (uint32_t)n;
}

static void nvnQueueBuilderSetComputeMemorySize(NvnQueueBuilder *b, size_t n)
{
    b->comp_size = (uint32_t)n;
}

static void nvnQueueBuilderSetControlMemorySize(NvnQueueBuilder *b, size_t n)
{
    b->ctl_size = (uint32_t)n;
}

static void nvnQueueBuilderSetCommandFlushThreshold(NvnQueueBuilder *b, size_t n)
{
    b->flush = (uint32_t)n;
}

static void nvnQueueBuilderSetPrimaryQueue(NvnQueueBuilder *b, void *q)
{
    b->primary = q;
}

static bool nvnQueueInitialize(NvnQueue *q, const NvnQueueBuilder *b)
{
    FIRST("nvnQueueInitialize");
    o2n_memset(q, 0, sizeof(*q));
    ensure_device();
    uint32_t slot = take_slot(&g_nvn.queues[0].used, sizeof(NvnQueueHost), NVN_MAX_QUEUES);
    if (!slot) {
        O2N_ERR("NVN: more than %u queues", NVN_MAX_QUEUES);
        return false;
    }
    NvnCall c = {.op = NC_QUEUE_INIT, .a = {slot, b->flags}};
    if (rpc(&c) != 0) {
        g_nvn.queues[slot - 1].used = 0;
        return false;
    }
    q->magic = NVN_QUEUE_MAGIC;
    q->slot = slot;
    q->dev = b->dev;
    O2N_INFO("NVN: queue %u up (flags 0x%x, command memory 0x%x, control 0x%x, compute 0x%x)",
             slot, b->flags, b->cmd_size, b->ctl_size, b->comp_size);
    return true;
}

static bool queue_ok(const NvnQueue *q)
{
    return q && q->magic == NVN_QUEUE_MAGIC && q->slot && q->slot <= NVN_MAX_QUEUES;
}

static void nvnQueueFinalize(NvnQueue *q)
{
    FIRST("nvnQueueFinalize");
    if (!queue_ok(q)) {
        return;
    }
    NvnCall c = {.op = NC_QUEUE_FINI, .a = {q->slot}};
    rpc(&c);
    q->magic = 0;
}

static uint64_t pgate_submit_flags(void);

/* The frame trace's calls (below, "frame trace"). */
enum {
    FT_GATE,    /* a: 1 the frame is shown; b: the gate's frame number */
    FT_FENCE,   /* a: sync slot; b: 1 queued in a shown frame of the gate's thread */
    FT_WAIT,    /* a: sync slot; b: bit 0 a wait gpu_sync_ahead may answer, bit 1 the
                   sync's last fence came from a shown frame, bits 8..15 its fences
                   queued and not run, bits 16.. the timeout in ms */
    FT_WAITED,  /* a: NVN_SYNC_* result; b: microseconds waited */
    FT_QWAIT,   /* a: sync slot */
    FT_SUBMIT,  /* a: lists; b: NVN_SUBMIT_* flags */
    FT_ACQUIRE, /* a: sync slot */
    FT_PRESENT,
    FT_FINISH,
    FT_STEPS,      /* a: the steps frame_steps gave; b: microseconds since the last such frame */
    FT_SV_ACQUIRE, /* service thread: a: microseconds its image acquire waited; b: the image */
    FT_SV_REPLAY,  /* service thread: a: lists; b: microseconds the replay of a submit took */
    FT_SV_CPU,     /* that replay (nvn_priv.h NVN_FT_SV_CPU): a: CPU time; b: ring waits */
    FT_SV_GPU,     /* a: hand-offs to the GPU; b: GPU blocks made (NVN_FT_NUS) */
    FT_SV_LOAD,    /* a: shader loads (NVN_FT_NUS); b: their shader pack reads */
    FT_SV_FRAME,   /* a frame's timestamps read: a: its GPU busy time; b: time since its present */
    FT_KINDS,
};
/* Counted between those calls, not logged one by one. */
enum { FT_REC_BEGIN, FT_REC_END, FT_FLUSH, FT_TEXINIT, FT_COUNTED }; /* P3R fork: FT_TEXINIT */
static uint64_t g_ft_tiw; /* P3R fork: texture inits' waits since the last call logged, in ticks */
static uint32_t g_ft_on;  /* defined with the frame trace below */
static bool g_ft_kind_present; /* P3R fork: the round in progress runs by presents (ft_present_round) */
static void ft_present_round(uint32_t presents);
static void ft_ev(uint32_t kind, uint32_t a, uint32_t b);
static void ft_count(uint32_t kind);
static void ft_gate(bool show, bool steps);

uint64_t g_nvn_sub_at[NVN_SUB_AT];
uint32_t g_nvn_sub_at_n;

/* gpu_cut (o2n/bindfast.h). */
#define CUT_VALUE_AT 0x86d1260u /* where main keeps the pointer to nvn.SubmitPeriodically's two values (the RHI reads the second) */
#define CUT_FRAME_MAX 24u       /* pieces a frame at most: the RHI has 200 pairs of time stamps for the command buffers of all frames under way */
#define CUT_NEVER 0x7fffffff
#define NVN_CUT_MOTION 0x2a       /* the motion's format: four numbers of 16 bits */
#define CUT_KEEP_AT 0x400a84cu     /* the word of state_keep's lines that tells whether they are in (game.ini patch) */
#define CUT_KEEP_WORD 0x52800042u
volatile uint32_t g_o2n_cut_on;
volatile uint32_t g_o2n_cut_min = 10240u;
volatile uint32_t g_o2n_cut_ahead = 1u;
uint32_t g_o2n_cut_n[O2N_CUTC_N];
static uint64_t g_cut_pp;               /* CUT_VALUE_AT in the main that runs; 0: not this game, or not what was expected there */
static volatile int32_t *g_cut_val;     /* the value the RHI reads; NULL until the first look */
static int32_t g_cut_own;               /* the game's own */
static bool g_cut_due;                  /* the draw just recorded ends its command buffer (the thread that records) */
static uint32_t g_cut_frame;            /* pieces since the last present */
extern volatile uint32_t g_o2n_lj_on;   /* (gpu_lamp_join) nvn_dk.c's switch */
extern volatile uint32_t g_o2n_ml_on;   /* (sf528) gpu_menu_lean, nvn_dk.c's switch */
static uint8_t g_cut_hold;              /* the pixel shader bound is one of a shadowed lamp's passes, or none is behind the clear of its mask: NvnProgHost.cut_hold */

/* (sf436) g_o2n_cut_on = 2: pieces only before the light. The thread that records. */
static uint8_t g_cut_part;   /* of the frame: 0 up to its G-buffer, 1 from there on, 2 behind it: whatever is left goes in one piece */
static bool g_cut_early;     /* the targets bound now are the first part's */
volatile uint32_t g_o2n_cut_lit[2]; /* frames whose light was seen to begin; binds of targets in the first part */

static inline void cut_targets(int n, const NvnTex *const *ct, const NvnTex *dt)
{
    if (g_o2n_cut_on != 2u) {
        return;
    }
    bool early = n == 0 && dt != NULL; /* the depth pass, shadow maps, the outlines' depth */
    const NvnTex *const c0 = n && ct ? ct[0] : NULL;
    if (c0 && c0->magic == NVN_TEX_MAGIC && g_cut_part < 2u) {
        if (n >= 3 && dt && c0->width > 64) { /* the G-buffer (the light volumes have three colours too, 32 x 32, and no depth) */
            early = true;
            g_cut_part = 1;
        } else if (g_cut_part == 1u && n == 1 && dt && c0->format == NVN_CUT_MOTION) {
            early = true; /* the motion */
        } else if (g_cut_part == 1u) {
            g_cut_part = 2;
            g_o2n_cut_lit[0]++;
        }
    }
    g_cut_early = early && g_cut_part < 2u;
    g_o2n_cut_lit[1] += g_cut_early;
}

static __attribute__((noinline)) void cut_find(void)
{
    volatile int32_t *v = *(volatile int32_t *const *)(uintptr_t)g_cut_pp;
    if (!v) {
        return; /* main's variables are not made yet */
    }
    if (*(const uint32_t *)(uintptr_t)(g_cut_pp - CUT_VALUE_AT + CUT_KEEP_AT) == CUT_KEEP_WORD) {
        g_o2n_keep_on |= 4u; /* the lines of state_keep are in: the replay has to bind the kept states from the first frame on */
    }
    if (((uintptr_t)v & 3u) || v[0] != v[1] || v[0] > 0) {
        g_cut_pp = 0; /* set by somebody: his */
        return;
    }
    g_cut_own = v[1];
    g_cut_val = v + 1;
}

/* A draw of n vertices or indices is recorded (the engine looks at the value next, on this thread): is this a place to end the piece?
   Not behind a quad or a triangle: the replay looks ahead in the records from one of the full-screen passes to the next (hj_next,
   sa_ahead, hj_pair in nvn_dk.c: passes joined, left out, asked for), and that look ends where the piece does. */
static inline void cut_ask(const O2nNvnCmd *c, int n)
{
    if (__builtin_expect(!g_cut_val, 0)) {
        if (g_cut_pp) {
            cut_find();
        }
        if (!g_cut_val) {
            return;
        }
    }
    int32_t want = g_cut_own;
    if (g_o2n_cut_on) {
        const NvnPost *p = &g_nvn_post;
        want = CUT_NEVER;
        if (n > (g_o2n_ml_on ? 8 : 6) && (g_o2n_cut_on != 2u || g_cut_early) && !(g_cut_hold && (g_o2n_lj_on & 7u)) && c->round + c->cmd_used >= g_o2n_cut_min && g_cut_frame < CUT_FRAME_MAX && p->on &&
            __atomic_load_n(&p->subs_posted, __ATOMIC_RELAXED) - __atomic_load_n(&p->subs_run, __ATOMIC_ACQUIRE) <= g_o2n_cut_ahead) {
            want = 1;
        }
    }
    g_cut_due = want == 1;
    if (*g_cut_val != want) {
        *g_cut_val = want;
    }
}

static void nvnQueueSubmitCommands(NvnQueue *q, int n, const uint64_t *h)
{
    FIRST("nvnQueueSubmitCommands");
    if (!queue_ok(q) || n <= 0 || !h) {
        return;
    }
    q->submits++;
    if (q->slot == 1u) { /* (sf314) when each submit of the first queue was made (nvn_dk.c vn_*) */
        const uint32_t s = g_nvn_sub_at_n;
        g_nvn_sub_at[s % NVN_SUB_AT] = armGetSystemTick();
        __atomic_store_n(&g_nvn_sub_at_n, s + 1u, __ATOMIC_RELEASE);
    }
    NvnCall c = {.op = NC_SUBMIT, .a = {q->slot, (uint64_t)n, pgate_submit_flags()}, .p = {h}};
    if (g_cut_due) { /* the submit of a cut: the same command stream goes on in the next one */
        g_cut_due = false;
        *g_cut_val = CUT_NEVER; /* the RHI's indirect draw (main.elf 0x400bd08) reads the value too and nobody asks for it: it would end a command buffer at each, until the next plain draw */
        if (q->slot == 1u) {
            c.a[2] |= NVN_SUBMIT_MORE;
            g_cut_frame++;
            g_o2n_cut_n[O2N_CUTC_CUT]++;
        }
    }
    ft_ev(FT_SUBMIT, (uint32_t)n, (uint32_t)c.a[2]);
    if (!post(&c, h, (uint32_t)n, 0)) {
        rpc(&c);
    }
}

static void nvnQueueFlush(NvnQueue *q)
{
    (void)q; /* every submit is flushed */
}

static void nvnQueueFinish(NvnQueue *q)
{
    FIRST("nvnQueueFinish");
    if (!queue_ok(q)) {
        return;
    }
    ft_ev(FT_FINISH, 0, 0);
    /* Fenced once, then waited for in slices: the mailbox is free for other
       threads between them. */
    for (uint64_t again = 0;; again = 1) {
        NvnCall c = {.op = NC_QUEUE_FINISH, .a = {q->slot, again}};
        if (rpc(&c) != 1) {
            return;
        }
    }
}

static uint32_t pgate_frame(void);

static uint32_t sync_slot(const NvnSync *s)
{
    return s && s->magic == NVN_SYNC_MAGIC && s->slot <= NVN_MAX_SYNCS ? s->slot : 0;
}

static void nvnQueueFenceSync(NvnQueue *q, NvnSync *s, int cond, int flags)
{
    (void)cond;
    (void)flags;
    if (!queue_ok(q) || !sync_slot(s)) {
        return;
    }
    /* gpu_sync_ahead: whether a shown frame of the present gate queues it
       (nvn_dk.c sync_poll). */
    __atomic_store_n(&g_nvn.syncs[s->slot - 1].ahead, pgate_frame() == 1 ? 1u : 0u,
                     __ATOMIC_RELEASE);
    ft_ev(FT_FENCE, (uint32_t)s->slot, pgate_frame() == 1);
    NvnCall c = {.op = NC_QUEUE_FENCE, .a = {q->slot, s->slot}};
    if (!post(&c, NULL, 0, 1)) {
        rpc(&c);
    }
}

static bool nvnQueueWaitSync(NvnQueue *q, const NvnSync *s)
{
    if (!queue_ok(q) || !sync_slot(s)) {
        return false;
    }
    ft_ev(FT_QWAIT, (uint32_t)s->slot, 0);
    NvnCall c = {.op = NC_QUEUE_WAIT, .a = {q->slot, s->slot}};
    if (!post(&c, NULL, 0, 2)) {
        rpc(&c);
    }
    return true;
}

/* --- syncs ---------------------------------------------------------------------- */

volatile uint32_t g_o2n_sync_wipe; /* a test's switch: 1 wipes the fence here, as before sf434 */
static bool nvnSyncInitialize(NvnSync *s, void *d)
{
    (void)d;
    FIRST("nvnSyncInitialize");
    uint32_t slot = take_slot(&g_nvn.syncs[0].used, sizeof(NvnSyncHost), NVN_MAX_SYNCS);
    if (!slot) {
        ONCE("NVN: more than %u syncs", NVN_MAX_SYNCS);
        return false;
    }
    NvnSyncHost *h = &g_nvn.syncs[slot - 1];
    /* P3R fork (sf434): the fence itself is the service thread's: it may be asking the GPU about this slot's last one right now (nvn_dk.c sq_poll), and found half of a wiped one: a stop at an address of 0. With the state 0
       nobody reads it. */
    __atomic_store_n(&h->state, 0, __ATOMIC_RELEASE);
    if (__builtin_expect(g_o2n_sync_wipe != 0, 0)) {
        o2n_memset(&h->fence, 0, sizeof(h->fence));
    }
    s->magic = NVN_SYNC_MAGIC;
    s->slot = slot;
    s->reserved = 0;
    return true;
}

static void nvnSyncFinalize(NvnSync *s)
{
    uint32_t slot = sync_slot(s);
    /* Queued fences and waits may still name the slot: it is freed in its
       turn, so a sync made meanwhile gets another. */
    NvnCall c = {.op = NC_SYNC_FINI, .a = {slot}};
    if (slot && !post(&c, NULL, 0, 4)) {
        __atomic_store_n(&g_nvn.syncs[slot - 1].used, 0, __ATOMIC_RELEASE);
    }
    s->magic = 0;
}

volatile uint32_t g_o2n_sync_quick = 1, g_o2n_sync_quick_n[2]; /* answered here, asked for */
static int sync_wait(const NvnSync *s, uint64_t timeout)
{
    uint32_t slot = sync_slot(s);
    if (!slot) {
        return NVN_SYNC_FAILED;
    }
    /* Slices of a few ms: the mailbox is free for other threads between
       them, and the thread that would signal this sync may need it. The
       time waited is measured: with queued work the service thread can
       answer a slice early (o2n_nvn_serve_early). */
    /* P3R fork (sf105): a sync the window acquire marked signalled (nvnWindowAcquireTexture), with no fence queued or
       recorded for it since, needs no service thread. P3R's flip thread waits on one each frame, and that answer came only
       at the next early list of the replay then running: 1.1 ms (exp221's frame trace). */
    const NvnSyncHost *sh = &g_nvn.syncs[slot - 1];
    if (__atomic_load_n(&sh->posted, __ATOMIC_ACQUIRE) == __atomic_load_n(&sh->done, __ATOMIC_ACQUIRE) &&
        __atomic_load_n(&sh->cb_posted, __ATOMIC_ACQUIRE) == __atomic_load_n(&sh->cb_done, __ATOMIC_ACQUIRE) &&
        __atomic_load_n(&sh->state, __ATOMIC_ACQUIRE) == 2u) {
        return NVN_SYNC_ALREADY_SIGNALED;
    }
    /* (12-24) The service thread has seen the GPU past this sync's last fence: no call. P3R's RHI thread asks for three to four syncs of frames long done near the end of each frame (upload buffers' ring, deferred deletes, occlusion
       answers) and stood 3 ms of every frame until the replay came to its next early list. */
    if (g_o2n_sync_quick) {
        const uint32_t cb = __atomic_load_n(&sh->cb_posted, __ATOMIC_ACQUIRE);
        const bool quick = cb && __atomic_load_n(&sh->posted, __ATOMIC_ACQUIRE) == __atomic_load_n(&sh->done, __ATOMIC_ACQUIRE) && __atomic_load_n(&sh->passed, __ATOMIC_ACQUIRE) == cb &&
                           __atomic_load_n(&sh->state, __ATOMIC_ACQUIRE) == 1u;
        __atomic_add_fetch(&g_o2n_sync_quick_n[quick ? 0 : 1], 1, __ATOMIC_RELAXED);
        if (quick) {
            return NVN_SYNC_ALREADY_SIGNALED;
        }
    }
    uint64_t t0 = armGetSystemTick();
    bool first = true;
    /* gpu_sync_ahead: the present gate's thread in a frame that is not shown
       (nvn_dk.c sync_poll). */
    uint64_t ahead = pgate_frame() == 2;
    for (;;) {
        uint64_t waited = first ? 0 : armTicksToNs(armGetSystemTick() - t0);
        if (!first && waited >= timeout) {
            return NVN_SYNC_TIMEOUT_EXPIRED;
        }
        uint64_t slice = timeout - waited < NVN_WAIT_SLICE_NS ? timeout - waited : NVN_WAIT_SLICE_NS;
        NvnCall c = {.op = NC_SYNC_POLL, .a = {slot, first ? 0 : slice, ahead}};
        uint32_t r = rpc(&c);
        if (r == NVN_SYNC_ALREADY_SIGNALED) {
            return first ? NVN_SYNC_ALREADY_SIGNALED : NVN_SYNC_CONDITION_SATISFIED;
        }
        if (r != NVN_SYNC_TIMEOUT_EXPIRED) {
            return NVN_SYNC_FAILED;
        }
        if (first && !timeout) {
            return NVN_SYNC_TIMEOUT_EXPIRED;
        }
        first = false;
    }
}

static int nvnSyncWait(const NvnSync *s, uint64_t timeout)
{
    uint32_t slot = sync_slot(s);
    if (slot) {
        const NvnSyncHost *h = &g_nvn.syncs[slot - 1];
        uint32_t queued = __atomic_load_n(&h->posted, __ATOMIC_ACQUIRE) -
                          __atomic_load_n(&h->done, __ATOMIC_ACQUIRE);
        uint64_t ms = timeout / 1000000u;
        ft_ev(FT_WAIT, slot,
              (pgate_frame() == 2 ? 1u : 0u) |
                  (__atomic_load_n(&h->ahead, __ATOMIC_ACQUIRE) ? 2u : 0u) |
                  (queued > 0xffu ? 0xffu : queued) << 8 |
                  (uint32_t)(ms > 0xffffu ? 0xffffu : ms) << 16);
    }
    uint64_t t0 = armGetSystemTick();
    int r = sync_wait(s, timeout);
    uint64_t us = armTicksToNs(armGetSystemTick() - t0) / 1000u;
    ft_ev(FT_WAITED, (uint32_t)r, us > 0xffffffffu ? 0xffffffffu : (uint32_t)us);
    if (!timeout) {
        __atomic_fetch_add(&g_nvn_sync_polls, 1, __ATOMIC_RELAXED); /* P3R fork: the occlusion line */
        if (r == NVN_SYNC_TIMEOUT_EXPIRED) {
            __atomic_fetch_add(&g_nvn_sync_polls_late, 1, __ATOMIC_RELAXED);
        }
    }
    return r;
}

/* --- memory pools and buffers ----------------------------------------------------- */

static void nvnMemoryPoolBuilderSetDefaults(NvnPoolBuilder *b)
{
    FIRST("nvnMemoryPoolBuilderSetDefaults");
    void *dev = b->dev; /* games set the device before the defaults */
    o2n_memset(b, 0, sizeof(*b));
    b->dev = dev;
    /* The driver's default (Switch 1 and Switch 2 drivers alike) */
    b->flags = NVN_POOL_CPU_NO_ACCESS | NVN_POOL_GPU_CACHED;
}

static void nvnMemoryPoolBuilderSetDevice(NvnPoolBuilder *b, void *d)
{
    b->dev = d;
}

static void nvnMemoryPoolBuilderSetFlags(NvnPoolBuilder *b, int f)
{
    b->flags = (uint32_t)f;
}

static void nvnMemoryPoolBuilderSetStorage(NvnPoolBuilder *b, void *m, size_t n)
{
    b->mem = m;
    b->size = n;
}

static bool nvnMemoryPoolInitialize(NvnPool *p, const NvnPoolBuilder *b)
{
    FIRST("nvnMemoryPoolInitialize");
    o2n_memset(p, 0, sizeof(*p));
    uint32_t slot = take_slot(&g_nvn.pools[0].used, sizeof(NvnPoolHost), NVN_MAX_POOLS);
    if (!slot) {
        O2N_ERR("NVN: more than %u memory pools", NVN_MAX_POOLS);
        return false;
    }
    for (uint32_t top = __atomic_load_n(&g_nvn.pools_top, __ATOMIC_RELAXED);
         slot > top && !__atomic_compare_exchange_n(&g_nvn.pools_top, &top, slot, true,
                                                    __ATOMIC_RELEASE, __ATOMIC_RELAXED);) {
    }
    NvnPoolHost *h = &g_nvn.pools[slot - 1];
    h->flags = b->flags;
    h->cpu = b->mem;
    h->size = b->size;
    h->mb = 0;
    h->gpu = 0;
    h->warned = false;
    h->cmdmem = false;
    h->mirror = NULL; /* P3R fork (sf132): gpu_rec_mirror */
    h->mirror_state = 0;
    h->vp = NULL;
    h->alias = 0;
    h->alias_off = 0;
    h->gb_bytes = 0;
    h->cut_lo = h->cut_hi = 0;
    h->vpend = 0;
    h->vraw = 0;
    h->serial++;
    h->ready = NULL; /* (sf478) */
    h->ready_x = NULL;
    __atomic_store_n(&h->pre, NVN_PRE_NONE, __ATOMIC_RELEASE);
    __atomic_store_n(&h->state, 0, __ATOMIC_RELEASE);
    p->magic = NVN_POOL_MAGIC;
    p->flags = b->flags;
    p->mem = b->mem;
    p->size = b->size;
    p->slot = slot;
    cpu_span_note(slot, (b->flags & NVN_POOL_VIRTUAL) ? NULL : b->mem, b->size);
    O2N_INFO("NVN: memory pool %u: 0x%lx bytes at 0x%lx, flags 0x%x%s", slot,
             (unsigned long)b->size, (unsigned long)(uintptr_t)b->mem, b->flags,
             (b->flags & NVN_POOL_VIRTUAL) ? " (virtual: its GPU range comes at first use)" : "");
    if (!(b->flags & NVN_POOL_VIRTUAL)) {
        o2n_nvn_drop_check(slot, b->flags, b->mem, b->size);
    }
    /* A large pool the CPU may not touch, for render targets or behind
       virtual pools: what the game never wrote goes back to the system
       until the GPU uses it (o2n/giveback.h; the service thread decides). */
    if ((b->flags & NVN_POOL_CPU_NO_ACCESS) &&
        (b->flags & (NVN_POOL_COMPRESSIBLE | NVN_POOL_PHYSICAL)) &&
        !(b->flags & (NVN_POOL_VIRTUAL | NVN_POOL_SHADER_CODE)) && b->mem &&
        b->size >= (4u << 20)) {
        NvnCall g = {.op = NC_POOL_BLOCK, .a = {slot, 2}};
        rpc(&g);
    }
    return true;
}

static void rec_mirror_drop(NvnPoolHost *h); /* P3R fork (sf132): gpu_rec_mirror */

/* (sf478) The maker thread's jobs: slots, a ring; whoever asks adds one and wakes it (svcs and atomics only: threads of the game's). */
volatile uint32_t g_o2n_pre_on = 3u, g_o2n_pre_n[8];
uint32_t g_nvn_pre_up, g_nvn_pre_ring[NVN_PRE_RING], g_nvn_pre_head __attribute__((aligned(64))), g_nvn_pre_tail __attribute__((aligned(64)));

void o2n_nvn_pre_post(uint32_t slot, NvnPoolHost *h, uint32_t what)
{
    __atomic_store_n(&h->pre, what, __ATOMIC_RELEASE);
    const uint32_t at = __atomic_fetch_add(&g_nvn_pre_head, 1u, __ATOMIC_ACQ_REL);
    __atomic_store_n(&g_nvn_pre_ring[at % NVN_PRE_RING], slot, __ATOMIC_RELEASE); /* (never more jobs than threads that wait for one: the ring cannot run over) */
    svcSignalToAddress(&g_nvn_pre_head, SignalType_Signal, 0, 1);
}

/* Until it is not one of the two any more, or for so long at the most. */
static void pre_stand(NvnPoolHost *h, uint32_t a, uint32_t b, uint64_t ms)
{
    const uint64_t t0 = armGetSystemTick();
    uint32_t s;
    while ((s = __atomic_load_n(&h->pre, __ATOMIC_ACQUIRE)) == a || s == b) {
        if (armGetSystemTick() - t0 > 19200ull * ms) {
            return;
        }
        svcWaitForAddress(&h->pre, ArbitrationType_WaitIfEqual, (s32)s, 2000000ll);
    }
}

void o2n_nvn_pre_ask(uint32_t slot)
{
    if (!slot || slot > NVN_MAX_POOLS || !(g_o2n_pre_on & 1u) || !__atomic_load_n(&g_nvn_pre_up, __ATOMIC_ACQUIRE)) {
        return;
    }
    NvnPoolHost *const h = &g_nvn.pools[slot - 1u];
    if (!h->used || !(h->flags & NVN_POOL_SHADER_CODE) || (h->flags & NVN_POOL_VIRTUAL) || !h->cpu || h->size > NVN_PRE_MOST || h->size < NVN_PRE_LEAST || ((uint64_t)(uintptr_t)h->cpu & 0xFFFu) || (h->size & 0xFFFu) ||
        __atomic_load_n(&h->win, __ATOMIC_ACQUIRE) || __atomic_load_n(&h->pre, __ATOMIC_ACQUIRE) != NVN_PRE_NONE) {
        return; /* it has one, or none like that */
    }
    __atomic_add_fetch(&g_o2n_pre_n[0], 1u, __ATOMIC_RELAXED);
    o2n_nvn_pre_post(slot, h, NVN_PRE_ASKED);
    pre_stand(h, NVN_PRE_ASKED, NVN_PRE_MAKING, 200u); /* (the service thread waits for one that is being made as well: pre_take) */
}

void o2n_nvn_pre_gone(NvnPoolHost *h)
{
    pre_stand(h, NVN_PRE_DROP, NVN_PRE_DROPPING, NVN_RPC_MS); /* (as long as it would have stood for the service thread: the memory is the game's again behind this) */
}

static void nvnMemoryPoolFinalize(NvnPool *p)
{
    FIRST("nvnMemoryPoolFinalize");
    NvnPoolHost *h = pool_host(p);
    if (!h) {
        return;
    }
    /* Also with mapped virtual pool pages anywhere: this pool's may be among
       them, and they must be unmapped before the game frees its memory. The
       service thread also puts converted textures back in the Switch 2's
       order (o2n_nvn_nocpu_pool_gone, which ends their pending pages) and
       notes the data the pool leaves (o2n_nvn_fin_drop_wanted). */
    if (__atomic_load_n(&h->state, __ATOMIC_ACQUIRE) == 1 ||
        __atomic_load_n(&h->win, __ATOMIC_ACQUIRE) || __atomic_load_n(&h->pre, __ATOMIC_ACQUIRE) || h->alias ||
        __atomic_load_n(&g_nvn_vp_runs, __ATOMIC_RELAXED) ||
        __atomic_load_n(&h->gb_bytes, __ATOMIC_ACQUIRE) ||
        o2n_nvn_fin_drop_wanted(h->flags, h->cpu, h->size) || nocpu_pool_has(p->slot, h->serial)) {
        NvnCall f = {.op = NC_POOL_BLOCK, .a = {p->slot, 1}}; /* a[1] = 1: destroy */
        rpc(&f);
        o2n_nvn_pre_gone(h); /* (sf478) */
    }
    /* Pending pages the service thread did not end (no call): no sweep reads
       the pool's pages once the game may free its memory. */
    nocpu_pend_pool_gone(p->slot);
    late_pool_gone(p->slot); /* (sf192) */
    rec_mirror_drop(h); /* P3R fork (sf132): gpu_rec_mirror */
    __atomic_store_n(&h->used, 0, __ATOMIC_RELEASE);
    p->magic = 0;
}

static void *nvnMemoryPoolMap(const NvnPool *p)
{
    return p ? p->mem : 0;
}

static void nvnMemoryPoolFlushMappedRange(const NvnPool *p, int64_t off, size_t n)
{
    pkg_flush(p, off, n);
    raw_flush(p, off, n);
    cache_flush(p, off, n);
}

static void nvnMemoryPoolInvalidateMappedRange(const NvnPool *p, int64_t off, size_t n)
{
    cache_flush(p, off, n);
}

static uint64_t nvnMemoryPoolGetBufferAddress(const NvnPool *p)
{
    uint64_t a = pool_gpu(p);
    NvnPoolHost *h = a ? pool_host(p) : NULL;
    if (h && (h->flags & NVN_POOL_VIRTUAL)) {
        /* Any address in a virtual pool may follow: every run is mapped,
           now and from now on. */
        (void)slot_range_addr(p->slot, 0, h->size, false);
    }
    if (!a) {
        ONCE("NVN: nvnMemoryPoolGetBufferAddress: pool %u has no GPU address",
             p ? p->slot : 0);
    }
    return a;
}

static int nvnMemoryPoolGetFlags(const NvnPool *p)
{
    return p ? (int)p->flags : 0;
}

static void nvnBufferBuilderSetDefaults(NvnBufBuilder *b)
{
    void *dev = b->dev; /* games set the device before the defaults */
    o2n_memset(b, 0, sizeof(*b));
    b->dev = dev;
}

static void nvnBufferBuilderSetDevice(NvnBufBuilder *b, void *d)
{
    b->dev = d;
}

static void nvnBufferBuilderSetStorage(NvnBufBuilder *b, const NvnPool *p, int64_t off, size_t n)
{
    b->pool = p;
    b->off = off;
    b->size = n;
}

static bool nvnBufferInitialize(NvnBuf *buf, const NvnBufBuilder *b)
{
    FIRST("nvnBufferInitialize");
    o2n_memset(buf, 0, sizeof(*buf));
    buf->magic = NVN_BUF_MAGIC;
    buf->pool = b->pool;
    buf->off = b->off;
    buf->size = b->size;
    NvnCensus *k = nvn_census(b->pool);
    __atomic_fetch_add(&k->buf, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&k->buf_bytes, (uint64_t)b->size, __ATOMIC_RELAXED);
    uint64_t end = (uint64_t)b->off + (uint64_t)b->size;
    uint64_t high = __atomic_load_n(&k->buf_high, __ATOMIC_RELAXED);
    while (b->off >= 0 && end > high &&
           !__atomic_compare_exchange_n(&k->buf_high, &high, end, true, __ATOMIC_RELAXED,
                                        __ATOMIC_RELAXED)) {
    }
    return true;
}

static void nvnBufferFinalize(NvnBuf *buf)
{
    if (buf->magic == NVN_BUF_MAGIC) {
        NvnCensus *k = nvn_census(buf->pool);
        __atomic_fetch_add(&k->buf_freed, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&k->buf_freed_bytes, (uint64_t)buf->size, __ATOMIC_RELAXED);
    }
    buf->magic = 0;
}

static uint64_t nvnBufferGetAddress(const NvnBuf *buf)
{
    /* Off and size as they are now: engines retarget buffers in place. */
    uint64_t a = range_addr(buf->pool, buf->off, buf->size, true);
    if (!a) {
        ONCE("NVN: nvnBufferGetAddress: no GPU memory for a buffer (pool %u, offset 0x%lx, size "
             "0x%lx)",
             buf->pool ? buf->pool->slot : 0, (unsigned long)buf->off,
             (unsigned long)buf->size);
    }
    return a;
}

static const NvnPool *nvnBufferGetMemoryPool(const NvnBuf *buf)
{
    return buf->pool;
}

static size_t nvnBufferGetSize(const NvnBuf *buf)
{
    return (size_t)buf->size;
}

static void *nvnBufferMap(const NvnBuf *buf)
{
    return buf->pool ? buf->pool->mem + buf->off : 0;
}

static void nvnBufferFlushMappedRange(const NvnBuf *buf, int64_t off, size_t n)
{
    ft_count(FT_FLUSH);
    cache_flush(buf->pool, buf->off + off, n);
}

static void nvnBufferInvalidateMappedRange(const NvnBuf *buf, int64_t off, size_t n)
{
    cache_flush(buf->pool, buf->off + off, n);
}

/* --- textures ------------------------------------------------------------------------ */

static void nvnTextureBuilderSetDefaults(NvnTexBuilder *b)
{
    FIRST("nvnTextureBuilderSetDefaults");
    void *dev = b->dev; /* games set the device before the defaults */
    o2n_memset(b, 0, sizeof(*b));
    b->dev = dev;
    b->target = NVN_TARGET_2D;
    b->width = b->height = b->depth = 1;
    b->levels = 1;
}

static void nvnTextureBuilderSetDevice(NvnTexBuilder *b, void *d)
{
    b->dev = d;
}

static void nvnTextureBuilderSetFlags(NvnTexBuilder *b, int f)
{
    b->flags = (uint32_t)f;
}

static void nvnTextureBuilderSetTarget(NvnTexBuilder *b, int t)
{
    b->target = (uint32_t)t;
}

static void nvnTextureBuilderSetFormat(NvnTexBuilder *b, int f)
{
    b->format = (uint32_t)f;
}

static void nvnTextureBuilderSetWidth(NvnTexBuilder *b, int v)
{
    b->width = v;
}

static void nvnTextureBuilderSetHeight(NvnTexBuilder *b, int v)
{
    b->height = v;
}

static void nvnTextureBuilderSetDepth(NvnTexBuilder *b, int v)
{
    b->depth = v;
}

static void nvnTextureBuilderSetSize1D(NvnTexBuilder *b, int w)
{
    b->width = w;
    b->height = 1;
    b->depth = 1;
}

static void nvnTextureBuilderSetSize2D(NvnTexBuilder *b, int w, int h)
{
    b->width = w;
    b->height = h;
    b->depth = 1;
}

static void nvnTextureBuilderSetSize3D(NvnTexBuilder *b, int w, int h, int d)
{
    b->width = w;
    b->height = h;
    b->depth = d;
}

static void nvnTextureBuilderSetLevels(NvnTexBuilder *b, int v)
{
    b->levels = v;
}

static void nvnTextureBuilderSetSamples(NvnTexBuilder *b, int s)
{
    b->samples = s;
}

static void nvnTextureBuilderSetStride(NvnTexBuilder *b, int64_t s)
{
    b->stride = s;
}

static void nvnTextureBuilderSetStorage(NvnTexBuilder *b, const NvnPool *p, int64_t off)
{
    b->pool = p;
    b->off = off;
}

static void nvnTextureBuilderSetPackagedTextureLayout(NvnTexBuilder *b, const uint8_t *l)
{
    FIRST("nvnTextureBuilderSetPackagedTextureLayout");
    if (l) {
        o2n_memcpy(b->layout, l, 8);
        b->has_layout = 1;
    } else {
        b->has_layout = 0;
    }
}

static int nvnTextureBuilderGetWidth(const NvnTexBuilder *b)
{
    return b->width;
}

static int nvnTextureBuilderGetHeight(const NvnTexBuilder *b)
{
    return b->height;
}

static void tex_from_builder(NvnTex *t, const NvnTexBuilder *b)
{
    o2n_memset(t, 0, sizeof(*t));
    t->flags = b->flags;
    t->target = b->target;
    t->format = b->format;
    t->width = b->width;
    t->height = b->height;
    t->depth = b->depth;
    t->levels = b->levels;
    t->samples = b->samples;
    t->pool = b->pool;
    t->off = b->off;
    t->stride = b->stride;
    t->has_layout = b->has_layout;
    t->layout[0] = b->layout[0];
    t->layout[1] = b->layout[1];
    o2n_memcpy(t->swizzle, b->swizzle, 4);
    t->has_swizzle = b->has_swizzle;
    t->dsmode = b->dsmode;
}

static bool builder_layout(const NvnTexBuilder *b, DkImageLayout *l)
{
    ensure_device();
    NvnTex t;
    tex_from_builder(&t, b);
    return o2n_nvn_layout(&t, l);
}

static size_t nvnTextureBuilderGetStorageSize(const NvnTexBuilder *b)
{
    DkImageLayout l;
    if (!builder_layout(b, &l)) {
        return 4096; /* never 0: games allocate this from their own heaps */
    }
    return (size_t)dkImageLayoutGetSize(&l);
}

static size_t nvnTextureBuilderGetStorageAlignment(const NvnTexBuilder *b)
{
    DkImageLayout l;
    if (!builder_layout(b, &l)) {
        return 4096;
    }
    uint32_t a = dkImageLayoutGetAlignment(&l);
    return a < 512 ? 512 : a;
}

/* --- texture size (texture_size) --------------------------------------------
 *
 * The player's Texture size setting: a texture whose longest side is larger
 * is drawn from its first mip level that fits (or its last), and the memory
 * of the levels above it is given back with their data. The image the GPU
 * gets is the chain from that level on (o2n_nvn_layout_cut), at its place
 * in the storage; views and copies count levels from there
 * (o2n_nvn_view), a copy or target use of a level left out is skipped
 * (nvn_dk.c target_view), and nothing reads those bytes, so the conversion
 * from the Switch 2's tiling leaves them (nocpu_convert). The game still
 * sees the whole chain: its storage size, address and level count.
 *
 * Only for what the game loads as asset data and nothing writes: 2D
 * textures with more than one level, one sample, packaged or block
 * compressed, in a pool that is not virtual, physical or compressible, and
 * not render targets, linear, display, video or (uncompressed) shader
 * images; and only where that memory can be given back with its data
 * (o2n_nvn_may_drop: lazy memory, or the game's own with own-memory
 * reclaims), else nothing is gained; and once the boot self-test passed
 * (nvn_selftest.c cut_test, g_nvn_cut_test). In a pool the CPU may touch
 * (one title keeps all its textures in such pools, which are also shader
 * code pools), only a texture whose data is already in its storage at
 * nvnTextureInitialize (the first bytes from the cut on are mapped and not
 * all zero): that data is converted from there on at init (raw_init), and
 * a texture the game fills later keeps its full size, since what it writes
 * would map the given-back memory again. That case needs its own self-test
 * pass (g_nvn_cut_cpu_test). Shader code pools give textures partial blocks
 * from the cut on (nvn_dk.c tex_init), as other pools. The chain's sizes must add
 * up: the levels left out (the chain cut long) plus the image from the cut
 * on make the whole chain, at a 512-byte boundary, in deko3d's plain
 * block-linear kind. The sampler's minimum and maximum level of detail then
 * count from the cut too (unverified whether games set them above 0 on
 * such textures). Game threads. */
static uint32_t g_tex_size;
uint8_t g_nvn_cut_test, g_nvn_cut_cpu_test;

void o2n_nvn_set_texture_size(uint32_t size)
{
    g_tex_size = size;
}

uint32_t o2n_nvn_texture_size(void)
{
    return g_tex_size;
}

/* The longest side a w x h texture keeps (0: no limit). A texture 4:1 or
   longer (sky strips, gradients) is limited on its shortest side instead,
   its longest side at most 512, what 512 keeps: at 256 or 128 a 1024x128
   cloud strip would be 128x16, blocky across the sky. At 512 and above
   nothing changes. */
static uint32_t tex_limit(uint32_t w, uint32_t h)
{
    uint32_t lim = g_tex_size;
    uint32_t side = w > h ? w : h, shortest = w < h ? w : h;
    if (lim && lim < 512 && side / shortest >= 4) {
        uint64_t l = (uint64_t)lim * (side / shortest);
        lim = l > 512 ? 512 : (uint32_t)l;
    }
    return lim;
}

static uint32_t tex_cut(const NvnTex *t, const DkImageLayout *full, uint64_t *skip)
{
    *skip = 0;
    const NvnPool *p = t->pool;
    const O2nNvnFormat *f = o2n_nvn_format(t->format);
    uint32_t w = (uint32_t)(t->width > 0 ? t->width : 1);
    uint32_t h = (uint32_t)(t->height > 0 ? t->height : 1);
    uint32_t side = w > h ? w : h;
    uint32_t lim = tex_limit(w, h);
    if (!lim || side <= lim || t->target != NVN_TARGET_2D || t->levels < 2 ||
        t->samples > 1 || !f || !f->image || !p || !p->mem || t->off < 0) {
        return 0;
    }
    bool compressed = f->image >= DkImageFormat_RGB_BC1 &&
                      f->image <= DkImageFormat_RGBA_ASTC_12x12_sRGB;
    bool depth = f->image >= DkImageFormat_S8 && f->image <= DkImageFormat_ZF32_X24S8;
    if (depth || (!t->has_layout && !compressed) ||
        (t->flags & (NVN_TEX_LINEAR | NVN_TEX_LINEAR_RENDER_TARGET | NVN_TEX_COMPRESSIBLE |
                     NVN_TEX_DISPLAY | NVN_TEX_VIDEO_DECODE)) ||
        ((t->flags & NVN_TEX_IMAGE) && !compressed) ||
        ((t->flags & NVN_TEX_MINIMAL_LAYOUT) && !t->has_layout) ||
        (p->flags & (NVN_POOL_VIRTUAL | NVN_POOL_PHYSICAL | NVN_POOL_COMPRESSIBLE))) {
        return 0;
    }
    bool cpu = !(p->flags & NVN_POOL_CPU_NO_ACCESS);
    uint8_t test = __atomic_load_n(&g_nvn_cut_test, __ATOMIC_ACQUIRE);
    if (test != 3 && (test != 1 || (cpu && __atomic_load_n(&g_nvn_cut_cpu_test,
                                                           __ATOMIC_ACQUIRE) != 1) ||
                      !o2n_nvn_may_drop((uint64_t)(uintptr_t)(p->mem + t->off)))) {
        return 0;
    }
    uint32_t k = 0;
    while ((side >> k) > lim && k + 1 < (uint32_t)t->levels) {
        k++;
    }
    NvnTex head = *t;
    head.levels = (int32_t)k;
    DkImageLayout lh, lc;
    NvnTex cut = *t;
    cut.cut = (uint8_t)k;
    if (!o2n_nvn_layout(&head, &lh) || !o2n_nvn_layout_cut(&cut, &lc)) {
        return 0;
    }
    uint64_t lead = dkImageLayoutGetSize(&lh), all = dkImageLayoutGetSize(full);
    if (dkImageLayoutGetAlignment(full) != 512 || dkImageLayoutGetAlignment(&lc) != 512 ||
        (lead & 511) || lead + dkImageLayoutGetSize(&lc) != all) {
        ONCE("NVN: a %ux%u texture (format 0x%x, %d levels) keeps its full size: its levels "
             "from %u on are not laid out as a chain of their own (0x%lx + 0x%lx of 0x%lx "
             "bytes)",
             w, h, t->format, t->levels, k, (unsigned long)lead,
             (unsigned long)dkImageLayoutGetSize(&lc), (unsigned long)all);
        return 0;
    }
    if (cpu) {
        const uint8_t *kp = p->mem + t->off + lead;
        uint64_t kn = all - lead < PKG_SAMPLE ? all - lead : PKG_SAMPLE;
        if (!page_mapped(kp) || !page_mapped(kp + kn - 1) || !pkg_sig(kp, kn)) {
            return 0; /* filled later: what the game writes would map it again */
        }
    }
    *skip = lead;
    return k;
}

/* P3R fork: the game's presents so far (nvnQueuePresentTexture), and the window of presents in which buffer
   texture registrations and finalizes are logged (the forward light grid's SRV IDs, exp116). */
uint32_t g_nvn_presents_seen; /* (sf338) romfs_io.c reads it */
#define REGTRACE_FROM 9995u
#define REGTRACE_TO 10005u

static bool regtrace_on(void)
{
    const uint32_t pn = __atomic_load_n(&g_nvn_presents_seen, __ATOMIC_RELAXED);
    return pn >= REGTRACE_FROM && pn <= REGTRACE_TO;
}

static bool nvnTextureInitialize(NvnTex *t, const NvnTexBuilder *b)
{
    FIRST("nvnTextureInitialize");
    ensure_device();
    NvnTex rec;
    tex_from_builder(&rec, b);
    /* P3R fork: who makes the 1080p textures the 720p port keeps (the interface layers and
       copies main.preset720e did not reach) and the 2048x2048 RGBA16F one (32 MiB): the game's
       call chain of the first 16. */
    if ((rec.width == 1920 && (rec.height == 1080 || rec.height == 1088)) ||
        (rec.width == 2048 && rec.height == 2048 && rec.format == 0x29)) {
        static uint32_t told;
        if (__atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 16) {
            O2N_INFO("NVN: a %dx%d texture (format 0x%x, flags 0x%x, levels %d) is made from:",
                     rec.width, rec.height, rec.format, rec.flags, rec.levels);
            o2n_gate_log_backtrace(O2N_LOG_INFO, (uint64_t)(uintptr_t)__builtin_frame_address(0));
        }
    }
    /* The game made a texture in this object before (finalized or not, the
       old fields are still there) with the same memory and format, and this
       one is smaller: a scene target lowered in place. Its first size goes
       along, for the scene upscaler (nvn_dk.c scene_stretch). */
    rec.full_w = rec.full_h = 0;
    if ((t->magic == NVN_TEX_MAGIC || t->magic == 0) && t->slot && rec.pool &&
        t->pool == rec.pool && t->off == rec.off && t->format == rec.format &&
        t->target == rec.target && rec.width > 0 && rec.height > 0) {
        uint32_t ow = t->full_w ? t->full_w : (uint32_t)t->width;
        uint32_t oh = t->full_h ? t->full_h : (uint32_t)t->height;
        uint32_t nw = (uint32_t)rec.width, nh = (uint32_t)rec.height;
        if (nw <= ow && nh <= oh && (nw < ow || nh < oh) && ow <= 0xFFFFu && oh <= 0xFFFFu) {
            rec.full_w = (uint16_t)ow;
            rec.full_h = (uint16_t)oh;
        }
    }
    uint32_t pend = 0;
    uint64_t skip = 0; /* bytes of the levels left out (tex_cut) */
    bool live = rec.pool && rec.pool->magic == NVN_POOL_MAGIC;
    bool nocpu = live && (rec.pool->flags & NVN_POOL_CPU_NO_ACCESS);
    /* A pool the CPU may touch: the layout only for a texture tex_cut may
       take (larger than texture_size, with more than one level). */
    bool large = g_tex_size && rec.levels > 1 &&
                 ((uint32_t)rec.width > g_tex_size || (uint32_t)rec.height > g_tex_size);
    if (nocpu || (live && large)) {
        DkImageLayout l;
        if (o2n_nvn_layout(&rec, &l)) {
            rec.cut = (uint8_t)tex_cut(&rec, &l, &skip);
            if (nocpu) {
                pend = nocpu_convert(&rec, skip, dkImageLayoutGetSize(&l));
            }
        }
    }
    /* P3R fork, gpu_texinit_post (nvn_dk.c o2n_nvn_tex_post): a texel buffer made here, its bookkeeping queued. */
    if (!pend && !skip) {
        _Static_assert(sizeof(NvnTex) <= NVN_POST_HANDLES * 8u && sizeof(NvnTex) % 8u == 0, "NvnTex in a post entry");
        const uint64_t site = (uint64_t)(uintptr_t)__builtin_return_address(0);
        uint64_t psize = 0, pgpu = 0;
        const uint32_t pslot = o2n_nvn_tex_post(&rec, site, &psize, &pgpu);
        if (pslot) {
            NvnCall pc = {.op = NC_TEX_POSTED, .a = {pslot, psize, pgpu, site}};
            (void)post(&pc, (const uint64_t *)(const void *)&rec, (uint32_t)(sizeof(NvnTex) / 8u), 4);
            __atomic_add_fetch(&g_nvn_texinit_calls, 1, __ATOMIC_RELAXED);
            if (__atomic_load_n(&g_ft_on, __ATOMIC_ACQUIRE)) {
                ft_count(FT_TEXINIT);
            }
            rec.magic = NVN_TEX_MAGIC;
            rec.slot = pslot;
            rec.storage_size = psize;
            rec.gpu = pgpu;
            o2n_memcpy(t, &rec, sizeof(rec));
            const bool pw = pkg_watched(&rec);
            const bool later = raw_add(&rec, pw, skip) && pw && raw_init(&rec, skip); /* (sf190) */
            if (pw && !later) { /* the watch compares bytes the GPU is about to exchange */
                pkg_init(&rec, skip);
            }
            return true;
        }
    }
    NvnCall c = {.op = NC_TEX_INIT,
                 .a = {0, 0, 0, (uint64_t)(uintptr_t)__builtin_return_address(0)},
                 .p = {&rec}};
    if (live) {
        o2n_nvn_pre_ask(rec.pool->slot); /* (sf478) */
    }
    /* P3R fork: the caller waits for the service thread, which serves the call only after the work queued before
       it (nvn_dk.c texture init line): counted for the frame pacing summary. */
    const uint64_t ti0 = armGetSystemTick();
    const int ti_rc = rpc(&c);
    __atomic_add_fetch(&g_nvn_texinit_calls, 1, __ATOMIC_RELAXED);
    const uint64_t tiw = armGetSystemTick() - ti0;
    __atomic_add_fetch(&g_nvn_texinit_ticks, tiw, __ATOMIC_RELAXED);
    if (__atomic_load_n(&g_ft_on, __ATOMIC_ACQUIRE)) {
        ft_count(FT_TEXINIT); /* P3R fork: the frame trace counts them and their wait */
        __atomic_add_fetch(&g_ft_tiw, tiw, __ATOMIC_RELAXED);
    }
    if (ti_rc != 0) {
        nocpu_pend_bind(pend, 0);
        o2n_memset(t, 0, sizeof(*t));
        return false;
    }
    rec.magic = NVN_TEX_MAGIC;
    rec.slot = (uint32_t)c.a[0];
    nocpu_pend_bind(pend, rec.slot);
    rec.storage_size = c.a[1];
    rec.gpu = c.a[2];
    o2n_nvn_tex_post_check(&rec); /* (sf184) gpu_texinit_post = check */
    o2n_memcpy(t, &rec, sizeof(rec));
    /* Converted first, so the watch keeps the converted bytes as its
       reference. */
    bool watched = pkg_watched(&rec);
    const bool later = raw_add(&rec, watched, skip) && watched && raw_init(&rec, skip); /* (sf190) */
    if (watched && !later) {
        pkg_init(&rec, skip);
    }
    return true;
}

uint32_t g_nvn_top_freed[NVN_TOP_KINDS], g_nvn_top_gen[NVN_TOP_KINDS];
uint64_t g_nvn_top_freed_bytes[NVN_TOP_KINDS];
uint64_t g_tex_live_n[2][NVN_LIVE_SIDES], g_tex_live_bytes[2][NVN_LIVE_SIDES];

static uint32_t g_rw2_fini_lines;
static bool rw2_range_has(uint64_t gpu);

static void nvnTextureFinalize(NvnTex *t)
{
    /* P3R fork: regwatch2's grid textures finalized, on the game's thread (the service thread's fini flag comes
       later: NC_TEX_FINI is posted). */
    if (t->magic == NVN_TEX_MAGIC && t->target == NVN_TARGET_BUFFER && (t->format == 0xb || t->format == 0x8) &&
        t->width >= 2048 && g_rw2_fini_lines < 400 && rw2_range_has(t->gpu)) {
        g_rw2_fini_lines++;
        O2N_INFO("NVN: regwatch2 present %u: grid tex %u (%d texels, format 0x%x) finalized",
                 __atomic_load_n(&g_nvn_presents_seen, __ATOMIC_RELAXED), t->slot, t->width, t->format);
    }
    if (t->magic == NVN_TEX_MAGIC && t->target == NVN_TARGET_BUFFER && regtrace_on()) {
        O2N_INFO("NVN: regtrace present %u: tex %u finalized (buffer of %d texels, format 0x%x)",
                 __atomic_load_n(&g_nvn_presents_seen, __ATOMIC_RELAXED), t->slot, t->width, t->format);
    }
    if (t->magic == NVN_TEX_MAGIC) {
        late_gone(t); /* (sf192) */
        raw_drop(t, false);
        nocpu_pend_tex_gone(t, false);
        NvnCensus *k = nvn_census(t->pool);
        __atomic_fetch_add(&k->tex_freed, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&k->tex_freed_bytes, t->storage_size, __ATOMIC_RELAXED);
        NvnTexHost *h = nvn_tex_host(t->slot);
        if (h && h->live_row) {
            const uint32_t r = h->live_row - 1u;
            __atomic_fetch_sub(&g_tex_live_n[r / NVN_LIVE_SIDES][r % NVN_LIVE_SIDES], 1, __ATOMIC_RELAXED);
            __atomic_fetch_sub(&g_tex_live_bytes[r / NVN_LIVE_SIDES][r % NVN_LIVE_SIDES], h->bytes,
                               __ATOMIC_RELAXED);
            h->live_row = 0;
        }
        if (h && h->top_kind && h->top_kind <= NVN_TOP_KINDS &&
            __atomic_load_n(&g_nvn_top_gen[h->top_kind - 1], __ATOMIC_RELAXED) == h->top_gen) {
            __atomic_fetch_add(&g_nvn_top_freed[h->top_kind - 1], 1, __ATOMIC_RELAXED);
            __atomic_fetch_add(&g_nvn_top_freed_bytes[h->top_kind - 1], h->bytes,
                               __ATOMIC_RELAXED);
        }
        /* Queued submits that draw with it may not have run yet, and the
           game may submit commands it recorded before (on the console the
           commands hold the texture's address): the service thread keeps
           the image for them (nvn_dk.c tex_fini). Only with the service
           thread stuck is the slot freed here. */
        NvnCall c = {.op = NC_TEX_FINI, .a = {t->slot}};
        if (h && !post(&c, NULL, 0, 4) && rpc(&c) != 0) {
            h->ok = 0;
            __atomic_store_n(&h->used, 0, __ATOMIC_RELEASE);
            o2n_nvn_tex_slot_freed(t->slot); /* P3R fork: the free-slot bitmap (nvn_dk.c tfb_*) */
        }
    }
    t->magic = 0;
}

static int nvnTextureGetWidth(const NvnTex *t)
{
    return t->width;
}

static int nvnTextureGetHeight(const NvnTex *t)
{
    return t->height;
}

static int nvnTextureGetFormat(const NvnTex *t)
{
    return (int)t->format;
}

static int nvnTextureGetFlags(const NvnTex *t)
{
    return (int)t->flags;
}

static int nvnTextureGetTarget(const NvnTex *t)
{
    return (int)t->target;
}

static int nvnTextureGetStorageSize(const NvnTex *t)
{
    return (int)t->storage_size;
}

/* CPU texel access works on linear textures only (rows at the stride). */
static uint8_t *texel_base(const NvnTex *t, const NvnCopyRegion *r, size_t *row, size_t *bytes)
{
    if (!(t->flags & (NVN_TEX_LINEAR | NVN_TEX_LINEAR_RENDER_TARGET)) || !t->pool || !r ||
        t->stride <= 0) {
        return 0;
    }
    size_t bpp = (size_t)t->stride / (size_t)(t->width > 0 ? t->width : 1);
    if (!bpp) {
        return 0;
    }
    *row = (size_t)t->stride;
    *bytes = (size_t)r->width * bpp;
    return t->pool->mem + t->off + (size_t)r->y * (size_t)t->stride + (size_t)r->x * bpp;
}

/* Texel calls by call site and texture (nvn_priv.h NvnTexelSite): which game
   code reads or writes which texture through WriteTexels / ReadTexels, how
   often and for how long. The frame pacing summary lists them. */
NvnTexelSite g_nvn_texel_sites[NVN_TEXEL_SITES];

/* how: 0 a linear texture copied on the CPU, 1 a block-linear one by a GPU
   copy waited for, 2 a block-linear one read on the CPU (bl_cpu_read). */
static void texel_count(const NvnTex *t, const NvnCopyRegion *r, uint64_t lr, bool read,
                        uint32_t how, uint64_t t0)
{
    uint64_t ns = armTicksToNs(armGetSystemTick() - t0);
    uint32_t slot = t && t->magic == NVN_TEX_MAGIC ? t->slot : 0;
    uint32_t key = (uint32_t)read | how << 1;
    NvnTexelSite *e = NULL;
    /* The site's entry; else a free one is claimed. Two threads that miss
       at once can claim two entries for one site (the log then shows it
       twice). */
    for (uint32_t i = 0; i < NVN_TEXEL_SITES && !e; i++) {
        NvnTexelSite *c = &g_nvn_texel_sites[i];
        if (__atomic_load_n(&c->state, __ATOMIC_ACQUIRE) == 2 && c->lr == lr &&
            c->slot == slot && c->kind == key) {
            e = c;
        }
    }
    for (uint32_t i = 0; i < NVN_TEXEL_SITES && !e; i++) {
        NvnTexelSite *c = &g_nvn_texel_sites[i];
        uint32_t want = 0;
        if (__atomic_compare_exchange_n(&c->state, &want, 1, false, __ATOMIC_ACQ_REL,
                                        __ATOMIC_RELAXED)) {
            c->lr = lr;
            c->slot = slot;
            c->kind = key;
            c->width = t ? (uint32_t)t->width : 0;
            c->height = t ? (uint32_t)t->height : 0;
            c->format = t ? t->format : 0;
            c->calls = c->texels = c->ns = c->calls_all = 0;
            __atomic_store_n(&c->state, 2, __ATOMIC_RELEASE);
            e = c;
        }
    }
    if (!e) {
        __atomic_fetch_add(&g_nvn_texel_sites_full, 1, __ATOMIC_RELAXED);
        return;
    }
    e->rw = r ? (uint32_t)r->width : 0;
    e->rh = r ? (uint32_t)r->height : 0;
    uint64_t b = r && r->width > 0 && r->height > 0 ? (uint64_t)r->width * (uint64_t)r->height : 0;
    __atomic_fetch_add(&e->calls, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&e->texels, b, __ATOMIC_RELAXED);
    __atomic_fetch_add(&e->ns, ns, __ATOMIC_RELAXED);
    __atomic_fetch_add(&e->calls_all, 1, __ATOMIC_RELAXED);
}

uint64_t g_nvn_texel_sites_full;

/* nvnTextureReadTexels on a block-linear texture, read on the CPU. The GPU
   copy (NC_TEXELS) stops the game thread and the service thread for a GPU
   round trip (on its own queue; without that queue it also waits for every
   submit queued before it, on a GPU-bound frame tens of ms). NVN
   reads such a texture on the CPU too, and its storage is the game's pool
   memory (the deko3d blocks lie over it), so the CPU can read it the same
   way, as on the console after the game's own sync wait. Taken for level 0
   of a 2D texture of an uncompressed format, and only once a GPU copy of the
   whole texture gave the same bytes as the CPU read with one block height
   and no other (bl_check): a layout this does not know keeps the GPU copy.
   The check proves the addressing. That the game waits for the GPU before
   it reads, as it must on the console, is not checked: a CPU read sees the
   memory as it is at the call, where the GPU copy saw it after all work
   queued before. */
#define BL_CHECK_MAX (64u << 10) /* the largest texture checked, bytes */
#define BL_TRIES 8               /* checks that could not decide, before giving up */
static uint8_t g_bl_buf[BL_CHECK_MAX];
/* The texture's storage as the service thread copied it right after the GPU
   copy (NC_TEXELS a[3], a[4], out[1]): a texture the game draws every frame
   has changed again by the time the game thread compares. g_bl_busy: one
   check at a time; another read meanwhile is not checked. */
static uint8_t g_bl_raw[BL_CHECK_MAX];
static uint32_t g_bl_busy;
static uint32_t g_bl_cpu, g_bl_gpu; /* textures read on the CPU, kept on the GPU copy */

typedef struct {
    NvnTexHost *h;
    const uint8_t *base;
    uint32_t bpb, wb, rows; /* bytes per texel, level 0's width in bytes, rows */
} BlTex;

/* Whether a read can be a CPU read; else *why says why not. */
static bool bl_tex(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r, BlTex *o,
                   const char **why)
{
    *why = "no texture, pool or region";
    if (!t || t->magic != NVN_TEX_MAGIC || !r || !t->pool || t->pool->magic != NVN_POOL_MAGIC ||
        !t->pool->mem || t->off < 0) {
        return false;
    }
    *why = "its pool has no CPU access";
    if (t->pool->flags & NVN_POOL_CPU_NO_ACCESS) {
        return false;
    }
    *why = "its larger levels are left out (texture_size)";
    if (t->cut) {
        return false;
    }
    *why = "not a 2D texture of one sample";
    if ((t->target != NVN_TARGET_2D && t->target != NVN_TARGET_RECTANGLE) || t->samples > 1 ||
        (t->flags & (NVN_TEX_LINEAR | NVN_TEX_LINEAR_RENDER_TARGET))) {
        return false;
    }
    *why = "a level other than 0";
    if (v && (v->set & NVN_VIEW_LEVELS) && v->base_level != 0) {
        return false;
    }
    const O2nNvnFormat *f = o2n_nvn_format(t->format);
    const O2nNvnFormat *vf = v && (v->set & NVN_VIEW_FORMAT) ? o2n_nvn_format(v->format) : f;
    uint32_t bw = 1, bh = 1, vbw = 1, vbh = 1;
    uint32_t b = f && f->image ? o2n_dk_format_block(f->image, &bw, &bh) : 0;
    uint32_t vb = vf && vf->image ? o2n_dk_format_block(vf->image, &vbw, &vbh) : 0;
    *why = "a block-compressed format, or one whose view has other texel sizes";
    if (!b || b != vb || (b & (b - 1)) || b > 16 || bw != 1 || bh != 1 || vbw != 1 || vbh != 1) {
        return false;
    }
    uint32_t w = (uint32_t)(t->width > 0 ? t->width : 1), h = (uint32_t)(t->height > 0 ? t->height : 1);
    *why = "a region outside layer 0 or the texture";
    if (r->x < 0 || r->y < 0 || r->z != 0 || r->width <= 0 || r->height <= 0 || r->depth != 1 ||
        (uint32_t)r->x + (uint32_t)r->width > w || (uint32_t)r->y + (uint32_t)r->height > h) {
        return false;
    }
    NvnTexHost *th = nvn_tex_host(t->slot);
    *why = "no deko3d image";
    if (!th || !th->ok || th->buffer) {
        return false;
    }
    *o = (BlTex){th, t->pool->mem + t->off, b, w * b, h};
    return true;
}

/* Before a CPU read of a CPU-cached pool: lines cached before the GPU wrote. */
static void bl_cache(const NvnTex *t, const BlTex *b, uint32_t tile_h)
{
    if (t->pool->flags & NVN_POOL_CPU_CACHED) {
        uint64_t n = o2n_bl_size(b->wb, b->rows, tile_h);
        dcache_flush((void *)b->base, n < t->storage_size ? n : t->storage_size);
    }
}

/* True when the read was done on the CPU. */
static bool bl_cpu_read(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r, void *out)
{
    BlTex b;
    const char *why;
    if (!bl_tex(t, v, r, &b, &why)) {
        /* Once per texture, for the first 8: which rule kept the GPU copy. */
        static uint32_t logged;
        NvnTexHost *h = t && t->magic == NVN_TEX_MAGIC ? nvn_tex_host(t->slot) : NULL;
        if (h && !h->bl_why && __atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 8) {
            h->bl_why = 1;
            O2N_INFO("NVN: texture %u (%dx%d, format 0x%x, target %u, %d sample(s)): texel reads "
                     "stay GPU copies: %s (region %d,%d,%d %dx%dx%d)",
                     t->slot, t->width, t->height, t->format, t->target, t->samples, why,
                     r ? r->x : 0, r ? r->y : 0, r ? r->z : 0, r ? r->width : 0,
                     r ? r->height : 0, r ? r->depth : 0);
        }
        return false;
    }
    if (__atomic_load_n(&b.h->bl_state, __ATOMIC_ACQUIRE) != 1) {
        return false;
    }
    bl_cache(t, &b, b.h->bl_tile_h);
    o2n_bl_read(b.base, b.wb, b.h->bl_tile_h, (uint32_t)r->x * b.bpb, (uint32_t)r->y,
                (uint32_t)r->width * b.bpb, (uint32_t)r->height, out);
    return true;
}

/* Bytes of the texture's storage the check needs (0: no check): a read of
   the whole of level 0 of a texture not decided yet. */
static uint64_t bl_check_span(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r, BlTex *b)
{
    const char *why;
    if (!bl_tex(t, v, r, b, &why) || __atomic_load_n(&b->h->bl_state, __ATOMIC_ACQUIRE) != 0 ||
        r->x != 0 || r->y != 0 || (uint32_t)r->width * b->bpb != b->wb ||
        (uint32_t)r->height != b->rows || (uint64_t)b->wb * b->rows > BL_CHECK_MAX) {
        return 0;
    }
    return t->storage_size < BL_CHECK_MAX ? t->storage_size : BL_CHECK_MAX;
}

/* After a GPU copy of the whole of level 0 into `got`, with `raw` the
   storage's first `span` bytes as the GPU left them: the block heights (1 to
   32 GOBs) whose CPU read gives the same bytes. Exactly one (or, one GOB
   wide, any: then they all address alike) makes the texture's later reads
   CPU reads. Bytes all alike, several heights or none matching decide
   nothing; after BL_TRIES such checks the texture keeps the GPU copy. */
static void bl_check(const NvnTex *t, const BlTex *bp, const void *got, const uint8_t *raw,
                     uint64_t span)
{
    BlTex b = *bp;
    uint64_t n = (uint64_t)b.wb * b.rows;
    const uint8_t *g = got;
    bool varied = false;
    for (uint64_t i = 1; i < n && !varied; i++) {
        varied = g[i] != g[0];
    }
    uint32_t match = 0, nmatch = 0, best_th = 0;
    uint64_t best = 0; /* the closest height's equal bytes */
    if (varied) {
        for (uint32_t th = 0; th <= 5; th++) {
            if (o2n_bl_size(b.wb, b.rows, th) > span) {
                continue;
            }
            o2n_bl_read(raw, b.wb, th, 0, 0, b.wb, b.rows, g_bl_buf);
            uint64_t eq = 0;
            for (uint64_t i = 0; i < n; i++) {
                eq += g_bl_buf[i] == g[i];
            }
            if (eq > best) {
                best = eq;
                best_th = th;
            }
            if (eq == n) {
                match |= 1u << th;
                nmatch++;
            }
        }
    }
    uint32_t th = match ? (uint32_t)__builtin_ctz(match) : 0;
    bool one_gob = b.wb <= 64;
    uint8_t state = 0;
    if (varied && nmatch && (nmatch == 1 || one_gob)) {
        state = 1;
    } else if (++b.h->bl_tries >= BL_TRIES) {
        state = 2;
    }
    if (!state) {
        return;
    }
    b.h->bl_tile_h = (uint8_t)th;
    __atomic_store_n(&b.h->bl_state, state, __ATOMIC_RELEASE);
    if (state == 1) {
        uint32_t k = __atomic_add_fetch(&g_bl_cpu, 1, __ATOMIC_RELAXED);
        if (k <= 8) {
            /* Which block height the GPU uses for a level 0 smaller than the
               image's blocks is not known (blocklinear.h); this records it. */
            uint32_t asked = nvn_tile_h(t);
            O2N_INFO("NVN: texture %u (%dx%d, format 0x%x): texel reads on the CPU from now on "
                     "(a GPU copy matched blocks of %u GOB(s)%s; asked for the image: %u, or 1 "
                     "with a minimal layout; halved for its height: %u)",
                     t->slot, t->width, t->height, t->format, 1u << th,
                     one_gob ? ", any height: one GOB wide" : "", 1u << asked,
                     1u << o2n_bl_level_tile_h(asked, b.rows));
        }
    } else {
        uint32_t k = __atomic_add_fetch(&g_bl_gpu, 1, __ATOMIC_RELAXED);
        if (k <= 8) {
            O2N_ERR("NVN: texture %u (%dx%d, format 0x%x): texel reads stay GPU copies: %s "
                    "(the closest, blocks of %u GOB(s), gave %lu of %lu bytes; storage %lu bytes)",
                    t->slot, t->width, t->height, t->format,
                    !varied  ? "its bytes were all alike in the last check"
                    : nmatch ? "several block heights matched in the last check"
                             : "no block height gave the GPU copy's bytes in the last check",
                    1u << best_th, (unsigned long)best, (unsigned long)n,
                    (unsigned long)t->storage_size);
        }
    }
}

static void cubew_note(const char *what, const NvnTex *t, const NvnView *v, const NvnCopyRegion *r);
static void capw_frame_log(uint64_t present);

static void nvnTextureWriteTexels(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r,
                                  const void *src)
{
    const uint64_t t0 = armGetSystemTick(), lr = (uint64_t)(uintptr_t)__builtin_return_address(0);
    pkg_tex_write(t, NULL, NULL, "nvnTextureWriteTexels");
    cubew_note("WriteTexels", t, v, r);
    size_t row, bytes;
    uint8_t *dst = texel_base(t, r, &row, &bytes);
    if (!dst) {
        /* Block-linear: tiled by a GPU copy on the service thread. */
        FIRST("nvnTextureWriteTexels on a block-linear texture (GPU copy)");
        NvnCall c = {.op = NC_TEXELS, .a = {0, t->magic == NVN_TEX_MAGIC ? t->slot : 0, 0},
                     .p = {v, r, src}};
        rpc(&c);
        texel_count(t, r, lr, false, 1, t0);
        return;
    }
    const uint8_t *s = src;
    for (int y = 0; y < r->height; y++) {
        o2n_memcpy(dst + (size_t)y * row, s + (size_t)y * bytes, bytes);
    }
    texel_count(t, r, lr, false, 0, t0);
}

static void nvnTextureReadTexels(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r,
                                 void *out)
{
    const uint64_t t0 = armGetSystemTick(), lr = (uint64_t)(uintptr_t)__builtin_return_address(0);
    size_t row, bytes;
    uint8_t *src = texel_base(t, r, &row, &bytes);
    if (!src) {
        if (bl_cpu_read(t, v, r, out)) {
            texel_count(t, r, lr, true, 2, t0);
            return;
        }
        FIRST("nvnTextureReadTexels on a block-linear texture (GPU copy)");
        BlTex b;
        uint64_t span = bl_check_span(t, v, r, &b);
        if (span && __atomic_exchange_n(&g_bl_busy, 1, __ATOMIC_ACQUIRE)) {
            span = 0;
        }
        NvnCall c = {.op = NC_TEXELS,
                     .a = {0, t->magic == NVN_TEX_MAGIC ? t->slot : 0, 1,
                           span ? (uint64_t)(uintptr_t)b.base : 0, span},
                     .p = {v, r, NULL},
                     .out = {out, span ? g_bl_raw : NULL}};
        rpc(&c);
        if (span) {
            if (c.result == 0) {
                bl_check(t, &b, out, g_bl_raw, span);
            }
            __atomic_store_n(&g_bl_busy, 0, __ATOMIC_RELEASE);
        }
        texel_count(t, r, lr, true, 1, t0);
        return;
    }
    uint8_t *d = out;
    for (int y = 0; y < r->height; y++) {
        o2n_memcpy(d + (size_t)y * bytes, src + (size_t)y * row, bytes);
    }
    texel_count(t, r, lr, true, 0, t0);
}

static void nvnTextureFlushTexels(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r)
{
    (void)v;
    (void)r;
    cache_flush(t->pool, t->off, (size_t)t->storage_size);
}

static void nvnTextureInvalidateTexels(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r)
{
    (void)v;
    (void)r;
    cache_flush(t->pool, t->off, (size_t)t->storage_size);
}

static void nvnTextureViewSetDefaults(NvnView *v)
{
    o2n_memset(v, 0, sizeof(*v));
}

static void nvnTextureViewSetLevels(NvnView *v, int base, int n)
{
    v->set |= NVN_VIEW_LEVELS;
    v->base_level = (uint8_t)base;
    v->nlevels = (uint8_t)n;
}

static void nvnTextureViewSetLayers(NvnView *v, int min, int n)
{
    v->set |= NVN_VIEW_LAYERS;
    v->min_layer = (uint16_t)min;
    v->nlayers = (uint16_t)n;
}

static void nvnTextureViewSetFormat(NvnView *v, int f)
{
    v->set |= NVN_VIEW_FORMAT;
    v->format = (uint16_t)f;
}

static void nvnTextureViewSetTarget(NvnView *v, int t)
{
    v->set |= NVN_VIEW_TARGET;
    v->target = (uint8_t)t;
}

static void nvnTextureViewSetSwizzle(NvnView *v, int r, int g, int b, int a)
{
    v->set |= NVN_VIEW_SWIZZLE;
    v->swizzle[0] = (uint8_t)r;
    v->swizzle[1] = (uint8_t)g;
    v->swizzle[2] = (uint8_t)b;
    v->swizzle[3] = (uint8_t)a;
}

static void nvnTextureViewSetDepthStencilMode(NvnView *v, int m)
{
    v->set |= NVN_VIEW_DSMODE;
    v->dsmode = (uint8_t)m;
}

/* --- texture and sampler pools ------------------------------------------------------- */

static uint8_t *desc_slot(const NvnDescPool *dp, int id);

/* The driver-reserved descriptors get the placeholders. */
static void fill_reserved(NvnDescPool *dp, const void *desc)
{
    if (!g_nvn_dummy_ok) {
        return;
    }
    int n = dp->n < NVN_RESERVED_DESCRIPTORS ? dp->n : NVN_RESERVED_DESCRIPTORS;
    for (int i = 0; i < n; i++) {
        uint8_t *d = desc_slot(dp, i);
        if (d) {
            o2n_memcpy(d, desc, 32);
        }
    }
    cache_flush(dp->pool, dp->off, (size_t)n * 32);
}

static bool nvnTexturePoolInitialize(NvnDescPool *tp, const NvnPool *p, int64_t off, int n)
{
    FIRST("nvnTexturePoolInitialize");
    ensure_device();
    tp->pool = p;
    tp->off = off;
    tp->n = n;
    tp->magic = NVN_DPOOL_MAGIC;
    fill_reserved(tp, &g_nvn_dummy_tex);
    return true;
}

static void nvnTexturePoolFinalize(NvnDescPool *tp)
{
    tp->magic = 0;
}

static const NvnPool *nvnTexturePoolGetMemoryPool(const NvnDescPool *tp)
{
    return tp->pool;
}

static int64_t nvnTexturePoolGetMemoryOffset(const NvnDescPool *tp)
{
    return tp->off;
}

static int nvnTexturePoolGetSize(const NvnDescPool *tp)
{
    return tp->n;
}

static uint8_t *desc_slot(const NvnDescPool *dp, int id)
{
    if (!dp || !dp->pool || id < 0 || id >= dp->n) {
        return 0;
    }
    uint64_t off = (uint64_t)dp->off + (uint64_t)id * 32u;
    if (off + 32 > dp->pool->size) {
        return 0;
    }
    return dp->pool->mem + off;
}

NvnRegEntry g_nvn_reg_tex[NVN_REG_TEX_PAGES * NVN_REG_PAGE];
NvnRegEntry g_nvn_reg_img[NVN_REG_IMG_PAGES * NVN_REG_PAGE];
uint16_t g_nvn_reg_tex_dir[NVN_REG_IDS >> NVN_REG_PAGE_BITS];
uint64_t g_nvn_winid[2][NVN_REG_IDS / 64]; /* P3R fork (sf154): nvn_priv.h */
uint16_t g_nvn_reg_img_dir[NVN_REG_IDS >> NVN_REG_PAGE_BITS];
static uint32_t g_reg_tex_pages, g_reg_img_pages;

/* The table entry of a texture or image id (nvn_priv.h), its range's page
   taken on the first registration in it; NULL when the pages ran out. */
static NvnRegEntry *reg_entry(bool image, uint32_t id)
{
    if (id >= NVN_REG_IDS) {
        return NULL;
    }
    uint16_t *d = &(image ? g_nvn_reg_img_dir : g_nvn_reg_tex_dir)[id >> NVN_REG_PAGE_BITS];
    uint32_t pg = __atomic_load_n(d, __ATOMIC_ACQUIRE);
    if (!pg) {
        uint32_t *used = image ? &g_reg_img_pages : &g_reg_tex_pages;
        uint32_t pages = image ? NVN_REG_IMG_PAGES : NVN_REG_TEX_PAGES;
        uint32_t n = __atomic_load_n(used, __ATOMIC_RELAXED) < pages
                         ? __atomic_fetch_add(used, 1, __ATOMIC_RELAXED)
                         : pages;
        if (n >= pages) {
            ONCE("NVN: the %s registration table is full (%u ranges of %u ids); "
                 "registrations at id %u and other new ranges are not named in diagnostics",
                 image ? "image" : "texture", pages, NVN_REG_PAGE, id);
            return NULL;
        }
        uint16_t z = 0;
        pg = n + 1;
        if (!__atomic_compare_exchange_n(d, &z, (uint16_t)pg, false, __ATOMIC_ACQ_REL,
                                         __ATOMIC_ACQUIRE)) {
            pg = z; /* another thread took a page for the range first: that one */
        }
    }
    return &(image ? g_nvn_reg_img : g_nvn_reg_tex)[(pg - 1) * NVN_REG_PAGE +
                                                    (id & (NVN_REG_PAGE - 1))];
}

/* P3R fork: grid-like buffer views (R32UI or R16UI texel buffers of 2048 texels or more: the forward light grid)
   by the id they were registered at, and what a later registration at that id finds there: the grid texture still
   alive (the same texture, not finalized: two views at one id at once), finalized, or its slot given to another
   texture since. The reflection pass read the grid through ids that named small float4 buffers (exp111-exp118). */
#define RW2_CAP 4096u /* a power of two */
typedef struct {
    int32_t id; /* -1: empty */
    uint32_t slot, gen, width, format, present, image;
    uint64_t gpu;
} Rw2;
static Rw2 g_rw2[RW2_CAP];
static uint32_t g_rw2_lock, g_rw2_used, g_rw2_grid_lines, g_rw2_live_lines, g_rw2_dead_lines;
static bool g_rw2_ready;
/* The storage of the last RW2_RANGES grid-like buffers registered (GPU address, bytes, present), and textures
   registered later whose storage overlaps one (the grid's memory given to a texture while the grid lives on). */
#define RW2_RANGES 32u
static struct {
    uint64_t gpu, bytes;
    uint32_t present, slot;
} g_rw2_range[RW2_RANGES];
static uint32_t g_rw2_range_next, g_rw2_overlap_lines;

/* Whether gpu starts a tracked grid UAV buffer range. */
static bool rw2_range_has(uint64_t gpu)
{
    for (uint32_t k = 0; gpu && k < RW2_RANGES; k++) {
        if (g_rw2_range[k].gpu == gpu) {
            return true;
        }
    }
    return false;
}

static Rw2 *rw2_find(int id, bool add)
{
    if (!g_rw2_ready) {
        for (uint32_t k = 0; k < RW2_CAP; k++) {
            g_rw2[k].id = -1;
        }
        g_rw2_ready = true;
    }
    uint32_t h = ((uint32_t)id * 2654435761u) & (RW2_CAP - 1);
    for (uint32_t k = 0; k < RW2_CAP; k++) {
        Rw2 *e = &g_rw2[(h + k) & (RW2_CAP - 1)];
        if (e->id == id) {
            return e;
        }
        if (e->id < 0) {
            if (!add || g_rw2_used >= RW2_CAP * 3 / 4) {
                return NULL;
            }
            o2n_memset(e, 0, sizeof(*e));
            e->id = id;
            g_rw2_used++;
            return e;
        }
    }
    return NULL;
}

static void regwatch(int id, const NvnTex *t, bool image)
{
    const bool grid = t->target == NVN_TARGET_BUFFER && (t->format == 0xb || t->format == 0x8) && t->width >= 2048;
    const uint32_t pn = __atomic_load_n(&g_nvn_presents_seen, __ATOMIC_RELAXED);
    const NvnTexHost *nh = nvn_tex_host(t->slot);
    while (__atomic_exchange_n(&g_rw2_lock, 1, __ATOMIC_ACQUIRE)) {
    }
    Rw2 *e = rw2_find(id, grid);
    if (nh && nh->gpu && nh->bytes && !grid && g_rw2_overlap_lines < 200) {
        for (uint32_t k = 0; k < RW2_RANGES; k++) {
            const uint64_t a = g_rw2_range[k].gpu, b = a + g_rw2_range[k].bytes;
            if (a && nh->gpu < b && nh->gpu + nh->bytes > a) {
                g_rw2_overlap_lines++;
                O2N_INFO("NVN: regwatch2 present %u: tex %u (%s %dx%d, format 0x%x, gpu 0x%lx + 0x%lx) at id %d "
                         "(0x%x)%s overlaps grid buffer tex %u (gpu 0x%lx + 0x%lx, registered at present %u)",
                         pn, t->slot, t->target == NVN_TARGET_BUFFER ? "buffer" : "texture", t->width, t->height,
                         t->format, (unsigned long)nh->gpu, (unsigned long)nh->bytes, id, id,
                         image ? " as an image" : "", g_rw2_range[k].slot, (unsigned long)a,
                         (unsigned long)g_rw2_range[k].bytes, g_rw2_range[k].present);
                break;
            }
        }
    }
    /* A grid UAV buffer registered over the storage of a texture that lives: every live texture checked (a few grid
       registrations a run), the textures registered before the grid included. */
    if (grid && image && nh && nh->gpu && g_rw2_overlap_lines < 200) {
        const uint64_t ga = nh->gpu, gb = nh->gpu + ((uint64_t)t->width * (t->format == 0x8 ? 2u : 4u));
        for (uint32_t sl = 1; sl <= NVN_TEX_BLOCK * NVN_TEX_BLOCKS && g_rw2_overlap_lines < 200; sl++) {
            if ((sl - 1) % NVN_TEX_BLOCK == 0 && !__atomic_load_n(&g_nvn.tex[(sl - 1) / NVN_TEX_BLOCK], __ATOMIC_ACQUIRE)) {
                sl += NVN_TEX_BLOCK - 1;
                continue;
            }
            const NvnTexHost *th = nvn_tex_host(sl);
            if (!th || !th->used || !th->ok || th->fini || th->buffer || !th->gpu || !th->bytes) {
                continue;
            }
            if (th->gpu < gb && th->gpu + th->bytes > ga) {
                g_rw2_overlap_lines++;
                O2N_INFO("NVN: regwatch2 present %u: grid UAV tex %u (gpu 0x%lx + 0x%lx) at id %d registered over live "
                         "tex %u (%ux%u, format 0x%x, target %u, levels %u, gpu 0x%lx + 0x%lx)",
                         pn, t->slot, (unsigned long)ga, (unsigned long)(gb - ga), id, sl, th->width, th->height,
                         th->format, th->target, th->levels, (unsigned long)th->gpu, (unsigned long)th->bytes);
            }
        }
    }
    if (grid && image && nh && nh->gpu) { /* UAVs only: the grid's buffers have one, index buffer views do not */
        uint32_t k = 0;
        while (k < RW2_RANGES && g_rw2_range[k].gpu != nh->gpu) {
            k++;
        }
        if (k == RW2_RANGES) {
            k = g_rw2_range_next++ % RW2_RANGES;
        }
        g_rw2_range[k].gpu = nh->gpu;
        g_rw2_range[k].bytes = nh->bytes ? nh->bytes : (uint64_t)t->width * (t->format == 0x8 ? 2u : 4u);
        g_rw2_range[k].present = pn;
        g_rw2_range[k].slot = t->slot;
    }
    if (e && e->slot) {
        const NvnTexHost *oh = nvn_tex_host(e->slot);
        const bool same_tex = oh && oh->ok && oh->gen == e->gen;
        const bool again = t->slot == e->slot && nh && nh->gen == e->gen;
        if (!again) {
            const bool live = same_tex && !oh->fini;
            uint32_t *lines = live ? &g_rw2_live_lines : &g_rw2_dead_lines;
            if (*lines < (live ? 1500u : 600u)) {
                (*lines)++;
                O2N_INFO("NVN: regwatch2 present %u: id %d (0x%x) held grid tex %u (%u texels, format 0x%x, gpu 0x%lx%s, "
                         "registered at present %u) %s; now tex %u (%s of %d texels, format 0x%x)%s",
                         pn, id, id, e->slot, e->width, e->format, (unsigned long)e->gpu, e->image ? ", an image" : "",
                         e->present,
                         live ? "STILL ALIVE" : same_tex ? "finalized" : "its slot given to another texture since",
                         t->slot, t->target == NVN_TARGET_BUFFER ? "buffer" : "texture", t->width, t->format,
                         image ? " as an image" : "");
            }
        }
        e->slot = 0;
    }
    if (grid && e) {
        /* Logged: views registered as images (UAVs: the light grid's buffers and its culling temporaries), and texture
           views of a buffer such an image named (the grid's SRVs); index buffer views at scene loads are not. */
        bool uav_buf = image;
        for (uint32_t k = 0; !uav_buf && k < RW2_RANGES; k++) {
            uav_buf = nh && g_rw2_range[k].gpu == nh->gpu;
        }
        if (uav_buf && g_rw2_grid_lines < 1500) {
            g_rw2_grid_lines++;
            O2N_INFO("NVN: regwatch2 present %u: grid tex %u (%d texels, format 0x%x, gpu 0x%lx) at id %d (0x%x)%s", pn,
                     t->slot, t->width, t->format, (unsigned long)(nh ? nh->gpu : 0), id, id, image ? " as an image" : "");
        }
        e->slot = t->slot;
        e->gen = nh ? nh->gen : 0;
        e->width = (uint32_t)t->width;
        e->format = t->format;
        e->present = pn;
        e->image = image;
        e->gpu = nh ? nh->gpu : 0;
    }
    __atomic_store_n(&g_rw2_lock, 0, __ATOMIC_RELEASE);
}

uint32_t g_nvn_reg_turned; /* (sf161) registrations that took an id from the other kind */
volatile uint32_t g_o2n_reg_one = 1u; /* (sf161) a test's switch: 0 leaves the other kind's entry, as before sf161 */

/* P3R fork (sf161): empties one table's entry of an id, if it has one. */
static void reg_clear(bool image, uint32_t id)
{
    NvnRegEntry *e = (NvnRegEntry *)nvn_reg_at(image, id);
    if (e && g_o2n_reg_one) {
        __atomic_store_n(&e->slot, 0, __ATOMIC_RELEASE);
        __atomic_fetch_add(&g_nvn_reg_turned, 1, __ATOMIC_RELAXED);
    }
}

static void register_tex(const NvnDescPool *tp, int id, const NvnTex *t, const NvnView *v,
                         bool image)
{
    if (t && t->magic == NVN_TEX_MAGIC) {
        regwatch(id, t, image);
        if (image && t->target == NVN_TARGET_CUBEMAP_ARRAY) {
            cubew_note("registered as an image", t, v, NULL);
        }
    }
    if (t && t->magic == NVN_TEX_MAGIC && t->target == NVN_TARGET_BUFFER && regtrace_on()) {
        O2N_INFO("NVN: regtrace present %u: id %d <- tex %u (buffer of %d texels, format 0x%x)%s",
                 __atomic_load_n(&g_nvn_presents_seen, __ATOMIC_RELAXED), id, t->slot, t->width, t->format,
                 image ? " as an image" : "");
    }
    uint8_t *dst = desc_slot(tp, id);
    if (!dst || !t || t->magic != NVN_TEX_MAGIC) {
        ONCE("NVN: texture registration %d outside its pool, or of an uninitialized texture",
             id);
        return;
    }
    DkImageView view;
    if (!o2n_nvn_view(t->slot, v, &view)) {
        ONCE("NVN: texture %u has no image (format 0x%x); it is registered as a 1x1 white "
             "placeholder",
             t->slot, t->format);
        if (g_nvn_dummy_ok) {
            o2n_memcpy(dst, &g_nvn_dummy_tex, 32);
            cache_flush(tp->pool, tp->off + (int64_t)id * 32, 32);
            /* P3R fork (sf161): the id names the placeholder now, not what was registered there before. */
            reg_clear(true, (uint32_t)id);
            reg_clear(false, (uint32_t)id);
            o2n_nvn_winid_set((uint32_t)id, 0);
        }
        return;
    }
    DkImageDescriptor d;
    dkImageDescriptorInitialize(&d, &view, image, false);
    if (view.format) {
        /* A view in a format of another block size (BC7 written as
           RGBA32_Uint blocks): deko3d keeps the image's texel size
           (o2n_nvn_tic_view_dims; the GPU's behaviour is unverified). */
        const O2nNvnFormat *f = o2n_nvn_format(t->format);
        uint32_t w[8];
        o2n_memcpy(w, &d, sizeof(w));
        if (f && o2n_nvn_tic_view_dims(w, f->image, (uint32_t)view.format)) {
            o2n_memcpy(&d, w, sizeof(w));
            ONCE("NVN: texture %u (format 0x%x) registered as %s in format 0x%x of another block "
                 "size; its size is given in the view's texels",
                 t->slot, t->format, image ? "an image" : "a texture",
                 v && (v->set & NVN_VIEW_FORMAT) ? v->format : 0);
        }
    }
    o2n_memcpy(dst, &d, sizeof(d));
    cache_flush(tp->pool, tp->off + (int64_t)id * 32, 32);
    NvnRegEntry *e = reg_entry(image, (uint32_t)id);
    if (e) {
        if (v) {
            o2n_memcpy(&e->view, v, sizeof(e->view));
        } else {
            o2n_memset(&e->view, 0, sizeof(e->view));
        }
        __atomic_store_n(&e->slot, t->slot, __ATOMIC_RELEASE);
        o2n_nvn_winid_set((uint32_t)id, t->slot); /* P3R fork (sf154) */
    }
    reg_clear(!image, (uint32_t)id); /* P3R fork (sf161): the descriptor of the other kind there is gone (nvn_priv.h) */
    if (t->has_layout) {
        pkg_register(t->slot);
    }
}

static void nvnTexturePoolRegisterTexture(const NvnDescPool *tp, int id, const NvnTex *t,
                                          const NvnView *v)
{
    FIRST("nvnTexturePoolRegisterTexture");
    register_tex(tp, id, t, v, false);
}

volatile uint32_t g_nvn_first_image;

static void nvnTexturePoolRegisterImage(const NvnDescPool *tp, int id, const NvnTex *t,
                                        const NvnView *v)
{
    FIRST("nvnTexturePoolRegisterImage");
    if (!g_nvn_first_image) {
        __atomic_store_n(&g_nvn_first_image, 1, __ATOMIC_RELEASE);
        o2n_nvn_rx_first_image();
    }
    register_tex(tp, id, t, v, true);
}

static bool nvnSamplerPoolInitialize(NvnDescPool *sp, const NvnPool *p, int64_t off, int n)
{
    FIRST("nvnSamplerPoolInitialize");
    ensure_device();
    sp->pool = p;
    sp->off = off;
    sp->n = n;
    sp->magic = NVN_DPOOL_MAGIC;
    fill_reserved(sp, &g_nvn_dummy_samp);
    return true;
}

static void register_params(const NvnDescPool *sp, int id, const NvnSamplerParams *pp)
{
    uint8_t *dst = desc_slot(sp, id);
    if (!dst) {
        ONCE("NVN: sampler registration %d outside its pool", id);
        return;
    }
    DkSamplerDescriptor d;
    NvnCall c = {.op = NC_SAMPLER_DESC, .p = {pp}, .out = {&d}};
    if (rpc(&c) != 0) {
        return;
    }
    o2n_memcpy(dst, &d, sizeof(d));
    cache_flush(sp->pool, sp->off + (int64_t)id * 32, 32);
}

static void nvnSamplerPoolRegisterSampler(const NvnDescPool *sp, int id, const NvnSampler *s)
{
    FIRST("nvnSamplerPoolRegisterSampler");
    register_params(sp, id, &s->p);
}

static void nvnSamplerPoolRegisterSamplerBuilder(const NvnDescPool *sp, int id,
                                                 const NvnSamplerBuilder *b)
{
    FIRST("nvnSamplerPoolRegisterSamplerBuilder");
    register_params(sp, id, &b->p);
}

/* --- samplers ------------------------------------------------------------------------- */

static void nvnSamplerBuilderSetDevice(NvnSamplerBuilder *b, void *d)
{
    b->dev = d;
}

static void nvnSamplerBuilderSetMinMagFilter(NvnSamplerBuilder *b, int mi, int ma)
{
    b->p.min_filter = (uint8_t)mi;
    b->p.mag_filter = (uint8_t)ma;
}

static void nvnSamplerBuilderSetWrapMode(NvnSamplerBuilder *b, int s, int t, int r)
{
    b->p.wrap_s = (uint8_t)s;
    b->p.wrap_t = (uint8_t)t;
    b->p.wrap_r = (uint8_t)r;
}

static void nvnSamplerBuilderSetLodClamp(NvnSamplerBuilder *b, float lo, float hi)
{
    b->p.lod_min = lo;
    b->p.lod_max = hi;
}

static void nvnSamplerBuilderSetLodBias(NvnSamplerBuilder *b, float v)
{
    b->p.lod_bias = v;
}

static void nvnSamplerBuilderSetCompare(NvnSamplerBuilder *b, int m, int f)
{
    b->p.compare_mode = (uint8_t)m;
    b->p.compare_func = (uint8_t)f;
}

static void nvnSamplerBuilderSetBorderColor(NvnSamplerBuilder *b, const float *c)
{
    for (int i = 0; i < 4; i++) {
        b->p.border[i] = c[i];
    }
}

static void nvnSamplerBuilderSetMaxAnisotropy(NvnSamplerBuilder *b, float v)
{
    b->p.aniso = v;
}

static void nvnSamplerBuilderSetReductionFilter(NvnSamplerBuilder *b, int r)
{
    b->p.reduction = (uint8_t)r;
}

static bool nvnSamplerInitialize(NvnSampler *s, const NvnSamplerBuilder *b)
{
    FIRST("nvnSamplerInitialize");
    s->magic = NVN_SAMPLER_MAGIC;
    s->zero = 0;
    o2n_memcpy(&s->p, &b->p, sizeof(s->p));
    return true;
}

static void nvnSamplerFinalize(NvnSampler *s)
{
    s->magic = 0;
}

/* --- programs ---------------------------------------------------------------------------- */

static bool nvnProgramInitialize(NvnProg *p, void *d)
{
    (void)d;
    FIRST("nvnProgramInitialize");
    o2n_memset(p, 0, sizeof(*p));
    p->magic = NVN_PROG_MAGIC;
    return true;
}

static uint32_t take_prog_slot(void)
{
    o2n_spin_lock(&g_nvn.lock);
    for (uint32_t b = 0; b < NVN_PROG_BLOCKS; b++) {
        NvnProgHost *blk = g_nvn.prog[b];
        if (!blk) {
            o2n_spin_unlock(&g_nvn.lock);
            /* A new block of the table: made on the service thread. */
            NvnCall c = {.op = NC_PROG_BLOCK, .a = {b}};
            rpc(&c);
            o2n_spin_lock(&g_nvn.lock);
            blk = g_nvn.prog[b];
            if (!blk) {
                break;
            }
        }
        for (uint32_t i = 0; i < NVN_PROG_BLOCK; i++) {
            if (!blk[i].used) {
                o2n_memset(&blk[i], 0, sizeof(blk[i]));
                blk[i].used = 1;
                o2n_spin_unlock(&g_nvn.lock);
                return b * NVN_PROG_BLOCK + i + 1;
            }
        }
    }
    o2n_spin_unlock(&g_nvn.lock);
    return 0;
}

/* Shader keys by where the code was and its control header. The code of a
   keyed shader may be given back (NC_SHADER_SEEN: the runtime runs its own
   translated shaders), so setting the same shader again must take the key
   from here instead of hashing what is there now. Only shaders that made it
   into this table are reported as seen. */
#define SHADER_CACHE_BITS 16
#define SHADER_CACHE_PROBES 32
typedef struct {
    uint64_t data, head, key;
    uint64_t cpu; /* the code's CPU address if it may be given back, else 0 */
    uint32_t ncode, used;
} ShaderCacheEnt;
static ShaderCacheEnt g_shader_cache[1u << SHADER_CACHE_BITS];
static O2nSpin g_shader_cache_lock = O2N_SPIN_INIT;
static uint32_t g_shader_cache_used, g_shader_cache_full;

void o2n_nvn_shader_cache_stats(uint32_t *used, uint32_t *full)
{
    *used = __atomic_load_n(&g_shader_cache_used, __ATOMIC_RELAXED);
    *full = __atomic_load_n(&g_shader_cache_full, __ATOMIC_RELAXED);
}

static uint64_t fnv1a(const uint8_t *p, size_t n)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; i++) {
        h = (h ^ p[i]) * 0x100000001b3ull;
    }
    return h;
}

/* Looks (data, ncode, head) up; inserts key (and cpu) if insert and it is
   missing. True if found (*key set) or inserted. */
static bool shader_cache(uint64_t data, uint32_t ncode, uint64_t head, uint64_t *key, bool insert,
                         uint64_t cpu)
{
    uint64_t h = (data ^ head ^ ncode) * 0x9e3779b97f4a7c15ull;
    uint32_t mask = (1u << SHADER_CACHE_BITS) - 1, i = (uint32_t)(h >> 40) & mask;
    bool done = false;
    o2n_spin_lock(&g_shader_cache_lock);
    for (uint32_t n = 0; n < SHADER_CACHE_PROBES && !done; n++, i = (i + 1) & mask) {
        ShaderCacheEnt *e = &g_shader_cache[i];
        if (e->used && e->data == data && e->ncode == ncode && e->head == head) {
            if (insert) {
                e->key = *key;
                e->cpu = cpu;
            } else {
                *key = e->key;
            }
            done = true;
        } else if (!e->used) {
            if (insert) {
                e->data = data;
                e->ncode = ncode;
                e->head = head;
                e->key = *key;
                e->cpu = cpu;
                e->used = 1;
                g_shader_cache_used++;
                done = true;
            }
            break;
        }
    }
    if (insert && !done) {
        g_shader_cache_full++;
    }
    o2n_spin_unlock(&g_shader_cache_lock);
    return done;
}

/* The key of code given back at cpu (an entry that kept its CPU address):
   a pool made again over the same memory names it by a new GPU address.
   Scans the table, which happens only then. */
static bool shader_cache_by_cpu(uint64_t cpu, uint32_t ncode, uint64_t head, uint64_t *key)
{
    bool found = false;
    o2n_spin_lock(&g_shader_cache_lock);
    for (uint32_t i = 0; i < (1u << SHADER_CACHE_BITS) && !found; i++) {
        const ShaderCacheEnt *e = &g_shader_cache[i];
        if (e->used && e->cpu == cpu && e->ncode == ncode && e->head == head) {
            *key = e->key;
            found = true;
        }
    }
    o2n_spin_unlock(&g_shader_cache_lock);
    return found;
}

/* The shader key: SHA-256 of the control section's first 0x48 bytes (bytes
   0x30..0x33 as zero) and the code area (its length at control +0x44).
   *c1, *c1n: the CPU address and size of the shader's own constants (the
   c1 segment, code area offsets at control +0x40..+0x44), 0 if none. */
volatile uint32_t g_o2n_seen_post = 1u; /* (sf454) a test's switch: a new shader's name is left in the queue */
static bool shader_key(const NvnShaderData *sd, uint64_t *key, uint64_t *c1, uint32_t *c1n)
{
    *c1 = 0;
    *c1n = 0;
    const uint8_t *ctl = sd->control;
    if (!ctl) {
        return false;
    }
    uint32_t magic, ver, ncode;
    o2n_memcpy(&magic, ctl, 4);
    o2n_memcpy(&ver, ctl + 4, 4);
    o2n_memcpy(&ncode, ctl + 0x44, 4);
    if (magic == 0x98761234u && ver == O2N_STUB_VER) { /* (7.32) its code stayed in the game's files; the table has put the shader's name where a number of the compiler's was */
        uint64_t k;
        o2n_memcpy(key, ctl + 0x28, 8);
        if (!shader_cache(*key, ver, 0, &k, false, 0) && shader_cache(*key, ver, 0, key, true, 0)) {
            o2n_nvn_shader_coming(*key);
        }
        return *key != 0;
    }
    if (magic != 0x98761234u || ver != 0xc9) {
        ONCE("NVN: a shader control section is not NVN2's (magic 0x%x, version 0x%x)", magic,
             ver);
        return false;
    }
    const uint8_t *code = ncode && ncode < (1u << 24) ? o2n_nvn_gpu_to_cpu(sd->data, ncode) : 0;
    if (!code) {
        return false;
    }
    uint32_t c1a;
    o2n_memcpy(&c1a, ctl + 0x40, 4);
    c1a = c1a < ncode ? c1a : ncode;
    if (c1a < ncode) {
        *c1 = (uint64_t)(uintptr_t)(code + c1a);
        *c1n = ncode - c1a;
    }
    uint8_t head[0x48];
    o2n_memcpy(head, ctl, sizeof(head));
    o2n_memset(head + 0x30, 0, 4);
    uint64_t hh = fnv1a(head, sizeof(head));
    if (shader_cache(sd->data, ncode, hh, key, false, 0)) {
        return true;
    }
    uint64_t cpu = (uint64_t)(uintptr_t)code;
    if (o2n_nvn_code_gone(cpu, ncode)) {
        /* Keyed before and given back since (shader_seen), now under another
           GPU address: its entry kept the CPU address. */
        if (shader_cache_by_cpu(cpu, ncode, hh, key)) {
            (void)shader_cache(sd->data, ncode, hh, key, true, cpu);
            return true;
        }
        static uint32_t gone_logged;
        if (__atomic_fetch_add(&gone_logged, 1, __ATOMIC_RELAXED) < 8) {
            O2N_ERR("NVN: shader code at 0x%lx (0x%x bytes) was given back after it was keyed and "
                    "no key is kept for it: this shader is left unkeyed",
                    (unsigned long)cpu, ncode);
        }
        return false;
    }
    O2nSha256 h;
    o2n_sha256_init(&h);
    o2n_sha256_update(&h, head, sizeof(head));
    o2n_sha256_update(&h, code, ncode);
    uint8_t md[32];
    o2n_sha256_final(&h, md);
    uint64_t k = 0;
    for (int i = 0; i < 8; i++) {
        k = k << 8 | md[i];
    }
    *key = k;
    bool may_go = o2n_nvn_may_drop(cpu);
    if (shader_cache(sd->data, ncode, hh, key, true, may_go ? cpu : 0)) {
        /* The service thread keeps the shader's own constants (the code
           pages may be given back after this) and gives back the code if
           its entry kept the CPU address (a[4]). */
        NvnCall c = {.op = NC_SHADER_SEEN,
                     .a = {(uint64_t)(uintptr_t)code, ncode, c1a, k, may_go}};
        o2n_nvn_shader_coming(k); /* (sf454) read by the time it is drawn */
        /* (sf454) Nobody needs the answer. The code stays where it is until its program ends, and that is a call that waits for all that was queued before it (free_prog). */
        if (!g_o2n_seen_post || !post(&c, 0, 0, 4)) {
            rpc(&c);
        }
    }
    return true;
}

/* (Not left in the queue as shader_key's call is: what comes to lie where this program's code was must not come before that call has run.) */
static void free_prog(NvnProg *p)
{
    if (p->slot) {
        NvnCall c = {.op = NC_PROG_FREE, .a = {p->slot, 0}};
        rpc(&c);
        p->slot = 0;
    }
}

/* gpu_tlv_half: the pixel shaders that sample a directional translucency volume (the notes' scan of the whole
   pack, notes/volume/directional_keys.txt, 119 keys, sorted; a few may be false alarms, which only costs the
   saving). None was loaded in 172 runs, but they are probably alive somewhere in the game. */
#define TLV_DIR_N 119u
static const uint64_t k_tlv_dir[TLV_DIR_N] = {
    0x0086b4d1f6311cf5ull, 0x0787297b71d66832ull, 0x07a72387f4d7524full, 0x0830af137d653f88ull,
    0x08496630218dae5dull, 0x09f0577bac601b1cull, 0x0d754d751e06c4b3ull, 0x0ec5ae18972ffb47ull,
    0x128458361b5dc962ull, 0x145f94dd8a78ad98ull, 0x184664ee11409c5full, 0x1b7e13a9c3ac64f9ull,
    0x1d3c7a19c320c139ull, 0x1e88103cb954fd5full, 0x21ab3248092a981cull, 0x240d34f626144403ull,
    0x241a179e51da77f6ull, 0x245eafdca61edd42ull, 0x25775113c15eea6aull, 0x27dd9bd1041117e2ull,
    0x293a28b50815d0d2ull, 0x297c6195c6cd091cull, 0x29cd55ea92217b03ull, 0x2b4875db95b8aee9ull,
    0x2b4de5485d81ca51ull, 0x2cab311b0869e9feull, 0x2fb41d173ce2dfe1ull, 0x3234f5f096ceba7cull,
    0x34f8525a05f17d35ull, 0x393e386e509401aaull, 0x396e6ec6d4672a77ull, 0x3ae53ee2da54a15bull,
    0x3cdd39b2659d4754ull, 0x3d210132093ee7a0ull, 0x43dd35c055a7d744ull, 0x44d84c87a2a8bbd3ull,
    0x46b2ddbedc430380ull, 0x4cb9d7e2e89aa8a9ull, 0x4cfa80c19b93bdfaull, 0x4ee238557604a6d6ull,
    0x534a24d71f0a9b4dull, 0x5460b4148a15a70eull, 0x5759d15edb02ea06ull, 0x58e1164990c10ca6ull,
    0x596ee2de9c7a63a6ull, 0x5a21fa9f10174a21ull, 0x5ad0fa0a38a73313ull, 0x5b34d11f2bf482d2ull,
    0x5ded793fc172c6cbull, 0x6182abaf57f748e9ull, 0x66c4f1f2f8144121ull, 0x70a71054c952e1f1ull,
    0x7698cf0101978d7bull, 0x772ce0e4414a21e6ull, 0x77e22788aad1c45dull, 0x7abd1eb6a7f7d290ull,
    0x7b6d1ba062da060full, 0x7e7ea9183e3d42d4ull, 0x84f68aa700d41843ull, 0x853402ecfc66a832ull,
    0x85efebcc193631deull, 0x860e92d14b082113ull, 0x899ce460dfb76581ull, 0x8a9aa5e8f5eef200ull,
    0x8bf15218dd6036d7ull, 0x8c282d3a8652197eull, 0x8c4ce86909f71a67ull, 0x8da8dcc13fea3543ull,
    0x8f728ac7ae30b5ccull, 0x92a245b577e883d6ull, 0x95e3bb2bd0370b79ull, 0x99f1b3abde89666full,
    0x9b1b25fb670847dbull, 0xa0335b3794516246ull, 0xa3c2bb61cd03f409ull, 0xa499e805f167d316ull,
    0xa6dc136100e01cdfull, 0xa9661de904b58247ull, 0xaf192edb936378e3ull, 0xafe3d8088e4741a1ull,
    0xb0eb8ad0c037b41aull, 0xb480c15acaf3a146ull, 0xb57bd052a949bdc4ull, 0xb72dd3260e1d9e6eull,
    0xb7321edb6fe23138ull, 0xb9e4e1a6abe31eb0ull, 0xbc8dbdecec3182c8ull, 0xbf45cd277cf288fcull,
    0xc43187fbac3358c0ull, 0xc5fb03ebfd830223ull, 0xc8b1f7f66534e7c1ull, 0xc9971e9cf1dc881cull,
    0xcb473f03c1759743ull, 0xce37f090e54aae8bull, 0xce7fc3a6c49a3aa5ull, 0xcfbf115dc9d4f7dcull,
    0xd008654e8ea32a13ull, 0xd23c1037debca46full, 0xd72034b03ee40913ull, 0xd7837e26438dbda9ull,
    0xd7e3b6ebb3cdc22aull, 0xd7e73b27f7e8de88ull, 0xd991c8a0486db7b0ull, 0xdc4a2c9e48eac906ull,
    0xde2e9d7da03d2fc5ull, 0xdef37d17c859eb08ull, 0xdfd7d5ab2a30332dull, 0xe20456d8367aae56ull,
    0xe571c855cecbce4aull, 0xe591379c478f3e45ull, 0xe737307b60c146f7ull, 0xe9eae85e510859cbull,
    0xeba93fcb136c8560ull, 0xec1d9e4313347a76ull, 0xecf49d0a640c3f7full, 0xefa20060f1ef935dull,
    0xf56834886285f002ull, 0xf9249f927d589c57ull, 0xfb4035c5b1f997cbull,
};
/* The first such key a program was made with, and the present then (0: none yet). Read by the replay's tlv_plan
   (nvn_dk.c): the half goes from the next draw on. A program is made before its first draw, but a game that makes
   one at its first draw does so after that frame's volume draws were recorded: tlv_plan's check at blended draws
   stays as the second net. */
uint64_t g_nvn_tlv_dir_key;
uint32_t g_nvn_tlv_dir_at;

static void tlv_dir_note(uint64_t key)
{
    uint32_t lo = 0, hi = TLV_DIR_N;
    while (lo < hi) {
        const uint32_t m = (lo + hi) / 2;
        if (k_tlv_dir[m] < key) {
            lo = m + 1;
        } else {
            hi = m;
        }
    }
    if (lo == TLV_DIR_N || k_tlv_dir[lo] != key) {
        return;
    }
    uint64_t none = 0;
    if (__atomic_compare_exchange_n(&g_nvn_tlv_dir_key, &none, key, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
        __atomic_store_n(&g_nvn_tlv_dir_at, __atomic_load_n(&g_nvn_presents_seen, __ATOMIC_RELAXED),
                         __ATOMIC_RELEASE);
        O2N_INFO("NVN: a program with pixel shader %016lx, which samples a directional translucency volume, was made "
                 "(present %u)", (unsigned long)key, __atomic_load_n(&g_nvn_presents_seen, __ATOMIC_RELAXED));
    }
}

static bool nvnProgramSetShaders(NvnProg *p, int n, const NvnShaderData *sd)
{
    FIRST("nvnProgramSetShaders");
    if (n < 0 || n > NVN_STAGES) {
        O2N_ERR("NVN: nvnProgramSetShaders with %d stages", n);
        return false;
    }
    free_prog(p);
    uint32_t slot = take_prog_slot();
    if (!slot) {
        ONCE("NVN: program table full");
        return false;
    }
    NvnProgHost *h = nvn_prog_host(slot);
    h->n = (uint32_t)n;
    for (int i = 0; i < n; i++) {
        h->keyed[i] = shader_key(&sd[i], &h->key[i], &h->c1[i], &h->c1n[i]);
        if (!h->keyed[i]) {
            /* Its draws are skipped: the first 8 and every power of two
               after, with the code address (a made-up shader code pool
               address names its pool). */
            static uint32_t unkeyed;
            uint32_t k = __atomic_add_fetch(&unkeyed, 1, __ATOMIC_RELAXED);
            if (k <= 8 || (k & (k - 1)) == 0) {
                uint64_t a = sd[i].data;
                bool named = a - NVN_SHADER_POOL_LO < NVN_SHADER_POOL_HI - NVN_SHADER_POOL_LO;
                O2N_ERR("NVN: shader %d of program %u could not be keyed (%u so far): code "
                        "address 0x%lx (%s %lu), control %s; its draws are skipped",
                        i, slot, k, (unsigned long)a,
                        named ? "made up, shader code pool" : "not made up; pools in use",
                        named ? (unsigned long)((a - (1ull << 40)) >> 32)
                              : (unsigned long)nvn_pools_top(),
                        sd[i].control ? "given" : "missing");
            }
        }
    }
    for (int i = 0; i < n; i++) {
        if (h->keyed[i]) {
            tlv_dir_note(h->key[i]); /* P3R fork: gpu_tlv_half */
        }
    }
    __atomic_add_fetch(&g_nvn.programs, 1, __ATOMIC_RELAXED);
    p->magic = NVN_PROG_MAGIC;
    p->slot = slot;
    p->nstage = (uint32_t)n;
    if (g_nvn.programs <= 4) {
        O2N_INFO("NVN: program %u: %d stage(s), first key %016lx", slot, n,
                 n && h->keyed[0] ? (unsigned long)h->key[0] : 0ul);
    }
    return true;
}

static void nvnProgramFinalize(NvnProg *p)
{
    free_prog(p);
    p->magic = 0;
}

/* --- windows ------------------------------------------------------------------------------ */

static void nvnWindowBuilderSetDefaults(NvnWinBuilder *b)
{
    FIRST("nvnWindowBuilderSetDefaults");
    void *dev = b->dev; /* games set the device before the defaults */
    o2n_memset(b, 0, sizeof(*b));
    b->dev = dev;
    b->interval = 1;
}

static void nvnWindowBuilderSetDevice(NvnWinBuilder *b, void *d)
{
    b->dev = d;
}

static void nvnWindowBuilderSetNativeWindow(NvnWinBuilder *b, void *w)
{
    b->native = w;
}

static void nvnWindowBuilderSetPresentInterval(NvnWinBuilder *b, int v)
{
    b->interval = v;
}

static void nvnWindowBuilderSetTextures(NvnWinBuilder *b, int n, const NvnTex *const *t)
{
    if (n > NVN_WINDOW_TEXTURES) {
        O2N_ERR("NVN: a window of %d textures; the first %d are used", n, NVN_WINDOW_TEXTURES);
        n = NVN_WINDOW_TEXTURES;
    }
    b->ntex = n;
    for (int i = 0; i < n; i++) {
        b->tex[i] = t[i];
    }
}

static bool nvnWindowInitialize(NvnWin *w, const NvnWinBuilder *b)
{
    FIRST("nvnWindowInitialize");
    o2n_memset(w, 0, sizeof(*w));
    ensure_device();
    uint32_t slot = take_slot(&g_nvn.wins[0].used, sizeof(NvnWinHost), NVN_MAX_WINDOWS);
    if (!slot) {
        O2N_ERR("NVN: more than %u windows", NVN_MAX_WINDOWS);
        return false;
    }
    NvnWinHost *h = &g_nvn.wins[slot - 1];
    h->ntex = b->ntex;
    h->next = 0;
    h->interval = b->interval;
    for (int i = 0; i < b->ntex; i++) {
        h->tex[i] = b->tex[i] && b->tex[i]->magic == NVN_TEX_MAGIC ? b->tex[i]->slot : 0;
    }
    NvnCall c = {.op = NC_WIN_INIT, .a = {slot}, .p = {b->native}};
    if (rpc(&c) != 0) {
        h->used = 0;
        return false;
    }
    w->magic = NVN_WIN_MAGIC;
    w->slot = slot;
    w->ntex = b->ntex;
    w->interval = b->interval;
    w->native = b->native;
    w->nactive = b->nactive > 0 && b->nactive <= b->ntex ? b->nactive : b->ntex;
    return true;
}

static void nvnWindowFinalize(NvnWin *w)
{
    FIRST("nvnWindowFinalize");
    if (w->magic != NVN_WIN_MAGIC) {
        return;
    }
    NvnCall c = {.op = NC_WIN_FINI, .a = {w->slot}};
    rpc(&c);
    w->magic = 0;
}

/* The game's window textures are free at once: the replay copies a presented
   texture to the swapchain in queue order, before later commands can write
   it. The sync is marked signalled. */
static int nvnWindowAcquireTexture(NvnWin *w, NvnSync *s, int *idx)
{
    if (w->magic != NVN_WIN_MAGIC || !idx) {
        return NVN_WINDOW_ACQUIRE_ERROR;
    }
    NvnWinHost *h = &g_nvn.wins[w->slot - 1];
    /* The first nactive textures rotate (nvnWindowSetNumActiveTextures). */
    int n = w->nactive > 0 && w->nactive < h->ntex ? w->nactive : h->ntex;
    int i = h->next < n ? h->next : 0;
    h->next = n ? (i + 1) % n : 0;
    *idx = i;
    uint32_t ss = sync_slot(s);
    ft_ev(FT_ACQUIRE, ss, 0);
    if (ss) {
        __atomic_store_n(&g_nvn.syncs[ss - 1].state, 2, __ATOMIC_RELEASE);
    }
    return NVN_WINDOW_ACQUIRE_SUCCESS;
}

static int nvnWindowGetPresentInterval(const NvnWin *w)
{
    return w->interval;
}

static void nvnWindowSetPresentInterval(NvnWin *w, int v)
{
    w->interval = v;
    if (w->magic == NVN_WIN_MAGIC) {
        g_nvn.wins[w->slot - 1].interval = v;
    }
}

static void nvnWindowSetCrop(NvnWin *w, int x, int y, int ww, int hh)
{
    w->crop[0] = x;
    w->crop[1] = y;
    w->crop[2] = ww;
    w->crop[3] = hh;
    if (w->magic == NVN_WIN_MAGIC) {
        NvnWinHost *h = &g_nvn.wins[w->slot - 1];
        h->crop[0] = x;
        h->crop[1] = y;
        h->crop[2] = ww;
        h->crop[3] = hh;
    }
}

/* --- the present gate (o2n/pgate.h) ----------------------------------------
 *
 * The game's present_gate instruction runs once at each frame's start on the
 * thread that presents (one title's frame begin). o2n_nvn_present_gate picks
 * whether that frame is shown, from k (frames per shown frame), which the
 * service thread sets from the shown frames' timing (nvn_dk.c). Submits that
 * thread makes during a frame that is not shown carry NVN_SUBMIT_UNSHOWN:
 * their replay leaves out the drawing (nvn_dk.c unshown_drops). */
uint32_t g_pg_k = 1;          /* frames per shown frame (service thread writes) */
uint32_t g_pg_kmax = O2N_PGATE_KMAX; /* the most the game's skip mode takes (boot) */
static bool g_pg_on;          /* game.ini has a present gate (boot) */
static uint32_t g_pg_seen;    /* a gated frame began since the last present */
static uint64_t g_pg_thread;  /* the gate's thread (its TLS pointer); 0: no frame yet */
static uint32_t g_pg_skip;    /* the gate's thread is in a frame that is not shown */
static uint32_t g_pg_group;   /* frames the next present ends */
static uint64_t g_pg_show_t0; /* the gate's thread's CPU ticks when its shown frame began; 0: none */
static O2nPgateFrames g_pg_frames; /* the gate's thread */
uint64_t g_pg_keep[O2N_PGATE_KEEP_MAX]; /* present_gate_keep (boot) */
uint32_t g_pg_nkeep;

static uint64_t tls_self(void)
{
    uint64_t t;
    __asm__ volatile("mrs %0, tpidrro_el0" : "=r"(t));
    return t;
}

void o2n_nvn_pgate_setup(uint32_t fps_limit, uint32_t k_max, const uint64_t *keep, uint32_t n)
{
    g_pg_on = true;
    g_pg_nkeep = n < O2N_PGATE_KEEP_MAX ? n : O2N_PGATE_KEEP_MAX;
    for (uint32_t i = 0; i < g_pg_nkeep; i++) {
        g_pg_keep[i] = keep[i];
    }
    g_pg_kmax = o2n_pgate_k_max(k_max);
    __atomic_store_n(&g_pg_k, o2n_pgate_k_min(fps_limit, g_pg_kmax), __ATOMIC_RELEASE);
}

bool nvn_pgate_on(void)
{
    return g_pg_on;
}

void nvn_pgate_cycle(uint64_t *waited, uint64_t *forced)
{
    *waited = __atomic_load_n(&g_pg_frames.waited, __ATOMIC_RELAXED);
    *forced = __atomic_load_n(&g_pg_frames.forced, __ATOMIC_RELAXED);
}

uint32_t nvn_pgate_group(void)
{
    /* Taken once: a present with no gated frame since the last one (a
       loading screen, a menu that does not run the gate) ends no group. */
    return g_pg_on ? __atomic_exchange_n(&g_pg_group, 0u, __ATOMIC_ACQ_REL) : 0;
}

static bool steps_shows_next(void);

void o2n_nvn_present_gate(uint64_t *reg)
{
    uint64_t me = tls_self();
    uint64_t was = __atomic_load_n(&g_pg_thread, __ATOMIC_ACQUIRE);
    if (was != me) {
        __atomic_store_n(&g_pg_thread, me, __ATOMIC_RELEASE);
        static uint32_t lines;
        if (lines++ < 4) {
            O2N_INFO("NVN: present gate: frame %lu begins on %s thread (k %u)",
                     (unsigned long)g_pg_frames.frames + 1, was ? "another" : "its",
                     __atomic_load_n(&g_pg_k, __ATOMIC_RELAXED));
        }
    }
    /* The register holds the game's own choice (o2n/pgate.h). */
    bool show;
    const bool steps = steps_shows_next();
    if (steps) {
        /* The frame before took several steps (frame steps). Such frames are
           all shown, so this one is, whatever k, and it ends no group: it is
           the next frame of several steps, or (the game left its play) a
           shown frame of one step, which the fps limit's wait paces. */
        o2n_pgate_restart(&g_pg_frames);
        show = true;
    } else {
        __atomic_store_n(&g_pg_seen, 1u, __ATOMIC_RELEASE);
        show = o2n_pgate_frame(&g_pg_frames, __atomic_load_n(&g_pg_k, __ATOMIC_ACQUIRE),
                               (*reg & 0xFFu) != 0);
        if (show) {
            __atomic_store_n(&g_pg_group, g_pg_frames.last_group, __ATOMIC_RELEASE);
        }
    }
    *reg = (*reg & ~0xFFull) | (show ? 1u : 0u);
    if (show) {
        /* The shown frame's own CPU time runs from here to its present
           (gfx.h present_show_cpu). */
        uint64_t t = 0;
        g_pg_show_t0 = R_SUCCEEDED(svcGetInfo(&t, InfoType_ThreadTickCount, CUR_THREAD_HANDLE,
                                              UINT64_MAX))
                           ? t
                           : 0;
    }
    __atomic_store_n(&g_pg_skip, show ? 0u : 1u, __ATOMIC_RELEASE);
    ft_gate(show, steps);
}

/* --- frame steps (o2n/pgate.h) -----------------------------------------------
 *
 * The game's frame_steps instruction runs once at the start of each frame in
 * which the profile's code runs the game's step several times, on the
 * thread that presents. o2n_nvn_frame_steps gives the steps, from the time
 * since the frame before began. The present that ends such a frame is held
 * for the refreshes fps_limit asks for and gets no fps_limit sleep
 * (nvnQueuePresentTexture).
 *
 * Beside a present gate (one title: the gate in its menus, steps in a
 * match), the gate shows the frame that begins after a frame of several
 * steps (o2n_nvn_present_gate), so every such frame is shown. A frame the
 * gate began as not shown stays the gate's: its submits so far were left
 * out, so the game must not show it. The hook gives 0 for it, the profile's
 * code runs one step, and the gate is asked again.
 *
 * The time counts only from one such frame to the next: after a frame the
 * profile's code called one of one step (O2N_STEPS_ASK_ONE), or when the
 * game presented more than once since the hook's last hit, frames of
 * another kind lay between (the gate's, a menu's), each with its own step,
 * and the frame starts again at the least. */
static bool g_fs_on;        /* game.ini has a frame_steps line (boot) */
static O2nSteps g_fs;       /* the hook's thread; the frame pacing report reads its counts */
static uint64_t g_fs_last;  /* the system tick at the last such frame's start; 0: none yet */
static uint32_t g_fs_frame; /* the steps of the frame the next present ends; 0: not such a frame */
static uint32_t g_fs_cur;   /* the steps of the frame in progress; 0: not such a frame */
static uint32_t g_fs_next;  /* the present gate shows the frame that begins next */
static uint32_t g_fs_presents; /* presents since the hook's last hit */

/* Frames of one step by where the profile's code says they come from (the
   low half of O2N_STEPS_ASK_ONE; Mario Tennis: the frame tick's caller, an
   offset in nro0; 0: not said), and frames that could take several steps
   but the gate began as not shown. The hook's thread adds; the frame pacing
   report takes the counts. A place first seen when every slot is taken
   counts as other. */
#define FS_WHERE 16u
static uint32_t g_fs_where[FS_WHERE], g_fs_where_n[FS_WHERE];
static uint32_t g_fs_where_none, g_fs_where_other, g_fs_skipped;

static void steps_where_note(uint32_t where)
{
    if (!where) {
        __atomic_fetch_add(&g_fs_where_none, 1u, __ATOMIC_RELAXED);
        return;
    }
    for (uint32_t i = 0; i < FS_WHERE; i++) {
        uint32_t w = __atomic_load_n(&g_fs_where[i], __ATOMIC_ACQUIRE);
        if (!w) { /* only this thread fills a slot */
            __atomic_store_n(&g_fs_where[i], where, __ATOMIC_RELEASE);
            w = where;
        }
        if (w == where) {
            __atomic_fetch_add(&g_fs_where_n[i], 1u, __ATOMIC_RELAXED);
            return;
        }
    }
    __atomic_fetch_add(&g_fs_where_other, 1u, __ATOMIC_RELAXED);
}

uint32_t nvn_steps_where_take(uint32_t *where, uint32_t *n, uint32_t max, uint32_t *none,
                              uint32_t *other, uint32_t *skipped)
{
    uint32_t got = 0;
    for (uint32_t i = 0; i < FS_WHERE; i++) {
        uint32_t w = __atomic_load_n(&g_fs_where[i], __ATOMIC_ACQUIRE);
        uint32_t c = w ? __atomic_exchange_n(&g_fs_where_n[i], 0u, __ATOMIC_RELAXED) : 0;
        if (c && got < max) {
            where[got] = w;
            n[got++] = c;
        }
    }
    *none = __atomic_exchange_n(&g_fs_where_none, 0u, __ATOMIC_RELAXED);
    *other = __atomic_exchange_n(&g_fs_where_other, 0u, __ATOMIC_RELAXED);
    *skipped = __atomic_exchange_n(&g_fs_skipped, 0u, __ATOMIC_RELAXED);
    return got;
}

/* The present gate's side: true once after each frame of several steps. */
static bool steps_shows_next(void)
{
    return g_fs_on && __atomic_exchange_n(&g_fs_next, 0u, __ATOMIC_ACQ_REL) != 0;
}

void o2n_nvn_frame_steps_setup(uint32_t fps_limit, uint32_t k_max)
{
    o2n_steps_init(&g_fs, fps_limit, k_max);
    g_fs_on = true;
}

void o2n_nvn_frame_steps(uint64_t *reg)
{
    const uint64_t ask = *reg >> 32;
    if (ask == O2N_STEPS_ASK_NOW) { /* any thread */
        *reg = __atomic_load_n(&g_fs_cur, __ATOMIC_ACQUIRE);
        return;
    }
    if (!g_fs_on) {
        *reg = 1;
        return;
    }
    uint32_t presents = __atomic_exchange_n(&g_fs_presents, 0u, __ATOMIC_ACQ_REL);
    if (ask == O2N_STEPS_ASK_ONE || __atomic_load_n(&g_pg_skip, __ATOMIC_ACQUIRE)) {
        if (ask == O2N_STEPS_ASK_ONE) {
            steps_where_note((uint32_t)*reg);
        } else {
            __atomic_fetch_add(&g_fs_skipped, 1u, __ATOMIC_RELAXED);
        }
        *reg = 0;
        __atomic_store_n(&g_fs_cur, 0u, __ATOMIC_RELEASE);
        g_fs_last = 0; /* the next frame of several steps starts at the least */
        return;
    }
    uint64_t now = armGetSystemTick();
    uint64_t took_us = 0;
    if (g_fs_last && presents <= 1) {
        took_us = armTicksToNs(now - g_fs_last) / 1000u;
        took_us = took_us ? took_us : 1; /* 0 means the first frame */
    }
    g_fs_last = now ? now : 1;
    uint32_t k = o2n_steps_next(&g_fs, took_us);
    ft_ev(FT_STEPS, k, took_us < UINT32_MAX ? (uint32_t)took_us : UINT32_MAX);
    *reg = k;
    __atomic_store_n(&g_fs_frame, k, __ATOMIC_RELEASE);
    __atomic_store_n(&g_fs_cur, k, __ATOMIC_RELEASE);
    __atomic_store_n(&g_fs_next, 1u, __ATOMIC_RELEASE);
    /* Held by the present interval: no fps_limit sleep (present_limit). */
    __atomic_store_n(&g_pg_seen, 1u, __ATOMIC_RELEASE);
}

bool nvn_steps_on(void)
{
    return g_fs_on;
}

void nvn_steps_counts(uint64_t by_k[O2N_PGATE_KMAX + 1], uint64_t *gaps, uint32_t *k_min,
                      uint32_t *k_max)
{
    for (uint32_t i = 0; i <= O2N_PGATE_KMAX; i++) {
        by_k[i] = __atomic_load_n(&g_fs.by_k[i], __ATOMIC_RELAXED);
    }
    *gaps = __atomic_load_n(&g_fs.gaps, __ATOMIC_RELAXED);
    *k_min = g_fs.k_min;
    *k_max = g_fs.k_max;
}

/* The steps of the frame this present ends (0: not a frame of several
   steps). Taken once, as the gate's group is. */
static uint32_t steps_take(void)
{
    return g_fs_on ? __atomic_exchange_n(&g_fs_frame, 0u, __ATOMIC_ACQ_REL) : 0;
}

/* --- the scene GPU time (game.ini scene_gpu_time) ----------------------------
 *
 * The game's dynamic-resolution controller reads a frame's GPU time from a
 * register; with dynamic resolution the hook gives it the runtime's own
 * figure, which the service thread sets for each shown frame it timed
 * (nvn_dk.c sgt_note): with the present gate the game's timestamps of a
 * frame that is not shown hold only its copies and compute, and the
 * controller would see a heavy and a light frame by turns.
 *
 * The figure comes some presents late (the frame pacing reads a frame's
 * timestamps FP_LAG presents on). A controller that acts after a few frames
 * over its budget would act again on the same old frames, down to its floor.
 * With the line's hold, the hook keeps the controller's count as the line
 * describes it (over: one down, from 0 at most; under: one up; else 0) and,
 * when the count says the controller acts, gives the hold figure (inside the
 * controller's dead band) until the frames presented after that are timed.
 * A hold for under-budget frames waits for the first one for over-budget
 * frames: until the controller has made the scene smaller, it has nothing to
 * grow back to, and what it does at full size with spare time is its own.
 * One thread runs the controller (the game's frame thread). */
#define SGT_REFRESH_NS 16666667ull
uint64_t g_sgt_ns;    /* the figure (service thread writes; 0: none yet) */
uint64_t g_sgt_of;    /* the present it timed (service thread) */
uint64_t g_sgt_now;   /* presents so far: the next present's number (service thread) */
uint32_t g_sgt_fps;   /* the fps limit aimed for (boot; 0: off) */
uint32_t g_sgt_aim = 100; /* scene_aim (boot) */
uint64_t g_sgt_reads, g_sgt_holds[2]; /* hook hits that got a figure; holds (over, under) */
static uint64_t g_sgt_over, g_sgt_under, g_sgt_hold; /* boot: figures in ns, 0: no hold */
static uint32_t g_sgt_over_n, g_sgt_under_n;         /* boot */
static uint64_t g_sgt_hold_to;                       /* frame thread */
static O2nSgtCount g_sgt_count;                      /* frame thread */

void o2n_nvn_scene_gpu_time_setup(uint32_t fps_limit, uint32_t aim, const O2nSceneGpuHold *hold)
{
    g_sgt_aim = aim >= 50 && aim <= 100 ? aim : 100;
    if (hold && hold->over_n && hold->under_n) {
        g_sgt_over = SGT_REFRESH_NS * hold->over / 1000u;
        g_sgt_under = SGT_REFRESH_NS * hold->under / 1000u;
        g_sgt_hold = SGT_REFRESH_NS * hold->hold / 1000u;
        g_sgt_over_n = hold->over_n;
        g_sgt_under_n = hold->under_n;
    }
    __atomic_store_n(&g_sgt_fps, fps_limit, __ATOMIC_RELEASE);
}

void o2n_nvn_scene_gpu_time(uint64_t *reg)
{
    if (!__atomic_load_n(&g_sgt_fps, __ATOMIC_ACQUIRE)) {
        return;
    }
    uint64_t of = __atomic_load_n(&g_sgt_of, __ATOMIC_ACQUIRE);
    uint64_t ns = __atomic_load_n(&g_sgt_ns, __ATOMIC_ACQUIRE);
    if (!ns) {
        return;
    }
    __atomic_add_fetch(&g_sgt_reads, 1, __ATOMIC_RELAXED);
    if (!g_sgt_hold) {
        *reg = ns;
        return;
    }
    if (of < g_sgt_hold_to) {
        ns = g_sgt_hold;
    }
    *reg = ns;
    int side = o2n_sgt_step(&g_sgt_count, ns, g_sgt_over, g_sgt_under, g_sgt_over_n,
                            g_sgt_under_n);
    if (side < 0) {
        return;
    }
    /* Until a frame presented after the next present is timed: the frame
       now being made may still have the old size. */
    g_sgt_hold_to = __atomic_load_n(&g_sgt_now, __ATOMIC_ACQUIRE) + 1;
    __atomic_add_fetch(&g_sgt_holds[side], 1, __ATOMIC_RELAXED);
}

/* --- the live scene size (game.ini scene_size live.lo/live.hi) ---------------
 *
 * For a game without a resolution controller of its own, the runtime picks
 * the scene size (o2n/livesize.h) and the profile's code reads it from
 * g_live_word: the width in its low 32 bits, the height in the high, one
 * aligned 64-bit word, so a read never sees half of a change. It starts at
 * the render size; with dynamic resolution the presenting game thread moves
 * it at each present from the scene GPU time figure, which the service
 * thread sets for each shown frame it timed (nvn_dk.c sgt_note). A change
 * made at a present is for the frames made after it: the present of the
 * first of them comes after those posted and not yet run (at most
 * NVN_POST_PRESENTS_AHEAD) and this one, and figures of earlier presents
 * are of the old size. */
uint64_t g_live_word __attribute__((aligned(8)));
uint32_t g_live_on; /* dynamic: the controller moves the size (boot) */
uint64_t g_live_moves[2]; /* steps down and up so far */
static O2nLiveSize g_live;

uint64_t o2n_nvn_live_addr(void)
{
    return (uint64_t)(uintptr_t)&g_live_word;
}

void o2n_nvn_live_setup(uint32_t rw, uint32_t rh, uint32_t fw, uint32_t fh, uint32_t sw,
                        uint32_t sh, bool dynamic)
{
    o2n_live_init(&g_live, rw, rh, dynamic ? fw : rw, dynamic ? fh : rh, sw, sh);
    __atomic_store_n(&g_live_word, o2n_live_size(&g_live), __ATOMIC_RELEASE);
    __atomic_store_n(&g_live_on, g_live.steps ? 1u : 0u, __ATOMIC_RELEASE);
}

/* The presenting game thread, at each present. */
static void live_step(void)
{
    if (!__atomic_load_n(&g_live_on, __ATOMIC_ACQUIRE)) {
        return;
    }
    uint64_t of = __atomic_load_n(&g_sgt_of, __ATOMIC_ACQUIRE);
    uint64_t ns = __atomic_load_n(&g_sgt_ns, __ATOMIC_ACQUIRE);
    uint64_t now = __atomic_load_n(&g_sgt_now, __ATOMIC_ACQUIRE);
    uint32_t at = g_live.at;
    if (!o2n_live_note(&g_live, ns, SGT_REFRESH_NS, of, now + NVN_POST_PRESENTS_AHEAD + 2u)) {
        return;
    }
    uint64_t sz = o2n_live_size(&g_live);
    __atomic_store_n(&g_live_word, sz, __ATOMIC_RELEASE);
    bool down = g_live.at > at;
    uint64_t n = __atomic_add_fetch(&g_live_moves[down ? 0 : 1], 1, __ATOMIC_RELAXED);
    if (n <= 8 || (n & (n - 1)) == 0) {
        O2N_INFO("NVN: live scene size: %ux%u (step %s %u: a frame read as %lu.%lu ms of a "
                 "60 Hz refresh)",
                 (unsigned)(sz & 0xFFFFFFFFu), (unsigned)(sz >> 32), down ? "down" : "up",
                 (unsigned)n, (unsigned long)(ns / 1000000), (unsigned long)(ns / 100000 % 10));
    }
}

/* The flags of a submit from this thread now. */
static uint64_t pgate_submit_flags(void)
{
    if (!g_pg_on || !__atomic_load_n(&g_pg_skip, __ATOMIC_ACQUIRE) ||
        tls_self() != __atomic_load_n(&g_pg_thread, __ATOMIC_ACQUIRE)) {
        return 0;
    }
    return NVN_SUBMIT_UNSHOWN;
}

/* The frame this thread is in, for gpu_sync_ahead: 1 the present gate's
   thread in a frame that is shown (or before its first gated frame), 2 in
   one that is not shown, 0 another thread or no gate. */
static uint32_t pgate_frame(void)
{
    if (!g_pg_on || tls_self() != __atomic_load_n(&g_pg_thread, __ATOMIC_ACQUIRE)) {
        return 0;
    }
    return __atomic_load_n(&g_pg_skip, __ATOMIC_ACQUIRE) ? 2 : 1;
}

/* --- frame trace (diagnostics) -----------------------------------------------------
 *
 * With diagnostics on: the game's queue and sync calls in order, with
 * their times, over three pairs of the present gate's frames, logged
 * FT_ROUNDS times in a run, and over six frames of several steps
 * (frame_steps), FT_SROUNDS times. It shows where the game's sync waits
 * sit between its fences, its recordings and its submits, so what a wait
 * protects (gpu_sync_ahead answers some early). Recordings begun and
 * ended and mapped ranges flushed are counted between those calls. The
 * service thread adds when its replay of each submit ended and when each
 * present's swapchain image came, with how long each took: a present
 * that waits for an image holds back the submits queued behind it. */
typedef struct {
    uint64_t tick, tls;
    uint64_t first, last;       /* the counted calls before it: their first and last tick */
    uint32_t cnt[FT_COUNTED][2]; /* by kind: other threads, the gate's thread */
    uint32_t a, b, kind;
    uint64_t tiw; /* P3R fork: the texture inits' wait counted before it, in ticks */
} FtEv;
#define FT_EVENTS 512u
#define FT_ROUNDS 4u
#define FT_SROUNDS 2u
#define FT_GATES 7u /* the gate calls of a round: three pairs of frames and the next */
/* The gate's frames a round begins after; the frames of several steps a
   round of theirs begins after. */
static const uint32_t k_ft_at[FT_ROUNDS] = {3000, 5000, 8000, 12000};
static const uint32_t k_ft_steps_at[FT_SROUNDS] = {1500, 4000};
static FtEv g_ft_ev[FT_EVENTS];
static uint32_t g_ft_n, g_ft_on, g_ft_round, g_ft_gates;
static uint32_t g_ft_sround, g_ft_steps; /* rounds of frames of several steps; such frames */
static bool g_ft_kind_steps;             /* the round in progress is of such frames */
static uint32_t g_ft_cnt[FT_COUNTED][2];
static uint64_t g_ft_first, g_ft_last;

static void ft_count(uint32_t kind)
{
    if (!__atomic_load_n(&g_ft_on, __ATOMIC_ACQUIRE)) {
        return;
    }
    uint64_t t = armGetSystemTick();
    uint64_t none = 0;
    __atomic_compare_exchange_n(&g_ft_first, &none, t, false, __ATOMIC_ACQ_REL,
                                __ATOMIC_ACQUIRE);
    __atomic_store_n(&g_ft_last, t, __ATOMIC_RELEASE);
    bool gate = tls_self() == __atomic_load_n(&g_pg_thread, __ATOMIC_ACQUIRE);
    __atomic_add_fetch(&g_ft_cnt[kind][gate], 1, __ATOMIC_RELAXED);
}

static void ft_ev(uint32_t kind, uint32_t a, uint32_t b)
{
    if (!__atomic_load_n(&g_ft_on, __ATOMIC_ACQUIRE)) {
        return;
    }
    uint32_t i = __atomic_fetch_add(&g_ft_n, 1, __ATOMIC_ACQ_REL);
    if (i >= FT_EVENTS) {
        return;
    }
    FtEv *e = &g_ft_ev[i];
    e->tick = armGetSystemTick();
    e->tls = tls_self();
    e->first = __atomic_exchange_n(&g_ft_first, 0, __ATOMIC_ACQ_REL);
    e->last = __atomic_load_n(&g_ft_last, __ATOMIC_ACQUIRE);
    for (uint32_t k = 0; k < FT_COUNTED; k++) {
        e->cnt[k][0] = __atomic_exchange_n(&g_ft_cnt[k][0], 0, __ATOMIC_ACQ_REL);
        e->cnt[k][1] = __atomic_exchange_n(&g_ft_cnt[k][1], 0, __ATOMIC_ACQ_REL);
    }
    e->tiw = __atomic_exchange_n(&g_ft_tiw, 0, __ATOMIC_ACQ_REL);
    e->a = a;
    e->b = b;
    e->kind = kind;
}

static void ft_print(void)
{
    uint32_t n = g_ft_n < FT_EVENTS ? g_ft_n : FT_EVENTS;
    if (!n) {
        return;
    }
    uint64_t gate = __atomic_load_n(&g_pg_thread, __ATOMIC_ACQUIRE);
    uint64_t t0 = g_ft_ev[0].tick;
    O2N_INFO("frame trace %u: %u calls from %s %u on%s (times from its start; "
             "calls of other threads are marked)",
             g_ft_round + g_ft_sround + 1, n,
             g_ft_kind_present ? "present" : g_ft_kind_steps ? "the frame of several steps" : "the gate's frame",
             g_ft_ev[0].b,
             n == FT_EVENTS ? "; the table was full" : "");
/* (A call counted on another thread can come just before the first one.) */
#define FT_US(t) ((unsigned long)((t) > t0 ? armTicksToNs((t) - t0) / 1000u : 0))
#define FT_MS(t) FT_US(t) / 1000u, FT_US(t) % 1000u
    static const char *const k_res[4] = {"already signalled", "signalled", "timed out",
                                         "failed"};
    for (uint32_t i = 0; i < n; i++) {
        const FtEv *e = &g_ft_ev[i];
        const uint32_t (*c)[2] = e->cnt;
        if (c[0][0] | c[0][1] | c[1][0] | c[1][1] | c[2][0] | c[2][1] | c[FT_TEXINIT][0] | c[FT_TEXINIT][1]) {
            O2N_INFO_LONG("frame trace:   +%lu.%03lu to +%lu.%03lu ms: recordings begun %u (%u on the "
                          "gate's thread), ended %u (%u); mapped ranges flushed %u (%u); texture inits %u (%u), "
                          "waited %lu.%03lu ms",
                          FT_MS(e->first ? e->first : e->last), FT_MS(e->last),
                          c[FT_REC_BEGIN][0] + c[FT_REC_BEGIN][1], c[FT_REC_BEGIN][1],
                          c[FT_REC_END][0] + c[FT_REC_END][1], c[FT_REC_END][1],
                          c[FT_FLUSH][0] + c[FT_FLUSH][1], c[FT_FLUSH][1],
                          c[FT_TEXINIT][0] + c[FT_TEXINIT][1], c[FT_TEXINIT][1],
                          (unsigned long)(armTicksToNs(e->tiw) / 1000000u),
                          (unsigned long)(armTicksToNs(e->tiw) / 1000u % 1000u));
        }
        const char *who = e->tls == gate ? "" : " (another thread)";
        switch (e->kind) {
        case FT_GATE:
            if (g_ft_kind_steps) {
                O2N_INFO("frame trace: +%lu.%03lu ms gate: frame %u of several steps begins%s",
                         FT_MS(e->tick), e->b, who);
            } else {
                O2N_INFO("frame trace: +%lu.%03lu ms gate: frame %u %s%s", FT_MS(e->tick), e->b,
                         e->a ? "is shown" : "is not shown", who);
            }
            break;
        case FT_STEPS:
            O2N_INFO("frame trace: +%lu.%03lu ms frame steps: %u step(s), %u.%03u ms after the "
                     "last such frame began%s",
                     FT_MS(e->tick), e->a, e->b / 1000u, e->b % 1000u, who);
            break;
        case FT_SV_ACQUIRE:
            O2N_INFO("frame trace: +%lu.%03lu ms service thread: a present's swapchain image "
                     "(%u) came after %u.%03u ms",
                     FT_MS(e->tick), e->b, e->a / 1000u, e->a % 1000u);
            break;
        case FT_SV_REPLAY:
            O2N_INFO("frame trace: +%lu.%03lu ms service thread: replay of a submit of %u "
                     "list(s) ended after %u.%03u ms",
                     FT_MS(e->tick), e->a, e->b / 1000u, e->b % 1000u);
            break;
        case FT_SV_CPU:
            O2N_INFO("frame trace: +%lu.%03lu ms service thread: that replay ran %u.%03u ms on "
                     "the CPU and waited %u.%03u ms for command memory",
                     FT_MS(e->tick), e->a / 1000u, e->a % 1000u, e->b / 1000u, e->b % 1000u);
            break;
        case FT_SV_GPU:
            O2N_INFO("frame trace: +%lu.%03lu ms service thread: that replay handed work to the "
                     "GPU %u time(s) in %u.%03u ms and made %u GPU block(s) in %u.%03u ms",
                     FT_MS(e->tick), e->a >> 24, (e->a & 0xFFFFFFu) / 1000u,
                     (e->a & 0xFFFFFFu) % 1000u, e->b >> 24, (e->b & 0xFFFFFFu) / 1000u,
                     (e->b & 0xFFFFFFu) % 1000u);
            break;
        case FT_SV_LOAD:
            O2N_INFO("frame trace: +%lu.%03lu ms service thread: that replay loaded %u "
                     "shader(s) in %u.%03u ms (%u.%03u ms of it reading the shader pack)",
                     FT_MS(e->tick), e->a >> 24, (e->a & 0xFFFFFFu) / 1000u,
                     (e->a & 0xFFFFFFu) % 1000u, e->b / 1000u, e->b % 1000u);
            break;
        case FT_SV_FRAME:
            O2N_INFO("frame trace: +%lu.%03lu ms service thread: the frame presented %u.%03u ms "
                     "before this kept the GPU busy %u.%03u ms",
                     FT_MS(e->tick), e->b / 1000u, e->b % 1000u, e->a / 1000u, e->a % 1000u);
            break;
        case FT_FENCE:
            O2N_INFO("frame trace: +%lu.%03lu ms fence for sync %u%s%s", FT_MS(e->tick), e->a,
                     e->b ? " (in a shown frame)" : "", who);
            break;
        case FT_WAIT:
            O2N_INFO("frame trace: +%lu.%03lu ms wait for sync %u, up to %u ms: its last fence "
                     "came from a %s, %u of its fences queued and not run%s%s",
                     FT_MS(e->tick), e->a, e->b >> 16,
                     e->b & 2 ? "shown frame" : "frame not shown or another thread",
                     e->b >> 8 & 0xff, e->b & 1 ? "; a wait of a frame not shown" : "", who);
            break;
        case FT_WAITED:
            O2N_INFO("frame trace: +%lu.%03lu ms the wait ends: %s after %u.%03u ms%s",
                     FT_MS(e->tick), k_res[e->a & 3], e->b / 1000u, e->b % 1000u, who);
            break;
        case FT_QWAIT:
            O2N_INFO("frame trace: +%lu.%03lu ms the queue waits for sync %u%s", FT_MS(e->tick),
                     e->a, who);
            break;
        case FT_SUBMIT:
            O2N_INFO("frame trace: +%lu.%03lu ms submit of %u list(s)%s%s", FT_MS(e->tick), e->a,
                     e->b & NVN_SUBMIT_UNSHOWN ? ", frame not shown" : "", who);
            break;
        case FT_ACQUIRE:
            O2N_INFO("frame trace: +%lu.%03lu ms window texture acquired (sync %u)%s",
                     FT_MS(e->tick), e->a, who);
            break;
        case FT_PRESENT:
            O2N_INFO("frame trace: +%lu.%03lu ms present%s", FT_MS(e->tick), who);
            break;
        default:
            O2N_INFO("frame trace: +%lu.%03lu ms queue finish%s", FT_MS(e->tick), who);
            break;
        }
    }
#undef FT_MS
#undef FT_US
}

/* The gate's hook, each frame: begins a round at a frame that is not shown
   (so the pairs line up), or at a frame that follows one of several steps
   (steps: such frames are all shown), and ends it FT_GATES gate calls on. */
static void ft_gate(bool show, bool steps)
{
    if (!g_o2n_gfx.diagnostics) {
        return;
    }
    if (steps) {
        g_ft_steps++;
    }
    if (!g_ft_on) {
        const bool gate_round = g_ft_round < FT_ROUNDS && !show &&
                                g_pg_frames.frames >= k_ft_at[g_ft_round];
        const bool steps_round = g_ft_sround < FT_SROUNDS && steps &&
                                 g_ft_steps >= k_ft_steps_at[g_ft_sround];
        if (!gate_round && !steps_round) {
            return;
        }
        g_ft_kind_steps = !gate_round;
        g_ft_n = 0;
        g_ft_gates = 0;
        __atomic_store_n(&g_ft_on, 1u, __ATOMIC_RELEASE);
    }
    ft_ev(FT_GATE, show, g_ft_kind_steps ? g_ft_steps : (uint32_t)g_pg_frames.frames);
    if (++g_ft_gates < FT_GATES) {
        return;
    }
    __atomic_store_n(&g_ft_on, 0u, __ATOMIC_RELEASE);
    ft_print();
    if (g_ft_kind_steps) {
        g_ft_sround++;
    } else {
        g_ft_round++;
    }
}

/* P3R fork: frame trace rounds by presents, for titles without a present gate (P3R: ft_gate never runs, so the
   upstream rounds never start). At k_ft_pat presents (the school route's r56 stand and r62's idle stretch, frames
   counted as presents) a round runs for FT_PRESENT_FRAMES frames, from one present to the one FT_PRESENT_FRAMES on;
   diagnostics only. note #925: who waits for whom in one heavy frame. */
#define FT_PRESENT_FRAMES 3u
static const uint32_t k_ft_pat[] = {15000u, 26000u};
static uint32_t g_ft_pround, g_ft_pframes;

static void ft_present_round(uint32_t presents)
{
    if (!g_o2n_gfx.diagnostics || __atomic_load_n(&g_pg_seen, __ATOMIC_ACQUIRE)) {
        return;
    }
    if (!__atomic_load_n(&g_ft_on, __ATOMIC_ACQUIRE)) {
        if (g_ft_pround >= sizeof(k_ft_pat) / sizeof(k_ft_pat[0]) || presents < k_ft_pat[g_ft_pround]) {
            return;
        }
        g_ft_kind_steps = false;
        g_ft_kind_present = true;
        g_ft_n = 0;
        g_ft_pframes = 0;
        __atomic_store_n(&g_ft_first, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&g_ft_tiw, 0, __ATOMIC_RELEASE);
        for (uint32_t k = 0; k < FT_COUNTED; k++) {
            __atomic_store_n(&g_ft_cnt[k][0], 0, __ATOMIC_RELEASE);
            __atomic_store_n(&g_ft_cnt[k][1], 0, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&g_ft_on, 1u, __ATOMIC_RELEASE);
        ft_ev(FT_PRESENT, 0, presents); /* the round's first mark: this present */
        return;
    }
    if (!g_ft_kind_present || ++g_ft_pframes < FT_PRESENT_FRAMES) {
        return;
    }
    __atomic_store_n(&g_ft_on, 0u, __ATOMIC_RELEASE);
    ft_print();
    g_ft_kind_present = false;
    g_ft_pround++;
}

void nvn_ft_service(uint32_t what, uint32_t a, uint32_t b)
{
    static const uint8_t kind[] = {
        [NVN_FT_SV_ACQUIRE] = FT_SV_ACQUIRE, [NVN_FT_SV_REPLAY] = FT_SV_REPLAY,
        [NVN_FT_SV_CPU] = FT_SV_CPU,         [NVN_FT_SV_GPU] = FT_SV_GPU,
        [NVN_FT_SV_LOAD] = FT_SV_LOAD,       [NVN_FT_SV_FRAME] = FT_SV_FRAME,
    };
    if (what && what < sizeof(kind)) {
        ft_ev(kind[what], a, b);
    }
}

bool nvn_ft_active(void)
{
    return __atomic_load_n(&g_ft_on, __ATOMIC_ACQUIRE) != 0;
}

/* The fps_limit setting: the presenting game thread waits for its slot in
   a fixed schedule before the present goes to the service thread, so the
   service thread, which every game thread shares, never waits for it. A
   present that ends gated frames needs no wait: the gate's k is the limit
   there (60 / fps_limit refreshes a shown frame, which the present
   interval holds: nvn_dk.c present_frame). The same for a present that ends
   a frame of several steps (frame_steps). Presents with no such frame since
   the last (loading screens, menus that do not run the gate) get the plain
   limit. */
/* P3R fork, fps_adaptive (game.ini): presents at fps_limit while the frames fit its interval, at the lower rate
   while they keep missing it, so a scene the console cannot hold at 30 runs at an even 20 instead of between 33,
   50 and 67 ms (exp101: a school scene at 42 ms of GPU). A frame's need is the presenting thread's time from its
   last present (the limit's sleep left out) or the GPU time of the last timed frame, whichever is longer. Down
   when 8 of the last 32 frames needed more than the higher rate's interval (plus 1/64). Up after FA_RING << g_fa_back
   frames in a row that needed less than 15/16 of it: at the lower rate the presenting thread finds the game
   thread's frame ready and its own time understates what the higher rate needs, so going up is a try; one that
   comes down again within FA_TRY frames doubles the wait for the next (up to FA_RING << FA_BACK_MAX, some 17 s at
   20 a second), one that holds for FA_HOLD frames resets it. g_fa_rate: the rate in force (0 before the first
   present). */
#define FA_RING 32u
#define FA_TRY 128u
#define FA_HOLD 600u
#define FA_BACK_MAX 4u
static uint32_t g_fa_rate, g_fa_switches, g_fa_back, g_fa_since;
/* P3R fork (sf73), fps_adaptive_up (o2n/config.h; note #977/#981): the percent of the interval a frame's
   need must stay under for the way up (0: 15/16), the GPU time the last try up was made at, and the one a try that
   fell back was made at (a later try waits for frames FA_FAIL_MARGIN_US below it; 0: none, cleared when the higher
   rate holds). */
#define FA_FAIL_MARGIN_US 300u
static uint32_t g_fa_up_pct;
static uint64_t g_fa_try_gpu_us, g_fa_fail_gpu_us;
static uint32_t g_fa_up_frames = FA_RING; /* P3R fork (sf86): the good frames the way up needs before the doubling */

void o2n_nvn_set_fps_adaptive_up(uint32_t pct)
{
    g_fa_up_pct = pct >= 50u && pct <= 100u ? pct : 0u;
}

void o2n_nvn_set_fps_adaptive_up_frames(uint32_t frames)
{
    g_fa_up_frames = frames >= 16u && frames <= 256u ? frames : FA_RING;
}

/* P3R fork (sf95), fps_adaptive_down (o2n/config.h): down only when the frames' mean need over the last FA_MEAN is past
   this many microseconds (0: the rule above, 8 of 32 past the interval). exp217, the school's r56 stand without the
   limit: 34.3 ms between presents, 29 frames a second, a 50 ms frame about once in 17; the old rule, which counts a
   miss of 0.5 ms like one of 20, held it at 20 a second for days. A frame's share in the mean ends at FA_MEAN_CAP_US,
   so one load cannot bring the rate down. */
#define FA_MEAN 64u
#define FA_MEAN_MIN 40u
#define FA_MEAN_CAP_US 66667u
#define FA_TRY_MEAN 320u /* a try that comes down within so many frames failed (the mean takes longer to see it) */
static uint32_t g_fa_down_us;
static uint32_t g_fa_mean_us; /* the last mean, for the log */

void o2n_nvn_set_fps_adaptive_down(uint32_t us)
{
    g_fa_down_us = us >= 33400u && us <= 60000u ? us : 0u;
}

/* The mean need of the last FA_MEAN frames (restart: from this frame on), 0 until FA_MEAN_MIN of them are in. */
static uint32_t fa_mean(uint64_t need_us, bool restart)
{
    static uint32_t v[FA_MEAN], at, n;
    static uint64_t sum;
    if (restart) {
        memset(v, 0, sizeof(v));
        at = n = 0;
        sum = 0;
        return 0;
    }
    const uint32_t x = need_us < FA_MEAN_CAP_US ? (uint32_t)need_us : FA_MEAN_CAP_US;
    sum += x;
    sum -= v[at];
    v[at] = x;
    at = (at + 1u) % FA_MEAN;
    n += n < FA_MEAN;
    return n < FA_MEAN_MIN ? 0u : (uint32_t)(sum / n);
}

/* P3R fork (sf107): with fps_adaptive_down's rule the way up asks the same question as the way down: would the frames'
   mean need at the higher rate stay under it? At the lower rate that need is an estimate, the GPU time (the game's
   queue and the upscaler's) + FA_GAP_US for the present's copy and the queues' gaps (exp217, r56 without the limit: 32.8 ms
   of GPU, 34.2-34.5 from present to present). It has to come in FA_UP_SPARE_US under, as a mean, after the frames a try
   waits (doubled by each that failed). Before, a failed try asked for a GPU time 0.3 ms below the one it failed at for 512
   frames in a row: exp223's lobby, 36.3 ms a frame by this estimate, stood at 20 a second for nine minutes. The
   processor has no estimate here: a scene it cannot do fails its tries. */
#define FA_GAP_US 1500u
#define FA_UP_SPARE_US 500u
/* (sf111) What the estimate missed by: a try up that failed measured a mean need at the higher rate above the estimate it
   was made with (exp224's corridor, CPU-bound as well: 37.3-38.5 ms estimated, 39.6-40.7 measured, so it went up and down
   every 26 s for ten minutes). The largest miss since the higher rate last held is added to the estimate; a try that holds
   clears it. FA_EST_ADD_MAX bounds it. */
#define FA_EST_ADD_MAX 8000u
static uint32_t g_fa_try_est_us, g_fa_est_add_us;
/* (sf132) The miss fades: every FA_EST_FADE frames at the lower rate it halves (under FA_EST_ADD_FLOOR_US: gone). A miss
   is cleared only when the higher rate holds, and it is what keeps the next try back: one try that failed in a load
   (the player's save, exp270: an estimate of 23.9 ms from the loading screens, 47.0 measured in the load) took it to
   FA_EST_ADD_MAX, which asked a GPU mean of 29 ms of a stand at 33 and held it at 20 a second for good, while the plain
   30 limit runs that stand at 29.2 frames a second (exp271). A scene that truly cannot hold the higher rate fails its
   next try and learns its own miss again; the tries' doubling wait (g_fa_back) still spaces them. */
#define FA_EST_FADE 300u /* 15 s at 20 a second */
#define FA_EST_ADD_FLOOR_US 250u

static uint32_t fa_pick(uint32_t fps, uint32_t low, uint64_t need_us, uint64_t gpu_us)
{
    static uint8_t ring[FA_RING];
    static uint32_t at, slow, fast_run;
    const uint64_t hi_us = 1000000u / fps;
    const uint8_t miss = need_us > hi_us + hi_us / 64u;
    slow = slow - ring[at] + miss;
    ring[at] = miss;
    at = (at + 1u) % FA_RING;
    /* P3R fork (sf73): fps_adaptive_up's percent, and after a failed try a GPU time below the one it was made at. */
    const uint64_t up_us = g_fa_up_pct ? hi_us * g_fa_up_pct / 100u : hi_us * 15u / 16u;
    const bool below_fail = !g_fa_fail_gpu_us || gpu_us + FA_FAIL_MARGIN_US <= g_fa_fail_gpu_us;
    fast_run = need_us < up_us && below_fail ? fast_run + 1u : 0u;
    g_fa_since++;
    const uint32_t cur = g_fa_rate ? g_fa_rate : fps;
    uint32_t want = cur;
    g_fa_mean_us = cur == fps     ? fa_mean(need_us, false) /* (sf95) */
                   : g_fa_down_us ? fa_mean(gpu_us + FA_GAP_US, false) /* (sf107) */
                                  : 0;
    const bool too_slow = g_fa_down_us ? g_fa_mean_us > g_fa_down_us : slow >= 8u;
    if (cur == fps && too_slow) {
        want = low;
        if (g_fa_since < (g_fa_down_us ? FA_TRY_MEAN : FA_TRY) && g_fa_switches) {
            g_fa_back = g_fa_back < FA_BACK_MAX ? g_fa_back + 1u : FA_BACK_MAX; /* the try failed */
            if (g_fa_down_us && g_fa_try_est_us && g_fa_mean_us > g_fa_try_est_us) {
                /* (sf111) the estimate's miss */
                uint32_t miss = g_fa_mean_us - g_fa_try_est_us;
                miss = miss < FA_EST_ADD_MAX ? miss : FA_EST_ADD_MAX;
                g_fa_est_add_us = miss > g_fa_est_add_us ? miss : g_fa_est_add_us;
            }
            if (g_fa_up_pct && !g_fa_down_us) { /* (sf107) no bar with the rule of means */
                /* P3R fork (sf73, sf88): the bar for the next try is the GPU time the higher rate failed at, when the
                   scene got heavier than at the try; a failure at a lighter GPU (a load's hitch, the processor) sets no
                   bar and the doubled wait alone holds the next try back. sf73 took the try's own GPU time: exp209's
                   load frame of 157 ms at a GPU of 9.6 ms set the bar to 16.3 ms, and the r56 stand (28.7) never went
                   up again; a lobby failure at 29.8 set it to 26.3. */
                g_fa_fail_gpu_us = gpu_us >= g_fa_try_gpu_us ? gpu_us : 0u;
            }
        }
    } else if (cur == low && g_fa_down_us) { /* (sf107) */
        if (g_fa_est_add_us && g_fa_since && g_fa_since % FA_EST_FADE == 0u) {
            /* (sf132) the miss fades at the lower rate */
            const uint32_t was = g_fa_est_add_us;
            g_fa_est_add_us = was / 2u >= FA_EST_ADD_FLOOR_US ? was / 2u : 0u;
            static uint32_t told;
            if (told < 16u) {
                told++;
                O2N_INFO("NVN: fps_adaptive: the last failed try's miss fades, %u -> %u us (%u frames at the lower "
                         "rate; the way up asks a mean of %u us)",
                         was, g_fa_est_add_us, g_fa_since,
                         g_fa_down_us > g_fa_est_add_us + FA_UP_SPARE_US
                             ? g_fa_down_us - g_fa_est_add_us - FA_UP_SPARE_US
                             : 0u);
            }
        }
        if (g_fa_mean_us && g_fa_mean_us + g_fa_est_add_us + FA_UP_SPARE_US <= g_fa_down_us &&
            g_fa_since >= (g_fa_up_frames << g_fa_back)) {
            want = fps;
            g_fa_try_gpu_us = gpu_us;
            g_fa_try_est_us = g_fa_mean_us; /* (sf111) the bare estimate: a miss measures against it */
        }
    } else if (cur == low && fast_run >= (g_fa_up_frames << g_fa_back)) {
        want = fps;
        g_fa_try_gpu_us = gpu_us; /* P3R fork (sf73) */
    } else if (cur == fps && g_fa_since == FA_HOLD) {
        g_fa_back = 0; /* the higher rate held */
        g_fa_fail_gpu_us = 0; /* P3R fork (sf73) */
        g_fa_est_add_us = 0;  /* (sf111) */
    }
    if (want != cur) {
        memset(ring, 0, sizeof(ring));
        slow = fast_run = 0;
        g_fa_since = 0;
        fa_mean(0, true);
    }
    return want;
}

/* P3R fork (sf105, sf108), engine_slack (o2n/config.h). A present's margin is the time from its call to its slot in the
   limiter's schedule (less than 0: late). The slack is kept as small as the scene allows: every ES_WINDOW presents it goes
   down by up to ES_DOWN_US while the smallest margin of them was over ES_HIGH_US, and up by what is missing to ES_AIM_US
   when it was under ES_LOW_US; ES_LATE presents of the last ES_RING with less than ES_NEAR_US to spare take it to the most
   at once. The value itself moves ES_STEP_US a present, so no frame's time step jumps. (sf105 had two values and went back
   to the least only after 600 presents whose margin, less the whole difference, was still 4 ms: in light scenes the margin
   ends at what the presenting thread's wait for the last slot leaves, so it never did; exp227. workshop/slack_sim.py has both.)
   Runs on the thread that presents; the engine's frame offset thread reads the value. */
#define ES_RING 64u
#define ES_LATE 2u
#define ES_NEAR_US 500
#define ES_WINDOW 64u
#define ES_AIM_US 5000
#define ES_HIGH_US 6500
#define ES_LOW_US 3000
#define ES_DOWN_US 2000
#define ES_UP_US 8000
#define ES_STEP_US 1500u
static uint64_t g_es_at;
static uint32_t g_es_us[2];
static bool g_es_alt, g_es_rule = true, g_es_dead;
static volatile float *g_es_val; /* the setting's two values: the game thread's and the render thread's copy */
static uint32_t g_es_own_us;     /* the game's own value, as found */
static uint32_t g_es_now_us, g_es_want_us, g_es_switches;
static int64_t g_es_sum_us, g_es_low_us; /* margins since the last report */
static uint32_t g_es_n, g_es_late_n;
/* P3R fork (sf129), engine_sync (o2n/config.h; note #1227, #1233): r.GTSyncType 0 once the slack has sat at
   its most with presents still late for ES_WINDOW presents in a row; the game's own value back after ES_SYNC_HOLD <<
   back presents at 0 and a window of ES_WINDOW of them with none late and more than ES_HIGH_US to spare. A step back
   followed by a step to 0 within ES_SYNC_TRY presents doubles the wait for the next (up to ES_SYNC_BACK_MAX); one that
   holds ES_SYNC_KEEP presents clears it. While the sync is at 0 the slack stays at its most (it takes no part then), so
   a step back finds the state it left. The rule off (engine_slack's alternate) or g_o2n_es_sync_off: the game's own. */
#define ES_SYNC_HOLD 256u
#define ES_SYNC_TRY 512u
#define ES_SYNC_KEEP 1800u
#define ES_SYNC_BACK_MAX 4u
static uint64_t g_es_sync_at;
static bool g_es_sync_dead;
static volatile int32_t *g_es_sync_val; /* r.GTSyncType's two values: the game thread's and the render thread's copy */
static int32_t g_es_sync_own;           /* the game's own value, as last seen before a step to 0 */
static bool g_es_sync_low;              /* the runtime holds it at 0 */
static uint32_t g_es_sync_steps, g_es_sync_n0, g_es_sync_back; /* steps since the start, presents at 0 since the last
                                                                    report, the step back's wait (a shift) */
volatile uint32_t g_o2n_es_sync_off;

void o2n_nvn_set_engine_sync(uint64_t at)
{
    g_es_sync_at = at;
}

void o2n_nvn_set_engine_slack(uint64_t at, uint32_t least_us, uint32_t most_us, bool alternate)
{
    g_es_at = at;
    g_es_us[0] = least_us;
    g_es_us[1] = most_us;
    g_es_alt = alternate;
}

/* (sf130) the port menu's Pacing row asks whether there is a step to switch off */
bool o2n_nvn_engine_sync_set(void)
{
    return g_es_sync_at != 0 && g_es_at != 0;
}

bool o2n_nvn_engine_slack_alternates(void)
{
    return g_es_at && g_es_alt;
}

void o2n_nvn_engine_slack_flip(void)
{
    __atomic_store_n(&g_es_rule, !__atomic_load_n(&g_es_rule, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
}

void o2n_nvn_engine_slack_report(void)
{
    const uint32_t n = __atomic_exchange_n(&g_es_n, 0u, __ATOMIC_ACQ_REL);
    const int64_t sum = __atomic_exchange_n(&g_es_sum_us, 0, __ATOMIC_ACQ_REL);
    const int64_t low = __atomic_exchange_n(&g_es_low_us, 0, __ATOMIC_ACQ_REL);
    const uint32_t late = __atomic_exchange_n(&g_es_late_n, 0u, __ATOMIC_ACQ_REL);
    if (!g_es_at || !n) {
        return;
    }
    O2N_INFO("frame pacing: engine slack: state %s, %u us now (the game's own %u), %u switches since the start; the "
             "presents came %ld us before their slot on average, the latest %ld, %u of %u with less than %u to spare",
             __atomic_load_n(&g_es_rule, __ATOMIC_RELAXED) ? "on" : "off", g_es_now_us, g_es_own_us, g_es_switches,
             (long)(sum / (int64_t)n), (long)low, late, n, (unsigned)ES_NEAR_US);
    if (g_es_sync_at) { /* (sf129) */
        const uint32_t n0 = __atomic_exchange_n(&g_es_sync_n0, 0u, __ATOMIC_ACQ_REL);
        O2N_INFO("frame pacing: engine sync: r.GTSyncType %d now (the game's own %d), %u of the %u presents at 0, %u steps "
                 "since the start, the next step back after %u presents at 0%s",
                 g_es_sync_val ? (int)g_es_sync_val[0] : -1, (int)g_es_sync_own, n0, n, g_es_sync_steps,
                 ES_SYNC_HOLD << g_es_sync_back,
                 __atomic_load_n(&g_o2n_es_sync_off, __ATOMIC_RELAXED) ? " (switched off)"
                 : g_es_sync_dead                                        ? " (not found: left alone)"
                                                                         : "");
    }
}

/* The setting's two values, or NULL until (or unless) main's pointer to them is good. */
static volatile float *es_find(void)
{
    if (g_es_val || g_es_dead) {
        return g_es_val;
    }
    for (uint32_t k = 0; k < g_o2n_gate.module_count; k++) {
        const O2nGateModule *m = &g_o2n_gate.modules[k];
        if (o2n_strcmp(m->name, "main") != 0) {
            continue;
        }
        const uint64_t pp = m->start + g_es_at;
        uint64_t p = 0;
        if (pp + 8u <= m->end && o2n_gate_readable(pp, 8)) {
            p = *(const volatile uint64_t *)(uintptr_t)pp;
        }
        float a = -1.0f, b = -2.0f;
        if (p && !(p & 3u) && o2n_gate_writable(p, 8)) {
            a = ((const volatile float *)(uintptr_t)p)[0];
            b = ((const volatile float *)(uintptr_t)p)[1];
        }
        if (a == b && a >= 0.0f && a <= 60.0f) {
            g_es_val = (volatile float *)(uintptr_t)p;
            g_es_own_us = (uint32_t)(a * 1000.0f + 0.5f);
            g_es_now_us = g_es_own_us;
            g_es_want_us = g_es_us[0];
            O2N_INFO("NVN: engine slack: the game's rhi.SyncSlackMS is %u us; the runtime sets it from %u to %u "
                     "(engine_slack%s)",
                     g_es_own_us, g_es_us[0], g_es_us[1], g_es_alt ? ", by turns" : "");
        } else {
            g_es_dead = true;
            O2N_ERR("NVN: engine slack: main+0x%lx does not lead to the setting (pointer 0x%lx); left alone",
                    (unsigned long)g_es_at, (unsigned long)p);
        }
        return g_es_val;
    }
    g_es_dead = true;
    return NULL;
}

/* (sf129) r.GTSyncType's two values, or NULL until (or unless) main's pointer to them is good. */
static volatile int32_t *es_sync_find(void)
{
    if (g_es_sync_val || g_es_sync_dead) {
        return g_es_sync_val;
    }
    for (uint32_t k = 0; k < g_o2n_gate.module_count; k++) {
        const O2nGateModule *m = &g_o2n_gate.modules[k];
        if (o2n_strcmp(m->name, "main") != 0) {
            continue;
        }
        const uint64_t pp = m->start + g_es_sync_at;
        uint64_t p = 0;
        if (pp + 8u <= m->end && o2n_gate_readable(pp, 8)) {
            p = *(const volatile uint64_t *)(uintptr_t)pp;
        }
        int32_t a = -1, b = -2;
        if (p && !(p & 3u) && o2n_gate_writable(p, 8)) {
            a = ((const volatile int32_t *)(uintptr_t)p)[0];
            b = ((const volatile int32_t *)(uintptr_t)p)[1];
        }
        if (a == b && a >= 0 && a <= 2) {
            g_es_sync_val = (volatile int32_t *)(uintptr_t)p;
            g_es_sync_own = a;
            O2N_INFO("NVN: engine sync: the game's r.GTSyncType is %d; the runtime takes it to 0 while the engine slack "
                     "sits at its most and presents still come late (engine_sync)%s",
                     (int)a, a == 0 ? "; it is 0 already, so nothing to do" : "");
        } else {
            g_es_sync_dead = true;
            O2N_ERR("NVN: engine sync: main+0x%lx does not lead to the setting (pointer 0x%lx, values %d %d); left alone",
                    (unsigned long)g_es_sync_at, (unsigned long)p, (int)a, (int)b);
        }
        return g_es_sync_val;
    }
    g_es_sync_dead = true;
    return NULL;
}

/* (sf129) One present of engine_sync's rule (the comment at its state); late: the slack's count of the last ES_RING. */
static void es_sync_step(volatile int32_t *sv, int64_t margin_us, uint32_t late, bool on)
{
    static uint32_t cap_run, since, win, win_late;
    static int64_t win_low;
    static bool tried; /* a step back that has not yet held ES_SYNC_KEEP presents */
    since++;
    if (!g_es_sync_low) {
        if (tried && since >= ES_SYNC_KEEP) {
            g_es_sync_back = 0; /* the step back held */
            tried = false;
        }
        const bool held = g_es_want_us == g_es_us[1] && g_es_now_us == g_es_us[1] && late >= ES_LATE;
        cap_run = on && held ? cap_run + 1u : 0u;
        if (cap_run < ES_WINDOW) {
            return;
        }
        cap_run = 0;
        const int32_t own = sv[0];
        if (own == 0) {
            return; /* the game's own is 0 already */
        }
        g_es_sync_own = own;
        if (tried && since < ES_SYNC_TRY) {
            g_es_sync_back = g_es_sync_back < ES_SYNC_BACK_MAX ? g_es_sync_back + 1u : ES_SYNC_BACK_MAX; /* it failed */
        }
        tried = false;
        sv[0] = 0;
        sv[1] = 0;
        g_es_sync_low = true;
        g_es_sync_steps++;
        if (g_es_sync_steps <= 400u) {
            O2N_INFO("NVN: engine sync goes to 0 (step %u; the slack at its most, %u us, %u of the last %u presents late, "
                     "%u presents since the last step; the next step back after %u presents at 0)",
                     g_es_sync_steps, g_es_now_us, late, (unsigned)ES_RING, since, ES_SYNC_HOLD << g_es_sync_back);
        }
        since = win = win_late = 0;
        return;
    }
    __atomic_add_fetch(&g_es_sync_n0, 1u, __ATOMIC_RELAXED);
    bool back = !on;
    if (on) {
        win_low = win && win_low < margin_us ? win_low : margin_us;
        win_late += margin_us < ES_NEAR_US;
        if (++win >= ES_WINDOW) {
            back = win_late == 0 && win_low > ES_HIGH_US && since >= (ES_SYNC_HOLD << g_es_sync_back);
            win = win_late = 0;
        }
    }
    if (!back) {
        return;
    }
    sv[0] = g_es_sync_own;
    sv[1] = g_es_sync_own;
    g_es_sync_low = false;
    g_es_sync_steps++;
    if (g_es_sync_steps <= 400u) {
        O2N_INFO("NVN: engine sync goes back to %d (step %u; %u presents at 0, %s)", (int)g_es_sync_own, g_es_sync_steps,
                 since, on ? "a window of them with time to spare" : "the rule is off");
    }
    tried = on;
    since = win = win_late = 0;
    cap_run = 0;
}

static void es_step(int64_t margin_us)
{
    static uint8_t ring[ES_RING];
    static uint32_t at, late;
    volatile float *v = g_es_at ? es_find() : NULL;
    if (!v) {
        return;
    }
    const uint8_t l = margin_us < ES_NEAR_US;
    late = late - ring[at] + l;
    ring[at] = l;
    at = (at + 1u) % ES_RING;
    __atomic_add_fetch(&g_es_n, 1u, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_es_late_n, l, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_es_sum_us, margin_us, __ATOMIC_RELAXED);
    if (margin_us < __atomic_load_n(&g_es_low_us, __ATOMIC_RELAXED)) {
        __atomic_store_n(&g_es_low_us, margin_us, __ATOMIC_RELAXED);
    }
    if (g_es_sync_at) { /* (sf129) */
        volatile int32_t *sv = es_sync_find();
        if (sv) {
            es_sync_step(sv, margin_us, late,
                         __atomic_load_n(&g_es_rule, __ATOMIC_RELAXED) &&
                             !__atomic_load_n(&g_o2n_es_sync_off, __ATOMIC_RELAXED));
        }
    }
    uint32_t want = g_es_want_us;
    static int64_t lowest;
    static uint32_t seen;
    lowest = seen && lowest < margin_us ? lowest : margin_us;
    seen++;
    if (!__atomic_load_n(&g_es_rule, __ATOMIC_RELAXED)) {
        want = g_es_own_us;
        seen = 0;
    } else if (g_es_sync_low || late >= ES_LATE) { /* (sf129) the sync at 0 holds the slack at its most */
        want = g_es_us[1];
        seen = 0;
    } else if (seen >= ES_WINDOW) {
        int64_t w = want;
        if (lowest > ES_HIGH_US) {
            w -= lowest - ES_AIM_US < ES_DOWN_US ? lowest - ES_AIM_US : ES_DOWN_US;
        } else if (lowest < ES_LOW_US) {
            w += ES_AIM_US - lowest < ES_UP_US ? ES_AIM_US - lowest : ES_UP_US;
        }
        want = w < (int64_t)g_es_us[0] ? g_es_us[0] : w > (int64_t)g_es_us[1] ? g_es_us[1] : (uint32_t)w;
        seen = 0;
    }
    if (want != g_es_want_us) {
        const bool jump = late >= ES_LATE;
        g_es_want_us = want;
        g_es_switches++;
        if (jump && g_es_switches <= 400u) {
            O2N_INFO("NVN: engine slack goes to %u us (switch %u; %u of the last %u presents late, this one %ld us before "
                     "its slot)",
                     want, g_es_switches, late, (unsigned)ES_RING, (long)margin_us);
        }
    }
    if (g_es_now_us != want) {
        const uint32_t d = g_es_now_us < want ? want - g_es_now_us : g_es_now_us - want;
        const uint32_t s = d < ES_STEP_US ? d : ES_STEP_US;
        g_es_now_us = g_es_now_us < want ? g_es_now_us + s : g_es_now_us - s;
        const float f = (float)g_es_now_us / 1000.0f;
        v[0] = f;
        v[1] = f;
    }
}

/* (sf130) The port menu's Frame rate row: 0 the boot's fps_limit and fps_adaptive (30, down to 20 while frames miss it),
   1 fps_limit alone (no drop), 2 the lower rate alone. The limiter starts its schedule over at the next present. Any
   thread; the boot's values are kept at the first call (nothing else changes them). */
static uint32_t g_fm_limit, g_fm_low;
static bool g_fm_kept;
static volatile uint32_t g_fm_reset;

void o2n_nvn_set_fps_mode(uint32_t mode)
{
    o2n_pace_least(mode == 2u ? 3u : 2u); /* (sf194) */
    if (!g_fm_kept) {
        g_fm_kept = true;
        g_fm_limit = g_o2n_gfx.fps_limit;
        g_fm_low = g_o2n_gfx.fps_low;
    }
    if (!g_fm_limit) {
        return;
    }
    const uint32_t limit = mode == 2u ? (g_fm_low && g_fm_low < g_fm_limit ? g_fm_low : 20u) : g_fm_limit;
    const uint32_t low = mode == 0u ? g_fm_low : 0u;
    if (limit == g_o2n_gfx.fps_limit && low == g_o2n_gfx.fps_low) {
        return;
    }
    __atomic_store_n(&g_o2n_gfx.fps_low, low, __ATOMIC_RELAXED);
    __atomic_store_n(&g_o2n_gfx.fps_limit, limit, __ATOMIC_RELAXED);
    __atomic_store_n(&g_fm_reset, 1u, __ATOMIC_RELEASE);
    O2N_INFO("NVN: frames limited to %u a second%s (the port menu)", limit, low ? ", down to the lower rate when frames miss it" : "");
}

static void present_limit(void)
{
    static O2nFpsLimit lim;
    static uint64_t last_end;
    uint32_t fps = g_o2n_gfx.fps_limit;
    if (o2n_pace_live() || o2n_lf_freed()) { /* (sf556) nor has a frame behind a load's black screen anything to wait for */
        /* P3R fork (sf194), pacing: the frames begin in time, their presents wait for nothing. The game thread's wait for the last frames'
           presents (r.GTSyncType) would hold it back a second time. */
        volatile int32_t *sv = g_es_sync_at ? es_sync_find() : NULL;
        if (sv && (sv[0] | sv[1])) {
            if (!g_es_sync_low) {
                g_es_sync_own = sv[0];
            }
            sv[0] = 0;
            sv[1] = 0;
            g_es_sync_low = true;
        }
        lim.next = 0;
        last_end = armGetSystemTick();
        return;
    }
    if (__atomic_exchange_n(&g_fm_reset, 0u, __ATOMIC_ACQ_REL)) { /* (sf130) a new Frame rate: the schedule starts over */
        lim.interval = 0;
        lim.next = 0;
        g_fa_rate = 0;
        g_fa_since = 0;
        (void)fa_mean(0, true);
    }
    if (!fps || ((g_pg_on || g_fs_on) && __atomic_exchange_n(&g_pg_seen, 0u, __ATOMIC_ACQ_REL))) {
        return;
    }
    const uint64_t now = armGetSystemTick();
    const uint32_t low = __atomic_load_n(&g_o2n_gfx.fps_low, __ATOMIC_RELAXED);
    if (!low && g_fa_rate && g_fa_rate != fps) {
        /* fps_adaptive switched off (its alternate): back to fps_limit. */
        g_fa_rate = 0;
        lim.interval = armGetSystemTickFreq() / fps;
        lim.next = 0;
    }
    if (low && low < fps) {
        const uint64_t work_us = last_end ? armTicksToNs(now - last_end) / 1000u : 0;
        uint64_t gpu_us = __atomic_load_n(&g_o2n_gfx.gpu_frame_us, __ATOMIC_RELAXED);
        if (g_fa_down_us) {
            /* P3R fork (sf107): the upscaler's own passes are no part of gpu_frame_us; counted while it runs. */
            static uint32_t own_seen, own_age;
            const uint32_t own = __atomic_load_n(&g_o2n_gfx.own_frames, __ATOMIC_ACQUIRE);
            own_age = own != own_seen ? 0u : own_age < 8u ? own_age + 1u : 8u;
            own_seen = own;
            gpu_us += own_age < 8u ? __atomic_load_n(&g_o2n_gfx.own_frame_us, __ATOMIC_RELAXED) : 0u;
        }
        const uint32_t want = fa_pick(fps, low, work_us > gpu_us ? work_us : gpu_us, gpu_us);
        if (!g_fa_rate) {
            g_fa_rate = fps;
        }
        if (want != g_fa_rate) {
            g_fa_rate = want;
            g_fa_switches++;
            lim.interval = armGetSystemTickFreq() / want;
            lim.next = 0;
            if (g_fa_switches <= 64) {
                O2N_INFO("NVN: frames limited to %u a second now (fps_adaptive, switch %u; the frame needed "
                         "%lu us, the GPU %lu us, the mean %u us; the next try up after %u %s under %lu us)",
                         want, g_fa_switches, (unsigned long)work_us, (unsigned long)gpu_us, g_fa_mean_us,
                         g_fa_up_frames << g_fa_back,
                         g_fa_down_us                              ? "frames with the GPU's mean and the gaps"
                         : g_fa_fail_gpu_us > FA_FAIL_MARGIN_US ? "good frames with the GPU"
                                                                  : "good frames with the need",
                         (unsigned long)(g_fa_down_us ? g_fa_down_us - FA_UP_SPARE_US - g_fa_est_add_us
                                         : g_fa_fail_gpu_us > FA_FAIL_MARGIN_US
                                             ? g_fa_fail_gpu_us - FA_FAIL_MARGIN_US
                                             : (g_fa_up_pct ? 1000000u / fps * g_fa_up_pct / 100u
                                                            : 1000000u / fps * 15u / 16u)));
            }
        }
    }
    if (!lim.interval) {
        lim.interval = armGetSystemTickFreq() / (g_fa_rate ? g_fa_rate : fps);
        O2N_INFO("NVN: frames limited to %u a second (fps_limit%s)", fps,
                 low && low < fps ? ", fps_adaptive down to the lower rate when frames miss it" : "");
    }
    if (lim.next) { /* P3R fork (sf105): before the schedule moves on */
        es_step(now < lim.next ? (int64_t)(armTicksToNs(lim.next - now) / 1000u)
                               : -(int64_t)(armTicksToNs(now - lim.next) / 1000u));
    }
    uint64_t wait = o2n_fps_limit_wait(&lim, now);
    if (wait) {
        svcSleepThread((int64_t)armTicksToNs(wait));
        __atomic_add_fetch(&g_o2n_gfx.limit_ticks, wait, __ATOMIC_RELAXED);
    }
    last_end = armGetSystemTick();
}

/* game.ini present_pacing = on (set at boot; o2n_nvn_set_present_pacing).
   After a game present is queued, the presenting thread sleeps, so that the
   game's next frame begins, and reads its input, later: when the service
   thread's present waits for a swapchain image, the frame was done that
   much before the display could take it. o2n_pace_step (o2n/fpsblock.h)
   moves the sleep from the image waits it sees (up to two presents later)
   and from presents late for their refresh (more than a quarter of a frame
   after the one before: fps_limit, or 60 a second); a present more than two
   frames after the last starts its window of waits again, and is not
   late. With the present gate it sleeps after
   the present that ends a group (frames not shown do not present). The
   sleep counts as fps_limit sleep: it is not the frame's work (dynamic
   resolution, the frame pacing report). */
static bool g_pace_on;

void o2n_nvn_set_present_pacing(bool on)
{
    g_pace_on = on;
}

bool o2n_nvn_present_pacing(void)
{
    return g_pace_on;
}

static void present_pace(void)
{
    if (!g_pace_on) {
        return;
    }
    static uint32_t seen;
    static uint64_t last;
    static O2nPace pace;
    uint32_t fps = g_o2n_gfx.fps_limit ? g_o2n_gfx.fps_limit : 60u;
    uint32_t period_us = 1000000u / fps;
    uint64_t now = armGetSystemTick();
    uint64_t gap_us = last ? armTicksToNs(now - last) / 1000u : 0;
    last = now;
    bool late = false;
    if (gap_us > 2u * (uint64_t)period_us) {
        o2n_pace_restart(&pace);
    } else if (gap_us > (uint64_t)period_us + period_us / 4u) {
        late = true;
    }
    uint32_t seq = __atomic_load_n(&g_o2n_gfx.acq_seq, __ATOMIC_ACQUIRE);
    bool has_wait = seq != seen;
    uint64_t w_us = 0;
    if (has_wait) {
        seen = seq;
        w_us = armTicksToNs(__atomic_load_n(&g_o2n_gfx.acq_wait, __ATOMIC_RELAXED)) / 1000u;
    }
    uint32_t d_us = o2n_pace_step(&pace, has_wait, w_us, late, period_us);
    __atomic_store_n(&g_o2n_gfx.pace_now_us, d_us, __ATOMIC_RELAXED);
    __atomic_store_n(&g_o2n_gfx.pace_backoffs, pace.backoffs, __ATOMIC_RELAXED);
    if (!d_us) {
        return;
    }
    uint64_t t0 = armGetSystemTick();
    svcSleepThread((int64_t)d_us * 1000);
    uint64_t slept = armGetSystemTick() - t0;
    __atomic_add_fetch(&g_o2n_gfx.pace_ticks, slept, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_o2n_gfx.pace_presents, 1u, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_o2n_gfx.limit_ticks, slept, __ATOMIC_RELAXED);
}

static void nvnQueuePresentTexture(NvnQueue *q, NvnWin *w, int idx)
{
    FIRST("nvnQueuePresentTexture");
    if (!queue_ok(q) || w->magic != NVN_WIN_MAGIC) {
        return;
    }
    ft_ev(FT_PRESENT, 0, 0);
    g_cut_frame = 0;
    g_cut_part = 0; /* (sf436) */
    g_cut_early = false;
    o2n_chain_here(O2N_CHAIN_RHI); /* (sf444) */
    w->presents++;
    const uint32_t pseen = __atomic_add_fetch(&g_nvn_presents_seen, 1, __ATOMIC_RELAXED);
    capw_frame_log(pseen);
    ft_present_round(pseen); /* P3R fork */
    /* Which thread presents, for the freeze samples (stall.c); checked
       again every 256 presents in case another thread takes over. */
    if ((w->presents & 255) == 1) {
        uint64_t tid = 0;
        if (svcGetThreadId(&tid, CUR_THREAD_HANDLE) == 0) {
            __atomic_store_n(&g_o2n_gfx.present_tid, tid, __ATOMIC_RELAXED);
        }
    }
    /* The gate times this thread's SVCs (the frame pacing report). */
    __atomic_store_n(&g_o2n_frame_tls, tls_self(), __ATOMIC_RELAXED);
    /* The presenting thread's own CPU time from one present to the next
       (the frame pacing report): close to the time between presents, that
       thread is what limits the frame rate; its waits and the fps_limit
       sleep do not count. */
    static uint64_t last_cpu, last_tid;
    uint64_t cpu = 0, tid = 0;
    if (R_SUCCEEDED(svcGetInfo(&cpu, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, UINT64_MAX)) &&
        R_SUCCEEDED(svcGetThreadId(&tid, CUR_THREAD_HANDLE))) {
        if (tid == last_tid && cpu >= last_cpu) {
            __atomic_add_fetch(&g_o2n_gfx.present_cpu, cpu - last_cpu, __ATOMIC_RELAXED);
        }
        if (g_pg_on && g_pg_show_t0 && tls_self() == __atomic_load_n(&g_pg_thread, __ATOMIC_ACQUIRE)) {
            if (cpu >= g_pg_show_t0) {
                __atomic_add_fetch(&g_o2n_gfx.present_show_cpu, cpu - g_pg_show_t0,
                                   __ATOMIC_RELAXED);
            }
            g_pg_show_t0 = 0;
        }
        last_cpu = cpu;
        last_tid = tid;
    }
    present_limit();
    live_step();
    if (g_pg_on && tls_self() == __atomic_load_n(&g_pg_thread, __ATOMIC_ACQUIRE)) {
        /* A present ends the frame: a frame the gate did not show never
           presents, so this only guards against a game that does. */
        __atomic_store_n(&g_pg_skip, 0u, __ATOMIC_RELEASE);
    }
    /* The gate group this present ends is taken now: queued, the present
       may run after the gate has begun the next frame. A frame of several
       steps (frame_steps) is held for the refreshes fps_limit asks for,
       whatever a gate said before it; its steps go along for the frame
       pacing report. */
    uint64_t hold = nvn_pgate_group();
    uint32_t steps = steps_take();
    if (g_fs_on) {
        __atomic_add_fetch(&g_fs_presents, 1u, __ATOMIC_RELAXED);
    }
    if (steps) {
        hold = NVN_PRESENT_PACK(g_fs.k_min, steps);
    }
    NvnCall c = {.op = NC_PRESENT, .a = {q->slot, w->slot, (uint64_t)idx, hold}};
    present_room();
    if (!post(&c, NULL, 0, 3)) {
        rpc(&c);
    }
    present_pace();
    o2n_pm_after_present(q->slot, w->slot, (uint32_t)idx); /* P3R fork (sf108): the port menu, when asked for */
}

/* P3R fork (sf108): the port menu's jobs for the service thread (port_menu.c). */
uint32_t o2n_nvn_menu(O2nPmJob *job)
{
    NvnCall c = {.op = NC_MENU, .p = {job}};
    return rpc(&c);
}

/* --- command buffers ------------------------------------------------------------------------ */

#define CB(c) ((O2nNvnCmd *)(c))

static void book_close(const O2nNvnCmd *c); /* P3R fork (sf184), bind_fast */
static void book_fence(const O2nNvnCmd *c);

static bool nvnCommandBufferInitialize(O2nNvnCmd *c, void *d)
{
    FIRST("nvnCommandBufferInitialize");
    book_close(c);
    o2n_nvn_cmd_init(c, d);
    return true;
}

static void nvnCommandBufferFinalize(O2nNvnCmd *c)
{
    if (c->drops) {
        O2N_ERR("NVN: a command buffer dropped %u record(s) for lack of memory", c->drops);
    }
    book_close(c);
    o2n_nvn_cmd_fini(c);
}

static void nvnCommandBufferSetMemoryCallback(O2nNvnCmd *c, O2nNvnMemCb cb)
{
    o2n_nvn_cmd_set_callback(c, cb);
}

static void nvnCommandBufferSetMemoryCallbackData(O2nNvnCmd *c, void *d)
{
    o2n_nvn_cmd_set_callback_data(c, d);
}

/* P3R fork (sf132, zero tax): gpu_rec_mirror (o2n/config.h). The records of command memory go to the runtime's cached
   mirror of the pool instead of the game's memory, which the runtime maps uncached (gpu_cached_pools): the RHI thread
   wrote and the replay read every record over the bus (the replay's copy out of it, gpu_rec_copy, 0.9 ms a frame at
   the player's save, exp270). The GPU never reads records, and nothing else reads command memory: the game only
   counts it (GetCommandMemoryUsed) and gives it again once the GPU is done with what it held, so a mirror at the
   same offsets keeps every record's life as it was. The mirror comes from the GPU arena (cached heap memory, a spin
   lock: game threads may take it), made by the first thread that gives command memory from the pool; until it is
   made (another thread making it) or when it is refused (too large), the records stay in place. */
#define REC_MIRROR_POOL_MAX (16ull << 20)
#define REC_MIRROR_TOTAL_MAX (24ull << 20)
uint32_t g_o2n_rec_mirror_mode;
volatile uint32_t g_o2n_rec_mirror_on;
uint64_t g_o2n_rec_mirror_bytes;
uint32_t g_o2n_rec_mirror_pools, g_o2n_rec_mirror_refused;

void o2n_nvn_set_rec_mirror(uint32_t mode)
{
    g_o2n_rec_mirror_mode = mode <= 2 ? mode : 0;
    g_o2n_rec_mirror_on = g_o2n_rec_mirror_mode == 1;
}

static uint8_t *rec_mirror(NvnPoolHost *h, uint32_t slot)
{
    uint32_t st = __atomic_load_n(&h->mirror_state, __ATOMIC_ACQUIRE);
    if (st == 2) {
        return h->mirror;
    }
    uint32_t none = 0;
    if (st != 0 || !__atomic_compare_exchange_n(&h->mirror_state, &none, 1u, false, __ATOMIC_ACQ_REL,
                                                __ATOMIC_ACQUIRE)) {
        return NULL; /* being made by another thread, or refused: in place this time */
    }
    uint8_t *m = NULL;
    const uint64_t total = __atomic_add_fetch(&g_o2n_rec_mirror_bytes, h->size, __ATOMIC_ACQ_REL);
    if (h->size <= REC_MIRROR_POOL_MAX && total <= REC_MIRROR_TOTAL_MAX) {
        m = o2n_gpu_arena_alloc(64, (size_t)h->size);
    }
    if (!m) {
        __atomic_sub_fetch(&g_o2n_rec_mirror_bytes, h->size, __ATOMIC_ACQ_REL);
        __atomic_add_fetch(&g_o2n_rec_mirror_refused, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&h->mirror_state, 3u, __ATOMIC_RELEASE);
        O2N_INFO("NVN: command memory of pool %u (0x%lx bytes, flags 0x%x): no mirror (%s); its records stay in the "
                 "game's memory",
                 slot, (unsigned long)h->size, h->flags,
                 h->size > REC_MIRROR_POOL_MAX ? "the pool is too large" : total > REC_MIRROR_TOTAL_MAX ? "the mirrors' total is reached" : "no arena memory");
        return NULL;
    }
    h->mirror = m;
    __atomic_add_fetch(&g_o2n_rec_mirror_pools, 1u, __ATOMIC_RELAXED);
    __atomic_store_n(&h->mirror_state, 2u, __ATOMIC_RELEASE);
    O2N_INFO("NVN: command memory of pool %u (0x%lx bytes, flags 0x%x): its records go to a cached mirror at %p "
             "(gpu_rec_mirror; %lu KiB of mirrors in all)",
             slot, (unsigned long)h->size, h->flags, (void *)m, (unsigned long)(total >> 10));
    return m;
}

/* The pool's mirror goes with it (Finalize: the game is done with every recording in its command memory). */
static void rec_mirror_drop(NvnPoolHost *h)
{
    if (__atomic_load_n(&h->mirror_state, __ATOMIC_ACQUIRE) == 2u && h->mirror) {
        o2n_gpu_arena_free(h->mirror);
        __atomic_sub_fetch(&g_o2n_rec_mirror_bytes, h->size, __ATOMIC_ACQ_REL);
        __atomic_sub_fetch(&g_o2n_rec_mirror_pools, 1u, __ATOMIC_RELAXED);
    }
    h->mirror = NULL;
    __atomic_store_n(&h->mirror_state, 0u, __ATOMIC_RELEASE);
}

static void nvnCommandBufferAddCommandMemory(O2nNvnCmd *c, const NvnPool *p, int64_t off,
                                             size_t n)
{
    if (!p || off < 0 || (uint64_t)off + n > p->size) {
        ONCE("NVN: command memory outside its pool (offset 0x%lx, size 0x%lx)",
             (unsigned long)off, (unsigned long)n);
        return;
    }
    NvnPoolHost *h = pool_host(p);
    if (h && !__atomic_load_n(&h->cmdmem, __ATOMIC_RELAXED)) {
        __atomic_store_n(&h->cmdmem, true, __ATOMIC_RELAXED);
    }
    uint8_t *at = p->mem + off;
    if (h && __atomic_load_n(&g_o2n_rec_mirror_on, __ATOMIC_RELAXED)) {
        uint8_t *m = rec_mirror(h, p->slot); /* P3R fork (sf132): gpu_rec_mirror */
        if (m) {
            at = m + off;
        }
    }
    o2n_nvn_cmd_add_command(c, at, n);
}

static void nvnCommandBufferAddControlMemory(O2nNvnCmd *c, void *m, size_t n)
{
    o2n_nvn_cmd_add_control(c, m, n);
}

static uint8_t *volatile g_rt_unbind; /* below: state_keep */

static void nvnCommandBufferBeginRecording(O2nNvnCmd *c)
{
    g_rt_unbind = NULL; /* (sf334) what it points at belongs to a recording that goes on: the memory comes round again, frame after frame, and an old place met by chance took a piece out of another record */
    ft_count(FT_REC_BEGIN);
    book_close(c);
    o2n_nvn_cmd_begin(c);
}

static uint64_t nvnCommandBufferEndRecording(O2nNvnCmd *c)
{
    g_rt_unbind = NULL;
    ft_count(FT_REC_END);
    book_close(c);
    uint64_t h = o2n_nvn_cmd_end(c);
    if (!h) {
        ONCE("NVN: a recording ended with no control memory for its end; handle 0");
    }
    return h;
}

static size_t nvnCommandBufferGetCommandMemoryUsed(const O2nNvnCmd *c)
{
    return (size_t)c->cmd_used;
}

static size_t nvnCommandBufferGetControlMemoryUsed(const O2nNvnCmd *c)
{
    return (size_t)c->ctl_used;
}

static void nvnCommandBufferSetRecordingMode(O2nNvnCmd *c, int mode)
{
    (void)c;
    /* The recorder here has one record format, so the mode is ignored. What
       the modes change on the Switch 2 is unverified; logged once so a run
       shows which mode the game asks for. */
    NOTE_ONCE("NVN: command buffer recording mode %d requested; ignored (the recorder has one "
              "mode)",
              mode);
}

/* NVN2: which pipeline the next draws use. The Switch 2 driver (Bananza's
   sdk.elf 0x605300) writes the mode into a 3D class method (0xe26, then 0 into
   0xe3e). Fast Fusion passes 0 for programs without a mesh stage, 1 with task
   and mesh stages and 2 with a mesh stage only (main+0x10b0d0, after each
   program bind). 0 is the vertex pipeline, the only one the Switch 1 GPU has:
   nothing to do. The others need mesh shaders, which the Switch 1 GPU lacks:
   said once (the draws of such programs are left out by DrawMeshTasks). */
static void nvnCommandBufferSetGeometryProcessingMode(O2nNvnCmd *c, int mode)
{
    (void)c;
    if (mode != 0) {
        static bool once;
        if (!__atomic_exchange_n(&once, true, __ATOMIC_RELAXED)) {
            O2N_ERR("NVN: geometry processing mode %d (a mesh shader pipeline): no mesh "
                    "shaders on the Switch 1 GPU; the vertex pipeline stays",
                    mode);
        }
    }
}

static void nvnCommandBufferSetCopyRowStride(O2nNvnCmd *c, int64_t s)
{
    c->copy_row = s;
}

static void nvnCommandBufferSetCopyImageStride(O2nNvnCmd *c, int64_t s)
{
    c->copy_image = s;
}

#define PUT(c, op, T) ((T *)o2n_nvn_cmd_put(CB(c), op, sizeof(T)))

static void target(RecTarget *t, const NvnTex *tex, const NvnView *v)
{
    t->tex = tex && tex->magic == NVN_TEX_MAGIC ? tex->slot : 0;
    t->reserved = 0;
    if (v) {
        o2n_memcpy(&t->view, v, sizeof(t->view));
    } else {
        o2n_memset(&t->view, 0, sizeof(t->view));
    }
}

/* state_keep, bit 1. The engine binds no targets at the end of every pass, and the next pass its own: of 101 such pairs a frame 81 have
   nothing between them. The record of the unbind is the last one written then, and is taken back. The place it ended at is kept
   (a command buffer's own memory: no other recording is ever there, so one place for all threads does: at worst an unbind stays). */
static uint8_t *volatile g_rt_unbind;
volatile uint32_t g_o2n_keep_on;

static inline void rt_unbind_drop(O2nNvnCmd *c)
{
    enum { N = (sizeof(RecRenderTargets) + 8u + 7u) & ~7u };
    uint8_t *const at = g_rt_unbind;
    if (!at) {
        return;
    }
    g_rt_unbind = NULL;
    if ((g_o2n_keep_on & 1u) && c->recording && c->cur == at && !c->pending && c->piece && (size_t)(at - c->piece) >= N && !c->spill_cmd &&
        c->cmd_used >= N && ((const uint32_t *)(const void *)(at - N))[0] == OP_RENDER_TARGETS && ((const uint32_t *)(const void *)(at - N))[1] == N) {
        c->cur -= N;
        c->cmd_used -= N;
        g_o2n_cut_n[O2N_CUTC_NULL_RT]++;
    }
}

static void nvnCommandBufferSetRenderTargets(O2nNvnCmd *c, int n, const NvnTex *const *ct,
                                             const NvnView *const *cv, const NvnTex *dt,
                                             const NvnView *dv)
{
    if (n < 0 || n > 8) {
        n = n < 0 ? 0 : 8;
    }
    rt_unbind_drop(c);
    cut_targets(n, ct, dt); /* (sf436) */
    RecRenderTargets *r = PUT(c, OP_RENDER_TARGETS, RecRenderTargets);
    if (!r) {
        return;
    }
    if (n == 0 && !dt) { /* the engine's EndRenderPass: nothing bound */
        o2n_memset(r, 0, sizeof(*r));
        g_rt_unbind = c->cur;
        return;
    }
    r->ncolor = (uint32_t)n;
    r->reserved = 0;
    if (__builtin_expect(__atomic_load_n(&g_o2n_late_watch, __ATOMIC_RELAXED) != 0, 0)) { /* (sf192) */
        late_wrote(dt, NULL, NULL);
        for (int i = 0; i < n && ct; i++) {
            late_wrote(ct[i], NULL, NULL);
        }
    }
    raw_drop(dt, true);
    for (int i = 0; i < n && ct; i++) {
        raw_drop(ct[i], true);
    }
    target(&r->depth, dt, dv);
    for (int i = 0; i < 8; i++) {
        target(&r->color[i], i < n && ct ? ct[i] : 0, i < n && cv ? cv[i] : 0);
    }
    /* P3R fork: colour targets in cube maps or cube map arrays (the room's reflection captures), logged with their
       view (cubew_note): the captures may be drawn into the array's layers rather than copied. */
    for (int i = 0; i < n && ct; i++) {
        const NvnTex *t = ct[i];
        if (t && t->magic == NVN_TEX_MAGIC &&
            (t->target == NVN_TARGET_CUBEMAP_ARRAY || t->target == NVN_TARGET_CUBEMAP)) {
            cubew_note(t->target == NVN_TARGET_CUBEMAP ? "colour target (cube map)" : "colour target", t,
                       cv ? cv[i] : NULL, NULL);
        }
    }
}

static void put_floats(O2nNvnCmd *c, uint32_t op, int first, int n, const float *v, int per)
{
    if (n <= 0 || first < 0 || first + n > 16 || !v) {
        return;
    }
    RecFloats *r = o2n_nvn_cmd_put(c, op, 8 + (uint32_t)(n * per) * 4);
    if (!r) {
        return;
    }
    r->first = (uint32_t)first;
    r->n = (uint32_t)n;
    o2n_memcpy(r->v, v, (size_t)(n * per) * 4);
}

static void nvnCommandBufferSetViewports(O2nNvnCmd *c, int first, int n, const float *v)
{
    put_floats(c, OP_VIEWPORTS, first, n, v, 4);
}

static void nvnCommandBufferSetViewport(O2nNvnCmd *c, int x, int y, int w, int h)
{
    float v[4] = {(float)x, (float)y, (float)w, (float)h};
    put_floats(c, OP_VIEWPORTS, 0, 1, v, 4);
}

static void nvnCommandBufferSetDepthRanges(O2nNvnCmd *c, int first, int n, const float *r)
{
    put_floats(c, OP_DEPTH_RANGES, first, n, r, 2);
}

static void nvnCommandBufferSetDepthRange(O2nNvnCmd *c, float n_, float f)
{
    float r[2] = {n_, f};
    put_floats(c, OP_DEPTH_RANGES, 0, 1, r, 2);
}

static void nvnCommandBufferSetScissors(O2nNvnCmd *c, int first, int n, const int *r)
{
    put_floats(c, OP_SCISSORS, first, n, (const float *)r, 4);
}

static void nvnCommandBufferSetScissor(O2nNvnCmd *c, int x, int y, int w, int h)
{
    int r[4] = {x, y, w, h};
    put_floats(c, OP_SCISSORS, 0, 1, (const float *)r, 4);
}

static void nvnCommandBufferClearColor(O2nNvnCmd *c, int index, const float *rgba, int mask)
{
    RecClearColor *r = PUT(c, OP_CLEAR_COLOR, RecClearColor);
    if (!r) {
        return;
    }
    r->index = (uint32_t)index;
    r->mask = (uint32_t)mask;
    o2n_memcpy(r->rgba, rgba, 16);
}

static void nvnCommandBufferClearDepthStencil(O2nNvnCmd *c, float depth, uint32_t dmask,
                                              int stencil, int smask)
{
    RecClearDs *r = PUT(c, OP_CLEAR_DS, RecClearDs);
    if (!r) {
        return;
    }
    r->depth = depth;
    r->depth_mask = dmask;
    r->stencil = (uint32_t)stencil;
    r->stencil_mask = (uint32_t)smask;
}

static void nvnCommandBufferBindProgram(O2nNvnCmd *c, const NvnProg *p, int stages)
{
    RecProgram *r = PUT(c, OP_PROGRAM, RecProgram);
    if (!r) {
        return;
    }
    r->prog = p && p->magic == NVN_PROG_MAGIC ? p->slot : 0;
    r->stages = (uint32_t)stages;
    if (stages & 1 << NVN_STAGE_FRAGMENT) { /* (gpu_lamp_join) the volume behind the clear has no pixel shader */
        const NvnProgHost *h = r->prog ? nvn_prog_host(r->prog) : NULL;
        g_cut_hold = h ? __atomic_load_n(&h->cut_hold, __ATOMIC_RELAXED) : g_cut_hold == 1u;
    }
}

/* P3R fork: shader resource view tables copied at their bind (OP_SRV_SNAP), and binds whose
   table had no CPU address here (the replay then reads the game's memory, as before). */
uint64_t g_nvn_srv_snaps, g_nvn_srv_snap_misses;

/* The CPU address of n bytes of GPU memory the runtime gave the game, on a game thread: only
   from the block index (a seqlock, o2n/spanset.h), which keeps each block's pool offset; NULL
   when the index has no such block (the replay looks again). */
static const uint8_t *game_gpu_cpu(uint64_t gpu, uint64_t n)
{
    O2nSpan sp;
    if (o2n_spanset_find_span(&g_nvn_gpu_spans, gpu, &sp) != 1 || sp.aux == NVN_SPAN_OFF_NONE ||
        !sp.tag || sp.tag > NVN_MAX_POOLS || n > sp.hi - gpu) {
        return NULL;
    }
    const NvnPoolHost *h = &g_nvn.pools[sp.tag - 1];
    const uint64_t off = ((uint64_t)sp.aux << 12) + (gpu - sp.lo);
    if (!__atomic_load_n(&h->used, __ATOMIC_ACQUIRE) || !h->cpu || off > h->size ||
        n > h->size - off) {
        return NULL;
    }
    return h->cpu + off;
}

/* P3R's RHI writes a draw's shader resource view table into fresh uniform memory and binds it
   at slot O2N_PACK_SRV_UBO just before the draw (draw dumps: a new address each draw). The
   replay ran later and read that memory then: the game had written other data there (half
   floats where buffer addresses belonged, 4781 views in exp67) and the GPU read at what they
   named (the page faults in the dorm and in the school, exp68 and exp73). The bytes are copied
   here, at the bind. */
static void srv_snap(O2nNvnCmd *c, uint32_t st, uint64_t gpu, uint64_t n)
{
    if (!n || n > NVN_SRV_SNAP_MAX || (n & 3u)) {
        __atomic_add_fetch(&g_nvn_srv_snap_misses, 1, __ATOMIC_RELAXED);
        return;
    }
    const uint8_t *p = game_gpu_cpu(gpu, n);
    if (!p) {
        __atomic_add_fetch(&g_nvn_srv_snap_misses, 1, __ATOMIC_RELAXED);
        return;
    }
    RecSrvSnap *r = o2n_nvn_cmd_put(c, OP_SRV_SNAP, sizeof(RecSrvSnap) + (uint32_t)n);
    if (!r) {
        return;
    }
    r->stage = st;
    r->size = (uint32_t)n;
    r->addr = gpu;
    memcpy(r->data, p, (size_t)n); /* P3R fork: libc's wide loads: p is the game's uncached uniform memory (nvn.o may call memcpy) */
    __atomic_add_fetch(&g_nvn_srv_snaps, 1, __ATOMIC_RELAXED);
}

/* P3R fork: gpu_ubo_snap: a uniform buffer's bytes at its bind, for the replay to compare (and with fix to put back):
   the RHI writes each draw's uniform data into fresh uniform memory as it does its shader resource view tables
   (srv_snap). */
static void ubo_snap(O2nNvnCmd *c, uint32_t st, uint32_t slot, uint64_t gpu, uint64_t n)
{
    if (!n || n > NVN_UBO_SNAP_MAX || (n & 3u)) {
        return;
    }
    const uint8_t *p = game_gpu_cpu(gpu, n);
    if (!p) {
        return;
    }
    RecSrvSnap *r = o2n_nvn_cmd_put(c, OP_UBO_SNAP, sizeof(RecSrvSnap) + (uint32_t)n);
    if (!r) {
        return;
    }
    r->stage = st | slot << 8;
    r->size = (uint32_t)n;
    r->addr = gpu;
    memcpy(r->data, p, (size_t)n); /* P3R fork: libc's wide loads: p is the game's uncached uniform memory (nvn.o may call memcpy) */
}

/* --- P3R fork (sf184), bind_fast: the tables and constants of a draw (o2n/bindfast.h) ---------------------------------- */

/* What a recording has bound at a stage's slot 0 (the loose constants) and at slot O2N_PACK_SRV_UBO (the table). A book belongs
   to one recording, from its first bind here until it ends; only the thread that records uses it. */
#define BOOKS 8u
#define BOOK_BYTES 0x400u /* the most a place's bytes are kept of; more than that is always bound */
typedef struct {
    uint64_t ubo[NVN_STAGES][16][2];  /* (state_keep) the other slots: address and size as the game gave them; size + 1, 0: not known */
    uint32_t n[NVN_STAGES][2];        /* the bytes bound there + 1; 0: not known */
    const uint8_t *at[NVN_STAGES][2]; /* the uniform memory they lie in (the check) */
    uint8_t bytes[NVN_STAGES][2][BOOK_BYTES] __attribute__((aligned(16)));
} BindBook;
static const O2nNvnCmd *g_book_cmd[BOOKS]; /* whose; NULL: free */
static BindBook g_book[BOOKS];

/* The game's side (addresses in the main that runs). */
#define BIND_DELTA 0x47b000u      /* where main.elf's text begins in it: the CPU rewrite puts its stubs in front */
#define BIND_TABLE 0x401b6c0u     /* (context, NVN stage, frequency, bytes): uploads and binds the frequency's table */
#define BIND_CONSTS 0x401ba80u    /* (constants, context, shader's part, NVN stage) */
#define BIND_ROOM 0x4010fd4u      /* (context, bytes, alignment): uniform memory */
#define BIND_ALIGN_AT 0x78dc2acu  /* the alignment they ask for (u32) */
#define CTX_CMD_AT 0x8aac0u       /* a context's command buffer; the NVN one lies 0x28 bytes into it */
#define CTX_TABLES_AT 0x3268u     /* a context's cached tables, 0xC00 bytes a frequency */
/* What BIND_ROOM gives: the allocation (+0x20 its GPU address, +0x28 its CPU pointer), offset | bytes << 32. */
typedef struct {
    const uint8_t *block;
    uint64_t at;
} BindRoom;
static struct {
    BindRoom (*room)(uint8_t *ctx, uint32_t bytes, uint32_t align);
    const uint32_t *align;
    void (*table)(uint8_t *ctx, uint32_t st, uint32_t freq, uint32_t bytes);
    void (*consts)(uint8_t *cons, uint8_t *ctx, const uint8_t *part, uint32_t st);
} g_bind;

static BindBook *book_of(const O2nNvnCmd *c)
{
    for (uint32_t k = 0; k < BOOKS; k++) {
        if (__atomic_load_n(&g_book_cmd[k], __ATOMIC_RELAXED) == c) {
            return &g_book[k];
        }
    }
    return NULL;
}

static BindBook *book_open(const O2nNvnCmd *c)
{
    BindBook *b = book_of(c);
    for (uint32_t k = 0; !b && k < BOOKS; k++) {
        const O2nNvnCmd *none = NULL;
        if (!__atomic_load_n(&g_book_cmd[k], __ATOMIC_RELAXED) &&
            __atomic_compare_exchange_n(&g_book_cmd[k], &none, c, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            b = &g_book[k];
            o2n_memset(b->n, 0, sizeof(b->n));
            for (uint32_t st = 0; st < NVN_STAGES; st++) {
                for (uint32_t i = 0; i < 16u; i++) {
                    b->ubo[st][i][1] = 0;
                }
            }
        }
    }
    return b;
}

/* c's recording begins or ends, or takes in commands that no book sees. */
static void book_close(const O2nNvnCmd *c)
{
    for (uint32_t k = 0; k < BOOKS; k++) {
        if (__atomic_load_n(&g_book_cmd[k], __ATOMIC_RELAXED) == c) {
            __atomic_store_n(&g_book_cmd[k], NULL, __ATOMIC_RELEASE);
        }
    }
}

/* (sf370) A fence in the middle of a recording: the game gives the uniform memory of what it has recorded up to here to others once the GPU is past it, so what is bound now must not serve the draws behind it. */
volatile uint32_t g_o2n_book_fence[3]; /* fences with a book open, without; [2] a test's switch: 1 leaves the books open as before */
static void book_fence(const O2nNvnCmd *c)
{
    const bool open = book_of(c) != NULL;
    __atomic_add_fetch(&g_o2n_book_fence[open ? 0 : 1], 1, __ATOMIC_RELAXED);
    if (open && !g_o2n_book_fence[2]) {
        book_close(c);
    }
}

/* One of the two slots was bound by somebody else. */
static void book_forget(const O2nNvnCmd *c, uint32_t st, uint32_t slot)
{
    BindBook *b = st < NVN_STAGES ? book_of(c) : NULL;
    if (b) {
        b->n[st][slot != 0] = 0;
    }
}

static inline bool bytes_same(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    uint32_t i = 0;
    for (; i + 32u <= n; i += 32u) {
        uint64_t x[4], y[4];
        memcpy(x, a + i, 32);
        memcpy(y, b + i, 32);
        if ((x[0] ^ y[0]) | (x[1] ^ y[1]) | (x[2] ^ y[2]) | (x[3] ^ y[3])) {
            return false;
        }
    }
    for (; i + 4u <= n; i += 4u) {
        uint32_t x, y;
        memcpy(&x, a + i, 4);
        memcpy(&y, b + i, 4);
        if (x != y) {
            return false;
        }
    }
    for (; i < n; i++) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

static inline void bind_count(uint32_t k)
{
    /* One thread records nearly all of it: a lost count now and then costs less than an exclusive pair each time. */
    __atomic_store_n(&g_o2n_bind_n[k], __atomic_load_n(&g_o2n_bind_n[k], __ATOMIC_RELAXED) + 1u, __ATOMIC_RELAXED);
}

/* The bytes at src (the game's own cached copy) at a stage's slot, unless they are bound there already. */
static void bind_bytes(uint8_t *ctx, uint32_t st, uint32_t slot, const uint8_t *src, uint32_t bytes, uint32_t on)
{
    O2nNvnCmd *c = (O2nNvnCmd *)(void *)(*(uint8_t *const *)(void *)(ctx + CTX_CMD_AT) + 0x28);
    const uint32_t k = slot != 0, kind = k ? O2N_BINDC_TABLE : O2N_BINDC_CONST;
    BindBook *b = bytes <= BOOK_BYTES ? book_open(c) : NULL;
    if (b && b->n[st][k] == bytes + 1u && (on & (k ? O2N_BIND_SAME : O2N_BIND_CONSTS)) && bytes_same(b->bytes[st][k], src, bytes)) {
        if (!(on & O2N_BIND_CHECK)) {
            bind_count(kind + 1u);
            return;
        }
        if (!bytes_same(b->at[st][k], src, bytes)) {
            bind_count(O2N_BINDC_DIFFERS);
        }
    }
    const uint32_t n = (bytes + 15u) & ~15u;
    if (b && slot < 16u) {
        b->ubo[st][slot][1] = 0; /* another buffer comes to this place */
    }
    const BindRoom room = g_bind.room(ctx, n, *g_bind.align);
    const uint64_t off = (uint32_t)room.at;
    uint8_t *to = *(uint8_t *const *)(const void *)(room.block + 0x28) + off;
    memcpy(to, src, bytes);
    static bool noted;
    RecBuffer *r = PUT(c, OP_UBO, RecBuffer);
    if (r) {
        const uint64_t gpu =
            game_buf_addr(*(const uint64_t *)(const void *)(room.block + 0x20) + off, n, "uniform buffer bind", &noted);
        *r = (RecBuffer){st, slot, gpu, n};
        if (k && gpu) { /* the table's copy for the replay: srv_snap, from memory that is cached */
            RecSrvSnap *s = o2n_nvn_cmd_put(c, OP_SRV_SNAP, sizeof(RecSrvSnap) + n);
            if (s) {
                s->stage = st;
                s->size = n;
                s->addr = gpu;
                memcpy(s->data, src, bytes);
                for (uint32_t i = bytes; i < n; i++) {
                    s->data[i] = 0;
                }
            }
        } else if (gpu && __atomic_load_n(&g_nvn_ubo_snap, __ATOMIC_RELAXED)) {
            ubo_snap(c, st, slot, gpu, n);
        }
    }
    bind_count(kind);
    if (!b) {
        book_forget(c, st, slot);
        bind_count(O2N_BINDC_NO_BOOK);
    } else if (r) {
        memcpy(b->bytes[st][k], src, bytes);
        b->at[st][k] = to;
        b->n[st][k] = bytes + 1u;
    } else {
        b->n[st][k] = 0;
    }
}

static void bind_table_in(uint8_t *ctx, uint32_t st, uint32_t freq, uint32_t bytes)
{
    const uint32_t on = g_o2n_bind_on;
    if (!(on & O2N_BIND_TABLES) || st >= NVN_STAGES || !bytes || bytes > NVN_SRV_SNAP_MAX) {
        g_bind.table(ctx, st, freq, bytes);
        return;
    }
    bind_bytes(ctx, st, O2N_PACK_SRV_UBO, ctx + CTX_TABLES_AT + (uint64_t)(freq & 0xFFu) * 0xC00u, bytes, on);
}

/* cons: +0 the constants' bytes, +8 whether one was set since they were bound last. part: +0x60 how many bytes the shader has. */
static void bind_consts_in(uint8_t *cons, uint8_t *ctx, const uint8_t *part, uint32_t st)
{
    const uint32_t on = g_o2n_bind_on, bytes = *(const uint32_t *)(const void *)(part + 0x60);
    if (!(on & O2N_BIND_CONSTS) || st >= NVN_STAGES || bytes > 0x10000u) {
        g_bind.consts(cons, ctx, part, st);
        return;
    }
    if (bytes && cons[8]) {
        bind_bytes(ctx, st, 0, *(const uint8_t *const *)(const void *)cons, bytes, on);
        cons[8] = 0;
    }
}

uint64_t o2n_bind_reserve_words(void)
{
    return 2u * 2u * o2n_hook_reserve_words(1);
}

bool o2n_bind_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz)
{
    static const struct {
        uint32_t at, word;
    } k_word[] = {
        {BIND_TABLE, 0xd503237fu},  {0x401b6e4u, 0xb942ad22u}, /* the alignment */
        {0x401b70cu, 0x5281800au},  {0x401b710u, 0xf9401409u}, /* 0xC00 a frequency; the CPU pointer */
        {0x401b71cu, 0x52864d0bu},  {0x401b768u, 0x52955808u}, /* 0x3268; the command buffer */
        {0x401b780u, 0x528001a2u},                             /* slot 13 */
        {BIND_CONSTS, 0xb9406048u}, {0x401bb28u, 0x52955808u}, {0x401bb64u, 0xf94012c8u}, {0x401bb88u, 0x3900227fu},
        {BIND_ROOM, 0xd503237fu},   {0x40110f4u, 0xaa188101u}, /* offset | bytes << 32 */
    };
    for (uint32_t k = 0; k < sizeof(k_word) / sizeof(k_word[0]); k++) {
        const uint64_t off = (uint64_t)k_word[k].at + BIND_DELTA;
        const uint32_t have = off + 4u <= text_size ? o2n_rd32(img + off) : 0;
        if (have != k_word[k].word) {
            o2n_snprintf(err, errsz, "0x%08x at +0x%lx, not 0x%08x", have, (unsigned long)off, k_word[k].word);
            return false;
        }
    }
    if (t->patch_used + o2n_bind_reserve_words() > t->patch_cap) {
        o2n_snprintf(err, errsz, "patch area full");
        return false;
    }
    const uint64_t main_at = at + BIND_DELTA;
    g_bind.room = (BindRoom(*)(uint8_t *, uint32_t, uint32_t))(uintptr_t)(main_at + BIND_ROOM);
    g_bind.align = (const uint32_t *)(uintptr_t)(main_at + BIND_ALIGN_AT);
    uint64_t table = 0, consts = 0;
    if (!o2n_hook_install_wrap_at(img, text_size, at, t, BIND_TABLE + BIND_DELTA, (uint64_t)(uintptr_t)bind_table_in, &table, err,
                                  errsz)) {
        return false;
    }
    g_bind.table = (void (*)(uint8_t *, uint32_t, uint32_t, uint32_t))(uintptr_t)table;
    if (!o2n_hook_install_wrap_at(img, text_size, at, t, BIND_CONSTS + BIND_DELTA, (uint64_t)(uintptr_t)bind_consts_in, &consts,
                                  err, errsz)) {
        return false; /* the tables' is in: g_o2n_bind_on stays 0, and it passes everything on */
    }
    g_bind.consts = (void (*)(uint8_t *, uint8_t *, const uint8_t *, uint32_t))(uintptr_t)consts;
    g_o2n_bind_on = on;
    g_cut_pp = main_at + CUT_VALUE_AT;
    extern bool o2n_nvn_ms_whole; /* nvn_state.c */
    o2n_nvn_ms_whole = true;
    return true;
}

static void put_buffer(O2nNvnCmd *c, uint32_t op, int st, int i, uint64_t a, size_t n)
{
    static bool noted[3];
    if (op == OP_UBO && (i == 0 || i == (int)O2N_PACK_SRV_UBO)) {
        book_forget(c, (uint32_t)st, (uint32_t)i); /* (sf184) */
    }
    if (op == OP_UBO && (g_o2n_keep_on & 2u) && i != (int)O2N_PACK_SRV_UBO && (uint32_t)i < 16u && (uint32_t)st < NVN_STAGES && c->recording) {
        BindBook *b = book_open(c);
        uint64_t *u = b ? b->ubo[st][i] : NULL;
        if (u && u[0] == a && u[1] == (uint64_t)n + 1u) {
            g_o2n_cut_n[O2N_CUTC_UBO]++;
            return;
        }
        if (u) {
            u[0] = a;
            u[1] = (uint64_t)n + 1u;
        }
    }
    RecBuffer *r = PUT(c, op, RecBuffer);
    if (!r) {
        return;
    }
    uint32_t k = op == OP_UBO ? 0 : op == OP_SSBO ? 1 : 2;
    static const char *const what[3] = {"uniform buffer bind", "storage buffer bind",
                                        "vertex buffer bind"};
    r->stage = (uint32_t)st;
    r->slot = (uint32_t)i;
    r->addr = game_buf_addr(a, n, what[k], &noted[k]);
    r->size = n;
    if (op == OP_UBO && i == (int)O2N_PACK_SRV_UBO && r->addr) {
        srv_snap(c, (uint32_t)st, r->addr, n);
    } else if (op == OP_UBO && r->addr && __atomic_load_n(&g_nvn_ubo_snap, __ATOMIC_RELAXED)) {
        const uint64_t ua = r->addr;
        ubo_snap(c, (uint32_t)st, (uint32_t)i, ua, n);
    }
}

static void nvnCommandBufferBindUniformBuffer(O2nNvnCmd *c, int st, int i, uint64_t a, size_t n)
{
    put_buffer(c, OP_UBO, st, i, a, n);
}

static void nvnCommandBufferBindStorageBuffer(O2nNvnCmd *c, int st, int i, uint64_t a, size_t n)
{
    put_buffer(c, OP_SSBO, st, i, a, n);
}

static void nvnCommandBufferBindVertexBuffer(O2nNvnCmd *c, int i, uint64_t a, size_t n)
{
    put_buffer(c, OP_VBUF, 0, i, a, n);
}

static void put_handle(O2nNvnCmd *c, uint32_t op, int st, int i, uint64_t h)
{
    RecHandle *r = PUT(c, op, RecHandle);
    if (!r) {
        return;
    }
    r->stage = (uint32_t)st;
    r->slot = (uint32_t)i;
    r->handle = h;
}

static void nvnCommandBufferBindTexture(O2nNvnCmd *c, int st, int i, uint64_t h)
{
    put_handle(c, OP_TEXTURE, st, i, h);
}

static void nvnCommandBufferBindImage(O2nNvnCmd *c, int st, int i, uint64_t h)
{
    put_handle(c, OP_IMAGE, st, i, h);
}

static void put_words(O2nNvnCmd *c, uint32_t op, int n, const void *w, uint32_t per)
{
    if (n < 0 || n > 32) {
        return;
    }
    RecWords *r = o2n_nvn_cmd_put(c, op, 8 + (uint32_t)n * per * 4);
    if (!r) {
        return;
    }
    r->n = (uint32_t)n;
    r->reserved = 0;
    if (n) {
        o2n_memcpy(r->words, w, (size_t)n * per * 4);
    }
}

static void nvnCommandBufferBindVertexAttribState(O2nNvnCmd *c, int n,
                                                  const NvnVertexAttribState *s)
{
    put_words(c, OP_VATTRIB, n, s, 1);
}

static void nvnCommandBufferBindVertexStreamState(O2nNvnCmd *c, int n,
                                                  const NvnVertexStreamState *s)
{
    put_words(c, OP_VSTREAM, n, s, 2);
}

static void nvnCommandBufferBindBlendState(O2nNvnCmd *c, const NvnBlendState *s)
{
    put_words(c, OP_BLEND, 1, s, 2);
}

static void nvnCommandBufferBindColorState(O2nNvnCmd *c, const NvnColorState *s)
{
    put_words(c, OP_COLOR, 1, s, 1);
}

static void nvnCommandBufferBindChannelMaskState(O2nNvnCmd *c, const NvnChannelMaskState *s)
{
    put_words(c, OP_CHMASK, 1, s, 1);
}

static void nvnCommandBufferBindDepthStencilState(O2nNvnCmd *c, const NvnDepthStencilState *s)
{
    put_words(c, OP_DEPTH_STENCIL, 1, s, 2);
}

static void nvnCommandBufferBindPolygonState(O2nNvnCmd *c, const NvnPolygonState *s)
{
    put_words(c, OP_POLYGON, 1, s, 1);
}

static void nvnCommandBufferBindMultisampleState(O2nNvnCmd *c, const NvnMultisampleState *s)
{
    put_words(c, OP_MULTISAMPLE, 1, s, 2);
}

static void put_pool(O2nNvnCmd *c, uint32_t op, const NvnDescPool *dp)
{
    if (!dp || dp->magic != NVN_DPOOL_MAGIC) {
        ONCE("NVN: binding an uninitialized texture or sampler pool");
        return;
    }
    /* 32-byte descriptors (texture and sampler alike). */
    uint64_t gpu =
        data_addr(dp->pool, dp->off, (uint64_t)(dp->n > 0 ? dp->n : 1) * 32u, false);
    RecPool *r = PUT(c, op, RecPool);
    if (!r) {
        return;
    }
    r->addr = gpu;
    r->n = (uint32_t)dp->n;
    r->reserved = 0;
}

static void nvnCommandBufferSetTexturePool(O2nNvnCmd *c, const NvnDescPool *p)
{
    put_pool(c, OP_TEX_POOL, p);
}

static void nvnCommandBufferSetSamplerPool(O2nNvnCmd *c, const NvnDescPool *p)
{
    put_pool(c, OP_SAMP_POOL, p);
}

static void put_draw(O2nNvnCmd *c, int pr, int first, int n, int bi, int inst)
{
    RecDraw *r = PUT(c, OP_DRAW, RecDraw);
    if (!r) {
        return;
    }
    r->prim = (uint32_t)pr;
    r->first = (uint32_t)first;
    r->count = (uint32_t)n;
    r->base_instance = (uint32_t)bi;
    r->instances = (uint32_t)inst;
    r->reserved = 0;
}

static void nvnCommandBufferDrawArrays(O2nNvnCmd *c, int pr, int first, int n)
{
    put_draw(c, pr, first, n, 0, 1);
    cut_ask(c, n);
}

static void nvnCommandBufferDrawArraysInstanced(O2nNvnCmd *c, int pr, int first, int n, int bi,
                                                int inst)
{
    put_draw(c, pr, first, n, bi, inst);
    cut_ask(c, n);
}

/* Bytes per index of NVN index type it (unsigned byte, short, int). */
static uint64_t idx_size(int it)
{
    return it == 0 ? 1 : it == 1 ? 2 : 4;
}

/* The index bytes from ib that indexed draws whose arguments lie at the
   game's address ind (nd of them, stride apart: count, instance count,
   first index, ...) read, from the arguments as the CPU sees them now; 1
   when they cannot be read here or name bytes no pool holds whole. The GPU
   may write the arguments later (a culling pass sets the instance counts;
   in one title the index counts were already there). */
static uint64_t ind_idx_bytes(uint64_t ib, uint64_t ind, int it, uint32_t nd, uint64_t stride)
{
    uint64_t off = 0, hi = 0;
    bool cross;
    if (!cpu_grain_hit(ind) || gpu_given(ind)) {
        return 1; /* a GPU address: its bytes are not at that number on the CPU */
    }
    uint32_t slot = cpu_pool(ind, (nd - 1) * stride + 12, &off, &cross);
    if (!slot || (g_nvn.pools[slot - 1].flags & NVN_POOL_CPU_NO_ACCESS)) {
        return 1;
    }
    for (uint32_t i = 0; i < nd; i++) {
        const volatile uint32_t *w = (const volatile uint32_t *)(uintptr_t)(ind + i * stride);
        uint64_t end = ((uint64_t)w[2] + w[0]) * idx_size(it);
        hi = end > hi ? end : hi;
    }
    if (!hi || !cpu_pool(ib, hi, &off, &cross)) {
        return 1;
    }
    return hi;
}

static void put_draw_idx(O2nNvnCmd *c, int pr, int it, int n, uint64_t ib, int bv, int bi,
                         int inst)
{
    static bool noted;
    RecDrawIdx *r = PUT(c, OP_DRAW_IDX, RecDrawIdx);
    if (!r) {
        return;
    }
    /* Over all the indices the draw reads: the GPU block picked for its
       first byte alone can end before the last index (one title's
       track surface: its index buffer ran past such a block, and the piece
       of track nearest the camera was missing). */
    ib = game_idx_addr(ib, n > 0 ? (uint64_t)n * idx_size(it) : 1,
                       "indexed draw's index buffer", &noted);
    r->prim = (uint32_t)pr;
    r->type = (uint32_t)it;
    r->count = (uint32_t)n;
    r->base_vertex = bv;
    r->base_instance = (uint32_t)bi;
    r->instances = (uint32_t)inst;
    r->ib = ib;
}

static void nvnCommandBufferDrawElements(O2nNvnCmd *c, int pr, int it, int n, uint64_t ib)
{
    put_draw_idx(c, pr, it, n, ib, 0, 0, 1);
}

static void nvnCommandBufferDrawElementsBaseVertex(O2nNvnCmd *c, int pr, int it, int n,
                                                   uint64_t ib, int bv)
{
    put_draw_idx(c, pr, it, n, ib, bv, 0, 1);
    cut_ask(c, n);
}

static void nvnCommandBufferDrawElementsInstanced(O2nNvnCmd *c, int pr, int it, int n,
                                                  uint64_t ib, int bv, int bi, int inst)
{
    put_draw_idx(c, pr, it, n, ib, bv, bi, inst);
    cut_ask(c, n);
}

static bool g_noted_ind, g_noted_ind_ib;

static void nvnCommandBufferDrawArraysIndirect(O2nNvnCmd *c, int pr, uint64_t ind)
{
    RecDrawIndirect *r = PUT(c, OP_DRAW_INDIRECT, RecDrawIndirect);
    if (r) {
        r->prim = (uint32_t)pr;
        r->type = 0;
        r->ib = 0;
        r->indirect = game_buf_addr(ind, 16, "indirect draw's arguments", &g_noted_ind);
    }
}

static void nvnCommandBufferDrawElementsIndirect(O2nNvnCmd *c, int pr, int it, uint64_t ib,
                                                 uint64_t ind)
{
    RecDrawIndirect *r = PUT(c, OP_DRAW_IDX_INDIRECT, RecDrawIndirect);
    if (r) {
        r->prim = (uint32_t)pr;
        r->type = (uint32_t)it;
        r->ib = game_idx_addr(ib, ind_idx_bytes(ib, ind, it, 1, 20),
                              "indirect draw's index buffer", &g_noted_ind_ib);
        r->indirect = game_buf_addr(ind, 20, "indirect draw's arguments", &g_noted_ind);
    }
}

static void nvnCommandBufferDispatchCompute(O2nNvnCmd *c, int x, int y, int z)
{
    RecWords *r = o2n_nvn_cmd_put(c, OP_DISPATCH, 8 + 12);
    if (r) {
        r->n = 3;
        r->words[0] = (uint32_t)x;
        r->words[1] = (uint32_t)y;
        r->words[2] = (uint32_t)z;
    }
}

static void nvnCommandBufferBarrier(O2nNvnCmd *c, int bits)
{
    RecWords *r = o2n_nvn_cmd_put(c, OP_BARRIER, 8 + 4);
    if (r) {
        r->n = 1;
        r->words[0] = (uint32_t)bits;
    }
}

static void nvnCommandBufferFenceSync(O2nNvnCmd *c, NvnSync *s, int cond, int flags)
{
    (void)cond;
    (void)flags;
    uint32_t slot = sync_slot(s);
    book_fence(c); /* (sf370) */
    RecWords *r = o2n_nvn_cmd_put(c, OP_FENCE, 8 + 4);
    if (r) {
        r->n = 1;
        r->words[0] = slot;
        if (slot) {
            /* P3R fork: pending until the replay runs it (nvn_dk.c o2n_nvn_serve_early). */
            __atomic_add_fetch(&g_nvn.syncs[slot - 1].cb_posted, 1, __ATOMIC_RELEASE);
        }
    }
}

static void nvnCommandBufferWaitSync(O2nNvnCmd *c, const NvnSync *s)
{
    uint32_t slot = sync_slot(s);
    RecWords *r = o2n_nvn_cmd_put(c, OP_WAIT, 8 + 4);
    if (r) {
        r->n = 1;
        r->words[0] = slot;
    }
}

/* The bytes a copy between a buffer and region rg of texture t touches in
   the buffer (o2n_copy_extent): the copy strides, or the region packed. 0
   when the format has no image format. */
static uint64_t t2b_bytes(const NvnTex *t, const NvnCopyRegion *rg, int64_t row, int64_t image)
{
    const O2nNvnFormat *nf = t && t->magic == NVN_TEX_MAGIC ? o2n_nvn_format(t->format) : NULL;
    uint32_t bw = 0, bh = 0;
    uint32_t bpb = nf ? o2n_dk_format_block(nf->image, &bw, &bh) : 0;
    return rg ? o2n_copy_extent(rg->width, rg->height, rg->depth, bw, bh, bpb, row, image) : 0;
}

static void nvnCommandBufferCopyBufferToBuffer(O2nNvnCmd *c, uint64_t src, uint64_t dst, size_t n,
                                               int flags)
{
    static bool noted_src, noted_dst;
    src = game_buf_addr(src, n, "CopyBufferToBuffer source", &noted_src);
    dst = game_buf_addr(dst, n, "CopyBufferToBuffer destination", &noted_dst);
    pkg_copy(dst, n);
    raw_copy(dst, n);
    RecCopyBuf *r = PUT(c, OP_COPY_BUF, RecCopyBuf);
    if (r) {
        r->src = src;
        r->dst = dst;
        r->size = n;
        r->flags = (uint32_t)flags;
        r->reserved = 0;
    }
}

/* P3R fork: writes into cube map array textures (the reflection captures: cubes past the first read as noise in
   the draw dumps, exp117), logged with their view and region: copies, WriteTexels, colour target binds and image
   registrations, the first 400 (and 120 for plain cube maps). */
static uint32_t g_cubew_lines, g_cubew_cube_lines;

/* P3R fork (sf19): the frame's writes into cube maps and cube map arrays, for one line at the present of a frame
   with many of them (capw_frame_log, diagnostics on): buffer-to-texture copies (the cooked reflection captures of a
   level that just arrived), texture-to-texture copies with their destinations (a sky light capture's filtered faces
   going into the light's texture) and colour target binds or other writes. Tells a level's arrival from a
   RecaptureSky without a draw dump (the 100-177 ms frames in the school, exp135). */
#define CAPW_DST 8u
static uint32_t g_capw_b2t, g_capw_t2t, g_capw_other, g_capw_ndst;
static uint32_t g_capw_dst[CAPW_DST];

static void capw_count(const char *what, const NvnTex *t)
{
    if (what[0] == 'b') {
        __atomic_add_fetch(&g_capw_b2t, 1, __ATOMIC_RELAXED);
    } else if (what[0] == 't') {
        __atomic_add_fetch(&g_capw_t2t, 1, __ATOMIC_RELAXED);
        uint32_t n = __atomic_load_n(&g_capw_ndst, __ATOMIC_RELAXED);
        for (uint32_t i = 0; i < n && i < CAPW_DST; i++) {
            if (g_capw_dst[i] == t->slot) {
                return;
            }
        }
        if (n < CAPW_DST) {
            g_capw_dst[n] = t->slot;
            __atomic_store_n(&g_capw_ndst, n + 1, __ATOMIC_RELAXED);
        }
    } else {
        __atomic_add_fetch(&g_capw_other, 1, __ATOMIC_RELAXED);
    }
}

static void capw_frame_log(uint64_t present)
{
    const uint32_t b = __atomic_exchange_n(&g_capw_b2t, 0, __ATOMIC_RELAXED);
    const uint32_t c = __atomic_exchange_n(&g_capw_t2t, 0, __ATOMIC_RELAXED);
    const uint32_t o = __atomic_exchange_n(&g_capw_other, 0, __ATOMIC_RELAXED);
    const uint32_t n = __atomic_exchange_n(&g_capw_ndst, 0, __ATOMIC_RELAXED);
    if (!g_o2n_gfx.diagnostics || (b < 6 && c < 6)) {
        return;
    }
    char dst[CAPW_DST * 12 + 4];
    size_t at = 0;
    dst[0] = '\0';
    for (uint32_t i = 0; i < n && i < CAPW_DST && at + 12 < sizeof(dst); i++) {
        at += (size_t)o2n_snprintf(dst + at, sizeof(dst) - at, "%s%u", i ? " " : "", g_capw_dst[i]);
    }
    O2N_INFO("NVN: cube writes in the frame before present %lu: %u buffer-to-texture copies (a level's reflection "
             "captures), %u texture-to-texture copies into tex %s, %u target binds or other writes",
             (unsigned long)present, b, c, n ? dst : "-", o);
}

static void cubew_note(const char *what, const NvnTex *t, const NvnView *v, const NvnCopyRegion *r)
{
    if (!t || t->magic != NVN_TEX_MAGIC ||
        (t->target != NVN_TARGET_CUBEMAP_ARRAY && t->target != NVN_TARGET_CUBEMAP)) {
        return;
    }
    capw_count(what, t);
    uint32_t *lines = t->target == NVN_TARGET_CUBEMAP ? &g_cubew_cube_lines : &g_cubew_lines;
    if (*lines >= (t->target == NVN_TARGET_CUBEMAP ? 120u : 400u)) {
        return;
    }
    (*lines)++;
    O2N_INFO("NVN: cubew %s into tex %u (%dx%d depth %d, levels %d, format 0x%x): view set 0x%x target %u layer %u+%u "
             "level %u+%u; region %d,%d,%d %dx%dx%d",
             what, t->slot, t->width, t->height, t->depth, t->levels, t->format, v ? v->set : 0u, v ? v->target : 0u,
             v ? v->min_layer : 0u, v ? v->nlayers : 0u, v ? v->base_level : 0u, v ? v->nlevels : 0u,
             r ? r->x : 0, r ? r->y : 0, r ? r->z : 0, r ? r->width : 0, r ? r->height : 0, r ? r->depth : 0);
}

static void nvnCommandBufferCopyBufferToTexture(O2nNvnCmd *c, uint64_t src, const NvnTex *t,
                                                const NvnView *v, const NvnCopyRegion *rg,
                                                int flags)
{
    static bool noted;
    src = game_buf_addr(src, t2b_bytes(t, rg, c->copy_row, c->copy_image),
                        "CopyBufferToTexture source", &noted);
    pkg_tex_write(t, v, rg, "a GPU buffer-to-texture copy");
    cubew_note("buffer-to-texture copy", t, v, rg);
    RecCopyB2T *r = PUT(c, OP_COPY_B2T, RecCopyB2T);
    if (!r) {
        return;
    }
    r->src = src;
    r->row = c->copy_row;
    r->image = c->copy_image;
    target(&r->dst, t, v);
    o2n_memcpy(&r->r, rg, sizeof(r->r));
    r->flags = (uint32_t)flags;
}

/* A texture-to-texture copy record; mark: REC_T2T_* (who made it). */
static void t2t_put(O2nNvnCmd *c, const NvnTex *s, const NvnView *sv, const NvnCopyRegion *sr,
                    const NvnTex *d, const NvnView *dv, const NvnCopyRegion *dr, int flags,
                    uint32_t mark)
{
    late_source(s, sv); /* (sf192) */
    pkg_tex_write(d, dv, dr, "a GPU texture-to-texture copy");
    cubew_note("texture-to-texture copy", d, dv, dr);
    RecCopyT2T *r = PUT(c, OP_COPY_T2T, RecCopyT2T);
    if (!r) {
        return;
    }
    target(&r->src, s, sv);
    target(&r->dst, d, dv);
    o2n_memcpy(&r->sr, sr, sizeof(r->sr));
    o2n_memcpy(&r->dr, dr, sizeof(r->dr));
    r->flags = (uint32_t)flags;
    r->mark = mark;
}

static void nvnCommandBufferCopyTextureToTexture(O2nNvnCmd *c, const NvnTex *s,
                                                 const NvnView *sv, const NvnCopyRegion *sr,
                                                 const NvnTex *d, const NvnView *dv,
                                                 const NvnCopyRegion *dr, int flags)
{
    t2t_put(c, s, sv, sr, d, dv, dr, flags, REC_T2T_COPY);
}

static void nvnCommandBufferCopyTextureToBuffer(O2nNvnCmd *c, const NvnTex *t, const NvnView *v,
                                                const NvnCopyRegion *rg, uint64_t dst, int flags)
{
    uint64_t n = t2b_bytes(t, rg, c->copy_row, c->copy_image);
    late_source(t, v); /* (sf192) */
    static bool noted;
    dst = game_buf_addr(dst, n, "CopyTextureToBuffer destination", &noted);
    if (n) {
        pkg_copy(dst, n);
        raw_copy(dst, n);
    }
    RecCopyT2B *r = PUT(c, OP_COPY_T2B, RecCopyT2B);
    if (!r) {
        return;
    }
    target(&r->src, t, v);
    o2n_memcpy(&r->r, rg, sizeof(r->r));
    r->flags = (uint32_t)flags;
    r->reserved = 0;
    r->dst = dst;
    r->row = c->copy_row;
    r->image = c->copy_image;
}

static void put2(O2nNvnCmd *c, uint32_t op, uint32_t a, uint32_t b, uint32_t d)
{
    RecWords *r = o2n_nvn_cmd_put(c, op, 8 + 12);
    if (r) {
        r->n = 3;
        r->words[0] = a;
        r->words[1] = b;
        r->words[2] = d;
    }
}

static void nvnCommandBufferSetPrimitiveRestart(O2nNvnCmd *c, uint32_t en, int idx)
{
    put2(c, OP_PRIM_RESTART, en, (uint32_t)idx, 0);
}

static void nvnCommandBufferSetPatchSize(O2nNvnCmd *c, int n)
{
    put2(c, OP_PATCH_SIZE, (uint32_t)n, 0, 0);
}

static void nvnCommandBufferSetRasterizerDiscard(O2nNvnCmd *c, uint32_t en)
{
    put2(c, OP_RAST_DISCARD, en, 0, 0);
}

static void nvnCommandBufferSetDepthBounds(O2nNvnCmd *c, uint32_t en, float n, float f)
{
    union {
        float f;
        uint32_t u;
    } a = {n}, b = {f};
    put2(c, OP_DEPTH_BOUNDS, (en & 0xFFu) != 0, a.u, b.u); /* NVNboolean: low byte */
}

/* Tiled cache (binning) control: recorded; the replay passes the action on
   only with gpu_tiled_cache (nvn_dk.c tc_action). Word 0: 0 an action
   (NVNtiledCacheAction in word 1), 1 a tile size (width, height). */
static void nvnCommandBufferSetTiledCacheAction(O2nNvnCmd *c, int action)
{
    put2(c, OP_TILED_CACHE, 0, (uint32_t)action, 0);
}

static void nvnCommandBufferSetTiledCacheTileSize(O2nNvnCmd *c, int w, int h)
{
    put2(c, OP_TILED_CACHE, 1, (uint32_t)w, (uint32_t)h);
}

static void nvnCommandBufferSetPolygonOffsetClamp(O2nNvnCmd *c, float fa, float un, float cl)
{
    union {
        float f;
        uint32_t u;
    } a = {fa}, b = {un}, d = {cl};
    put2(c, OP_POLY_OFFSET, a.u, b.u, d.u);
}

/* OP_STENCIL: words = {what (0 mask, 1 ref, 2 value mask), face, value} */
static void nvnCommandBufferSetStencilMask(O2nNvnCmd *c, int face, int m)
{
    put2(c, OP_STENCIL, 0, (uint32_t)face, (uint32_t)m);
}

static void nvnCommandBufferSetStencilRef(O2nNvnCmd *c, int face, int v)
{
    put2(c, OP_STENCIL, 1, (uint32_t)face, (uint32_t)v);
}

static void nvnCommandBufferSetStencilValueMask(O2nNvnCmd *c, int face, int m)
{
    put2(c, OP_STENCIL, 2, (uint32_t)face, (uint32_t)m);
}

static void nvnCommandBufferReportCounter(O2nNvnCmd *c, int type, uint64_t addr)
{
    static bool noted;
    RecBuffer *r = PUT(c, OP_COUNTER, RecBuffer);
    if (r) {
        r->stage = (uint32_t)type;
        r->slot = 0;
        r->addr = game_buf_addr(addr, 16, "ReportCounter destination", &noted);
        r->size = 0;
    }
}

/* The same record with slot 1: reset the counter instead of reporting it. */
static void nvnCommandBufferResetCounter(O2nNvnCmd *c, int type)
{
    RecBuffer *r = PUT(c, OP_COUNTER, RecBuffer);
    if (r) {
        r->stage = (uint32_t)type;
        r->slot = 1;
        r->addr = 0;
        r->size = 0;
    }
}

static void unsupported(O2nNvnCmd *c, uint32_t what)
{
    put2(c, OP_UNSUPPORTED, what, 0, 0);
}


static void nvnCommandBufferBeginTransformFeedback(O2nNvnCmd *c, uint64_t a)
{
    (void)a;
    unsupported(c, U_XFB_BEGIN);
}

static void nvnCommandBufferEndTransformFeedback(O2nNvnCmd *c, uint64_t a)
{
    (void)a;
    unsupported(c, U_XFB_END);
}

static void nvnCommandBufferBindTransformFeedbackBuffer(O2nNvnCmd *c, int i, uint64_t a, size_t n)
{
    (void)i;
    (void)a;
    (void)n;
    unsupported(c, U_XFB_BIND);
}

static void nvnCommandBufferDrawTransformFeedback(O2nNvnCmd *c, int m, uint64_t a)
{
    (void)m;
    (void)a;
    unsupported(c, U_XFB_DRAW);
}

/* --- more command buffer commands -------------------------------------------------------- */

/* NVNbufferRange */
typedef struct {
    uint64_t addr, size;
} NvnBufferRange;

#define NB(x) (((uint32_t)(x) & 0xFFu) != 0)

static void nvnCommandBufferBindUniformBuffers(O2nNvnCmd *c, int st, int first, int n,
                                               const NvnBufferRange *r)
{
    for (int i = 0; r && i < n; i++) {
        put_buffer(c, OP_UBO, st, first + i, r[i].addr, (size_t)r[i].size);
    }
}

static void nvnCommandBufferBindStorageBuffers(O2nNvnCmd *c, int st, int first, int n,
                                               const NvnBufferRange *r)
{
    for (int i = 0; r && i < n; i++) {
        put_buffer(c, OP_SSBO, st, first + i, r[i].addr, (size_t)r[i].size);
    }
}

static void nvnCommandBufferBindVertexBuffers(O2nNvnCmd *c, int first, int n,
                                              const NvnBufferRange *r)
{
    for (int i = 0; r && i < n; i++) {
        put_buffer(c, OP_VBUF, 0, first + i, r[i].addr, (size_t)r[i].size);
    }
}

static void nvnCommandBufferBindTextures(O2nNvnCmd *c, int st, int first, int n, const uint64_t *h)
{
    for (int i = 0; h && i < n; i++) {
        put_handle(c, OP_TEXTURE, st, first + i, h[i]);
    }
}

static void nvnCommandBufferBindImages(O2nNvnCmd *c, int st, int first, int n, const uint64_t *h)
{
    for (int i = 0; h && i < n; i++) {
        put_handle(c, OP_IMAGE, st, first + i, h[i]);
    }
}

static void nvnCommandBufferBindTransformFeedbackBuffers(O2nNvnCmd *c, int first, int n,
                                                         const NvnBufferRange *r)
{
    (void)first;
    (void)n;
    (void)r;
    unsupported(c, U_XFB_BIND);
}

static void nvnCommandBufferPauseTransformFeedback(O2nNvnCmd *c, uint64_t a)
{
    (void)a;
    unsupported(c, U_XFB_PAUSE);
}

static void nvnCommandBufferResumeTransformFeedback(O2nNvnCmd *c, uint64_t a)
{
    (void)a;
    unsupported(c, U_XFB_RESUME);
}

/* Separate textures and samplers: the replay keeps them as the driver keeps
   them, in its bank 2 tables (nvn_dk.c c2_word), and makes a shader's
   handles from those where the shader pairs them. */
static void nvnCommandBufferBindSeparateTexture(O2nNvnCmd *c, int st, int i, uint64_t h)
{
    put_handle(c, OP_SEP_TEXTURE, st, i, h);
}

static void nvnCommandBufferBindSeparateSampler(O2nNvnCmd *c, int st, int i, uint64_t h)
{
    put_handle(c, OP_SEP_SAMPLER, st, i, h);
}

static void nvnCommandBufferBindSeparateTextures(O2nNvnCmd *c, int st, int first, int n,
                                                 const uint64_t *h)
{
    for (int i = 0; h && i < n; i++) {
        put_handle(c, OP_SEP_TEXTURE, st, first + i, h[i]);
    }
}

static void nvnCommandBufferBindSeparateSamplers(O2nNvnCmd *c, int st, int first, int n,
                                                 const uint64_t *h)
{
    for (int i = 0; h && i < n; i++) {
        put_handle(c, OP_SEP_SAMPLER, st, first + i, h[i]);
    }
}

static void nvnCommandBufferDrawTexture(O2nNvnCmd *c, uint64_t h, const float *dst,
                                        const float *src)
{
    (void)h;
    (void)dst;
    (void)src;
    unsupported(c, U_DRAW_TEXTURE);
}

static void nvnCommandBufferSetProgramSubroutines(O2nNvnCmd *c, const NvnProg *p, int st,
                                                  int first, int n, const int *v)
{
    (void)p;
    (void)st;
    (void)first;
    (void)n;
    (void)v;
    unsupported(c, U_SUBROUTINES);
}

/* An OP_STATE record: kind, then n words. */
static void put_state(O2nNvnCmd *c, uint32_t kind, int n, const void *v)
{
    if (n < 0 || n > 31) {
        return;
    }
    RecWords *r = o2n_nvn_cmd_put(c, OP_STATE, 8 + 4 + (uint32_t)n * 4);
    if (!r) {
        return;
    }
    r->n = (uint32_t)n + 1;
    r->reserved = 0;
    r->words[0] = kind;
    if (n) {
        o2n_memcpy(&r->words[1], v, (size_t)n * 4);
    }
}

static void put_state1(O2nNvnCmd *c, uint32_t kind, uint32_t v)
{
    put_state(c, kind, 1, &v);
}

static void put_statef(O2nNvnCmd *c, uint32_t kind, float f)
{
    put_state(c, kind, 1, &f);
}

static void nvnCommandBufferSetAlphaRef(O2nNvnCmd *c, float ref)
{
    put_statef(c, ST_ALPHA_REF, ref);
}

static void nvnCommandBufferSetBlendColor(O2nNvnCmd *c, const float *rgba)
{
    if (rgba) {
        put_state(c, ST_BLEND_COLOR, 4, rgba);
    }
}

static void nvnCommandBufferSetLineWidth(O2nNvnCmd *c, float w)
{
    put_statef(c, ST_LINE_WIDTH, w);
}

static void nvnCommandBufferSetPointSize(O2nNvnCmd *c, float s)
{
    put_statef(c, ST_POINT_SIZE, s);
}

static void nvnCommandBufferSetSampleMask(O2nNvnCmd *c, int m)
{
    put_state1(c, ST_SAMPLE_MASK, (uint32_t)m);
}

static void nvnCommandBufferSetConservativeRasterEnable(O2nNvnCmd *c, uint32_t e)
{
    put_state1(c, ST_CONSERVATIVE, NB(e));
}

static void nvnCommandBufferSetConservativeRasterDilate(O2nNvnCmd *c, float d)
{
    put_statef(c, ST_DILATE, d);
}

static void nvnCommandBufferSetSubpixelPrecisionBias(O2nNvnCmd *c, int x, int y)
{
    uint32_t v[2] = {(uint32_t)x, (uint32_t)y};
    put_state(c, ST_SUBPIXEL_BIAS, 2, v);
}

static void nvnCommandBufferSetDepthClamp(O2nNvnCmd *c, uint32_t e)
{
    put_state1(c, ST_DEPTH_CLAMP, NB(e));
}

/* NVN2: which vertex of a primitive gives its flat-shaded values, 0 the
   first, 1 the last. The console's driver writes the mode into the 3D
   class's SET_PROVOKING_VERTEX (method 0x1684; nxnative, from one title's
   SDK), the same encoding as deko3d's DkProvokingVertex, which keeps it in
   the rasterizer state (nvn_dk.c rast_bind). Before, the call did nothing
   and every draw took the polygon state's vertex. */
static void nvnCommandBufferSetProvokingVertexMode(O2nNvnCmd *c, int mode)
{
    NOTE_ONCE("NVN: SetProvokingVertexMode %d (the %s vertex) first set", mode,
              mode ? "last" : "first");
    put_state1(c, ST_PROVOKING, mode != 0);
}

static void nvnCommandBufferSetOuterTessellationLevels(O2nNvnCmd *c, const float *l)
{
    if (l) {
        put_state(c, ST_TESS_OUTER, 4, l);
    }
}

static void nvnCommandBufferSetInnerTessellationLevels(O2nNvnCmd *c, const float *l)
{
    if (l) {
        put_state(c, ST_TESS_INNER, 2, l);
    }
}

static void nvnCommandBufferBindCoverageModulationTable(O2nNvnCmd *c, const float *t)
{
    if (t) {
        put_state(c, ST_COVERAGE_TABLE, 16, t);
    }
}

/* NVNviewportSwizzle: x, y, z, w per viewport, the values deko3d's. */
static void nvnCommandBufferSetViewportSwizzles(O2nNvnCmd *c, int first, int n, const int *sw)
{
    if (first < 0 || n <= 0 || first + n > 16 || !sw) {
        return;
    }
    uint32_t v[2 + 16];
    v[0] = (uint32_t)first;
    v[1] = (uint32_t)n;
    for (int i = 0; i < n; i++) {
        v[2 + i] = (uint32_t)(sw[4 * i] & 7) | (uint32_t)(sw[4 * i + 1] & 7) << 8 |
                   (uint32_t)(sw[4 * i + 2] & 7) << 16 | (uint32_t)(sw[4 * i + 3] & 7) << 24;
    }
    put_state(c, ST_VIEWPORT_SWIZZLE, 2 + n, v);
}

static void nvnCommandBufferSetRenderEnable(O2nNvnCmd *c, uint32_t e)
{
    put_state1(c, ST_RENDER_ENABLE, NB(e));
}

/* Draws while the 64-bit values at a and a + 16 (two counter reports) are
   equal (mode 0) or not equal (mode 1): the 3D engine's render condition
   (nvn_dk.c ST_RENDER_COND). The Switch 1 driver writes the same: address
   and mode 3 or 4 at method 0x554, nothing for other modes. SetRenderEnable
   takes it off. */
static void nvnCommandBufferSetRenderEnableConditional(O2nNvnCmd *c, int mode, uint64_t a)
{
    static bool noted;
    uint64_t g = game_buf_addr(a, 32, "conditional render's counters", &noted);
    if (!g || (mode != 0 && mode != 1)) {
        unsupported(c, U_CONDITIONAL);
        return;
    }
    NOTE_ONCE("NVN: SetRenderEnableConditional first set: mode %d (draw while the counters "
              "are %s), counters at 0x%lx, GPU 0x%lx",
              mode, mode ? "not equal" : "equal", (unsigned long)a, (unsigned long)g);
    uint32_t v[3] = {(uint32_t)mode, (uint32_t)g, (uint32_t)(g >> 32)};
    put_state(c, ST_RENDER_COND, 3, v);
}

/* NVN2 (no prototypes known; modelled on SetRenderEnable and its
   conditional form). */
static void nvnCommandBufferSetComputeEnable(O2nNvnCmd *c, uint32_t e)
{
    put_state1(c, ST_COMPUTE_ENABLE, NB(e));
}

static void nvnCommandBufferSetCopyEnable(O2nNvnCmd *c, uint32_t e)
{
    put_state1(c, ST_COPY_ENABLE, NB(e));
}

static void nvnCommandBufferSetComputeEnableConditional(O2nNvnCmd *c, int mode, uint64_t a)
{
    (void)mode;
    (void)a;
    unsupported(c, U_CONDITIONAL);
}

static void nvnCommandBufferSetCopyEnableConditional(O2nNvnCmd *c, int mode, uint64_t a)
{
    (void)mode;
    (void)a;
    unsupported(c, U_CONDITIONAL);
}

static void nvnCommandBufferDiscardColor(O2nNvnCmd *c, int i)
{
    put_state1(c, ST_DISCARD_COLOR, (uint32_t)i);
}

static void nvnCommandBufferDiscardDepthStencil(O2nNvnCmd *c)
{
    put_state(c, ST_DISCARD_DS, 0, NULL);
}

static void nvnCommandBufferResolveDepthBuffer(O2nNvnCmd *c)
{
    put_state(c, ST_RESOLVE_DEPTH, 0, NULL);
}

/* The clear value goes to the GPU as raw words, read by the target's format:
   ClearColor's floats and these integers take the same record. */
static void nvnCommandBufferClearColori(O2nNvnCmd *c, int index, const int *rgba, int mask)
{
    if (rgba) {
        nvnCommandBufferClearColor(c, index, (const float *)rgba, mask);
    }
}

static void nvnCommandBufferClearColorui(O2nNvnCmd *c, int index, const uint32_t *rgba, int mask)
{
    if (rgba) {
        nvnCommandBufferClearColor(c, index, (const float *)rgba, mask);
    }
}

static void clear_tex(O2nNvnCmd *c, const NvnTex *t, const NvnView *v, const NvnCopyRegion *rg,
                      const void *rgba, int mask)
{
    if (!rg || !rgba) {
        return;
    }
    pkg_tex_write(t, NULL, NULL, "a texture clear");
    RecClearTex *r = PUT(c, OP_CLEAR_TEX, RecClearTex);
    if (!r) {
        return;
    }
    target(&r->dst, t, v);
    o2n_memcpy(&r->r, rg, sizeof(r->r));
    r->mask = (uint32_t)mask;
    r->reserved = 0;
    o2n_memcpy(r->rgba, rgba, 16);
}

static void nvnCommandBufferClearTexture(O2nNvnCmd *c, const NvnTex *t, const NvnView *v,
                                         const NvnCopyRegion *rg, const float *rgba, int mask)
{
    clear_tex(c, t, v, rg, rgba, mask);
}

static void nvnCommandBufferClearTexturei(O2nNvnCmd *c, const NvnTex *t, const NvnView *v,
                                          const NvnCopyRegion *rg, const int *rgba, int mask)
{
    clear_tex(c, t, v, rg, rgba, mask);
}

static void nvnCommandBufferClearTextureui(O2nNvnCmd *c, const NvnTex *t, const NvnView *v,
                                           const NvnCopyRegion *rg, const uint32_t *rgba, int mask)
{
    clear_tex(c, t, v, rg, rgba, mask);
}

static void nvnCommandBufferClearBuffer(O2nNvnCmd *c, uint64_t dst, size_t n, uint32_t value)
{
    static bool noted;
    dst = game_buf_addr(dst, n, "ClearBuffer destination", &noted);
    pkg_copy(dst, n);
    raw_copy(dst, n);
    RecClearBuf *r = PUT(c, OP_CLEAR_BUF, RecClearBuf);
    if (r) {
        r->dst = dst;
        r->size = n;
        r->value = value;
        r->reserved = 0;
    }
}

static void nvnCommandBufferDispatchComputeIndirect(O2nNvnCmd *c, uint64_t a)
{
    static bool noted;
    RecBuffer *r = PUT(c, OP_DISPATCH_INDIRECT, RecBuffer);
    if (r) {
        r->stage = NVN_STAGE_COMPUTE;
        r->slot = 0;
        r->addr = game_buf_addr(a, 12, "indirect dispatch's arguments", &noted);
        r->size = 12;
    }
}

static void nvnCommandBufferReportValue(O2nNvnCmd *c, uint32_t value, uint64_t a)
{
    static bool noted;
    RecBuffer *r = PUT(c, OP_REPORT_VALUE, RecBuffer);
    if (r) {
        r->stage = 0;
        r->slot = value;
        r->addr = game_buf_addr(a, 4, "ReportValue destination", &noted);
        r->size = 4;
    }
}

/* Inline update of a uniform buffer, ordered with the draws around it. A
   large update is split into records the recorder can hold. */
static void nvnCommandBufferUpdateUniformBuffer(O2nNvnCmd *c, uint64_t ubo, size_t ubo_size,
                                                int64_t off, size_t n, const void *data)
{
    if (!data || off < 0 || ubo_size > 0x10000 || (uint64_t)off + n > ubo_size) {
        ONCE("NVN: a uniform buffer update outside its buffer (offset 0x%lx, 0x%lx bytes, "
             "buffer 0x%lx); skipped",
             (unsigned long)off, (unsigned long)n, (unsigned long)ubo_size);
        return;
    }
    static bool noted;
    book_close(c); /* (sf184) it may write into what is bound */
    ubo = game_buf_addr(ubo, ubo_size, "UpdateUniformBuffer's buffer", &noted);
    const uint8_t *d = data;
    const size_t chunk = 0x7000; /* deko3d pushes at most 0x7FFC bytes at a time */
    for (size_t done = 0; done < n; done += chunk) {
        size_t k = n - done < chunk ? n - done : chunk;
        RecUpdateUbo *r = o2n_nvn_cmd_put(c, OP_UPDATE_UBO, sizeof(RecUpdateUbo) + (uint32_t)k);
        if (!r) {
            return;
        }
        r->ubo = ubo;
        r->ubo_size = (uint32_t)ubo_size;
        r->off = (uint32_t)((uint64_t)off + done);
        r->size = (uint32_t)k;
        r->reserved = 0;
        o2n_memcpy(r->data, d + done, k);
    }
}

static void resolve(O2nNvnCmd *c, const NvnTex *s, const NvnView *sv, const NvnTex *d,
                    const NvnView *dv)
{
    pkg_tex_write(d, NULL, NULL, "a multisample resolve");
    RecResolve *r = PUT(c, OP_RESOLVE, RecResolve);
    if (r) {
        target(&r->src, s, sv);
        target(&r->dst, d, dv);
    }
}

static void nvnCommandBufferDownsample(O2nNvnCmd *c, const NvnTex *s, const NvnTex *d)
{
    resolve(c, s, NULL, d, NULL);
}

static void nvnCommandBufferDownsampleTextureView(O2nNvnCmd *c, const NvnTex *s, const NvnView *sv,
                                                  const NvnTex *d, const NvnView *dv)
{
    resolve(c, s, sv, d, dv);
}

/* The tiled variants resolve inside the tiled cache on the console; here
   the same resolve, after the pass. */
static void nvnCommandBufferTiledDownsample(O2nNvnCmd *c, const NvnTex *s, const NvnTex *d)
{
    resolve(c, s, NULL, d, NULL);
}

static void nvnCommandBufferTiledDownsampleTextureView(O2nNvnCmd *c, const NvnTex *s,
                                                       const NvnView *sv, const NvnTex *d,
                                                       const NvnView *dv)
{
    resolve(c, s, sv, d, dv);
}

static void multi_draw(O2nNvnCmd *c, int pr, uint32_t type, uint64_t ib, uint64_t ind,
                       uint64_t count, int max, int64_t stride)
{
    static bool noted[3];
    RecMultiDraw *r = PUT(c, OP_MULTI_DRAW_COUNT, RecMultiDraw);
    if (r) {
        r->prim = (uint32_t)pr;
        r->type = type;
        /* type ~0: no index buffer (arrays); the index bytes from the first
           256 draws' arguments otherwise. */
        uint32_t nd = max > 0 ? (max < 256 ? (uint32_t)max : 256u) : 1u;
        r->ib = game_idx_addr(ib,
                              type == ~0u ? 1
                                          : ind_idx_bytes(ib, ind, (int)type, nd,
                                                          stride > 0 ? (uint64_t)stride : 20),
                              "multi-draw's index buffer", &noted[0]);
        r->indirect = game_buf_addr(ind, 16, "multi-draw's arguments", &noted[1]);
        r->count = game_buf_addr(count, 4, "multi-draw's count", &noted[2]);
        r->max = max > 0 ? (uint32_t)max : 0;
        r->stride = stride > 0 ? (uint32_t)stride : 0;
    }
}

static void nvnCommandBufferMultiDrawArraysIndirectCount(O2nNvnCmd *c, int pr, uint64_t ind,
                                                         uint64_t count, int max, int64_t stride)
{
    multi_draw(c, pr, ~0u, 0, ind, count, max, stride);
}

static void nvnCommandBufferMultiDrawElementsIndirectCount(O2nNvnCmd *c, int pr, int it,
                                                           uint64_t ib, uint64_t ind,
                                                           uint64_t count, int max, int64_t stride)
{
    multi_draw(c, pr, (uint32_t)it, ib, ind, count, max, stride);
}

/* NVNevent: a 32-bit value in a pool, signalled and waited for by the GPU
   (semaphores) or the CPU. */
static uint64_t event_gpu(const NvnEvent *e)
{
    if (!e || e->magic != NVN_EVENT_MAGIC) {
        ONCE("NVN: a GPU signal or wait on an uninitialized event; skipped");
        return 0;
    }
    uint64_t a = data_addr(e->pool, e->off, 4, false);
    if (!a) {
        ONCE("NVN: an event's memory has no GPU address; its signals and waits are skipped");
    }
    return a;
}

static void nvnCommandBufferSignalEvent(O2nNvnCmd *c, const NvnEvent *e, int mode, int loc,
                                        int flags, uint32_t value)
{
    (void)flags;
    uint64_t a = event_gpu(e);
    if (!a) {
        return;
    }
    RecEvent *r = PUT(c, OP_EVENT, RecEvent);
    if (r) {
        *r = (RecEvent){a, 0, (uint32_t)mode, (uint32_t)loc, value};
    }
}

static void nvnCommandBufferWaitEvent(O2nNvnCmd *c, const NvnEvent *e, int mode, uint32_t value)
{
    uint64_t a = event_gpu(e);
    if (!a) {
        return;
    }
    RecEvent *r = PUT(c, OP_EVENT, RecEvent);
    if (r) {
        *r = (RecEvent){a, 1, (uint32_t)mode, 0, value};
    }
}

static void nvnCommandBufferCallCommands(O2nNvnCmd *c, int n, const uint64_t *h)
{
    book_close(c); /* (sf184) they may bind */
    for (int i = 0; h && i < n; i++) {
        if (!o2n_nvn_cmd_call(c, h[i])) {
            ONCE("NVN: CallCommands: handle 0x%lx could not be called (a bad list or no control "
                 "memory)",
                 (unsigned long)h[i]);
        }
    }
}

static void nvnCommandBufferCopyCommands(O2nNvnCmd *c, int n, const uint64_t *h)
{
    book_close(c); /* (sf184) they may bind */
    for (int i = 0; h && i < n; i++) {
        if (!o2n_nvn_cmd_copy(c, h[i])) {
            ONCE("NVN: CopyCommands: handle 0x%lx could not be copied (a bad list or no command "
                 "memory)",
                 (unsigned long)h[i]);
        }
    }
}

static size_t nvnCommandBufferGetCommandMemorySize(const O2nNvnCmd *c)
{
    return (size_t)c->cmd_size;
}

static size_t nvnCommandBufferGetControlMemorySize(const O2nNvnCmd *c)
{
    return (size_t)c->ctl_size;
}

static size_t nvnCommandBufferGetCommandMemoryFree(const O2nNvnCmd *c)
{
    return o2n_nvn_cmd_command_free(c);
}

static size_t nvnCommandBufferGetControlMemoryFree(const O2nNvnCmd *c)
{
    return o2n_nvn_cmd_control_free(c);
}

static int64_t nvnCommandBufferGetCopyRowStride(const O2nNvnCmd *c)
{
    return c->copy_row;
}

static int64_t nvnCommandBufferGetCopyImageStride(const O2nNvnCmd *c)
{
    return c->copy_image;
}

static O2nNvnMemCb nvnCommandBufferGetMemoryCallback(const O2nNvnCmd *c)
{
    return c->cb;
}

static void *nvnCommandBufferGetMemoryCallbackData(const O2nNvnCmd *c)
{
    return c->cb_data;
}

static bool nvnCommandBufferIsRecording(const O2nNvnCmd *c)
{
    return c->recording != 0;
}

/* NVN2 (no prototypes known): the recorder always calls the memory
   callback when memory runs out, as without these. */
static void nvnCommandBufferSetCommandMemoryCallbackEnabled(O2nNvnCmd *c, uint32_t e)
{
    (void)c;
    if (!NB(e)) {
        NOTE_ONCE("NVN: the command memory callback was turned off; the recorder still calls it");
    }
}

static void nvnCommandBufferSetControlMemoryCallbackEnabled(O2nNvnCmd *c, uint32_t e)
{
    (void)c;
    if (!NB(e)) {
        NOTE_ONCE("NVN: the control memory callback was turned off; the recorder still calls it");
    }
}

/* --- more device, queue, memory pool and event calls ---------------------------------------- */

static uint64_t nvnDeviceGetTexelFetchHandle(const NvnDev *d, int id)
{
    (void)d;
    return (uint64_t)(uint32_t)id;
}

/* The two halves of a combined handle (nvnDeviceGetTextureHandle). */
static uint64_t nvnDeviceGetSeparateTextureHandle(const NvnDev *d, int id)
{
    (void)d;
    return (uint64_t)(uint32_t)id;
}

static uint64_t nvnDeviceGetSeparateSamplerHandle(const NvnDev *d, int id)
{
    (void)d;
    return (uint64_t)(uint32_t)id << 20;
}

/* The CPU's clock (the GPU's timer is not readable here; whether the two
   start together is unverified). */
static uint64_t nvnDeviceGetCurrentTimestampInNanoseconds(const NvnDev *d)
{
    (void)d;
    return armTicksToNs(armGetSystemTick());
}

/* NVNcounterData: counter, then timestamp. With gpu_timestamps ns a report
   is converted in place once its submit is done; raw ones are converted
   here (614.4 ticks a microsecond). */
static uint64_t nvnDeviceGetTimestampInNanoseconds(const NvnDev *d, const uint64_t *data)
{
    (void)d;
    if (!data) {
        return 0;
    }
    uint64_t t = data[1];
    return o2n_nvn_ts_mode() == O2N_TS_RAW ? t / 384 * 625 + t % 384 * 625 / 384 : t;
}

static void nvnDeviceInstallDebugCallback(NvnDev *d, void *cb, void *user, uint32_t enable)
{
    (void)d;
    (void)cb;
    (void)user;
    (void)enable;
    NOTE_ONCE("NVN: a debug callback was installed; there is no debug layer here, so it is never "
              "called");
}

static int nvnDeviceGenerateDebugDomainId(const NvnDev *d, const char *name)
{
    (void)d;
    (void)name;
    static int next;
    return __atomic_add_fetch(&next, 1, __ATOMIC_RELAXED);
}

static bool nvnDeviceIsExternalDebuggerAttached(const NvnDev *d)
{
    (void)d;
    return false;
}

static void nvnDeviceSetIntermediateShaderCache(NvnDev *d, int n)
{
    (void)d;
    (void)n;
}

static void nvnDeviceWalkDebugDatabase(const NvnDev *d, int type, void *cb, void *user)
{
    (void)d;
    (void)type;
    (void)cb;
    (void)user;
    NOTE_ONCE("NVN: WalkDebugDatabase: there is no debug database here; the callback is not "
              "called");
}

/* No zero-bandwidth clear table here: nothing is registered, clears with
   any value still work. */
static bool fast_clear_none(void)
{
    NOTE_ONCE("NVN: fast clear values are not registered on the Switch 1 backend (clears with "
              "any value still work)");
    return false;
}

static bool nvnDeviceRegisterFastClearColor(NvnDev *d, const float *c, int f)
{
    (void)d;
    (void)c;
    (void)f;
    return fast_clear_none();
}

static bool nvnDeviceRegisterFastClearColori(NvnDev *d, const int *c, int f)
{
    (void)d;
    (void)c;
    (void)f;
    return fast_clear_none();
}

static bool nvnDeviceRegisterFastClearColorui(NvnDev *d, const uint32_t *c, int f)
{
    (void)d;
    (void)c;
    (void)f;
    return fast_clear_none();
}

static bool nvnDeviceRegisterFastClearDepth(NvnDev *d, float z)
{
    (void)d;
    (void)z;
    return fast_clear_none();
}

static bool nvnDeviceRegisterFastClearStencil(NvnDev *d, int s)
{
    (void)d;
    (void)s;
    return fast_clear_none();
}

/* NVNqueueGetErrorResult: 0 no error, 1 an unknown GPU error. The error
   info is not filled in (its layout is not known). */
static int nvnQueueGetError(NvnQueue *q, void *info)
{
    (void)info;
    if (!queue_ok(q)) {
        return 0;
    }
    return __atomic_load_n(&g_nvn.queues[q->slot - 1].in_error, __ATOMIC_ACQUIRE) ? 1 : 0;
}

static size_t queue_mem_used(void)
{
    NOTE_ONCE("NVN: queue memory use is not counted (the queues keep their own command rings); "
              "0 returned");
    return 0;
}

static size_t nvnQueueGetTotalCommandMemoryUsed(NvnQueue *q)
{
    (void)q;
    return queue_mem_used();
}

static size_t nvnQueueGetTotalComputeMemoryUsed(NvnQueue *q)
{
    (void)q;
    return queue_mem_used();
}

static size_t nvnQueueGetTotalControlMemoryUsed(NvnQueue *q)
{
    (void)q;
    return queue_mem_used();
}

static void nvnQueueResetMemoryUsageCounts(NvnQueue *q)
{
    (void)q;
}

/* Virtual pools: the GPU pages are mapped on the service thread
   (nvn_vpool.c). Requests go over in batches; the first refused one ends the
   call with false, the ones before it stay done. */
#define VMAP_BATCH 16
static bool nvnMemoryPoolMapVirtual(NvnPool *p, int n, const void *req)
{
    FIRST("nvnMemoryPoolMapVirtual");
    NvnPoolHost *h = pool_host(p);
    if (!h || !(p->flags & NVN_POOL_VIRTUAL) || n < 0 || (n && !req)) {
        ONCE("NVN: MapVirtual on pool %u (flags 0x%x, %d requests), which is no virtual memory "
             "pool; refused",
             p ? p->slot : 0, p ? p->flags : 0, n);
        return false;
    }
    const NvnMapRequest *r = req;
    NvnVmapReq q[VMAP_BATCH];
    for (int i = 0; i < n;) {
        uint32_t k = 0;
        for (; k < VMAP_BATCH && i < n; k++, i++) {
            const NvnPool *ph = r[i].phys;
            if (ph && !pool_host(ph)) {
                ONCE("NVN: MapVirtual request %d names no memory pool; refused", i);
                return false;
            }
            q[k].pslot = ph ? ph->slot : 0;
            q[k].storage_class = r[i].storage_class;
            q[k].poff = r[i].poff;
            q[k].voff = r[i].voff;
            q[k].size = r[i].size;
        }
        NvnCall c = {.op = NC_VMAP, .a = {p->slot, k}, .p = {q}};
        if (rpc(&c) != 0) {
            return false;
        }
    }
    return true;
}

static bool nvnEventInitialize(NvnEvent *e, const NvnEventBuilder *b)
{
    FIRST("nvnEventInitialize");
    o2n_memset(e, 0, sizeof(*e));
    if (!b || !b->pool || b->pool->magic != NVN_POOL_MAGIC || b->off < 0 || !b->pool->mem ||
        (uint64_t)b->off + 4 > b->pool->size) {
        ONCE("NVN: an event without valid storage; not initialized");
        return false;
    }
    e->magic = NVN_EVENT_MAGIC;
    e->pool = b->pool;
    e->off = b->off;
    return true;
}

static void nvnEventFinalize(NvnEvent *e)
{
    e->magic = 0;
}

static volatile uint32_t *event_cpu(const NvnEvent *e)
{
    if (!e || e->magic != NVN_EVENT_MAGIC) {
        return NULL;
    }
    return (volatile uint32_t *)(e->pool->mem + e->off);
}

static uint32_t nvnEventGetValue(const NvnEvent *e)
{
    volatile uint32_t *p = event_cpu(e);
    if (!p) {
        return 0;
    }
    cache_flush(e->pool, e->off, 4); /* lines cached before the GPU wrote */
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

/* NVNeventSignalMode: 0 write, 1 add. Earlier CPU writes are published
   first (release). */
static void nvnEventSignal(NvnEvent *e, int mode, uint32_t value)
{
    volatile uint32_t *p = event_cpu(e);
    if (!p) {
        return;
    }
    if (mode == 1) {
        __atomic_fetch_add(p, value, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(p, value, __ATOMIC_RELEASE);
    }
    cache_flush(e->pool, e->off, 4);
}

/* --- more texture calls ---------------------------------------------------------------- */

/* The bytes per block row and block rows of a region (the format's blocks). */
static bool region_rows(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r, uint64_t *row,
                        uint32_t *rows, uint32_t *bh)
{
    uint32_t f = v && (v->set & NVN_VIEW_FORMAT) ? v->format : (t ? t->format : 0);
    const O2nNvnFormat *nf = o2n_nvn_format(f);
    uint32_t bw = 1, h = 1;
    uint32_t bpb = nf && nf->image ? o2n_dk_format_block(nf->image, &bw, &h) : 0;
    if (!bpb || !r || r->width <= 0 || r->height <= 0) {
        return false;
    }
    *row = ((uint64_t)r->width + bw - 1) / bw * bpb;
    *rows = (uint32_t)(((uint64_t)r->height + h - 1) / h);
    *bh = h;
    return true;
}

/* Strided texel access: the packed call when the strides are the packed
   ones, else one call per block row (each a copy of its own). */
static void texels_strided(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r, uint8_t *data,
                           int64_t row_stride, int64_t img_stride, bool read)
{
    uint64_t prow;
    uint32_t rows, bh;
    if (!data || !region_rows(t, v, r, &prow, &rows, &bh)) {
        ONCE("NVN: a strided texel %s with a region or format it cannot size; skipped",
             read ? "read" : "write");
        return;
    }
    uint64_t rs = row_stride > 0 ? (uint64_t)row_stride : prow;
    uint64_t is = img_stride > 0 ? (uint64_t)img_stride : rs * rows;
    uint32_t depth = r->depth > 0 ? (uint32_t)r->depth : 1;
    if (rs == prow && (depth == 1 || is == prow * rows)) {
        if (read) {
            nvnTextureReadTexels(t, v, r, data);
        } else {
            nvnTextureWriteTexels(t, v, r, data);
        }
        return;
    }
    for (uint32_t z = 0; z < depth; z++) {
        for (uint32_t y = 0; y < rows; y++) {
            int32_t ty = r->y + (int32_t)(y * bh);
            int32_t th = r->height - (int32_t)(y * bh);
            NvnCopyRegion one = {r->x, ty, r->z + (int32_t)z, r->width,
                                 th < (int32_t)bh ? th : (int32_t)bh, 1};
            uint8_t *p = data + z * is + y * rs;
            if (read) {
                nvnTextureReadTexels(t, v, &one, p);
            } else {
                nvnTextureWriteTexels(t, v, &one, p);
            }
        }
    }
}

static void nvnTextureReadTexelsStrided(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r,
                                        void *out, int64_t row_stride, int64_t img_stride)
{
    texels_strided(t, v, r, out, row_stride, img_stride, true);
}

static void nvnTextureWriteTexelsStrided(const NvnTex *t, const NvnView *v, const NvnCopyRegion *r,
                                         const void *src, int64_t row_stride, int64_t img_stride)
{
    texels_strided(t, v, r, (uint8_t *)(uintptr_t)src, row_stride, img_stride, false);
}

/* Byte offset of a view's first level and layer in the texture's storage
   (deko3d's layout): layers by the layer stride (the size over the layer
   count); levels by the size of the levels before it, as deko3d sizes them
   (exact for a level that starts a layout of its own; unverified for block
   heights that shrink between levels). */
static int64_t view_offset(const NvnTex *t0, const NvnView *v)
{
    if (!v || !(v->set & (NVN_VIEW_LEVELS | NVN_VIEW_LAYERS))) {
        return 0;
    }
    ensure_device();
    NvnTex t = *t0;
    DkImageLayout l;
    if (!o2n_nvn_layout(&t, &l)) {
        return 0;
    }
    int64_t off = 0;
    uint32_t layers = t.target == NVN_TARGET_1D_ARRAY       ? (uint32_t)t.height
                      : t.target == NVN_TARGET_CUBEMAP       ? 6u
                      : t.target == NVN_TARGET_2D_ARRAY ||
                              t.target == NVN_TARGET_CUBEMAP_ARRAY ||
                              t.target == NVN_TARGET_2D_MULTISAMPLE_ARRAY
                          ? (uint32_t)t.depth
                          : 1u;
    if ((v->set & NVN_VIEW_LAYERS) && v->min_layer) {
        if (layers <= 1) {
            static uint32_t told;
            if (__atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 4) {
                /* P3R fork: which texture and who asks (once a run in every log so far). */
                O2N_ERR("NVN: a view offset for layer %u of a texture with no layers (target %u, %dx%dx%d, "
                        "format 0x%x, levels %d, view target %u); layer ignored; asked from:",
                        v->min_layer, t.target, t.width, t.height, t.depth, t.format, t.levels,
                        (v->set & NVN_VIEW_TARGET) ? v->target : 0u);
                o2n_gate_log_backtrace(O2N_LOG_ERROR, (uint64_t)(uintptr_t)__builtin_frame_address(0));
            }
        } else {
            off += (int64_t)(dkImageLayoutGetSize(&l) / layers) * v->min_layer;
        }
    }
    if ((v->set & NVN_VIEW_LEVELS) && v->base_level) {
        t.levels = v->base_level;
        if (layers > 1) {
            /* one layer's levels */
            if (t.target == NVN_TARGET_1D_ARRAY) {
                t.target = NVN_TARGET_1D;
                t.height = 1;
            } else {
                t.target = t.samples > 1 ? NVN_TARGET_2D_MULTISAMPLE : NVN_TARGET_2D;
                t.depth = 1;
            }
        }
        DkImageLayout lv;
        if (o2n_nvn_layout(&t, &lv)) {
            off += (int64_t)dkImageLayoutGetSize(&lv);
        }
    }
    return off;
}

static int64_t nvnTextureGetViewOffset(const NvnTex *t, const NvnView *v)
{
    return t && t->magic == NVN_TEX_MAGIC ? view_offset(t, v) : 0;
}

/* NVN2 (no prototype known; as nvnTextureGetViewOffset). */
static int64_t nvnTextureBuilderGetViewOffset(const NvnTexBuilder *b, const NvnView *v)
{
    NvnTex t;
    tex_from_builder(&t, b);
    return view_offset(&t, v);
}

/* --- more program and window calls ------------------------------------------------------- */

static bool nvnProgramSetSubroutineLinkage(NvnProg *p, int n, const void *maps)
{
    (void)p;
    (void)maps;
    ONCE("NVN: shader subroutine linkage (%d maps): the Switch 1 backend has no subroutines; "
         "failed",
         n);
    return false;
}

/* NVN2 program builders, modelled on nvnProgramSetShaders, whose shader
   data the builder keeps a pointer to until nvnProgramInitializeFromBuilder.
   Checked against one title's SDK driver: its builder keeps the device at
   +8, sample shading at +24, the shader count and array at +40 and +48 (the
   16-byte NVNshaderData its nvnProgramSetShaders takes too), and debug data
   hashes (24-byte entries per stage, which it hands its shader setup as
   nvnProgramSetShadersExt's per-stage data; not applied here either), ray
   tracing modules and subroutine linkage after them. Games only use the
   calls, so this smaller layout fits in the game's builder. */
typedef struct {
    void *dev;
    const NvnShaderData *shaders;
    int32_t n;
    int32_t sample_shading;
} NvnProgBuilder;
_Static_assert(sizeof(NvnProgBuilder) <= 24, "NVNprogramBuilder");

static void nvnProgramBuilderSetDefaults(NvnProgBuilder *b)
{
    FIRST("nvnProgramBuilderSetDefaults (NVN2)");
    o2n_memset(b, 0, sizeof(*b));
}

static void nvnProgramBuilderSetDevice(NvnProgBuilder *b, void *d)
{
    b->dev = d;
}

static void *nvnProgramBuilderGetDevice(const NvnProgBuilder *b)
{
    return b->dev;
}

static void nvnProgramBuilderSetShaders(NvnProgBuilder *b, int n, const NvnShaderData *sd)
{
    b->shaders = sd;
    b->n = n;
}

static int nvnProgramBuilderGetShaderCount(const NvnProgBuilder *b)
{
    return b->n;
}

static const NvnShaderData *nvnProgramBuilderGetShaders(const NvnProgBuilder *b)
{
    return b->shaders;
}

static void nvnProgramBuilderSetSampleShading(NvnProgBuilder *b, int s)
{
    b->sample_shading = s;
}

static int nvnProgramBuilderGetSampleShading(const NvnProgBuilder *b)
{
    return b->sample_shading;
}

static bool nvnProgramInitializeFromBuilder(NvnProg *p, const NvnProgBuilder *b)
{
    FIRST("nvnProgramInitializeFromBuilder (NVN2)");
    if (!b || !nvnProgramInitialize(p, b->dev)) {
        return false;
    }
    if (b->n > 0 && b->shaders && !nvnProgramSetShaders(p, b->n, b->shaders)) {
        nvnProgramFinalize(p);
        return false;
    }
    return true;
}

/* NVN2: SetShaders with 24-byte elements (o2n/nvn_abi.h NvnShaderDataExt).
   The per-stage data behind ext is not known and not applied (logged once). */
static bool nvnProgramSetShadersExt(NvnProg *p, int n, const NvnShaderDataExt *se)
{
    FIRST("nvnProgramSetShadersExt");
    if (n < 0 || n > NVN_STAGES || (n && !se)) {
        O2N_ERR("NVN: nvnProgramSetShadersExt with %d stages", n);
        return false;
    }
    NvnShaderData sd[NVN_STAGES];
    for (int i = 0; i < n; i++) {
        sd[i] = se[i].sd;
        if (se[i].ext) {
            const uint64_t *x = se[i].ext;
            NOTE_ONCE("NVN: nvnProgramSetShadersExt: per-stage data 0x%016lx 0x%016lx 0x%016lx (stage "
                      "%d); its meaning is unknown and it is not applied",
                      (unsigned long)x[0], (unsigned long)x[1], (unsigned long)x[2], i);
        }
    }
    return nvnProgramSetShaders(p, n, sd);
}

static void nvnProgramSetSampleShading(NvnProg *p, int s)
{
    (void)p;
    if (s) {
        NOTE_ONCE("NVN: per-program sample shading %d asked for; not available here", s);
    }
}

/* NVN2 (no prototype known): the most scratch any loaded stage needs. */
static size_t nvnProgramGetScratchBytesPerWarp(const NvnProg *p)
{
    NvnProgHost *h = p && p->magic == NVN_PROG_MAGIC ? nvn_prog_host(p->slot) : NULL;
    if (!h || __atomic_load_n(&h->state, __ATOMIC_ACQUIRE) != 1) {
        return 0;
    }
    uint32_t m = 0;
    for (uint32_t i = 0; i < h->n && i < NVN_STAGES; i++) {
        if (h->sh[i] && h->sh[i]->scratch > m) {
            m = h->sh[i]->scratch;
        }
    }
    return m;
}

/* NVN2 (no prototype known): fewer textures in the acquire rotation. */
static void nvnWindowSetNumActiveTextures(NvnWin *w, int n)
{
    if (w->magic != NVN_WIN_MAGIC || n <= 0 || n > w->ntex) {
        return;
    }
    w->nactive = n; /* nvnWindowAcquireTexture rotates the first n */
}

/* --- NVN2's DLSS ----------------------------------------------------------------------------
 *
 * The Switch 1 GPU has no DLSS, and a Switch 2 title may evaluate a network
 * whatever nvnDeviceGetInteger says (Fast Fusion makes one and evaluates it
 * in its menus with the capability items answering unsupported; while the
 * call did nothing, nothing wrote its output texture. Trails over its menu
 * bars, seen on hardware in that run, may come from that; not verified).
 * An evaluation here is a
 * filtered, scaled copy of the input colour's rectangle onto the output's
 * (the 2D engine, as nvnCommandBufferCopyTextureToTexture with
 * NVN_COPY_LINEAR_FILTER), between barriers that order it after the
 * rendering of its input and before the passes reading its output (the
 * console's driver orders its own network). Depth, motion vectors, jitter,
 * the bias mask and the history are not used, so the picture is softer
 * than DLSS's. The layouts and argument orders are nxnative's
 * (dm/gfx/nvn/hle_nvn.c, "NVN2's DLSS", seen on several titles): the
 * builder is packed in the game's (0x108 bytes on its stack), the network
 * in the memory the game gives it (0x800 bytes), the parameters in the
 * game's object. GetOptimalSettings answers the method's input (0: half the
 * output, 1: a third, 2: the output) and the range of inputs, from a third
 * of the output to the output, smallest first (Xenoblade Chronicles 2
 * evaluates only inside it). The network's texture IDs and storage are the
 * console driver's own needs and are dropped. The capability items still
 * say unsupported, so a title that asks keeps its own upscaler. */
enum { DLSS_COLOR, DLSS_DEPTH, DLSS_MOTION, DLSS_OUTPUT, DLSS_BIAS, DLSS_EXPOSURE, DLSS_TEX };
typedef struct {
    int32_t w, h, method, preset;
    uint32_t flags;
} NvnDlssBuilder;
#define NVN_DLSS_MAGIC NVN_MAGIC('O', 'D', 'L', 'S')
typedef struct {
    NvnDlssBuilder b;
    uint32_t magic, serial, evals; /* evaluations recorded (diagnostics) */
} NvnDlssNet;
typedef struct {
    const NvnTex *tex[DLSS_TEX];
    int32_t iw, ih, base[DLSS_TEX][2];
    float mv[2], jitter[2], pre_exposure;
    uint32_t reset;
} NvnDlssParams;
_Static_assert(sizeof(NvnDlssBuilder) <= 0x108, "NVNdlssNetworkBuilder");
_Static_assert(sizeof(NvnDlssNet) <= 0x800, "NVNdlssNetwork");
_Static_assert(sizeof(NvnDlssParams) == 128, "NVNdlssParameters (nxnative's size)");

static int32_t dlss_factor(int32_t method)
{
    return method == 1 ? 3 : method == 2 ? 1 : 2;
}

static int32_t dlss_div(int32_t v, int32_t d)
{
    return v > 0 ? (v + d - 1) / d : 0;
}

static void nvnDlssNetworkBuilderSetDefaults(NvnDlssBuilder *b)
{
    o2n_memset(b, 0, sizeof(*b));
}

static void nvnDlssNetworkBuilderSetDevice(NvnDlssBuilder *b, const void *dev)
{
    (void)b;
    (void)dev;
}

static void nvnDlssNetworkBuilderSetOutputResolution(NvnDlssBuilder *b, int w, int h)
{
    b->w = w;
    b->h = h;
}

static void nvnDlssNetworkBuilderSetMethod(NvnDlssBuilder *b, int m)
{
    b->method = m;
}

static void nvnDlssNetworkBuilderSetPreset(NvnDlssBuilder *b, int p)
{
    b->preset = p;
}

static void nvnDlssNetworkBuilderSetFlags(NvnDlssBuilder *b, uint32_t f)
{
    b->flags = f;
}

static void nvnDlssNetworkBuilderSetMaxEvaluationEntries(NvnDlssBuilder *b, int n)
{
    (void)b;
    (void)n;
}

static void nvnDlssNetworkBuilderSetTextureIDs(NvnDlssBuilder *b, const void *pool, const int *ids,
                                               int n)
{
    (void)b;
    (void)pool;
    (void)ids;
    (void)n;
}

static void nvnDlssNetworkBuilderSetStorage(NvnDlssBuilder *b, void *mem, size_t n)
{
    (void)b;
    (void)mem;
    (void)n;
}

static size_t nvnDlssNetworkBuilderGetStorageSize(const NvnDlssBuilder *b)
{
    (void)b;
    return 0x1000; /* a page, for a game that allocates what it is told */
}

static bool nvnDlssNetworkBuilderGetOptimalSettings(const NvnDlssBuilder *b, int *ow, int *oh,
                                                    int *minw, int *minh, int *maxw, int *maxh,
                                                    float *sharp)
{
    int32_t f = dlss_factor(b->method);
    int32_t w = dlss_div(b->w, f), h = dlss_div(b->h, f);
    if (ow) {
        *ow = w;
    }
    if (oh) {
        *oh = h;
    }
    if (minw) {
        *minw = dlss_div(b->w, 3);
    }
    if (minh) {
        *minh = dlss_div(b->h, 3);
    }
    if (maxw) {
        *maxw = b->w;
    }
    if (maxh) {
        *maxh = b->h;
    }
    if (sharp) {
        *sharp = 0.0f;
    }
    /* The first few (the boot self-test asks once before the game). */
    static uint32_t told;
    if (__atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 4) {
        O2N_INFO("NVN: DLSS optimal settings for a %dx%d network (method %d): input %dx%d, "
                 "%dx%d to %dx%d",
                 b->w, b->h, b->method, w, h, dlss_div(b->w, 3), dlss_div(b->h, 3), b->w, b->h);
    }
    return true;
}

static bool nvnDlssNetworkInitialize(NvnDlssNet *n, const NvnDlssBuilder *b)
{
    static uint32_t serial;
    n->b = *b;
    n->magic = NVN_DLSS_MAGIC;
    n->evals = 0;
    n->serial = __atomic_add_fetch(&serial, 1, __ATOMIC_RELAXED);
    if (n->serial <= 8) {
        O2N_INFO("NVN: DLSS network %u: %dx%d, method %d (input 1/%d), preset %d, flags 0x%x: a "
                 "filtered scaled copy stands in (no DLSS on the Switch 1 GPU)",
                 n->serial, b->w, b->h, b->method, dlss_factor(b->method), b->preset, b->flags);
    }
    return true;
}

static void nvnDlssNetworkFinalize(NvnDlssNet *n)
{
    if (n && n->magic == NVN_DLSS_MAGIC) {
        if (n->serial <= 16) {
            O2N_INFO("NVN: DLSS network %u finalized after %u evaluations recorded", n->serial,
                     __atomic_load_n(&n->evals, __ATOMIC_RELAXED));
        }
        n->magic = 0;
    }
}

static bool nvnDlssNetworkResize(NvnDlssNet *n, int w, int h)
{
    (void)n;
    NOTE_ONCE("NVN: DLSS network resized to %dx%d (each evaluation copies onto the network's "
              "output size)",
              w, h);
    return true;
}

static void nvnDlssParametersSetDefaults(NvnDlssParams *p)
{
    o2n_memset(p, 0, sizeof(*p));
    p->pre_exposure = 1.0f;
    p->mv[0] = p->mv[1] = 1.0f;
}

static void dlss_set_tex(NvnDlssParams *p, int k, const NvnTex *t, const NvnView *v)
{
    p->tex[k] = t;
    if (v) {
        NOTE_ONCE("NVN: a DLSS texture was given with a view; the whole texture is used");
    }
}

static void nvnDlssParametersSetInputColor(NvnDlssParams *p, const NvnTex *t, const NvnView *v)
{
    dlss_set_tex(p, DLSS_COLOR, t, v);
}

static void nvnDlssParametersSetDepth(NvnDlssParams *p, const NvnTex *t, const NvnView *v)
{
    dlss_set_tex(p, DLSS_DEPTH, t, v);
}

static void nvnDlssParametersSetMotionVectors(NvnDlssParams *p, const NvnTex *t, const NvnView *v)
{
    dlss_set_tex(p, DLSS_MOTION, t, v);
}

static void nvnDlssParametersSetOutputColor(NvnDlssParams *p, const NvnTex *t, const NvnView *v)
{
    dlss_set_tex(p, DLSS_OUTPUT, t, v);
}

static void nvnDlssParametersSetBiasCurrentColorMask(NvnDlssParams *p, const NvnTex *t,
                                                     const NvnView *v)
{
    dlss_set_tex(p, DLSS_BIAS, t, v);
}

static void nvnDlssParametersSetExposureTexture(NvnDlssParams *p, const NvnTex *t,
                                                const NvnView *v)
{
    dlss_set_tex(p, DLSS_EXPOSURE, t, v);
}

static void nvnDlssParametersSetInputSubrectangleSize(NvnDlssParams *p, int w, int h)
{
    p->iw = w;
    p->ih = h;
}

static void dlss_set_base(NvnDlssParams *p, int k, int x, int y)
{
    p->base[k][0] = x;
    p->base[k][1] = y;
}

static void nvnDlssParametersSetInputColorSubrectangleBase(NvnDlssParams *p, int x, int y)
{
    dlss_set_base(p, DLSS_COLOR, x, y);
}

static void nvnDlssParametersSetDepthSubrectangleBase(NvnDlssParams *p, int x, int y)
{
    dlss_set_base(p, DLSS_DEPTH, x, y);
}

static void nvnDlssParametersSetMotionVectorSubrectangleBase(NvnDlssParams *p, int x, int y)
{
    dlss_set_base(p, DLSS_MOTION, x, y);
}

static void nvnDlssParametersSetOutputSubrectangleBase(NvnDlssParams *p, int x, int y)
{
    dlss_set_base(p, DLSS_OUTPUT, x, y);
}

static void nvnDlssParametersSetBiasCurrentColorSubrectangleBase(NvnDlssParams *p, int x, int y)
{
    dlss_set_base(p, DLSS_BIAS, x, y);
}

static void nvnDlssParametersSetMotionVectorScale(NvnDlssParams *p, float x, float y)
{
    p->mv[0] = x;
    p->mv[1] = y;
}

static void nvnDlssParametersSetJitterOffset(NvnDlssParams *p, float x, float y)
{
    p->jitter[0] = x;
    p->jitter[1] = y;
}

static void nvnDlssParametersSetPreExposure(NvnDlssParams *p, float e)
{
    p->pre_exposure = e;
}

static void nvnDlssParametersSetHistoryReset(NvnDlssParams *p, uint32_t on)
{
    p->reset = on & 0xFFu; /* an NVNboolean: only its low 8 bits are the game's */
}

static void nvnDlssParametersSetEvaluationIndex(NvnDlssParams *p, int i)
{
    (void)p;
    (void)i;
}

/* One side of the copy: the rectangle at (x, y) of size w x h, cut to the
   texture's level 0. False if nothing is left. */
static bool dlss_rect(const NvnTex *t, int32_t x, int32_t y, int32_t w, int32_t h,
                      NvnCopyRegion *r)
{
    x = x < 0 ? 0 : x;
    y = y < 0 ? 0 : y;
    w = w > 0 ? w : t->width - x;
    h = h > 0 ? h : t->height - y;
    w = x + w > t->width ? t->width - x : w;
    h = y + h > t->height ? t->height - y : h;
    *r = (NvnCopyRegion){x, y, 0, w, h, 1};
    return w > 0 && h > 0;
}

static void nvnCommandBufferEvaluateDlss(O2nNvnCmd *c, NvnDlssNet *n, const NvnDlssParams *p)
{
    const NvnTex *in = p ? p->tex[DLSS_COLOR] : NULL, *out = p ? p->tex[DLSS_OUTPUT] : NULL;
    if (!n || n->magic != NVN_DLSS_MAGIC || !in || !out || in->magic != NVN_TEX_MAGIC ||
        out->magic != NVN_TEX_MAGIC) {
        ONCE("NVN: nvnCommandBufferEvaluateDlss without a network made here or without its "
             "input or output colour texture; skipped");
        return;
    }
    NvnCopyRegion sr, dr;
    int32_t ow = n->b.w, oh = n->b.h;
    /* A title that sizes the network's output as its input times a scale
       of its own truncates: one or two texels short of the texture's edge,
       the output still covers to it (Fast Fusion: 928 * (1280 / 928) can
       come out as 1279). */
    int32_t ox = p->base[DLSS_OUTPUT][0] > 0 ? p->base[DLSS_OUTPUT][0] : 0;
    int32_t oy = p->base[DLSS_OUTPUT][1] > 0 ? p->base[DLSS_OUTPUT][1] : 0;
    if (ow > 0 && out->width - ox - ow > 0 && out->width - ox - ow <= 2) {
        ow = out->width - ox;
    }
    if (oh > 0 && out->height - oy - oh > 0 && out->height - oy - oh <= 2) {
        oh = out->height - oy;
    }
    if (!dlss_rect(in, p->base[DLSS_COLOR][0], p->base[DLSS_COLOR][1], p->iw, p->ih, &sr) ||
        !dlss_rect(out, p->base[DLSS_OUTPUT][0], p->base[DLSS_OUTPUT][1], ow, oh, &dr)) {
        ONCE("NVN: a DLSS evaluation whose input or output rectangle lies outside its texture "
             "(input %dx%d at %d,%d of %dx%d, output %dx%d at %d,%d of %dx%d); skipped",
             p->iw, p->ih, p->base[DLSS_COLOR][0], p->base[DLSS_COLOR][1], in->width, in->height,
             n->b.w, n->b.h, p->base[DLSS_OUTPUT][0], p->base[DLSS_OUTPUT][1], out->width,
             out->height);
        return;
    }
    /* Logged at each network's first evaluation and when the sizes change
       (a title with a dynamic resolution renders a new input size into the
       same textures), up to 32 lines. */
    static uint32_t logged, last_key;
    uint32_t key = (uint32_t)sr.width * 2654435761u ^ (uint32_t)sr.height * 40503u ^
                   (uint32_t)dr.width * 97u ^ (uint32_t)dr.height ^ (uint32_t)in->format << 24;
    bool first = __atomic_add_fetch(&n->evals, 1, __ATOMIC_RELAXED) == 1;
    if ((__atomic_exchange_n(&last_key, key, __ATOMIC_RELAXED) != key || first) &&
        __atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 32) {
        O2N_INFO("NVN: DLSS network %u: %dx%d at %d,%d of texture %u (%dx%d, format 0x%x) copied "
                 "filtered onto %dx%d at %d,%d of texture %u (%dx%d, format 0x%x)%s",
                 n->serial, sr.width, sr.height, sr.x, sr.y, in->slot, in->width, in->height,
                 in->format, dr.width, dr.height, dr.x, dr.y, out->slot, out->width, out->height,
                 out->format, p->reset ? ", history reset" : "");
    }
    /* The copy is marked: with Bilinear + sharpening or FSR 1 for the
       scene (scene_upscale) the replay runs that upscaler in its place
       (nvn_dk.c dlss_upscale), else it is the filtered copy. */
    nvnCommandBufferBarrier(c, NVN_BARRIER_ORDER_FRAGMENTS | NVN_BARRIER_INVALIDATE_TEXTURE);
    t2t_put(c, in, NULL, &sr, out, NULL, &dr, NVN_COPY_LINEAR_FILTER, REC_T2T_DLSS);
    nvnCommandBufferBarrier(c, NVN_BARRIER_ORDER_FRAGMENTS | NVN_BARRIER_INVALIDATE_TEXTURE);
}

/* --- NVN2 entry points the Switch 1 backend cannot carry ---------------------------------
 *
 * Ray tracing, mesh shaders, DLSS, dirty tile maps, variable rate shading
 * and the other Switch 2 features below have no counterpart on the Switch 1
 * GPU, or their prototypes are not known. Each says once in the log that it
 * was called and does nothing: no argument is read, so a guessed signature
 * cannot write through a pointer, and it returns 0 in both return registers
 * (x0 and v0), which is NVN's failure (FALSE, NULL, 0, 0.0f).
 * nvnDeviceGetInteger answers 0 (unsupported) for the capability items of
 * these features. */
#define S2(name, what)                                                                             \
    static uint64_t name(void)                                                                     \
    {                                                                                              \
        static bool once_;                                                                         \
        if (!__atomic_load_n(&once_, __ATOMIC_RELAXED) && !__atomic_exchange_n(&once_, true, __ATOMIC_RELAXED)) {                                \
            O2N_ERR("NVN: " #name ": " what "; it does nothing here");                            \
        }                                                                                          \
        __asm__ volatile("movi v0.2d, #0" ::: "v0");                                               \
        return 0;                                                                                  \
    }

#define S2_RT "no ray tracing on the Switch 1 GPU"
#define S2_MESH "no mesh shaders on the Switch 1 GPU"
#define S2_DLSS "no DLSS on the Switch 1 GPU"
#define S2_DTM "no dirty tile maps or colour reduction on the Switch 1 GPU"
#define S2_VRS "no variable rate shading on the Switch 1 GPU"
#define S2_HDR "no HDR output here (the picture is SDR)"
#define S2_DEVCMD "no GPU-generated commands or device messages on the Switch 1 backend"
#define S2_GL "no OpenGL interop here"
#define S2_SUB "no shader subroutines on the Switch 1 backend"
#define S2_S2U "a Switch 2 call whose prototype is not known"

/* Calls whose doing nothing is what the Switch 1 GPU would do: scheduling
   hints (it runs the work in order anyway; Bananza's stage runs had fewer
   than three unbarriered dispatches a frame) and the DLSS debug
   overlay's switches (no DLSS, so no overlay; the stand-in draws none). Said
   once as a note, not an error. They return nothing. */
#define S2_NOP(name, what)                                                                         \
    static void name(void)                                                                         \
    {                                                                                              \
        static bool once_;                                                                         \
        if (!__atomic_load_n(&once_, __ATOMIC_RELAXED) && !__atomic_exchange_n(&once_, true, __ATOMIC_RELAXED)) {                                \
            O2N_INFO("NVN: " #name ": " what "; nothing to do here");                             \
        }                                                                                          \
    }
#define S2_HINT "a Switch 2 scheduling hint (the Switch 1 GPU runs the work in order)"
#define S2_OVERLAY "the DLSS debug overlay's switch (no DLSS overlay is drawn)"

S2(nvnCommandBufferBeginDeviceCommands, S2_DEVCMD)
S2(nvnCommandBufferBindAccelerationStructure, S2_RT)
S2(nvnCommandBufferBindAccelerationStructures, S2_RT)
S2(nvnCommandBufferBindAccelerationStructuresDeferred, S2_RT)
S2(nvnCommandBufferBindDeviceMessageBuffer, S2_DEVCMD)
S2(nvnCommandBufferBindDeviceMessageBufferDeferred, S2_DEVCMD)
S2(nvnCommandBufferBindImagesDeferred, S2_S2U)
S2(nvnCommandBufferBindSeparateSamplersDeferred, S2_S2U)
S2(nvnCommandBufferBindSeparateTexturesDeferred, S2_S2U)
S2(nvnCommandBufferBindShadingRateImage, S2_VRS)
S2(nvnCommandBufferBindStorageBuffersDeferred, S2_S2U)
S2(nvnCommandBufferBindTexturesDeferred, S2_S2U)
S2(nvnCommandBufferBindUniformBuffersDeferred, S2_S2U)
S2(nvnCommandBufferBuildAccelerationStructures, S2_RT)
S2(nvnCommandBufferCompactAccelerationStructure, S2_RT)
S2(nvnCommandBufferComputeDirtyTileMap, S2_DTM)
S2(nvnCommandBufferComputeDirtyTileMapEx, S2_DTM)
S2(nvnCommandBufferCopyAccelerationStructure, S2_RT)
S2(nvnCommandBufferDispatchRays, S2_RT)
S2(nvnCommandBufferDispatchRaysIndirect, S2_RT)
S2(nvnCommandBufferDrawMeshTasks, S2_MESH)
S2(nvnCommandBufferDrawMeshTasks3D, S2_MESH)
S2(nvnCommandBufferDrawMeshTasks3DIndirect, S2_MESH)
S2(nvnCommandBufferDrawMeshTasksIndirect, S2_MESH)
S2(nvnCommandBufferEnableExclusiveScissor, S2_S2U)
S2(nvnCommandBufferEndDeviceCommands, S2_DEVCMD)
S2(nvnCommandBufferGetAccelerationStructureVisualizationData, S2_RT)
S2(nvnCommandBufferMultiDrawMeshTasks3DIndirect, S2_MESH)
S2(nvnCommandBufferMultiDrawMeshTasks3DIndirectCount, S2_MESH)
S2(nvnCommandBufferMultiDrawMeshTasksIndirect, S2_MESH)
S2(nvnCommandBufferMultiDrawMeshTasksIndirectCount, S2_MESH)
S2(nvnCommandBufferOverrideSubtileSize, S2_DTM)
S2(nvnCommandBufferPushComputeConstants, S2_S2U)
S2(nvnCommandBufferPushComputeConstantsDeferred, S2_S2U)
S2(nvnCommandBufferPushGraphicsConstants, S2_S2U)
S2(nvnCommandBufferPushGraphicsConstantsDeferred, S2_S2U)
S2(nvnCommandBufferRelocateAccelerationStructure, S2_RT)
S2(nvnCommandBufferResetDeviceMessageBuffer, S2_DEVCMD)
S2(nvnCommandBufferResetDeviceMessageBufferDeferred, S2_DEVCMD)
S2(nvnCommandBufferSetColorReductionEnable, S2_DTM)
S2(nvnCommandBufferSetColorReductionThresholds, S2_DTM)
S2_NOP(nvnCommandBufferSetComputeOverlapMode, S2_HINT)
S2_NOP(nvnCommandBufferSetComputeWorkloadPriority, S2_HINT)
S2(nvnCommandBufferSetConservativeRasterMode, S2_S2U)
S2(nvnCommandBufferSetExclusiveScissor, S2_S2U)
S2(nvnCommandBufferSetExclusiveScissors, S2_S2U)
S2(nvnCommandBufferSetFloatBlendClamp, S2_S2U)
S2_NOP(nvnCommandBufferSetGraphicsWorkloadPriority, S2_HINT)
S2(nvnCommandBufferSetRepresentativeFragmentTest, S2_S2U)
S2_NOP(nvnCommandBufferSetResourceOccupancy, S2_HINT)
S2(nvnCommandBufferSetShadingRatePaletteMode, S2_VRS)
S2(nvnCommandBufferSetStencilCullCriteria, S2_S2U)
S2(nvnCommandBufferSetZCullZF32CompressionEnable, S2_S2U)
S2(nvnCommandBufferShadingRateImagePalette, S2_VRS)
S2(nvnCommandBufferSubmitDeviceCommands, S2_DEVCMD)
S2(nvnDeviceCalculateAccelerationStructureMemoryRequirements, S2_RT)
S2(nvnDeviceCommandBufferGetHandle, S2_DEVCMD)
S2(nvnDeviceCommandBufferSetCommandMemorySize, S2_DEVCMD)
S2(nvnDeviceCommandBufferSetComputeMemorySize, S2_DEVCMD)
S2(nvnDeviceCommandBufferSetDefaults, S2_DEVCMD)
S2(nvnDeviceCommandBufferSetDevice, S2_DEVCMD)
S2(nvnDeviceCommandBufferSetStorage, S2_DEVCMD)
S2(nvnDeviceCompactAccelerationStructure, S2_RT)
S2(nvnDeviceCopyAccelerationStructure, S2_RT)
S2(nvnDeviceGetCommandHandleMemorySize, S2_DEVCMD)
S2(nvnDeviceGetUniformBufferHandle, S2_S2U)
S2(nvnDeviceMessageBufferBeginMessages, S2_DEVCMD)
S2(nvnDeviceMessageBufferEndMessages, S2_DEVCMD)
S2(nvnDeviceMessageBufferGetNextMessage, S2_DEVCMD)
S2(nvnDeviceMessageBufferReset, S2_DEVCMD)
S2(nvnDeviceMessageBufferSetDefaults, S2_DEVCMD)
S2(nvnDeviceMessageBufferSetDevice, S2_DEVCMD)
S2(nvnDeviceMessageBufferSetStorage, S2_DEVCMD)
S2(nvnDeviceRegisterFastClearColoriIndex, S2_S2U)
S2(nvnDeviceRegisterFastClearColorIndex, S2_S2U)
S2(nvnDeviceRegisterFastClearColoruiIndex, S2_S2U)
S2(nvnDeviceRegisterFastClearDepthIndex, S2_S2U)
S2(nvnDeviceRegisterFastClearStencilIndex, S2_S2U)
S2(nvnDeviceRelocateAccelerationStructure, S2_RT)
S2(nvnDirtyTileMapParametersGetConstantColorTable, S2_DTM)
S2(nvnDirtyTileMapParametersGetDepthStencilMask, S2_DTM)
S2(nvnDirtyTileMapParametersGetExpandFootprint, S2_DTM)
S2(nvnDirtyTileMapParametersGetInputs, S2_DTM)
S2(nvnDirtyTileMapParametersGetOutputs, S2_DTM)
S2(nvnDirtyTileMapParametersGetTexture, S2_DTM)
S2(nvnDirtyTileMapParametersSetConstantColorTable, S2_DTM)
S2(nvnDirtyTileMapParametersSetDefaults, S2_DTM)
S2(nvnDirtyTileMapParametersSetDepthStencilMask, S2_DTM)
S2(nvnDirtyTileMapParametersSetExpandFootprint, S2_DTM)
S2(nvnDirtyTileMapParametersSetInputs, S2_DTM)
S2(nvnDirtyTileMapParametersSetOutputs, S2_DTM)
S2(nvnDirtyTileMapParametersSetTexture, S2_DTM)
S2(nvnDlssNetworkBuilderGetDevice, S2_DLSS)
S2(nvnDlssNetworkBuilderGetFlags, S2_DLSS)
S2(nvnDlssNetworkBuilderGetMaxEvaluationEntries, S2_DLSS)
S2(nvnDlssNetworkBuilderGetMemory, S2_DLSS)
S2(nvnDlssNetworkBuilderGetMemorySize, S2_DLSS)
S2(nvnDlssNetworkBuilderGetMethod, S2_DLSS)
S2(nvnDlssNetworkBuilderGetOutputResolution, S2_DLSS)
S2(nvnDlssNetworkBuilderGetPreset, S2_DLSS)
S2(nvnDlssNetworkBuilderGetTextureIDs, S2_DLSS)
S2(nvnDlssNetworkBuilderGetTexturePool, S2_DLSS)
S2(nvnDlssParametersGetBiasCurrentColorSubrectangleBase, S2_DLSS)
S2(nvnDlssParametersGetDepthSubrectangleBase, S2_DLSS)
S2(nvnDlssParametersGetEvaluationIndex, S2_DLSS)
S2(nvnDlssParametersGetHistoryReset, S2_DLSS)
S2(nvnDlssParametersGetInputColorSubrectangleBase, S2_DLSS)
S2(nvnDlssParametersGetInputSubrectangleSize, S2_DLSS)
S2(nvnDlssParametersGetJitterOffset, S2_DLSS)
S2(nvnDlssParametersGetMotionVectorScale, S2_DLSS)
S2(nvnDlssParametersGetMotionVectorSubrectangleBase, S2_DLSS)
S2(nvnDlssParametersGetOutputSubrectangleBase, S2_DLSS)
S2(nvnDlssParametersGetPreExposure, S2_DLSS)
S2_NOP(nvnDlssParametersSetOverlayDebugLayer, S2_OVERLAY)
S2_NOP(nvnDlssParametersSetOverlayFullScreen, S2_OVERLAY)
S2_NOP(nvnDlssParametersSetOverlayJitterDebug, S2_OVERLAY)
S2_NOP(nvnDlssParametersSetOverlayShowNans, S2_OVERLAY)
S2(nvnEventBuilderGetStorage, S2_S2U)
S2(nvnMultisampleStateGetSampleLocations, S2_S2U)
S2(nvnProgramBuilderGetDebugDataHashes, S2_S2U)
S2(nvnProgramBuilderGetMaxCallableRecursionDepth, S2_RT)
S2(nvnProgramBuilderGetMaxTraceRecursionDepth, S2_RT)
S2(nvnProgramBuilderGetProgramRayTracingFlags, S2_RT)
S2(nvnProgramBuilderGetRayTracingModuleCount, S2_RT)
S2(nvnProgramBuilderGetRayTracingModuleData, S2_RT)
S2(nvnProgramBuilderGetSubroutineLinkage, S2_SUB)
S2(nvnProgramBuilderGetSubroutineLinkageCount, S2_SUB)
S2(nvnProgramBuilderSetMaxCallableRecursionDepth, S2_RT)
S2(nvnProgramBuilderSetMaxTraceRecursionDepth, S2_RT)
S2(nvnProgramBuilderSetProgramRayTracingFlags, S2_RT)
S2(nvnProgramBuilderSetRayTracingModules, S2_RT)
S2(nvnProgramBuilderSetSubroutineLinkage, S2_SUB)
S2(nvnProgramGetDeviceComputeMemorySize, S2_DEVCMD)
S2(nvnProgramGetShaderGroupHandle, S2_RT)
S2(nvnProgramGetSubtileSize, S2_DTM)
S2(nvnQueueGetTotalRayTracingMemoryUsed, S2_RT)
S2(nvnSyncCreateGLSync, S2_GL)
S2(nvnSyncInitializeFromFencedGLSync, S2_GL)
S2(nvnWindowBuilderGetHdrContentMetadata, S2_HDR)
S2(nvnWindowBuilderGetHdrDisplayMetadata, S2_HDR)
S2(nvnWindowBuilderSetHdrContentMetadata, S2_HDR)
S2(nvnWindowBuilderSetHdrDisplayMetadata, S2_HDR)
S2(nvnWindowGetHdrContentMetadata, S2_HDR)
S2(nvnWindowGetHdrDisplayMetadata, S2_HDR)
S2(nvnWindowSetHdrContentMetadata, S2_HDR)
S2(nvnWindowSetHdrDisplayMetadata, S2_HDR)

#undef S2_RT
#undef S2_MESH
#undef S2_DLSS
#undef S2_DTM
#undef S2_VRS
#undef S2_HDR
#undef S2_DEVCMD
#undef S2_GL
#undef S2_SUB
#undef S2_HINT
#undef S2_S2U

/* Commands with no effect on this backend's output: tiled caching (the
   Switch 1 GPU's binning is driven by deko3d itself), scratch memory
   (deko3d's queue owns it), debug groups, labels and markers, GPU
   checkpoints (crash breadcrumbs), and saving or restoring ZCull data
   (deko3d keeps no ZCull state to save; depth tests stay exact). */
static void nvn_ignored(void)
{
}

/* --- the table --------------------------------------------------------------------------- */

typedef struct {
    const char *name;
    void *fn;
} Entry;

#define E(f) {#f, (void *)&f}
#define EI(name) {name, (void *)&nvn_ignored}

static const Entry g_entries[] = {
    E(nvnDeviceBuilderSetDefaults),
    E(nvnDeviceBuilderSetFlags),
    E(nvnDeviceInitialize),
    E(nvnDeviceFinalize),
    E(nvnDeviceGetInteger),
    E(nvnDeviceSetWindowOriginMode),
    E(nvnDeviceSetDepthMode),
    E(nvnDeviceGetTextureHandle),
    E(nvnDeviceGetImageHandle),
    E(nvnDeviceFinalizeCommandHandle),
    E(nvnQueueBuilderSetDefaults),
    E(nvnQueueBuilderSetDevice),
    E(nvnQueueBuilderSetFlags),
    E(nvnQueueBuilderSetCommandMemorySize),
    E(nvnQueueBuilderSetComputeMemorySize),
    E(nvnQueueBuilderSetControlMemorySize),
    E(nvnQueueBuilderSetCommandFlushThreshold),
    E(nvnQueueBuilderSetPrimaryQueue),
    E(nvnQueueInitialize),
    E(nvnQueueFinalize),
    E(nvnQueueSubmitCommands),
    E(nvnQueueFlush),
    E(nvnQueueFinish),
    E(nvnQueueFenceSync),
    E(nvnQueueWaitSync),
    E(nvnQueuePresentTexture),
    E(nvnSyncInitialize),
    E(nvnSyncFinalize),
    E(nvnSyncWait),
    E(nvnMemoryPoolBuilderSetDefaults),
    E(nvnMemoryPoolBuilderSetDevice),
    E(nvnMemoryPoolBuilderSetFlags),
    E(nvnMemoryPoolBuilderSetStorage),
    E(nvnMemoryPoolInitialize),
    E(nvnMemoryPoolFinalize),
    E(nvnMemoryPoolMap),
    E(nvnMemoryPoolFlushMappedRange),
    E(nvnMemoryPoolInvalidateMappedRange),
    E(nvnMemoryPoolGetBufferAddress),
    E(nvnMemoryPoolGetFlags),
    E(nvnBufferBuilderSetDefaults),
    E(nvnBufferBuilderSetDevice),
    E(nvnBufferBuilderSetStorage),
    E(nvnBufferInitialize),
    E(nvnBufferFinalize),
    E(nvnBufferGetAddress),
    E(nvnBufferGetMemoryPool),
    E(nvnBufferGetSize),
    E(nvnBufferMap),
    E(nvnBufferFlushMappedRange),
    E(nvnBufferInvalidateMappedRange),
    E(nvnTextureBuilderSetDefaults),
    E(nvnTextureBuilderSetDevice),
    E(nvnTextureBuilderSetFlags),
    E(nvnTextureBuilderSetTarget),
    E(nvnTextureBuilderSetFormat),
    E(nvnTextureBuilderSetWidth),
    E(nvnTextureBuilderSetHeight),
    E(nvnTextureBuilderSetDepth),
    E(nvnTextureBuilderSetSize1D),
    E(nvnTextureBuilderSetSize2D),
    E(nvnTextureBuilderSetSize3D),
    E(nvnTextureBuilderSetLevels),
    E(nvnTextureBuilderSetSamples),
    E(nvnTextureBuilderSetStride),
    E(nvnTextureBuilderSetStorage),
    E(nvnTextureBuilderSetPackagedTextureLayout),
    E(nvnTextureBuilderGetWidth),
    E(nvnTextureBuilderGetHeight),
    E(nvnTextureBuilderGetStorageSize),
    E(nvnTextureBuilderGetStorageAlignment),
    E(nvnTextureInitialize),
    E(nvnTextureFinalize),
    E(nvnTextureGetWidth),
    E(nvnTextureGetHeight),
    E(nvnTextureGetFormat),
    E(nvnTextureGetFlags),
    E(nvnTextureGetTarget),
    E(nvnTextureGetStorageSize),
    E(nvnTextureWriteTexels),
    E(nvnTextureReadTexels),
    E(nvnTextureFlushTexels),
    E(nvnTextureInvalidateTexels),
    E(nvnTextureViewSetDefaults),
    E(nvnTextureViewSetLevels),
    E(nvnTextureViewSetLayers),
    E(nvnTextureViewSetFormat),
    E(nvnTextureViewSetTarget),
    E(nvnTextureViewSetSwizzle),
    E(nvnTextureViewSetDepthStencilMode),
    E(nvnTexturePoolInitialize),
    E(nvnTexturePoolFinalize),
    E(nvnTexturePoolGetMemoryPool),
    E(nvnTexturePoolGetMemoryOffset),
    E(nvnTexturePoolGetSize),
    E(nvnTexturePoolRegisterTexture),
    E(nvnTexturePoolRegisterImage),
    E(nvnSamplerPoolInitialize),
    {"nvnSamplerPoolFinalize", (void *)&nvnTexturePoolFinalize},
    {"nvnSamplerPoolGetMemoryPool", (void *)&nvnTexturePoolGetMemoryPool},
    {"nvnSamplerPoolGetMemoryOffset", (void *)&nvnTexturePoolGetMemoryOffset},
    {"nvnSamplerPoolGetSize", (void *)&nvnTexturePoolGetSize},
    E(nvnSamplerPoolRegisterSampler),
    E(nvnSamplerPoolRegisterSamplerBuilder),
    E(nvnSamplerBuilderSetDevice),
    E(nvnSamplerBuilderSetMinMagFilter),
    E(nvnSamplerBuilderSetWrapMode),
    E(nvnSamplerBuilderSetLodClamp),
    E(nvnSamplerBuilderSetLodBias),
    E(nvnSamplerBuilderSetCompare),
    E(nvnSamplerBuilderSetBorderColor),
    E(nvnSamplerBuilderSetMaxAnisotropy),
    E(nvnSamplerBuilderSetReductionFilter),
    E(nvnSamplerInitialize),
    E(nvnSamplerFinalize),
    E(nvnProgramInitialize),
    E(nvnProgramSetShaders),
    E(nvnProgramFinalize),
    E(nvnWindowBuilderSetDefaults),
    E(nvnWindowBuilderSetDevice),
    E(nvnWindowBuilderSetNativeWindow),
    E(nvnWindowBuilderSetPresentInterval),
    E(nvnWindowBuilderSetTextures),
    E(nvnWindowInitialize),
    E(nvnWindowFinalize),
    E(nvnWindowAcquireTexture),
    E(nvnWindowGetPresentInterval),
    E(nvnWindowSetPresentInterval),
    E(nvnWindowSetCrop),
    E(nvnCommandBufferInitialize),
    E(nvnCommandBufferFinalize),
    E(nvnCommandBufferSetMemoryCallback),
    E(nvnCommandBufferSetMemoryCallbackData),
    E(nvnCommandBufferAddCommandMemory),
    E(nvnCommandBufferAddControlMemory),
    E(nvnCommandBufferBeginRecording),
    E(nvnCommandBufferEndRecording),
    E(nvnCommandBufferGetCommandMemoryUsed),
    E(nvnCommandBufferGetControlMemoryUsed),
    E(nvnCommandBufferSetRecordingMode),
    E(nvnCommandBufferSetCopyRowStride),
    E(nvnCommandBufferSetCopyImageStride),
    E(nvnCommandBufferSetRenderTargets),
    E(nvnCommandBufferSetViewports),
    E(nvnCommandBufferSetViewport),
    E(nvnCommandBufferSetDepthRanges),
    E(nvnCommandBufferSetDepthRange),
    E(nvnCommandBufferSetScissors),
    E(nvnCommandBufferSetScissor),
    E(nvnCommandBufferClearColor),
    E(nvnCommandBufferClearDepthStencil),
    E(nvnCommandBufferBindProgram),
    E(nvnCommandBufferBindUniformBuffer),
    E(nvnCommandBufferBindStorageBuffer),
    E(nvnCommandBufferBindVertexBuffer),
    E(nvnCommandBufferBindTexture),
    E(nvnCommandBufferBindImage),
    E(nvnCommandBufferBindVertexAttribState),
    E(nvnCommandBufferBindVertexStreamState),
    E(nvnCommandBufferBindBlendState),
    E(nvnCommandBufferBindColorState),
    E(nvnCommandBufferBindChannelMaskState),
    E(nvnCommandBufferBindDepthStencilState),
    E(nvnCommandBufferBindPolygonState),
    E(nvnCommandBufferBindMultisampleState),
    E(nvnCommandBufferSetTexturePool),
    E(nvnCommandBufferSetSamplerPool),
    E(nvnCommandBufferDrawArrays),
    E(nvnCommandBufferDrawArraysInstanced),
    E(nvnCommandBufferDrawElements),
    E(nvnCommandBufferDrawElementsBaseVertex),
    E(nvnCommandBufferDrawElementsInstanced),
    E(nvnCommandBufferDrawArraysIndirect),
    E(nvnCommandBufferDrawElementsIndirect),
    E(nvnCommandBufferDispatchCompute),
    E(nvnCommandBufferBarrier),
    E(nvnCommandBufferFenceSync),
    E(nvnCommandBufferWaitSync),
    E(nvnCommandBufferCopyBufferToBuffer),
    E(nvnCommandBufferCopyBufferToTexture),
    E(nvnCommandBufferCopyTextureToTexture),
    E(nvnCommandBufferCopyTextureToBuffer),
    E(nvnCommandBufferSetPrimitiveRestart),
    E(nvnCommandBufferSetPatchSize),
    E(nvnCommandBufferSetRasterizerDiscard),
    E(nvnCommandBufferSetPolygonOffsetClamp),
    E(nvnCommandBufferSetDepthBounds),
    E(nvnCommandBufferSetStencilMask),
    E(nvnCommandBufferSetStencilRef),
    E(nvnCommandBufferSetStencilValueMask),
    E(nvnCommandBufferReportCounter),
    E(nvnCommandBufferResetCounter),
    E(nvnCommandBufferBeginTransformFeedback),
    E(nvnCommandBufferEndTransformFeedback),
    E(nvnCommandBufferBindTransformFeedbackBuffer),
    E(nvnCommandBufferDrawTransformFeedback),
    E(nvnCommandBufferSetTiledCacheAction),
    E(nvnCommandBufferSetTiledCacheTileSize),
    EI("nvnCommandBufferSetShaderScratchMemory"),
    EI("nvnCommandBufferPushDebugGroupGraphics"),
    EI("nvnCommandBufferPopDebugGroupGraphics"),
    EI("nvnCommandBufferPushDebugGroupCompute"),
    EI("nvnCommandBufferPopDebugGroupCompute"),
    EI("nvnCommandBufferInsertDebugMarker"),
    EI("nvnTexturePoolSetDebugLabel"),
    EI("nvnSamplerPoolSetDebugLabel"),
    EI("nvnMemoryPoolSetDebugLabel"),
    EI("nvnTextureSetDebugLabel"),
    EI("nvnBufferSetDebugLabel"),
    EI("nvnProgramSetDebugLabel"),
    EI("nvnSyncSetDebugLabel"),
    EI("nvnQueueSetDebugLabel"),
    EI("nvnWindowSetDebugLabel"),
    EI("nvnCommandBufferSetDebugLabel"),
    EI("nvnSamplerSetDebugLabel"),
    /* NVN coverage batch 2: */
    E(nvnCommandBufferBindCoverageModulationTable),
    E(nvnCommandBufferBindImages),
    E(nvnCommandBufferBindSeparateSampler),
    E(nvnCommandBufferBindSeparateSamplers),
    E(nvnCommandBufferBindSeparateTexture),
    E(nvnCommandBufferBindSeparateTextures),
    E(nvnCommandBufferBindStorageBuffers),
    E(nvnCommandBufferBindTextures),
    E(nvnCommandBufferBindTransformFeedbackBuffers),
    E(nvnCommandBufferBindUniformBuffers),
    E(nvnCommandBufferBindVertexBuffers),
    E(nvnCommandBufferCallCommands),
    E(nvnCommandBufferClearBuffer),
    E(nvnCommandBufferClearColori),
    E(nvnCommandBufferClearColorui),
    E(nvnCommandBufferClearTexture),
    E(nvnCommandBufferClearTexturei),
    E(nvnCommandBufferClearTextureui),
    E(nvnCommandBufferCopyCommands),
    E(nvnCommandBufferDiscardColor),
    E(nvnCommandBufferDiscardDepthStencil),
    E(nvnCommandBufferDispatchComputeIndirect),
    E(nvnCommandBufferDownsample),
    E(nvnCommandBufferDownsampleTextureView),
    E(nvnCommandBufferDrawTexture),
    E(nvnCommandBufferGetCommandMemoryFree),
    E(nvnCommandBufferGetCommandMemorySize),
    E(nvnCommandBufferGetControlMemoryFree),
    E(nvnCommandBufferGetControlMemorySize),
    E(nvnCommandBufferGetCopyImageStride),
    E(nvnCommandBufferGetCopyRowStride),
    E(nvnCommandBufferGetMemoryCallback),
    E(nvnCommandBufferGetMemoryCallbackData),
    E(nvnCommandBufferIsRecording),
    E(nvnCommandBufferMultiDrawArraysIndirectCount),
    E(nvnCommandBufferMultiDrawElementsIndirectCount),
    E(nvnCommandBufferPauseTransformFeedback),
    E(nvnCommandBufferReportValue),
    E(nvnCommandBufferResolveDepthBuffer),
    E(nvnCommandBufferResumeTransformFeedback),
    E(nvnCommandBufferSetAlphaRef),
    E(nvnCommandBufferSetBlendColor),
    E(nvnCommandBufferSetCommandMemoryCallbackEnabled),
    E(nvnCommandBufferSetComputeEnable),
    E(nvnCommandBufferSetComputeEnableConditional),
    E(nvnCommandBufferSetConservativeRasterDilate),
    E(nvnCommandBufferSetConservativeRasterEnable),
    E(nvnCommandBufferSetControlMemoryCallbackEnabled),
    E(nvnCommandBufferSetCopyEnable),
    E(nvnCommandBufferSetCopyEnableConditional),
    E(nvnCommandBufferSetDepthClamp),
    E(nvnCommandBufferSetInnerTessellationLevels),
    E(nvnCommandBufferSetLineWidth),
    E(nvnCommandBufferSetOuterTessellationLevels),
    E(nvnCommandBufferSetPointSize),
    E(nvnCommandBufferSetProgramSubroutines),
    E(nvnCommandBufferSetRenderEnable),
    E(nvnCommandBufferSetRenderEnableConditional),
    E(nvnCommandBufferSetSampleMask),
    E(nvnCommandBufferSetSubpixelPrecisionBias),
    E(nvnCommandBufferSetViewportSwizzles),
    E(nvnCommandBufferSignalEvent),
    E(nvnCommandBufferTiledDownsample),
    E(nvnCommandBufferTiledDownsampleTextureView),
    E(nvnCommandBufferUpdateUniformBuffer),
    E(nvnCommandBufferWaitEvent),
    E(nvnDeviceGenerateDebugDomainId),
    E(nvnDeviceGetCurrentTimestampInNanoseconds),
    E(nvnDeviceGetSeparateSamplerHandle),
    E(nvnDeviceGetSeparateTextureHandle),
    E(nvnDeviceGetTexelFetchHandle),
    E(nvnDeviceGetTimestampInNanoseconds),
    E(nvnDeviceInstallDebugCallback),
    E(nvnDeviceIsExternalDebuggerAttached),
    E(nvnDeviceRegisterFastClearColor),
    E(nvnDeviceRegisterFastClearColori),
    E(nvnDeviceRegisterFastClearColorui),
    E(nvnDeviceRegisterFastClearDepth),
    E(nvnDeviceRegisterFastClearStencil),
    E(nvnDeviceSetIntermediateShaderCache),
    E(nvnDeviceWalkDebugDatabase),
    E(nvnEventFinalize),
    E(nvnEventGetValue),
    E(nvnEventInitialize),
    E(nvnEventSignal),
    E(nvnMemoryPoolMapVirtual),
    E(nvnProgramBuilderGetDevice),
    E(nvnProgramBuilderGetSampleShading),
    E(nvnProgramBuilderGetShaderCount),
    E(nvnProgramBuilderGetShaders),
    E(nvnProgramBuilderSetDefaults),
    E(nvnProgramBuilderSetDevice),
    E(nvnProgramBuilderSetSampleShading),
    E(nvnProgramBuilderSetShaders),
    E(nvnProgramGetScratchBytesPerWarp),
    E(nvnProgramInitializeFromBuilder),
    E(nvnProgramSetSampleShading),
    E(nvnProgramSetShadersExt),
    E(nvnProgramSetSubroutineLinkage),
    E(nvnQueueGetError),
    E(nvnQueueGetTotalCommandMemoryUsed),
    E(nvnQueueGetTotalComputeMemoryUsed),
    E(nvnQueueGetTotalControlMemoryUsed),
    E(nvnQueueResetMemoryUsageCounts),
    E(nvnTextureBuilderGetViewOffset),
    E(nvnTextureGetViewOffset),
    E(nvnTextureReadTexelsStrided),
    E(nvnTextureWriteTexelsStrided),
    E(nvnWindowSetNumActiveTextures),
    EI("nvnCommandBufferInsertCheckpointDynamic"),
    EI("nvnCommandBufferInsertCheckpointStatic"),
    EI("nvnCommandBufferInsertDebugMarkerCompute"),
    EI("nvnCommandBufferInsertDebugMarkerGraphics"),
    EI("nvnCommandBufferPopDebugGroup"),
    EI("nvnCommandBufferPushDebugGroup"),
    EI("nvnCommandBufferRestoreZCullData"),
    EI("nvnCommandBufferSaveZCullData"),
    EI("nvnDeviceSetAutomaticCheckpointsByDebugGroup"),
    EI("nvnDeviceSetAutomaticCheckpointsEnable"),
    EI("nvnDeviceSetAutomaticCheckpointsMask"),
    EI("nvnDeviceSetAutomaticCheckpointsSamplingInterval"),
    EI("nvnDeviceSetCheckpointCallStacksEnable"),
    EI("nvnDeviceSetCheckpointMaxCallStacksDepth"),
    EI("nvnDeviceSetDebugLabel"),
    EI("nvnProgramBuilderSetDebugDataHashes"),
    /* NVN2 entry points with no Switch 1 counterpart (S2): */
    E(nvnCommandBufferBeginDeviceCommands),
    E(nvnCommandBufferBindAccelerationStructure),
    E(nvnCommandBufferBindAccelerationStructures),
    E(nvnCommandBufferBindAccelerationStructuresDeferred),
    E(nvnCommandBufferBindDeviceMessageBuffer),
    E(nvnCommandBufferBindDeviceMessageBufferDeferred),
    E(nvnCommandBufferBindImagesDeferred),
    E(nvnCommandBufferBindSeparateSamplersDeferred),
    E(nvnCommandBufferBindSeparateTexturesDeferred),
    E(nvnCommandBufferBindShadingRateImage),
    E(nvnCommandBufferBindStorageBuffersDeferred),
    E(nvnCommandBufferBindTexturesDeferred),
    E(nvnCommandBufferBindUniformBuffersDeferred),
    E(nvnCommandBufferBuildAccelerationStructures),
    E(nvnCommandBufferCompactAccelerationStructure),
    E(nvnCommandBufferComputeDirtyTileMap),
    E(nvnCommandBufferComputeDirtyTileMapEx),
    E(nvnCommandBufferCopyAccelerationStructure),
    E(nvnCommandBufferDispatchRays),
    E(nvnCommandBufferDispatchRaysIndirect),
    E(nvnCommandBufferDrawMeshTasks),
    E(nvnCommandBufferDrawMeshTasks3D),
    E(nvnCommandBufferDrawMeshTasks3DIndirect),
    E(nvnCommandBufferDrawMeshTasksIndirect),
    E(nvnCommandBufferEnableExclusiveScissor),
    E(nvnCommandBufferEndDeviceCommands),
    E(nvnCommandBufferEvaluateDlss),
    E(nvnCommandBufferGetAccelerationStructureVisualizationData),
    E(nvnCommandBufferMultiDrawMeshTasks3DIndirect),
    E(nvnCommandBufferMultiDrawMeshTasks3DIndirectCount),
    E(nvnCommandBufferMultiDrawMeshTasksIndirect),
    E(nvnCommandBufferMultiDrawMeshTasksIndirectCount),
    E(nvnCommandBufferOverrideSubtileSize),
    E(nvnCommandBufferPushComputeConstants),
    E(nvnCommandBufferPushComputeConstantsDeferred),
    E(nvnCommandBufferPushGraphicsConstants),
    E(nvnCommandBufferPushGraphicsConstantsDeferred),
    E(nvnCommandBufferRelocateAccelerationStructure),
    E(nvnCommandBufferResetDeviceMessageBuffer),
    E(nvnCommandBufferResetDeviceMessageBufferDeferred),
    E(nvnCommandBufferSetColorReductionEnable),
    E(nvnCommandBufferSetColorReductionThresholds),
    E(nvnCommandBufferSetComputeOverlapMode),
    E(nvnCommandBufferSetComputeWorkloadPriority),
    E(nvnCommandBufferSetConservativeRasterMode),
    E(nvnCommandBufferSetExclusiveScissor),
    E(nvnCommandBufferSetExclusiveScissors),
    E(nvnCommandBufferSetFloatBlendClamp),
    E(nvnCommandBufferSetGeometryProcessingMode),
    E(nvnCommandBufferSetGraphicsWorkloadPriority),
    E(nvnCommandBufferSetProvokingVertexMode),
    E(nvnCommandBufferSetRepresentativeFragmentTest),
    E(nvnCommandBufferSetResourceOccupancy),
    E(nvnCommandBufferSetShadingRatePaletteMode),
    E(nvnCommandBufferSetStencilCullCriteria),
    E(nvnCommandBufferSetZCullZF32CompressionEnable),
    E(nvnCommandBufferShadingRateImagePalette),
    E(nvnCommandBufferSubmitDeviceCommands),
    E(nvnDeviceCalculateAccelerationStructureMemoryRequirements),
    E(nvnDeviceCommandBufferGetHandle),
    E(nvnDeviceCommandBufferSetCommandMemorySize),
    E(nvnDeviceCommandBufferSetComputeMemorySize),
    E(nvnDeviceCommandBufferSetDefaults),
    E(nvnDeviceCommandBufferSetDevice),
    E(nvnDeviceCommandBufferSetStorage),
    E(nvnDeviceCompactAccelerationStructure),
    E(nvnDeviceCopyAccelerationStructure),
    E(nvnDeviceGetCommandHandleMemorySize),
    E(nvnDeviceGetUniformBufferHandle),
    E(nvnDeviceMessageBufferBeginMessages),
    E(nvnDeviceMessageBufferEndMessages),
    E(nvnDeviceMessageBufferGetNextMessage),
    E(nvnDeviceMessageBufferReset),
    E(nvnDeviceMessageBufferSetDefaults),
    E(nvnDeviceMessageBufferSetDevice),
    E(nvnDeviceMessageBufferSetStorage),
    E(nvnDeviceRegisterFastClearColoriIndex),
    E(nvnDeviceRegisterFastClearColorIndex),
    E(nvnDeviceRegisterFastClearColoruiIndex),
    E(nvnDeviceRegisterFastClearDepthIndex),
    E(nvnDeviceRegisterFastClearStencilIndex),
    E(nvnDeviceRelocateAccelerationStructure),
    E(nvnDirtyTileMapParametersGetConstantColorTable),
    E(nvnDirtyTileMapParametersGetDepthStencilMask),
    E(nvnDirtyTileMapParametersGetExpandFootprint),
    E(nvnDirtyTileMapParametersGetInputs),
    E(nvnDirtyTileMapParametersGetOutputs),
    E(nvnDirtyTileMapParametersGetTexture),
    E(nvnDirtyTileMapParametersSetConstantColorTable),
    E(nvnDirtyTileMapParametersSetDefaults),
    E(nvnDirtyTileMapParametersSetDepthStencilMask),
    E(nvnDirtyTileMapParametersSetExpandFootprint),
    E(nvnDirtyTileMapParametersSetInputs),
    E(nvnDirtyTileMapParametersSetOutputs),
    E(nvnDirtyTileMapParametersSetTexture),
    E(nvnDlssNetworkBuilderGetDevice),
    E(nvnDlssNetworkBuilderGetFlags),
    E(nvnDlssNetworkBuilderGetMaxEvaluationEntries),
    E(nvnDlssNetworkBuilderGetMemory),
    E(nvnDlssNetworkBuilderGetMemorySize),
    E(nvnDlssNetworkBuilderGetMethod),
    E(nvnDlssNetworkBuilderGetOptimalSettings),
    E(nvnDlssNetworkBuilderGetOutputResolution),
    E(nvnDlssNetworkBuilderGetPreset),
    E(nvnDlssNetworkBuilderGetStorageSize),
    E(nvnDlssNetworkBuilderGetTextureIDs),
    E(nvnDlssNetworkBuilderGetTexturePool),
    E(nvnDlssNetworkBuilderSetDefaults),
    E(nvnDlssNetworkBuilderSetDevice),
    E(nvnDlssNetworkBuilderSetFlags),
    E(nvnDlssNetworkBuilderSetMaxEvaluationEntries),
    E(nvnDlssNetworkBuilderSetMethod),
    E(nvnDlssNetworkBuilderSetOutputResolution),
    E(nvnDlssNetworkBuilderSetPreset),
    E(nvnDlssNetworkBuilderSetStorage),
    E(nvnDlssNetworkBuilderSetTextureIDs),
    E(nvnDlssNetworkFinalize),
    E(nvnDlssNetworkInitialize),
    E(nvnDlssNetworkResize),
    E(nvnDlssParametersGetBiasCurrentColorSubrectangleBase),
    E(nvnDlssParametersGetDepthSubrectangleBase),
    E(nvnDlssParametersGetEvaluationIndex),
    E(nvnDlssParametersGetHistoryReset),
    E(nvnDlssParametersGetInputColorSubrectangleBase),
    E(nvnDlssParametersGetInputSubrectangleSize),
    E(nvnDlssParametersGetJitterOffset),
    E(nvnDlssParametersGetMotionVectorScale),
    E(nvnDlssParametersGetMotionVectorSubrectangleBase),
    E(nvnDlssParametersGetOutputSubrectangleBase),
    E(nvnDlssParametersGetPreExposure),
    E(nvnDlssParametersSetBiasCurrentColorMask),
    E(nvnDlssParametersSetBiasCurrentColorSubrectangleBase),
    E(nvnDlssParametersSetDefaults),
    E(nvnDlssParametersSetDepth),
    E(nvnDlssParametersSetDepthSubrectangleBase),
    E(nvnDlssParametersSetEvaluationIndex),
    E(nvnDlssParametersSetExposureTexture),
    E(nvnDlssParametersSetHistoryReset),
    E(nvnDlssParametersSetInputColor),
    E(nvnDlssParametersSetInputColorSubrectangleBase),
    E(nvnDlssParametersSetInputSubrectangleSize),
    E(nvnDlssParametersSetJitterOffset),
    E(nvnDlssParametersSetMotionVectors),
    E(nvnDlssParametersSetMotionVectorScale),
    E(nvnDlssParametersSetMotionVectorSubrectangleBase),
    E(nvnDlssParametersSetOutputColor),
    E(nvnDlssParametersSetOutputSubrectangleBase),
    E(nvnDlssParametersSetOverlayDebugLayer),
    E(nvnDlssParametersSetOverlayFullScreen),
    E(nvnDlssParametersSetOverlayJitterDebug),
    E(nvnDlssParametersSetOverlayShowNans),
    E(nvnDlssParametersSetPreExposure),
    E(nvnEventBuilderGetStorage),
    E(nvnMultisampleStateGetSampleLocations),
    E(nvnProgramBuilderGetDebugDataHashes),
    E(nvnProgramBuilderGetMaxCallableRecursionDepth),
    E(nvnProgramBuilderGetMaxTraceRecursionDepth),
    E(nvnProgramBuilderGetProgramRayTracingFlags),
    E(nvnProgramBuilderGetRayTracingModuleCount),
    E(nvnProgramBuilderGetRayTracingModuleData),
    E(nvnProgramBuilderGetSubroutineLinkage),
    E(nvnProgramBuilderGetSubroutineLinkageCount),
    E(nvnProgramBuilderSetMaxCallableRecursionDepth),
    E(nvnProgramBuilderSetMaxTraceRecursionDepth),
    E(nvnProgramBuilderSetProgramRayTracingFlags),
    E(nvnProgramBuilderSetRayTracingModules),
    E(nvnProgramBuilderSetSubroutineLinkage),
    E(nvnProgramGetDeviceComputeMemorySize),
    E(nvnProgramGetShaderGroupHandle),
    E(nvnProgramGetSubtileSize),
    E(nvnQueueGetTotalRayTracingMemoryUsed),
    E(nvnSyncCreateGLSync),
    E(nvnSyncInitializeFromFencedGLSync),
    E(nvnWindowBuilderGetHdrContentMetadata),
    E(nvnWindowBuilderGetHdrDisplayMetadata),
    E(nvnWindowBuilderSetHdrContentMetadata),
    E(nvnWindowBuilderSetHdrDisplayMetadata),
    E(nvnWindowGetHdrContentMetadata),
    E(nvnWindowGetHdrDisplayMetadata),
    E(nvnWindowSetHdrContentMetadata),
    E(nvnWindowSetHdrDisplayMetadata),
};

/* --- movie frames (movie.c) ----------------------------------------------------- */

static const uint32_t k_bad = MAKERESULT(Module_Libnx, LibnxError_BadInput);

bool o2n_nvn_movie_texture(const void *p, int *w, int *h, uint32_t *format)
{
    const NvnTex *t = p;
    if (!t || t->magic != NVN_TEX_MAGIC || !t->slot) {
        return false;
    }
    *w = t->width;
    *h = t->height;
    *format = t->format;
    return true;
}

uint32_t o2n_nvn_movie_write(const void *p, const void *rgba, int w, int h)
{
    const NvnTex *t = p;
    if (!t || t->magic != NVN_TEX_MAGIC || !rgba || w <= 0 || h <= 0 || w > t->width ||
        h > t->height) {
        return k_bad;
    }
    NvnCopyRegion r = {0, 0, 0, w, h, 1};
    size_t row, bytes;
    uint8_t *dst = texel_base(t, &r, &row, &bytes);
    if (dst) {
        const uint8_t *s = rgba;
        for (int y = 0; y < h; y++) {
            o2n_memcpy(dst + (size_t)y * row, s + (size_t)y * (size_t)w * 4, (size_t)w * 4);
        }
        return 0;
    }
    NvnCall c = {.op = NC_TEXELS, .a = {0, t->slot, 0}, .p = {NULL, &r, rgba}};
    return rpc(&c);
}

uint32_t o2n_nvn_movie_signal(void *p)
{
    uint32_t slot = sync_slot(p);
    if (!slot) {
        return k_bad;
    }
    NvnCall c = {.op = NC_SYNC_SIGNAL, .a = {slot}};
    return rpc(&c);
}

void *o2n_nvn_lookup(const char *name)
{
    for (unsigned i = 0; i < sizeof(g_entries) / sizeof(g_entries[0]); i++) {
        if (o2n_strcmp(g_entries[i].name, name) == 0) {
            return g_entries[i].fn;
        }
    }
    return o2n_nvn_state_lookup(name);
}

unsigned o2n_nvn_implemented(void)
{
    return (unsigned)(sizeof(g_entries) / sizeof(g_entries[0]) + o2n_nvn_state_count);
}
