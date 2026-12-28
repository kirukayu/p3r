/*
 * P3R fork (sf165): the GPU's side of gpu_sun_cache (o2n/suncache.h; notes/sun_cache): the stores and the three passes
 * that move depths between them and the sun's shadow map.
 *
 * A store holds one cascade's never moving casters: 1024x1024 texels of R32F, the absolute texel's low ten bits its place, so
 * the window scrolls over it without a copy. Its depths count from the depth the cascade had when the store was started: a
 * window further along the light adds its difference (SunPlan.dz).
 *
 * put:   before a cascade's first draw, its target bound: the store's depths into the whole window, then the places the store has
 *        nothing sound for are emptied with clears. (sf172) Only the part of the window the camera's piece of the cascade covers
 *        seen from the light (o2n_sun_foot): the whole window takes 0.4 ms, the memory's pace. The map is ZF32 with the GPU's
 *        compression, so its texels cannot be written through a colour target.
 * room:  (sf446) the casters that go into the store are drawn into a map of the runtime's own with three times the cascade's depth range, so that nothing of them is
 *        flattened or cut for this window alone; then get from there, then put. Without it (the checks, no memory) they go into the cascade itself between put and get.
 * get:   after the last draw of the casters that go into the store: the plan's places back into it. What lies in an emptied place
 *        is taken as it is; of a new caster's place only what is nearer to the light than the store's own.
 * check: a test's: the map against the store, what differs counted.
 * cells: gpu_sun_cull's (sf167), with get: the largest depth of each cell of 4x4 texels in the places the plan changed, into memory
 *        the CPU reads. The engine side is told once the GPU is done with them (o2n_sun_tick).
 *
 * All of them are recorded into the game's own list between nvn_dk.c's own_begin and own_end (suc_*), which put the game's state
 * back. Service thread.
 */

#include <switch.h>

#include <deko3d.h>
#include <string.h>

#include "nvn_priv.h"
#include "o2n/log.h"
#include "o2n/suncache.h"

#include "suncells_fsh_dksh.h"
#include "sunask_fsh_dksh.h"
#include "suncheck_fsh_dksh.h"
#include "sunget_fsh_dksh.h"
#include "sungetl_fsh_dksh.h"
#include "sunput_fsh_dksh.h"
#include "suntake_fsh_dksh.h"
#include "suntakel_fsh_dksh.h"
#include "upscale_vsh_dksh.h"

/* The data block: what a pass reads lies in a slice, taken in turn. A frame takes at most four (put and get of two cascades;
   eight with the checks, two more for gpu_sun_cull's cells and up to twelve for its check), the GPU is never more than a few
   frames behind, and a check's counts are read twelve presents later: 256 are free again before their turn. */
#define SU_SLICES 256u
#define SU_SLICE 0x400u
#define SU_O_IMG 0x0u  /* image descriptors: 0 the first store, 1 the second, 2 the sun's map */
#define SU_IMG_N 8u    /* ... 3 to 6 what gpu_sun_ask looks at */
#define SU_O_UBO 0x100u /* 48 bytes, the checks' volume behind them; 256-aligned */
#define SU_O_FOUND 0x200u /* a check's counts, 80 bytes */
#define SU_O_REP 0x300u   /* two of the GPU's reports, 16 bytes each: the cells' plan; the samples before and after */
#define SU_O_SMP (SU_SLICES * SU_SLICE)
#define SU_DATA_SIZE (SU_O_SMP + 0x1000u - (SU_O_SMP & 0xFFFu))
_Static_assert(SU_IMG_N * DK_IMAGE_DESCRIPTOR_ALIGNMENT <= SU_O_UBO, "slice layout");
_Static_assert(SU_DATA_SIZE % DK_MEMBLOCK_ALIGNMENT == 0 && SU_DATA_SIZE >= SU_O_SMP + 32u, "data block size");
#define SU_MIN_FREE_MIB 40u /* below this much free memory beside the stores they are not made */
#define SU_CELLS_BYTES (SUN_SPLITS * SUN_CELLS * SUN_CELLS * 4u)
#define SU_JOBS 32u /* plans whose cells are on their way */
_Static_assert(48u + SUN_PLANES * 16u <= SU_O_FOUND - SU_O_UBO && SU_CELLS_BYTES % DK_MEMBLOCK_ALIGNMENT == 0, "slice layout");

enum { SU_VS, SU_PUT, SU_TAKE, SU_GET, SU_CHECK, SU_CELLS, SU_ASK, SU_TAKE_L, SU_GET_L, SU_SH };

