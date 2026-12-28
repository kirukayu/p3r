/*
 * P3R fork, gpu_menu_lean (o2n/config.h; menulean.h, notes/lean/pages): what the pause menu's pages have of the runtime's own.
 *
 * 1. The water behind every page. The game lays it over the picture of the world in eight draws over the whole screen: a colour, two glows, a colour from top to bottom to multiply with, bands of colour to add, and two copies, 3.3 ms.
 *    One pass does it here, the same bytes: blending into 8 bits is arithmetic with whole numbers, and each step is made as the blending makes it. The colours that go from top to bottom are drawn by the game's own vertex shader
 *    into four columns of a spare target first, so that they are the ones the game's draws would have had.
 * 2. The picture that holds how strong the water's light is at each pixel (32 bit float), which stays the same as long as a page does.
 *
 * Recorded into the game's own list between nvn_dk.c's own_begin and own_end. Service thread.
 */

#include <switch.h>

#include <deko3d.h>
#include <string.h>

#include "nvn_priv.h"
#include "o2n/log.h"

#include "mback_fsh_dksh.h"
#include "mbands_fsh_dksh.h"
#include "upscale_vsh_dksh.h"

#define MN_SLICES 32u /* what a run reads lies in a slice, taken in turn: one or two runs a frame, and the GPU is never more than a few frames behind */
#define MN_SLICE 0x400u
#define MN_O_IMG 0x0u    /* five image descriptors */
#define MN_O_SMP 0xC0u   /* one sampler */
#define MN_O_UBO 0x100u  /* the numbers of the big pass */
#define MN_O_UBO2 0x200u /* of the bands */
#define MN_DATA_SIZE (MN_SLICES * MN_SLICE)
_Static_assert(MN_DATA_SIZE % DK_MEMBLOCK_ALIGNMENT == 0, "data block size");
_Static_assert(5u * sizeof(DkImageDescriptor) <= MN_O_SMP, "five descriptors");

enum { MN_VS, MN_BACK, MN_BANDS, MN_SH };

static struct {
    bool tried, ready, no_picture;
    DkMemBlock code, data, picture;
    DkShader sh[MN_SH];
    DkImage ripples;
    uint32_t at; /* the next slice */
    uint32_t pw, ph;
} g_mn;

static uint32_t mn_align(uint32_t v, uint32_t a)
{
    return (v + a - 1u) & ~(a - 1u);
}

void o2n_menu_device_gone(void)
{
    if (g_mn.code) {
        dkMemBlockDestroy(g_mn.code);
    }
    if (g_mn.data) {
        dkMemBlockDestroy(g_mn.data);
    }
    if (g_mn.picture) {
        dkMemBlockDestroy(g_mn.picture);
    }
    memset(&g_mn, 0, sizeof(g_mn));
}

/* Shaders and the data block, once a device. */
static bool mn_setup(void)
{
    if (g_mn.tried) {
        return g_mn.ready;
    }
    g_mn.tried = true;
    const struct {
        const uint8_t *data;
        uint32_t size;
    } mods[MN_SH] = {{upscale_vsh_dksh, upscale_vsh_dksh_size}, {mback_fsh_dksh, mback_fsh_dksh_size}, {mbands_fsh_dksh, mbands_fsh_dksh_size}};
    uint32_t off[MN_SH], total = 0;
    for (uint32_t i = 0; i < MN_SH; i++) {
        uint32_t h[4];
        memcpy(h, mods[i].data, sizeof(h));
        if (h[0] != 0x48534B44u || (uint64_t)h[2] + h[3] > mods[i].size || !h[3]) {
            O2N_ERR("NVN: gpu_menu_lean: built-in shader %u is not a DKSH module", i);
            return false;
        }
        off[i] = total;
        total = mn_align(total + h[3], DK_SHADER_CODE_ALIGNMENT);
    }
    const uint32_t e0 = o2n_nvn_dk_errors();
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, mn_align(total + DK_SHADER_CODE_UNUSABLE_SIZE, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    g_mn.code = o2n_nvn_memblock(&mm);
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, MN_DATA_SIZE);
    g_mn.data = g_mn.code ? o2n_nvn_memblock(&mm) : NULL;
    if (!g_mn.data) {
        O2N_ERR("NVN: gpu_menu_lean: no memory for its code and data; the water stays the game's eight draws");
        return false;
    }
    memset(dkMemBlockGetCpuAddr(g_mn.data), 0, MN_DATA_SIZE);
    uint8_t *code = dkMemBlockGetCpuAddr(g_mn.code);
    for (uint32_t i = 0; i < MN_SH; i++) {
        uint32_t h[4];
        memcpy(h, mods[i].data, sizeof(h));
        memcpy(code + off[i], mods[i].data + h[2], h[3]);
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm, g_mn.code, off[i]);
        sm.control = mods[i].data;
        dkShaderInitialize(&g_mn.sh[i], &sm);
        if (o2n_nvn_dk_errors() != e0 || !dkShaderIsValid(&g_mn.sh[i])) {
            O2N_ERR("NVN: gpu_menu_lean: deko3d refused built-in shader %u; the water stays the game's eight draws", i);
            return false;
        }
    }
    g_mn.ready = true;
    return true;
}

