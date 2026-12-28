/*
 * P3R fork (sf363), gpu_fig_even: the figure drawn for a battle's lists at the pace of the pictures. Part of nvn_dk.c. Service thread.
 *
 * Whoever's turn it is stands beside the list of skills, items or Personas as a drawing in two colours, and puts a hand to their head when it opens. They are a scene of their own: first thing in the frame their meshes go
 * into a picture of 1280x720 (exp431: 14 draws, 13 for the depth, two quads that make one picture of it), and one draw of the interface shows it. Frame generation knows nothing of it: the list beside them moved 60 times a
 * second and they 30 (film q.skills, exp469: 459 tiles that change in the frames' own pictures alone).
 *
 * What moves them is their bones, one matrix of three rows a bone in a buffer. So all of it is drawn once more with every bone half way from where the last frame had it:
 *   the first bind of the picture in the frame: the list so far is put aside, what follows is a list of its own that sets all it needs itself;
 *   the bind behind the picture's quads: what was put aside is called, then that list (the new pose, as ever), the picture is put aside, the mean bones are copied over the game's, the list is called again (the pose half way), the bones go back;
 *   the interface's draw that shows it: into the picture seen first with the pose half way, then the new one is put back, then into the other.
 * Nothing is replayed twice by the processor. Where anything is not as expected (another submit in between, bones that do not match the last frame's, no made pictures) the frame is as the game has it.
 */

static uint32_t uie_put(const void *v, uint32_t bytes, DkGpuAddr *at);
static bool uie_there(void);
#define FIG_BUFS 24u
#define FIG_BYTES 0x18000u /* of bones a frame */
#define FIG_W 1280u
#define FIG_H 720u
enum { FIGN_FOUND, FIGN_TWICE, FIGN_STANDS, FIGN_SUBMIT, FIGN_BONES, FIGN_OTHER, FIGN_SHOWN, FIGN_BACK, FIGN_N };
volatile uint32_t g_o2n_fig_on;          /* a test's switch */
volatile uint32_t g_o2n_fig_n[FIGN_N];   /* frames with the figure; drawn twice; it stood; a submit between; bones not to be read, or others than last time; no memory, no picture; draws that showed both; put back unshown */
volatile uint32_t g_o2n_fig_us;          /* us of this thread, the last time */
static uint32_t g_fig_set;               /* the setting: 0 off, 1 on, 2 loaded */
static struct {
    uint32_t tex, gen;    /* the figure's picture, as the last frames had it; 0: none */
    uint64_t present;     /* the frame all of this is about */
    uint32_t first, sil0; /* learning: the first target of the frame that could be it; the figure's draws counted before this frame (alt_pick) */
    bool comp;            /* ... it was bound again behind them */
    uint8_t st;           /* 0 not come to it, 1 its list is being recorded, 2 its quads are, 3 over */
    bool bad;             /* this frame's bones could not all be read */
    DkCmdList head;       /* what the queue had recorded when the list began (g_fig_open) */
    uint32_t now, n[2], bytes[2];
    uint64_t of[2];       /* the presents the two sets of bones belong to */
    struct {
        uint64_t addr;
        uint32_t size, at;
    } b[2][FIG_BUFS];
    DkMemBlock mem;
    DkImage aside;
    uint8_t fmt; /* DkImageFormat */
    bool tried;
} g_fig;
static float g_fig_bones[2][FIG_BYTES / 4u] __attribute__((aligned(64)));
static float g_fig_mean[FIG_BYTES / 4u] __attribute__((aligned(64)));

void o2n_nvn_set_fig_even(uint32_t mode)
{
    g_fig_set = mode <= 2u ? mode : 0u;
    g_o2n_fig_on = g_fig_set == 1u;
}

static bool fig_like(uint32_t tex)
{
    const NvnTexHost *const h = nvn_tex_host(tex);
    return h && h->ok && !h->buffer && h->width == FIG_W && h->height == FIG_H && h->format == 0x9Au && !window_tex(tex);
}