static struct {
    bool tried, ready;
    DkMemBlock code, data, mem;
    DkMemBlock cells;            /* gpu_sun_cull: CPU-cached; NULL: it is off */
    DkMemBlock room_mem;         /* (sf446) NULL: there is no map of its own, what goes into the stores is drawn into the cascade */
    DkImage room;
    DkShader sh[SU_SH];
    DkImage store[SUN_SPLITS];
    uint32_t at;                 /* the next slice */
    uint8_t found[SU_SLICES];    /* a check's slice: presents until its counts are read (0: none) */
    uint8_t f_kind[SU_SLICES];
    SunPlan f_plan[SU_SLICES];   /* and what it was a check of */
    struct {
        uint32_t seq;            /* 0: free */
        uint16_t slice;
        uint8_t split, age, seen;
        uint8_t n;
        bool sound;              /* no plan before it was lost since its store started anew */
        SunRect at[SUN_COPIES];  /* in cells, absolute */
    } job[SU_JOBS];
    uint32_t job_at;
    bool lost[SUN_SPLITS];       /* a plan was not carried out: the cells of those after it say nothing about its places */
} g_su;

/* (sf172) What put writes: 0 the whole window, 1 what the camera's piece of the cascade covers. g_o2n_sunc_put_n: the windows'
   texels and those written since the start. */
volatile uint32_t g_o2n_sunc_put = 1;
volatile uint64_t g_o2n_sunc_put_n[2];

/* What the checks found (sun_check.glsl says what each counts), for the log and for a test that looks: texels the store missed
   and texels it had more, right after the copy into it ([0], [1]) and when every kept caster was drawn ([2], [3]): the solid
   ones; from [4] on those beyond an edge's play; from [8] on any difference. */
volatile uint32_t g_o2n_sunc_bad[12];
static struct {
    uint32_t n[3][2][2], runs[2], runs_bad[2][2], worst[2][2], told;
    uint32_t inside[2][2];       /* of the store's more: beyond an edge's play and solid ones in the cascade's volume */
    uint32_t cells, cells_n, cells_late; /* gpu_sun_cull: places done, their cells, presents until then */
    uint32_t hid_runs, hid_bad;  /* its check: segments counted, those with a sample */
    uint64_t hid_samples;
} g_su_w;
/* gpu_sun_cull's check: samples hidden casters passed (a test reads it); it has to stay 0. */
volatile uint64_t g_o2n_sunc_hid_bad;
/* The same for the check of the store: texels it has more inside the cascade's volume, beyond an edge's play. */
volatile uint32_t g_o2n_sunc_inside;
static uint32_t g_su_who; /* detailed reports of this boot */
static const char *const k_su_kind[2] = {"after the copy", "with every caster drawn"};

static uint32_t su_align(uint32_t v, uint32_t a)
{
    return (v + a - 1u) & ~(a - 1u);
}

static uint8_t *su_cpu(uint32_t off)
{
    return (uint8_t *)dkMemBlockGetCpuAddr(g_su.data) + off;
}

static DkGpuAddr su_gpu(uint32_t off)
{
    return dkMemBlockGetGpuAddr(g_su.data) + off;
}

void o2n_sun_device_gone(void)
{
    o2n_sun_cells_set(NULL);
    DkMemBlock *const mb[] = {&g_su.code, &g_su.data, &g_su.mem, &g_su.cells, &g_su.room_mem};
    for (uint32_t i = 0; i < sizeof(mb) / sizeof(mb[0]); i++) {
        if (*mb[i]) {
            dkMemBlockDestroy(*mb[i]);
        }
    }
    memset(&g_su, 0, sizeof(g_su));
    o2n_sun_room_ready(false);
    o2n_sun_plan_ready(false);
}