static void mn_column(DkCmdBuf cb, uint32_t x, uint32_t h, float fill, uint32_t count)
{
    const DkScissor sc = {x, 0, 1, h};
    dkCmdBufSetScissors(cb, 0, &sc, 1);
    dkCmdBufClearColorFloat(cb, 0, DkColorMask_RGBA, fill, fill, fill, fill);
    dkCmdBufDraw(cb, DkPrimitive_TriangleStrip, count, 1, 0, 0);
}

/* Could the pass run now? Asked before anything is left out. */
bool o2n_menu_back_can(uint32_t w, uint32_t h)
{
    DkImage bands;
    uint32_t bw = 0, bh = 0;
    return mn_setup() && w >= 8u && o2n_taau3_spare(&bands, &bw, &bh) && bw >= w && bh >= h;
}

/* The caller puts the game's state back (own_end), vertex buffer 0 and target 2's blending too. False: nothing was recorded. */
bool o2n_menu_back_record(DkCmdBuf cb, const O2nMenuBackIn *in)
{
    DkImage bands;
    uint32_t bw = 0, bh = 0;
    if (!o2n_menu_back_can(in->w, in->h) || !o2n_taau3_spare(&bands, &bw, &bh)) {
        return false;
    }
    const uint32_t s = g_mn.at * MN_SLICE;
    g_mn.at = (g_mn.at + 1u) % MN_SLICES;
    uint8_t *cpu = (uint8_t *)dkMemBlockGetCpuAddr(g_mn.data) + s;
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(g_mn.data) + s;
    DkImageView v;
    dkImageViewDefaults(&v, &bands);
    DkImageDescriptor *d = (DkImageDescriptor *)(cpu + MN_O_IMG);
    dkImageDescriptorInitialize(&d[0], &in->water, false, false);
    dkImageDescriptorInitialize(&d[1], &in->glow1, false, false);
    dkImageDescriptorInitialize(&d[2], &in->glow2, false, false);
    dkImageDescriptorInitialize(&d[3], &in->last, false, false);
    dkImageDescriptorInitialize(&d[4], &v, false, false);
    DkSampler sm; /* whole texels are fetched */
    dkSamplerDefaults(&sm);
    DkSamplerDescriptor sd;
    dkSamplerDescriptorInitialize(&sd, &sm);
    memcpy(cpu + MN_O_SMP, &sd, sizeof(sd));
    dkCmdBufBindImageDescriptorSet(cb, gpu + MN_O_IMG, 5);
    dkCmdBufBindSamplerDescriptorSet(cb, gpu + MN_O_SMP, 1);
    /* what the pass reads is drawn; the bands' target was another image of gpu_taau3's a frame ago, and gpu_menu_blur's marks in this one */
    dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors | DkInvalidateFlags_Shader); /* (and the numbers of draws further on, whose own barriers are still to come) */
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
    const DkViewport vp = {0.0f, 0.0f, (float)in->w, (float)in->h, 0.0f, 1.0f};
    dkCmdBufSetViewports(cb, 0, &vp, 1);

    /* The bands: the game's quads, its vertex shader, the first and the last column of the screen (each quad's left triangle has the one, its right one the other), and the two next to them for the second set. */
    const DkImageView *to = &v;
    dkCmdBufBindRenderTargets(cb, &to, 1, NULL);
    const DkShader *const sh[2] = {in->vs, &g_mn.sh[MN_BANDS]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, sh, 2);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + MN_O_UBO2, 0x100);
    for (uint32_t i = 0; i < 2u; i++) {
        float n[5][4];
        memcpy(n, in->num, sizeof(n));
        n[4][3] = (float)i;
        dkCmdBufPushConstants(cb, gpu + MN_O_UBO2, 0x100, 0, sizeof(n), n);
        dkCmdBufBindUniformBuffers(cb, DkStage_Vertex, 1, &in->vsu[i], 1);
        dkCmdBufBindUniformBuffers(cb, DkStage_Fragment, 1, &in->fsu[i], 1);
        dkCmdBufBindVtxBuffers(cb, 0, &in->vb[i], 1);
        mn_column(cb, i, in->h, i ? 0.0f : 1.0f, in->count[i]);
        mn_column(cb, in->w - 1u - i, in->h, i ? 0.0f : 1.0f, in->count[i]);
    }
    dkCmdBufBarrier(cb, DkBarrier_Primitives, DkInvalidateFlags_Image);

    /* All of it; the third target keeps the game's blending of the draw that went into it. */
    const DkImageView *out[3] = {&in->water, &in->last, &in->glow1};
    dkCmdBufBindRenderTargets(cb, out, 3, NULL);
    const DkScissor all = {0, 0, in->w, in->h};
    dkCmdBufSetScissors(cb, 0, &all, 1);
    dkColorStateSetBlendEnable(&cs, 2, true);
    dkCmdBufBindColorState(cb, &cs);
    dkCmdBufBindBlendStates(cb, 2, &in->under, 1);
    float num[5][4];
    memcpy(num, in->num, sizeof(num));
    num[4][1] = (float)(in->w - 1u);
    num[4][2] = (float)(in->w - 2u);
    dkCmdBufPushConstants(cb, gpu + MN_O_UBO, 0x100, 0, sizeof(num), num);
    dkCmdBufBindUniformBuffer(cb, DkStage_Fragment, 0, gpu + MN_O_UBO, 0x100);
    DkResHandle t[5];
    for (uint32_t i = 0; i < 5u; i++) {
        t[i] = dkMakeTextureHandle(i, 0);
    }
    dkCmdBufBindTextures(cb, DkStage_Fragment, 0, t, 5);
    const DkShader *const whole[2] = {&g_mn.sh[MN_VS], &g_mn.sh[MN_BACK]};
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, whole, 2);
    dkCmdBufDraw(cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    return true;
}