/* What the queue has recorded so far is put aside, what comes next is a list of its own. It goes out twice, so it sets all it needs itself, from what the replay keeps: the second time it finds the state that its own end has left. */
static void fig_open(NvnQueueHost *q)
{
    NvnReplayState *const rs = &q->rs;
    own_begin(q);
    g_fig.head = dkCmdBufFinishList(q->cb);
    g_fig_open = true;
    g_fig_since = armGetSystemTick();
    own_end_but(q, false); /* (sf528) its targets are bound next. The last ones are the window's picture of the frame before: bound again here, the new frame counted as drawn into that before its upscaler, and had no picture made ahead of time (exp577) */
    states_again(q);
    if (rs->va_n) {
        vattrib_bind(q->cb, rs->va_words, rs->va_n);
    }
    if (rs->vs_n) {
        dkCmdBufBindVtxBufferState(q->cb, (const DkVtxBufferState *)rs->vs_words, rs->vs_n);
    }
    for (uint32_t k = 0; k < 16u; k++) {
        if (rs->vb_addr[k]) {
            const DkBufExtents e = {rs->vb_addr[k], rs->vb_size[k]};
            dkCmdBufBindVtxBuffers(q->cb, k, &e, 1);
        }
    }
    for (uint32_t ns = 0; ns < NVN_STAGES; ns++) { /* the tables that are pushed piece by piece: whole */
        rs->c2_lo[ns] = 0;
        rs->c2_hi[ns] = O2N_PACK_C2_END;
    }
    memset(rs->c0_valid, 0, sizeof(rs->c0_valid));
    rs->c0_base_instance = ~0u;
}

/* The list since then; what was put aside is called first, then the list, once. 0: nothing is in it. */
static DkCmdList fig_close(NvnQueueHost *q)
{
    own_begin(q);
    const DkCmdList l = dkCmdBufFinishList(q->cb);
    g_fig_open = false;
    if (g_fig.head) {
        dkCmdBufCallList(q->cb, g_fig.head);
    }
    if (l) {
        dkCmdBufCallList(q->cb, l);
    }
    return l;
}

/* ring_submit: the list goes to the card before the figure is done. */
static __attribute__((noinline)) void fig_cut_short(NvnQueueHost *q)
{
    (void)fig_close(q);
    g_fig.st = 3;
    g_fig_go = 0;
    g_fig.n[g_fig.now] = 0;
    g_o2n_fig_n[FIGN_SUBMIT]++;
}

static void fig_copy(NvnQueueHost *q, bool back)
{
    const NvnTexHost *const h = nvn_tex_host(g_fig.tex);
    DkImageView a, b;
    const DkImageRect r = {0, 0, 0, FIG_W, FIG_H, 1};
    dkImageViewDefaults(&a, &h->img);
    dkImageViewDefaults(&b, &g_fig.aside);
    dkCmdBufBarrier(q->cb, DkBarrier_Full, 0);
    dkCmdBufCopyImage(q->cb, back ? &b : &a, &r, back ? &a : &b, &r, 0);
    dkCmdBufBarrier(q->cb, DkBarrier_Full, DkInvalidateFlags_Image);
}

static bool fig_memory(const NvnTexHost *h)
{
    const O2nNvnFormat *const f = o2n_nvn_format(h->format);
    const uint8_t fmt = f ? f->image : 0u;
    if (!g_fig.tried && fmt) {
        g_fig.tried = true;
        DkImageLayoutMaker lm;
        DkImageLayout l;
        dkImageLayoutMakerDefaults(&lm, g_nvn.dev);
        lm.flags = 0;
        lm.format = (DkImageFormat)fmt;
        lm.dimensions[0] = FIG_W;
        lm.dimensions[1] = FIG_H;
        dkImageLayoutInitialize(&l, &lm);
        DkMemBlockMaker mm;
        dkMemBlockMakerDefaults(&mm, g_nvn.dev, (uint32_t)((dkImageLayoutGetSize(&l) + DK_MEMBLOCK_ALIGNMENT - 1u) & ~(uint64_t)(DK_MEMBLOCK_ALIGNMENT - 1u)));
        mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
        g_fig.mem = memblock_create(&mm);
        if (g_fig.mem) {
            dkImageInitialize(&g_fig.aside, &l, g_fig.mem, 0);
            g_fig.fmt = fmt;
        } else {
            O2N_ERR("NVN: gpu_fig_even: no memory; the figure of a battle's lists stays at the game's pace");
        }
    }
    return g_fig.mem && g_fig.fmt == fmt;
}