/* Shaders, the two stores, the data block: once a device. False: gpu_sun_cache stays without its GPU side. */
bool o2n_sun_setup(void)
{
    if (g_su.tried) {
        return g_su.ready;
    }
    g_su.tried = true;
    const struct {
        const uint8_t *data;
        uint32_t size;
    } mods[SU_SH] = {{upscale_vsh_dksh, upscale_vsh_dksh_size},
                     {sunput_fsh_dksh, sunput_fsh_dksh_size},
                     {suntake_fsh_dksh, suntake_fsh_dksh_size},
                     {sunget_fsh_dksh, sunget_fsh_dksh_size},
                     {suncheck_fsh_dksh, suncheck_fsh_dksh_size},
                     {suncells_fsh_dksh, suncells_fsh_dksh_size},
                     {sunask_fsh_dksh, sunask_fsh_dksh_size},
                     {suntakel_fsh_dksh, suntakel_fsh_dksh_size},
                     {sungetl_fsh_dksh, sungetl_fsh_dksh_size}};
    uint32_t off[SU_SH], total = 0;
    for (uint32_t i = 0; i < SU_SH; i++) {
        uint32_t h[4];
        memcpy(h, mods[i].data, sizeof(h));
        if (h[0] != 0x48534B44u || (uint64_t)h[2] + h[3] > mods[i].size || !h[3]) {
            O2N_ERR("NVN: gpu_sun_cache: built-in shader %u is not a DKSH module", i);
            return false;
        }
        off[i] = total;
        total = su_align(total + h[3], DK_SHADER_CODE_ALIGNMENT);
    }
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
    lm.flags = DkImageFlags_UsageRender;
    lm.format = DkImageFormat_R32_Float;
    lm.dimensions[0] = lm.dimensions[1] = SUN_TILE;
    DkImageLayout l;
    const uint32_t e0 = o2n_nvn_dk_errors();
    dkImageLayoutInitialize(&l, &lm);
    if (o2n_nvn_dk_errors() != e0) {
        O2N_ERR("NVN: gpu_sun_cache: the stores' layout: failed");
        return false;
    }
    const uint32_t one = su_align((uint32_t)dkImageLayoutGetSize(&l), dkImageLayoutGetAlignment(&l));
    const uint32_t bytes = su_align(SUN_SPLITS * one, DK_MEMBLOCK_ALIGNMENT);
    uint64_t have = 0, used = 0;
    svcGetInfo(&have, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    const uint64_t free_mib = (have > used ? have - used : 0) >> 20;
    if (free_mib < SU_MIN_FREE_MIB + (bytes >> 20)) {
        O2N_ERR("NVN: gpu_sun_cache: %lu MiB free, not enough for stores of %u KiB; it stays off", (unsigned long)free_mib,
                bytes >> 10);
        return false;
    }
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, bytes);
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_su.mem = o2n_nvn_memblock(&mm);
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, su_align(total + DK_SHADER_CODE_UNUSABLE_SIZE, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    g_su.code = g_su.mem ? o2n_nvn_memblock(&mm) : NULL;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, SU_DATA_SIZE);
    g_su.data = g_su.code ? o2n_nvn_memblock(&mm) : NULL;
    if (!g_su.data) {
        O2N_ERR("NVN: gpu_sun_cache: no memory for its stores (%u KiB), code and data; it stays off", bytes >> 10);
        return false;
    }
    uint8_t *code = dkMemBlockGetCpuAddr(g_su.code);
    for (uint32_t i = 0; i < SU_SH; i++) {
        uint32_t h[4];
        memcpy(h, mods[i].data, sizeof(h));
        memcpy(code + off[i], mods[i].data + h[2], h[3]);
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm, g_su.code, off[i]);
        sm.control = mods[i].data;
        dkShaderInitialize(&g_su.sh[i], &sm);
        if (o2n_nvn_dk_errors() != e0 || !dkShaderIsValid(&g_su.sh[i])) {
            O2N_ERR("NVN: gpu_sun_cache: deko3d refused built-in shader %u; it stays off", i);
            return false;
        }
    }
    memset(dkMemBlockGetCpuAddr(g_su.data), 0, SU_DATA_SIZE);
    for (uint32_t s = 0; s < SUN_SPLITS; s++) {
        dkImageInitialize(&g_su.store[s], &l, g_su.mem, s * one);
        DkImageView v;
        dkImageViewDefaults(&v, &g_su.store[s]);
        for (uint32_t k = 0; k < SU_SLICES; k++) {
            dkImageDescriptorInitialize((DkImageDescriptor *)su_cpu(k * SU_SLICE + SU_O_IMG) + s, &v, false, false);
        }
    }
    DkSampler smp;
    dkSamplerDefaults(&smp);
    smp.minFilter = smp.magFilter = DkFilter_Nearest;
    smp.wrapMode[0] = smp.wrapMode[1] = smp.wrapMode[2] = DkWrapMode_Repeat; /* put reads the store over its seams */
    dkSamplerDescriptorInitialize((DkSamplerDescriptor *)su_cpu(SU_O_SMP), &smp);
    if (o2n_nvn_dk_errors() != e0) {
        O2N_ERR("NVN: gpu_sun_cache: its images and samplers: failed; it stays off");
        return false;
    }
    if (o2n_suncull_wanted()) {
        dkMemBlockMakerDefaults(&mm, g_nvn.dev, SU_CELLS_BYTES);
        mm.flags = DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached; /* written once a frame, read by the CPU only */
        g_su.cells = o2n_nvn_memblock(&mm);
        if (g_su.cells) {
            float *c = dkMemBlockGetCpuAddr(g_su.cells);
            for (uint32_t i = 0; i < SU_CELLS_BYTES / 4u; i++) {
                c[i] = 1.0e30f;
            }
            dkMemBlockFlushCpuCache(g_su.cells, 0, SU_CELLS_BYTES);
            o2n_sun_cells_set(c);
            O2N_INFO("NVN: gpu_sun_cull: %u KiB for the stores' cells", SU_CELLS_BYTES >> 10);
        } else {
            O2N_ERR("NVN: gpu_sun_cull: no memory for its cells (%u KiB); it stays off", SU_CELLS_BYTES >> 10);
        }
    }
    /* (sf446) the map what goes into the stores is drawn into */
    dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
    lm.flags = DkImageFlags_UsageRender | DkImageFlags_HwCompression;
    lm.format = DkImageFormat_ZF32;
    lm.dimensions[0] = lm.dimensions[1] = SUN_TILE;
    dkImageLayoutInitialize(&l, &lm);
    if (o2n_nvn_dk_errors() == e0) {
        dkMemBlockMakerDefaults(&mm, g_nvn.dev, su_align((uint32_t)dkImageLayoutGetSize(&l), DK_MEMBLOCK_ALIGNMENT));
        mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
        g_su.room_mem = o2n_nvn_memblock(&mm);
        if (g_su.room_mem) {
            dkImageInitialize(&g_su.room, &l, g_su.room_mem, 0);
        }
    }
    if (o2n_nvn_dk_errors() != e0 || !g_su.room_mem) {
        O2N_ERR("NVN: gpu_sun_cache: no map of its own for what goes into the stores; it is drawn into the cascades, as far as their depths reach");
    } else {
        o2n_sun_room_ready(true);
    }
    g_su.ready = true;
    O2N_INFO("NVN: gpu_sun_cache: %u stores of %ux%u, %u KiB; %lu MiB were free", SUN_SPLITS, SUN_TILE, SUN_TILE, bytes >> 10,
             (unsigned long)free_mib);
    return true;
}

