/*
 * P3R fork (7.32): a caster in a lamp's cube map, face by face, without its parts outside that face. Part of nvn_dk.c; service thread.
 *
 * The point fold (workshop/pointfold.py) sends such a draw once for every face that the sphere round the caster reaches, and each time all of its triangles. Whoever stands where three
 * faces meet went through the vertex shader three times over, and most of him lay beyond the edge of each of them (F206_101: two draws of 17,600 indices took 1.7 ms and left 17
 * samples). Here a face gets the parts of the caster (skincull.h, "a large draw, in parts") that are not wholly beyond one of its four side planes. What is left out cannot make a
 * sample there, so the map is the same to the bit.
 *
 * Which vertex shaders place their vertices by the object's rows, its bones and the view's shift alone was read out of their own code: the place in the world is the output that the
 * geometry stage multiplies by the faces' matrices (notes/lean/lamps/world_vs.py). The shaders that do anything else keep going out whole.
 */
#define CF_LAMPS 4u
#define CF_RUNS 48u
#define CF_KIND 3u /* SkinCullPass.kind: an answer is asked for once, it is not kept */
static const O2nLodVs k_cf_vs[] = { /* by the key: kind, moves, attribute of the object's number, uniform slots of the view, pass, primitive, instancing; bones' binding */
    {0x050255a3ebdb3df8ull, O2N_LOD_VS_STATIC, 0, 13, 0, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, 0},
    {0x19a4e71be0ce19ebull, O2N_LOD_VS_STATIC, 0, 13, 0, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, 0},
    {0x1f68884e4628418bull, O2N_LOD_VS_STATIC, 0, 13, 0, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, 0},
    {0x42126cec735cb5e7ull, O2N_LOD_VS_STATIC, 0, 13, 0, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, 0},
    {0x564b9b49a4dc182full, O2N_LOD_VS_SKINNED, 0, 0, 1, O2N_LOD_NO_SLOT, 2, O2N_LOD_NO_SLOT, 0},
    {0x5f1be0468a800169ull, O2N_LOD_VS_SKINNED, 0, 0, 1, O2N_LOD_NO_SLOT, 2, O2N_LOD_NO_SLOT, 0},
    {0x6726e68ecc06099aull, O2N_LOD_VS_STATIC, 0, 13, 0, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, 0},
    {0x7630be53d1864b54ull, O2N_LOD_VS_PRIMITIVE, 0, 0, 0, O2N_LOD_NO_SLOT, 1, O2N_LOD_NO_SLOT, 0},
    {0x7adad521de1a8d72ull, O2N_LOD_VS_PRIMITIVE, 0, 0, 0, O2N_LOD_NO_SLOT, 1, O2N_LOD_NO_SLOT, 0},
    {0x7f9139bd1907c52bull, O2N_LOD_VS_SKINNED, 0, 0, 1, O2N_LOD_NO_SLOT, 2, O2N_LOD_NO_SLOT, 0},
    {0x87b0fb3dd2441b38ull, O2N_LOD_VS_SKINNED, 0, 0, 1, O2N_LOD_NO_SLOT, 2, O2N_LOD_NO_SLOT, 0},
    {0x8fec75dcad8e21cbull, O2N_LOD_VS_STATIC, 0, 1, 0, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, 0},
    {0x93c2ae68f0532dcaull, O2N_LOD_VS_STATIC, 0, 13, 0, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, 0},
    {0x9b77162780a00303ull, O2N_LOD_VS_STATIC, 0, 13, 0, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, 0},
    {0xa71c7d91f97bd5beull, O2N_LOD_VS_STATIC, 0, 13, 0, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, O2N_LOD_NO_SLOT, 0},
    {0xb8597d70c969c103ull, O2N_LOD_VS_SKINNED, 0, 0, 1, O2N_LOD_NO_SLOT, 2, O2N_LOD_NO_SLOT, 0},
    {0xed0797f7f12ddf85ull, O2N_LOD_VS_SKINNED, 0, 0, 1, O2N_LOD_NO_SLOT, 2, O2N_LOD_NO_SLOT, 0},
    {0xfcd6f78027852986ull, O2N_LOD_VS_SKINNED, 0, 0, 1, O2N_LOD_NO_SLOT, 2, O2N_LOD_NO_SLOT, 0},
};
volatile uint32_t g_o2n_cf_on = 1u; /* a test's switch: 0 whole; 2 the check: what is left out goes out as well, between two counts of the triangles that reach a face */
volatile uint32_t g_o2n_cf_n[9];    /* casters in several faces; of a shader that is not known; unread; faces asked about; whole; nothing in it; thousand indices of the game's, sent; microseconds */
volatile uint32_t g_o2n_cf_chk[3];  /* read back; triangles in a face among what was left out; no room */
typedef struct {
    uint32_t m[O2N_PFOLD_FACES][16];
    uint64_t view;
    uint32_t present;
    float vw, vh;
    SkinCullPass p[O2N_PFOLD_FACES];
} CfLamp;
static CfLamp g_cf_lamp[CF_LAMPS];
static uint32_t g_cf_lamps;
static uint64_t g_cf_idx, g_cf_sent, g_cf_ticks;
static struct { /* the caster in hand */
    SkinCullGeom g;
    const CfLamp *lamp;
    const float *rows;
    uint64_t prim, bones;
    uint32_t nbones;
} g_cf;
#define CF_CHECKS 1024u
static struct {
    DkMemBlock mem;
    volatile uint64_t *cpu;
    DkGpuAddr gpu;
    uint32_t seq[CF_CHECKS];
    uint8_t busy[CF_CHECKS];
    uint32_t next, present;
    bool dead;
} g_cfk;

