/*
 * P3R fork (sf171), gpu_box_blur (o2n/config.h; notes/box_blur): a screen pass of the game drawn by two of our own that
 * give the same picture for a fraction of the reads.
 *
 * The town map's blur (the material MM_EN_P_FLD_GaussianBlur, pixel shader 33ee9bcf486c6486) reads a square of (2N + 1) x (2N + 1)
 * places for every pixel, 121 at N = 5: 10.7 of the map's 37 ms. A bilinear read is a mix along x and then one along y, so the sum
 * over the square is a sum along the column over sums along the rows: the first pass puts the rows' sums into a target of 16 bits a
 * channel, the second adds them up and does the rest of the game's shader. 22 reads. On the PC's GPU (bench.py, the map's own
 * picture) 0.2 % of the pixels differ, by 1 of 255.
 *
 * The rows' target lies in memory gpu_taau3 has for its own passes, which run later in the frame and write it before they read it
 * (o2n_taau3_spare).
 *
 * The passes are recorded into the game's own list between nvn_dk.c's own_begin and own_end (box_draw). Service thread.
 *
 * (sf187) gpu_menu_blur (notes/menu_blur): the pause menu blurs the water's movie twice over the whole screen (the engine's
 * FGaussTexturePS, nine reads of whole texels), 1.9 ms each time, and four fifths of the movie are zero in all four channels. Where all
 * nine reads are zero the result is zero. A first pass puts into one texel a cell of 8 x 8 whether anything but zero is in it, a second
 * into one a tile of 16 x 16 whether it or a cell next to it is marked (sf265: one pass with 196 reads in a loop took 3 ms); the target is
 * cleared, and the marked tiles are drawn with the same sums. Same place for the marks: the rows' target of gpu_taau3.
 */

#include <switch.h>

#include <deko3d.h>
#include <string.h>

#include "nvn_priv.h"
#include "o2n/log.h"

#include "boxc5_fsh_dksh.h"
#include "boxc_fsh_dksh.h"
#include "boxr5_fsh_dksh.h"
#include "boxr_fsh_dksh.h"
#include "upscale_vsh_dksh.h"
#include "veil_fsh_dksh.h"
#include "veil_vsh_dksh.h"
#include "veilm_fsh_dksh.h"
#include "veilt_fsh_dksh.h"

/* What a run reads lies in a slice, taken in turn: a frame has at most one or two runs and the GPU is never more than a few frames
   behind. */
#define BX_SLICES 32u
#define BX_SLICE 0x400u
#define BX_O_IMG 0x0u   /* image descriptors: 0 the game's picture, 1 the rows' sums */
#define BX_O_SMP 0x80u  /* the game's own sampler */
#define BX_O_UBO 0x100u /* the numbers, 256-aligned */
#define BX_O_UBO2 0x200u /* a second set (gpu_menu_blur) */
#define BX_DATA_SIZE (BX_SLICES * BX_SLICE)
_Static_assert(BX_DATA_SIZE % DK_MEMBLOCK_ALIGNMENT == 0, "data block size");
_Static_assert(sizeof(((O2nBoxIn *)0)->sampler) == sizeof(DkSamplerDescriptor), "a sampler descriptor");

enum { BX_VS, BX_ROWS5, BX_ROWS, BX_COLS5, BX_COLS, BX_MARKS, BX_TILES, BX_NINE, BX_NEAR, BX_SH };
#define VL_TILE 16u /* gpu_menu_blur's tiles, pixels */
#define VL_CELL 8u  /* its cells; the blur reaches no farther */
#define VL_AT 256u  /* where the tiles' marks start beside the cells' */

static struct {
    bool tried, ready;
    DkMemBlock code, data;
    DkShader sh[BX_SH];
    uint32_t at; /* the next slice */
} g_bx;

static uint32_t bx_align(uint32_t v, uint32_t a)
{
    return (v + a - 1u) & ~(a - 1u);
}

