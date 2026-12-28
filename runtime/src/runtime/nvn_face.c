/* See nvn_face.h. Modelled on nvn_sun.c's passes. */
#include <switch.h>

#include <deko3d.h>
#include <string.h>

#include "facecut.h"
#include "nvn_face.h"
#include "nvn_priv.h"
#include "o2n/log.h"

#include "facemask_fsh_dksh.h"
#include "upscale_vsh_dksh.h"

/* What a draw reads lies in a slice, taken in turn: at most FACE_JOBS a frame, the GPU is never more than a few frames behind. */
#define FA_SLICES 64u
#define FA_SLICE 0x200u /* the texture's descriptor, then its numbers (256-aligned) */
#define FA_O_UBO 0x100u
#define FA_O_SMP (FA_SLICES * FA_SLICE)
#define FA_DATA (FA_O_SMP + DK_MEMBLOCK_ALIGNMENT)
#define FA_BACK (FC_CELLS * FC_CELLS) /* a job's place: a byte a cell */
_Static_assert(FA_O_SMP % DK_MEMBLOCK_ALIGNMENT == 0 && (FACE_JOBS * FA_BACK) % DK_MEMBLOCK_ALIGNMENT == 0, "blocks");

static struct {
    bool tried, ready;
    DkMemBlock code, data, back, mem;
    DkShader sh[2];
    DkImage img[FACE_JOBS];
    uint32_t at; /* the next slice */
} g_fa;

static uint32_t fa_align(uint32_t v, uint32_t a)
{
    return (v + a - 1u) & ~(a - 1u);
}

void o2n_face_device_gone(void)
{
    DkMemBlock *const mb[] = {&g_fa.code, &g_fa.data, &g_fa.back, &g_fa.mem};
    for (uint32_t i = 0; i < sizeof(mb) / sizeof(mb[0]); i++) {
        if (*mb[i]) {
            dkMemBlockDestroy(*mb[i]);
        }
    }
    memset(&g_fa, 0, sizeof(g_fa));
}

static bool fa_setup(void)
{
    const struct {
        const uint8_t *data;
        uint32_t size;
    } mods[2] = {{upscale_vsh_dksh, upscale_vsh_dksh_size}, {facemask_fsh_dksh, facemask_fsh_dksh_size}};
    uint32_t h[2][4], off[2], total = 0;
    for (uint32_t i = 0; i < 2u; i++) {
        memcpy(h[i], mods[i].data, sizeof(h[i]));
        if (h[i][0] != 0x48534B44u || (uint64_t)h[i][2] + h[i][3] > mods[i].size || !h[i][3]) {
            return false;
        }
        off[i] = total;
        total = fa_align(total + h[i][3], DK_SHADER_CODE_ALIGNMENT);
    }
    const uint32_t e0 = o2n_nvn_dk_errors();
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
    lm.flags = DkImageFlags_UsageRender;
    lm.format = DkImageFormat_R8_Unorm;
    lm.dimensions[0] = lm.dimensions[1] = FC_CELLS;
    DkImageLayout l;
    dkImageLayoutInitialize(&l, &lm);
    const uint32_t one = fa_align((uint32_t)dkImageLayoutGetSize(&l), dkImageLayoutGetAlignment(&l));
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, fa_align(FACE_JOBS * one, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g_fa.mem = o2n_nvn_dk_errors() == e0 ? o2n_nvn_memblock(&mm) : NULL;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, fa_align(total + DK_SHADER_CODE_UNUSABLE_SIZE, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    g_fa.code = g_fa.mem ? o2n_nvn_memblock(&mm) : NULL;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, FA_DATA);
    g_fa.data = g_fa.code ? o2n_nvn_memblock(&mm) : NULL;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, FACE_JOBS * FA_BACK);
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuUncached; /* written by the copy engine, read once by the CPU */
    g_fa.back = g_fa.data ? o2n_nvn_memblock(&mm) : NULL;
    if (!g_fa.back) {
        return false;
    }
    for (uint32_t i = 0; i < 2u; i++) {
        memcpy((uint8_t *)dkMemBlockGetCpuAddr(g_fa.code) + off[i], mods[i].data + h[i][2], h[i][3]);
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm, g_fa.code, off[i]);
        sm.control = mods[i].data;
        dkShaderInitialize(&g_fa.sh[i], &sm);
        if (o2n_nvn_dk_errors() != e0 || !dkShaderIsValid(&g_fa.sh[i])) {
            return false;
        }
    }
    for (uint32_t i = 0; i < FACE_JOBS; i++) {
        dkImageInitialize(&g_fa.img[i], &l, g_fa.mem, i * one);
    }
    uint8_t *const data = dkMemBlockGetCpuAddr(g_fa.data);
    memset(data, 0, FA_DATA);
    DkSampler smp; /* the shader reads at the corners between four texels: gathered, and their mean */
    dkSamplerDefaults(&smp);
    smp.minFilter = smp.magFilter = DkFilter_Linear;
    smp.wrapMode[0] = smp.wrapMode[1] = smp.wrapMode[2] = DkWrapMode_ClampToEdge;
    dkSamplerDescriptorInitialize((DkSamplerDescriptor *)(void *)(data + FA_O_SMP), &smp);
    return o2n_nvn_dk_errors() == e0;
}