/* The states every pass here draws with, slice s's descriptors and numbers; map: the sun's map (NULL: the pass reads the store
   only). Everything drawn so far is done with the game's descriptor pools and with what the pass reads. */
static void su_begin(DkCmdBuf cb, uint32_t s, const SunPlan *p, const DkImageView *map, uint32_t frag, bool depth, bool color)
{
    const uint32_t at = s * SU_SLICE;
    if (map) {
        dkImageDescriptorInitialize((DkImageDescriptor *)su_cpu(at + SU_O_IMG) + SUN_SPLITS, map, false, false);
    }
    struct {
        float d[4];
        int32_t o[4];
        float e[4];
        float plane[SUN_PLANES][4];
    } u = {{p->dz, p->quiet, (float)((p->ox - p->vx) & (SUN_TILE - 1)) / (float)SUN_TILE,
            (float)((p->oy - p->vy) & (SUN_TILE - 1)) / (float)SUN_TILE},
           {p->ox, p->oy, p->vx, p->vy},
           {p->slack, (float)p->size, (float)p->nplanes, p->least}, {{0}}};
    memcpy(u.plane, p->plane, sizeof(u.plane));
    const uint32_t ubytes = frag == SU_CHECK ? (uint32_t)sizeof(u) : 48u;
    dkCmdBufBindImageDescriptorSet(cb, su_gpu(at + SU_O_IMG), SU_IMG_N);
    dkCmdBufBindSamplerDescriptorSet(cb, su_gpu(SU_O_SMP), 1);
    dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cb, &rs);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(cb, &cs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    if (!color) {
        cw.masks = 0;
    }
    dkCmdBufBindColorWriteState(cb, &cw);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = depth;
    ds.depthWriteEnable = depth;
    ds.depthCompareOp = DkCompareOp_Always;
    dkCmdBufBindDepthStencilState(cb, &ds);
    const DkShader *const sh[2] = {&g_su.sh[SU_VS], &g_su.sh[frag]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, sh, 2);
    /* through the list: what the CPU writes there could still be an older slice's in the GPU's caches */
    dkCmdBufPushConstants(cb, su_gpu(at + SU_O_UBO), 0x100, 0, ubytes, &u);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, su_gpu(at + SU_O_UBO), 0x100);
    const DkResHandle st = dkMakeTextureHandle(p->split, 0);
    if (map) {
        const DkResHandle h[2] = {dkMakeTextureHandle(SUN_SPLITS, 0), st};
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h, 2);
    } else {
        dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &st, 1);
    }
}

static uint32_t su_take(void)
{
    const uint32_t s = g_su.at;
    g_su.at = (s + 1u) % SU_SLICES;
    return s;
}

