/*
 * P3R fork (7.32): what has bones and lies behind other things is not drawn. Part of nvn_dk.c; service thread.
 *
 * The engine's depth prepass holds nothing that has bones, and its own question before it draws (one box round the whole of a thing, answered a frame or two late) lets through whatever
 * reaches into the view anywhere. At F302_102, the train, the rails under the floor are one thing of two and a half kilometres, 267,000 triangles on a single bone, and the handles of every
 * carriage swing on sixty: 9 of the card's 33 ms went into them, in the G-buffer and again in the velocity pass, and one sample in twenty was theirs.
 *
 *   G-buffer   A large draw is asked about when it comes, in pieces (skincull.h: a part each near the eye, longer ones farther off): the boxes round a piece go against the depth as it is by then,
 *              which the prepass has filled with the walls, between two reports of the samples passed, and the piece goes out under what they say. A smaller draw goes the same way, as one piece
 *              with one box, if it left nothing in the last frame known.
 *   velocity   The same pieces, each under what it left in the G-buffer itself (a pair of reports round it): half of what its boxes let through leaves nothing.
 *   later      What is seen through (ice, water) has no depth of its own and no pair of reports: a large one of these, which stands still, is asked about as a whole (boxcull.h's boxes, and the
 *              engine's own rows of the object; where that module takes no mesh so large, the box round the parts the pack of shorter lists has of it). The ice of the same train, 584,000 triangles
 *              behind two doors, took a millisecond.
 *
 * Nothing is a frame late: boxes and piece read the same bones, rows and view, and depth only comes nearer. The boxes' shader is boxcull's (box_static_vs.glsl: it lets a box out by a pixel and a
 * half, and says "seen" with the eye in it); what it takes for the engine's scene buffer is a few rows written here. What is remembered from frame to frame only chooses who is asked.
 * A question costs the card some forty microseconds a draw (the boxes' state, the wait for their answer) and two a pair of reports: with a pair round each of two hundred parts it ate what it
 * saved. Whoever was asked in vain is asked again after 2, 4 ... 32 frames.
 */