void o2n_box_device_gone(void)
{
    if (g_bx.code) {
        dkMemBlockDestroy(g_bx.code);
    }
    if (g_bx.data) {
        dkMemBlockDestroy(g_bx.data);
    }
    memset(&g_bx, 0, sizeof(g_bx));
}

/* Shaders and the data block, once a device. */
static bool bx_setup(void)
{
    if (g_bx.tried) {
        return g_bx.ready;
    }
    g_bx.tried = true;
    const struct {
        const uint8_t *data;
        uint32_t size;
    } mods[BX_SH] = {{upscale_vsh_dksh, upscale_vsh_dksh_size},
                     {boxr5_fsh_dksh, boxr5_fsh_dksh_size},
                     {boxr_fsh_dksh, boxr_fsh_dksh_size},
                     {boxc5_fsh_dksh, boxc5_fsh_dksh_size},
                     {boxc_fsh_dksh, boxc_fsh_dksh_size},
                     {veilm_fsh_dksh, veilm_fsh_dksh_size},
                     {veil_vsh_dksh, veil_vsh_dksh_size},
                     {veil_fsh_dksh, veil_fsh_dksh_size},
                     {veilt_fsh_dksh, veilt_fsh_dksh_size}};
    uint32_t off[BX_SH], total = 0;
    for (uint32_t i = 0; i < BX_SH; i++) {
        uint32_t h[4];
        memcpy(h, mods[i].data, sizeof(h));
        if (h[0] != 0x48534B44u || (uint64_t)h[2] + h[3] > mods[i].size || !h[3]) {
            O2N_ERR("NVN: gpu_box_blur: built-in shader %u is not a DKSH module", i);
            return false;
        }
        off[i] = total;
        total = bx_align(total + h[3], DK_SHADER_CODE_ALIGNMENT);
    }
    const uint32_t e0 = o2n_nvn_dk_errors();
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, bx_align(total + DK_SHADER_CODE_UNUSABLE_SIZE, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    g_bx.code = o2n_nvn_memblock(&mm);
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, BX_DATA_SIZE);
    g_bx.data = g_bx.code ? o2n_nvn_memblock(&mm) : NULL;
    if (!g_bx.data) {
        O2N_ERR("NVN: gpu_box_blur: no memory for its code and data; the game's own shader stays");
        return false;
    }
    memset(dkMemBlockGetCpuAddr(g_bx.data), 0, BX_DATA_SIZE);
    uint8_t *code = dkMemBlockGetCpuAddr(g_bx.code);
    for (uint32_t i = 0; i < BX_SH; i++) {
        uint32_t h[4];
        memcpy(h, mods[i].data, sizeof(h));
        memcpy(code + off[i], mods[i].data + h[2], h[3]);
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm, g_bx.code, off[i]);
        sm.control = mods[i].data;
        dkShaderInitialize(&g_bx.sh[i], &sm);
        if (o2n_nvn_dk_errors() != e0 || !dkShaderIsValid(&g_bx.sh[i])) {
            O2N_ERR("NVN: gpu_box_blur: deko3d refused built-in shader %u; the game's own stays", i);
            return false;
        }
    }
    g_bx.ready = true;
    return true;
}

static void bx_pass(DkCmdBuf cb, const DkImageView *to, uint32_t frag, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1)
{
    dkCmdBufBindRenderTargets(cb, &to, 1, NULL);
    /* the triangle covers the viewport; gl_FragCoord counts from the target's corner whatever that is */
    const DkViewport vp = {(float)x0, (float)y0, (float)(x1 - x0), (float)(y1 - y0), 0.0f, 1.0f};
    dkCmdBufSetViewports(cb, 0, &vp, 1);
    const DkScissor sc = {x0, y0, x1 - x0, y1 - y0};
    dkCmdBufSetScissors(cb, 0, &sc, 1);
    const DkShader *const sh[2] = {&g_bx.sh[BX_VS], &g_bx.sh[frag]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, sh, 2);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
}

/* No culling, no blending, every channel, no depth. */
static void bx_states(DkCmdBuf cb)
{
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cb, &rs);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(cb, &cs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    dkCmdBufBindColorWriteState(cb, &cw);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = false;
    ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(cb, &ds);
}