static void su_scissor(DkCmdBuf cb, int32_t x, int32_t y, int32_t w, int32_t h)
{
    const DkScissor sc = {(uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h};
    dkCmdBufSetScissors(cb, 0, &sc, 1);
}

static bool su_inside(const SunRect *r, const SunPlan *p)
{
    return r->x0 >= p->ox && r->y0 >= p->oy && r->x1 <= p->ox + p->size && r->y1 <= p->oy + p->size && r->x0 < r->x1 &&
           r->y0 < r->y1;
}

/* (sf446) The runtime's own map as the depth target, its corner the window's; the scissor goes round all that is copied out of it. first: that place is emptied; else it is bound again (the game
   bound its own target or another viewport in between: the cascade's next segment). Whoever read it has to be through: the last cascade's copy. */
void o2n_sun_room(DkCmdBuf cb, const SunPlan *p, const DkViewport *vp, bool first)
{
    DkImageView v;
    dkImageViewDefaults(&v, &g_su.room);
    if (first) {
        dkCmdBufBarrier(cb, DkBarrier_Primitives, 0);
    }
    dkCmdBufBindRenderTargets(cb, NULL, 0, &v);
    dkCmdBufSetViewports(cb, 0, vp, 1);
    SunRect all = {p->size, p->size, 0, 0};
    for (uint32_t i = 0; i < p->ncopy; i++) {
        const SunRect *r = &p->copy[i];
        if (su_inside(r, p)) {
            all.x0 = r->x0 - p->ox < all.x0 ? r->x0 - p->ox : all.x0;
            all.y0 = r->y0 - p->oy < all.y0 ? r->y0 - p->oy : all.y0;
            all.x1 = r->x1 - p->ox > all.x1 ? r->x1 - p->ox : all.x1;
            all.y1 = r->y1 - p->oy > all.y1 ? r->y1 - p->oy : all.y1;
        }
    }
    if (all.x0 >= all.x1 || all.y0 >= all.y1) {
        all = (SunRect){0, 0, 1, 1}; /* nothing is wanted: a draw a pass has to have (suncache.c), one texel nobody reads */
    }
    su_scissor(cb, all.x0, all.y0, all.x1 - all.x0, all.y1 - all.y0);
    if (first) {
        dkCmdBufClearDepthStencil(cb, true, 1.0f, 0, 0);
    }
}

/* The map is the bound depth target and viewport 0 the cascade's. */
void o2n_sun_put(DkCmdBuf cb, const SunPlan *p)
{
    su_begin(cb, su_take(), p, NULL, SU_PUT, true, false);
    int32_t band[SUN_BANDS][2];
    g_o2n_sunc_put_n[0] += (uint64_t)p->size * (uint64_t)p->size;
    if (g_o2n_sunc_put && p->mode == SUN_ON && o2n_sun_foot(p, band)) {
        /* (sf172) only what the camera's piece of the cascade covers seen from the light: nothing reads the map elsewhere */
        const int32_t rows = (p->size + (int32_t)SUN_BANDS - 1) / (int32_t)SUN_BANDS;
        for (uint32_t i = 0; i < SUN_BANDS; i++) {
            const int32_t y = (int32_t)i * rows, h = p->size - y < rows ? p->size - y : rows, x = band[i][0], w = band[i][1] - x;
            if (w > 0 && h > 0) {
                su_scissor(cb, p->vx + x, p->vy + y, w, h);
                dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
                g_o2n_sunc_put_n[1] += (uint64_t)w * (uint64_t)h;
            }
        }
    } else {
        su_scissor(cb, p->vx, p->vy, p->size, p->size);
        dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
        g_o2n_sunc_put_n[1] += (uint64_t)p->size * (uint64_t)p->size;
    }
    for (uint32_t i = 0; i < p->nclear && !p->room; i++) { /* (sf446) with a room the store has these places by now */
        const SunRect *r = &p->clear[i];
        if (su_inside(r, p)) {
            su_scissor(cb, r->x0 - p->ox + p->vx, r->y0 - p->oy + p->vy, r->x1 - r->x0, r->y1 - r->y0);
            dkCmdBufClearDepthStencil(cb, true, 1.0f, 0, 0);
        }
    }
}

/* A draw over each piece of r in the store: it lies over the seams in up to four. */
static void su_pieces(DkCmdBuf cb, const SunRect *r)
{
    for (int32_t y = r->y0; y < r->y1;) {
        const int32_t sy = y & (SUN_TILE - 1), h = r->y1 - y < SUN_TILE - sy ? r->y1 - y : SUN_TILE - sy;
        for (int32_t x = r->x0; x < r->x1;) {
            const int32_t sx = x & (SUN_TILE - 1), w = r->x1 - x < SUN_TILE - sx ? r->x1 - x : SUN_TILE - sx;
            su_scissor(cb, sx, sy, w, h);
            dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
            x += w;
        }
        y += h;
    }
}

static void su_store_target(DkCmdBuf cb, const SunPlan *p)
{
    DkImageView v;
    dkImageViewDefaults(&v, &g_su.store[p->split]);
    const DkImageView *t[1] = {&v};
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    const DkViewport vp = {0.0f, 0.0f, (float)SUN_TILE, (float)SUN_TILE, 0.0f, 1.0f};
    dkCmdBufSetViewports(cb, 0, &vp, 1);
}

/* gpu_sun_cull: the cells of the places the plan changed in its store, a fragment each; the store is bound, its colour writes are
   off. */
static void su_cells(DkCmdBuf cb, const SunPlan *p)
{
    const uint32_t k = g_su.job_at;
    if (!g_su.cells) {
        return;
    }
    if (!p->prev) {
        g_su.lost[p->split] = false;
    }
    if (g_su.job[k].seq) { /* no room (never seen): the stores start anew */
        o2n_sun_cells_lost();
        o2n_sun_plan_fail();
        return;
    }
    g_su.job_at = (k + 1u) % SU_JOBS;
    const uint32_t s = su_take();
    su_begin(cb, s, p, NULL, SU_CELLS, false, false);
    dkCmdBufBindStorageBuffer(cb, DkStage_Fragment, 0, dkMemBlockGetGpuAddr(g_su.cells) + p->split * (SU_CELLS_BYTES / SUN_SPLITS),
                              SU_CELLS_BYTES / SUN_SPLITS);
    uint32_t n = 0;
    for (uint32_t i = 0; i < p->ncopy; i++) {
        const SunRect *r = &p->copy[i];
        if (!su_inside(r, p)) {
            continue;
        }
        const SunRect c = {r->x0 >> SUN_CELL_BITS, r->y0 >> SUN_CELL_BITS, ((r->x1 - 1) >> SUN_CELL_BITS) + 1,
                           ((r->y1 - 1) >> SUN_CELL_BITS) + 1};
        g_su.job[k].at[n++] = c;
        for (int32_t y = c.y0; y < c.y1;) {
            const int32_t sy = y & (SUN_CELLS - 1), h = c.y1 - y < SUN_CELLS - sy ? c.y1 - y : SUN_CELLS - sy;
            for (int32_t x = c.x0; x < c.x1;) {
                const int32_t sx = x & (SUN_CELLS - 1), w = c.x1 - x < SUN_CELLS - sx ? c.x1 - x : SUN_CELLS - sx;
                su_scissor(cb, sx, sy, w, h);
                dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
                x += w;
            }
            y += h;
        }
    }
    *(volatile uint32_t *)su_cpu(s * SU_SLICE + SU_O_REP) = 0;
    dkCmdBufBarrier(cb, DkBarrier_Primitives, 0);
    dkCmdBufReportValue(cb, p->seq, su_gpu(s * SU_SLICE + SU_O_REP));
    g_su.job[k].slice = (uint16_t)s;
    g_su.job[k].split = p->split;
    g_su.job[k].age = g_su.job[k].seen = 0;
    g_su.job[k].n = (uint8_t)n;
    g_su.job[k].sound = !g_su.lost[p->split];
    g_su.job[k].seq = p->seq;
}

/* A plan was not carried out: no plan's cells count until a store starts anew. */
void o2n_sun_cells_lost(void)
{
    for (uint32_t i = 0; i < SUN_SPLITS; i++) {
        g_su.lost[i] = true;
    }
}

/* Each present: the cells the GPU is done with, for the engine side to read. The GPU does not cache them and was idle before it
   wrote the plan's number; that number was seen two presents ago. */
static void su_cells_tick(void)
{
    if (!g_su.cells) {
        return;
    }
    for (uint32_t i = 0; i < SU_JOBS; i++) { /* the oldest first */
        const uint32_t k = (g_su.job_at + i) % SU_JOBS;
        if (!g_su.job[k].seq) {
            continue;
        }
        g_su.job[k].age += g_su.job[k].age < 255u;
        if (g_su.job[k].seen < 2u) {
            g_su.job[k].seen += *(volatile uint32_t *)su_cpu(g_su.job[k].slice * SU_SLICE + SU_O_REP) == g_su.job[k].seq;
            continue;
        }
        const uint32_t base = g_su.job[k].split * (SU_CELLS_BYTES / SUN_SPLITS);
        for (uint32_t j = 0; j < g_su.job[k].n; j++) {
            const SunRect *c = &g_su.job[k].at[j];
            const int32_t x0 = c->x0 & (SUN_CELLS - 1), w = c->x1 - c->x0;
            for (int32_t y = c->y0; y < c->y1; y++) {
                uint8_t *row = (uint8_t *)dkMemBlockGetCpuAddr(g_su.cells) + base + (uint32_t)(y & (SUN_CELLS - 1)) * SUN_CELLS * 4u;
                if (x0 + w > SUN_CELLS) {
                    armDCacheFlush(row, SUN_CELLS * 4u);
                } else {
                    armDCacheFlush(row + x0 * 4, (size_t)w * 4u);
                }
            }
            g_su_w.cells_n += (uint32_t)(w * (c->y1 - c->y0));
        }
        g_su_w.cells++;
        g_su_w.cells_late += g_su.job[k].age;
        if (g_su.job[k].sound) {
            o2n_sun_cells_done(g_su.job[k].split, g_su.job[k].seq);
        }
        g_su.job[k].seq = 0;
    }
}

/* gpu_sun_cull's check: the samples passed so far, before the first draw of the hidden casters in a segment of the cascade and
   after its last. */
void o2n_sun_count(DkCmdBuf cb, const SunPlan *p, bool end)
{
    static uint32_t s;
    if (!end) {
        s = su_take();
        memset(su_cpu(s * SU_SLICE + SU_O_REP), 0, 32);
        dkCmdBufReportCounter(cb, DkCounter_SamplesPassed, su_gpu(s * SU_SLICE + SU_O_REP));
        return;
    }
    dkCmdBufReportCounter(cb, DkCounter_SamplesPassed, su_gpu(s * SU_SLICE + SU_O_REP + 16u));
    g_su.found[s] = 12u;
    g_su.f_kind[s] = 2u;
    g_su.f_plan[s] = *p;
}

void o2n_sun_get(DkCmdBuf cb, const SunPlan *p, const DkImageView *map)
{
    DkImageView own;
    const uint32_t take = map ? SU_TAKE : SU_TAKE_L, get = map ? SU_GET : SU_GET_L;
    if (!map) { /* (sf446) */
        dkImageViewDefaults(&own, &g_su.room);
        map = &own;
    }
    su_begin(cb, su_take(), p, map, p->nclear ? take : get, false, true);
    su_store_target(cb, p);
    /* No barriers in between, although places share texels and SU_GET reads the store it writes: a texel of the map has one depth,
       so whatever state of the store is read, what is left in the end is that depth or a nearer one of the store's own. */
    for (uint32_t i = 0; i < p->ncopy; i++) {
        if (i && i == p->nclear) {
            const DkShader *const sh = &g_su.sh[get];
            dkCmdBufBindShaders(cb, DkStageFlag_Fragment, &sh, 1);
        }
        if (su_inside(&p->copy[i], p)) {
            su_pieces(cb, &p->copy[i]);
        }
    }
    if (p->cells) {
        su_cells(cb, p);
    }
}

/* kind: 0 right after the copy, 1 when every kept caster was drawn. */
void o2n_sun_check(DkCmdBuf cb, const SunPlan *p, const DkImageView *map, uint32_t kind)
{
    const uint32_t s = su_take();
    static const uint32_t k_none[20] = {0, 0, 0, 0, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0};
    dkCmdBufPushData(cb, su_gpu(s * SU_SLICE + SU_O_FOUND), k_none, sizeof(k_none));
    dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_Shader);
    su_begin(cb, s, p, map, SU_CHECK, false, false);
    su_store_target(cb, p);
    dkCmdBufBindStorageBuffer(cb, DkStage_Fragment, 0, su_gpu(s * SU_SLICE + SU_O_FOUND), 0x60);
    const SunRect win = {p->ox, p->oy, p->ox + p->size, p->oy + p->size};
    su_pieces(cb, &win);
    g_su.found[s] = 12u;
    g_su.f_kind[s] = (uint8_t)(kind & 1u);
    g_su.f_plan[s] = *p;
}