#define HD_FRAMES 5u   /* the processor reads a frame's answers CK_BACK frames later */
#define HD_ASKS 320u   /* pieces of a frame */
#define HD_HULLS 1536u /* boxes of a frame */
#define HD_PIECES 48u  /* of a draw */
#define HD_ROOM 32768u /* bytes of rows a frame */
#define HD_KEPT 32u    /* draws of a frame whose pieces the velocity pass takes over */
#define HD_HIST 256u
#define HD_NOTES 192u
#define HD_INDEX ((HD_HULLS * 36u * 2u + 255u) & ~255u) /* the boxes' index list, once */
#define HD_LIST (16u + HD_HULLS * (uint32_t)sizeof(BoxCullInst))
#define HD_SAID ((HD_LIST + 255u) & ~255u) /* a pair of reports round each piece's boxes */
#define HD_OWN (HD_SAID + HD_ASKS * 32u)   /* the check's: round the piece itself */
#define HD_ROWS (HD_OWN + HD_ASKS * 32u)
#define HD_SLICE (HD_ROWS + HD_ROOM)
#define HD_OBJ 592u    /* bytes from one object to the next, as the engine's scene buffer has them: 37 rows, of which the first four are looked at */
_Static_assert(HD_HULLS * 8u <= 65536u, "16 bit corners");
_Static_assert((HD_OWN & 31u) == 0 && (HD_ROWS & 255u) == 0, "pairs and bindings");
volatile uint32_t g_o2n_hd_on = 59u;      /* a test's switch, bits: 1 large draws, 2 smaller ones that left nothing, 4 the check (asked, and all of it drawn), 8 the velocity pass, 16 what is seen through, 32 the velocity pass by what each piece left, not by its boxes */
volatile uint32_t g_o2n_hd_most = 48u;    /* pieces of a draw at most */
volatile uint32_t g_o2n_hd_far = 20u;     /* hundredths: a piece is as long as so much of the way to it */
volatile uint32_t g_o2n_hd_least = 6000u; /* indices: a smaller draw is not worth the question */
volatile uint32_t g_o2n_hd_n[12];         /* since the start: large draws asked about, their pieces, smaller draws, those not asked (they left something), velocity draws in pieces, no boxes, no room, another state; pieces hidden, not hidden, asked in vain, what is seen through */
volatile uint32_t g_o2n_hd_k[2];          /* hundreds of indices: of the hidden pieces, of the others */
volatile uint32_t g_o2n_hd_chk[4];        /* the check: hidden by its boxes and nothing drawn; hidden and something drawn (must stay 0), its samples; not hidden and nothing drawn */
typedef struct {
    uint64_t ib, prim, bones;
    uint32_t count, n, ask, epoch; /* ask: its first piece's pair */
    uint32_t first[HD_PIECES], len[HD_PIECES];
    bool boxed[HD_PIECES];
} HdKept;
static struct {
    DkMemBlock mem;
    uint8_t *cpu;     /* the index list, then a slice a frame */
    DkGpuAddr gpu;
    bool dead;
    uint32_t frame, asks, hulls, rows, kept; /* g_ck_frame what follows is of; pieces, boxes, bytes of rows, draws kept */
    /* the draw at hand */
    uint32_t n, ask;  /* its pieces; the first one's pair */
    bool vel, whole;  /* whole: the draw as it is, under one pair */
    uint32_t hist;    /* + 1: its place among those remembered */
    uint32_t first[HD_PIECES], len[HD_PIECES];
    bool boxed[HD_PIECES];
} g_hd;
static HdKept g_hd_kept[HD_KEPT];
static struct {
    uint64_t key;
    uint32_t used, next; /* the frame it was last drawn in; the one it is asked about again in */
    uint8_t empty, vain; /* it left nothing; so often it was asked in vain */
} g_hd_hist[HD_HIST];
static struct {
    uint32_t n, asks;
    uint64_t key[HD_NOTES];
    uint16_t hist[HD_NOTES], slot[HD_NOTES], ask[HD_NOTES]; /* slot: the draw's own pair, 0xFFFF: none; ask: its first piece's, + 1; 0: it was not asked about */
    uint8_t many[HD_NOTES];
    uint32_t len[HD_ASKS];
} g_hd_note[CK_FRAMES];

static bool hd_block(void)
{
    if (g_hd.mem || g_hd.dead) {
        return g_hd.mem != NULL;
    }
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, g_nvn.dev, (HD_INDEX + HD_FRAMES * HD_SLICE + DK_MEMBLOCK_ALIGNMENT - 1u) & ~(DK_MEMBLOCK_ALIGNMENT - 1u));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuUncached; /* as the boxes' */
    g_hd.mem = memblock_create(&mm);
    g_hd.dead = !g_hd.mem;
    if (g_hd.mem) {
        g_hd.cpu = dkMemBlockGetCpuAddr(g_hd.mem);
        g_hd.gpu = dkMemBlockGetGpuAddr(g_hd.mem);
        box_index_fill((uint16_t *)(void *)g_hd.cpu, HD_HULLS);
    }
    return g_hd.mem != NULL;
}

static void hd_gone(void)
{
    if (g_hd.mem) {
        dkMemBlockDestroy(g_hd.mem);
    }
    memset(&g_hd, 0, sizeof(g_hd));
    memset(g_hd_hist, 0, sizeof(g_hd_hist));
    memset(g_hd_note, 0, sizeof(g_hd_note));
}

static inline uint32_t hd_slice(uint32_t frame)
{
    return HD_INDEX + frame % HD_FRAMES * HD_SLICE;
}

/* The samples passed so far, for the card itself to read at a render condition. deko3d's own call flushes the card's caches before each and its pending writes behind it: nothing here has anything to flush. */
static void hd_report(DkCmdBuf cb, DkGpuAddr at)
{
    o2nCmdBufSetMethod3D(cb, 0x6C0u, (uint32_t)(at >> 32)); /* SET_REPORT_SEMAPHORE_A to _D */
    o2nCmdBufSetMethod3D(cb, 0x6C1u, (uint32_t)at);
    o2nCmdBufSetMethod3D(cb, 0x6C2u, 0u);
    o2nCmdBufSetMethod3D(cb, 0x6C3u, 0x0A80F006u); /* ZPASS_PIXEL_CNT64 behind all of the pipeline, REPORT_ONLY, FLUSH_DISABLE */
}