bool o2n_face_ready(void)
{
    if (!g_fa.tried) {
        g_fa.tried = true;
        g_fa.ready = fa_setup();
        if (!g_fa.ready) {
            O2N_ERR("NVN: gpu_portrait: its pass for the masks is not to be had (memory, or its shader): the game's draws stay");
        }
    }
    return g_fa.ready;
}

void o2n_face_begin(DkCmdBuf cb)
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
    ds.depthTestEnable = ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(cb, &ds);
    const DkShader *const sh[2] = {&g_fa.sh[0], &g_fa.sh[1]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, sh, 2);
    dkCmdBufBindSamplerDescriptorSet(cb, dkMemBlockGetGpuAddr(g_fa.data) + FA_O_SMP, 1);
}

void o2n_face_rows(DkCmdBuf cb, uint32_t job, const DkImageView *tex, uint32_t w, uint32_t h, uint32_t y0, uint32_t y1)
{
    const uint32_t at = g_fa.at * FA_SLICE;
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(g_fa.data) + at;
    g_fa.at = (g_fa.at + 1u) % FA_SLICES;
    dkImageDescriptorInitialize((DkImageDescriptor *)(void *)((uint8_t *)dkMemBlockGetCpuAddr(g_fa.data) + at), tex, false, false);
    DkImageView v;
    dkImageViewDefaults(&v, &g_fa.img[job]);
    const DkImageView *const t[1] = {&v};
    dkCmdBufBindRenderTargets(cb, t, 1, NULL);
    dkCmdBufBindImageDescriptorSet(cb, gpu, 1);
    dkCmdBufBarrier(cb, DkBarrier_Fragments, DkInvalidateFlags_Descriptors);
    const float size[4] = {(float)w, (float)h, 1.0f / (float)w, 1.0f / (float)h};
    dkCmdBufPushConstants(cb, gpu + FA_O_UBO, 0x100, 0, sizeof(size), size); /* through the list: an older slice's may be in the GPU's caches */
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + FA_O_UBO, 0x100);
    const DkResHandle th = dkMakeTextureHandle(0, 0);
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, &th, 1);
    const DkViewport vp = {0.0f, 0.0f, (float)(w / FC_CELL), (float)(h / FC_CELL), 0.0f, 1.0f};
    dkCmdBufSetViewports(cb, 0, &vp, 1);
    const DkScissor sc = {0, y0, w / FC_CELL, y1 - y0};
    dkCmdBufSetScissors(cb, 0, &sc, 1);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
}

void o2n_face_wait(DkCmdBuf cb)
{
    dkCmdBufBarrier(cb, DkBarrier_Full, 0);
}

void o2n_face_back(DkCmdBuf cb, uint32_t job, uint32_t w, uint32_t h)
{
    DkImageView v;
    dkImageViewDefaults(&v, &g_fa.img[job]);
    const DkImageRect r = {0, 0, 0, w / FC_CELL, h / FC_CELL, 1};
    const DkCopyBuf d = {dkMemBlockGetGpuAddr(g_fa.back) + job * FA_BACK, 0, 0};
    dkCmdBufCopyImageToBuffer(cb, &v, &r, &d, 0);
}

void o2n_face_row(DkCmdBuf cb, uint32_t job, const DkImageView *tex, uint32_t row, uint32_t w)
{
    const DkImageRect r = {0, row, 0, w, 1, 1};
    const DkCopyBuf d = {dkMemBlockGetGpuAddr(g_fa.back) + job * FA_BACK, 0, 0};
    dkCmdBufCopyImageToBuffer(cb, tex, &r, &d, 0);
}

const uint8_t *o2n_face_bytes(uint32_t job)
{
    return (const uint8_t *)dkMemBlockGetCpuAddr(g_fa.back) + job * FA_BACK;
}