/* (sf311) gpu_sun_ask: does the sun light anything? Its shadows are in the screen's mask, its light is not drawn yet. Half the view's size and no targets: a block of 2x2 pixels in which the light's own tests
   (notes/sun_ask/sun_ask.glsl) find one lit lets a sample through between the two reports at rep. v: depth, G-buffer B, the mask, normals. */
void o2n_sun_ask(DkCmdBuf cb, const DkImageView v[4], DkBufExtents view, DkBufExtents light, uint32_t w, uint32_t h, DkGpuAddr rep)
{
    const uint32_t at = su_take() * SU_SLICE;
    DkResHandle t[4];
    for (uint32_t i = 0; i < 4u; i++) {
        dkImageDescriptorInitialize((DkImageDescriptor *)su_cpu(at + SU_O_IMG) + SUN_SPLITS + 1u + i, &v[i], false, false);
        t[i] = dkMakeTextureHandle(SUN_SPLITS + 1u + i, 0);
    }
    dkCmdBufBindRenderTargets(cb, NULL, 0, NULL);
    dkCmdBufBindImageDescriptorSet(cb, su_gpu(at + SU_O_IMG), SU_IMG_N);
    dkCmdBufBindSamplerDescriptorSet(cb, su_gpu(SU_O_SMP), 1);
    dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cb, &rs);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(cb, &cs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    cw.masks = 0;
    dkCmdBufBindColorWriteState(cb, &cw);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(cb, &ds);
    const DkShader *const sh[2] = {&g_su.sh[SU_VS], &g_su.sh[SU_ASK]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, sh, 2);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 3, view.addr, view.size);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 4, light.addr, light.size);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, t, 4);
    const DkViewport vp = {0.0f, 0.0f, (float)((w + 1u) / 2u), (float)((h + 1u) / 2u), 0.0f, 1.0f};
    dkCmdBufSetViewports(cb, 0, &vp, 1);
    su_scissor(cb, 0, 0, (int32_t)((w + 1u) / 2u), (int32_t)((h + 1u) / 2u));
    dkCmdBufReportCounter(cb, DkCounter_SamplesPassed, rep);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    dkCmdBufReportCounter(cb, DkCounter_SamplesPassed, rep + 16u);
}