/* A thing's rows as the scene buffer would have them: the object's (x, y and z axis, place), or a bone's through the object's. */
static void hd_rows(volatile float *to, const float *own, const float *bone)
{
    if (!bone) {
        for (uint32_t i = 0; i < 16u; i++) {
            to[i] = own[i];
        }
        return;
    }
    for (uint32_t a = 0; a < 4u; a++) { /* the bone's columns: its three axes and its place, in the object */
        const float x = bone[a], y = bone[4u + a], z = bone[8u + a];
        for (uint32_t j = 0; j < 3u; j++) {
            to[a * 4u + j] = x * own[j] + y * own[4u + j] + z * own[8u + j] + (a == 3u ? own[12u + j] : 0.0f);
        }
        to[a * 4u + 3u] = a == 3u ? 1.0f : 0.0f;
    }
}

typedef struct {
    uint32_t hull, hulls, ask; /* its boxes in the frame's list; its pair */
} HdAsk;

/* The boxes of the draw at hand, a pair of reports round those of each piece: everything but the reports stays as it is. rows: the objects' they are in. */
static void hd_boxes(NvnQueueHost *q, uint64_t view, const HdAsk *a, uint32_t n, DkGpuAddr rows, uint32_t rows_size)
{
    NvnReplayState *rs = &q->rs;
    DkCmdBuf cb = q->cb;
    const DkGpuAddr at = g_hd.gpu + hd_slice(g_ck_frame);
    own_begin(q);
    const DkScissor sc = rs->have_sc0 ? rs->sc0 : (DkScissor){0, 0, 0xFFFF, 0xFFFF};
    dkCmdBufSetViewports(cb, 0, &rs->vp[0], 1);
    dkCmdBufSetScissors(cb, 0, &sc, 1);
    dkCmdBufBarrier(cb, DkBarrier_None, DkInvalidateFlags_Shader);
    DkRasterizerState rz;
    dkRasterizerStateDefaults(&rz);
    rz.cullMode = DkFace_None;
    rz.depthClampEnable = true;
    dkCmdBufBindRasterizerState(cb, &rz);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    cw.masks = 0;
    dkCmdBufBindColorWriteState(cb, &cw);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = true;
    ds.depthWriteEnable = false;
    ds.stencilTestEnable = false;
    ds.depthCompareOp = DkCompareOp_Gequal;
    dkCmdBufBindDepthStencilState(cb, &ds);
    const DkShader *const sh = &g_bx.vs;
    dkCmdBufBindShaders(cb, DkStageFlag_GraphicsMask, &sh, 1);
    dkCmdBufBindUniformBuffer(cb, DkStage_Vertex, 0, view, 0x500);
    dkCmdBufBindStorageBuffer(cb, DkStage_Vertex, 0, rows, rows_size);
    dkCmdBufBindStorageBuffer(cb, DkStage_Vertex, 1, at, HD_LIST);
    dkCmdBufBindIdxBuffer(cb, DkIdxFormat_Uint16, g_hd.gpu);
    for (uint32_t i = 0; i < n; i++) {
        if (a[i].hulls) {
            hd_report(cb, at + HD_SAID + a[i].ask * 32u);
            dkCmdBufDrawIndexed(cb, DkPrimitive_Triangles, a[i].hulls * 36u, 1, a[i].hull * 36u, 0, 0);
            hd_report(cb, at + HD_SAID + a[i].ask * 32u + 16u);
        }
    }
    g_own_bare = true; /* no picture was read or written: own_end's barrier is for the reports alone, which are written before the first condition is looked at */
    own_end_but(q, false);
    g_own_bare = false;
}