/* The bones that a draw's vertex shader reads, once each: buffer textures of 16 bytes a texel, three a bone. */
static __attribute__((noinline)) void fig_draw(NvnQueueHost *q)
{
    NvnReplayState *const rs = &q->rs;
    const NvnShader *const s = stage_shader(rs, DkStage_Vertex);
    const uint32_t w = g_fig.now;
    for (uint32_t k = 0; s && k < s->nc2tex; k++) {
        const NvnC2Tex *const t = &s->c2tex[k];
        if (t->kind & O2N_PACK_C2_AS_IMAGE) {
            continue;
        }
        const uint32_t hd = c2tex_handle(rs, NVN_STAGE_VERTEX, t);
        const NvnRegEntry *const r = (hd & 0xFFFFFu) ? nvn_reg_find(false, hd & 0xFFFFFu) : NULL;
        const NvnTexHost *const tx = r ? nvn_tex_host(r->slot) : NULL;
        if (!tx || !tx->ok || !tx->buffer || tx->tbuf_bpp != 16u || !tx->gpu || (tx->gpu & 15u)) {
            continue;
        }
        const uint64_t all = (uint64_t)tx->width * 16u, size = all < tx->bytes ? all : tx->bytes;
        if (size < 48u || size % 48u || size > 0x4000u) {
            continue;
        }
        uint32_t i = 0;
        while (i < g_fig.n[w] && g_fig.b[w][i].addr != tx->gpu) {
            i++;
        }
        if (i < g_fig.n[w]) {
            continue;
        }
        const uint32_t at = g_fig.bytes[w], room = ((uint32_t)size + 63u) & ~63u;
        const uint8_t *const p = i < FIG_BUFS && at + room <= FIG_BYTES ? cap_cpu(tx->gpu, size) : NULL;
        if (!p) {
            g_fig.bad = true;
            return;
        }
        rc_copy_wide((uint8_t *)g_fig_bones[w] + at, p, (size_t)size);
        g_fig.b[w][i].addr = tx->gpu;
        g_fig.b[w][i].size = (uint32_t)size;
        g_fig.b[w][i].at = at;
        g_fig.n[w] = i + 1u;
        g_fig.bytes[w] = at + room;
    }
}

/* Behind the picture's quads: once more, half way. */
static void fig_twice(NvnQueueHost *q)
{
    const uint64_t t0 = armGetSystemTick();
    g_o2n_fig_by[3] = (uint32_t)(armTicksToNs(t0 - g_fig_since) / 1000u);
    const DkCmdList l = fig_close(q);
    const uint32_t w = g_fig.now, o = w ^ 1u, n = g_fig.n[w], bytes = g_fig.bytes[w];
    g_fig.st = 3;
    g_fig_go = 0;
    g_fig.of[w] = g_fig.present;
    if (!l || g_fig.bad) {
        g_o2n_fig_n[FIGN_BONES]++;
        g_fig.n[w] = 0;
        return;
    }
    if (!g_o2n_fig_on || !n || g_fig.of[o] + 1u != g_fig.present || g_fig.n[o] != n || g_fig.bytes[o] != bytes) {
        g_o2n_fig_n[FIGN_BONES] += n && g_fig.of[o] + 1u == g_fig.present;
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (g_fig.b[w][i].size != g_fig.b[o][i].size) {
            g_o2n_fig_n[FIGN_BONES]++;
            return;
        }
    }
    const float *const a = g_fig_bones[o], *const b = g_fig_bones[w];
    /* Bone by bone, three rows of four: the engine takes its buffers out of a pool by sizes, and behind the last bone lies whatever was there before, another figure's bones or no numbers at all (exp581: 1e38 apart in every frame, and so no
       pose was ever drawn half way). A bone that is farther apart than one can move in a frame has the new place in both. */
    uint32_t moved = 0, leaps = 0;
    for (uint32_t k = 0; k < n; k++) {
        const uint32_t end = (g_fig.b[w][k].at + g_fig.b[w][k].size) / 4u;
        for (uint32_t i = g_fig.b[w][k].at / 4u; i + 12u <= end; i += 12u) {
            float32x4_t far_ = vdupq_n_f32(0.0f);
            for (uint32_t j = 0; j < 12u; j += 4u) {
                const float32x4_t x = vld1q_f32(a + i + j), y = vld1q_f32(b + i + j);
                far_ = vmaxq_f32(far_, vabdq_f32(x, y));
                vst1q_f32(g_fig_mean + i + j, vmulq_n_f32(vaddq_f32(x, y), 0.5f));
            }
            const float most = vmaxvq_f32(far_); /* centimetres; no number where there is one that is none */
            if (most < 60.0f) {
                moved += most > 1.0e-4f;
                leaps += most > 14.0f;
            } else {
                memcpy(g_fig_mean + i, b + i, 48u);
            }
        }
    }
    if (!moved || leaps * 2u > moved) { /* it stands; or it is another pose altogether: nothing lies half way */
        g_o2n_fig_n[FIGN_STANDS]++;
        return;
    }
    const NvnTexHost *const h = nvn_tex_host(g_fig.tex);
    DkGpuAddr mean, back;
    if (!h || h->gen != g_fig.gen || !fig_memory(h) || !uie_put(g_fig_mean, bytes, &mean) || !uie_put(b, bytes, &back)) {
        g_o2n_fig_n[FIGN_OTHER]++;
        return;
    }
    DkCmdBuf cb = q->cb;
    fig_copy(q, false);
    for (uint32_t k = 0; k < 2u; k++) {
        const DkGpuAddr from = k ? back : mean;
        for (uint32_t i = 0; i < n; i++) {
            dkCmdBufCopyBuffer(cb, from + g_fig.b[w][i].at, g_fig.b[w][i].addr, g_fig.b[w][i].size);
        }
        dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Shader | DkInvalidateFlags_L2Cache);
        if (!k) {
            dkCmdBufCallList(cb, l);
            dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_Image);
        }
    }
    g_fig_go = 2;
    g_o2n_fig_n[FIGN_TWICE]++;
    g_o2n_fig_us = (uint32_t)(armTicksToNs(armGetSystemTick() - t0) / 1000u);
}