/* The picture of the ripples' strength, made at its first use. */
bool o2n_menu_ripples(uint32_t w, uint32_t h, DkImageView *v)
{
    if (!g_mn.picture && !g_mn.no_picture) {
        g_mn.no_picture = true; /* asked once a device */
        DkImageLayoutMaker lm;
        dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
        lm.flags = DkImageFlags_UsageRender;
        lm.format = DkImageFormat_R32_Float;
        lm.dimensions[0] = w;
        lm.dimensions[1] = h;
        DkImageLayout l;
        dkImageLayoutInitialize(&l, &lm);
        const uint32_t size = mn_align((uint32_t)dkImageLayoutGetSize(&l), DK_MEMBLOCK_ALIGNMENT);
        DkMemBlockMaker mm;
        dkMemBlockMakerDefaults(&mm, g_nvn.dev, size);
        mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
        g_mn.picture = o2n_nvn_memblock(&mm);
        if (!g_mn.picture) {
            O2N_ERR("NVN: gpu_menu_lean: no memory (%u KiB) for the picture of the water's light; the menu's background stays the game's draw", size >> 10);
            return false;
        }
        dkImageInitialize(&g_mn.ripples, &l, g_mn.picture, 0);
        g_mn.pw = w;
        g_mn.ph = h;
        O2N_INFO("NVN: gpu_menu_lean: the picture of the water's light: %ux%u, %u KiB", w, h, size >> 10);
    }
    if (!g_mn.picture || g_mn.pw != w || g_mn.ph != h) {
        return false;
    }
    dkImageViewDefaults(v, &g_mn.ripples);
    return true;
}