/* Each present: the counts of checks twelve presents old. */
void o2n_sun_tick(void)
{
    if (!g_su.ready) {
        return;
    }
    su_cells_tick();
    for (uint32_t s = 0; s < SU_SLICES; s++) {
        if (!g_su.found[s] || --g_su.found[s]) {
            continue;
        }
        if (g_su.f_kind[s] == 2u) { /* gpu_sun_cull's check */
            const volatile uint64_t *c = (const volatile uint64_t *)(const volatile void *)su_cpu(s * SU_SLICE + SU_O_REP);
            const uint64_t got = c[2] - c[0];
            g_su_w.hid_runs++;
            if (got) {
                const SunPlan *p = &g_su.f_plan[s];
                static uint32_t told;
                g_su_w.hid_bad++;
                g_su_w.hid_samples += got;
                g_o2n_sunc_hid_bad += got;
                if (told < 24u) {
                    told++;
                    O2N_INFO("NVN: sun cull check: plan %u, cascade %u: the hidden casters passed %lu samples; the window at %d,%d",
                             p->seq, p->split, (unsigned long)got, p->ox, p->oy);
                }
            }
            continue;
        }
        const volatile uint32_t *f = (const volatile uint32_t *)su_cpu(s * SU_SLICE + SU_O_FOUND);
        const uint32_t kind = g_su.f_kind[s];
        const SunPlan *p = &g_su.f_plan[s];
        g_su_w.runs[kind]++;
        g_su_w.inside[kind][0] += f[16];
        g_su_w.inside[kind][1] += f[17];
        g_o2n_sunc_inside += f[16];
        for (uint32_t k = 0; k < 2u; k++) {
            const uint32_t any = f[k], beyond = f[12u + k], solid = f[14u + k];
            g_su_w.n[0][kind][k] += solid;
            g_su_w.n[1][kind][k] += beyond;
            g_su_w.n[2][kind][k] += any;
            g_o2n_sunc_bad[2u * kind + k] += solid;
            g_o2n_sunc_bad[4u + 2u * kind + k] += beyond;
            g_o2n_sunc_bad[8u + 2u * kind + k] += any;
            if (!solid) {
                continue;
            }
            g_su_w.runs_bad[kind][k]++;
            g_su_w.worst[kind][k] = f[2u + k] > g_su_w.worst[kind][k] ? f[2u + k] : g_su_w.worst[kind][k];
            if (g_su_w.told < 12u) {
                g_su_w.told++;
                O2N_INFO("NVN: sun cache check: plan %u after %u, cascade %u, %s: %u texels %s (the most %u steps over the slack of "
                         "%u), %u,%u to %u,%u; the window at %d,%d, depth %d, %u instances into the store, %u left out",
                         p->seq, p->prev, p->split, k_su_kind[kind], solid, k ? "with more in the store" : "missing in the store",
                         f[2u + k], (uint32_t)(p->slack * 65535.0f), f[4u + k], f[6u + k], f[8u + k], f[10u + k], p->ox, p->oy,
                         (int)(p->dz * 65535.0f), p->insts, p->more);
                for (uint32_t i = 0; i < p->ncopy && g_su_who < 24u; i++) {
                    const SunRect *r = &p->copy[i];
                    O2N_INFO("NVN: sun cache check:   %s %d,%d to %d,%d", i < p->nclear ? "emptied" : "a new one's", r->x0 - p->ox,
                             r->y0 - p->oy, r->x1 - p->ox, r->y1 - p->oy);
                }
                if (g_su_who < 24u) {
                    g_su_who++;
                    o2n_suncache_who(p->split, p->ox + (int32_t)((f[4u + k] + f[8u + k]) / 2u),
                                     p->oy + (int32_t)((f[6u + k] + f[10u + k]) / 2u));
                }
            }
        }
    }
}