static const O2nLodVs *cf_vs(uint64_t key)
{
    uint32_t lo = 0, hi = sizeof(k_cf_vs) / sizeof(k_cf_vs[0]);
    while (lo < hi) {
        const uint32_t mid = (lo + hi) / 2u;
        if (k_cf_vs[mid].key < key) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo < sizeof(k_cf_vs) / sizeof(k_cf_vs[0]) && k_cf_vs[lo].key == key ? &k_cf_vs[lo] : NULL;
}

/* The faces' planes of the lamp whose matrices the fold has just read (rs->pf_m): made once for all of its casters. */
static const CfLamp *cf_lamp(const NvnReplayState *rs, const O2nLodVs *k)
{
    const uint64_t *vb = rs->ubo[NVN_STAGE_VERTEX][k->view & 15u];
    const float vw = fabsf(rs->vp[0].width), vh = fabsf(rs->vp[0].height);
    for (uint32_t i = 0; i < CF_LAMPS; i++) {
        const CfLamp *l = &g_cf_lamp[(g_cf_lamps + CF_LAMPS - i) % CF_LAMPS];
        if (l->present == g_lod_present && l->view == vb[0] && l->vw == vw && l->vh == vh && memcmp(l->m, rs->pf_m, sizeof(l->m)) == 0) {
            return l;
        }
    }
    const uint8_t *t = vb[0] && vb[1] >= 71u * 16u ? skin_cpu(vb[0] + 70u * 16u, 16) : NULL;
    if (!t) {
        return NULL;
    }
    float move[4];
    memcpy(move, t, sizeof(move));
    CfLamp *l = &g_cf_lamp[++g_cf_lamps % CF_LAMPS];
    memcpy(l->m, rs->pf_m, sizeof(l->m));
    l->view = vb[0];
    l->vw = vw;
    l->vh = vh;
    l->present = g_lod_present;
    for (uint32_t f = 0; f < O2N_PFOLD_FACES; f++) {
        float m[16], x[4], y[4], w[4];
        memcpy(m, l->m[f], sizeof(m));
        bool sound = true;
        for (uint32_t i = 0; i < 4; i++) {
            x[i] = m[4u * i];
            y[i] = m[4u * i + 1u];
            w[i] = m[4u * i + 3u];
            sound = sound && fabsf(x[i]) < 1e8f && fabsf(y[i]) < 1e8f && fabsf(w[i]) < 1e8f;
        }
        l->p[f].serial = 0; /* not sound: every caster goes out whole there */
        if (sound && fabsf(move[0]) < 1e8f && fabsf(move[1]) < 1e8f && fabsf(move[2]) < 1e8f) {
            skincull_pass(g_skc, &l->p[f], x, y, w, move, vw, vh, 0.0f, CF_KIND);
        }
    }
    return l;
}

/* Before the copies of a folded draw (draw_ready has read the faces it reaches): whether they go out in parts, by cf_send. */
static bool cf_ready(NvnQueueHost *q, const RecDrawIdx *r)
{
    static uint32_t id[O2N_LOD_INSTS];
    const NvnReplayState *rs = &q->rs;
    if (!g_part_now || !g_o2n_cf_on || rs->fold_n < 2u || r->count < SKINCULL_LEAST || r->prim != DkPrimitive_Triangles || r->type == DkIdxFormat_Uint8 || r->base_vertex ||
        r->instances != 1u) {
        return false;
    }
    g_o2n_cf_n[0]++;
    const NvnShader *v = stage_shader(rs, DkStage_Vertex);
    const O2nLodVs *k = v ? cf_vs(v->key) : NULL;
    if (!k) {
        g_o2n_cf_n[1]++;
        return false;
    }
    g_cf.prim = g_cf.bones = 0;
    g_cf.nbones = 0;
    g_cf.rows = NULL;
    bool ok = true;
    if (k->kind == O2N_LOD_VS_SKINNED) {
        ok = rs->va_n >= 5u && skin_geom(rs, v, k, r, &g_cf.g) && lod_texels(rs, v, k->texel & 15u, 0x01u, &g_cf.bones, &g_cf.nbones);
        g_cf.nbones /= 3u;
    } else {
        const uint32_t a = rs->va_n ? rs->va_words[0] : 1u << 6, sa = VA_BUF(a);
        ok = !VA_FIXED(a) && !VA_OFF(a) && VA_SIZE(a) == DkVtxAttribSize_3x32 && VA_TYPE(a) == DkVtxAttribType_Float && sa < 16u && sa < rs->vs_n && rs->vs_words[sa * 2u] == 12u &&
             !rs->vs_words[sa * 2u + 1u] && rs->vb_addr[sa];
        if (ok) {
            g_cf.g = (SkinCullGeom){.ib = r->ib, .count = r->count, .wide = r->type == DkIdxFormat_Uint32, .vb = rs->vb_addr[sa], .vb_size = rs->vb_size[sa]};
        }
    }
    if (ok && k->kind == O2N_LOD_VS_STATIC) {
        /* its rows are the engine's scene's, a frame or two old: only what has lain still (part_out) */
        DkBufExtents scene;
        ok = lod_ids(rs, v, k, r, &scene, id);
        const LodObj *o = ok ? lod_obj(scene.addr, scene.size, id[0], (uint32_t)(r->ib >> 4) | 0x80000000u, true) : NULL;
        ok = o && o->big > 0.0f && o->since + LOD_FRESH <= g_lod_present && o->read == g_lod_present && o->moved + LOD_STILL <= g_lod_present;
        g_cf.rows = ok ? o->m : NULL;
    } else if (ok) {
        const uint64_t *mb = rs->ubo[NVN_STAGE_VERTEX][k->prim & 15u];
        ok = mb[0] && mb[1] >= 0x40u;
        g_cf.prim = mb[0];
    }
    g_cf.lamp = ok ? cf_lamp(rs, k) : NULL;
    if (!g_cf.lamp) {
        g_o2n_cf_n[2]++;
        return false;
    }
    return true;
}

/* The check: a pair of counts, round what is left out. CF_CHECKS: no room. */
static uint32_t cf_pair(NvnQueueHost *q)
{
    if (g_cfk.dead) {
        return CF_CHECKS;
    }
    if (!g_cfk.mem) {
        DkMemBlockMaker mm;
        dkMemBlockMakerDefaults(&mm, g_nvn.dev, CF_CHECKS * 32u);
        mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        g_cfk.mem = memblock_create(&mm);
        g_cfk.dead = !g_cfk.mem;
        if (g_cfk.dead) {
            return CF_CHECKS;
        }
        g_cfk.cpu = dkMemBlockGetCpuAddr(g_cfk.mem);
        g_cfk.gpu = dkMemBlockGetGpuAddr(g_cfk.mem);
    }
    if (g_cfk.present != g_lod_present) { /* what the card has passed is read once a frame */
        g_cfk.present = g_lod_present;
        for (uint32_t i = 0; i < CF_CHECKS; i++) {
            if (g_cfk.busy[i] && fold_list_passed((uint32_t)(q - g_nvn.queues), g_cfk.seq[i])) {
                g_cfk.busy[i] = 0;
                g_o2n_cf_chk[0]++;
                g_o2n_cf_chk[1] += (uint32_t)(g_cfk.cpu[4u * i + 2u] - g_cfk.cpu[4u * i]);
            }
        }
    }
    const uint32_t i = g_cfk.next++ % CF_CHECKS;
    if (g_cfk.busy[i]) {
        g_o2n_cf_chk[2]++;
        return CF_CHECKS;
    }
    g_cfk.busy[i] = 1;
    g_cfk.seq[i] = g_rings[q - g_nvn.queues].seq;
    return i;
}

/* Copy c, its face's layer and matrix set: the caster's parts that may be in that face. */
static void cf_send(NvnQueueHost *q, const RecDrawIdx *r, uint32_t c)
{
    static SkinCullRun run[SKINCULL_RUNS];
    const uint64_t t0 = armGetSystemTick();
    const int n = skincull_parts(g_skc, &g_cf.lamp->p[q->rs.fold_layer[c] % O2N_PFOLD_FACES], &g_cf.g, g_cf.rows, g_cf.prim, g_cf.bones, g_cf.nbones, run, CF_RUNS);
    g_cf_ticks += armGetSystemTick() - t0;
    g_o2n_cf_n[3]++;
    g_cf_idx += r->count;
    if (n < 0) {
        g_o2n_cf_n[4]++;
        g_cf_sent += r->count;
        dkCmdBufDrawIndexed(q->cb, DkPrimitive_Triangles, r->count, 1, 0, 0, r->base_instance);
        return;
    }
    g_o2n_cf_n[5] += n == 0;
    for (int i = 0; i < n; i++) {
        g_cf_sent += run[i].count;
        dkCmdBufDrawIndexed(q->cb, DkPrimitive_Triangles, run[i].count, 1, run[i].first, 0, r->base_instance);
    }
    if (__builtin_expect(g_o2n_cf_on == 2u, 0)) {
        const uint32_t k = cf_pair(q);
        if (k == CF_CHECKS) {
            return;
        }
        dkCmdBufReportCounter(q->cb, DkCounter_ClipperOutputPrimitives, g_cfk.gpu + (DkGpuAddr)k * 32u);
        for (int i = 0; i <= n; i++) {
            const uint32_t from = i ? run[i - 1].first + run[i - 1].count : 0u, to = i < n ? run[i].first : r->count;
            if (to > from) {
                dkCmdBufDrawIndexed(q->cb, DkPrimitive_Triangles, to - from, 1, from, 0, r->base_instance);
            }
        }
        dkCmdBufReportCounter(q->cb, DkCounter_ClipperOutputPrimitives, g_cfk.gpu + (DkGpuAddr)k * 32u + 16u);
    }
}

static void cf_window_log(uint64_t n)
{
    static uint32_t was[9];
    uint32_t d[9];
    g_o2n_cf_n[6] += (uint32_t)(g_cf_idx / 1000u);
    g_o2n_cf_n[7] += (uint32_t)(g_cf_sent / 1000u);
    g_o2n_cf_n[8] += (uint32_t)(armTicksToNs(g_cf_ticks) / 1000u);
    g_cf_idx = g_cf_sent = g_cf_ticks = 0;
    for (uint32_t i = 0; i < 9u; i++) {
        d[i] = g_o2n_cf_n[i] - was[i];
        was[i] += d[i];
    }
    if (!n || !d[0]) {
        return;
    }
    O2N_INFO("frame pacing: casters in lamps' faces: a frame %lu.%lu in more than one, %lu.%lu of shaders not known, %lu.%lu unread; %lu.%lu faces, %lu.%lu of them whole, %lu.%lu with nothing of it; "
             "%lu.%lu thousand indices, %lu.%lu sent; asking took %lu us a frame; check: %u read back, %u triangles in a face among what was left out",
             (unsigned long)(d[0] / n), (unsigned long)(d[0] * 10ull / n % 10u), (unsigned long)(d[1] / n), (unsigned long)(d[1] * 10ull / n % 10u), (unsigned long)(d[2] / n),
             (unsigned long)(d[2] * 10ull / n % 10u), (unsigned long)(d[3] / n), (unsigned long)(d[3] * 10ull / n % 10u), (unsigned long)(d[4] / n), (unsigned long)(d[4] * 10ull / n % 10u),
             (unsigned long)(d[5] / n), (unsigned long)(d[5] * 10ull / n % 10u), (unsigned long)(d[6] / n), (unsigned long)(d[6] * 10ull / n % 10u), (unsigned long)(d[7] / n),
             (unsigned long)(d[7] * 10ull / n % 10u), (unsigned long)(d[8] / n), g_o2n_cf_chk[0], g_o2n_cf_chk[1]);
}