/* The place of a draw among those remembered: the same list is drawn by several things, one after another: the how-manieth of them in this frame. */
static uint32_t hd_place(uint64_t ib, uint32_t count)
{
    for (uint32_t k = 0; k < 32u; k++) {
        const uint64_t key = (ib ^ (uint64_t)count << 40 ^ (uint64_t)k << 58) | 1u;
        const uint32_t at = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> 40) % HD_HIST;
        if (g_hd_hist[at].key == key) {
            if (g_hd_hist[at].used == g_ck_frame) {
                continue;
            }
        } else {
            if (g_hd_hist[at].key && g_hd_hist[at].used + 2u > g_ck_frame) {
                return HD_HIST; /* somebody else's, and he is being drawn */
            }
            memset(&g_hd_hist[at], 0, sizeof(g_hd_hist[at]));
            g_hd_hist[at].key = key;
        }
        g_hd_hist[at].used = g_ck_frame;
        return at;
    }
    return HD_HIST;
}

/* slot: the draw's own pair, 0xFFFF: it has none. */
static void hd_remember(uint32_t place, uint32_t slot)
{
    const uint32_t f = g_ck_frame % CK_FRAMES, n = g_hd_note[f].n;
    if (place < HD_HIST && n < HD_NOTES) {
        g_hd_note[f].hist[n] = (uint16_t)place;
        g_hd_note[f].key[n] = g_hd_hist[place].key;
        g_hd_note[f].slot[n] = (uint16_t)slot;
        g_hd_note[f].ask[n] = (uint16_t)(g_hd.n ? g_hd.ask + 1u : 0u);
        g_hd_note[f].many[n] = (uint8_t)g_hd.n;
        g_hd_note[f].n = n + 1u;
    }
}

/* The frame's list: px once a viewport, a box. */
static void hd_list(const NvnReplayState *rs, uint32_t at, const float *c, const float *h, uint32_t id)
{
    uint8_t *slice = g_hd.cpu + hd_slice(g_ck_frame);
    if (at == ~0u) {
        const float px[4] = {2.0f / fabsf(rs->vp[0].width), 2.0f / fabsf(rs->vp[0].height), 0.0f, 0.0f};
        memcpy(slice, px, sizeof(px));
        return;
    }
    const BoxCullInst x = {{c[0], c[1], c[2]}, id, {h[0], h[1], h[2]}, 0};
    ((BoxCullInst *)(void *)(slice + 16u))[at] = x;
}

/* Pair `a` of the frame: "differ" until the card wrote it: then it is drawn. */
static void hd_pair(uint32_t a, uint32_t len)
{
    volatile uint64_t *said = (volatile uint64_t *)(void *)(g_hd.cpu + hd_slice(g_ck_frame) + HD_SAID) + a * 4u, *own = (volatile uint64_t *)(void *)(g_hd.cpu + hd_slice(g_ck_frame) + HD_OWN) + a * 4u;
    said[0] = own[0] = 0;
    said[2] = own[2] = ~0ull;
    g_hd_note[g_ck_frame % CK_FRAMES].len[a] = len;
}

static bool hd_view(const NvnReplayState *rs, const O2nLodVs *k, uint64_t *view)
{
    const uint64_t *vb = rs->ubo[NVN_STAGE_VERTEX][k->view & 15u];
    *view = vb[0];
    return vb[0] && vb[1] >= 0x500u && !(vb[0] & 0xFFu) && fabsf(rs->vp[0].width) >= 8.0f && fabsf(rs->vp[0].height) >= 8.0f;
}