/* Before targets are bound. */
static __attribute__((noinline)) void fig_bind(NvnQueueHost *q, const RecRenderTargets *r)
{
    if (q != &g_nvn.queues[0]) {
        return;
    }
    const uint32_t one = r->ncolor == 1u && !r->depth.tex ? r->color[0].tex : 0u, sil = g_o2n_alt_n[0];
    if (g_fig.present != g_presents_seen + 1u) { /* a new frame */
        if (g_fig.present && !g_fig.comp) {
            g_fig.tex = 0; /* the last one had none */
        }
        g_fig.present = g_presents_seen + 1u;
        g_fig.first = 0;
        g_fig.comp = g_fig.bad = false;
        g_fig_go = 0; /* (a picture half way that nobody has shown stays so: the next frame draws it anew) */
        g_fig.sil0 = sil;
        g_fig.st = 0;
        g_fig.now ^= 1u;
        g_fig.n[g_fig.now] = g_fig.bytes[g_fig.now] = 0;
    }
    if (g_fig.st == 2u && one != g_fig.tex) {
        fig_twice(q);
    } else if (g_fig.st == 1u && one && one == g_fig.tex && sil != g_fig.sil0) {
        g_fig.st = 2;
        g_fig_go = 0;
    }
    if (one && !g_fig.comp) {
        if (sil == g_fig.sil0) {
            if (!g_fig.first && fig_like(one)) {
                g_fig.first = one;
            }
        } else if (one == g_fig.first) { /* the figure has been drawn since: these are its quads */
            const NvnTexHost *const h = nvn_tex_host(one);
            g_fig.comp = true;
            g_fig.tex = one;
            g_fig.gen = h->gen;
            g_o2n_fig_n[FIGN_FOUND]++;
        }
    }
    /* (sf528) Not where no pictures are made: the hero of the pause menu is such a figure as well, and there every picture is a frame's own. */
    if (!g_fig.st && one && one == g_fig.tex && g_o2n_fig_on && uie_there() && g_o2n_fg_on && g_presents_seen - g_fig_pairs < 4u) {
        const NvnTexHost *const h = nvn_tex_host(one);
        if (h && h->gen == g_fig.gen && !t3_inline_state(&q->rs)) {
            fig_open(q);
            g_fig.st = 1;
            g_fig_go = 1;
        }
    }
}

/* Whether the draw about to go out shows the figure's picture. */
static bool fig_shown(const NvnReplayState *rs)
{
    const NvnShader *const s = stage_shader(rs, DkStage_Fragment);
    for (uint32_t k = 0; s && k < s->nc2tex; k++) {
        const uint32_t hd = c2tex_handle(rs, NVN_STAGE_FRAGMENT, &s->c2tex[k]);
        const NvnRegEntry *const r = (hd & 0xFFFFFu) ? nvn_reg_find(false, hd & 0xFFFFFu) : NULL;
        if (r && r->slot == g_fig.tex) {
            return true;
        }
    }
    return false;
}

/* The new pose again. */
static void fig_back(NvnQueueHost *q, bool shown)
{
    fig_copy(q, true);
    g_fig_go = 0;
    g_o2n_fig_n[shown ? FIGN_SHOWN : FIGN_BACK]++;
}

/* Before a draw goes out (draw_ready). One that shows the figure and is not the interface's into two pictures gets the new pose first. */
static __attribute__((noinline)) void fig_ready(NvnQueueHost *q)
{
    if (q != &g_nvn.queues[0]) {
        return;
    }
    if (g_fig_go & 1u) {
        fig_draw(q);
    } else if (!fg_pair(q) && fig_shown(&q->rs)) {
        fig_back(q, false);
    }
}