/* The frame pacing window's line of the checks. */
void o2n_sun_window_log(void)
{
    for (uint32_t k = 0; k < 2u; k++) {
        if (g_su_w.runs[k]) {
            O2N_INFO("frame pacing: sun cache check %s: %u cascades looked at; missing in the store: %u of them, %u texels, the most "
                     "%u steps; more in the store: %u of them, %u texels, the most %u steps",
                     k_su_kind[k], g_su_w.runs[k], g_su_w.runs_bad[k][0], g_su_w.n[0][k][0], g_su_w.worst[k][0],
                     g_su_w.runs_bad[k][1], g_su_w.n[0][k][1], g_su_w.worst[k][1]);
            O2N_INFO("frame pacing:   edges and ends of the range (allowed): beyond an edge's play %u missing, %u more; any "
                     "difference %u missing, %u more",
                     g_su_w.n[1][k][0], g_su_w.n[1][k][1], g_su_w.n[2][k][0], g_su_w.n[2][k][1]);
            O2N_INFO("frame pacing:   of what the store has more, in the cascade's volume (big casters that the engine bends away "
                     "from the light at the near end, vertex by vertex): %u texels beyond an edge's play, %u solid",
                     g_su_w.inside[k][0], g_su_w.inside[k][1]);
        }
    }
    if (g_su_w.cells) {
        O2N_INFO("frame pacing: sun cull: the cells: %u plans done, %u cells each, %u presents later", g_su_w.cells,
                 g_su_w.cells_n / g_su_w.cells, g_su_w.cells_late / g_su_w.cells);
    }
    if (g_su_w.hid_runs) {
        O2N_INFO("frame pacing: sun cull check: %u segments of hidden casters drawn; %u of them passed samples, %lu in all (has to "
                 "be 0)", g_su_w.hid_runs, g_su_w.hid_bad, (unsigned long)g_su_w.hid_samples);
    }
    memset(&g_su_w, 0, sizeof(g_su_w));
}