static __attribute__((noinline)) void hd_ask(NvnQueueHost *q, const RecDrawIdx *r, int lod)
{
    NvnReplayState *rs = &q->rs;
    const NvnShader *v = stage_shader(rs, DkStage_Vertex);
    const O2nLodVs *k = v ? v->lod : NULL;
    const uint32_t on = g_o2n_hd_on;
    if (!k || k->kind != O2N_LOD_VS_SKINNED || k->moves || !skincull_vs(v->key, 0) || rs->va_n < 5u || !g_skc || r->base_vertex) {
        return;
    }
    const bool large = r->count >= g_o2n_part_large && g_part_now;
    if (!(on & (large ? 1u : 2u)) || (lod == 1 && !(large && g_part_cut)) || !boxc_state(rs) || t3_inline_state(rs) || !boxc_block() || !hd_block()) {
        g_o2n_hd_n[7]++;
        return;
    }
    const uint32_t place = hd_place(r->ib, r->count);
    g_hd.hist = place < HD_HIST ? place + 1u : 0u;
    if (place == HD_HIST || (!large && !g_hd_hist[place].empty) || g_ck_frame < g_hd_hist[place].next) {
        g_o2n_hd_n[3]++;
        return;
    }
    const uint64_t *mb = rs->ubo[NVN_STAGE_VERTEX][k->prim & 15u];
    uint64_t view, bones;
    uint32_t nb;
    SkinCullGeom g;
    const uint8_t *own_at = mb[0] && mb[1] >= 0x40u ? skin_cpu(mb[0], 64) : NULL;
    if (!own_at || !hd_view(rs, k, &view) || !lod_texels(rs, v, k->texel & 15u, 0x01u, &bones, &nb) || !skin_geom(rs, v, k, r, &g)) {
        g_o2n_hd_n[7]++;
        return;
    }
    float own[16];
    memcpy(own, own_at, 64);
    static SkinCullPiece p[HD_PIECES];
    static SkinCullHull hull[HD_HULLS];
    const float(*bone)[12] = NULL;
    uint32_t n = 0, hulls = 0;
    if (large) {
        static SkinCullRun run[SKINCULL_RUNS];
        const LodPass *l = lod_pass(rs, k);
        const uint32_t isz = g.wide ? 4u : 2u;
        uint32_t runs = 0;
        if (lod == 1) {
            for (; runs < g_lod_n && runs < SKINCULL_RUNS; runs++) {
                run[runs] = (SkinCullRun){(uint32_t)((g_lod_sub[runs].ib - r->ib) / isz), g_lod_sub[runs].count};
            }
        } else {
            run[runs++] = (SkinCullRun){0, r->count};
        }
        if (!l || (lod == 1 && runs != g_lod_n)) {
            return;
        }
        const float eye[3] = {-l->p[0], -l->p[1], -l->p[2]}; /* the view adds what takes the eye to the middle */
        const uint32_t most = g_o2n_hd_most < HD_PIECES ? g_o2n_hd_most : HD_PIECES;
        n = (uint32_t)skincull_pieces(g_skc, &g, own, eye, (float)g_o2n_hd_far * 0.01f, bones, nb / 3u, run, runs, p, most, hull, HD_HULLS - g_hd.hulls, &hulls, &bone);
    } else if (skincull_hull(g_skc, &g, bones, nb / 3u, &hull[0])) {
        p[0] = (SkinCullPiece){0, r->count, 0, 1};
        n = hulls = 1;
    }
    if (!n || !hulls) {
        g_o2n_hd_n[5]++;
        return;
    }
    /* its rows: the object's own, or those of each bone that has boxes to itself */
    uint32_t who[8], whos = 0;
    for (uint32_t i = 0; i < n; i++) {
        for (uint32_t x = p[i].hull; x < p[i].hull + p[i].hulls; x++) {
            uint32_t j = 0;
            while (j < whos && who[j] != hull[x].bone) {
                j++;
            }
            if (j == whos && whos == 8u) {
                p[i].hulls = 0; /* it goes out unasked */
                break;
            }
            whos += j == whos;
            who[j] = hull[x].bone;
        }
    }
    const uint32_t size = (whos - 1u) * HD_OBJ + 64u, step = (size + 255u) & ~255u, rows = g_hd.rows, from = g_hd.asks;
    if (!whos || rows + step > HD_ROOM || from + n > HD_ASKS || g_hd.hulls + hulls > HD_HULLS) {
        g_o2n_hd_n[6]++;
        return;
    }
    for (uint32_t j = 0; j < whos; j++) {
        hd_rows((volatile float *)(void *)(g_hd.cpu + hd_slice(g_ck_frame) + HD_ROWS + rows + j * HD_OBJ), own, who[j] == SKINCULL_BODY ? NULL : bone[who[j]]);
    }
    hd_list(rs, ~0u, NULL, NULL, 0);
    static HdAsk a[HD_PIECES];
    for (uint32_t i = 0; i < n; i++) {
        a[i] = (HdAsk){g_hd.hulls + p[i].hull, p[i].hulls, from + i};
        for (uint32_t x = 0; x < p[i].hulls; x++) {
            const SkinCullHull *y = &hull[p[i].hull + x];
            uint32_t j = 0;
            while (who[j] != y->bone) {
                j++;
            }
            hd_list(rs, a[i].hull + x, y->c, y->h, j);
        }
        hd_pair(from + i, p[i].count);
        g_hd.first[i] = p[i].first;
        g_hd.len[i] = p[i].count;
        g_hd.boxed[i] = p[i].hulls != 0;
    }
    g_hd.rows += step;
    g_hd.hulls += hulls;
    g_hd.asks += n;
    g_hd.n = n;
    g_hd.ask = from;
    g_o2n_hd_n[large ? 0 : 2]++;
    g_o2n_hd_n[1] += large ? n : 0u;
    hd_boxes(q, view, a, n, g_hd.gpu + hd_slice(g_ck_frame) + HD_ROWS + rows, size);
    if (large && g_hd.kept < HD_KEPT) {
        HdKept *e = &g_hd_kept[g_hd.kept++];
        e->ib = r->ib;
        e->prim = mb[0];
        e->bones = bones;
        e->count = r->count;
        e->n = n;
        e->ask = from;
        e->epoch = g_ck_epoch;
        memcpy(e->first, g_hd.first, n * 4u);
        memcpy(e->len, g_hd.len, n * 4u);
        memcpy(e->boxed, g_hd.boxed, n);
    }
}