/* (sf187) gpu_menu_blur; the caller puts the game's state back (own_end). False: nothing was recorded. */
bool o2n_veil_record(DkCmdBuf cb, const O2nVeilIn *in)
{
    DkImage marks;
    uint32_t w = 0, h = 0;
    const uint32_t tx = (in->w + VL_TILE - 1u) / VL_TILE, ty = (in->h + VL_TILE - 1u) / VL_TILE;
    const uint32_t cx = (in->w + VL_CELL - 1u) / VL_CELL, cy = (in->h + VL_CELL - 1u) / VL_CELL;
    if (!bx_setup() || !o2n_taau3_spare(&marks, &w, &h) || !tx || !ty || in->reach > VL_CELL || cx > VL_AT || cy > h || VL_AT + tx > w) {
        return false;
    }
    float num[8][4] = {{(float)VL_TILE, (float)VL_AT, 1.0f / (float)in->w, 1.0f / (float)in->h},
                       {(float)tx, (float)in->w, (float)in->h, 1.0f / (float)tx}};
    const float near_[2][4] = {{(float)VL_AT, 0.0f, 1.0f / (float)w, 1.0f / (float)h}, {(float)cx - 0.5f, (float)cy - 0.5f, 0.0f, 0.0f}};
    memcpy(num[2], in->rows, sizeof(in->rows));
    memcpy(num[7], in->colour, sizeof(in->colour));
    const uint32_t s = g_bx.at * BX_SLICE;
    g_bx.at = (g_bx.at + 1u) % BX_SLICES;
    uint8_t *cpu = (uint8_t *)dkMemBlockGetCpuAddr(g_bx.data) + s;
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(g_bx.data) + s;
    DkImageView v;
    dkImageViewDefaults(&v, &marks);
    dkImageDescriptorInitialize((DkImageDescriptor *)(cpu + BX_O_IMG), &in->src, false, false);
    dkImageDescriptorInitialize((DkImageDescriptor *)(cpu + BX_O_IMG) + 1, &v, false, false);
    DkSampler sm; /* between four texels: their mean */
    dkSamplerDefaults(&sm);
    sm.minFilter = sm.magFilter = DkFilter_Linear;
    sm.wrapMode[0] = sm.wrapMode[1] = sm.wrapMode[2] = DkWrapMode_ClampToEdge;
    DkSamplerDescriptor sd[2];
    dkSamplerDescriptorInitialize(&sd[0], &sm);
    sm.minFilter = sm.magFilter = DkFilter_Nearest; /* the blur's own reads */
    dkSamplerDescriptorInitialize(&sd[1], &sm);
    memcpy(cpu + BX_O_SMP, sd, sizeof(sd));
    dkCmdBufBindImageDescriptorSet(cb, gpu + BX_O_IMG, 2);
    dkCmdBufBindSamplerDescriptorSet(cb, gpu + BX_O_SMP, 2);
    /* the picture is drawn; the marks' target was another image of gpu_taau3's a frame ago */
    dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    bx_states(cb);
    dkCmdBufPushConstants(cb, gpu + BX_O_UBO, 0x100, 0, sizeof(num), num);
    dkCmdBufPushConstants(cb, gpu + BX_O_UBO2, 0x100, 0, sizeof(near_), near_);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + BX_O_UBO, 0x100);
    const DkResHandle soft = dkMakeTextureHandle(0, 0), sharp = dkMakeTextureHandle(0, 1), mark = dkMakeTextureHandle(1, 0);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &soft, 1);
    bx_pass(cb, &v, BX_MARKS, 0, 0, cx, cy);
    dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + BX_O_UBO2, 0x100);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &mark, 1);
    bx_pass(cb, &v, BX_NEAR, VL_AT, 0, VL_AT + tx, ty); /* beside the cells it reads */
    dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image); /* a vertex shader reads them */
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + BX_O_UBO, 0x100);
    dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, gpu + BX_O_UBO, 0x100);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &sharp, 1);
    dkCmdBufBindTextures(cb, DkStage_Vertex, 0, &mark, 1);
    const DkImageView *to = &in->out;
    dkCmdBufBindRenderTargets(cb, &to, 1, NULL);
    const DkViewport vp = {0.0f, 0.0f, (float)in->w, (float)in->h, 0.0f, 1.0f};
    dkCmdBufSetViewports(cb, 0, &vp, 1);
    const DkScissor sc = {0, 0, in->w, in->h};
    dkCmdBufSetScissors(cb, 0, &sc, 1);
    dkCmdBufClearColorFloat(cb, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 0.0f);
    const DkShader *const sh[2] = {&g_bx.sh[BX_TILES], &g_bx.sh[BX_NINE]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, sh, 2);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, tx * ty * 6u, 1, 0, 0);
    return true;
}