/* A large thing that stands still, in a pass behind the G-buffer: no depth of it has been drawn, so nothing is known of it. */
static __attribute__((noinline)) void hd_still(NvnQueueHost *q, const RecDrawIdx *r)
{
    NvnReplayState *rs = &q->rs;
    const NvnShader *v = stage_shader(rs, DkStage_Vertex);
    BoxCullGeom g;
    DkBufExtents scene;
    uint64_t view;
    if (!v || !v->lod || v->lod->kind != O2N_LOD_VS_STATIC || !g_bxc || !(g_bx_on & 9u) || rs->last_rt.depth.tex != g_ck_depth_slot || !boxc_state(rs) || t3_inline_state(rs) || !boxc_geom(rs, v, r, &g) ||
        !fsu_extents(rs, v, 0, &scene) || (scene.addr & 15u) || !boxc_block() || !hd_block() || !hd_view(rs, v->lod, &view)) {
        return;
    }
    const uint32_t place = hd_place(r->ib, r->count);
    if (place == HD_HIST || g_ck_frame < g_hd_hist[place].next) {
        return;
    }
    uint32_t id[BOXCULL_IDS];
    float b[BOXCULL_BOXES][6];
    const uint32_t ids = boxc_ids(rs, v->lod, r, id);
    uint32_t nb = ids ? boxcull_boxes(g_bxc, &g, b) : 0u;
    if (ids && !nb && g_lod_use) {
        o2n_lod_box(g_lod_use, b[0], b[0] + 3);
        nb = 1;
    }
    const uint32_t n = ids * nb;
    if (!n || g_hd.asks == HD_ASKS || g_hd.hulls + n > HD_HULLS) {
        g_o2n_hd_n[n ? 6 : 5]++;
        return;
    }
    const HdAsk a = {g_hd.hulls, n, g_hd.asks};
    hd_list(rs, ~0u, NULL, NULL, 0);
    for (uint32_t i = 0; i < ids; i++) {
        for (uint32_t j = 0; j < nb; j++) {
            hd_list(rs, g_hd.hulls++, b[j], b[j] + 3, id[i]);
        }
    }
    hd_pair(a.ask, r->count);
    g_hd.asks++;
    g_hd.n = 1;
    g_hd.ask = a.ask;
    g_hd.whole = true;
    g_o2n_hd_n[11]++;
    hd_remember(place, 0xFFFFu);
    hd_boxes(q, view, &a, 1, scene.addr, scene.size);
}

/* The velocity pass's draw of something that went out in pieces. */
static __attribute__((noinline)) void hd_again(NvnQueueHost *q, const RecDrawIdx *r)
{
    NvnReplayState *rs = &q->rs;
    const NvnShader *v = stage_shader(rs, DkStage_Vertex);
    const O2nLodVs *k = v ? v->lod : NULL;
    uint64_t bones;
    uint32_t nb;
    if (!k || k->kind != O2N_LOD_VS_SKINNED || !k->moves || !skincull_vs(v->key, k->moves) || rs->cond_mode || rs->render_off || rs->fold_n || ck_pass(rs) != 3u) {
        return;
    }
    const uint64_t prim = rs->ubo[NVN_STAGE_VERTEX][k->prim & 15u][0];
    if (!prim || !lod_texels(rs, v, k->texel & 15u, 0x01u, &bones, &nb)) {
        return;
    }
    for (uint32_t i = 0; i < g_hd.kept; i++) {
        const HdKept *e = &g_hd_kept[i];
        if (e->ib == r->ib && e->count == r->count && e->prim == prim && e->bones == bones && e->epoch == g_ck_epoch) {
            g_hd.n = e->n;
            g_hd.ask = e->ask;
            g_hd.vel = true;
            memcpy(g_hd.first, e->first, e->n * 4u);
            memcpy(g_hd.len, e->len, e->n * 4u);
            memcpy(g_hd.boxed, e->boxed, e->n);
            g_o2n_hd_n[4]++;
            return;
        }
    }
}

/* Before draw_ready of every indexed draw. */
static inline __attribute__((always_inline)) void hd_first(NvnQueueHost *q, const RecDrawIdx *r, int lod, bool list)
{
    g_hd.n = g_hd.hist = 0;
    g_hd.vel = g_hd.whole = false;
    const uint32_t on = g_o2n_hd_on;
    if (!on || r->count < g_o2n_hd_least || r->instances != 1u || r->prim != DkPrimitive_Triangles || r->type == DkIdxFormat_Uint8 || list || q != &g_nvn.queues[0] || !g_ck_cpu) {
        return;
    }
    const uint32_t colours = q->rs.last_rt.ncolor;
    if (colours == 6u) {
        if (g_hd.frame != g_ck_frame) {
            g_hd.frame = g_ck_frame;
            g_hd.asks = g_hd.hulls = g_hd.rows = g_hd.kept = 0;
        }
        hd_ask(q, r, lod);
    } else if (colours == 1u && g_hd.frame == g_ck_frame) { /* there has been a G-buffer */
        if ((on & 8u) && g_hd.kept) {
            hd_again(q, r);
        }
        if ((on & 16u) && !g_hd.n && r->count >= g_o2n_part_large) {
            hd_still(q, r);
        }
    }
}

/* The draw at hand, piece by piece. */
static void hd_send(DkCmdBuf cb, NvnReplayState *rs, const RecDrawIdx *r, bool lod)
{
    const DkGpuAddr at = g_hd.gpu + hd_slice(g_ck_frame);
    const bool check = (g_o2n_hd_on & 4u) != 0, own = (g_o2n_hd_on & 32u) != 0, mine = !g_hd.vel && (check || (own && !g_hd.whole));
    bool under = false;
    if (!g_hd.whole) {
        dkCmdBufBindIdxBuffer(cb, (DkIdxFormat)r->type, r->ib);
        c0_base_instance(cb, rs, r->base_instance);
    }
    for (uint32_t i = 0; i < g_hd.n; i++) {
        const uint32_t a = g_hd.ask + i;
        if (under && mine) { /* a report is made whatever the condition was */
            o2nCmdBufSetRenderCondition(cb, 0, 1); /* always */
            under = false;
        }
        if (mine) {
            hd_report(cb, at + HD_OWN + a * 32u);
        }
        if (!check && (g_hd.whole || g_hd.boxed[i] || (g_hd.vel && own))) {
            o2nCmdBufSetRenderCondition(cb, at + (g_hd.vel && own ? HD_OWN : HD_SAID) + a * 32u, 4); /* draw while the two reports differ */
            under = true;
        } else if (under) {
            o2nCmdBufSetRenderCondition(cb, 0, 1);
            under = false;
        }
        if (!g_hd.whole) {
            dkCmdBufDrawIndexed(cb, DkPrimitive_Triangles, g_hd.len[i], 1, g_hd.first[i], 0, r->base_instance);
        } else if (lod) {
            lod_send(cb);
        } else {
            dkCmdBufDrawIndexed(cb, (DkPrimitive)r->prim, r->count, r->instances, 0, r->base_vertex, r->base_instance);
        }
        if (mine) {
            if (under) {
                o2nCmdBufSetRenderCondition(cb, 0, 1);
                under = false;
            }
            hd_report(cb, at + HD_OWN + a * 32u + 16u);
        }
    }
    if (under) {
        o2nCmdBufSetRenderCondition(cb, 0, 1);
    }
}