/* Both passes; the caller puts the game's state back (own_end). False: nothing was recorded. */
bool o2n_box_record(DkCmdBuf cb, const O2nBoxIn *in)
{
    DkImage rows;
    uint32_t w = 0, h = 0;
    if (!bx_setup() || !o2n_taau3_spare(&rows, &w, &h) || in->w > w || in->h > h || in->x1 > in->w || in->rows1 > in->h ||
        in->x0 >= in->x1 || in->y0 >= in->y1 || in->rows0 > in->y0 || in->rows1 < in->y1 ||
        (in->h < h && (in->sampler[0] >> 3 & 7u) != 2u)) { /* (the game's sampler repeats: not the picture's last row) */
        return false;
    }
    /* (sf172) A picture smaller than the rows' target lies in its corner: the second pass's places in it, and its last row, which
       the sampler does not know. */
    float num[6][4];
    memcpy(num, in->num, sizeof(in->num));
    num[5][0] = (float)in->w / (float)w;
    num[5][1] = (float)in->h / (float)h;
    num[5][2] = in->h < h ? ((float)in->h - 0.5f) / (float)h : 2.0f;
    num[5][3] = 0.0f;
    if (in->even) { /* the reach at full resolution */
        num[0][0] *= num[5][0];
        num[0][1] *= num[5][1];
    }
    const uint32_t s = g_bx.at * BX_SLICE;
    g_bx.at = (g_bx.at + 1u) % BX_SLICES;
    uint8_t *cpu = (uint8_t *)dkMemBlockGetCpuAddr(g_bx.data) + s;
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(g_bx.data) + s;
    DkImageView v;
    dkImageViewDefaults(&v, &rows);
    dkImageDescriptorInitialize((DkImageDescriptor *)(cpu + BX_O_IMG), &in->src, false, false);
    dkImageDescriptorInitialize((DkImageDescriptor *)(cpu + BX_O_IMG) + 1, &v, false, false);
    memcpy(cpu + BX_O_SMP, in->sampler, sizeof(in->sampler));
    dkCmdBufBindImageDescriptorSet(cb, gpu + BX_O_IMG, 2);
    dkCmdBufBindSamplerDescriptorSet(cb, gpu + BX_O_SMP, 1);
    /* what the game drew is done; the rows' target was another image of gpu_taau3's a frame ago */
    dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    bx_states(cb);
    dkCmdBufPushConstants(cb, gpu + BX_O_UBO, 0x100, 0, sizeof(num), num);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + BX_O_UBO, 0x100);
    const DkResHandle h1[2] = {dkMakeTextureHandle(0, 0), dkMakeTextureHandle(0, 0)};
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h1, 2);
    const bool five = in->num[1][0] == 5.0f;
    bx_pass(cb, &v, five ? BX_ROWS5 : BX_ROWS, in->x0, in->rows0, in->x1, in->rows1);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
    const DkResHandle h2[2] = {dkMakeTextureHandle(1, 0), dkMakeTextureHandle(0, 0)};
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, h2, 2);
    bx_pass(cb, &in->out, five ? BX_COLS5 : BX_COLS, in->x0, in->y0, in->x1, in->y1);
    return true;
}