/* Behind ck_before, which gave the draw its own pair. */
static void hd_note(uint32_t csk)
{
    if (csk & 0x80000000u) {
        hd_remember(g_hd.hist - 1u, csk & 0xFFFFu);
    }
}

/* Frame `frame`'s reports are there (ck_present, CK_BACK frames later); c: its pairs. */
static void hd_answers(uint32_t frame, const volatile uint64_t *c)
{
    const uint32_t f = frame % CK_FRAMES;
    const volatile uint64_t *said = (const volatile uint64_t *)(const void *)(g_hd.cpu + hd_slice(frame) + HD_SAID), *own = (const volatile uint64_t *)(const void *)(g_hd.cpu + hd_slice(frame) + HD_OWN);
    for (uint32_t i = 0; g_hd.mem && i < g_hd_note[f].n; i++) {
        const uint32_t s = g_hd_note[f].slot[i], h = g_hd_note[f].hist[i], k = g_hd_note[f].ask[i];
        if (g_hd_hist[h].key != g_hd_note[f].key[i]) {
            continue;
        }
        if (s != 0xFFFFu && c[s * 4u + 2u] != ~0ull) {
            g_hd_hist[h].empty = c[s * 4u] == c[s * 4u + 2u];
        }
        if (k) {
            bool hid = false;
            for (uint32_t j = k - 1u; j < k - 1u + g_hd_note[f].many[i]; j++) {
                hid |= said[j * 4u] == said[j * 4u + 2u];
            }
            if (hid) {
                g_hd_hist[h].vain = 0;
            } else { /* all of it shows: not asked for 2, 4 ... 32 frames */
                g_hd_hist[h].vain += g_hd_hist[h].vain < 5u;
                g_hd_hist[h].next = g_ck_frame + (1u << g_hd_hist[h].vain);
                g_o2n_hd_n[10]++;
            }
        }
    }
    g_hd_note[f].n = 0;
    const bool check = (g_o2n_hd_on & 4u) != 0;
    for (uint32_t i = 0; g_hd.mem && i < g_hd_note[f].asks; i++) {
        const uint64_t a = said[i * 4u], b = said[i * 4u + 2u];
        if (b == ~0ull) {
            continue;
        }
        g_o2n_hd_n[a == b ? 8 : 9]++;
        g_o2n_hd_k[a == b ? 0 : 1] += g_hd_note[f].len[i] / 100u;
        if (check && own[i * 4u + 2u] != ~0ull) {
            const uint64_t left = own[i * 4u + 2u] - own[i * 4u];
            g_o2n_hd_chk[a != b ? 3 : left ? 1 : 0] += a == b || !left;
            g_o2n_hd_chk[2] += a == b ? (uint32_t)left : 0u;
        }
    }
    g_hd_note[f].asks = 0;
}

/* At a frame's end, before g_ck_frame goes on. */
static void hd_present(void)
{
    g_hd_note[g_ck_frame % CK_FRAMES].asks = g_hd.frame == g_ck_frame ? g_hd.asks : 0u;
}
